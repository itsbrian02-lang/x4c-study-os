#!/usr/bin/env python3
"""Convert 5 generated grow-room woodcut illustrations into crisp 1-bit 224x284 SD plates.

Outputs exact MSB-first 1bpp raw .bin files (28 B/row * 284 = 7,952 B each) matching
the X4C Study OS plate polarity convention:
  - dist/sd_assets/screensavers/grow_<0..4>.bin        (Night Ink:     1 = white ink, 0 = black bg)
  - dist/sd_assets/screensavers/light/grow_<0..4>.bin  (Paper Classic: 0 = black ink, 1 = white bg)
  - dist/sd_assets/screensavers/home_leaf.bin          (copy of grow_4.bin for boot & fallback)
  - dist/sd_assets/screensavers/light/home_leaf.bin    (copy of light/grow_4.bin)

Usage:
  python tools/build_grow_plates.py --s0 ... --s1 ... --s2 ... --s3 ... --s4 ... [--preview out.png]
"""

from __future__ import annotations

import argparse
from pathlib import Path
from PIL import Image, ImageOps

REPO = Path(__file__).resolve().parent.parent
DARK_DIR = REPO / "dist" / "sd_assets" / "screensavers"
LIGHT_DIR = DARK_DIR / "light"

PLATE_W = 224
PLATE_H = 284
EXPECTED_BYTES = (PLATE_W // 8) * PLATE_H  # 7952


def trim_and_fit(img_l: Image.Image, target_w: int = PLATE_W, target_h: int = PLATE_H) -> Image.Image:
    """Normalize white background, gently sharpen line art, and fit cleanly inside target_w x target_h."""
    # Boost bright near-white background pixels cleanly to pure 255 and preserve fine line art.
    lut = [255 if v >= 225 else (0 if v <= 42 else int((v - 42) * 255 / (225 - 42))) for v in range(256)]
    norm = img_l.point(lut)
    # Crop outer pure-white margin slightly using a fixed safe box from Stage 5 alignment
    # (caller passes consistent tent framing across all 6 stages so we preserve exact tent alignment!).
    w, h = norm.size
    scale = min((target_w - 8) / w, (target_h - 8) / h)
    nw = max(1, int(round(w * scale)))
    nh = max(1, int(round(h * scale)))
    resized = norm.resize((nw, nh), Image.Resampling.LANCZOS)
    canvas = Image.new("L", (target_w, target_h), 255)
    canvas.paste(resized, ((target_w - nw) // 2, (target_h - nh) // 2))
    return canvas


def to_1bit_plate(img_l: Image.Image, thresh: int = 185) -> Image.Image:
    """Crisp woodcut threshold tuned to preserve fine tent poles, light rays, and serrated leaves."""
    # Blend gentle 2x2 ordered threshold inside mid-tones so shading stays airy on 1-bit e-ink.
    bayer2 = ((0, 2), (3, 1))
    w, h = img_l.size
    src = img_l.load()
    out = Image.new("L", (w, h), 255)
    dst = out.load()
    for y in range(h):
        brow = bayer2[y & 1]
        for x in range(w):
            v = src[x, y]
            if v >= 228:
                dst[x, y] = 255
            elif v <= thresh - 36:
                dst[x, y] = 0
            else:
                local_t = thresh - 18 + brow[x & 1] * 12
                dst[x, y] = 255 if v > local_t else 0
    return out


def pack_1bpp(img_1bit_l: Image.Image, dark_mode: bool) -> bytes:
    w, h = img_1bit_l.size
    assert (w, h) == (PLATE_W, PLATE_H), f"bad size {(w, h)}"
    rb = w // 8
    px = img_1bit_l.load()
    buf = bytearray(rb * h)
    for y in range(h):
        roff = y * rb
        for x in range(w):
            is_ink = px[x, y] < 128
            bit = (1 if is_ink else 0) if dark_mode else (0 if is_ink else 1)
            if bit:
                buf[roff + (x >> 3)] |= 1 << (7 - (x & 7))
    return bytes(buf)


def find_content_bbox(img_l: Image.Image, white_thresh: int = 235) -> tuple[int, int, int, int]:
    w, h = img_l.size
    px = img_l.load()
    x0, y0, x1, y1 = w, h, 0, 0
    for y in range(h):
        for x in range(w):
            if px[x, y] < white_thresh:
                if x < x0:
                    x0 = x
                if y < y0:
                    y0 = y
                if x > x1:
                    x1 = x
                if y > y1:
                    y1 = y
    if x1 <= x0 or y1 <= y0:
        return (0, 0, w, h)
    pad = 8
    return (max(0, x0 - pad), max(0, y0 - pad), min(w, x1 + pad + 1), min(h, y1 + pad + 1))


def main() -> int:
    ap = argparse.ArgumentParser()
    for i in range(5):
        ap.add_argument(f"--s{i}", type=Path, required=True)
    ap.add_argument("--preview", type=Path, default=None)
    ap.add_argument("--thresh", type=int, default=185)
    args = ap.parse_args()

    DARK_DIR.mkdir(parents=True, exist_ok=True)
    LIGHT_DIR.mkdir(parents=True, exist_ok=True)

    # Compute ONE shared crop bbox across Stage 4 (full bloom) so all 5 tent frames stay rock-solid aligned!
    ref_raw = ImageOps.grayscale(Image.open(args.s4))
    shared_bbox = find_content_bbox(ref_raw)
    print(f"Shared tent crop bbox from stage 4 ({ref_raw.size[0]}x{ref_raw.size[1]}): {shared_bbox}")

    rendered_light: list[Image.Image] = []
    for stage in range(5):
        src_path: Path = getattr(args, f"s{stage}")
        raw_l = ImageOps.grayscale(Image.open(src_path))
        if raw_l.size != ref_raw.size:
            raw_l = raw_l.resize(ref_raw.size, Image.Resampling.LANCZOS)
        cropped = raw_l.crop(shared_bbox)
        fitted = trim_and_fit(cropped, PLATE_W, PLATE_H)
        plate_l = to_1bit_plate(fitted, thresh=args.thresh)
        dark_bytes = pack_1bpp(plate_l, dark_mode=True)
        light_bytes = pack_1bpp(plate_l, dark_mode=False)
        assert len(dark_bytes) == EXPECTED_BYTES and len(light_bytes) == EXPECTED_BYTES
        assert all((a ^ b) == 0xFF for a, b in zip(dark_bytes, light_bytes))

        (DARK_DIR / f"grow_{stage}.bin").write_bytes(dark_bytes)
        (LIGHT_DIR / f"grow_{stage}.bin").write_bytes(light_bytes)
        ink_pct = 100.0 * sum(bin(b).count("1") for b in dark_bytes) / (PLATE_W * PLATE_H)
        print(f"Wrote grow_{stage}.bin ({EXPECTED_BYTES} B dark+light, ink={ink_pct:4.1f}%)")
        rendered_light.append(plate_l)

        if stage == 4:
            (DARK_DIR / "home_leaf.bin").write_bytes(dark_bytes)
            (LIGHT_DIR / "home_leaf.bin").write_bytes(light_bytes)
            print(f"Updated home_leaf.bin & light/home_leaf.bin from grow_4.bin ({EXPECTED_BYTES} B)")

    if args.preview is not None:
        args.preview.parent.mkdir(parents=True, exist_ok=True)
        gap = 8
        cols = 5
        rows = 1
        pw = cols * PLATE_W + (cols + 1) * gap
        ph = rows * PLATE_H + (rows + 1) * gap
        sheet = Image.new("L", (pw, ph), 220)
        for idx, im in enumerate(rendered_light):
            r, c = divmod(idx, cols)
            sheet.paste(im, (gap + c * (PLATE_W + gap), gap + r * (PLATE_H + gap)))
        sheet.save(args.preview)
        print(f"Wrote preview contact sheet {args.preview}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
