#!/usr/bin/env python3
"""Two-way Wi-Fi sync utility for CrossPoint / X4C Study OS (stdlib only).

Talks directly to CrossPoint's built-in Wi-Fi File Transfer HTTP endpoints:
  - GET  /api/files?path=<dir>
  - GET  /download?path=<full_path>
  - POST /mkdir?path=<parent>&name=<folder>
  - POST /upload?path=<dir>&overwrite=1   (multipart/form-data)

Round 6 features:
  - Push decks/*.deck -> /inkcards (skips unchanged sizes)
  - Push .epub books -> /Books (skips unchanged sizes)
  - Pull /inkcards/state/*.rev -> sync/state/ and emit sync/study_status.json
  - Pull reading progress metadata from /.crosspoint/ -> sync/reading_progress.json
"""

from __future__ import annotations

import argparse
from contextlib import contextmanager, nullcontext
from datetime import datetime, timezone
import json
import hashlib
import os
from pathlib import Path
import shutil
import struct
import sys
import urllib.error
import urllib.parse
import urllib.request
import uuid
import zlib


def atomic_write_bytes(dest: Path, data: bytes) -> None:
    """Atomically write bytes via sibling .tmp + os.replace()."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_name(f".{dest.name}.{os.getpid()}.tmp")
    try:
        tmp.write_bytes(data)
        tmp.replace(dest)
    except Exception:
        tmp.unlink(missing_ok=True)
        raise


def atomic_write_text(dest: Path, text: str) -> None:
    """Atomically write UTF-8 LF text via sibling .tmp + os.replace()."""
    atomic_write_bytes(dest, text.encode("utf-8"))


def is_safe_remote_filename(name: str) -> bool:
    """Reject empty names, '.', '..', path separators, and drive prefixes."""
    if not name or name in (".", ".."):
        return False
    if "/" in name or "\\" in name or "\x00" in name:
        return False
    return Path(name).name == name


@contextmanager
def sync_lock(lock_path: Path):
    """Exclusive PID lockfile preventing concurrent sync_x4.py mutations."""
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(str(lock_path), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
    try:
        os.write(fd, f"{os.getpid()}\n".encode("ascii"))
    finally:
        os.close(fd)
    try:
        yield
    finally:
        lock_path.unlink(missing_ok=True)


def http_bytes(url: str, timeout: float = 20.0) -> bytes:
    with urllib.request.urlopen(url, timeout=timeout) as resp:
        return resp.read()


def http_json(url: str, timeout: float = 15.0):
    return json.loads(http_bytes(url, timeout).decode("utf-8"))


def list_remote_files(base_url: str, remote_dir: str) -> dict[str, int] | None:
    """Return {filename: size} for remote_dir, or None if directory does not exist."""
    q = urllib.parse.urlencode({"path": remote_dir})
    try:
        entries = http_json(f"{base_url}/api/files?{q}")
    except urllib.error.HTTPError as exc:
        if exc.code in (400, 404):
            return None
        raise
    if not isinstance(entries, list):
        return None
    out: dict[str, int] = {}
    for item in entries:
        if not item.get("isDirectory") and "name" in item:
            out[str(item["name"])] = int(item.get("size", -1))
    return out


def list_remote_dirs(base_url: str, remote_dir: str) -> list[str]:
    q = urllib.parse.urlencode({"path": remote_dir})
    try:
        entries = http_json(f"{base_url}/api/files?{q}")
    except urllib.error.HTTPError:
        return []
    if not isinstance(entries, list):
        return []
    return [str(item["name"]) for item in entries if item.get("isDirectory") and "name" in item]


def ensure_remote_dir(base_url: str, remote_dir: str, dry_run: bool) -> None:
    norm = remote_dir.rstrip("/") or "/"
    if norm == "/":
        return
    if list_remote_files(base_url, norm) is not None:
        return
    parent, _, name = norm.rpartition("/")
    parent = parent or "/"
    if dry_run:
        print(f"DRY-RUN mkdir {norm}")
        return
    q = urllib.parse.urlencode({"path": parent, "name": name})
    req = urllib.request.Request(f"{base_url}/mkdir?{q}", method="POST", data=b"")
    try:
        with urllib.request.urlopen(req, timeout=15.0):
            pass
    except urllib.error.HTTPError as exc:
        if exc.code != 400:
            raise


def upload_file(base_url: str, remote_dir: str, local_path: Path, timeout: float = 120.0) -> None:
    boundary = f"----X4CSync{uuid.uuid4().hex}"
    filename = local_path.name
    file_bytes = local_path.read_bytes()
    header = (
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="file"; filename="{filename}"\r\n'
        "Content-Type: application/octet-stream\r\n\r\n"
    ).encode("utf-8")
    footer = f"\r\n--{boundary}--\r\n".encode("utf-8")
    body = header + file_bytes + footer
    q = urllib.parse.urlencode({"path": remote_dir, "overwrite": "1"})
    req = urllib.request.Request(
        f"{base_url}/upload?{q}",
        data=body,
        method="POST",
        headers={
            "Content-Type": f"multipart/form-data; boundary={boundary}",
            "Content-Length": str(len(body)),
        },
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        if resp.status >= 400:
            raise RuntimeError(f"HTTP {resp.status}")


def download_file(base_url: str, remote_path: str, dest: Path) -> int:
    q = urllib.parse.urlencode({"path": remote_path})
    data = http_bytes(f"{base_url}/download?{q}", timeout=30.0)
    atomic_write_bytes(dest, data)
    return len(data)


def parse_rev_summary(rev_path: Path) -> dict | None:
    """Parse INKR v1/v2 binary review state into a JSON-friendly summary dict."""
    data = rev_path.read_bytes()
    if len(data) < 20 or data[:4] != b"INKR":
        return None
    version, _, new_intro, last_day, streak_days, rec_count = struct.unpack_from("<BBHIII", data, 4)
    if version not in (1, 2):
        return None
    has_crc = version == 2
    payload_end = len(data) - 4 if has_crc else len(data)
    if has_crc:
        if len(data) < 24:
            return None
        actual_crc = zlib.crc32(data[:payload_end]) & 0xFFFFFFFF
        (stored_crc,) = struct.unpack_from("<I", data, payload_end)
        if actual_crc != stored_crc:
            return {"file": rev_path.name, "error": "crc_mismatch"}
    if 20 + rec_count * 16 != payload_end:
        return {"file": rev_path.name, "error": "length_mismatch"}

    total_reps = 0
    total_lapses = 0
    flagged = 0
    mastered = 0
    due_today = 0
    for i in range(rec_count):
        off = 20 + i * 16
        _, due_day, interval_days, _, reps, lapses, _, flags = struct.unpack_from("<IIHHBBBB", data, off)
        total_reps += reps
        total_lapses += lapses
        if has_crc and (flags & 1):
            flagged += 1
        if reps >= 2 and interval_days >= 7:
            mastered += 1
        if last_day and due_day <= last_day:
            due_today += 1
    reviews = total_reps + total_lapses
    return {
        "file": rev_path.name,
        "version": version,
        "crcOk": has_crc,
        "cardsTracked": rec_count,
        "dueCount": due_today,
        "mastered": mastered,
        "flagged": flagged,
        "newIntroduced": new_intro,
        "lastReviewDay": last_day,
        "streakDays": streak_days,
        "totalReps": total_reps,
        "totalLapses": total_lapses,
        "retentionPct": round((total_reps * 100.0) / reviews, 1) if reviews else None,
    }


def parse_reading_stats(rev_path: Path) -> dict | None:
    """Parse RDST v1 (128 B), v2 (256 B), or v3 (320 B) binary reading telemetry store (+ CRC32)."""
    data = rev_path.read_bytes()
    if len(data) not in (128, 256, 320) or data[:4] != b"RDST":
        return None
    version = data[4]
    expected_len = {1: 128, 2: 256, 3: 320}.get(version)
    if expected_len is None or len(data) != expected_len:
        return None
    payload_len = expected_len - 4
    actual_crc = zlib.crc32(data[:payload_len]) & 0xFFFFFFFF
    (stored_crc,) = struct.unpack_from("<I", data, payload_len)
    if actual_crc != stored_crc:
        return {"file": rev_path.name, "error": "crc_mismatch"}
    last_pct = data[5]
    books_started, books_finished, fin_hash_lo = struct.unpack_from("<HHH", data, 6)
    total_pages, total_minutes, last_day, raw_streak, today_pages = struct.unpack_from("<IIIII", data, 12)
    streak_days = raw_streak & 0xFFFF
    best_streak_days = (raw_streak >> 16) & 0xFFFF
    if best_streak_days < streak_days:
        best_streak_days = streak_days
    last_finished_book_hash = 0
    pages_7d = list(struct.unpack_from("<7H", data, 32))
    raw_title = data[46:110].split(b"\x00", 1)[0]
    title = raw_title.decode("utf-8", errors="replace")
    last_book_mins, last_book_secs = struct.unpack_from("<II", data, 110)
    if last_book_mins == 0:
        last_book_dur = ""
    elif last_book_mins < 60:
        last_book_dur = f"{last_book_mins}m"
    elif last_book_mins % 60 == 0:
        last_book_dur = f"{last_book_mins // 60}h"
    else:
        last_book_dur = f"{last_book_mins // 60}h {last_book_mins % 60}m"

    weekly_pages = sum(pages_7d)
    weekly_minutes = 0
    monthly_pages = weekly_pages
    monthly_minutes = total_minutes
    yearly_pages = total_pages
    yearly_minutes = total_minutes
    daily_goal_minutes = 60
    today_minutes = 0
    mins_30d: list[int] = []
    last_known_epoch_day = last_day if last_day >= 10000 else 0

    if version in (2, 3):
        (daily_goal_minutes,) = struct.unpack_from("<H", data, 118)
        if daily_goal_minutes == 0:
            daily_goal_minutes = 60
        (today_minutes,) = struct.unpack_from("<I", data, 120)
        mins_7d = list(struct.unpack_from("<7H", data, 124))
        pages_30d = list(struct.unpack_from("<30H", data, 138))
        yr_pages_12 = list(struct.unpack_from("<12H", data, 198))
        yr_mins_12 = list(struct.unpack_from("<12H", data, 222))
        monthly_minutes, fin_hash_hi = struct.unpack_from("<IH", data, 246)
        last_finished_book_hash = fin_hash_lo | (fin_hash_hi << 16)
        weekly_minutes = sum(mins_7d)
        monthly_pages = sum(pages_30d)
        yearly_pages = sum(yr_pages_12)
        yearly_minutes = sum(yr_mins_12)
        if version == 3:
            mins_30d = list(struct.unpack_from("<30H", data, 252))
            (saved_epoch,) = struct.unpack_from("<I", data, 312)
            last_known_epoch_day = saved_epoch or (last_day if last_day >= 10000 else 0)
            monthly_minutes = sum(mins_30d)

    return {
        "file": rev_path.name,
        "version": version,
        "crcOk": True,
        "booksStarted": books_started,
        "booksFinished": books_finished,
        "lastFinishedBookHash": last_finished_book_hash,
        "totalPages": total_pages,
        "totalMinutes": total_minutes,
        "todayPages": today_pages,
        "todayMinutes": today_minutes,
        "dailyGoalMinutes": daily_goal_minutes,
        "lastReadDay": last_day,
        "lastKnownEpochDay": last_known_epoch_day,
        "streakDays": streak_days,
        "bestStreakDays": best_streak_days,
        "weeklyPages": weekly_pages,
        "weeklyMinutes": weekly_minutes,
        "monthlyPages": monthly_pages,
        "monthlyMinutes": monthly_minutes,
        "minsPerDay30": mins_30d,
        "yearlyPages": yearly_pages,
        "yearlyMinutes": yearly_minutes,
        "pagesPerDay7": pages_7d,
        "lastBookTitle": title,
        "lastBookPercent": last_pct,
        "lastBookMinutes": last_book_mins,
        "lastBookSeconds": last_book_secs,
        "lastBookDuration": last_book_dur,
    }


def parse_books_stats(rev_path: Path) -> dict | None:
    """Parse BKLD v1/v2 per-book reading ledger via parse_book_ledger_bytes()."""
    data = rev_path.read_bytes()
    if len(data) < 16 or data[:4] != b"BKLD":
        return None
    version = data[4]
    if version not in (1, 2):
        return None
    try:
        books = parse_book_ledger_bytes(data)
    except ValueError as exc:
        msg = str(exc).lower()
        err = "crc_mismatch" if "crc" in msg else ("length_mismatch" if "length" in msg else "invalid_format")
        return {"file": rev_path.name, "error": err}
    return {
        "file": rev_path.name,
        "version": version,
        "crcOk": True,
        "recordCount": len(books),
        "books": books,
    }


HIGHLIGHTS_GUARD_BYTES = 32768


def check_highlights_guard(size_bytes: int) -> bool:
    """Return True if /sync/highlights.md is within the firmware's 32 KB non-truncating guard."""
    return 0 <= size_bytes <= HIGHLIGHTS_GUARD_BYTES


