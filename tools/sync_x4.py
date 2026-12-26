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
from datetime import datetime, timezone
import json
import hashlib
from pathlib import Path
import struct
import sys
import urllib.error
import urllib.parse
import urllib.request
import uuid
import zlib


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
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(data)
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
    """Parse RDST v1 (128 B) or v2 (256 B) binary reading telemetry store (+ CRC32)."""
    data = rev_path.read_bytes()
    if len(data) not in (128, 256) or data[:4] != b"RDST":
        return None
    version = data[4]
    if (len(data) == 128 and version != 1) or (len(data) == 256 and version != 2):
        return None
    payload_len = 124 if version == 1 else 252
    actual_crc = zlib.crc32(data[:payload_len]) & 0xFFFFFFFF
    (stored_crc,) = struct.unpack_from("<I", data, payload_len)
    if actual_crc != stored_crc:
        return {"file": rev_path.name, "error": "crc_mismatch"}
    last_pct = data[5]
    books_started, books_finished = struct.unpack_from("<HH", data, 6)
    total_pages, total_minutes, last_day, streak_days, today_pages = struct.unpack_from("<IIIII", data, 12)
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
    daily_goal_minutes = 20
    today_minutes = 0

    if version == 2:
        (daily_goal_minutes,) = struct.unpack_from("<H", data, 118)
        if daily_goal_minutes == 0:
            daily_goal_minutes = 20
        (today_minutes,) = struct.unpack_from("<I", data, 120)
        mins_7d = list(struct.unpack_from("<7H", data, 124))
        pages_30d = list(struct.unpack_from("<30H", data, 138))
        yr_pages_12 = list(struct.unpack_from("<12H", data, 198))
        yr_mins_12 = list(struct.unpack_from("<12H", data, 222))
        (monthly_minutes,) = struct.unpack_from("<I", data, 246)
        weekly_minutes = sum(mins_7d)
        monthly_pages = sum(pages_30d)
        yearly_pages = sum(yr_pages_12)
        yearly_minutes = sum(yr_mins_12)

    return {
        "file": rev_path.name,
        "version": version,
        "crcOk": True,
        "booksStarted": books_started,
        "booksFinished": books_finished,
        "totalPages": total_pages,
        "totalMinutes": total_minutes,
        "todayPages": today_pages,
        "todayMinutes": today_minutes,
        "dailyGoalMinutes": daily_goal_minutes,
        "lastReadDay": last_day,
        "streakDays": streak_days,
        "weeklyPages": weekly_pages,
        "weeklyMinutes": weekly_minutes,
        "monthlyPages": monthly_pages,
        "monthlyMinutes": monthly_minutes,
        "yearlyPages": yearly_pages,
        "yearlyMinutes": yearly_minutes,
        "pagesPerDay7": pages_7d,
        "lastBookTitle": title,
        "lastBookPercent": last_pct,
        "lastBookMinutes": last_book_mins,
        "lastBookSeconds": last_book_secs,
        "lastBookDuration": last_book_dur,
    }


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
    for rev in sorted(state_dir.glob("*.rev")):
        if rev.name == "reading_stats.rev":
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
        "generatedAt": datetime.now(timezone.utc).isoformat(),
        "deckStateCount": len(decks),
        "maxStreakDays": max_streak,
        "totalCardsTracked": total_tracked,
        "totalDue": total_due,
        "totalMastered": total_mastered,
        "decks": decks,
        "reading": reading,
    }
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8", newline="\n")
    return payload


