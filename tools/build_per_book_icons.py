#!/usr/bin/env python3
"""Build per-book bespoke 1-bit woodcut emblems from 15 4x2 PGM sprite sheets.

Each output file is exactly 328 bytes (big-endian MSB-first 1bpp, bit=1 for dark ink):
  - Bytes 0..199:   40x40 icon (Shelf hero)
  - Bytes 200..327: 32x32 icon (Home hero & Shelf side previews)

Filenames match firmware x4c::warmBookIcon() exactly:
  - Standalone EPUB:    <out>/<fnv1a32_hex8>.bin
  - Omnibus sub-volume: <out>/<fnv1a32_hex8>_p<part>.bin  (1-indexed)

Hash parity: exact FNV-1a 32-bit over normalized SD path (trimmed, '\\' -> '/', ASCII lowercased),
matching inkcards::BookLedger::computeBookHash().
"""

from __future__ import annotations

import argparse
from pathlib import Path
import sys

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from build_book_icons import (  # noqa: E402
    HOME_BYTES,
    HOME_SIZE,
    SHELF_BYTES,
    SHELF_SIZE,
    extract_sheet_icons,
    pack_grid,
    save_png,
)

ICON_BLOB_BYTES = SHELF_BYTES + HOME_BYTES  # 328

# (sheet_1based, cell_0based, key_kind, sd_path_or_omni_key, display_label)
# key_kind == "book": hash computed from normalized SD path under D:\Books\
# key_kind == "omni": explicit "<hex8>_p<part>" matching D:\inkcards\omnibus\<hex8>.breaks
MANIFEST: tuple[tuple[int, int, str, str, str], ...] = (
    # Sheet 01 — Economics (5) + Finance (3)
    (1, 0, "book", "/Books/Economics/Naked Economics - Wheelan, Charles.epub", "Naked Economics"),
    (1, 1, "book", "/Books/Economics/The Accidental Superpower - Peter Zeihan.epub", "Accidental Superpower"),
    (1, 2, "book", "/Books/Economics/The Black Swan - Nassim Nicholas Taleb.epub", "The Black Swan"),
    (1, 3, "book", "/Books/Economics/The Wealth of Nations - Adam Smith.epub", "Wealth of Nations"),
    (1, 4, "book", "/Books/Economics/Why Nations Fail - Daron Acemoglu.epub", "Why Nations Fail"),
    (1, 5, "book", "/Books/Finance/A Random Walk Down Wall Street - Burton G. Malkiel.epub", "Random Walk"),
    (1, 6, "book", "/Books/Finance/I Will Teach You to Be Rich - Ramit Sethi.epub", "Teach You to Be Rich"),
    (1, 7, "book", "/Books/Finance/The Little Book of Common Sense Investing - John C. Bogle.epub", "Common Sense Investing"),
    # Sheet 02 — Finance (1) + Writing (3) + Self-Improvement (4)
    (2, 0, "book", "/Books/Finance/The Simple Path to Wealth - JL Collins.epub", "Simple Path to Wealth"),
    (2, 1, "book", "/Books/Writing/On Writing_ A Memoir of the Cra - Stephen King.epub", "On Writing"),
    (2, 2, "book", "/Books/Writing/Scene & Structure _ Elements of - Bickham, Jack.epub", "Scene & Structure"),
    (2, 3, "book", "/Books/Writing/The Emotional Craft of Fiction - Maass, Donald.epub", "Emotional Craft"),
    (2, 4, "book", "/Books/Self-Improvement/SAS Survival Handbook, Third Edition - John 'Lofty' Wiseman.epub", "SAS Survival"),
    (2, 5, "book", "/Books/Self-Improvement/Overthinking_ How to Declutter - Robert Leary.epub", "Overthinking"),
    (2, 6, "book", "/Books/Self-Improvement/The Subtle Art of Not Giving a Fuck - Mark Manson.epub", "Subtle Art"),
    (2, 7, "book", "/Books/Self-Improvement/Thinking in Bets_ Making Smarte - Annie Duke.epub", "Thinking in Bets"),
    # Sheet 03 — Self-Improvement (8)
    (3, 0, "book", "/Books/Self-Improvement/Deep Work - Cal Newport.epub", "Deep Work"),
    (3, 1, "book", "/Books/Self-Improvement/Atomic Habits_ An Easy & Proven - James Clear.epub", "Atomic Habits"),
    (3, 2, "book", "/Books/Self-Improvement/Black Box Thinking - Matthew Syed.epub", "Black Box Thinking"),
    (3, 3, "book", "/Books/Self-Improvement/Getting Things Done_ The Art of - David Allen.epub", "Getting Things Done"),
    (3, 4, "book", "/Books/Self-Improvement/Ego Is the Enemy - Ryan Holiday.epub", "Ego Is the Enemy"),
    (3, 5, "book", "/Books/Self-Improvement/Life Purpose - Mark Manson.epub", "Life Purpose"),
    (3, 6, "book", "/Books/Self-Improvement/Influence - Robert B. Cialdini.epub", "Influence"),
    (3, 7, "book", "/Books/Self-Improvement/Make It Stick - Peter C. Brown.epub", "Make It Stick"),
    # Sheet 04 — Self-Improvement (6) + History (2)
    (4, 0, "book", "/Books/Self-Improvement/Never Split the Difference_ Neg - Voss, Chris.epub", "Never Split the Diff."),
    (4, 1, "book", "/Books/Self-Improvement/So Good They Can't Ignore You - Cal Newport.epub", "So Good"),
    (4, 2, "book", "/Books/Self-Improvement/The Psychology of Money - Morgan Housel.epub", "Psychology of Money"),
    (4, 3, "book", "/Books/Self-Improvement/Think and Grow Rich! - Napoleon Hill.epub", "Think and Grow Rich"),
    (4, 4, "book", "/Books/Self-Improvement/The War of Art_ Winning the Inn - Steven Pressfield.epub", "War of Art"),
    (4, 5, "book", "/Books/Self-Improvement/Thinking, Fast and Slow - Daniel Kahneman.epub", "Thinking Fast & Slow"),
    (4, 6, "book", "/Books/History/Band of Brothers - Stephen E. Ambrose.epub", "Band of Brothers"),
    (4, 7, "book", "/Books/History/Battle Field Angels - Mcgaugh, Scott.epub", "Battle Field Angels"),
    # Sheet 05 — History (8)
    (5, 0, "book", "/Books/History/On Desperate Ground_ The Marine - Hampton Sides.epub", "On Desperate Ground"),
    (5, 1, "book", "/Books/History/Black Hawk Down - Mark Bowden.epub", "Black Hawk Down"),
    (5, 2, "book", "/Books/History/Into Thin Air - Jon Krakauer.epub", "Into Thin Air"),
    (5, 3, "book", "/Books/History/Prisoners of Geography - Tim Marshall.epub", "Prisoners of Geography"),
    (5, 4, "book", "/Books/History/On War - Carl von Clausewitz.epub", "On War"),
    (5, 5, "book", "/Books/History/The Anarchist Cookbook - William Powell.epub", "Anarchist Cookbook"),
    (5, 6, "book", "/Books/History/South - Ernest Shackleton.epub", "South"),
    (5, 7, "book", "/Books/History/Surgeon In Blue - Scott McGaugh.epub", "Surgeon In Blue"),
    # Sheet 06 — History (8)
    (6, 0, "book", "/Books/History/The Autobiography of Benjamin Franklin - Benjamin Franklin.epub", "Benjamin Franklin"),
    (6, 1, "book", "/Books/History/The Dead Hand_ The Untold Story - Hoffman, David E_.epub", "The Dead Hand"),
    (6, 2, "book", "/Books/History/The Forgotten Soldier - Guy Sajer.epub", "Forgotten Soldier"),
    (6, 3, "book", "/Books/History/The Gene - Siddhartha Mukherjee.epub", "The Gene"),
    (6, 4, "book", "/Books/History/The Origin of Species - Charles Darwin.epub", "Origin of Species"),
    (6, 5, "book", "/Books/History/The Splendid and the Vile_ A Sa - Erik Larson.epub", "Splendid & the Vile"),
    (6, 6, "book", "/Books/History/The Warmth of Other Suns - Isabel Wilkerson.epub", "Warmth of Other Suns"),
    (6, 7, "book", "/Books/History/With the Old Breed_ At Peleliu - E. B. Sledge.epub", "With the Old Breed"),
    # Sheet 07 — Fiction (8)
    (7, 0, "book", "/Books/Fiction/Dracula - Bram Stoker.epub", "Dracula"),
    (7, 1, "book", "/Books/Fiction/Notes from Underground - Fyodor Dostoevsky.epub", "Notes from Underground"),
    (7, 2, "book", "/Books/Fiction/Heart of Darkness - Joseph Conrad.epub", "Heart of Darkness"),
    (7, 3, "book", "/Books/Fiction/The Count of Monte Cristo (Unab - Alexandre Dumas.epub", "Count of Monte Cristo"),
    (7, 4, "book", "/Books/Fiction/The Adventures of Sherlock Holmes - Arthur Conan Doyle.epub", "Sherlock Holmes"),
    (7, 5, "book", "/Books/Fiction/The Brothers Karamazov - Fyodor Dostoevsky.epub", "Brothers Karamazov"),
    (7, 6, "book", "/Books/Fiction/The Call of the Wild - Jack London.epub", "Call of the Wild"),
    (7, 7, "book", "/Books/Fiction/The Thirty-Nine Steps - John Buchan.epub", "Thirty-Nine Steps"),
    # Sheet 08 — Fiction (8)
    (8, 0, "book", "/Books/Fiction/The Hound of the Baskervilles - Sir Arthur Conan Doyle.epub", "Hound of Baskervilles"),
    (8, 1, "book", "/Books/Fiction/The Maltese Falcon - Dashiell Hammett.epub", "Maltese Falcon"),
    (8, 2, "book", "/Books/Fiction/The Murder of Roger Ackroyd - Agatha Christie.epub", "Roger Ackroyd"),
    (8, 3, "book", "/Books/Fiction/The Peril at End House - Agatha Christie.epub", "Peril at End House"),
    (8, 4, "book", "/Books/Fiction/The Red Badge of Courage - Stephen Crane.epub", "Red Badge of Courage"),
    (8, 5, "book", "/Books/Fiction/The Road - Cormac McCarthy.epub", "The Road"),
    (8, 6, "book", "/Books/Fiction/The Sea-Wolf - Jack London.epub", "The Sea-Wolf"),
    (8, 7, "book", "/Books/Fiction/White Fang - Jack London.epub", "White Fang"),
    # Sheet 09 — Fiction (3) + Sci-Fi & Fantasy (5)
    (9, 0, "book", "/Books/Fiction/All Quiet on the Western Front - Erich Maria Remarque.epub", "All Quiet"),
    (9, 1, "book", "/Books/Fiction/Atlas Shrugged - Ayn Rand.epub", "Atlas Shrugged"),
    (9, 2, "book", "/Books/Fiction/Crime and Punishment - Fyodor Dostoevsky.epub", "Crime & Punishment"),
    (9, 3, "book", "/Books/Sci-Fi & Fantasy/We Are Legion (We Are Bob) - Dennis E. Taylor.epub", "We Are Legion"),
    (9, 4, "book", "/Books/Sci-Fi & Fantasy/All Systems Red - Martha Wells.epub", "All Systems Red"),
    (9, 5, "book", "/Books/Sci-Fi & Fantasy/Dungeon Crawler Carl - Matt Dinniman.epub", "Dungeon Crawler Carl"),
    (9, 6, "book", "/Books/Sci-Fi & Fantasy/Flatland - Edwin A. Abbott.epub", "Flatland"),
    (9, 7, "book", "/Books/Sci-Fi & Fantasy/Frankenstein - Mary Shelley.epub", "Frankenstein"),
    # Sheet 10 — Sci-Fi & Fantasy (6) + Philosophy (2)
    (10, 0, "book", "/Books/Sci-Fi & Fantasy/Leviathan Wakes - James S. A. Corey.epub", "Leviathan Wakes"),
    (10, 1, "book", "/Books/Sci-Fi & Fantasy/Project Hail Mary - Andy Weir.epub", "Project Hail Mary"),
    (10, 2, "book", "/Books/Sci-Fi & Fantasy/Roadside Picnic - Arkady Strugatsky.epub", "Roadside Picnic"),
    (10, 3, "book", "/Books/Sci-Fi & Fantasy/The Time Machine - H. G. Wells.epub", "The Time Machine"),
    (10, 4, "book", "/Books/Sci-Fi & Fantasy/The War of the Worlds - H. G. Wells.epub", "War of the Worlds"),
    (10, 5, "book", "/Books/Sci-Fi & Fantasy/The Will of the Many - James Islington.epub", "Will of the Many"),
    (10, 6, "book", "/Books/Philosophy/Letters from a Stoic - Seneca.epub", "Letters from a Stoic"),
    (10, 7, "book", "/Books/Philosophy/Man's Search for Meaning - Viktor E. Frankl.epub", "Man's Search"),
    # Sheet 11 — Philosophy (7) + Vietnam (1)
    (11, 0, "book", "/Books/Philosophy/Meditations - Marcus Aurelius.epub", "Meditations"),
    (11, 1, "book", "/Books/Philosophy/The Art of War - Sun Tzu.epub", "The Art of War"),
    (11, 2, "book", "/Books/Philosophy/The Enchiridion - Epictetus.epub", "The Enchiridion"),
    (11, 3, "book", "/Books/Philosophy/The Prince - Niccolo Machiavelli.epub", "The Prince"),
    (11, 4, "book", "/Books/Philosophy/The Republic - Plato.epub", "The Republic"),
    (11, 5, "book", "/Books/Philosophy/Thus Spake Zarathustra - Friedrich Nietzsche.epub", "Zarathustra"),
    (11, 6, "book", "/Books/Philosophy/Walden - Henry David Thoreau.epub", "Walden"),
    (11, 7, "book", "/Books/Vietnam/A Bright Shining Lie_ John Paul - Sheehan, Neil.epub", "Bright Shining Lie"),
    # Sheet 12 — Vietnam (8)
    (12, 0, "book", "/Books/Vietnam/Chickenhawk - Robert Mason.epub", "Chickenhawk"),
    (12, 1, "book", "/Books/Vietnam/Dispatches - Michael Herr.epub", "Dispatches"),
    (12, 2, "book", "/Books/Vietnam/Matterhorn - Karl Marlantes.epub", "Matterhorn"),
    (12, 3, "book", "/Books/Vietnam/SOG Medic.epub", "SOG Medic"),
    (12, 4, "book", "/Books/Vietnam/The Best and the Brightest - David Halberstam.epub", "Best & Brightest"),
    (12, 5, "book", "/Books/Vietnam/The quiet American - Graham Greene.epub", "Quiet American"),
    (12, 6, "book", "/Books/Vietnam/The Things They Carried - Tim O'Brien.epub", "Things They Carried"),
    (12, 7, "book", "/Books/Vietnam/Vietnam - Max Hastings.epub", "Vietnam"),
    # Sheet 13 — David McCullough Library (2229b7d9) p1..p8
    (13, 0, "omni", "2229b7d9_p1", "1776"),
    (13, 1, "omni", "2229b7d9_p2", "Brave Companions"),
    (13, 2, "omni", "2229b7d9_p3", "The Great Bridge"),
    (13, 3, "omni", "2229b7d9_p4", "John Adams"),
    (13, 4, "omni", "2229b7d9_p5", "Johnstown Flood"),
    (13, 5, "omni", "2229b7d9_p6", "Mornings on Horseback"),
    (13, 6, "omni", "2229b7d9_p7", "Path Between Seas"),
    (13, 7, "omni", "2229b7d9_p8", "Truman"),
    # Sheet 14 — McCullough p9 + Red Rising (86411cc1) p1..p5 + Gentleman Bastard (f7eb81dd) p1..p2
    (14, 0, "omni", "2229b7d9_p9", "Course of Human Events"),
    (14, 1, "omni", "86411cc1_p1", "Red Rising"),
    (14, 2, "omni", "86411cc1_p2", "Golden Son"),
    (14, 3, "omni", "86411cc1_p3", "Morning Star"),
    (14, 4, "omni", "86411cc1_p4", "Iron Gold"),
    (14, 5, "omni", "86411cc1_p5", "Dark Age"),
    (14, 6, "omni", "f7eb81dd_p1", "Lies of Locke Lamora"),
    (14, 7, "omni", "f7eb81dd_p2", "Red Seas Under Skies"),
    # Sheet 15 — Gentleman Bastard p3 + Hitchhiker's (e63fb936) p1..p5
    (15, 0, "omni", "f7eb81dd_p3", "Republic of Thieves"),
    (15, 1, "omni", "e63fb936_p1", "Hitchhiker's Guide"),
    (15, 2, "omni", "e63fb936_p2", "Restaurant at End"),
    (15, 3, "omni", "e63fb936_p3", "Life, Universe & Ev."),
    (15, 4, "omni", "e63fb936_p4", "So Long & Fish"),
    (15, 5, "omni", "e63fb936_p5", "Mostly Harmless"),
)


