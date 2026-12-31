#!/usr/bin/env python3
"""Two-way Wi-Fi sync & release integrity utility for X4C Study OS (stdlib only).

Talks directly to CrossPoint's built-in Wi-Fi File Transfer HTTP endpoints:
  - GET  /api/files?path=<dir>
  - GET  /download?path=<full_path>
  - POST /mkdir?path=<parent>&name=<folder>
  - POST /upload?path=<dir>&overwrite=1   (multipart/form-data)

Features:
  - Push decks/*.deck -> /inkcards (SHA-256 / size+mtime / size skip check)
  - Push .epub books -> /Books preserving subdirectories
  - Pull /inkcards/state/*.rev -> sync/state/ and emit sync/study_status.json
  - Pull reading progress metadata from /.crosspoint/ -> sync/reading_progress.json
  - Push 1-5* ratings from books_stats.rev to Calibre (standalone or with --ip)
  - Native source-tree & release_manifest.json integrity verification (--verify)
"""

from __future__ import annotations

import argparse
from contextlib import contextmanager, nullcontext
from datetime import datetime, timezone
import hashlib
import http.server
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import urllib.error
import urllib.parse
import urllib.request
import uuid
import zlib

HIGHLIGHTS_GUARD_BYTES = 32768
MAX_LOCAL_BACKUPS = 10

_X4C_AUDIT_FILES = (
    "src/main.cpp",
    "src/util/X4cStorage.h",
    "src/util/X4cStorage.cpp",
    "src/activities/CatalogActivity.cpp",
    "src/activities/X4cTheme.h",
    "src/activities/X4cTheme.cpp",
    "src/activities/boot_sleep/BootActivity.cpp",
    "src/activities/boot_sleep/SleepActivity.cpp",
    "src/activities/browser/OpdsBookBrowserActivity.cpp",
    "src/activities/games/GamesActivity.h",
    "src/activities/games/GamesActivity.cpp",
    "src/activities/games/MorningEditionUtil.h",
    "src/activities/home/HomeActivity.h",
    "src/activities/home/HomeActivity.cpp",
    "src/activities/home/FileBrowserActivity.cpp",
    "src/activities/inkcards/InkCardsActivity.h",
    "src/activities/inkcards/InkCardsActivity.cpp",
    "src/activities/reader/ReaderActivity.cpp",
    "src/activities/reader/XtcReaderActivity.cpp",
    "src/activities/library/LibraryListActivity.cpp",
    "src/activities/network/NetworkModeSelectionActivity.cpp",
    "src/activities/settings/ClearCacheActivity.cpp",
    "src/activities/settings/FontDownloadActivity.cpp",
    "src/activities/settings/SdFirmwareUpdateActivity.cpp",
    "src/activities/settings/SetDateTimeActivity.cpp",
    "src/activities/settings/SettingsActivity.cpp",
    "src/activities/settings/SettingsListActivity.cpp",
    "src/activities/UiListActivity.cpp",
    "src/components/themes/roundedraff/RoundedRaffTheme.cpp",
)

_DEAD_HOOK_RE = re.compile(
    r"games_core|HighScoreStore|highscores\.sav|refsheets_art|"
    r"Sudoku|Game2048|Minesweeper|ChessPuzzle|ChillHub|AlmanacHub|QuickCapture"
)
_LARGE_BUF_RE = re.compile(r"\b(?:char|uint8_t|int8_t)\s+\w+\[\s*(\d+)\s*\]")
_LARGE_SYM_BUF_RE = re.compile(r"\b(?:char|uint8_t|int8_t)\s+\w+\[\s*(kReadingStatsTotalSize)\s*\]")


