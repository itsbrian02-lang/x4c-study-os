#!/usr/bin/env python3
"""Anki .apkg, Quizlet/TSV, and Markdown table importer for X4C Study OS.

Pure Python 3 stdlib (uses zipfile + sqlite3 + html). Converts into verified
INKD v1 .deck binaries via tools/csv2deck.py.

Usage:
  python tools/import_decks.py mydeck.apkg -o decks/mydeck.deck
  python tools/import_decks.py quizlet_export.tsv -o decks/quizlet.deck --name "Quizlet"
  python tools/import_decks.py notes.md -o decks/notes.deck
"""

from __future__ import annotations

import argparse
import csv
import html
import os
from pathlib import Path
import re
import sqlite3
import sys
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import csv2deck  # noqa: E402
import watch_decks  # noqa: E402

_TAG_RE = re.compile(r"<[^>]+>")


def strip_html(text: str) -> str:
    clean = re.sub(r"<br\s*/?>", " ", text, flags=re.I)
    clean = _TAG_RE.sub("", clean)
    return re.sub(r"\s+", " ", html.unescape(clean)).strip()


def _decompress_zstd(raw: bytes) -> bytes:
    try:
        from compression import zstd as stdlib_zstd  # type: ignore[import-not-found]
        return stdlib_zstd.decompress(raw)
    except ImportError:
        pass
    try:
        import zstandard  # type: ignore[import-not-found]
        return zstandard.ZstdDecompressor().decompress(raw)
    except ImportError as exc:
        raise ValueError(
            "Anki .anki21b (zstd-compressed) deck requires Python 3.14+ compression.zstd or 'pip install zstandard'"
        ) from exc


def import_apkg(path: Path) -> list[dict[str, str]]:
    rows: list[dict[str, str]] = []
    with tempfile.TemporaryDirectory() as td:
        with zipfile.ZipFile(path, "r") as zf:
            names = set(zf.namelist())
            if "collection.anki21b" in names:
                db_bytes = _decompress_zstd(zf.read("collection.anki21b"))
                db_name = "collection.anki21"
            else:
                db_name = next((n for n in ("collection.anki21", "collection.anki2") if n in names), None)
                if not db_name:
                    raise ValueError("No collection.anki2/anki21/anki21b SQLite DB found inside .apkg")
                db_bytes = zf.read(db_name)
            db_path = Path(td) / db_name
            db_path.write_bytes(db_bytes)
        conn = sqlite3.connect(str(db_path))
        try:
            for (flds, tags) in conn.execute("SELECT flds, tags FROM notes"):
                parts = flds.split("\x1f")
                if len(parts) < 2:
                    continue
                front = strip_html(parts[0])
                back = strip_html(parts[1])
                hint = strip_html(parts[2]) if len(parts) > 2 else ""
                if front or back:
                    rows.append({"front": front, "back": back, "hint": hint, "tags": (tags or "").strip()})
        finally:
            conn.close()
    return rows


def import_tsv(path: Path) -> list[dict[str, str]]:
    rows: list[dict[str, str]] = []
    with path.open("r", encoding="utf-8-sig", newline="") as fh:
        reader = csv.reader(fh, delimiter="\t")
        for parts in reader:
            if not parts or not any(c.strip() for c in parts):
                continue
            if parts[0].lstrip().startswith("#") or len(parts) < 2:
                continue
            front, back = parts[0].strip(), parts[1].strip()
            if front.lower() in ("front", "term", "prompt", "question") and back.lower() in (
                "back",
                "definition",
                "answer",
            ):
                continue
            if front:
                hint = "|".join(p.strip() for p in parts[2:] if p.strip()) if len(parts) > 2 else ""
                rows.append({"front": front, "back": back, "hint": hint})
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description="Import .apkg, TSV/Quizlet, CSV, or Markdown tables into .deck.")
    parser.add_argument("input", type=Path)
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("--name", default=None)
    args = parser.parse_args()

    ext = args.input.suffix.lower()
    if ext == ".apkg":
        rows = import_apkg(args.input)
    elif ext in (".tsv", ".txt"):
        rows = import_tsv(args.input)
    elif ext == ".md":
        rows = watch_decks.parse_markdown_cards(args.input.read_text(encoding="utf-8-sig"))
    elif ext == ".csv":
        rows = csv2deck.read_csv_rows(args.input)
    else:
        raise ValueError(f"Unsupported input extension: {ext}")

    if not rows:
        raise ValueError(f"No cards extracted from {args.input}")
    name = args.name or args.input.stem.replace("_", " ").title()
    data = csv2deck.build_deck(rows, name=name)
    csv2deck.verify_deck(data)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = args.output.with_suffix(args.output.suffix + ".tmp")
    tmp_path.write_bytes(data)
    os.replace(tmp_path, args.output)
    print(f"Imported {args.input} -> {args.output} ({len(data):,} B, {len(rows)} cards)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
