#!/usr/bin/env python3
"""Build 1-bit SD atlas dist/sd_assets/screensavers/book_icons.bin (3,200 B) from two 4x2 icon sheets.

Layout (big-endian 1-bit rows, MSB first, bit=1 for dark ink foreground):
  - Offset 0..2047:    16 icons @ 32x32 (128 B each, Shelf hero)
  - Offset 2048..3199: 16 icons @ 24x24 (72 B each, Home & Shelf side previews)

Inputs may be binary PGM (P5, zero external dependencies — produced on Windows via
System.Drawing.Bitmap) or standard image formats if Pillow is installed.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import struct
import zlib

ICON_COUNT = 16
SHELF_SIZE = 32
HOME_SIZE = 24
SHELF_BYTES = (SHELF_SIZE * SHELF_SIZE) // 8  # 128
HOME_BYTES = (HOME_SIZE * HOME_SIZE) // 8     # 72
ATLAS_BYTES = ICON_COUNT * (SHELF_BYTES + HOME_BYTES)  # 3200

ICON_NAMES = (
    "rocket", "sword_shield", "compass", "magnifier",
    "quill_book", "atom", "owl", "raven",
    "rose", "pine_mountain", "hourglass", "moon_star",
    "chess_knight", "teacup", "gear_bolt", "fox",
)

# Matching 208x304 shelf book plate geometry (mirrors X4cTheme.cpp).
SHELF_BEDS = (
    (115, 132, 90, 60, -0.189),
    (116, 139, 82, 56, -0.171),
    (125, 128, 76, 42, -0.156),
    (116, 140, 80, 52, -0.138),
    (118, 142, 72, 46, -0.151),
    (115, 135, 82, 52, -0.159),
)
SHELF_ICON_SPOTS = (
    (115, 214, -0.189, True),
    (116, 212, -0.171, False),
    (125, 204, -0.156, True),
    (116, 216, -0.138, False),
    (118, 216, -0.151, False),
    (115, 208, -0.159, False),
)


def read_grayscale(path: Path) -> tuple[int, int, list[int]]:
    raw = path.read_bytes()
    if raw[:2] == b"P5":
        idx = 2
        tokens: list[bytes] = []
        n = len(raw)
        while len(tokens) < 3 and idx < n:
            b = raw[idx : idx + 1]
            if b in (b" ", b"\t", b"\r", b"\n"):
                idx += 1
                continue
            if b == b"#":
                while idx < n and raw[idx : idx + 1] != b"\n":
                    idx += 1
                continue
            start = idx
            while idx < n and raw[idx : idx + 1] not in (b" ", b"\t", b"\r", b"\n"):
                idx += 1
            tokens.append(raw[start:idx])
        while idx < n and raw[idx : idx + 1] in (b" ", b"\t", b"\r", b"\n"):
            idx += 1
        w, h, maxv = int(tokens[0]), int(tokens[1]), int(tokens[2])
        if maxv != 255:
            raise ValueError(f"Unsupported PGM maxval {maxv} in {path}")
        pix = list(raw[idx : idx + w * h])
        if len(pix) != w * h:
            raise ValueError(f"Truncated PGM pixel data in {path}")
        return w, h, pix

    from PIL import Image  # type: ignore[import-not-found]

    im = Image.open(path).convert("L")
    return im.width, im.height, list(im.getdata())


def find_ink_bbox(
    pix: list[int],
    w: int,
    x0: int,
    y0: int,
    x1: int,
    y1: int,
    thresh: int = 180,
) -> tuple[int, int, int, int] | None:
    min_x, min_y = x1, y1
    max_x, max_y = -1, -1
    for y in range(y0, y1):
        row_off = y * w
        for x in range(x0, x1):
            if pix[row_off + x] < thresh:
                if x < min_x:
                    min_x = x
                if x > max_x:
                    max_x = x
                if y < min_y:
                    min_y = y
                if y > max_y:
                    max_y = y
    if max_x < min_x or max_y < min_y:
        return None
    return (min_x, min_y, max_x + 1, max_y + 1)


def downsample_icon(
    pix: list[int],
    src_w: int,
    bbox: tuple[int, int, int, int],
    out_size: int,
    ink_frac_thresh: float = 0.36,
    pad_frac: float = 0.08,
) -> list[list[int]]:
    bx0, by0, bx1, by1 = bbox
    bw = bx1 - bx0
    bh = by1 - by0
    side = max(bw, bh)
    pad = max(1.0, side * pad_frac)
    full = side + 2.0 * pad
    # Center the icon inside a square sampling region [sq_x0, sq_x0+full) x [sq_y0, sq_y0+full)
    sq_x0 = (bx0 + bx1) * 0.5 - full * 0.5
    sq_y0 = (by0 + by1) * 0.5 - full * 0.5
    src_h = len(pix) // src_w

    # Darkness field 0.0 (white) .. 1.0 (black)
    grid: list[list[int]] = [[0] * out_size for _ in range(out_size)]
    for dy in range(out_size):
        fy0 = sq_y0 + (dy * full) / out_size
        fy1 = sq_y0 + ((dy + 1) * full) / out_size
        sy0 = max(0, int(fy0))
        sy1 = min(src_h, max(sy0 + 1, int(fy1) + (1 if fy1 > int(fy1) else 0)))
        for dx in range(out_size):
            fx0 = sq_x0 + (dx * full) / out_size
            fx1 = sq_x0 + ((dx + 1) * full) / out_size
            sx0 = max(0, int(fx0))
            sx1 = min(src_w, max(sx0 + 1, int(fx1) + (1 if fx1 > int(fx1) else 0)))
            acc = 0.0
            cnt = 0
            for sy in range(sy0, sy1):
                if sy < by0 or sy >= by1:
                    cnt += (sx1 - sx0)
                    continue
                row_off = sy * src_w
                for sx in range(sx0, sx1):
                    if bx0 <= sx < bx1:
                        acc += (255 - pix[row_off + sx]) / 255.0
                    cnt += 1
            if cnt > 0 and (acc / cnt) >= ink_frac_thresh:
                grid[dy][dx] = 1

    # Remove isolated single-pixel speckles (0 dark 4-neighbors).
    cleaned = [row[:] for row in grid]
    for y in range(out_size):
        for x in range(out_size):
            if grid[y][x] == 0:
                continue
            nbrs = 0
            if x > 0 and grid[y][x - 1]:
                nbrs += 1
            if x + 1 < out_size and grid[y][x + 1]:
                nbrs += 1
            if y > 0 and grid[y - 1][x]:
                nbrs += 1
            if y + 1 < out_size and grid[y + 1][x]:
                nbrs += 1
            if nbrs == 0:
                cleaned[y][x] = 0
    return cleaned


def pack_grid(grid: list[list[int]]) -> bytes:
    size = len(grid)
    row_bytes = size // 8
    out = bytearray(row_bytes * size)
    for y, row in enumerate(grid):
        for x, v in enumerate(row):
            if v:
                out[y * row_bytes + (x >> 3)] |= 1 << (7 - (x & 7))
    return bytes(out)


def save_png(path: Path, w: int, h: int, rows: list[bytearray]) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    raw = b"".join(b"\x00" + bytes(r) for r in rows)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(raw, 6))
        + chunk(b"IEND", b"")
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def write_preview_png(
    preview_path: Path,
    shelf_icons: list[list[list[int]]],
    home_icons: list[list[list[int]]],
    plates_dir: Path,
) -> None:
    # Top band: 16 icons @ 32x32 scaled 2x (64px) + 24x24 scaled 2x (48px)
    # Bottom band: 6 shelf_book*.bin plates with tilted icon + medallion
    pw = 208 * 6
    top_h = 156
    bot_h = 304
    ph = top_h + bot_h
    rows = [bytearray([240, 240, 240] * pw) for _ in range(ph)]

    def put_px(x: int, y: int, rgb: tuple[int, int, int]) -> None:
        if 0 <= x < pw and 0 <= y < ph:
            off = x * 3
            rows[y][off] = rgb[0]
            rows[y][off + 1] = rgb[1]
            rows[y][off + 2] = rgb[2]

    # Draw 16 icons in 2 strips at top
    cell_w = pw // 16
    for idx in range(ICON_COUNT):
        ox = idx * cell_w + (cell_w - 64) // 2
        for y in range(SHELF_SIZE):
            for x in range(SHELF_SIZE):
                c = (0, 0, 0) if shelf_icons[idx][y][x] else (255, 255, 255)
                for sy in range(2):
                    for sx in range(2):
                        put_px(ox + x * 2 + sx, 12 + y * 2 + sy, c)
        ox2 = idx * cell_w + (cell_w - 48) // 2
        for y in range(HOME_SIZE):
            for x in range(HOME_SIZE):
                c = (0, 0, 0) if home_icons[idx][y][x] else (255, 255, 255)
                for sy in range(2):
                    for sx in range(2):
                        put_px(ox2 + x * 2 + sx, 92 + y * 2 + sy, c)

    # Bottom band: all 6 shelf editions with sample icon placement (icons 0..5)
    sample_icons = [0, 4, 2, 7, 10, 8]
    for ed in range(6):
        name = "shelf_book.bin" if ed == 0 else f"shelf_book_{ed}.bin"
        plate_path = plates_dir / name
        if not plate_path.is_file():
            continue
        data = plate_path.read_bytes()
        rb = 208 // 8
        bx0 = ed * 208
        for y in range(304):
            for x in range(208):
                bit = (data[y * rb + (x >> 3)] >> (7 - (x & 7))) & 1
                c = (255, 255, 255) if bit else (0, 0, 0)
                put_px(bx0 + x, top_h + y, c)

        # Draw title bed marker (subtle dark/light outline)
        tcx, tcy, tbw, tbh, _ = SHELF_BEDS[ed]
        t_ink = ed in (1, 5)
        marker = (60, 140, 220)
        for dx in range(-tbw // 2, tbw // 2 + 1):
            put_px(bx0 + tcx + dx, top_h + tcy - tbh // 2, marker)
            put_px(bx0 + tcx + dx, top_h + tcy + tbh // 2, marker)
        for dy in range(-tbh // 2, tbh // 2 + 1):
            put_px(bx0 + tcx - tbw // 2, top_h + tcy + dy, marker)
            put_px(bx0 + tcx + tbw // 2, top_h + tcy + dy, marker)

        # Draw tilted icon + optional medallion
        icx, icy, slope, use_med = SHELF_ICON_SPOTS[ed]
        fg = (0, 0, 0) if t_ink else (255, 255, 255)
        bg = (255, 255, 255) if t_ink else (0, 0, 0)
        grid = shelf_icons[sample_icons[ed]]
        size = SHELF_SIZE
        half = size // 2 + 4
        if use_med:
            for dx in range(-half, half + 1):
                tilt = int(round(dx * slope))
                for dy in range(-half, half + 1):
                    # Rounded corners: skip 2px corner bevel
                    if abs(dx) + abs(dy) > 2 * half - 3:
                        continue
                    on_edge = (
                        abs(dx) == half
                        or abs(dy) == half
                        or abs(dx) + abs(dy) == 2 * half - 3
                    )
                    put_px(bx0 + icx + dx, top_h + icy + dy + tilt, fg if on_edge else bg)
        else:
            for gy in range(size):
                for gx in range(size):
                    if not grid[gy][gx]:
                        continue
                    dx = gx - size // 2
                    dy = gy - size // 2
                    tilt = int(round(dx * slope))
                    for hx, hy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                        put_px(bx0 + icx + dx + hx, top_h + icy + dy + hy + tilt, bg)
        for gy in range(size):
            for gx in range(size):
                if not grid[gy][gx]:
                    continue
                dx = gx - size // 2
                dy = gy - size // 2
                tilt = int(round(dx * slope))
                put_px(bx0 + icx + dx, top_h + icy + dy + tilt, fg)

    save_png(preview_path, pw, ph, rows)


def bbox_ink_density(pix: list[int], src_w: int, bbox: tuple[int, int, int, int]) -> float:
    bx0, by0, bx1, by1 = bbox
    total = max(1, (bx1 - bx0) * (by1 - by0))
    acc = 0.0
    for y in range(by0, by1):
        row_off = y * src_w
        for x in range(bx0, bx1):
            acc += (255 - pix[row_off + x]) / 255.0
    return acc / total


def extract_sheet_icons(
    sheet_path: Path,
    thresh: int,
    shelf_frac: float,
    home_frac: float,
) -> tuple[list[list[list[int]]], list[list[list[int]]]]:
    w, h, pix = read_grayscale(sheet_path)
    cw = w // 4
    ch = h // 2
    trim_x = max(2, cw // 18)
    trim_y = max(2, ch // 18)
    shelf_out: list[list[list[int]]] = []
    home_out: list[list[list[int]]] = []
    for row in range(2):
        for col in range(4):
            x0 = col * cw + trim_x
            y0 = row * ch + trim_y
            x1 = (col + 1) * cw - trim_x
            y1 = (row + 1) * ch - trim_y
            bbox = find_ink_bbox(pix, w, x0, y0, x1, y1, thresh=thresh)
            if bbox is None:
                raise RuntimeError(f"No dark icon ink found in {sheet_path} cell ({col},{row})")
            dens = bbox_ink_density(pix, w, bbox)
            # Blend threshold by ink fill density: thin line-art (~0.18-0.30) keeps strong strokes,
            # heavy carved woodcuts (~0.42-0.58) keep open white petal/eye/mane cuts.
            t = max(0.0, min(1.0, (dens - 0.25) / 0.22))
            s_thr = shelf_frac * (1.0 - t) + 0.56 * t
            h_thr = home_frac * (1.0 - t) + 0.58 * t
            shelf_out.append(downsample_icon(pix, w, bbox, SHELF_SIZE, ink_frac_thresh=s_thr))
            home_out.append(downsample_icon(pix, w, bbox, HOME_SIZE, ink_frac_thresh=h_thr))
    return shelf_out, home_out


def main() -> int:
    ap = argparse.ArgumentParser(description="Build book_icons.bin 1-bit atlas from two 4x2 icon sheets.")
    ap.add_argument("--sheet-a", type=Path, required=True, help="4x2 sheet for icons 0..7")
    ap.add_argument("--sheet-b", type=Path, required=True, help="4x2 sheet for icons 8..15")
    ap.add_argument("--out", type=Path, default=Path("dist/sd_assets/screensavers/book_icons.bin"))
    ap.add_argument("--preview", type=Path, default=None, help="Optional PNG preview sheet path")
    ap.add_argument("--plates-dir", type=Path, default=Path("dist/sd_assets/screensavers"))
    ap.add_argument("--thresh", type=int, default=180, help="Grayscale ink threshold (0..255)")
    ap.add_argument("--shelf-frac", type=float, default=0.35, help="Area fraction threshold for 32x32")
    ap.add_argument("--home-frac", type=float, default=0.32, help="Area fraction threshold for 24x24")
    args = ap.parse_args()

    s_a, h_a = extract_sheet_icons(args.sheet_a, args.thresh, args.shelf_frac, args.home_frac)
    s_b, h_b = extract_sheet_icons(args.sheet_b, args.thresh, args.shelf_frac, args.home_frac)
    shelf_icons = s_a + s_b
    home_icons = h_a + h_b

    blob = bytearray()
    for g in shelf_icons:
        blob.extend(pack_grid(g))
    for g in home_icons:
        blob.extend(pack_grid(g))
    if len(blob) != ATLAS_BYTES:
        raise RuntimeError(f"Expected {ATLAS_BYTES} B, got {len(blob)} B")

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(blob)
    print(f"Wrote {args.out} ({len(blob)} B, {ICON_COUNT} icons @ 32x32 + 24x24)")

    if args.preview is not None:
        write_preview_png(args.preview, shelf_icons, home_icons, args.plates_dir)
        print(f"Wrote preview {args.preview}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