def _fnv1a32(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return h


def compute_book_hash(path_or_title: str) -> int:
    s = path_or_title.strip().lower().replace("\\", "/")
    while s.startswith("//"):
        s = s[1:]
    return _fnv1a32(s.encode("utf-8"))


def audit_native_tree(repo_root: Path = Path(".")) -> dict:
    """Audit the native X4C source tree for hard invariants (0 raw .close(), 0 dead hooks, 0 >256B buffers)."""
    if (repo_root / "inkcards-x4c.patch").exists():
        raise ValueError("legacy inkcards-x4c.patch must not exist in native git tree")
    if not (repo_root / ".gitmodules").is_file():
        raise ValueError("missing .gitmodules for upstream submodules")

    scan_paths: list[Path] = []
    for rel in _X4C_AUDIT_FILES:
        p = repo_root / rel
        if p.is_file():
            scan_paths.append(p)
    core_dir = repo_root / "lib" / "inkcards_core"
    if core_dir.is_dir():
        for p in sorted(core_dir.iterdir()):
            if p.suffix in (".h", ".cpp") and p.is_file():
                scan_paths.append(p)
    scan_paths = sorted(set(scan_paths), key=lambda p: p.relative_to(repo_root).as_posix())
    if not scan_paths:
        raise ValueError("no X4C source files found to audit")

    raw_closes: list[str] = []
    large_bufs: list[str] = []
    nul_files: list[str] = []
    safe_closes = 0
    tree_hasher = hashlib.sha256()

    for p in scan_paths:
        rel = p.relative_to(repo_root).as_posix()
        raw = p.read_bytes()
        if b"\x00" in raw:
            nul_files.append(rel)
            continue
        tree_hasher.update(rel.encode("utf-8"))
        tree_hasher.update(b"\n")
        tree_hasher.update(raw.replace(b"\r\n", b"\n"))
        text = raw.decode("utf-8", errors="replace")
        for idx, line in enumerate(text.splitlines(), start=1):
            stripped = line.lstrip()
            if stripped.startswith("//"):
                continue
            if re.search(r"\bsafeClose\(", line) and "void safeClose" not in line:
                safe_closes += 1
            if ".close(" in line:
                # Allow upstream ClixIndex::close() only; HalFile must use x4c::safeClose().
                if re.search(r"\bindex\.close\(", line):
                    pass
                else:
                    raw_closes.append(f"{rel}:{idx}")
            for m in _LARGE_BUF_RE.finditer(line):
                if int(m.group(1)) > 256:
                    large_bufs.append(f"{rel}:{idx} ({m.group(0)})")
            for m in _LARGE_SYM_BUF_RE.finditer(line):
                large_bufs.append(f"{rel}:{idx} ({m.group(0)})")

    dead_hits: list[str] = []
    for sub in ("src", "lib/inkcards_core", "tests", "tools"):
        base = repo_root / sub
        if not base.is_dir():
            continue
        for p in sorted(base.rglob("*")):
            if not p.is_file():
                continue
            if p.suffix not in (".h", ".cpp", ".py"):
                continue
            if "out" in p.parts or "__pycache__" in p.parts:
                continue
            if p.resolve() == Path(__file__).resolve():
                continue
            content = p.read_text(encoding="utf-8", errors="replace")
            m = _DEAD_HOOK_RE.search(content)
            if m:
                dead_hits.append(f"{p.relative_to(repo_root).as_posix()}: {m.group(0)}")

    if nul_files:
        raise ValueError(f"literal NUL bytes found in: {nul_files}")
    if raw_closes:
        raise ValueError(f"raw HalFile::close() calls found: {raw_closes}")
    if large_bufs:
        raise ValueError(f"stack/global buffers > 256 B found: {large_bufs}")
    if dead_hits:
        raise ValueError(f"dead game/legacy hooks found: {dead_hits}")

    return {
        "filesScanned": len(scan_paths),
        "safeCloseCalls": safe_closes,
        "rawCloseCalls": 0,
        "largeBuffers": 0,
        "deadHooks": 0,
        "treeSha256": tree_hasher.hexdigest(),
    }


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


def _is_pid_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    if os.name == "nt":
        import ctypes
        PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
        STILL_ACTIVE = 259
        k32 = ctypes.windll.kernel32
        handle = k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
        if not handle:
            err = k32.GetLastError()
            return err == 5  # ACCESS_DENIED implies process exists
        try:
            code = ctypes.c_ulong(0)
            if k32.GetExitCodeProcess(handle, ctypes.byref(code)):
                return code.value == STILL_ACTIVE
            return True
        finally:
            k32.CloseHandle(handle)
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


@contextmanager
def sync_lock(lock_path: Path):
    """Exclusive PID lockfile with stale-PID recovery preventing concurrent sync_x4.py mutations."""
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    fd: int | None = None
    for attempt in range(2):
        try:
            fd = os.open(str(lock_path), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            break
        except FileExistsError:
            if attempt == 1:
                raise
            try:
                raw_pid = lock_path.read_text(encoding="ascii", errors="ignore").strip()
                owner_pid = int(raw_pid)
            except (OSError, ValueError):
                owner_pid = -1
            if owner_pid > 0 and _is_pid_alive(owner_pid):
                raise RuntimeError(f"Another sync_x4.py process (PID {owner_pid}) holds {lock_path}")
            print(f"WARN: Removing stale lockfile {lock_path} (dead PID {owner_pid})", file=sys.stderr)
            lock_path.unlink(missing_ok=True)
    assert fd is not None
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


def list_remote_entries(base_url: str, remote_dir: str) -> dict[str, dict] | None:
    """Return {filename: {'size': int, 'mtime': ..., 'sha256': ...}} or None if missing."""
    q = urllib.parse.urlencode({"path": remote_dir})
    try:
        entries = http_json(f"{base_url}/api/files?{q}")
    except urllib.error.HTTPError as exc:
        if exc.code in (400, 404):
            return None
        raise
    if not isinstance(entries, list):
        return None
    out: dict[str, dict] = {}
    for item in entries:
        if not item.get("isDirectory") and "name" in item:
            meta: dict = {"size": int(item.get("size", -1))}
            if "mtime" in item and item["mtime"] is not None:
                meta["mtime"] = int(item["mtime"])
            elif "modified" in item and item["modified"] is not None:
                meta["mtime"] = int(item["modified"])
            if item.get("sha256"):
                meta["sha256"] = str(item["sha256"]).lower()
            out[str(item["name"])] = meta
    return out


def list_remote_files(base_url: str, remote_dir: str) -> dict[str, int] | None:
    entries = list_remote_entries(base_url, remote_dir)
    if entries is None:
        return None
    return {k: int(v["size"]) for k, v in entries.items()}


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
    if list_remote_entries(base_url, norm) is not None:
        return
    parent, _, name = norm.rpartition("/")
    parent = parent or "/"
    if parent != "/":
        ensure_remote_dir(base_url, parent, dry_run)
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


def escape_multipart_filename(name: str) -> str:
    """Escape filename for Content-Disposition quoted-string safety (no CR/LF/NUL/unescaped quotes)."""
    clean = re.sub(r"[\r\n\x00-\x1f\x7f]", "_", name)
    return clean.replace("\\", "\\\\").replace('"', '\\"')


def upload_file(base_url: str, remote_dir: str, local_path: Path, timeout: float = 120.0) -> None:
    boundary = f"----X4CSync{uuid.uuid4().hex}"
    filename = escape_multipart_filename(local_path.name)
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


def parse_rev_summary_bytes(name: str, data: bytes) -> dict | None:
    """Parse INKR v1/v2 binary review state bytes into a JSON-friendly summary dict."""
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
            return {"file": name, "error": "crc_mismatch"}
    if 20 + rec_count * 16 != payload_end:
        return {"file": name, "error": "length_mismatch"}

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
        if last_day and (reps > 0 or lapses > 0) and due_day <= last_day:
            due_today += 1
    reviews = total_reps + total_lapses
    return {
        "file": name,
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


def parse_rev_summary(rev_path: Path) -> dict | None:
    return parse_rev_summary_bytes(rev_path.name, rev_path.read_bytes())


def parse_reading_stats_bytes(name: str, data: bytes) -> dict | None:
    """Parse RDST v1 (128 B), v2 (256 B), or v3 (320 B) binary reading telemetry bytes (+ CRC32)."""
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
        return {"file": name, "error": "crc_mismatch"}
    last_pct = min(100, data[5] & 0x7F)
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
        "file": name,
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


def parse_reading_stats(rev_path: Path) -> dict | None:
    return parse_reading_stats_bytes(rev_path.name, rev_path.read_bytes())


def parse_book_ledger_bytes(data: bytes) -> list[dict]:
    """Parse CRC32-guarded BKLD v1/v2 bytes into book ledger dicts."""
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
            "omniPart": bool(flags & 4),
            "progressPercent": pct,
            "rating": rating,
            "omnibusSubCount": omni_cnt,
            "omnibusDoneMask": omni_mask,
        })
    return out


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
        "recordCount": sum(1 for b in books if not b.get("omniPart")),
        "books": books,
    }


def parse_system_prefs_bytes(name: str, data: bytes) -> dict | None:
    """Parse CRC32-guarded X4PR v1 system_prefs.rev bytes."""
    if len(data) != 16 or data[:4] != b"X4PR" or data[4] != 1:
        return None
    actual_crc = zlib.crc32(data[:12]) & 0xFFFFFFFF
    (stored_crc,) = struct.unpack_from("<I", data, 12)
    if actual_crc != stored_crc:
        return {"file": name, "error": "crc_mismatch"}
    theme_id, cadence_idx, shuffle, sleep_mode, pinned_slot = struct.unpack_from("<BBBBB", data, 5)
    (art_mask,) = struct.unpack_from("<H", data, 10)
    return {
        "file": name,
        "version": 1,
        "crcOk": True,
        "themeId": theme_id,
        "refreshCadenceIdx": cadence_idx,
        "deckShuffle": shuffle,
        "sleepPolarityMode": sleep_mode,
        "pinnedSleepSlot": pinned_slot,
        "sleepArtMask": art_mask,
    }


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


