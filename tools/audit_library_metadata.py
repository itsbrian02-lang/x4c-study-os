#!/usr/bin/env python3
"""Audit and cleanly repair EPUB genres, title capitalization, and author names.

Pure Python standard library (zero external dependencies).
Updates OPF metadata in-place atomically via a temporary ZIP file while preserving
exact filenames/paths so BKLD hashes, reading progress, omnibus breaks, and per-book
woodcut icon hashes remain completely intact.

Usage:
  python tools/audit_library_metadata.py --books-dir D:\\Books --audit
  python tools/audit_library_metadata.py --books-dir D:\\Books --apply
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET
import zipfile

DC_NS = "http://purl.org/dc/elements/1.1/"
OPF_NS = "http://www.idpf.org/2007/opf"
XML_NS = "http://www.w3.org/XML/1998/namespace"

# Exact verified metadata repairs keyed by POSIX path relative to --books-dir.
# Values are dicts with optional keys: "title", "creator", "subject".
FIXES: dict[str, dict[str, str]] = {
    # --- Genre fixes ---
    "Economics/Naked Economics - Wheelan, Charles.epub": {
        "creator": "Charles Wheelan",
        "subject": "Economics",
    },
    "Economics/The Accidental Superpower - Peter Zeihan.epub": {
        "creator": "Peter Zeihan",
        "subject": "Economics",
    },
    "Economics/The Black Swan - Nassim Nicholas Taleb.epub": {
        "subject": "Economics",
    },
    "Economics/The Wealth of Nations - Adam Smith.epub": {
        "title": "The Wealth of Nations",
        "creator": "Adam Smith",
        "subject": "Economics",
    },
    "Economics/Why Nations Fail - Daron Acemoglu.epub": {
        "subject": "Economics",
    },
    # --- Title capitalization & formatting fixes ---
    "Fiction/The Call of the Wild - Jack London.epub": {
        "title": "The Call of the Wild",
    },
    "History/Battle Field Angels - Mcgaugh, Scott.epub": {
        "title": "Battlefield Angels",
    },
    "History/Surgeon In Blue - Scott McGaugh.epub": {
        "title": "Surgeon in Blue",
    },
    "History/The Autobiography of Benjamin Franklin - Benjamin Franklin.epub": {
        "title": "The Autobiography of Benjamin Franklin",
    },
    "History/The Origin of Species - Charles Darwin.epub": {
        "title": "On the Origin of Species",
    },
    "Philosophy/Walden - Henry David Thoreau.epub": {
        "title": "Walden, and On the Duty of Civil Disobedience",
    },
    "Sci-Fi & Fantasy/Frankenstein - Mary Shelley.epub": {
        "title": "Frankenstein; or, The Modern Prometheus",
        "creator": "Mary Shelley",
    },
    "Sci-Fi & Fantasy/The War of the Worlds - H. G. Wells.epub": {
        "title": "The War of the Worlds",
    },
    # --- Author normalization fixes ---
    "Fiction/The Hound of the Baskervilles - Sir Arthur Conan Doyle.epub": {
        "creator": "Arthur Conan Doyle",
    },
    "Finance/The Simple Path to Wealth - JL Collins.epub": {
        "creator": "J. L. Collins",
    },
    "History/South - Ernest Shackleton.epub": {
        "creator": "Ernest Shackleton",
    },
    "Philosophy/Letters from a Stoic - Seneca.epub": {
        "creator": "Seneca",
    },
    "Philosophy/The Art of War - Sun Tzu.epub": {
        "creator": "Sun Tzu",
    },
    "Philosophy/Thus Spake Zarathustra - Friedrich Nietzsche.epub": {
        "creator": "Friedrich Nietzsche",
    },
    "Sci-Fi & Fantasy/Flatland - Edwin A. Abbott.epub": {
        "creator": "Edwin A. Abbott",
    },
}

JUNK_SUBJECTS = {
    "", "epub", "epub2", "epub3", "epub 3", "ebook", "e-book", "calibre",
    "general", "unknown", "uncategorized", "none", "n/a", "misc", "other",
    "books", "nonfiction", "non-fiction", "non fiction", "sci_history", "sci_culture",
}


def find_opf_path(zf: zipfile.ZipFile) -> str | None:
    if "META-INF/container.xml" in zf.namelist():
        croot = ET.fromstring(zf.read("META-INF/container.xml"))
        for el in croot.iter():
            if el.tag.endswith("rootfile") and el.attrib.get("full-path"):
                return el.attrib["full-path"]
    return next((n for n in zf.namelist() if n.lower().endswith(".opf")), None)


def read_opf_meta(ep_path: Path) -> tuple[str, str, list[str], str | None]:
    with zipfile.ZipFile(ep_path, "r") as zf:
        opf = find_opf_path(zf)
        if not opf or opf not in zf.namelist():
            return "", "", [], None
        root = ET.fromstring(zf.read(opf))
        title = ""
        creator = ""
        subjects: list[str] = []
        for el in root.iter():
            tag = el.tag.split("}")[-1].lower()
            txt = (el.text or "").strip()
            if tag == "title" and not title and txt:
                title = txt
            elif tag == "creator" and not creator and txt:
                creator = txt
            elif tag == "subject" and txt:
                subjects.append(txt)
        return title, creator, subjects, opf


def _replace_or_insert_dc_tag(opf_text: str, local_name: str, new_value: str) -> str:
    """Surgical regex OPF XML update preserving all namespaces, attributes, and indentation."""
    escaped = (
        new_value.replace("&", "&amp;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
    )
    # Match first <dc:tag ...>...</dc:tag> (case-insensitive tag prefix check)
    pat = re.compile(rf"(<dc:{local_name}(?:\s[^>]*)?>)(.*?)(</dc:{local_name}>)", re.DOTALL)
    m = pat.search(opf_text)
    if m:
        if local_name == "subject":
            # Collapse duplicate junk <dc:subject> tags after replacing the first one.
            updated = pat.sub(lambda mm: f"{mm.group(1)}{escaped}{mm.group(3)}", opf_text, count=1)
            first_end = pat.search(updated).end()
            head = updated[:first_end]
            tail = pat.sub("", updated[first_end:])
            # Drop now-blank lines created by removing extra subject tags
            tail = re.sub(r"\n[ \t]*\n+", "\n", tail)
            return head + tail
        return updated_first(pat, opf_text, escaped)

    # Self-closing empty tag <dc:tag .../>
    sc_pat = re.compile(rf"<dc:{local_name}(\s[^>]*)?/>")
    if sc_pat.search(opf_text):
        return sc_pat.sub(lambda mm: f"<dc:{local_name}{mm.group(1) or ''}>{escaped}</dc:{local_name}>", opf_text, count=1)

    # Otherwise insert right before </metadata>
    meta_end = re.search(r"</(?:[\w.-]+:)?metadata>", opf_text)
    if not meta_end:
        raise RuntimeError(f"Could not find </metadata> in OPF while inserting dc:{local_name}")
    insert = f"    <dc:{local_name}>{escaped}</dc:{local_name}>\n"
    return opf_text[: meta_end.start()] + insert + opf_text[meta_end.start() :]


def updated_first(pat: re.Pattern[str], text: str, escaped: str) -> str:
    return pat.sub(lambda mm: f"{mm.group(1)}{escaped}{mm.group(3)}", text, count=1)


def apply_epub_fix(ep_path: Path, updates: dict[str, str]) -> bool:
    tmp_path = ep_path.with_suffix(ep_path.suffix + ".meta.tmp")
    try:
        with zipfile.ZipFile(ep_path, "r") as zin:
            opf = find_opf_path(zin)
            if not opf or opf not in zin.namelist():
                raise RuntimeError(f"Missing OPF in {ep_path}")
            opf_bytes = zin.read(opf)
            opf_text = opf_bytes.decode("utf-8")
            new_text = opf_text
            for field, value in updates.items():
                new_text = _replace_or_insert_dc_tag(new_text, field, value)
            if new_text == opf_text:
                return False
            # Validate modified OPF parses cleanly as XML before writing ZIP.
            ET.fromstring(new_text.encode("utf-8"))

            with zipfile.ZipFile(tmp_path, "w") as zout:
                infos = zin.infolist()
                # Ensure mimetype is written FIRST and uncompressed per EPUB spec.
                infos_sorted = sorted(infos, key=lambda zi: (0 if zi.filename == "mimetype" else 1))
                for zi in infos_sorted:
                    data = new_text.encode("utf-8") if zi.filename == opf else zin.read(zi.filename)
                    new_zi = zipfile.ZipInfo(zi.filename, date_time=zi.date_time)
                    new_zi.compress_type = zipfile.ZIP_STORED if zi.filename == "mimetype" else zi.compress_type
                    new_zi.external_attr = zi.external_attr
                    new_zi.create_system = zi.create_system
                    new_zi.flag_bits = zi.flag_bits & ~0x08  # clear data-descriptor bit
                    zout.writestr(new_zi, data)

        # Verify every CRC in the newly written archive BEFORE replacing the live file.
        with zipfile.ZipFile(tmp_path, "r") as zchk:
            bad = zchk.testzip()
            if bad is not None:
                raise RuntimeError(f"ZIP integrity check failed on member {bad} in {tmp_path}")

        os.replace(tmp_path, ep_path)
        return True
    except Exception:
        if tmp_path.exists():
            tmp_path.unlink()
        raise


def main() -> int:
    ap = argparse.ArgumentParser(description="Audit/fix EPUB genres, title capitalization, and author names.")
    ap.add_argument("--books-dir", type=Path, required=True)
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument("--audit", action="store_true")
    mode.add_argument("--apply", action="store_true")
    args = ap.parse_args()

    if not args.books_dir.is_dir():
        print(f"ERROR: books dir not found: {args.books_dir}", file=sys.stderr)
        return 1

    epubs = sorted(args.books_dir.rglob("*.epub"))
    corrupt: list[tuple[str, int, str]] = []
    junk_genres: list[tuple[str, list[str]]] = []
    pending_fixes: list[tuple[str, dict[str, str], str, str, list[str]]] = []
    applied_count = 0

    for ep in epubs:
        rel = ep.relative_to(args.books_dir).as_posix()
        try:
            title, creator, subjects, opf = read_opf_meta(ep)
        except Exception as exc:
            corrupt.append((rel, ep.stat().st_size, str(exc)))
            continue
        if not opf:
            corrupt.append((rel, ep.stat().st_size, "missing OPF"))
            continue

        if rel in FIXES:
            want = FIXES[rel]
            diff: dict[str, str] = {}
            if "title" in want and title != want["title"]:
                diff["title"] = want["title"]
            if "creator" in want and creator != want["creator"]:
                diff["creator"] = want["creator"]
            if "subject" in want and subjects != [want["subject"]]:
                diff["subject"] = want["subject"]
            if diff:
                if args.apply:
                    if apply_epub_fix(ep, diff):
                        applied_count += 1
                        print(f"FIXED   {rel}: {diff}")
                else:
                    pending_fixes.append((rel, diff, title, creator, subjects))

        # Re-read for final junk-subject check
        if args.apply and rel in FIXES:
            title, creator, subjects, _ = read_opf_meta(ep)
        first_subj = subjects[0].strip().lower() if subjects else ""
        if not subjects or first_subj in JUNK_SUBJECTS:
            junk_genres.append((rel, subjects))

    print(f"\nSUMMARY: scanned={len(epubs)} valid={len(epubs) - len(corrupt)} corrupt={len(corrupt)}")
    for rel, sz, err in corrupt:
        print(f"  CORRUPT {rel} ({sz} B): {err}")
    if args.audit:
        print(f"  PENDING_FIXES={len(pending_fixes)}")
        for rel, diff, old_t, old_a, old_s in pending_fixes:
            print(f"    {rel}: {diff} (was title={old_t!r}, author={old_a!r}, subj={old_s!r})")
    else:
        print(f"  APPLIED_FILES={applied_count}")
    print(f"  JUNK_OR_EMPTY_GENRES={len(junk_genres)}")
    for rel, subj in junk_genres:
        print(f"    GENRE_ISSUE {rel}: {subj!r}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