def compute_book_hash(sd_path: str) -> int:
    s = sd_path.strip().replace("\\", "/")
    key = "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in s)
    if not key:
        return 0
    h = 0x811C9DC5
    for b in key.encode("utf-8"):
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return 1 if h == 0 else h


def output_stem(kind: str, ref: str) -> str:
    if kind == "omni":
        return ref
    return f"{compute_book_hash(ref):08x}"


def write_contact_sheet(
    preview_path: Path,
    entries: list[tuple[str, str, list[list[int]], list[list[int]]]],
) -> None:
    cols = 10
    rows_n = (len(entries) + cols - 1) // cols
    cell_w = 112
    cell_h = 112
    pw = cols * cell_w
    ph = rows_n * cell_h
    canvas = [bytearray([238, 238, 238] * pw) for _ in range(ph)]

    def put_px(x: int, y: int, rgb: tuple[int, int, int]) -> None:
        if 0 <= x < pw and 0 <= y < ph:
            off = x * 3
            canvas[y][off] = rgb[0]
            canvas[y][off + 1] = rgb[1]
            canvas[y][off + 2] = rgb[2]

    for idx, (_stem, _lbl, shelf_g, home_g) in enumerate(entries):
        col = idx % cols
        row = idx // cols
        cx0 = col * cell_w
        cy0 = row * cell_h
        # White card background with crisp 1px border
        for y in range(cy0 + 2, cy0 + cell_h - 2):
            for x in range(cx0 + 2, cx0 + cell_w - 2):
                edge = (y == cy0 + 2 or y == cy0 + cell_h - 3 or x == cx0 + 2 or x == cx0 + cell_w - 3)
                put_px(x, y, (180, 180, 180) if edge else (255, 255, 255))
        # Draw 40x40 @ 2x (80x80) centered horizontally, near top
        ox = cx0 + (cell_w - SHELF_SIZE * 2) // 2
        oy = cy0 + 6
        for gy in range(SHELF_SIZE):
            for gx in range(SHELF_SIZE):
                if shelf_g[gy][gx]:
                    for sy in range(2):
                        for sx in range(2):
                            put_px(ox + gx * 2 + sx, oy + gy * 2 + sy, (0, 0, 0))
        # Draw 32x32 @ 1x in bottom-right corner
        hx = cx0 + cell_w - HOME_SIZE - 6
        hy = cy0 + cell_h - HOME_SIZE - 4
        for gy in range(HOME_SIZE):
            for gx in range(HOME_SIZE):
                if home_g[gy][gx]:
                    put_px(hx + gx, hy + gy, (0, 0, 0))

    save_png(preview_path, pw, ph, canvas)


