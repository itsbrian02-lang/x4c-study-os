#!/usr/bin/env python3
"""One-command Wi-Fi sync utility for CrossPoint / X4C Study OS (stdlib only).

Talks directly to CrossPoint's built-in Wi-Fi File Transfer HTTP endpoints:
  - GET  /api/files?path=<dir>
  - POST /mkdir?path=<parent>&name=<folder>
  - POST /upload?path=<dir>&overwrite=1   (multipart/form-data)

Examples:
  python tools/sync_x4.py --ip 192.168.1.42 --decks
  python tools/sync_x4.py --ip 192.168.1.42 --books "C:\\Users\\brian\\Calibre Library"
  python tools/sync_x4.py --ip 192.168.1.42 --decks --books "D:\\Books" --dry-run
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys
import urllib.error
import urllib.parse
import urllib.request
import uuid


def http_json(url: str, timeout: float = 15.0) -> list[dict]:
    with urllib.request.urlopen(url, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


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
        # CrossPoint returns 400 if the folder already exists.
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


def sync_batch(
    base_url: str,
    remote_dir: str,
    files: list[Path],
    dry_run: bool,
) -> tuple[int, int, int, int]:
    uploaded = 0
    skipped = 0
    failed = 0
    uploaded_bytes = 0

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


def main() -> int:
    parser = argparse.ArgumentParser(description="Sync InkCards decks and EPUB books to X4C over Wi-Fi.")
    parser.add_argument("--ip", required=True, help="Xteink X4 Classic IP address shown in File Transfer mode")
    parser.add_argument("--port", type=int, default=80, help="HTTP port (default: 80)")
    parser.add_argument("--decks", action="store_true", help="Upload decks/*.deck to /inkcards")
    parser.add_argument("--books", type=Path, default=None, help="Folder to scan recursively for .epub files -> /Books")
    parser.add_argument("--dry-run", action="store_true", help="Show planned uploads without modifying the device")
    args = parser.parse_args()

    if not args.decks and args.books is None:
        parser.error("Specify at least one of --decks or --books <folder>")

    base_url = f"http://{args.ip}:{args.port}"
    total_up = total_skip = total_fail = total_bytes = 0

    if args.decks:
        deck_files = sorted(Path("decks").glob("*.deck"))
        u, s, f, b = sync_batch(base_url, "/inkcards", deck_files, args.dry_run)
        total_up += u
        total_skip += s
        total_fail += f
        total_bytes += b

    if args.books is not None:
        if not args.books.exists():
            print(f"ERROR: books folder does not exist: {args.books}", file=sys.stderr)
            return 1
        seen_names: set[str] = set()
        epub_files: list[Path] = []
        for p in sorted(args.books.rglob("*.epub")):
            if p.is_file() and p.name not in seen_names:
                seen_names.add(p.name)
                epub_files.append(p)
        u, s, f, b = sync_batch(base_url, "/Books", epub_files, args.dry_run)
        total_up += u
        total_skip += s
        total_fail += f
        total_bytes += b

    print(
        f"\nSummary: uploaded={total_up} ({total_bytes:,} B), "
        f"skipped={total_skip}, failed={total_fail}"
    )
    return 1 if total_fail > 0 else 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