def parse_study_log_bytes(name: str, data: bytes) -> dict | None:
    """Parse STLG v1 (176-byte CRC32-guarded 30-day flashcard study log)."""
    if len(data) != 176 or data[:4] != b"STLG" or data[4] != 1:
        return None
    expected_crc = struct.unpack_from("<I", data, 172)[0]
    actual_crc = zlib.crc32(data[:172]) & 0xFFFFFFFF
    if actual_crc != expected_crc:
        return {"file": name, "error": "crc_mismatch"}
    last_day, total_rev, total_sec, streak, best_streak = struct.unpack_from("<IIIII", data, 8)
    grade_counts = list(struct.unpack_from("<4I", data, 28))
    reviews_30d = list(struct.unpack_from("<30H", data, 44))
    mins_30d = list(struct.unpack_from("<30H", data, 104))
    today_sec = struct.unpack_from("<I", data, 164)[0]
    return {
        "file": name,
        "format": "STLG v1",
        "crcOk": True,
        "lastStudyDay": last_day,
        "totalReviews": total_rev,
        "totalStudySeconds": total_sec,
        "streakDays": streak,
        "bestStreakDays": best_streak,
        "gradeCounts": grade_counts,
        "reviewsPerDay30": reviews_30d,
        "studyMinsPerDay30": mins_30d,
        "todayStudySeconds": today_sec,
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
    book_ledger = None
    ledger_path = state_dir / "books_stats.rev"
    if ledger_path.is_file():
        book_ledger = parse_books_stats(ledger_path)
    prefs = None
    prefs_path = state_dir / "system_prefs.rev"
    if prefs_path.is_file():
        prefs = parse_system_prefs_bytes(prefs_path.name, prefs_path.read_bytes())
    study_log = None
    stlg_path = state_dir / "study_log.rev"
    if not stlg_path.is_file():
        stlg_path = state_dir / "study_log.rev.bak"
    if stlg_path.is_file():
        study_log = parse_study_log_bytes(stlg_path.name, stlg_path.read_bytes())
    for rev in sorted(state_dir.glob("*.rev")):
        if rev.name in ("reading_stats.rev", "books_stats.rev", "system_prefs.rev", "study_log.rev"):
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
        "systemPrefs": prefs,
        "studyLog": study_log,
    }
    atomic_write_text(out_path, json.dumps(payload, indent=2) + "\n")
    return payload


def _validate_rev_bytes(name: str, data: bytes, expected_size: int) -> tuple[bool, str]:
    """Verify downloaded .rev matches reported size (if >=0) and valid header+CRC32 in memory."""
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
    if name == "system_prefs.rev":
        info = parse_system_prefs_bytes(name, data)
    elif name == "reading_stats.rev":
        info = parse_reading_stats_bytes(name, data)
    elif name == "study_log.rev":
        info = parse_study_log_bytes(name, data)
    else:
        info = parse_rev_summary_bytes(name, data)
    if not info:
        return False, "invalid_format"
    if "error" in info:
        return False, str(info["error"])
    return True, "ok"


def _rev_freshness_key(name: str, data: bytes) -> tuple[int, int, int] | None:
    """Return comparable (day, primary_count, secondary_count) tuple in memory for newer-wins guard."""
    if name == "system_prefs.rev":
        return None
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
    if name == "study_log.rev":
        info = parse_study_log_bytes(name, data)
        if not info or "error" in info:
            return None
        return (int(info.get("lastStudyDay", 0)), int(info.get("totalReviews", 0)), int(info.get("totalStudySeconds", 0)))
    info = parse_reading_stats_bytes(name, data) if name == "reading_stats.rev" else parse_rev_summary_bytes(name, data)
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
        print(
            f"WARN   /sync/highlights.md ({r_size:,} B) exceeds {HIGHLIGHTS_GUARD_BYTES:,} B "
            "device append guard; pulling read-only merge."
        )
    if dry_run:
        print(f"WOULD PULL /sync/highlights.md ({r_size:,} B) -> {out_path} (append unique lines)")
        return 1
    raw = http_bytes(f"{base_url}/download?{urllib.parse.urlencode({'path': '/sync/highlights.md'})}")
    if not check_highlights_guard(len(raw)):
        print(
            f"WARN   downloaded /sync/highlights.md ({len(raw):,} B) exceeds "
            f"{HIGHLIGHTS_GUARD_BYTES:,} B device append guard; pulling read-only merge."
        )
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
                    raw = http_bytes(
                        f"{base_url}/download?{urllib.parse.urlencode({'path': f'/.crosspoint/{d}/progress.bin'})}"
                    )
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


def _remote_matches_local(local_path: Path, remote_meta: dict | None) -> bool:
    if remote_meta is None:
        return False
    st = local_path.stat()
    if int(remote_meta.get("size", -1)) != st.st_size:
        return False
    if "sha256" in remote_meta:
        local_sha = hashlib.sha256(local_path.read_bytes()).hexdigest().lower()
        return local_sha == str(remote_meta["sha256"]).lower()
    if "mtime" in remote_meta:
        return int(remote_meta["mtime"]) >= int(st.st_mtime)
    return True


def sync_batch(base_url: str, remote_dir: str, files: list[Path], dry_run: bool) -> tuple[int, int, int, int]:
    uploaded = skipped = failed = uploaded_bytes = 0
    if not files:
        print(f"No matching files for {remote_dir}")
        return uploaded, skipped, failed, uploaded_bytes
    ensure_remote_dir(base_url, remote_dir, dry_run)
    remote = list_remote_entries(base_url, remote_dir) or {}
    for path in files:
        size = path.stat().st_size
        if _remote_matches_local(path, remote.get(path.name)):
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


def prune_old_backups(backups_root: Path, keep: int = MAX_LOCAL_BACKUPS) -> int:
    if not backups_root.is_dir() or keep < 0:
        return 0
    dirs = sorted((d for d in backups_root.iterdir() if d.is_dir()), key=lambda p: p.name)
    removed = 0
    for old in dirs[: max(0, len(dirs) - keep)]:
        shutil.rmtree(old, ignore_errors=True)
        removed += 1
    return removed


def snapshot_local_sync(sync_dir: Path, state_dir: Path | None = None, keep: int = MAX_LOCAL_BACKUPS) -> Path:
    """Save a timestamped backup snapshot + manifest of local state/notes/highlights/digests."""
    eff_state = state_dir if state_dir is not None else (sync_dir / "state")
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S_%fZ")
    backups_root = sync_dir / "backups"
    snap = backups_root / stamp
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
    prune_old_backups(backups_root, keep=keep)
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


def sync_ratings_to_calibre(
    records: list[dict],
    calibre_library: Path | None = None,
    calibredb_bin: str = "calibredb",
    runner=None,
    pending_path: Path = Path("sync/pending_ratings.json"),
) -> dict:
    """Push 1-5 star ratings from X4 to Calibre (normalized to Calibre's 0-10 scale).

    Matches by exact normalized title, bookHash (against Calibre formats if present),
    or 41-byte truncated title prefix (BKLD v2 stores up to 41 UTF-8 bytes + NUL).
    """
    run = runner or subprocess.run
    rated = [
        r for r in records
        if not r.get("omniPart")
        and int(r.get("rating", 0)) in (1, 2, 3, 4, 5)
        and (r.get("title") or r.get("bookHash"))
    ]
    if not rated:
        return {"updated": 0, "pending": 0, "status": "no_ratings"}

    base_cmd = [calibredb_bin]
    if calibre_library is not None:
        base_cmd += ["--with-library", str(calibre_library)]

    def queue_pending(items: list[dict], reason: str) -> dict:
        payload = {"reason": reason, "pending": items}
        atomic_write_text(pending_path, json.dumps(payload, indent=2) + "\n")
        print(
            f"WARN: Calibre rating sync deferred ({reason}); queued {len(items)} rating(s) -> {pending_path}",
            file=sys.stderr,
        )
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

    by_title: dict[str, dict] = {}
    by_prefix: dict[str, dict] = {}
    by_hash: dict[int, dict] = {}
    for b in lib_books:
        bt = b.get("title", "")
        if not bt:
            continue
        nt = _norm_title(bt)
        by_title[nt] = b
        pref = bt.encode("utf-8")[:41].decode("utf-8", errors="ignore")
        by_prefix[_norm_title(pref)] = b
        by_hash[compute_book_hash(bt)] = b

    updated = 0
    pending: list[dict] = []
    for idx, rec in enumerate(rated):
        rt = rec.get("title", "")
        nrt = _norm_title(rt) if rt else ""
        match = (
            by_title.get(nrt)
            or by_hash.get(int(rec.get("bookHash", 0)))
            or (by_prefix.get(nrt) if nrt else None)
        )
        if not match:
            pending.append(rec)
            continue
        cal_rating = int(rec["rating"]) * 2
        res = run(
            base_cmd + ["set_metadata", str(match["id"]), "--field", f"rating:{cal_rating}"],
            capture_output=True,
            text=True,
            timeout=30,
        )
        res_err = (res.stderr or "").lower()
        if res.returncode != 0:
            if "another calibre" in res_err or "locked" in res_err:
                pending.extend(rated[idx:])
                return queue_pending(pending, "calibre_db_locked")
            pending.append(rec)
            continue
        updated += 1
        print(f"CALIBRE RATING: '{rt or match.get('title', '')}' -> {rec['rating']}* (rating:{cal_rating})")

    if pending:
        atomic_write_text(pending_path, json.dumps({"reason": "unmatched_or_failed", "pending": pending}, indent=2) + "\n")
    elif pending_path.is_file():
        pending_path.unlink()
    return {"updated": updated, "pending": len(pending), "status": "ok"}