def merge_unique_lines(existing: list[str], incoming: list[str]) -> tuple[list[str], list[str]]:
    """Losslessly append unique non-empty lines while preserving exact existing order."""
    clean_existing = [ln.rstrip("\r\n") for ln in existing if ln.strip()]
    seen = set(clean_existing)
    added: list[str] = []
    for raw in incoming:
        clean = raw.rstrip("\r\n")
        if clean.strip() and clean not in seen:
            seen.add(clean)
            added.append(clean)
    return clean_existing + added, added


def write_study_status(state_dir: Path, out_path: Path) -> dict:
    decks = []
    max_streak = 0
    total_due = 0
    total_tracked = 0
    total_mastered = 0
    reading = None
    reading_path = state_dir / "reading_stats.rev"
    if reading_path.is_file():
        reading = parse_reading_stats(reading_path)
    book_ledger = None
    ledger_path = state_dir / "books_stats.rev"
    if ledger_path.is_file():
        raw_ledger = ledger_path.read_bytes()
        try:
            books = parse_book_ledger_bytes(raw_ledger)
            book_ledger = {
                "file": ledger_path.name,
                "version": raw_ledger[4],
                "crcOk": True,
                "recordCount": len(books),
                "books": books,
            }
        except ValueError as exc:
            msg = str(exc).lower()
            err = "crc_mismatch" if "crc" in msg else ("length_mismatch" if "length" in msg else "invalid_format")
            book_ledger = {"file": ledger_path.name, "error": err}
    for rev in sorted(state_dir.glob("*.rev")):
        if rev.name in ("reading_stats.rev", "books_stats.rev"):
            continue
        info = parse_rev_summary(rev)
        if not info:
            continue
        decks.append(info)
        if "error" not in info:
            max_streak = max(max_streak, int(info["streakDays"]))
            total_due += int(info["dueCount"])
            total_tracked += int(info["cardsTracked"])
            total_mastered += int(info["mastered"])
    payload = {
        "schema": "x4c.study_status.v1",
        "generatedAt": datetime.now(timezone.utc).isoformat(),
        "deckStateCount": len(decks),
        "maxStreakDays": max_streak,
        "totalCardsTracked": total_tracked,
        "totalDue": total_due,
        "totalMastered": total_mastered,
        "decks": decks,
        "reading": reading,
        "bookLedger": book_ledger,
    }
    atomic_write_text(out_path, json.dumps(payload, indent=2) + "\n")
    return payload


def _validate_rev_bytes(name: str, data: bytes, expected_size: int) -> tuple[bool, str]:
    """Verify downloaded .rev matches reported size (if >=0) and valid INKR/RDST/BKLD header+CRC32."""
    if expected_size >= 0 and len(data) != expected_size:
        return False, f"size_mismatch ({len(data)} != {expected_size})"
    if name == "books_stats.rev":
        try:
            parse_book_ledger_bytes(data)
        except ValueError as exc:
            msg = str(exc).lower()
            if "crc" in msg:
                return False, "crc_mismatch"
            if "length" in msg:
                return False, "length_mismatch"
            return False, "invalid_format"
        return True, "ok"
    import tempfile
    with tempfile.NamedTemporaryFile(suffix=".rev", delete=False) as tf:
        tmp = Path(tf.name)
    try:
        tmp.write_bytes(data)
        if name == "reading_stats.rev":
            info = parse_reading_stats(tmp)
        else:
            info = parse_rev_summary(tmp)
    finally:
        tmp.unlink(missing_ok=True)
    if not info:
        return False, "invalid_format"
    if "error" in info:
        return False, str(info["error"])
    return True, "ok"


def _rev_freshness_key(name: str, data: bytes) -> tuple[int, int, int] | None:
    """Return comparable (day, primary_count, secondary_count) tuple for newer-wins guard."""
    if name == "books_stats.rev":
        try:
            recs = parse_book_ledger_bytes(data)
        except ValueError:
            return None
        if not recs:
            return (0, 0, 0)
        return (
            max(int(r.get("lastReadDay", 0)) for r in recs),
            sum(int(r.get("pagesRead", 0)) for r in recs),
            sum(int(r.get("totalSeconds", 0)) for r in recs),
        )
    import tempfile
    with tempfile.NamedTemporaryFile(suffix=".rev", delete=False) as tf:
        tmp = Path(tf.name)
    try:
        tmp.write_bytes(data)
        info = parse_reading_stats(tmp) if name == "reading_stats.rev" else parse_rev_summary(tmp)
    finally:
        tmp.unlink(missing_ok=True)
    if not info or "error" in info:
        return None
    if name == "reading_stats.rev":
        day = int(info.get("lastKnownEpochDay", 0)) or int(info.get("lastReadDay", 0))
        return (day, int(info.get("totalPages", 0)), int(info.get("totalMinutes", 0)))
    return (
        int(info.get("lastReviewDay", 0)),
        int(info.get("totalReps", 0)) + int(info.get("totalLapses", 0)),
        int(info.get("cardsTracked", 0)),
    )


