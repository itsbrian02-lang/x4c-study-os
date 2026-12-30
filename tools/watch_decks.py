#!/usr/bin/env python3
"""One-click deck builder / inbox watcher for X4C Study OS (stdlib only).

Monitors sync/inbox/ (or processes once with --once) for:
  - *.csv  (front/back[/hint/notes/tags])
  - *.md   (Q:/A: blocks, 'Q :: A' lines, or Markdown pipe tables)
  - *.txt  (tab-separated or 'front | back | hint' highlight exports)

Compiles every source into a verified INKD v1 .deck inside decks/ using
tools/csv2deck.py.
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import csv2deck  # noqa: E402


def parse_markdown_cards(text: str) -> list[dict[str, str]]:
    rows: list[dict[str, str]] = []
    pending_q: str | None = None
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or set(line) <= set("-:| "):
            continue
        # Pipe table row: | front | back | hint |
        if line.startswith("|") and line.endswith("|"):
            cells = [c.strip() for c in line.strip("|").split("|")]
            if len(cells) >= 2 and cells[0].lower() not in ("front", "prompt", "question", "term"):
                rows.append({"front": cells[0], "back": cells[1], "hint": cells[2] if len(cells) > 2 else ""})
            continue
        # Inline delimiter: require surrounding whitespace so C++ scope "std::vector" isn't split.
        if " :: " in line:
            parts = [p.strip() for p in line.split(" :: ", 2)]
            if len(parts) >= 2 and parts[0] and parts[1]:
                rows.append({"front": parts[0], "back": parts[1], "hint": parts[2] if len(parts) > 2 else ""})
            continue
        # Q:/A: outline pairs
        qm = re.match(r"^(?:[-*]\s+)?(?:Q|Front):\s*(.+)$", line, flags=re.I)
        am = re.match(r"^(?:[-*]\s+)?(?:A|Back):\s*(.+)$", line, flags=re.I)
        if qm:
            pending_q = qm.group(1).strip()
        elif am and pending_q:
            rows.append({"front": pending_q, "back": am.group(1).strip()})
            pending_q = None
    return rows


def parse_text_cards(text: str) -> list[dict[str, str]]:
    rows: list[dict[str, str]] = []
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if "\t" in line:
            parts = [p.strip() for p in line.split("\t")]
        elif "|" in line:
            parts = [p.strip() for p in line.split("|")]
        else:
            continue
        if len(parts) >= 2 and parts[0] and parts[1]:
            # Preserve all '|' quiz distractors beyond column 2.
            hint = "|".join(p for p in parts[2:] if p) if len(parts) > 2 else ""
            rows.append({"front": parts[0], "back": parts[1], "hint": hint})
    return rows


def build_from_file(src: Path, out_dir: Path) -> Path | None:
    ext = src.suffix.lower()
    if ext == ".csv":
        rows = csv2deck.read_csv_rows(src)
    elif ext == ".md":
        rows = parse_markdown_cards(src.read_text(encoding="utf-8-sig"))
    elif ext == ".txt":
        rows = parse_text_cards(src.read_text(encoding="utf-8-sig"))
    else:
        return None
    if not rows:
        print(f"SKIP {src.name}: no cards parsed")
        return None
    title = src.stem.replace("_", " ").replace("-", " ").title()
    deck_bytes = csv2deck.build_deck(rows, name=title)
    csv2deck.verify_deck(deck_bytes)
    dest = out_dir / f"{src.stem}.deck"
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".tmp")
    tmp.write_bytes(deck_bytes)
    os.replace(tmp, dest)
    print(f"BUILT {src.name} -> {dest} ({len(deck_bytes):,} B, {len(rows)} cards)")
    return dest


def scan_once(inbox: Path, out_dir: Path, seen: dict[Path, float]) -> tuple[int, int]:
    inbox.mkdir(parents=True, exist_ok=True)
    built = 0
    failed = 0
    for src in sorted(inbox.iterdir()):
        if not src.is_file() or src.suffix.lower() not in (".csv", ".md", ".txt"):
            continue
        mtime = src.stat().st_mtime
        if seen.get(src) == mtime:
            continue
        try:
            if build_from_file(src, out_dir) is not None:
                built += 1
            seen[src] = mtime
        except Exception as exc:
            failed += 1
            print(f"ERROR {src.name}: {exc}", file=sys.stderr)
    return built, failed


def main() -> int:
    parser = argparse.ArgumentParser(description="Watch sync/inbox/ and auto-build verified .deck files.")
    parser.add_argument("--inbox", type=Path, default=Path("sync/inbox"))
    parser.add_argument("--out-dir", type=Path, default=Path("decks"))
    parser.add_argument("--interval", type=float, default=2.0, help="Polling interval in seconds")
    parser.add_argument("--once", action="store_true", help="Process existing inbox files once and exit")
    args = parser.parse_args()

    seen: dict[Path, float] = {}
    if args.once:
        n, failed = scan_once(args.inbox, args.out_dir, seen)
        print(f"Processed inbox once: {n} deck(s) built, {failed} error(s).")
        return 1 if failed > 0 else 0

    print(f"Watching {args.inbox} -> {args.out_dir} (Ctrl+C to stop)...")
    try:
        while True:
            scan_once(args.inbox, args.out_dir, seen)
            time.sleep(max(0.5, args.interval))
    except KeyboardInterrupt:
        print("\nStopped.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