def _verify_file_receipt(label: str, path: Path, receipt: dict) -> list[str]:
    if not path.is_file():
        return [f"  MANIFEST MISSING [{label}]: {path.as_posix()}"]
    data = path.read_bytes()
    errs: list[str] = []
    if len(data) != int(receipt.get("bytes", -1)):
        errs.append(f"  MANIFEST SIZE [{label}]: expected={receipt.get('bytes')} actual={len(data)}")
    actual_sha = hashlib.sha256(data).hexdigest()
    if actual_sha != str(receipt.get("sha256", "")):
        errs.append(f"  MANIFEST SHA [{label}]: expected={receipt.get('sha256')} actual={actual_sha}")
    return errs


def verify_repo_integrity(manifest_path: Path, repo_root: Path = Path(".")) -> int:
    """Verify release_manifest.json exists, all listed assets/previews exist & match SHA-256, and native invariants hold."""
    if not manifest_path.is_file():
        print(f"  MANIFEST ERROR: missing {manifest_path.as_posix()}")
        return 1
    try:
        audit = audit_native_tree(repo_root)
    except ValueError as exc:
        print(f"  SOURCE AUDIT FAILED: {exc}")
        return 1

    m = json.loads(manifest_path.read_text(encoding="utf-8"))
    errs: list[str] = []
    for req_key in ("sourceAudit", "sdScreensaversDark", "sdHomeLeaf", "sleepSlots", "rollbackFirmware", "refsheets", "docs", "previews", "decks"):
        if req_key not in m:
            errs.append(f"  MANIFEST MISMATCH [missingKey]: {req_key}")
    if "patch" in m:
        errs.append("  MANIFEST MISMATCH [deprecatedKey]: patch must be replaced by sourceAudit in v13.0")
    if "sdScreensaversLight" in m:
        errs.append("  MANIFEST MISMATCH [deprecatedKey]: sdScreensaversLight must be removed")

    sa = m.get("sourceAudit", {})
    for k in ("filesScanned", "safeCloseCalls", "rawCloseCalls", "largeBuffers", "deadHooks", "treeSha256"):
        if sa.get(k) != audit.get(k):
            errs.append(f"  MANIFEST MISMATCH [sourceAudit.{k}]: expected={sa.get(k)} actual={audit.get(k)}")

    rb = m.get("rollbackFirmware", {})
    if isinstance(rb, dict) and rb.get("runUrl") and "itsbrian02-lang/x4c-study-os" not in str(rb.get("runUrl")):
        errs.append(f"  MANIFEST MISMATCH [rollbackFirmware.runUrl]: {rb.get('runUrl')}")

    if isinstance(m.get("sdScreensaversDark"), dict):
        if "home_leaf.bin" not in m["sdScreensaversDark"]:
            errs.append("  MANIFEST MISMATCH [sdScreensaversDark]: missing home_leaf.bin")
        for name, rec in m["sdScreensaversDark"].items():
            errs.extend(_verify_file_receipt(f"dark/{name}", repo_root / "dist/sd_assets/screensavers" / name, rec))
    if isinstance(m.get("sdHomeLeaf"), dict):
        for pol, rel in (("dark", "dist/sd_assets/screensavers/home_leaf.bin"), ("light", "dist/sd_assets/screensavers/light/home_leaf.bin")):
            if pol not in m["sdHomeLeaf"]:
                errs.append(f"  MANIFEST MISMATCH [sdHomeLeaf]: missing {pol}")
            else:
                errs.extend(_verify_file_receipt(f"homeLeaf/{pol}", repo_root / rel, m["sdHomeLeaf"][pol]))
    for name, rec in m.get("refsheets", {}).items():
        errs.extend(_verify_file_receipt(f"ref/{name}", repo_root / "dist/sd_assets/refsheets" / name, rec))
    for rel, rec in m.get("docs", {}).items():
        errs.extend(_verify_file_receipt(f"doc/{rel}", repo_root / "dist/sd_assets" / rel, rec))
    for name, rec in m.get("previews", {}).items():
        errs.extend(_verify_file_receipt(f"preview/{name}", repo_root / "tools/sim/out" / name, rec))
    for name, rec in m.get("decks", {}).items():
        errs.extend(_verify_file_receipt(f"deck/{name}", repo_root / "decks" / name, rec))

    if errs:
        for line in errs:
            print(line)
        return 1
    print(
        f"MANIFEST OK: {audit['filesScanned']} X4C files, {audit['safeCloseCalls']} safeClose(), "
        f"0 raw .close(), 0 large buffers, 0 dead hooks, {len(m.get('previews', {}))} previews, {len(m.get('decks', {}))} decks"
    )
    return 0


def _verify_fonts_dir(sd_root: Path, assets_root: Path) -> int:
    """Verify fonts/Fonts case-insensitively against assets_root/fonts/manifest.json."""
    errors = 0
    f_manifest = assets_root / "fonts" / "manifest.json"
    if not f_manifest.is_file():
        return 0
    meta = json.loads(f_manifest.read_text(encoding="utf-8"))
    fonts_list = meta.get("fonts", [])
    fonts_dir = None
    if sd_root.is_dir():
        for child in sd_root.iterdir():
            if child.is_dir() and child.name.lower() == "fonts":
                fonts_dir = child
                break
    font_files_ci = {}
    if fonts_dir is not None:
        for child in fonts_dir.rglob("*"):
            if child.is_file():
                rel = child.relative_to(fonts_dir).as_posix().lower()
                font_files_ci[rel] = child
    is_assets_tree = sd_root.resolve() == assets_root.resolve()
    f_ok = 0
    f_external = 0
    for entry in fonts_list:
        entry_key = entry["name"].replace("\\", "/").lower()
        fp = font_files_ci.get(entry_key)
        if fp is not None and fp.is_file():
            if fp.stat().st_size != entry["bytes"]:
                print(f"  FONT SIZE MISMATCH: {entry['name']}")
                errors += 1
                continue
            exp_sha = entry.get("sha256")
            if exp_sha and hashlib.sha256(fp.read_bytes()).hexdigest() != exp_sha:
                print(f"  FONT SHA MISMATCH: {entry['name']}")
                errors += 1
                continue
            f_ok += 1
        elif is_assets_tree:
            f_external += 1
        else:
            print(f"  FONT WARN: {entry['name']}")
            errors += 1
    if is_assets_tree and f_external > 0:
        print(f"SD FONTS: {f_ok}/{len(fonts_list)} local verified ({f_external} external payload(s) skipped for assets dir)")
    else:
        print(f"SD FONTS: {f_ok}/{len(fonts_list)} verified")
    return errors