def pull_rev_state(base_url: str, state_dir: Path, status_out: Path, dry_run: bool, force: bool = False) -> int:
    remote = list_remote_files(base_url, "/inkcards/state")
    if not remote:
        print("No remote /inkcards/state files found.")
        return 0
    pulled = 0
    conflicts = 0
    for name, size in sorted(remote.items()):
        if not name.endswith(".rev"):
            continue
        if not is_safe_remote_filename(name):
            raise RuntimeError(f"Rejected unsafe remote filename: {name!r}")
        dest = state_dir / name
        if dry_run:
            if not dest.is_file():
                status = "NEW"
            elif dest.stat().st_size == size:
                status = "SAME_SIZE (verify CRC on pull)"
            else:
                status = f"CONFLICT (local={dest.stat().st_size:,} B vs remote={size:,} B)"
                conflicts += 1
            print(f"DRY-RUN {status:44s} /inkcards/state/{name}")
            pulled += 1
            continue
        # Download to .rev.tmp and verify size + CRC32 before touching local .rev or .rev.bak.
        tmp_dest = dest.with_suffix(".rev.tmp")
        got = download_file(base_url, f"/inkcards/state/{name}", tmp_dest)
        new_bytes = tmp_dest.read_bytes()
        valid, reason = _validate_rev_bytes(name, new_bytes, size)
        if not valid:
            tmp_dest.unlink(missing_ok=True)
            raise RuntimeError(f"Rejected corrupt remote /inkcards/state/{name}: {reason}")
        if dest.is_file():
            old_bytes = dest.read_bytes()
            if old_bytes == new_bytes:
                tmp_dest.unlink(missing_ok=True)
                print(f"SKIP   /inkcards/state/{name} ({got:,} B, identical)")
                continue
            local_key = _rev_freshness_key(name, old_bytes)
            remote_key = _rev_freshness_key(name, new_bytes)
            if local_key is not None and remote_key is not None and local_key > remote_key:
                if not force:
                    tmp_dest.unlink(missing_ok=True)
                    raise RuntimeError(
                        f"Refusing stale pull for /inkcards/state/{name}: local state {local_key} "
                        f"is newer than remote {remote_key}; pass --force to overwrite"
                    )
                print(
                    f"WARN   --force overwriting newer local /inkcards/state/{name} "
                    f"({local_key} > {remote_key})"
                )
            atomic_write_bytes(dest.with_suffix(".rev.bak"), old_bytes)
        tmp_dest.replace(dest)
        print(f"PULL   /inkcards/state/{name} ({got:,} B)")
        pulled += 1
    if dry_run:
        print(f"Conflict preview: {pulled} remote .rev file(s), {conflicts} size conflict(s).")
    else:
        summary = write_study_status(state_dir, status_out)
        print(f"Wrote {status_out} ({summary['deckStateCount']} deck(s), streak={summary['maxStreakDays']}d)")
    return pulled


def pull_inbox_notes(base_url: str, out_path: Path, dry_run: bool) -> int:
    """Append new lines from /sync/inbox_notes.txt without clobbering existing local notes."""
    remote = list_remote_files(base_url, "/sync") or {}
    if "inbox_notes.txt" not in remote:
        print("No remote /sync/inbox_notes.txt found.")
        return 0
    if dry_run:
        print(f"WOULD PULL /sync/inbox_notes.txt ({remote['inbox_notes.txt']:,} B) -> {out_path} (append unique lines)")
        return 1
    raw = http_bytes(f"{base_url}/download?{urllib.parse.urlencode({'path': '/sync/inbox_notes.txt'})}")
    incoming = raw.decode("utf-8", errors="replace").splitlines()
    existing = out_path.read_text(encoding="utf-8", errors="replace").splitlines() if out_path.is_file() else []
    merged, added = merge_unique_lines(existing, incoming)
    preserved = len(merged) - len(added)
    if added:
        atomic_write_text(out_path, "\n".join(merged) + "\n")
    print(f"INBOX  /sync/inbox_notes.txt -> {out_path}: +{len(added)} new note(s) ({preserved} preserved)")
    return len(added)


def pull_highlights(base_url: str, out_path: Path, dry_run: bool) -> int:
    """Append unique Markdown bullets from /sync/highlights.md without clobbering local notes."""
    remote = list_remote_files(base_url, "/sync") or {}
    if "highlights.md" not in remote:
        print("No remote /sync/highlights.md found.")
        return 0
    r_size = int(remote["highlights.md"])
    if r_size >= 0 and not check_highlights_guard(r_size):
        print(f"WARN   /sync/highlights.md ({r_size:,} B) exceeds {HIGHLIGHTS_GUARD_BYTES:,} B device append guard; pulling read-only merge.")
    if dry_run:
        print(f"WOULD PULL /sync/highlights.md ({r_size:,} B) -> {out_path} (append unique lines)")
        return 1
    raw = http_bytes(f"{base_url}/download?{urllib.parse.urlencode({'path': '/sync/highlights.md'})}")
    if not check_highlights_guard(len(raw)):
        print(f"WARN   downloaded /sync/highlights.md ({len(raw):,} B) exceeds {HIGHLIGHTS_GUARD_BYTES:,} B device append guard; pulling read-only merge.")
    incoming = raw.decode("utf-8", errors="replace").splitlines()
    existing = out_path.read_text(encoding="utf-8", errors="replace").splitlines() if out_path.is_file() else []
    merged, added = merge_unique_lines(existing, incoming)
    preserved = len(merged) - len(added)
    if added:
        atomic_write_text(out_path, "\n".join(merged) + "\n")
    print(f"HIGHLIGHTS /sync/highlights.md -> {out_path}: +{len(added)} new bullet(s) ({preserved} preserved)")
    return len(added)


def pull_reading_progress(base_url: str, out_path: Path, dry_run: bool) -> int:
    """Scan /.crosspoint/epub_* cache folders for progress/bookmark metadata."""
    dirs = list_remote_dirs(base_url, "/.crosspoint")
    books = []
    for d in sorted(dirs):
        if not (d.startswith("epub_") or d.startswith("xtc_")):
            continue
        files = list_remote_files(base_url, f"/.crosspoint/{d}") or {}
        meta: dict = {"cacheId": d, "files": sorted(files.keys())}
        if "progress.bin" in files:
            meta["progressBytes"] = files["progress.bin"]
            if not dry_run:
                try:
                    raw = http_bytes(f"{base_url}/download?{urllib.parse.urlencode({'path': f'/.crosspoint/{d}/progress.bin'})}")
                    meta["progressHex"] = raw[:32].hex()
                except Exception as exc:
                    meta["error"] = str(exc)
        if "bookmarks.txt" in files or "bookmarks.json" in files:
            meta["hasBookmarks"] = True
        books.append(meta)

    if dry_run:
        print(f"WOULD WRITE {out_path} ({len(books)} book cache entries)")
        return len(books)

    payload = {
        "generatedAt": datetime.now(timezone.utc).isoformat(),
        "bookCount": len(books),
        "books": books,
    }
    atomic_write_text(out_path, json.dumps(payload, indent=2) + "\n")
    print(f"Wrote {out_path} ({len(books)} book cache entries)")
    return len(books)


def sync_batch(base_url: str, remote_dir: str, files: list[Path], dry_run: bool) -> tuple[int, int, int, int]:
    uploaded = skipped = failed = uploaded_bytes = 0
    if not files:
        print(f"No matching files for {remote_dir}")
        return uploaded, skipped, failed, uploaded_bytes
    ensure_remote_dir(base_url, remote_dir, dry_run)
    remote = list_remote_files(base_url, remote_dir) or {}
    for path in files:
        size = path.stat().st_size
        if remote.get(path.name) == size:
            print(f"SKIP   {remote_dir}/{path.name} ({size:,} B, unchanged)")
            skipped += 1
            continue
        if dry_run:
            print(f"WOULD  {remote_dir}/{path.name} ({size:,} B)")
            uploaded += 1
            uploaded_bytes += size
            continue
        try:
            upload_file(base_url, remote_dir, path)
            print(f"UPLOAD {remote_dir}/{path.name} ({size:,} B)")
            uploaded += 1
            uploaded_bytes += size
        except Exception as exc:
            print(f"FAIL   {remote_dir}/{path.name}: {exc}", file=sys.stderr)
            failed += 1
    return uploaded, skipped, failed, uploaded_bytes


