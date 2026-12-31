#!/usr/bin/env python3
"""Unit tests for tools/import_decks.py and tools/watch_decks.py (stdlib only)."""

from __future__ import annotations

from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import zipfile

_TOOLS_DIR = Path(__file__).resolve().parent
if str(_TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(_TOOLS_DIR))

import csv2deck  # noqa: E402
import import_decks  # noqa: E402
import watch_decks  # noqa: E402


def test_import_decks() -> None:
    assert import_decks.strip_html("<b>Hello</b><br/><i>world</i> &amp; more") == "Hello world & more"

    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        tsv = root / "sample.tsv"
        tsv.write_text(
            "# comment line\n"
            "Term\tDefinition\n"
            "Capital of France\tParis\tLyon\tNice\n"
            "H2O\tWater\n",
            encoding="utf-8",
        )
        rows = import_decks.import_tsv(tsv)
        assert len(rows) == 2
        assert rows[0]["front"] == "Capital of France"
        assert rows[0]["back"] == "Paris"
        assert rows[0]["hint"] == "Lyon|Nice"

        # Real SQLite collection.anki21 inside a temporary .apkg archive.
        db_path = root / "collection.anki21"
        conn = sqlite3.connect(str(db_path))
        try:
            conn.execute("CREATE TABLE notes (flds TEXT, tags TEXT)")
            conn.execute("INSERT INTO notes VALUES (?, ?)", ("<div>Q1</div>\x1f<b>A1</b>\x1fhint1", "tagA"))
            conn.execute("INSERT INTO notes VALUES (?, ?)", ("Q2\x1fA2", ""))
            conn.commit()
        finally:
            conn.close()

        apkg = root / "sample.apkg"
        with zipfile.ZipFile(apkg, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            zf.write(db_path, arcname="collection.anki21")

        apkg_rows = import_decks.import_apkg(apkg)
        assert len(apkg_rows) == 2
        assert apkg_rows[0] == {"front": "Q1", "back": "A1", "hint": "hint1", "tags": "tagA"}
        deck_bytes = csv2deck.build_deck(apkg_rows, name="Test Anki")
        info = csv2deck.verify_deck(deck_bytes)
        assert info["name"] == "Test Anki" and info["card_count"] == 2


def test_watch_decks() -> None:
    md = (
        "# Heading\n"
        "| Front | Back | Hint |\n"
        "| --- | --- | --- |\n"
        "| Capital of Japan | Tokyo | Osaka |\n"
        "C++ container :: std::vector | std::list\n"
        "Q: What is 2+2?\n"
        "A: 4\n"
        "std::vector keeps elements contiguous\n"
    )
    md_rows = watch_decks.parse_markdown_cards(md)
    assert len(md_rows) == 3, f"expected 3 md rows, got {md_rows}"
    assert md_rows[0]["back"] == "Tokyo" and md_rows[0]["hint"] == "Osaka"
    assert md_rows[1]["front"] == "C++ container" and md_rows[1]["back"] == "std::vector | std::list"
    assert md_rows[2] == {"front": "What is 2+2?", "back": "4"}

    txt = (
        "# comment\n"
        "Planet | Mars | Venus | Earth\n"
        "Element\tOxygen\tNitrogen\tCarbon\n"
    )
    txt_rows = watch_decks.parse_text_cards(txt)
    assert len(txt_rows) == 2
    assert txt_rows[0]["hint"] == "Venus|Earth"
    assert txt_rows[1]["hint"] == "Nitrogen|Carbon"

    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        inbox = root / "inbox"
        out_dir = root / "out"
        inbox.mkdir()
        (inbox / "valid_notes.md").write_text("Q: Sky color?\nA: Blue\n", encoding="utf-8")
        seen: dict[Path, float] = {}
        built, failed = watch_decks.scan_once(inbox, out_dir, seen)
        assert built == 1 and failed == 0
        built_deck = out_dir / "valid_notes.deck"
        assert built_deck.is_file()
        assert csv2deck.verify_deck(built_deck.read_bytes())["card_count"] == 1

        # CLI --once exits 0 on valid inbox, non-zero on malformed CSV.
        watcher = str(_TOOLS_DIR / "watch_decks.py")
        ok_proc = subprocess.run(
            [sys.executable, watcher, "--inbox", str(inbox), "--out-dir", str(out_dir), "--once"],
            capture_output=True, text=True, timeout=15,
        )
        assert ok_proc.returncode == 0, ok_proc.stderr

        (inbox / "bad.csv").write_text("wrongcol1,wrongcol2\na,b\n", encoding="utf-8")
        bad_proc = subprocess.run(
            [sys.executable, watcher, "--inbox", str(inbox), "--out-dir", str(out_dir), "--once"],
            capture_output=True, text=True, timeout=15,
        )
        assert bad_proc.returncode != 0


def main() -> int:
    test_import_decks()
    test_watch_decks()
    print("DECK TOOLS SELF-TEST OK: import_decks (HTML/TSV/APKG SQLite) + watch_decks (MD/TXT/CLI exit codes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