def pull_rev_state(base_url: str, state_dir: Path, status_out: Path, dry_run: bool) -> int:
    remote = list_remote_files(base_url, "/inkcards/state")
    if not remote:
        print("No remote /inkcards/state files found.")
        return 0
    pulled = 0
    conflicts = 0
    for name, size in sorted(remote.items()):
        if not name.endswith(".rev"):
            continue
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
        # Preserve prior local .rev as .rev.bak before overwriting when remote differs.
        tmp_dest = dest.with_suffix(".rev.tmp")
        got = download_file(base_url, f"/inkcards/state/{name}", tmp_dest)
        if dest.is_file():
            old_bytes = dest.read_bytes()
            new_bytes = tmp_dest.read_bytes()
            if old_bytes == new_bytes:
                tmp_dest.unlink(missing_ok=True)
                print(f"SKIP   /inkcards/state/{name} ({got:,} B, identical)")
                continue
            dest.with_suffix(".rev.bak").write_bytes(old_bytes)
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
    incoming = [ln.rstrip("\r\n") for ln in raw.decode("utf-8", errors="replace").splitlines() if ln.strip()]
    existing: list[str] = []
    seen: set[str] = set()
    if out_path.is_file():
        for ln in out_path.read_text(encoding="utf-8", errors="replace").splitlines():
            clean = ln.rstrip("\r\n")
            if clean.strip():
                existing.append(clean)
                seen.add(clean)
    added = [ln for ln in incoming if ln not in seen]
    if added:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        merged = existing + added
        out_path.write_text("\n".join(merged) + "\n", encoding="utf-8", newline="\n")
    print(f"INBOX  /sync/inbox_notes.txt -> {out_path}: +{len(added)} new note(s) ({len(existing)} preserved)")
    return len(added)


def pull_highlights(base_url: str, out_path: Path, dry_run: bool) -> int:
    """Append unique Markdown bullets from /sync/highlights.md without clobbering local notes."""
    remote = list_remote_files(base_url, "/sync") or {}
    if "highlights.md" not in remote:
        print("No remote /sync/highlights.md found.")
        return 0
    if dry_run:
        print(f"WOULD PULL /sync/highlights.md ({remote['highlights.md']:,} B) -> {out_path} (append unique lines)")
        return 1
    raw = http_bytes(f"{base_url}/download?{urllib.parse.urlencode({'path': '/sync/highlights.md'})}")
    incoming = [ln.rstrip("\r\n") for ln in raw.decode("utf-8", errors="replace").splitlines() if ln.strip()]
    existing: list[str] = []
    seen: set[str] = set()
    if out_path.is_file():
        for ln in out_path.read_text(encoding="utf-8", errors="replace").splitlines():
            clean = ln.rstrip("\r\n")
            if clean.strip():
                existing.append(clean)
                seen.add(clean)
    added = [ln for ln in incoming if ln not in seen]
    if added:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        merged = existing + added
        out_path.write_text("\n".join(merged) + "\n", encoding="utf-8", newline="\n")
    print(f"HIGHLIGHTS /sync/highlights.md -> {out_path}: +{len(added)} new bullet(s) ({len(existing)} preserved)")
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
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8", newline="\n")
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
    """Emit a clean JSON digest for pulled highlights.md or inbox_notes.txt."""
    lines = []
    if src_path.is_file():
        lines = [ln.strip() for ln in src_path.read_text(encoding="utf-8", errors="replace").splitlines() if ln.strip()]
    payload = {
        "generatedAt": datetime.now(timezone.utc).isoformat(),
        "kind": kind,
        "count": len(lines),
        "items": lines,
    }
    out_json.parent.mkdir(parents=True, exist_ok=True)
    out_json.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8", newline="\n")
    return payload


def snapshot_local_sync(sync_dir: Path) -> Path | None:
    """Save a timestamped backup snapshot of local state/notes/highlights."""
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    snap = sync_dir / "backups" / stamp
    copied = 0
    for rel in ("state", "highlights.md", "inbox_notes.txt", "study_status.json"):
        src = sync_dir / rel
        if src.is_dir():
            for f in sorted(src.glob("*.rev")):
                dst = snap / "state" / f.name
                dst.parent.mkdir(parents=True, exist_ok=True)
                dst.write_bytes(f.read_bytes())
                copied += 1
        elif src.is_file():
            dst = snap / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(src.read_bytes())
            copied += 1
    if copied == 0:
        return None
    print(f"BACKUP -> {snap} ({copied} file(s))")
    return snap


