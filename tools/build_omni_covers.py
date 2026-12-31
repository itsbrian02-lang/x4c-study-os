#!/usr/bin/env python3
"""Auto-detect omnibus EPUBs and generate matching 1-bit BMP part covers for X4C Study OS.

Reads:
  - <sd>/inkcards/state/books_stats.rev (BKLD v2, omnibusSubCount >= 2)
  - <sd>/inkcards/omnibus/<fnv1a32_hex8>.breaks
  - <sd>/Books/**/*.epub (extracts sub-book titles from NCX TOC, including nested anthologies)

Writes crisp uncompressed 1-bit bottom-up BMPs (208x312, 2:3 portrait, pure #000000 / #FFFFFF)
matching CrossPoint's exact BMP header & palette format to:
  <sd>/inkcards/omni_covers/<fnv1a32_hex8>_p<part>.bmp   (1-indexed _p1.bmp .. _pN.bmp)

Hash parity: exact FNV-1a 32-bit over normalized SD path (trimmed, '\\' -> '/', ASCII lowercased),
matching inkcards::BookLedger::computeBookHash().
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import posixpath
import re
import struct
import sys
from urllib.parse import unquote
import zipfile
import xml.etree.ElementTree as ET
import zlib

from PIL import Image, ImageDraw, ImageFont

# 208x312 exact 2:3 portrait (1:1 crisp inside SHELF hero 208x326, clean downscale on Home 123x192)
OUT_W = 208
OUT_H = 312
SS = 2  # 2x supersample before crisp 1-bit threshold
CW = OUT_W * SS
CH = OUT_H * SS

BOILERPLATE_SUB = {
    "cover", "title page", "copyright", "copyright page", "contents", "table of contents",
    "about the author", "other books by this author", "other titles",
    "dedication", "acknowledgments", "acknowledgements", "map", "dramatis personae",
    "a guide to the guide", "introduction", "foreword", "preface", "prologue",
    "note to the reader", "author's note", "epigraph", "list of illustrations",
    "afterword", "appendix", "index", "bibliography", "notes", "source notes",
    "photo credits",
}

ROMAN_NUMERALS = (
    "", "I", "II", "III", "IV", "V", "VI", "VII", "VIII",
    "IX", "X", "XI", "XII", "XIII", "XIV", "XV", "XVI",
)


def normalize_book_key(raw: str) -> str:
    s = raw.strip().replace("\\", "/")
    # ASCII lowercase matching BookLedger.cpp normalizeKey()
    return "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in s)


def compute_book_hash(sd_path: str, title: str = "") -> int:
    key = normalize_book_key(sd_path) if sd_path else normalize_book_key(title)
    if not key:
        return 0
    h = 0x811C9DC5
    for b in key.encode("utf-8"):
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return 1 if h == 0 else h


def parse_bkld_omnibuses(rev_path: Path) -> dict[int, tuple[str, int]]:
    """Return {bookHash: (title, omnibusSubCount)} for BKLD v2 entries with omnibusSubCount >= 2."""
    out: dict[int, tuple[str, int]] = {}
    if not rev_path.is_file():
        return out
    data = rev_path.read_bytes()
    if len(data) < 16 or data[:4] != b"BKLD" or data[4] != 2:
        return out
    count = struct.unpack_from("<H", data, 6)[0]
    if len(data) != 12 + count * 64 + 4:
        return out
    stored_crc = struct.unpack_from("<I", data, len(data) - 4)[0]
    if (zlib.crc32(data[:-4]) & 0xFFFFFFFF) != stored_crc:
        return out
    for i in range(count):
        rec = data[12 + i * 64 : 12 + (i + 1) * 64]
        book_hash = struct.unpack_from("<I", rec, 0)[0]
        omni_sub = rec[19]
        title = rec[22:64].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
        if omni_sub >= 2:
            out[book_hash] = (title, omni_sub)
    return out


def parse_breaks_dir(breaks_dir: Path) -> dict[int, int]:
    """Return {bookHash: subCount} from <hex8>.breaks files."""
    out: dict[int, int] = {}
    if not breaks_dir.is_dir():
        return out
    for p in sorted(breaks_dir.glob("*.breaks")):
        stem = p.stem.lower()
        if not re.fullmatch(r"[0-9a-f]{8}", stem):
            continue
        txt = p.read_text(encoding="utf-8", errors="ignore").strip()
        m = re.match(r"^(\d+)", txt)
        if m:
            n = int(m.group(1))
            if 2 <= n <= 16:
                out[int(stem, 16)] = n
    return out


def clean_toc_label(label: str, author: str = "") -> str:
    s = label.replace("\u2019", "'").replace("\u2018", "'").replace("\u201c", '"').replace("\u201d", '"')
    s = s.replace("\u2014", " - ").replace("\u2013", " - ")
    s = re.sub(r"\s+", " ", s).strip()
    # Strip verbose ": Book III of ..." anthology suffixes without stripping real "by" phrases in titles.
    s = re.sub(r":\s*Book\s+[IVX0-9]+\s+of\s+.*$", "", s, flags=re.IGNORECASE).strip()
    if author:
        m = re.match(r"^(.*?)\s+by\s+(.+)$", s, flags=re.IGNORECASE)
        if m:
            tail_words = re.findall(r"[a-z0-9]+", m.group(2).lower())
            author_words = set(re.findall(r"[a-z0-9]+", author.lower()))
            if tail_words and all(w in author_words for w in tail_words):
                s = m.group(1).strip()
    return s


def is_junk_toc_entry(raw: str) -> bool:
    low = clean_toc_label(raw).lower()
    if not low or low in BOILERPLATE_SUB:
        return True
    if low.startswith("books by "):
        return True
    if "undeleted scene" in low or "anthology" in low:
        return True
    if re.fullmatch(r"(?:part|chapter|book)\s+[ivx0-9]+", low):
        return True
    return False


def _build_spine_href_map(zf: zipfile.ZipFile) -> dict[str, int]:
    """Return normalized archive-relative path -> 0-based OPF spine index."""
    spine_map: dict[str, int] = {}
    opf_name = next((n for n in zf.namelist() if n.lower().endswith(".opf")), None)
    if not opf_name:
        return spine_map
    opf_dir = posixpath.dirname(opf_name.replace("\\", "/"))
    try:
        root = ET.fromstring(zf.read(opf_name))
    except (ET.ParseError, KeyError, zipfile.BadZipFile):
        return spine_map
    manifest: dict[str, str] = {}
    spine_ids: list[str] = []
    for el in root.iter():
        tag = el.tag.split("}")[-1]
        if tag == "item":
            item_id = el.attrib.get("id", "")
            href = el.attrib.get("href", "")
            if item_id and href:
                clean_href = unquote(href.split("#", 1)[0]).replace("\\", "/")
                full_href = posixpath.normpath(posixpath.join(opf_dir, clean_href) if opf_dir else clean_href)
                manifest[item_id] = full_href.lower()
        elif tag == "itemref":
            idref = el.attrib.get("idref", "")
            if idref:
                spine_ids.append(idref)
    for idx, idref in enumerate(spine_ids):
        href = manifest.get(idref)
        if href and href not in spine_map:
            spine_map[href] = idx
    return spine_map


def extract_sub_books_from_epub(epub_path: Path, expected_count: int, author: str = "") -> list[tuple[str, int | None]]:
    """Extract (sub_book_title, optional_spine_index) pairs from EPUB NCX + OPF spine."""
    entries: list[tuple[str, int | None]] = []
    try:
        zf_ctx = zipfile.ZipFile(epub_path, "r")
    except (zipfile.BadZipFile, OSError):
        return [(f"Part {i}", None) for i in range(1, expected_count + 1)]
    with zf_ctx as zf:
        ncx_name = next((n for n in zf.namelist() if n.lower().endswith(".ncx")), None)
        if not ncx_name:
            return [(f"Part {i}", None) for i in range(1, expected_count + 1)]
        ncx_dir = posixpath.dirname(ncx_name.replace("\\", "/"))
        spine_map = _build_spine_href_map(zf)
        try:
            root = ET.fromstring(zf.read(ncx_name))
        except (ET.ParseError, KeyError, zipfile.BadZipFile):
            return [(f"Part {i}", None) for i in range(1, expected_count + 1)]
        nav_map = next((el for el in root.iter() if el.tag.endswith("navMap")), None)
        if nav_map is None:
            return [(f"Part {i}", None) for i in range(1, expected_count + 1)]

        def nav_label(np: ET.Element) -> str:
            for c in list(np):
                if c.tag.endswith("navLabel"):
                    for t in c.iter():
                        if t.tag.endswith("text") and t.text:
                            return t.text.strip()
            return ""

        def nav_spine(np: ET.Element) -> int | None:
            for c in list(np):
                if c.tag.endswith("content"):
                    src = c.attrib.get("src", "")
                    if src:
                        clean_src = unquote(src.split("#", 1)[0]).replace("\\", "/")
                        full_src = posixpath.normpath(posixpath.join(ncx_dir, clean_src) if ncx_dir else clean_src)
                        return spine_map.get(full_src.lower())
            return None

        def collect_children(container: ET.Element) -> list[ET.Element]:
            return [c for c in list(container) if c.tag.endswith("navPoint")]

        top = collect_children(nav_map)
        direct_clean: list[tuple[str, int | None]] = []
        expanded: list[tuple[str, int | None]] = []
        for np in top:
            lbl = nav_label(np)
            cl = clean_toc_label(lbl, author)
            sp = nav_spine(np)
            if "anthology" in lbl.lower():
                for child in collect_children(np):
                    c_lbl = nav_label(child)
                    c_cl = clean_toc_label(c_lbl, author)
                    if not is_junk_toc_entry(c_lbl):
                        expanded.append((c_cl, nav_spine(child)))
            elif not is_junk_toc_entry(lbl):
                direct_clean.append((cl, sp))
                expanded.append((cl, sp))

        if len(expanded) >= expected_count:
            entries = expanded[:expected_count]
        elif len(direct_clean) >= expected_count:
            entries = direct_clean[:expected_count]
        else:
            entries = expanded if expanded else direct_clean
            while len(entries) < expected_count:
                entries.append((f"Part {len(entries) + 1}", None))
    return entries


def extract_sub_titles_from_epub(epub_path: Path, expected_count: int, author: str = "") -> list[str]:
    """Extract sub-book titles from EPUB NCX (supports flat & 1-level nested anthologies)."""
    return [title for title, _ in extract_sub_books_from_epub(epub_path, expected_count, author=author)]


def extract_author_series(epub_path: Path) -> tuple[str, str]:
    """Return (author, series_title) from EPUB OPF metadata."""
    author = ""
    series = epub_path.stem.split(" - ")[0].strip()
    try:
        with zipfile.ZipFile(epub_path, "r") as zf:
            opf = next((n for n in zf.namelist() if n.lower().endswith(".opf")), None)
            if opf:
                root = ET.fromstring(zf.read(opf))
                for el in root.iter():
                    tag = el.tag.split("}")[-1]
                    if tag == "creator" and el.text and not author:
                        author = el.text.strip()
                    elif tag == "title" and el.text:
                        series = el.text.strip()
    except Exception:
        pass
    series = re.sub(r"\s*Anthology\s*$", "", series, flags=re.IGNORECASE).strip()
    series = re.sub(r"\s*Library\s+E-Book\s+Box\s+Set.*$", " Library", series, flags=re.IGNORECASE).strip()
    return author, series


def load_font(candidates: tuple[str, ...], size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    font_dirs: list[Path] = []
    windir = os.environ.get("WINDIR")
    if windir:
        font_dirs.append(Path(windir) / "Fonts")
    font_dirs.extend([
        Path("/usr/share/fonts/truetype/dejavu"),
        Path("/usr/share/fonts/truetype/liberation"),
        Path("/Library/Fonts"),
        Path("/System/Library/Fonts/Supplemental"),
    ])
    fallback_names = ("DejaVuSerif-Bold.ttf", "DejaVuSans-Bold.ttf", "LiberationSerif-Bold.ttf", "Georgia.ttf")
    for fdir in font_dirs:
        if not fdir.is_dir():
            continue
        for name in candidates + fallback_names:
            p = fdir / name
            if p.is_file():
                try:
                    return ImageFont.truetype(str(p), size)
                except OSError:
                    pass
    return ImageFont.load_default()


def wrap_lines(d: ImageDraw.ImageDraw, text: str, font: ImageFont.ImageFont, max_w: int) -> list[str]:
    words = text.split()
    if not words:
        return []
    lines: list[str] = []
    cur = words[0]
    for w in words[1:]:
        cand = cur + " " + w
        bb = d.textbbox((0, 0), cand, font=font)
        if (bb[2] - bb[0]) <= max_w:
            cur = cand
        else:
            lines.append(cur)
            cur = w
    lines.append(cur)
    return lines


def draw_centered(d: ImageDraw.ImageDraw, y: int, text: str, font: ImageFont.ImageFont, fill: int) -> int:
    bb = d.textbbox((0, 0), text, font=font)
    tw = bb[2] - bb[0]
    th = bb[3] - bb[1]
    d.text(((CW - tw) // 2 - bb[0], y - bb[1]), text, font=font, fill=fill)
    return th


def draw_diamond(d: ImageDraw.ImageDraw, cx: int, cy: int, r: int, fill: int | None, outline: int) -> None:
    d.polygon([(cx, cy - r), (cx + r, cy), (cx, cy + r), (cx - r, cy)], fill=fill, outline=outline)


def render_part_cover_1bit(part: int, total: int, part_title: str, series_title: str, author: str, dark_bg: bool) -> Image.Image:
    """Render a crisp 208x312 pure 1-bit BMP cover (zero grey speckle, woodcut editorial polish)."""
    bg = 0 if dark_bg else 255
    fg = 255 if dark_bg else 0
    im = Image.new("L", (CW, CH), bg)
    d = ImageDraw.Draw(im)

    # Double hairline editorial border + corner diamonds
    m1, m2 = 14, 22
    d.rectangle([m1, m1, CW - 1 - m1, CH - 1 - m1], outline=fg, width=3)
    d.rectangle([m2, m2, CW - 1 - m2, CH - 1 - m2], outline=fg, width=1)
    for cx0, sx in ((m1, 1), (CW - 1 - m1, -1)):
        for cy0, sy in ((m1, 1), (CH - 1 - m1, -1)):
            draw_diamond(d, cx0 + sx * 4, cy0 + sy * 4, 8, fill=bg, outline=fg)
            draw_diamond(d, cx0 + sx * 4, cy0 + sy * 4, 3, fill=fg, outline=fg)

    # Top solid inverted pill badge: "BOOK X OF N"
    pill_font = load_font(("bahnschrift.ttf", "arialbd.ttf", "calibrib.ttf"), 21)
    pill_txt = f"BOOK {part} OF {total}"
    pbb = d.textbbox((0, 0), pill_txt, font=pill_font)
    ptw, pth = pbb[2] - pbb[0], pbb[3] - pbb[1]
    pw, ph = ptw + 32, pth + 14
    px, py = (CW - pw) // 2, 46
    d.rectangle([px, py, px + pw, py + ph], fill=fg)
    d.text((px + 16 - pbb[0], py + 7 - pbb[1]), pill_txt, font=pill_font, fill=bg)

    # Clean sub-book title (auto-scaled so long titles fit cleanly with generous margins)
    max_tw = CW - 94
    chosen_font = None
    lines: list[str] = []
    for fsz in (46, 40, 36, 32, 28, 25, 22):
        cand_f = load_font(("constanb.ttf", "georgiab.ttf", "timesbd.ttf"), fsz)
        cand_lines = wrap_lines(d, part_title.upper(), cand_f, max_tw)
        step = int(fsz * 1.12)
        if len(cand_lines) <= 4 and (step * len(cand_lines) <= 185) and all((d.textbbox((0, 0), ln, font=cand_f)[2] - d.textbbox((0, 0), ln, font=cand_f)[0]) <= max_tw for ln in cand_lines):
            chosen_font = cand_f
            lines = cand_lines
            break
    if chosen_font is None:
        chosen_font = load_font(("constanb.ttf", "georgiab.ttf"), 22)
        lines = wrap_lines(d, part_title.upper(), chosen_font, max_tw)[:5]

    line_step = int(getattr(chosen_font, "size", 24) * 1.12)
    title_block_h = line_step * len(lines)
    title_y = 106 + max(0, (192 - title_block_h) // 2)
    for ln in lines:
        draw_centered(d, title_y, ln, chosen_font, fg)
        title_y += line_step

    # Center ornamental Roman-numeral medallion
    mcx, mcy = CW // 2, 386
    d.line([(68, mcy), (mcx - 74, mcy)], fill=fg, width=2)
    d.line([(mcx + 74, mcy), (CW - 68, mcy)], fill=fg, width=2)
    d.ellipse([mcx - 62, mcy - 62, mcx + 62, mcy + 62], fill=bg, outline=fg, width=4)
    d.ellipse([mcx - 51, mcy - 51, mcx + 51, mcy + 51], outline=fg, width=2)
    roman = ROMAN_NUMERALS[part] if part < len(ROMAN_NUMERALS) else str(part)
    rf = load_font(("constanb.ttf", "georgiab.ttf", "timesbd.ttf"), 48 if len(roman) <= 2 else (40 if len(roman) == 3 else 34))
    rbb = d.textbbox((0, 0), roman, font=rf)
    d.text((mcx - (rbb[2] - rbb[0]) // 2 - rbb[0], mcy - (rbb[3] - rbb[1]) // 2 - rbb[1]), roman, font=rf, fill=fg)

    # Series subtitle + author footer band
    short_series = series_title.upper()
    if len(short_series) > 48:
        short_series = short_series[:45].rstrip() + "..."
    sf = load_font(("constani.ttf", "georgiai.ttf", "timesi.ttf"), 17)
    s_lines = wrap_lines(d, short_series, sf, CW - 76)[:2]
    sy = 480 if len(s_lines) == 2 else 492
    for ln in s_lines:
        draw_centered(d, sy, ln, sf, fg)
        sy += 23

    d.line([(86, 540), (CW - 86, 540)], fill=fg, width=2)
    af = load_font(("bahnschrift.ttf", "constan.ttf", "georgia.ttf"), 22)
    auth_txt = (author or "").upper()
    if len(auth_txt) > 26:
        auth_txt = auth_txt[:23].rstrip() + "..."
    draw_centered(d, 554, auth_txt, af, fg)

    # Downsample to exact 208x312 and strictly snap to 1-bit palette (0=black, 1=white)
    small = im.resize((OUT_W, OUT_H), Image.Resampling.LANCZOS)
    return small


def write_crosspoint_1bit_bmp(gray: Image.Image, out_path: Path) -> None:
    """Write exact CrossPoint-compatible uncompressed 1-bit bottom-up BMP (offset=62, 0=black, 1=white)."""
    w, h = gray.size
    row_bytes = ((w + 31) // 32) * 4
    px = gray.load()
    pixel_data = bytearray(row_bytes * h)
    # Bottom-up row order (positive height in BITMAPINFOHEADER)
    for y in range(h):
        src_y = h - 1 - y
        row_off = y * row_bytes
        for x in range(w):
            if px[x, src_y] >= 128:
                pixel_data[row_off + (x >> 3)] |= 0x80 >> (x & 7)
    data_size = len(pixel_data)
    file_size = 62 + data_size
    file_hdr = struct.pack("<2sIHHI", b"BM", file_size, 0, 0, 62)
    info_hdr = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 1, 0, data_size, 3780, 3780, 2, 2)
    palette = b"\x00\x00\x00\x00\xff\xff\xff\x00"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = out_path.with_suffix(out_path.suffix + ".tmp")
    tmp_path.write_bytes(file_hdr + info_hdr + palette + pixel_data)
    os.replace(tmp_path, out_path)


def write_breaks_file(breaks_path: Path, total: int, sub_books: list[tuple[str, int | None]] | list[str]) -> None:
    """Atomically write <total> on line 1 followed by cleaned sub-book titles (optional |spineIndex)."""
    lines = [str(total)]
    for item in sub_books:
        if isinstance(item, tuple):
            t, sp = item
            clean_t = t.replace("\r", " ").replace("\n", " ").strip()
            lines.append(f"{clean_t}|{sp}" if sp is not None and sp >= 0 else clean_t)
        else:
            lines.append(item.replace("\r", " ").replace("\n", " ").strip())
    payload = ("\n".join(lines) + "\n").encode("utf-8")
    breaks_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = breaks_path.with_suffix(breaks_path.suffix + ".tmp")
    tmp_path.write_bytes(payload)
    os.replace(tmp_path, breaks_path)


def main() -> int:
    parser = argparse.ArgumentParser(description="Build 1-bit dynamic omnibus part covers for X4C Study OS.")
    parser.add_argument("--sd-root", type=Path, required=True, help="SD card root path")
    parser.add_argument("--preview-sheet", type=Path, default=None, help="Optional contact sheet PNG preview output")
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()

    sd_root = args.sd_root
    books_dir = sd_root / "Books"
    bkld_map = parse_bkld_omnibuses(sd_root / "inkcards" / "state" / "books_stats.rev")
    breaks_map = parse_breaks_dir(sd_root / "inkcards" / "omnibus")
    out_dir = sd_root / "inkcards" / "omni_covers"

    detected: dict[int, int] = dict(breaks_map)
    for bh, (_, sc) in bkld_map.items():
        detected[bh] = sc

    print(f"Detected {len(detected)} omnibus hash(es) from BKLD ({len(bkld_map)}) + .breaks ({len(breaks_map)}).")

    previews: list[tuple[str, Image.Image]] = []
    generated = 0
    for ep in sorted(books_dir.rglob("*.epub")):
        rel = str(ep.relative_to(books_dir)).replace("\\", "/")
        sd_path = f"/Books/{rel}"
        bh = compute_book_hash(sd_path)
        if bh not in detected:
            continue
        total = detected[bh]
        author, series = extract_author_series(ep)
        sub_books = extract_sub_books_from_epub(ep, total, author=author)
        titles = [t for t, _ in sub_books]
        spine_hits = sum(1 for _, sp in sub_books if sp is not None and sp >= 0)
        print(f"\n[{bh:08x}] {series} ({total} parts, {spine_hits} spines) — {author}")
        breaks_path = sd_root / "inkcards" / "omnibus" / f"{bh:08x}.breaks"
        if args.dry_run:
            print(f"  DRY  {breaks_path.name}  ({len(sub_books)} entries)")
        else:
            write_breaks_file(breaks_path, total, sub_books)
            print(f"  BRK  {breaks_path.name}  ({len(sub_books)} entries)")
        # Dark/light alternation by book hash so adjacent omnibuses feel distinct
        for idx, sub_title in enumerate(titles, 1):
            dark_bg = ((bh + idx) % 2 == 1)
            gray = render_part_cover_1bit(idx, total, sub_title, series, author, dark_bg=dark_bg)
            out_path = out_dir / f"{bh:08x}_p{idx}.bmp"
            if args.dry_run:
                print(f"  DRY  {out_path.name}  ({sub_title})")
            else:
                write_crosspoint_1bit_bmp(gray, out_path)
                print(f"  GEN  {out_path.name}  ({out_path.stat().st_size:,} B)  {sub_title}")
            if args.preview_sheet is not None:
                previews.append((f"{bh:08x} p{idx}/{total}", gray.convert("RGB")))
            generated += 1

    if args.preview_sheet is not None and previews:
        cols = 6
        rows = (len(previews) + cols - 1) // cols
        cw, ch, pad, lh = OUT_W, OUT_H, 12, 20
        canvas = Image.new("RGB", (cols * cw + (cols + 1) * pad, rows * (ch + lh) + (rows + 1) * pad), (96, 100, 108))
        dr = ImageDraw.Draw(canvas)
        for i, (lbl, tile) in enumerate(previews):
            r, c = divmod(i, cols)
            x = pad + c * (cw + pad)
            y = pad + r * (ch + lh + pad)
            canvas.paste(tile, (x, y))
            dr.text((x + 4, y + ch + 3), lbl, fill=(240, 240, 245))
        args.preview_sheet.parent.mkdir(parents=True, exist_ok=True)
        canvas.save(args.preview_sheet)
        print(f"\nSaved preview sheet -> {args.preview_sheet}")

    print(f"\nTotal omnibus part covers generated: {generated} -> {out_dir}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