def write_text_digest(src_path: Path, out_json: Path, kind: str) -> dict:
    """Emit a deterministic JSON digest for pulled highlights.md or inbox_notes.txt."""
    raw_bytes = src_path.read_bytes() if src_path.is_file() else b""
    lines = [ln.strip() for ln in raw_bytes.decode("utf-8", errors="replace").splitlines() if ln.strip()]
    unique_items, _ = merge_unique_lines([], lines)
    payload: dict = {
        "schema": "x4c.digest.v1",
        "generatedAt": datetime.now(timezone.utc).isoformat(),
        "kind": kind,
        "count": len(lines),
        "uniqueCount": len(unique_items),
        "byteSize": len(raw_bytes),
    }
    if kind == "highlights":
        payload["guardLimitBytes"] = HIGHLIGHTS_GUARD_BYTES
        payload["within32kGuard"] = check_highlights_guard(len(raw_bytes))
    payload["items"] = unique_items
    atomic_write_text(out_json, json.dumps(payload, indent=2) + "\n")
    return payload


_SNAPSHOT_FILES = (
    "highlights.md",
    "inbox_notes.txt",
    "study_status.json",
    "reading_progress.json",
    "highlights_digest.json",
    "inbox_digest.json",
)


def snapshot_local_sync(sync_dir: Path, state_dir: Path | None = None) -> Path:
    """Save a timestamped backup snapshot + manifest of local state/notes/highlights/digests."""
    eff_state = state_dir if state_dir is not None else (sync_dir / "state")
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S_%fZ")
    snap = sync_dir / "backups" / stamp
    snap.mkdir(parents=True, exist_ok=True)
    backed_up: list[str] = []
    state_files: list[str] = []
    if eff_state.is_dir():
        for f in sorted(eff_state.glob("*.rev*")):
            if f.is_file() and f.suffix in (".rev", ".bak"):
                dst = snap / "state" / f.name
                atomic_write_bytes(dst, f.read_bytes())
                state_files.append(f.name)
                backed_up.append(f"state/{f.name}")
    for rel in _SNAPSHOT_FILES:
        src = sync_dir / rel
        if src.is_file():
            dst = snap / rel
            atomic_write_bytes(dst, src.read_bytes())
            backed_up.append(rel)
    manifest = {
        "schema": "x4c.snapshot.v1",
        "createdAt": datetime.now(timezone.utc).isoformat(),
        "stateDir": str(eff_state),
        "stateFiles": state_files,
        "files": backed_up,
    }
    atomic_write_text(snap / "manifest.json", json.dumps(manifest, indent=2) + "\n")
    print(f"BACKUP -> {snap} ({len(backed_up)} file(s))")
    return snap