def verify_repo_integrity(manifest_path: Path, patch_path: Path) -> int:
    """Verify release_manifest.json matches inkcards-x4c.patch and invariants hold."""
    if not manifest_path.is_file() or not patch_path.is_file():
        return 0
    import re
    data = patch_path.read_bytes()
    text = data.decode("utf-8")
    lines = text.splitlines()
    files = [l.split()[2] for l in lines if l.startswith("diff --git ")]
    hunks = [l for l in lines if l.startswith("@@ ")]
    safe_closes = [l for l in lines if re.search(r"\bsafeClose\(", l) and "void safeClose" not in l]
    raw_closes = [l for l in lines if ".close(" in l and not re.match(r"^\+\s*//", l) and not l.startswith("-")]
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
    if errs == 0:
        print(f"MANIFEST OK: {len(files)} files, {len(hunks)} hunks, {len(safe_closes)} safeClose(), 0 raw .close(), 0 large arrays")
    return 1 if errs > 0 else 0


def verify_sd_drive(sd_root: Path, assets_root: Path) -> int:
    """Hash D:\\ against dist/sd_assets/ and verify release_manifest.json in one pass."""
    errors = verify_repo_integrity(Path("release_manifest.json"), Path("inkcards-x4c.patch"))
    if not sd_root.exists():
        print(f"SD VERIFY: {sd_root} is not mounted (skipped).")
        return 1 if errors > 0 else 0
    for label, sub in (("DARK", "screensavers"), ("LIGHT", "screensavers/light")):
        local_dir = assets_root / sub
        sd_dir = sd_root / sub
        ok = 0
        for s in range(1, 11):
            lp = local_dir / f"slot{s}.bin"
            sp = sd_dir / f"slot{s}.bin"
            if not lp.is_file() or not sp.is_file():
                print(f"  MISSING {label} slot{s}.bin")
                errors += 1
                continue
            lh = hashlib.sha256(lp.read_bytes()).hexdigest()
            sh = hashlib.sha256(sp.read_bytes()).hexdigest()
            if lp.stat().st_size == 48000 and sp.stat().st_size == 48000 and lh == sh:
                ok += 1
            else:
                print(f"  MISMATCH {label} slot{s}.bin ({sp.stat().st_size} B)")
                errors += 1
        print(f"SD {label}: {ok}/10 verified")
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
    parser.add_argument("--sd-root", type=Path, default=Path("D:/"), help="SD card mount root for --verify (default: D:/)")
    parser.add_argument("--snapshot", action="store_true", help="Save timestamped backup snapshot under sync/backups/")
    parser.add_argument("--summarize-local", action="store_true", help="Build sync/study_status.json from local sync/state/*.rev (offline)")
    parser.add_argument("--state-dir", type=Path, default=Path("sync/state"))
    parser.add_argument("--dry-run", action="store_true", help="Show planned actions without modifying device")
    args = parser.parse_args()

    if args.verify:
        rc = verify_sd_drive(args.sd_root, Path("dist/sd_assets"))
        if not (args.ip or args.summarize_local or args.snapshot):
            return rc

    if args.snapshot:
        snapshot_local_sync(Path("sync"))
        if not (args.ip or args.summarize_local):
            return 0

    if args.summarize_local:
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
    if not args.dry_run and (args.pull_state or args.pull_inbox or args.pull_highlights):
        snapshot_local_sync(Path("sync"))

    if args.pull_state:
        rev_updated = pull_rev_state(base_url, args.state_dir, Path("sync/study_status.json"), args.dry_run)

    if args.pull_reading:
        pull_reading_progress(base_url, Path("sync/reading_progress.json"), args.dry_run)

    if args.pull_inbox:
        notes_added = pull_inbox_notes(base_url, Path("sync/inbox_notes.txt"), args.dry_run)
        if not args.dry_run:
            write_text_digest(Path("sync/inbox_notes.txt"), Path("sync/inbox_digest.json"), "inbox_notes")

    if args.pull_highlights:
        hl_added = pull_highlights(base_url, Path("sync/highlights.md"), args.dry_run)
        if not args.dry_run:
            write_text_digest(Path("sync/highlights.md"), Path("sync/highlights_digest.json"), "highlights")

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