def verify_sd_drive(sd_root: Path, assets_root: Path, require_sd: bool = False) -> int:
    """Hash SD card assets against dist/sd_assets/ (incl. omni_covers/*.bmp) and verify release_manifest.json."""
    errors = verify_repo_integrity(Path("release_manifest.json"), Path("."))
    if not sd_root.exists():
        if require_sd:
            print(f"SD VERIFY ERROR: {sd_root} is not mounted.", file=sys.stderr)
            return 1
        print(f"SD VERIFY: {sd_root} is not mounted (skipped; manifest-only verification ran).")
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
        if lp.stat().st_size == 48000 and sp.stat().st_size == 48000 and \
                hashlib.sha256(lp.read_bytes()).hexdigest() == hashlib.sha256(sp.read_bytes()).hexdigest():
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

    # Verify UI book/spine/wood plates in screensavers/ and screensavers/light/ (never slot*.bin in light/)
    ui_plate_ok = 0
    ui_plate_total = 0
    for label, sub in (("DARK", "screensavers"), ("LIGHT", "screensavers/light")):
        lp_dir = assets_root / sub
        sp_dir = sd_root / sub
        if not lp_dir.is_dir():
            continue
        plates = sorted(
            p for p in lp_dir.glob("*.bin")
            if p.name != "home_leaf.bin" and not re.match(r"^slot\d+\.bin$", p.name)
        )
        for lp in plates:
            ui_plate_total += 1
            sp = sp_dir / lp.name
            if sp.is_file() and sp.stat().st_size == lp.stat().st_size and \
                    hashlib.sha256(sp.read_bytes()).hexdigest() == hashlib.sha256(lp.read_bytes()).hexdigest():
                ui_plate_ok += 1
            else:
                print(f"  MISMATCH UI PLATE {label}/{lp.name}")
                errors += 1
    print(f"SD UI PLATES: {ui_plate_ok}/{ui_plate_total} verified")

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

    # Verify omnibus part covers (omni_covers/*.bmp)
    omni_local = assets_root / "omni_covers"
    omni_sd = sd_root / "inkcards" / "omni_covers"
    omni_checked = 0
    if omni_local.is_dir():
        for lp in sorted(omni_local.glob("*.bmp")):
            sp = omni_sd / lp.name
            if sp.is_file() and sp.stat().st_size == lp.stat().st_size and \
                    hashlib.sha256(sp.read_bytes()).hexdigest() == hashlib.sha256(lp.read_bytes()).hexdigest():
                omni_checked += 1
            else:
                print(f"  MISMATCH OMNI COVER {lp.name}")
                errors += 1
        print(f"SD OMNI COVERS: {omni_checked} mirrored verified")
    elif omni_sd.is_dir():
        sd_omnis = sorted(omni_sd.glob("*.bmp"))
        for sp in sd_omnis:
            hdr = sp.read_bytes()[:2] if sp.stat().st_size >= 54 else b""
            if hdr == b"BM":
                omni_checked += 1
            else:
                print(f"  CORRUPT OMNI COVER {sp.name} ({sp.stat().st_size} B)")
                errors += 1
        print(f"SD OMNI COVERS: {omni_checked}/{len(sd_omnis)} valid BMP headers")
    else:
        print("SD OMNI COVERS: 0 present")

    errors += _verify_fonts_dir(sd_root, assets_root)
    return 1 if errors > 0 else 0


def collect_morning_edition_epubs(folder: Path) -> list[Path]:
    """Return strictly dated Morning_Edition_YYYY-MM-DD.epub files sorted by name."""
    if not folder.is_dir():
        return []
    pat = re.compile(r"^Morning_Edition_(\d{4}-\d{2}-\d{2})\.epub$")
    matched: list[Path] = []
    for p in sorted(folder.iterdir()):
        if not p.is_file():
            continue
        m = pat.match(p.name)
        if not m:
            continue
        try:
            datetime.strptime(m.group(1), "%Y-%m-%d")
        except ValueError:
            continue
        matched.append(p)
    return matched