def restore_from_snapshot(snap_dir: Path, sync_dir: Path, state_dir: Path | None = None) -> tuple[int, int]:
    """Roll back local sync artifacts to a snapshot; returns (restored_count, removed_new_count)."""
    manifest_path = snap_dir / "manifest.json"
    if not manifest_path.is_file():
        raise RuntimeError(f"Snapshot manifest missing: {manifest_path}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    eff_state = state_dir if state_dir is not None else (sync_dir / "state")
    expected_state = set(manifest.get("stateFiles", []))
    expected_files = set(manifest.get("files", []))
    restored = 0
    removed = 0

    for name in sorted(expected_state):
        if not is_safe_remote_filename(name):
            raise RuntimeError(f"Unsafe state filename in snapshot manifest: {name!r}")
        src = snap_dir / "state" / name
        dst = eff_state / name
        if src.is_file():
            atomic_write_bytes(dst, src.read_bytes())
            restored += 1
    if eff_state.is_dir():
        for f in sorted(eff_state.iterdir()):
            if f.is_file() and f.suffix in (".rev", ".bak", ".tmp") and f.name not in expected_state:
                f.unlink(missing_ok=True)
                removed += 1

    for rel in _SNAPSHOT_FILES:
        src = snap_dir / rel
        dst = sync_dir / rel
        if rel in expected_files and src.is_file():
            atomic_write_bytes(dst, src.read_bytes())
            restored += 1
        elif rel not in expected_files and dst.is_file():
            dst.unlink(missing_ok=True)
            removed += 1

    print(f"ROLLBACK <- {snap_dir} (restored={restored}, removed_partial={removed})", file=sys.stderr)
    return restored, removed


def _norm_title(s: str) -> str:
    return " ".join("".join(ch.lower() if ch.isalnum() or ch.isspace() else " " for ch in s).split())


def parse_book_ledger_bytes(data: bytes) -> list[dict]:
    """Parse CRC32-guarded BKLD v1/v2 bytes into book ledger dicts."""
    import zlib
    if len(data) < 16 or data[:4] != b"BKLD":
        raise ValueError("Invalid BKLD magic or truncated header")
    ver = data[4]
    if ver not in (1, 2):
        raise ValueError(f"Unsupported BKLD version: {ver}")
    count = struct.unpack_from("<H", data, 6)[0]
    expected = 12 + count * 64 + 4
    if len(data) != expected:
        raise ValueError(f"BKLD length mismatch: got {len(data)}, expected {expected}")
    stored_crc = struct.unpack_from("<I", data, len(data) - 4)[0]
    actual_crc = zlib.crc32(data[:-4]) & 0xFFFFFFFF
    if actual_crc != stored_crc:
        raise ValueError("BKLD CRC32 mismatch")
    out: list[dict] = []
    for i in range(count):
        off = 12 + i * 64
        rec = data[off : off + 64]
        book_hash, total_sec, pages_read, last_day = struct.unpack_from("<IIII", rec, 0)
        flags = rec[16]
        pct = min(100, rec[17])
        if ver == 1:
            rating = 0
            omni_cnt = 0
            omni_mask = 0
            raw_title = rec[20:64]
        else:
            rating = min(5, rec[18])
            omni_cnt = rec[19]
            omni_mask = struct.unpack_from("<H", rec, 20)[0]
            raw_title = rec[22:64]
        title = raw_title.split(b"\x00", 1)[0].decode("utf-8", errors="replace").strip()
        out.append({
            "bookHash": book_hash,
            "title": title,
            "totalSeconds": total_sec,
            "totalMinutes": total_sec // 60,
            "pagesRead": pages_read,
            "lastReadDay": last_day,
            "finished": bool(flags & 1),
            "progressPercent": pct,
            "rating": rating,
            "omnibusSubCount": omni_cnt,
            "omnibusDoneMask": omni_mask,
        })
    return out


def sync_ratings_to_calibre(
    records: list[dict],
    calibre_library: Path | None = None,
    calibredb_bin: str = "calibredb",
    runner=None,
    pending_path: Path = Path("sync/pending_ratings.json"),
) -> dict:
    """Push 1-5 star ratings from X4 to Calibre (normalized to Calibre's 0-10 scale).

    Fail-safe: if calibredb is missing or the Calibre DB is locked by GUI, logs a warning
    and writes pending ratings to pending_path without raising or aborting sync.
    """
    import subprocess
    run = runner or subprocess.run
    rated = [r for r in records if int(r.get("rating", 0)) in (1, 2, 3, 4, 5) and r.get("title")]
    if not rated:
        return {"updated": 0, "pending": 0, "status": "no_ratings"}

    base_cmd = [calibredb_bin]
    if calibre_library is not None:
        base_cmd += ["--with-library", str(calibre_library)]

    def queue_pending(items: list[dict], reason: str) -> dict:
        pending_path.parent.mkdir(parents=True, exist_ok=True)
        payload = {"reason": reason, "pending": items}
        pending_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8", newline="\n")
        print(f"WARN: Calibre rating sync deferred ({reason}); queued {len(items)} rating(s) -> {pending_path}",
              file=sys.stderr)
        return {"updated": 0, "pending": len(items), "status": reason}

    try:
        listed = run(
            base_cmd + ["list", "--fields", "id,title,authors", "--for-machine"],
            capture_output=True,
            text=True,
            timeout=30,
        )
    except FileNotFoundError:
        return queue_pending(rated, "calibredb_not_found")

    err_txt = (listed.stderr or "").lower()
    if listed.returncode != 0:
        if "another calibre" in err_txt or "locked" in err_txt:
            return queue_pending(rated, "calibre_db_locked")
        return queue_pending(rated, f"calibredb_list_failed_{listed.returncode}")

    try:
        lib_books = json.loads(listed.stdout or "[]")
    except json.JSONDecodeError:
        return queue_pending(rated, "calibredb_bad_json")

    by_title = {_norm_title(b.get("title", "")): b for b in lib_books if b.get("title")}
    updated = 0
    pending: list[dict] = []
    for rec in rated:
        match = by_title.get(_norm_title(rec["title"]))
        if not match:
            pending.append(rec)
            continue
        cal_rating = int(rec["rating"]) * 2  # X4 1..5 stars -> Calibre 2..10 scale
        res = run(
            base_cmd + ["set_metadata", str(match["id"]), "--field", f"rating:{cal_rating}"],
            capture_output=True,
            text=True,
            timeout=30,
        )
        res_err = (res.stderr or "").lower()
        if res.returncode != 0:
            if "another calibre" in res_err or "locked" in res_err:
                pending.extend(rated[rated.index(rec) :])
                return queue_pending(pending, "calibre_db_locked")
            pending.append(rec)
            continue
        updated += 1
        print(f"CALIBRE RATING: '{rec['title']}' -> {rec['rating']}* (rating:{cal_rating})")

    if pending:
        pending_path.parent.mkdir(parents=True, exist_ok=True)
        pending_path.write_text(json.dumps({"reason": "unmatched_or_failed", "pending": pending}, indent=2) + "\n",
                                encoding="utf-8", newline="\n")
    elif pending_path.is_file():
        pending_path.unlink()
    return {"updated": updated, "pending": len(pending), "status": "ok"}


def run_self_test() -> int:
    """Run offline self-test for dedupe, 32 KB highlights guard, deterministic schemas, and atomic rollback."""
    import tempfile
    # 1. Lossless dedupe check
    merged, added = merge_unique_lines(["- First", "- Second"], ["- Second", "- Third\r\n", "  ", "- First"])
    assert merged == ["- First", "- Second", "- Third"], f"Unexpected merged: {merged}"
    assert added == ["- Third"], f"Unexpected added: {added}"

    # 2. 32 KB overwrite guard + path-traversal filename check
    assert check_highlights_guard(0) is True
    assert check_highlights_guard(HIGHLIGHTS_GUARD_BYTES) is True
    assert check_highlights_guard(HIGHLIGHTS_GUARD_BYTES + 1) is False
    assert is_safe_remote_filename("deck1.rev") is True
    assert is_safe_remote_filename("../evil.rev") is False
    assert is_safe_remote_filename("sub/evil.rev") is False
    assert is_safe_remote_filename("sub\\evil.rev") is False

    # 3. Verify firmware patch still enforces the 32 KB guard, undo pill, and <10% battery write guards
    patch_path = Path("inkcards-x4c.patch")
    if patch_path.is_file():
        patch_text = patch_path.read_text(encoding="utf-8")
        assert "\x00" not in patch_text, "Literal NUL byte found in inkcards-x4c.patch"
        assert "32768" in patch_text and "kHighlightsPath" in patch_text, "Missing 32 KB highlights guard in patch"
        assert "HL UNDONE" in patch_text and "undoLastQuickHighlight" in patch_text, "Missing highlight undo guard"
        assert patch_text.count("getBatteryPercentage() < 10u") >= 8, "Missing <10% low-battery SD write guards"

    def make_valid_inkr_v2(last_day: int, streak: int) -> bytes:
        hdr = b"INKR" + struct.pack("<BBHIII", 2, 0, 0, last_day, streak, 0)
        crc = zlib.crc32(hdr) & 0xFFFFFFFF
        return hdr + struct.pack("<I", crc)

    def make_valid_rdst_v2(streak: int, best_streak: int, goal_min: int, fin_hash: int) -> bytes:
        buf = bytearray(252)
        buf[0:4] = b"RDST"
        buf[4] = 2
        buf[5] = 42
        struct.pack_into("<HHH", buf, 6, 3, 1, fin_hash & 0xFFFF)
        packed_streak = (streak & 0xFFFF) | ((best_streak & 0xFFFF) << 16)
        struct.pack_into("<IIIII", buf, 12, 120, 95, 20813, packed_streak, 12)
        title = b"Test Book"
        buf[46:46 + len(title)] = title
        struct.pack_into("<IIHI", buf, 110, 45, 2730, goal_min, 20)
        struct.pack_into("<IH", buf, 246, 95, (fin_hash >> 16) & 0xFFFF)
        crc = zlib.crc32(buf) & 0xFFFFFFFF
        return bytes(buf) + struct.pack("<I", crc)

    def make_valid_rdst_v3(streak: int, best_streak: int, goal_min: int, mins_30d: list[int], saved_day: int) -> bytes:
        buf = bytearray(316)
        buf[0:4] = b"RDST"
        buf[4] = 3
        buf[5] = 65
        struct.pack_into("<HHH", buf, 6, 4, 2, 0xBEEF)
        packed_streak = (streak & 0xFFFF) | ((best_streak & 0xFFFF) << 16)
        struct.pack_into("<IIIII", buf, 12, 320, 210, saved_day, packed_streak, 15)
        title = b"Dune"
        buf[46:46 + len(title)] = title
        struct.pack_into("<IIHI", buf, 110, 90, 5400, goal_min, 35)
        struct.pack_into("<IH", buf, 246, sum(mins_30d), 0xDEAD)
        struct.pack_into("<30H", buf, 252, *mins_30d)
        struct.pack_into("<I", buf, 312, saved_day)
        crc = zlib.crc32(buf) & 0xFFFFFFFF
        return bytes(buf) + struct.pack("<I", crc)

    def make_valid_bkld_v1(entries: list[tuple[int, int, int, int, int, int, bytes]]) -> bytes:
        buf = bytearray(12 + len(entries) * 64)
        buf[0:4] = b"BKLD"
        struct.pack_into("<BBHI", buf, 4, 1, 0, len(entries), 0)
        for idx, (bh, secs, pages, day, flags, pct, title) in enumerate(entries):
            off = 12 + idx * 64
            struct.pack_into("<IIIIBB", buf, off, bh, secs, pages, day, flags, pct)
            t = title[:43]
            buf[off + 20:off + 20 + len(t)] = t
        crc = zlib.crc32(buf) & 0xFFFFFFFF
        return bytes(buf) + struct.pack("<I", crc)

    # 4. Atomic snapshot + rollback + deterministic schema check + mock HTTP mid-sync failure drill
    with tempfile.TemporaryDirectory() as td:
        sync_dir = Path(td) / "sync"
        state_dir = sync_dir / "state"
        state_dir.mkdir(parents=True, exist_ok=True)
        orig_rev = make_valid_inkr_v2(100, 3)
        valid_rdst = make_valid_rdst_v2(3, 9, 0, 0xDEADBEEF)
        (state_dir / "deck1.rev").write_bytes(orig_rev)
        (state_dir / "reading_stats.rev").write_bytes(valid_rdst)
        (sync_dir / "highlights.md").write_text("- Keep me\n", encoding="utf-8", newline="\n")
        (sync_dir / "reading_progress.json").write_text('{"bookCount":0}\n', encoding="utf-8", newline="\n")

        snap = snapshot_local_sync(sync_dir, state_dir)
        # Simulate mid-sync corruption + stray partial file + new unrequested file
        (state_dir / "deck1.rev").write_bytes(b"CORRUPT")
        (state_dir / "reading_stats.rev").write_bytes(b"TRUNC")
        (state_dir / "new_partial.rev.tmp").write_bytes(b"PARTIAL")
        (sync_dir / "highlights.md").write_text("- Overwritten\n", encoding="utf-8", newline="\n")
        (sync_dir / "reading_progress.json").write_text('{"bookCount":9}\n', encoding="utf-8", newline="\n")
        (sync_dir / "inbox_digest.json").write_text("{}\n", encoding="utf-8")

        restored, removed = restore_from_snapshot(snap, sync_dir, state_dir)
        assert restored == 4 and removed == 2, f"Unexpected rollback counts: restored={restored} removed={removed}"
        assert (state_dir / "deck1.rev").read_bytes() == orig_rev
        assert (sync_dir / "highlights.md").read_text(encoding="utf-8") == "- Keep me\n"
        assert (sync_dir / "reading_progress.json").read_text(encoding="utf-8") == '{"bookCount":0}\n'
        assert not (state_dir / "new_partial.rev.tmp").exists()
        assert not (sync_dir / "inbox_digest.json").exists()

        # Verify deterministic digest schema (including oversized >32 KB flag)
        hl_dig = write_text_digest(sync_dir / "highlights.md", sync_dir / "highlights_digest.json", "highlights")
        assert hl_dig["schema"] == "x4c.digest.v1" and hl_dig["within32kGuard"] is True
        assert hl_dig["guardLimitBytes"] == HIGHLIGHTS_GUARD_BYTES and hl_dig["uniqueCount"] == 1
        oversized_md = sync_dir / "oversized_highlights.md"
        oversized_md.write_text("- line\n" * 5000, encoding="utf-8", newline="\n")
        over_dig = write_text_digest(oversized_md, sync_dir / "oversized_digest.json", "highlights")
        assert over_dig["byteSize"] > HIGHLIGHTS_GUARD_BYTES and over_dig["within32kGuard"] is False
        in_dig = write_text_digest(sync_dir / "inbox_notes.txt", sync_dir / "inbox_digest.json", "inbox_notes")
        assert in_dig["schema"] == "x4c.digest.v1" and in_dig["count"] == 0
        st_dig = write_study_status(state_dir, sync_dir / "study_status.json")
        assert st_dig["schema"] == "x4c.study_status.v1" and "reading" in st_dig
        rd = st_dig["reading"]
        assert rd is not None and rd["crcOk"] is True
        assert rd["streakDays"] == 3 and rd["bestStreakDays"] == 9, f"Bad streak decode: {rd}"
        assert rd["dailyGoalMinutes"] == 60, f"Bad default goal: {rd}"
        assert rd["lastFinishedBookHash"] == 0xDEADBEEF, f"Bad finHash decode: {rd}"

        # Verify RDST v3 (minsPerDay30 + lastKnownEpochDay) and BKLD v1 (books_stats.rev)
        mins30 = [10 if i % 2 == 0 else 25 for i in range(30)]
        rdst_v3_path = state_dir / "rdst_v3_test.rev"
        rdst_v3_path.write_bytes(make_valid_rdst_v3(5, 12, 60, mins30, 20814))
        rd3 = parse_reading_stats(rdst_v3_path)
        assert rd3 is not None and rd3["version"] == 3 and rd3["crcOk"] is True
        assert rd3["monthlyMinutes"] == sum(mins30), f"Bad v3 rolling sum: {rd3}"
        assert rd3["lastKnownEpochDay"] == 20814 and rd3["minsPerDay30"] == mins30
        bkld_path = state_dir / "books_stats.rev"
        bkld_path.write_bytes(make_valid_bkld_v1([
            (0x12345678, 3660, 120, 20814, 1, 100, b"Dune"),
        ]))
        bl = parse_books_stats(bkld_path)
        assert bl is not None and bl["crcOk"] is True and bl["recordCount"] == 1
        assert bl["books"][0]["bookHash"] == 0x12345678 and bl["books"][0]["finished"] is True
        assert bl["books"][0]["totalMinutes"] == 61 and bl["books"][0]["title"] == "Dune"
        st_dig2 = write_study_status(state_dir, sync_dir / "study_status.json")
        assert st_dig2["deckStateCount"] == 1 and st_dig2["bookLedger"]["recordCount"] == 1
        rdst_v3_path.unlink(missing_ok=True)
        bkld_path.unlink(missing_ok=True)

        # 5. Live mock HTTP --all --snapshot mid-sync failure drill (HTTP 500 on highlights.md)
        import http.server
        import subprocess
        import threading

        new_rev = make_valid_inkr_v2(101, 4)
        bad_rev = bytearray(new_rev)
        bad_rev[-1] ^= 0xFF
        mode = {"corrupt_rev": False}

        class FaultHandler(http.server.BaseHTTPRequestHandler):
            def log_message(self, fmt, *args):
                return

            def do_GET(self):
                parsed = urllib.parse.urlparse(self.path)
                qs = urllib.parse.parse_qs(parsed.query)
                p = qs.get("path", [""])[0]
                if parsed.path == "/api/files" and p == "/inkcards/state":
                    body = json.dumps([{"name": "deck1.rev", "size": len(new_rev), "isDirectory": False}]).encode()
                elif parsed.path == "/api/files" and p == "/sync":
                    body = json.dumps([{"name": "highlights.md", "size": 40, "isDirectory": False}]).encode()
                elif parsed.path == "/download" and p == "/inkcards/state/deck1.rev":
                    body = bytes(bad_rev) if mode["corrupt_rev"] else new_rev
                elif parsed.path == "/download" and p == "/sync/highlights.md":
                    self.send_response(500)
                    self.end_headers()
                    return
                else:
                    self.send_response(404)
                    self.end_headers()
                    return
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        srv = http.server.HTTPServer(("127.0.0.1", 0), FaultHandler)
        port = srv.server_address[1]
        th = threading.Thread(target=srv.serve_forever, daemon=True)
        th.start()
        try:
            mock_cwd = Path(td) / "cli"
            mock_state = mock_cwd / "sync" / "state"
            mock_state.mkdir(parents=True, exist_ok=True)
            (mock_state / "deck1.rev").write_bytes(orig_rev)
            (mock_cwd / "sync" / "highlights.md").write_text("- Original\n", encoding="utf-8", newline="\n")
            proc = subprocess.run(
                [sys.executable, str(Path(__file__).resolve()), "--ip", "127.0.0.1", "--port", str(port), "--all", "--snapshot"],
                cwd=mock_cwd,
                capture_output=True,
                text=True,
                timeout=15,
            )
            assert proc.returncode != 0, f"Expected non-zero exit on mid-sync HTTP 500, got {proc.returncode}"
            assert "SYNC FAILURE REPORT" in proc.stderr and "ROLLBACK" in proc.stderr, f"Missing rollback report: {proc.stderr}"
            assert (mock_state / "deck1.rev").read_bytes() == orig_rev, "deck1.rev was not rolled back!"
            assert (mock_cwd / "sync" / "highlights.md").read_text(encoding="utf-8") == "- Original\n"

            # 6. Corrupt HTTP-200 .rev must be rejected without touching local deck1.rev
            mode["corrupt_rev"] = True
            proc2 = subprocess.run(
                [sys.executable, str(Path(__file__).resolve()), "--ip", "127.0.0.1", "--port", str(port), "--pull-state"],
                cwd=mock_cwd,
                capture_output=True,
                text=True,
                timeout=15,
            )
            assert proc2.returncode != 0 and "Rejected corrupt remote" in proc2.stderr, f"Corrupt .rev not rejected: {proc2.stderr}"
            assert (mock_state / "deck1.rev").read_bytes() == orig_rev, "Corrupt .rev overwrote local deck1.rev!"
        finally:
            srv.shutdown()
            srv.server_close()

    # 7. Calibre rating sync self-test (BKLD v2 parse + success + locked-DB + missing calibredb)
    with tempfile.TemporaryDirectory() as td2:
        hdr = b"BKLD" + bytes([2, 0]) + struct.pack("<H", 1) + struct.pack("<I", 0)
        title_b = b"Dune".ljust(42, b"\x00")
        body = struct.pack("<IIIIBBBBH", 0x12345678, 3600, 120, 20820, 3, 100, 5, 0, 0) + title_b
        assert len(body) == 64
        crc = zlib.crc32(hdr + body) & 0xFFFFFFFF
        bkld_bytes = hdr + body + struct.pack("<I", crc)
        parsed = parse_book_ledger_bytes(bkld_bytes)
        assert len(parsed) == 1 and parsed[0]["rating"] == 5 and parsed[0]["title"] == "Dune"

        # Verify BKLD v2 validation & write_study_status integration
        ok_v2, reason_v2 = _validate_rev_bytes("books_stats.rev", bkld_bytes, len(bkld_bytes))
        assert ok_v2 and reason_v2 == "ok", f"BKLD v2 validation failed: {reason_v2}"
        v2_state = Path(td2) / "state"
        v2_state.mkdir(parents=True, exist_ok=True)
        (v2_state / "books_stats.rev").write_bytes(bkld_bytes)
        v2_status = write_study_status(v2_state, Path(td2) / "study_status.json")
        assert v2_status["bookLedger"]["version"] == 2 and v2_status["bookLedger"]["crcOk"] is True
        assert v2_status["bookLedger"]["books"][0]["rating"] == 5

        # Verify stale-pull guard refuses overwriting newer local BKLD v2 unless --force is passed
        import http.server
        import subprocess
        import threading
        older_body = struct.pack("<IIIIBBBBH", 0x12345678, 1800, 60, 20810, 1, 50, 4, 0, 0) + title_b
        older_crc = zlib.crc32(hdr + older_body) & 0xFFFFFFFF
        older_bkld = hdr + older_body + struct.pack("<I", older_crc)

        class StalePullHandler(http.server.BaseHTTPRequestHandler):
            def log_message(self, fmt, *args):
                return

            def do_GET(self):
                parsed_url = urllib.parse.urlparse(self.path)
                qs = urllib.parse.parse_qs(parsed_url.query)
                p = qs.get("path", [""])[0]
                if parsed_url.path == "/api/files" and p == "/inkcards/state":
                    body_j = json.dumps([{"name": "books_stats.rev", "isDirectory": False, "size": len(older_bkld)}]).encode()
                    self.send_response(200)
                    self.end_headers()
                    self.wfile.write(body_j)
                elif parsed_url.path == "/download" and p == "/inkcards/state/books_stats.rev":
                    self.send_response(200)
                    self.end_headers()
                    self.wfile.write(older_bkld)
                else:
                    self.send_response(404)
                    self.end_headers()

        sp_srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), StalePullHandler)
        sp_port = sp_srv.server_address[1]
        sp_thread = threading.Thread(target=sp_srv.serve_forever, daemon=True)
        sp_thread.start()
        try:
            sp_cwd = Path(td2) / "stale_cwd"
            sp_state = sp_cwd / "sync" / "state"
            sp_state.mkdir(parents=True, exist_ok=True)
            (sp_state / "books_stats.rev").write_bytes(bkld_bytes)
            r_refuse = subprocess.run(
                [sys.executable, str(Path(__file__).resolve()), "--ip", "127.0.0.1", "--port", str(sp_port), "--pull-state"],
                cwd=sp_cwd, capture_output=True, text=True, timeout=15,
            )
            assert r_refuse.returncode != 0 and "Refusing stale pull" in r_refuse.stderr, f"Stale pull not refused: {r_refuse.stderr}"
            assert (sp_state / "books_stats.rev").read_bytes() == bkld_bytes
            r_force = subprocess.run(
                [sys.executable, str(Path(__file__).resolve()), "--ip", "127.0.0.1", "--port", str(sp_port), "--pull-state", "--force"],
                cwd=sp_cwd, capture_output=True, text=True, timeout=15,
            )
            assert r_force.returncode == 0, f"--force stale pull failed: {r_force.stderr}"
            assert (sp_state / "books_stats.rev").read_bytes() == older_bkld
            assert (sp_state / "books_stats.rev.bak").read_bytes() == bkld_bytes
        finally:
            sp_srv.shutdown()
            sp_srv.server_close()

        class MockProc:
            def __init__(self, rc: int, stdout: str = "", stderr: str = ""):
                self.returncode, self.stdout, self.stderr = rc, stdout, stderr

        calls: list[list[str]] = []
        def ok_runner(cmd, **kw):
            calls.append(list(cmd))
            if "list" in cmd:
                return MockProc(0, json.dumps([{"id": 42, "title": "Dune", "authors": "Frank Herbert"}]))
            return MockProc(0, "", "")

        p_file = Path(td2) / "pending_ratings.json"
        r_ok = sync_ratings_to_calibre(parsed, runner=ok_runner, pending_path=p_file)
        assert r_ok["updated"] == 1 and r_ok["pending"] == 0 and any("rating:10" in " ".join(c) for c in calls)

        def lock_runner(cmd, **kw):
            return MockProc(1, "", "Another calibre program such as calibre-server.exe is running")

        r_lock = sync_ratings_to_calibre(parsed, runner=lock_runner, pending_path=p_file)
        assert r_lock["updated"] == 0 and r_lock["pending"] == 1 and r_lock["status"] == "calibre_db_locked"
        assert p_file.is_file()

        def missing_runner(cmd, **kw):
            raise FileNotFoundError("calibredb not found")

        r_miss = sync_ratings_to_calibre(parsed, runner=missing_runner, pending_path=p_file)
        assert r_miss["updated"] == 0 and r_miss["pending"] == 1 and r_miss["status"] == "calibredb_not_found"

    print("SELF-TEST OK: dedupe, 32 KB guard, path safety, <10% batt guards, CRC pull gate, mock-HTTP rollback, Calibre rating sync & schemas verified")
    return 0


