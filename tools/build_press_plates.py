#!/usr/bin/env python3
"""Build crisp 1-bit MSB-first SD plates for X4C Study OS v2.4.0 press UI.

Reads grayscale binary PGM (P5) files converted from generated woodcut artwork and writes
exact paired Night Ink / Paper Classic raw 1bpp .bin plates matching home_leaf.bin polarity:
  - dist/sd_assets/screensavers/<name>.bin        (Night Ink: 1 = white ink, 0 = black bg)
  - dist/sd_assets/screensavers/light/<name>.bin  (Paper Classic: 0 = black ink, 1 = white bg)

Outputs:
  - morning_paper.bin  (448x608, 56 B/row = 34,048 B) — engraved stacked broadsheet with
    Sonoran rising sun crest and a spotless cleared printing bed for live Bitter typography.
  - study_vignette.bin (160x120, 20 B/row = 2,400 B)  — owl/flashcards/hourglass vignette.
  - system_vignette.bin (160x120, 20 B/row = 2,400 B) — compass/gear/quill vignette.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import struct
import zlib

REPO = Path(__file__).resolve().parent.parent
DARK_DIR = REPO / "dist" / "sd_assets" / "screensavers"
LIGHT_DIR = DARK_DIR / "light"

PAPER_W = 448
PAPER_H = 608
# Cleared interior printing bed inside the 448x608 engraved broadsheet plate.
# Must stay in lockstep with GamesActivity.cpp and tools/sim/verify_bitter_ui.py!
PAPER_BED_X0 = 29
PAPER_BED_X1 = 384
PAPER_BED_Y0 = 83
PAPER_BED_Y1 = 548

VIG_W = 160
VIG_H = 120


def read_pgm_p5(path: Path) -> tuple[int, int, bytearray]:
    data = path.read_bytes()
    idx = 0

    def next_token() -> bytes:
        nonlocal idx
        n = len(data)
        while idx < n and data[idx] in b" \t\r\n":
            idx += 1
        while idx < n and data[idx] == ord("#"):
            while idx < n and data[idx] != ord("\n"):
                idx += 1
            while idx < n and data[idx] in b" \t\r\n":
                idx += 1
        start = idx
        while idx < n and data[idx] not in b" \t\r\n":
            idx += 1
        return data[start:idx]

    magic = next_token()
    if magic != b"P5":
        raise ValueError(f"{path}: expected P5 PGM, got {magic!r}")
    w = int(next_token())
    h = int(next_token())
    maxval = int(next_token())
    if maxval != 255:
        raise ValueError(f"{path}: expected maxval 255, got {maxval}")
    if idx < len(data) and data[idx] in b" \t\r\n":
        idx += 1
    pix = bytearray(data[idx : idx + w * h])
    if len(pix) != w * h:
        raise ValueError(f"{path}: truncated pixel payload ({len(pix)} != {w * h})")
    return w, h, pix


def pack_1bpp(w: int, h: int, ink_mask: bytearray, dark_mode: bool) -> bytes:
    """ink_mask[y*w+x] == 1 means black ink stroke on white paper.
    Paper Classic (dark_mode=False): bit=0 ink, bit=1 white paper.
    Night Ink (dark_mode=True):      bit=1 white ink, bit=0 black paper.
    """
    assert w % 8 == 0
    rb = w // 8
    out = bytearray(rb * h)
    for y in range(h):
        row_off = y * rb
        src_off = y * w
        for x in range(w):
            is_ink = ink_mask[src_off + x] != 0
            bit = (1 if is_ink else 0) if dark_mode else (0 if is_ink else 1)
            if bit:
                out[row_off + (x >> 3)] |= 1 << (7 - (x & 7))
    return bytes(out)


def save_gray_png(path: Path, w: int, h: int, ink_mask: bytearray, dark_mode: bool = False) -> None:
    rows = []
    for y in range(h):
        row = bytearray(w)
        off = y * w
        for x in range(w):
            is_ink = ink_mask[off + x] != 0
            row[x] = (255 if is_ink else 0) if dark_mode else (0 if is_ink else 255)
        rows.append(b"\x00" + bytes(row))
    raw = b"".join(rows)

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def bayer_threshold(w: int, h: int, gray: bytearray, hard_white: int = 236, hard_black: int = 165) -> bytearray:
    """Crisp ink threshold with Bayer ordered stipple strictly on mid-gray shadows."""
    m = (
        (0, 8, 2, 10),
        (12, 4, 14, 6),
        (3, 11, 1, 9),
        (15, 7, 13, 5),
    )
    out = bytearray(w * h)
    for y in range(h):
        mrow = m[y & 3]
        off = y * w
        for x in range(w):
            v = gray[off + x]
            if v >= hard_white:
                out[off + x] = 0
            elif v <= hard_black:
                out[off + x] = 1
            else:
                thr = hard_black + (mrow[x & 3] + 0.5) * ((hard_white - hard_black) / 16.0)
                out[off + x] = 1 if v < thr else 0
    return out


def build_newspaper_plate(raw_pgm: Path, bed: tuple[int, int, int, int], preview_dir: Path | None) -> None:
    w, h, gray = read_pgm_p5(raw_pgm)
    if (w, h) != (PAPER_W, PAPER_H):
        raise ValueError(f"Expected {PAPER_W}x{PAPER_H} newspaper PGM, got {w}x{h}")
    # Auto-detect pure borders/shadows while preserving crisp woodcut lines & subtle stipple shadow
    ink = bayer_threshold(w, h, gray, hard_white=242, hard_black=178)

    # Clear the interior printing bed to spotless paper so zero stray dots hit dynamic Bitter text.
    bx0, by0, bx1, by1 = bed
    for y in range(max(0, by0), min(h, by1 + 1)):
        off = y * w
        for x in range(max(0, bx0), min(w, bx1 + 1)):
            ink[off + x] = 0

    ink_pct = 100.0 * sum(ink) / (w * h)
    light_bytes = pack_1bpp(w, h, ink, dark_mode=False)
    dark_bytes = pack_1bpp(w, h, ink, dark_mode=True)
    DARK_DIR.mkdir(parents=True, exist_ok=True)
    LIGHT_DIR.mkdir(parents=True, exist_ok=True)
    (DARK_DIR / "morning_paper.bin").write_bytes(dark_bytes)
    (LIGHT_DIR / "morning_paper.bin").write_bytes(light_bytes)
    print(f"Wrote morning_paper.bin ({len(dark_bytes)} B, ink={ink_pct:.1f}%, bed=({bx0},{by0})-({bx1},{by1}))")
    if preview_dir is not None:
        save_gray_png(preview_dir / "morning_paper_light.png", w, h, ink, dark_mode=False)
        save_gray_png(preview_dir / "morning_paper_night.png", w, h, ink, dark_mode=True)


def extract_and_fit_vignette(
    w: int,
    h: int,
    gray: bytearray,
    x_start: int,
    x_end: int,
    out_name: str,
    preview_dir: Path | None,
) -> None:
    # Detect ink bounding box inside [x_start..x_end)
    min_x, min_y = x_end, h
    max_x, max_y = x_start, 0
    for y in range(h):
        off = y * w
        for x in range(x_start, x_end):
            if gray[off + x] < 215:
                if x < min_x:
                    min_x = x
                if x > max_x:
                    max_x = x
                if y < min_y:
                    min_y = y
                if y > max_y:
                    max_y = y
    if max_x <= min_x or max_y <= min_y:
        raise ValueError(f"{out_name}: empty ink region in x=[{x_start},{x_end})")
    cw = max_x - min_x + 1
    ch = max_y - min_y + 1
    pad = 4
    avail_w = VIG_W - 2 * pad
    avail_h = VIG_H - 2 * pad
    scale = min(avail_w / cw, avail_h / ch)
    dw = max(1, int(round(cw * scale)))
    dh = max(1, int(round(ch * scale)))
    ox = (VIG_W - dw) // 2
    oy = (VIG_H - dh) // 2

    # Area-average downsample into 160x120 grayscale
    dst_gray = bytearray([255] * (VIG_W * VIG_H))
    for dy in range(dh):
        sy0 = min_y + (dy * ch) / dh
        sy1 = min_y + ((dy + 1) * ch) / dh
        iy0 = max(min_y, int(sy0))
        iy1 = min(max_y + 1, max(iy0 + 1, int(sy1 + 0.999)))
        for dx in range(dw):
            sx0 = min_x + (dx * cw) / dw
            sx1 = min_x + ((dx + 1) * cw) / dw
            ix0 = max(min_x, int(sx0))
            ix1 = min(max_x + 1, max(ix0 + 1, int(sx1 + 0.999)))
            acc = 0
            cnt = 0
            for sy in range(iy0, iy1):
                soff = sy * w
                for sx in range(ix0, ix1):
                    acc += gray[soff + sx]
                    cnt += 1
            dst_gray[(oy + dy) * VIG_W + (ox + dx)] = acc // cnt

    ink = bayer_threshold(VIG_W, VIG_H, dst_gray, hard_white=225, hard_black=45)
    ink_pct = 100.0 * sum(ink) / (VIG_W * VIG_H)
    light_bytes = pack_1bpp(VIG_W, VIG_H, ink, dark_mode=False)
    dark_bytes = pack_1bpp(VIG_W, VIG_H, ink, dark_mode=True)
    (DARK_DIR / f"{out_name}.bin").write_bytes(dark_bytes)
    (LIGHT_DIR / f"{out_name}.bin").write_bytes(light_bytes)
    print(f"Wrote {out_name}.bin ({len(dark_bytes)} B, ink={ink_pct:.1f}%, bbox=({min_x},{min_y})-({max_x},{max_y}))")
    if preview_dir is not None:
        save_gray_png(preview_dir / f"{out_name}_light.png", VIG_W, VIG_H, ink, dark_mode=False)
        save_gray_png(preview_dir / f"{out_name}_night.png", VIG_W, VIG_H, ink, dark_mode=True)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--paper-pgm", type=Path, required=True)
    ap.add_argument("--vignettes-pgm", type=Path, required=True)
    ap.add_argument("--bed", type=str, default=f"{PAPER_BED_X0},{PAPER_BED_Y0},{PAPER_BED_X1},{PAPER_BED_Y1}")
    ap.add_argument("--preview-dir", type=Path, default=None)
    args = ap.parse_args()

    bx0, by0, bx1, by1 = (int(v) for v in args.bed.split(","))
    build_newspaper_plate(args.paper_pgm, (bx0, by0, bx1, by1), args.preview_dir)

    vw, vh, vgray = read_pgm_p5(args.vignettes_pgm)
    mid = vw // 2
    extract_and_fit_vignette(vw, vh, vgray, 0, mid, "study_vignette", args.preview_dir)
    extract_and_fit_vignette(vw, vh, vgray, mid, vw, "system_vignette", args.preview_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