def run_self_test() -> int:
    """Run offline self-test for dedupe, guards, native audit, stale lock, rollback, Calibre sync & schemas."""
    # 1. Lossless dedupe + filename checks
    merged, added = merge_unique_lines(["- First", "- Second"], ["- Second", "- Third\r\n", "  ", "- First"])
    assert merged == ["- First", "- Second", "- Third"]
    assert added == ["- Third"]
    assert check_highlights_guard(0) is True
    assert check_highlights_guard(HIGHLIGHTS_GUARD_BYTES) is True
    assert check_highlights_guard(HIGHLIGHTS_GUARD_BYTES + 1) is False
    assert is_safe_remote_filename("deck1.rev") is True
    assert is_safe_remote_filename("../evil.rev") is False
    assert is_safe_remote_filename("sub/evil.rev") is False
    assert is_safe_remote_filename("sub\\evil.rev") is False
    assert escape_multipart_filename('my "book"\r\n.epub') == 'my \\"book\\"__.epub'

    # 2. Native source tree invariants (replaces legacy patch checks)
    audit = audit_native_tree(Path("."))
    assert audit["rawCloseCalls"] == 0 and audit["largeBuffers"] == 0 and audit["deadHooks"] == 0
    reader_src = Path("src/activities/reader/ReaderActivity.cpp").read_text(encoding="utf-8")
    assert "batteryAllowsWrite()" in reader_src
    assert "handleFocusModeLongPress" in reader_src
    inkcards_src = Path("src/activities/inkcards/InkCardsActivity.cpp").read_text(encoding="utf-8")
    assert "Screen::RefSheet" in inkcards_src and "linkedRefSheetForDeck" in inkcards_src
    act_mgr_src = Path("src/activities/ActivityManager.cpp").read_text(encoding="utf-8")
    assert "s_booksUseIndexView" not in act_mgr_src

    def make_valid_inkr_v2(last_day: int, streak: int) -> bytes:
        hdr = b"INKR" + struct.pack("<BBHIII", 2, 0, 0, last_day, streak, 0)
        return hdr + struct.pack("<I", zlib.crc32(hdr) & 0xFFFFFFFF)

    def make_valid_rdst_v2(streak: int, best_streak: int, goal_min: int, fin_hash: int) -> bytes:
        buf = bytearray(252)
        buf[0:4] = b"RDST"
        buf[4] = 2
        buf[5] = 42
        struct.pack_into("<HHH", buf, 6, 3, 1, fin_hash & 0xFFFF)
        struct.pack_into("<IIIII", buf, 12, 120, 95, 20813, (streak & 0xFFFF) | ((best_streak & 0xFFFF) << 16), 12)
        buf[46:55] = b"Test Book"
        struct.pack_into("<IIHI", buf, 110, 45, 2730, goal_min, 20)
        struct.pack_into("<IH", buf, 246, 95, (fin_hash >> 16) & 0xFFFF)
        return bytes(buf) + struct.pack("<I", zlib.crc32(buf) & 0xFFFFFFFF)

    def make_valid_rdst_v3(streak: int, best_streak: int, goal_min: int, mins_30d: list[int], saved_day: int) -> bytes:
        buf = bytearray(316)
        buf[0:4] = b"RDST"
        buf[4] = 3
        buf[5] = 65
        struct.pack_into("<HHH", buf, 6, 4, 2, 0xBEEF)
        struct.pack_into("<IIIII", buf, 12, 320, 210, saved_day, (streak & 0xFFFF) | ((best_streak & 0xFFFF) << 16), 15)
        buf[46:50] = b"Dune"
        struct.pack_into("<IIHI", buf, 110, 90, 5400, goal_min, 35)
        struct.pack_into("<IH", buf, 246, sum(mins_30d), 0xDEAD)
        struct.pack_into("<30H", buf, 252, *mins_30d)
        struct.pack_into("<I", buf, 312, saved_day)
        return bytes(buf) + struct.pack("<I", zlib.crc32(buf) & 0xFFFFFFFF)

    def make_valid_prefs() -> bytes:
        buf = bytearray(12)
        buf[0:4] = b"X4PR"
        struct.pack_into("<BBBBBBH", buf, 4, 1, 1, 0, 0, 0, 0xFF, 0x0FFF)
        return bytes(buf) + struct.pack("<I", zlib.crc32(buf) & 0xFFFFFFFF)

    def make_valid_bkld_v1(entries: list[tuple[int, int, int, int, int, int, bytes]]) -> bytes:
        buf = bytearray(12 + len(entries) * 64)
        buf[0:4] = b"BKLD"
        struct.pack_into("<BBHI", buf, 4, 1, 0, len(entries), 0)
        for idx, (bh, secs, pages, day, flags, pct, title) in enumerate(entries):
            off = 12 + idx * 64
            struct.pack_into("<IIIIBB", buf, off, bh, secs, pages, day, flags, pct)
            t = title[:43]
            buf[off + 20:off + 20 + len(t)] = t
        return bytes(buf) + struct.pack("<I", zlib.crc32(buf) & 0xFFFFFFFF)

    # 3. Stale PID lockfile recovery + backup pruning + rollback + mock-HTTP fault drills
    with tempfile.TemporaryDirectory() as td:
        lock_p = Path(td) / ".sync.lock"
        lock_p.write_text("99999999\n", encoding="ascii")
        with sync_lock(lock_p):
            assert lock_p.is_file()
        assert not lock_p.exists()

        sync_dir = Path(td) / "sync"
        state_dir = sync_dir / "state"
        state_dir.mkdir(parents=True, exist_ok=True)
        orig_rev = make_valid_inkr_v2(100, 3)
        valid_rdst = make_valid_rdst_v2(3, 9, 0, 0xDEADBEEF)
        (state_dir / "deck1.rev").write_bytes(orig_rev)
        (state_dir / "reading_stats.rev").write_bytes(valid_rdst)
        (state_dir / "system_prefs.rev").write_bytes(make_valid_prefs())
        (sync_dir / "highlights.md").write_text("- Keep me\n", encoding="utf-8", newline="\n")
        (sync_dir / "reading_progress.json").write_text('{"bookCount":0}\n', encoding="utf-8", newline="\n")

        for _ in range(4):
            snap = snapshot_local_sync(sync_dir, state_dir, keep=2)
        assert len(list((sync_dir / "backups").iterdir())) == 2

        (state_dir / "deck1.rev").write_bytes(b"CORRUPT")
        (state_dir / "reading_stats.rev").write_bytes(b"TRUNC")
        (state_dir / "new_partial.rev.tmp").write_bytes(b"PARTIAL")
        (sync_dir / "highlights.md").write_text("- Overwritten\n", encoding="utf-8", newline="\n")
        (sync_dir / "reading_progress.json").write_text('{"bookCount":9}\n', encoding="utf-8", newline="\n")
        (sync_dir / "inbox_digest.json").write_text("{}\n", encoding="utf-8")

        restored, removed = restore_from_snapshot(snap, sync_dir, state_dir)
        assert restored == 5 and removed == 2
        assert (state_dir / "deck1.rev").read_bytes() == orig_rev
        assert (sync_dir / "highlights.md").read_text(encoding="utf-8") == "- Keep me\n"
        assert not (state_dir / "new_partial.rev.tmp").exists()
        assert not (sync_dir / "inbox_digest.json").exists()

        # Verify in-memory validation for X4PR, RDST v3, BKLD v1 & v2, STLG v1
        ok_p, reason_p = _validate_rev_bytes("system_prefs.rev", make_valid_prefs(), 16)
        assert ok_p and reason_p == "ok"
        stlg_buf = bytearray(172)
        stlg_buf[0:4] = b"STLG"
        stlg_buf[4] = 1
        struct.pack_into("<IIIII", stlg_buf, 8, 20814, 42, 1800, 5, 12)
        struct.pack_into("<4I", stlg_buf, 28, 4, 8, 20, 10)
        struct.pack_into("<H", stlg_buf, 44 + 29 * 2, 12)
        struct.pack_into("<H", stlg_buf, 104 + 29 * 2, 15)
        struct.pack_into("<I", stlg_buf, 164, 900)
        stlg_bytes = bytes(stlg_buf) + struct.pack("<I", zlib.crc32(stlg_buf) & 0xFFFFFFFF)
        ok_sl, reason_sl = _validate_rev_bytes("study_log.rev", stlg_bytes, 176)
        assert ok_sl and reason_sl == "ok"
        sl_bad = bytearray(stlg_bytes)
        sl_bad[-1] ^= 0xAA
        ok_sl_bad, reason_sl_bad = _validate_rev_bytes("study_log.rev", bytes(sl_bad), 176)
        assert not ok_sl_bad and reason_sl_bad == "crc_mismatch"
        parsed_sl = parse_study_log_bytes("study_log.rev", stlg_bytes)
        assert parsed_sl is not None and parsed_sl["totalReviews"] == 42 and parsed_sl["bestStreakDays"] == 12
        mins30 = [10 if i % 2 == 0 else 25 for i in range(30)]
        rd3_bytes = make_valid_rdst_v3(5, 12, 60, mins30, 20814)
        ok_r3, _ = _validate_rev_bytes("reading_stats.rev", rd3_bytes, len(rd3_bytes))
        assert ok_r3
        rd3 = parse_reading_stats_bytes("reading_stats.rev", rd3_bytes)
        assert rd3 is not None and rd3["monthlyMinutes"] == sum(mins30)
        bk1_bytes = make_valid_bkld_v1([(0x12345678, 3660, 120, 20814, 1, 100, b"Dune")])
        ok_b1, _ = _validate_rev_bytes("books_stats.rev", bk1_bytes, len(bk1_bytes))
        assert ok_b1
        st_dig = write_study_status(state_dir, sync_dir / "study_status.json")
        assert st_dig["systemPrefs"]["crcOk"] is True and st_dig["reading"]["streakDays"] == 3

        # Missing manifest must return 1 (never 0)
        assert verify_repo_integrity(Path(td) / "missing_manifest.json", Path(".")) == 1

        # Explicit missing --sd-root must fail verify_sd_drive with exit code 1
        missing_sd = Path(td) / "unmounted_sd"
        assert verify_sd_drive(missing_sd, Path("dist/sd_assets"), require_sd=True) == 1
        assert verify_sd_drive(missing_sd, Path("dist/sd_assets"), require_sd=False) == 0

        # dist/sd_assets skips external .xtf payloads cleanly; case-insensitive Fonts/ verifies SHA-256
        assets_dir = Path("dist/sd_assets")
        if assets_dir.is_dir():
            assert _verify_fonts_dir(assets_dir, assets_dir) == 0
        syn_assets = Path(td) / "syn_assets"
        syn_sd = Path(td) / "syn_sd"
        (syn_assets / "fonts").mkdir(parents=True, exist_ok=True)
        (syn_sd / "Fonts").mkdir(parents=True, exist_ok=True)
        sample_xtf = b"XTF_TEST_BYTES"
        (syn_sd / "Fonts" / "26-test.xtf").write_bytes(sample_xtf)
        (syn_assets / "fonts" / "manifest.json").write_text(
            json.dumps({"fonts": [{"name": "26-Test.xtf", "bytes": len(sample_xtf),
                                   "sha256": hashlib.sha256(sample_xtf).hexdigest()}]}),
            encoding="utf-8",
        )
        assert _verify_fonts_dir(syn_sd, syn_assets) == 0
        (syn_sd / "Fonts" / "26-test.xtf").write_bytes(b"XTF_CORRUPTED!")
        assert _verify_fonts_dir(syn_sd, syn_assets) == 1

        # Mock HTTP mid-sync HTTP 500 + corrupt .rev rejection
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
                cwd=mock_cwd, capture_output=True, text=True, timeout=15,
            )
            assert proc.returncode != 0 and "SYNC FAILURE REPORT" in proc.stderr and "ROLLBACK" in proc.stderr
            assert (mock_state / "deck1.rev").read_bytes() == orig_rev
            assert (mock_cwd / "sync" / "highlights.md").read_text(encoding="utf-8") == "- Original\n"

            mode["corrupt_rev"] = True
            proc2 = subprocess.run(
                [sys.executable, str(Path(__file__).resolve()), "--ip", "127.0.0.1", "--port", str(port), "--pull-state"],
                cwd=mock_cwd, capture_output=True, text=True, timeout=15,
            )
            assert proc2.returncode != 0 and "Rejected corrupt remote" in proc2.stderr
            assert (mock_state / "deck1.rev").read_bytes() == orig_rev
        finally:
            srv.shutdown()
            srv.server_close()

        # Calibre rating sync (exact + 41-byte prefix + locked DB + missing calibredb)
        long_title = "An Extraordinarily Long Technical Reference Title That Exceeds Forty One Bytes"
        trunc_41 = long_title.encode("utf-8")[:41]
        hdr = b"BKLD" + bytes([2, 0]) + struct.pack("<H", 1) + struct.pack("<I", 0)
        body = struct.pack("<IIIIBBBBH", 0x12345678, 3600, 120, 20820, 3, 100, 5, 0, 0) + trunc_41.ljust(42, b"\x00")
        bkld_bytes = hdr + body + struct.pack("<I", zlib.crc32(hdr + body) & 0xFFFFFFFF)
        parsed = parse_book_ledger_bytes(bkld_bytes)
        assert len(parsed) == 1 and parsed[0]["rating"] == 5

        class MockProc:
            def __init__(self, rc: int, stdout: str = "", stderr: str = ""):
                self.returncode, self.stdout, self.stderr = rc, stdout, stderr

        calls: list[list[str]] = []

        def ok_runner(cmd, **kw):
            calls.append(list(cmd))
            if "list" in cmd:
                return MockProc(0, json.dumps([{"id": 42, "title": long_title, "authors": "A. Author"}]))
            return MockProc(0, "", "")

        p_file = Path(td) / "pending_ratings.json"
        r_ok = sync_ratings_to_calibre(parsed, runner=ok_runner, pending_path=p_file)
        assert r_ok["updated"] == 1 and r_ok["pending"] == 0 and any("rating:10" in " ".join(c) for c in calls)

        r_lock = sync_ratings_to_calibre(
            parsed, runner=lambda cmd, **kw: MockProc(1, "", "Another calibre program is running"), pending_path=p_file
        )
        assert r_lock["updated"] == 0 and r_lock["status"] == "calibre_db_locked" and p_file.is_file()

        def miss_runner(cmd, **kw):
            raise FileNotFoundError("calibredb not found")

        r_miss = sync_ratings_to_calibre(parsed, runner=miss_runner, pending_path=p_file)
        assert r_miss["updated"] == 0 and r_miss["status"] == "calibredb_not_found"

        # Morning Edition strict filename & leap-year date validation
        me_dir = Path(td) / "morning_ed"
        me_dir.mkdir(exist_ok=True)
        (me_dir / "Morning_Edition_2026-12-30.epub").write_bytes(b"ok1")
        (me_dir / "Morning_Edition_2024-02-29.epub").write_bytes(b"ok2")
        (me_dir / "Morning_Edition_2026-02-30.epub").write_bytes(b"bad_date")
        (me_dir / "Random_Book.epub").write_bytes(b"bad_name")
        me_found = [p.name for p in collect_morning_edition_epubs(me_dir)]
        assert me_found == ["Morning_Edition_2024-02-29.epub", "Morning_Edition_2026-12-30.epub"], me_found

    print(
        f"SELF-TEST OK: native audit ({audit['filesScanned']} files, {audit['safeCloseCalls']} safeClose), "
        "dedupe, 32 KB guard, stale-lock recovery, backup prune, mock-HTTP rollback, Calibre 41B prefix sync & schemas"
    )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Two-way Wi-Fi sync & integrity tool for X4C Study OS.")
    parser.add_argument("--ip", default=None, help="Xteink X4 Classic IP address shown in File Transfer mode")
    parser.add_argument("--port", type=int, default=80, help="HTTP port (default: 80)")
    parser.add_argument("--decks", action="store_true", help="Upload decks/*.deck to /inkcards")
    parser.add_argument("--books", type=Path, default=None, help="Folder to scan recursively for .epub -> /Books")
    parser.add_argument("--pull-state", action="store_true", help="Pull /inkcards/state/*.rev -> sync/state/ & study_status.json")
    parser.add_argument("--pull-reading", action="store_true", help="Export CrossPoint reading progress -> sync/reading_progress.json")
    parser.add_argument("--pull-inbox", action="store_true", help="Merge /sync/inbox_notes.txt -> sync/inbox_notes.txt (non-destructive)")
    parser.add_argument("--pull-highlights", action="store_true", help="Merge /sync/highlights.md -> sync/highlights.md (non-destructive)")
    parser.add_argument("--all", action="store_true", help="Run --pull-inbox, --pull-highlights, and --pull-state together")
    parser.add_argument("--verify", action="store_true", help="Verify D:\\ SD assets and release_manifest.json via SHA-256")
    parser.add_argument("--sync", action="store_true", help="Sync built-in SD assets (e.g. user_manual.epub) to --sd-root")
    parser.add_argument("--sync-ratings", action="store_true", help="Push 1-5* book ratings from books_stats.rev to Calibre")
    parser.add_argument("--calibre-library", type=Path, default=None, help="Optional Calibre library path for --sync-ratings")
    parser.add_argument("--sd-root", type=Path, default=None, help="SD card mount root for --verify/--sync (default: D:/ if omitted; errors if explicit path is unmounted)")
    parser.add_argument("--snapshot", action="store_true", help="Save timestamped backup snapshot under sync/backups/")
    parser.add_argument("--self-test", action="store_true", help="Run offline self-test")
    parser.add_argument("--full", action="store_true", help="With --sync, also provision sleep slots, refsheets, and decks")
    parser.add_argument("--summarize-local", action="store_true", help="Build sync/study_status.json from local sync/state/*.rev")
    parser.add_argument("--dashboard", action="store_true", help="Generate offline HTML dashboard -> sync/dashboard.html")
    parser.add_argument("--morning-edition", type=Path, default=None, help="Folder of Morning_Edition_YYYY-MM-DD.epub files to sync -> /MorningEdition")
    parser.add_argument("--state-dir", type=Path, default=Path("sync/state"))
    parser.add_argument("--dry-run", action="store_true", help="Show planned actions without modifying device")
    parser.add_argument("--force", action="store_true", help="Allow --pull-state to overwrite newer local state")
    args = parser.parse_args()

    if args.self_test:
        return run_self_test()

    sd_explicit = args.sd_root is not None
    sd_root = args.sd_root if sd_explicit else Path("D:/")

    if args.sync:
        if not sd_root.exists():
            print(f"SD SYNC: {sd_root} is not mounted.", file=sys.stderr)
            return 1
        src_doc = Path("dist/sd_assets/inkcards/docs/user_manual.epub")
        if src_doc.is_file():
            dst_doc = sd_root / "inkcards" / "docs" / "user_manual.epub"
            atomic_write_bytes(dst_doc, src_doc.read_bytes())
            print(f"Synced {src_doc} -> {dst_doc} ({dst_doc.stat().st_size} B)")
        synced_plates = 0
        for sub in ("screensavers", "screensavers/light"):
            src_dir = Path("dist/sd_assets") / sub
            if not src_dir.is_dir():
                continue
            dst_dir = sd_root / sub
            for lp in sorted(src_dir.glob("*.bin")):
                if not args.full and re.match(r"^slot\d+\.bin$", lp.name):
                    continue
                atomic_write_bytes(dst_dir / lp.name, lp.read_bytes())
                synced_plates += 1
        print(f"Synced {synced_plates} UI/sleep plate(s) -> {sd_root / 'screensavers'}")
        if args.full:
            ref_src = Path("dist/sd_assets/refsheets")
            if ref_src.is_dir():
                ref_cnt = 0
                for rp in sorted(ref_src.glob("*.bin")):
                    atomic_write_bytes(sd_root / "refsheets" / rp.name, rp.read_bytes())
                    ref_cnt += 1
                print(f"Synced {ref_cnt} refsheet(s) -> {sd_root / 'refsheets'}")
            deck_src = Path("decks")
            if deck_src.is_dir():
                deck_cnt = 0
                for dp in sorted(deck_src.glob("*.deck")):
                    atomic_write_bytes(sd_root / "inkcards" / "decks" / dp.name, dp.read_bytes())
                    deck_cnt += 1
                print(f"Synced {deck_cnt} deck(s) -> {sd_root / 'inkcards/decks'}")
        if args.morning_edition is not None:
            me_files = collect_morning_edition_epubs(args.morning_edition)
            me_copied = 0
            me_skip = 0
            me_dst_dir = sd_root / "MorningEdition"
            for mp in me_files:
                dst = me_dst_dir / mp.name
                raw = mp.read_bytes()
                if dst.is_file() and dst.read_bytes() == raw:
                    me_skip += 1
                else:
                    atomic_write_bytes(dst, raw)
                    me_copied += 1
            print(f"Synced Morning Edition -> {me_dst_dir}: copied={me_copied}, skipped={me_skip}")
        if not (args.verify or args.ip or args.summarize_local or args.snapshot or args.sync_ratings):
            return 0

    if args.verify:
        rc = verify_sd_drive(sd_root, Path("dist/sd_assets"), require_sd=sd_explicit)
        if not (args.ip or args.summarize_local or args.snapshot or args.sync_ratings):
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
        if args.dashboard:
            import study_dashboard
            dash_out = study_dashboard.generate_dashboard(Path("sync/study_status.json"), args.state_dir, Path("sync/dashboard.html"))
            print(f"Wrote {dash_out} ({dash_out.stat().st_size:,} B)")
        if not (args.ip or args.sync_ratings):
            return 0

    if args.dashboard and not args.ip:
        import study_dashboard
        dash_out = study_dashboard.generate_dashboard(Path("sync/study_status.json"), args.state_dir, Path("sync/dashboard.html"))
        print(f"Wrote {dash_out} ({dash_out.stat().st_size:,} B)")
        if not args.sync_ratings:
            return 0

    if args.all:
        args.pull_state = True
        args.pull_inbox = True
        args.pull_highlights = True

    def _run_ratings_sync() -> None:
        ledger_path = args.state_dir / "books_stats.rev"
        if not ledger_path.is_file():
            ledger_path = sd_root / "inkcards" / "state" / "books_stats.rev"
        if not ledger_path.is_file():
            print(f"WARN: books_stats.rev not found at {ledger_path}; skipping rating sync.", file=sys.stderr)
            return
        recs = parse_book_ledger_bytes(ledger_path.read_bytes())
        sync_ratings_to_calibre(recs, calibre_library=args.calibre_library)

    if args.sync_ratings and not args.ip:
        _run_ratings_sync()
        return 0

    if not args.ip:
        parser.error("--ip is required unless using --self-test, --verify, --sync, --summarize-local, --dashboard, or --sync-ratings")

    if not (args.decks or args.books is not None or args.morning_edition is not None or
            args.pull_state or args.pull_reading or args.pull_inbox or args.pull_highlights or args.sync_ratings):
        parser.error("Specify at least one action flag")

    base_url = f"http://{args.ip}:{args.port}"
    total_up = total_skip = total_fail = total_bytes = 0

    if args.morning_edition is not None:
        if not args.morning_edition.exists():
            print(f"ERROR: morning-edition folder does not exist: {args.morning_edition}", file=sys.stderr)
            return 1
        me_files = collect_morning_edition_epubs(args.morning_edition)
        if me_files:
            u, s, f, b = sync_batch(base_url, "/MorningEdition", me_files, args.dry_run)
            total_up += u; total_skip += s; total_fail += f; total_bytes += b

    if args.decks:
        u, s, f, b = sync_batch(base_url, "/inkcards", sorted(Path("decks").glob("*.deck")), args.dry_run)
        total_up += u; total_skip += s; total_fail += f; total_bytes += b

    if args.books is not None:
        if not args.books.exists():
            print(f"ERROR: books folder does not exist: {args.books}", file=sys.stderr)
            return 1
        by_dir: dict[str, list[Path]] = {}
        for p in sorted(args.books.rglob("*.epub")):
            if not p.is_file():
                continue
            rel_parent = p.relative_to(args.books).parent.as_posix()
            rdir = "/Books" if rel_parent in ("", ".") else f"/Books/{rel_parent}"
            by_dir.setdefault(rdir, []).append(p)
        for rdir, group in sorted(by_dir.items()):
            u, s, f, b = sync_batch(base_url, rdir, group, args.dry_run)
            total_up += u; total_skip += s; total_fail += f; total_bytes += b

    rev_updated = notes_added = hl_added = 0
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

    if args.sync_ratings and not args.dry_run:
        _run_ratings_sync()

    if args.all:
        print(f"SYNC SUMMARY: +{notes_added} notes, +{hl_added} highlights, {rev_updated} rev updated")
    if args.dashboard and not args.dry_run:
        import study_dashboard
        dash_out = study_dashboard.generate_dashboard(sync_root / "study_status.json", args.state_dir, sync_root / "dashboard.html")
        print(f"Wrote {dash_out} ({dash_out.stat().st_size:,} B)")
    print(f"\nSummary: uploaded={total_up} ({total_bytes:,} B), skipped={total_skip}, failed={total_fail}")
    return 1 if total_fail > 0 else 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