def verify_repo_integrity(manifest_path: Path, patch_path: Path) -> int:
    """Verify release_manifest.json matches inkcards-x4c.patch and invariants hold."""
    if not manifest_path.is_file() or not patch_path.is_file():
        return 0
    import re
    data = patch_path.read_bytes()
    if b"\x00" in data:
        print("  MANIFEST MISMATCH [nulBytes]: literal NUL bytes found in patch")
        return 1
    if b"\r" in data:
        print("  MANIFEST MISMATCH [crlfBytes]: CR bytes found in patch")
        return 1
    text = data.decode("utf-8")
    lines = text.splitlines()
    files = [l.split()[2] for l in lines if l.startswith("diff --git ")]
    hunks = [l for l in lines if l.startswith("@@ ")]
    safe_closes = [l for l in lines if re.search(r"\bsafeClose\(", l) and "void safeClose" not in l]
    raw_closes = [l for l in lines if l.startswith("+") and not l.startswith("+++") and ".close(" in l and not re.match(r"^\+\s*//", l)]
    added = [l[1:] for l in lines if l.startswith("+") and not l.startswith("+++")]
    big_arrays = [l for l in added if re.search(r"constexpr\s+uint8_t\s+\w+\[\s*(\d{4,})\s*\]", l)]
    actual_sha = hashlib.sha256(data).hexdigest()

    m = json.loads(manifest_path.read_text(encoding="utf-8"))
    pm = m.get("patch", {})
    errs = 0
    checks = [
        ("bytes", pm.get("bytes"), len(data)),
        ("sha256", pm.get("sha256"), actual_sha),
        ("files", pm.get("files"), len(files)),
        ("hunks", pm.get("hunks"), len(hunks)),
        ("safeCloseCalls", pm.get("safeCloseCalls"), len(safe_closes)),
        ("rawCloseCalls", 0, len(raw_closes)),
        ("largeEmbeddedArrays", 0, len(big_arrays)),
    ]
    for k, exp, got in checks:
        if exp != got:
            print(f"  MANIFEST MISMATCH [{k}]: expected={exp} actual={got}")
            errs += 1
    for req_key in ("sdScreensaversDark", "sdHomeLeaf", "sleepSlots", "rollbackFirmware", "refsheets", "docs"):
        if req_key not in m:
            print(f"  MANIFEST MISMATCH [missingKey]: {req_key}")
            errs += 1
    if isinstance(m.get("sdScreensaversDark"), dict) and "home_leaf.bin" not in m["sdScreensaversDark"]:
        print("  MANIFEST MISMATCH [sdScreensaversDark]: missing home_leaf.bin")
        errs += 1
    if isinstance(m.get("sdHomeLeaf"), dict):
        for pol in ("dark", "light"):
            if pol not in m["sdHomeLeaf"]:
                print(f"  MANIFEST MISMATCH [sdHomeLeaf]: missing {pol}")
                errs += 1
    if "sdScreensaversLight" in m:
        print("  MANIFEST MISMATCH [deprecatedKey]: sdScreensaversLight must be removed in v11.0")
        errs += 1
    if errs == 0:
        print(f"MANIFEST OK: {len(files)} files, {len(hunks)} hunks, {len(safe_closes)} safeClose(), 0 raw .close(), 0 large arrays")
    return 1 if errs > 0 else 0