def main() -> int:
    ap = argparse.ArgumentParser(description="Build 118 bespoke 200 B per-book woodcut icons from 15 4x2 PGM sheets.")
    ap.add_argument("--sheets-dir", type=Path, required=True, help="Directory holding sheet_01.pgm .. sheet_15.pgm")
    ap.add_argument("--out", type=Path, required=True, help="Target directory (e.g. D:/inkcards/book_icons)")
    ap.add_argument("--verify-sd-root", type=Path, default=None, help="Verify 100%% coverage against <sd>/Books & omnibus")
    ap.add_argument("--preview", type=Path, default=None, help="Optional PNG contact sheet output path")
    ap.add_argument("--allow-partial", action="store_true", help="Build only sheets currently present in --sheets-dir")
    ap.add_argument("--thresh", type=int, default=180)
    ap.add_argument("--shelf-frac", type=float, default=0.35)
    ap.add_argument("--home-frac", type=float, default=0.32)
    args = ap.parse_args()

    from build_book_icons import bbox_ink_density, downsample_icon, find_ink_bbox, read_grayscale  # noqa: PLC0415

    # Optional per-icon (shelf_frac, home_frac) overrides for unusually thin or high-contrast plates.
    overrides: dict[tuple[int, int], tuple[float, float]] = {
        (6, 0): (0.18, 0.16),  # Ben Franklin kite & key (ultra-fine line work)
        (6, 3): (0.22, 0.20),  # The Gene DNA double helix (open interior rungs)
        (6, 5): (0.44, 0.46),  # Splendid & the Vile searchlights (keep white X sharp)
    }

    sheet_cache: dict[int, tuple[list[list[list[int]]], list[list[list[int]]]]] = {}
    missing_sheets: list[int] = []
    for s_idx in sorted({m[0] for m in MANIFEST}):
        pgm_path = args.sheets_dir / f"sheet_{s_idx:02d}.pgm"
        if not pgm_path.is_file():
            if args.allow_partial:
                missing_sheets.append(s_idx)
                continue
            raise FileNotFoundError(f"Missing sprite sheet: {pgm_path}")
        s_list, h_list = extract_sheet_icons(pgm_path, args.thresh, args.shelf_frac, args.home_frac)
        if any(k[0] == s_idx for k in overrides):
            w, h, pix = read_grayscale(pgm_path)
            cw, ch = w // 4, h // 2
            tx, ty = max(2, cw // 18), max(2, ch // 18)
            for (os_idx, oc_idx), (s_ov, h_ov) in overrides.items():
                if os_idx != s_idx:
                    continue
                row, col = divmod(oc_idx, 4)
                bbox = find_ink_bbox(pix, w, col * cw + tx, row * ch + ty, (col + 1) * cw - tx, (row + 1) * ch - ty, thresh=args.thresh)
                if bbox is not None:
                    _ = bbox_ink_density(pix, w, bbox)
                    s_list[oc_idx] = downsample_icon(pix, w, bbox, SHELF_SIZE, ink_frac_thresh=s_ov)
                    h_list[oc_idx] = downsample_icon(pix, w, bbox, HOME_SIZE, ink_frac_thresh=h_ov)
        sheet_cache[s_idx] = (s_list, h_list)

    args.out.mkdir(parents=True, exist_ok=True)
    expected_stems: set[str] = set()
    preview_entries: list[tuple[str, str, list[list[int]], list[list[int]]]] = []
    empty_icons: list[str] = []

    for s_idx, c_idx, kind, ref, label in MANIFEST:
        if s_idx not in sheet_cache:
            continue
        shelf_list, home_list = sheet_cache[s_idx]
        sg = shelf_list[c_idx]
        hg = home_list[c_idx]
        blob = pack_grid(sg) + pack_grid(hg)
        if len(blob) != ICON_BLOB_BYTES:
            raise RuntimeError(f"Bad icon blob size {len(blob)} for {label}")
        if not any(blob[:SHELF_BYTES]) or not any(blob[SHELF_BYTES:]):
            empty_icons.append(f"sheet_{s_idx:02d}[{c_idx}] ({label})")
        stem = output_stem(kind, ref)
        if stem in expected_stems:
            raise RuntimeError(f"Duplicate output stem {stem} for {label}")
        expected_stems.add(stem)
        out_path = args.out / f"{stem}.bin"
        out_path.write_bytes(blob)
        preview_entries.append((stem, label, sg, hg))

    if empty_icons:
        raise RuntimeError(f"Blank icon(s) detected: {', '.join(empty_icons)}")

    print(f"Wrote {len(expected_stems)} bespoke icons ({len(expected_stems) * ICON_BLOB_BYTES} B) to {args.out}")
    if missing_sheets:
        print(f"Pending sheets (using 16-icon fallback until generated): {missing_sheets}")

    if args.verify_sd_root is not None:
        books_dir = args.verify_sd_root / "Books"
        breaks_dir = args.verify_sd_root / "inkcards" / "omnibus"
        breaks: dict[int, int] = {}
        if breaks_dir.is_dir():
            for bp in sorted(breaks_dir.glob("*.breaks")):
                lines = [ln.strip() for ln in bp.read_text(encoding="utf-8", errors="ignore").splitlines() if ln.strip()]
                breaks[int(bp.stem, 16)] = int(lines[0])
        live_stems: set[str] = set()
        for ep in sorted(books_dir.rglob("*.epub")):
            rel = "/" + ep.relative_to(args.verify_sd_root).as_posix()
            h = compute_book_hash(rel)
            if h in breaks:
                for p in range(1, breaks[h] + 1):
                    live_stems.add(f"{h:08x}_p{p}")
            else:
                live_stems.add(f"{h:08x}")
        missing = sorted(live_stems - expected_stems)
        extra = sorted(expected_stems - live_stems)
        if extra or (not args.allow_partial and missing):
            raise RuntimeError(f"Coverage mismatch! missing={len(missing)} extra={extra}")
        bad_sizes = [
            s for s in sorted(expected_stems)
            if not (args.out / f"{s}.bin").is_file() or (args.out / f"{s}.bin").stat().st_size != ICON_BLOB_BYTES
        ]
        if bad_sizes:
            raise RuntimeError(f"Invalid .bin files on disk: {bad_sizes}")
        print(
            f"VERIFIED {len(expected_stems)}/{len(live_stems)} live SD books & omnibus volumes "
            f"(all {ICON_BLOB_BYTES} B; {len(missing)} using fallback atlas)"
        )

    if args.preview is not None:
        write_contact_sheet(args.preview, preview_entries)
        print(f"Wrote contact sheet preview {args.preview}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