def verify_sd_drive(sd_root: Path, assets_root: Path) -> int:
    """Hash D:\\ against dist/sd_assets/ and verify release_manifest.json in one pass."""
    errors = verify_repo_integrity(Path("release_manifest.json"), Path("inkcards-x4c.patch"))
    if not sd_root.exists():
        print(f"SD VERIFY: {sd_root} is not mounted (skipped).")
        return 1 if errors > 0 else 0
    local_dark = assets_root / "screensavers"
    sd_dark = sd_root / "screensavers"
    ok = 0
    for s in range(1, 13):
        lp = local_dark / f"slot{s}.bin"
        sp = sd_dark / f"slot{s}.bin"
        if not lp.is_file() or not sp.is_file():
            print(f"  MISSING CANONICAL slot{s}.bin")
            errors += 1
            continue
        lh = hashlib.sha256(lp.read_bytes()).hexdigest()
        sh = hashlib.sha256(sp.read_bytes()).hexdigest()
        if lp.stat().st_size == 48000 and sp.stat().st_size == 48000 and lh == sh:
            ok += 1
        else:
            print(f"  MISMATCH CANONICAL slot{s}.bin ({sp.stat().st_size} B)")
            errors += 1
    print(f"SD CANONICAL SLOTS: {ok}/12 verified")
    stale_light = sorted((sd_root / "screensavers" / "light").glob("slot*.bin")) if (sd_root / "screensavers" / "light").is_dir() else []
    if stale_light:
        print(f"  STALE LIGHT SLOTS ON SD: {[p.name for p in stale_light]}")
        errors += len(stale_light)
    else:
        print("SD LIGHT SLOTS: 0 stale (clean)")
    for label, sub in (("DARK", "screensavers"), ("LIGHT", "screensavers/light")):
        lp_leaf = assets_root / sub / "home_leaf.bin"
        sp_leaf = sd_root / sub / "home_leaf.bin"
        if not lp_leaf.is_file() or not sp_leaf.is_file():
            print(f"  MISSING {label} home_leaf.bin")
            errors += 1
        elif lp_leaf.stat().st_size == 7952 and sp_leaf.stat().st_size == 7952 and \
                hashlib.sha256(lp_leaf.read_bytes()).hexdigest() == hashlib.sha256(sp_leaf.read_bytes()).hexdigest():
            print(f"SD {label} LEAF: OK (7952 B)")
        else:
            print(f"  MISMATCH {label} home_leaf.bin ({sp_leaf.stat().st_size} B)")
            errors += 1
    ref_local = assets_root / "refsheets"
    if ref_local.is_dir():
        ref_ok = 0
        ref_files = sorted(ref_local.glob("*.bin"))
        for lp in ref_files:
            sp = sd_root / "refsheets" / lp.name
            if sp.is_file() and sp.stat().st_size == lp.stat().st_size and \
                    hashlib.sha256(sp.read_bytes()).hexdigest() == hashlib.sha256(lp.read_bytes()).hexdigest():
                ref_ok += 1
            else:
                print(f"  MISMATCH REFSHEET {lp.name}")
                errors += 1
        print(f"SD REFSHEETS: {ref_ok}/{len(ref_files)} verified")
    lp_doc = assets_root / "inkcards" / "docs" / "user_manual.epub"
    if lp_doc.is_file():
        sp_doc = sd_root / "inkcards" / "docs" / "user_manual.epub"
        if sp_doc.is_file() and sp_doc.stat().st_size == lp_doc.stat().st_size and \
                hashlib.sha256(sp_doc.read_bytes()).hexdigest() == hashlib.sha256(lp_doc.read_bytes()).hexdigest():
            print(f"SD USER MANUAL: OK ({sp_doc.stat().st_size} B)")
        else:
            print("  MISMATCH USER MANUAL inkcards/docs/user_manual.epub")
            errors += 1
    f_manifest = assets_root / "fonts" / "manifest.json"
    if f_manifest.is_file():
        meta = json.loads(f_manifest.read_text(encoding="utf-8"))
        f_ok = 0
        for entry in meta.get("fonts", []):
            fp = sd_root / "Fonts" / entry["name"]
            if fp.is_file() and fp.stat().st_size == entry["bytes"]:
                exp_sha = entry.get("sha256")
                if exp_sha:
                    got_sha = hashlib.sha256(fp.read_bytes()).hexdigest()
                    if got_sha != exp_sha:
                        print(f"  FONT SHA MISMATCH: {entry['name']}")
                        errors += 1
                        continue
                f_ok += 1
            else:
                print(f"  FONT WARN: {entry['name']}")
                errors += 1
        print(f"SD FONTS: {f_ok}/{len(meta.get('fonts', []))} verified")
    return 1 if errors > 0 else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Two-way Wi-Fi sync for X4C Study OS.")
    parser.add_argument("--ip", default=None, help="Xteink X4 Classic IP address shown in File Transfer mode")
    parser.add_argument("--port", type=int, default=80, help="HTTP port (default: 80)")
    parser.add_argument("--decks", action="store_true", help="Upload decks/*.deck to /inkcards")
    parser.add_argument("--books", type=Path, default=None, help="Folder to scan recursively for .epub -> /Books")
    parser.add_argument("--pull-state", action="store_true", help="Pull /inkcards/state/*.rev -> sync/state/ & study_status.json")
    parser.add_argument("--pull-reading", action="store_true", help="Export CrossPoint reading progress -> sync/reading_progress.json")
    parser.add_argument("--pull-inbox", action="store_true", help="Merge /sync/inbox_notes.txt -> sync/inbox_notes.txt (non-destructive)")
    parser.add_argument("--pull-highlights", action="store_true", help="Merge /sync/highlights.md -> sync/highlights.md (non-destructive)")
    parser.add_argument("--all", action="store_true", help="Run --pull-inbox, --pull-highlights, and --pull-state together")
    parser.add_argument("--verify", action="store_true", help="Verify D:\\ SD assets against dist/sd_assets/ via SHA-256")
    parser.add_argument("--sync", action="store_true", help="Sync built-in SD assets (e.g. user_manual.epub) to --sd-root")
    parser.add_argument("--sync-ratings", action="store_true", help="Push 1-5* book ratings from books_stats.rev to Calibre")
    parser.add_argument("--calibre-library", type=Path, default=None, help="Optional Calibre library path for --sync-ratings")
    parser.add_argument("--sd-root", type=Path, default=Path("D:/"), help="SD card mount root for --verify/--sync (default: D:/)")
    parser.add_argument("--snapshot", action="store_true", help="Save timestamped backup snapshot under sync/backups/")
    parser.add_argument("--self-test", action="store_true", help="Run offline self-test for dedupe, 32 KB guard, rollback & schemas")
    parser.add_argument("--summarize-local", action="store_true", help="Build sync/study_status.json from local sync/state/*.rev (offline)")
    parser.add_argument("--state-dir", type=Path, default=Path("sync/state"))
    parser.add_argument("--dry-run", action="store_true", help="Show planned actions without modifying device")
    parser.add_argument("--force", action="store_true", help="Allow --pull-state to overwrite newer local state with older remote state")
    args = parser.parse_args()

    if args.self_test:
        return run_self_test()

    if args.sync_ratings and not args.ip:
        ledger_path = args.state_dir / "books_stats.rev"
        if not ledger_path.is_file():
            ledger_path = args.sd_root / "inkcards" / "state" / "books_stats.rev"
        if not ledger_path.is_file():
            print(f"WARN: books_stats.rev not found at {ledger_path}; skipping rating sync.", file=sys.stderr)
            return 0
        recs = parse_book_ledger_bytes(ledger_path.read_bytes())
        sync_ratings_to_calibre(recs, calibre_library=args.calibre_library)
        return 0

    if args.sync:
        if not args.sd_root.exists():
            print(f"SD SYNC: {args.sd_root} is not mounted.", file=sys.stderr)
            return 1
        src_doc = Path("dist/sd_assets/inkcards/docs/user_manual.epub")
        if src_doc.is_file():
            dst_doc = args.sd_root / "inkcards" / "docs" / "user_manual.epub"
            dst_doc.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src_doc, dst_doc)
            print(f"Synced {src_doc} -> {dst_doc} ({dst_doc.stat().st_size} B)")
        if not (args.verify or args.ip or args.summarize_local or args.snapshot):
            return 0

    if args.verify:
        rc = verify_sd_drive(args.sd_root, Path("dist/sd_assets"))
        if not (args.ip or args.summarize_local or args.snapshot):
            return rc

    if args.snapshot and not (args.ip or args.summarize_local):
        snapshot_local_sync(Path("sync"), args.state_dir)
        return 0

    if args.summarize_local:
        if args.snapshot:
            snapshot_local_sync(Path("sync"), args.state_dir)
        summary = write_study_status(args.state_dir, Path("sync/study_status.json"))
        write_text_digest(Path("sync/highlights.md"), Path("sync/highlights_digest.json"), "highlights")
        write_text_digest(Path("sync/inbox_notes.txt"), Path("sync/inbox_digest.json"), "inbox_notes")
        print(f"Wrote sync/study_status.json ({summary['deckStateCount']} deck(s), streak={summary['maxStreakDays']}d)")
        if not args.ip:
            return 0

    if args.all:
        args.pull_state = True
        args.pull_inbox = True
        args.pull_highlights = True

    if not args.ip:
        parser.error("--ip is required unless using --summarize-local alone")

    if not (args.decks or args.books is not None or args.pull_state or args.pull_reading or args.pull_inbox or args.pull_highlights):
        parser.error("Specify at least one of --decks, --books, --pull-state, --pull-reading, --pull-inbox, or --pull-highlights")

    base_url = f"http://{args.ip}:{args.port}"
    total_up = total_skip = total_fail = total_bytes = 0

    if args.decks:
        u, s, f, b = sync_batch(base_url, "/inkcards", sorted(Path("decks").glob("*.deck")), args.dry_run)
        total_up += u; total_skip += s; total_fail += f; total_bytes += b

    if args.books is not None:
        if not args.books.exists():
            print(f"ERROR: books folder does not exist: {args.books}", file=sys.stderr)
            return 1
        seen: set[str] = set()
        epubs: list[Path] = []
        for p in sorted(args.books.rglob("*.epub")):
            if p.is_file() and p.name not in seen:
                seen.add(p.name)
                epubs.append(p)
        u, s, f, b = sync_batch(base_url, "/Books", epubs, args.dry_run)
        total_up += u; total_skip += s; total_fail += f; total_bytes += b

    rev_updated = 0
    notes_added = 0
    hl_added = 0
    sync_root = Path("sync")
    lock_cm = nullcontext() if args.dry_run else sync_lock(sync_root / ".sync.lock")
    with lock_cm:
        snap_dir: Path | None = None
        if not args.dry_run and (args.snapshot or args.pull_state or args.pull_inbox or args.pull_highlights or args.pull_reading):
            snap_dir = snapshot_local_sync(sync_root, args.state_dir)

        try:
            if args.pull_state:
                rev_updated = pull_rev_state(base_url, args.state_dir, sync_root / "study_status.json", args.dry_run, force=args.force)

            if args.pull_reading:
                pull_reading_progress(base_url, sync_root / "reading_progress.json", args.dry_run)

            if args.pull_inbox:
                notes_added = pull_inbox_notes(base_url, sync_root / "inbox_notes.txt", args.dry_run)
                if not args.dry_run:
                    write_text_digest(sync_root / "inbox_notes.txt", sync_root / "inbox_digest.json", "inbox_notes")

            if args.pull_highlights:
                hl_added = pull_highlights(base_url, sync_root / "highlights.md", args.dry_run)
                if not args.dry_run:
                    write_text_digest(sync_root / "highlights.md", sync_root / "highlights_digest.json", "highlights")
        except Exception as exc:
            print(f"SYNC FAILURE REPORT: {exc}", file=sys.stderr)
            if snap_dir is not None:
                restore_from_snapshot(snap_dir, sync_root, args.state_dir)
            return 1

    if args.all:
        print(f"SYNC SUMMARY: +{notes_added} notes, +{hl_added} highlights, {rev_updated} rev updated")
    print(f"\nSummary: uploaded={total_up} ({total_bytes:,} B), skipped={total_skip}, failed={total_fail}")
    return 1 if total_fail > 0 else 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
