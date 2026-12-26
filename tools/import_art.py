#!/usr/bin/env python3
"""Pyrography / scratchboard 1-bit sleep screen pipeline for X4C Study OS.

Reads upright illustrations from tools/art_src/slot{1..6}.* and:
  1. Converts to grayscale and smart-fits/pads to upright 480x800 (Lanczos).
  2. Applies gentle unsharp masking + S-curve / levels contrast so dark
     wood-burn lines stay crisp and light backgrounds snap to pure white.
  3. Applies Atkinson dithering (cleaner than Floyd-Steinberg on 1-bit e-ink).
  4. Optional --invert: outputs dark-background scratchboard plates (white/light
     engraving lines on solid pure-black #000000 background, zero grey speckle).
  5. Rotates and packs each 480x800 plate into X4C's 800x480 1bpp framebuffer
     (48,000 bytes, MSB-first, bit 0 = black, bit 1 = white;
     phyX = ly, phyY = 479 - lx).
  6. Writes raw 48,000-byte .bin plates to dist/sd_assets/screensavers/slot*.bin
     (keeping Flash free of 288 KB of embedded bitmaps!), exports upright
     480x800 BMP previews to tools/sim/out/sleep_*.bmp, and updates
     tools/sim/baselines.json.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys

from PIL import Image, ImageFilter, ImageOps

PORTRAIT_W = 480
PORTRAIT_H = 800
PANEL_W = 800
PANEL_H = 480
PANEL_ROW_BYTES = PANEL_W // 8
FB_SIZE = PANEL_ROW_BYTES * PANEL_H  # 48,000 bytes

SRC_EXTS = (".png", ".jpg", ".jpeg", ".webp", ".bmp", ".tif", ".tiff")

SLOT_META = {
    1: ("SLEEP_SMOKE_POSTER", "sleep_01_pine_squirrel.bmp", "Pine Squirrel"),
    2: ("SLEEP_SONORAN", "sleep_02_sonoran.bmp", "Sonoran Nights"),
    3: ("SLEEP_DESERT_MOON", "sleep_03_smoke_dragon.bmp", "Smoke Dragon"),
    4: ("SLEEP_MOUNTAIN_CABIN", "sleep_04_desert_owl.bmp", "Desert Owl"),
    5: ("SLEEP_BOTANICA", "sleep_05_botanica.bmp", "Botanica"),
    6: ("SLEEP_TOPO_MAP", "sleep_06_botanical_skull.bmp", "Botanical Skull"),
}


def find_slot_source(src_dir: Path, slot: int) -> Path:
    for ext in SRC_EXTS:
        cand = src_dir / f"slot{slot}{ext}"
        if cand.is_file():
            return cand
    raise FileNotFoundError(f"Missing source artwork for slot {slot} in {src_dir} (expected slot{slot}.*)")


def build_scurve_lut(black_pt: int = 24, white_pt: int = 236, gamma: float = 0.92, s_strength: float = 0.35) -> list[int]:
    lut: list[int] = []
    span = max(1, white_pt - black_pt)
    for v in range(256):
        if v <= black_pt:
            lut.append(0)
            continue
        if v >= white_pt:
            lut.append(255)
            continue
        t = (v - black_pt) / span
        t = math.pow(t, gamma)
        ss = t * t * (3.0 - 2.0 * t)
        blended = t * (1.0 - s_strength) + ss * s_strength
        lut.append(max(0, min(255, int(round(blended * 255.0)))))
    return lut


def is_already_dark_bg(gray: Image.Image) -> bool:
    """Detect whether an image already has a predominantly dark background."""
    raw = gray.get_flattened_data() if hasattr(gray, "get_flattened_data") else gray.getdata()
    pixels = list(raw)
    mean = sum(pixels) / max(1, len(pixels))
    return mean < 100.0


def preprocess_plate(img_path: Path, invert_mode: bool) -> Image.Image:
    """Convert to grayscale, smart-fit/pad to upright 480x800, sharpen, S-curve."""
    with Image.open(img_path) as im:
        if im.mode in ("RGBA", "LA") or (im.mode == "P" and "transparency" in im.info):
            rgba = im.convert("RGBA")
            bg = Image.new("RGBA", rgba.size, (255, 255, 255, 255))
            gray = Image.alpha_composite(bg, rgba).convert("L")
        else:
            gray = im.convert("L")

    w, h = gray.size
    already_dark = is_already_dark_bg(gray)

    if w / max(1, h) > 0.85:
        mx = int(w * 0.03)
        my_top = int(h * 0.06)
        my_bot = int(h * 0.14)
        cropped = gray.crop((mx, my_top, w - mx, h - my_bot))
        hist = cropped.histogram()
        total = sum(hist)
        acc = 0
        white_pt = 236
        for val in range(256):
            acc += hist[val]
            if acc >= total * 0.62:
                white_pt = max(170, min(220, val))
                break
        leveled = cropped.point(build_scurve_lut(black_pt=28, white_pt=white_pt, gamma=0.95, s_strength=0.45))
        fitted = ImageOps.pad(leveled, (PORTRAIT_W, PORTRAIT_H), method=Image.Resampling.LANCZOS, color=255, centering=(0.5, 0.5))
        out = fitted.filter(ImageFilter.UnsharpMask(radius=1.0, percent=110, threshold=4))
    else:
        fitted = ImageOps.fit(gray, (PORTRAIT_W, PORTRAIT_H), method=Image.Resampling.LANCZOS, centering=(0.5, 0.5))
        sharpened = fitted.filter(ImageFilter.UnsharpMask(radius=1.2, percent=120, threshold=4))
        # Stronger white-clip on dark-mode conversion so background is pure #000000 with zero grey speckle.
        if invert_mode and not already_dark:
            out = sharpened.point(build_scurve_lut(black_pt=22, white_pt=226, gamma=0.90, s_strength=0.45))
        elif invert_mode and already_dark:
            out = sharpened.point(build_scurve_lut(black_pt=32, white_pt=235, gamma=1.0, s_strength=0.40))
        else:
            out = sharpened.point(build_scurve_lut())

    # If user wants dark scratchboard mode, ensure background is black and lines are white.
    if invert_mode and not already_dark:
        out = ImageOps.invert(out)
    elif not invert_mode and already_dark:
        out = ImageOps.invert(out)
    return out


def atkinson_dither(gray: Image.Image) -> bytearray:
    """Atkinson dithering returning 480x800 1-bit flags (0=black, 1=white)."""
    w, h = gray.size
    raw = gray.get_flattened_data() if hasattr(gray, "get_flattened_data") else gray.getdata()
    buf = [float(p) for p in raw]
    out = bytearray(w * h)
    for y in range(h):
        row = y * w
        for x in range(w):
            idx = row + x
            old = buf[idx]
            new = 255.0 if old >= 128.0 else 0.0
            out[idx] = 1 if new > 0.0 else 0
            err = (old - new) * 0.125
            if x + 1 < w:
                buf[idx + 1] += err
            if x + 2 < w:
                buf[idx + 2] += err
            if y + 1 < h:
                nrow = idx + w
                if x > 0:
                    buf[nrow - 1] += err
                buf[nrow] += err
                if x + 1 < w:
                    buf[nrow + 1] += err
            if y + 2 < h:
                buf[idx + w * 2] += err
    return out


def pack_portrait_to_panel(bits: bytearray) -> bytes:
    """Rotate upright 480x800 bits (0=black, 1=white) into 800x480 panel bytes."""
    panel = bytearray(b"\xFF" * FB_SIZE)
    for ly in range(PORTRAIT_H):
        row = ly * PORTRAIT_W
        phy_x = ly
        byte_col = phy_x >> 3
        mask = 0x80 >> (phy_x & 7)
        for lx in range(PORTRAIT_W):
            if bits[row + lx] == 0:
                phy_y = PANEL_H - 1 - lx
                panel[phy_y * PANEL_ROW_BYTES + byte_col] &= ~mask
    return bytes(panel)


def save_upright_bmp_from_bits(bits: bytearray, w: int, h: int, path: Path) -> None:
    row_stride = (w * 3 + 3) & ~3
    payload = bytearray(row_stride * h)
    for y in range(h - 1, -1, -1):
        dst = (h - 1 - y) * row_stride
        row = y * w
        for x in range(w):
            v = 255 if bits[row + x] else 0
            payload[dst] = v
            payload[dst + 1] = v
            payload[dst + 2] = v
            dst += 3
    file_size = 54 + len(payload)
    hdr = struct.pack("<2sIHHI", b"BM", file_size, 0, 0, 54) + struct.pack(
        "<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(payload), 2835, 2835, 0, 0
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(hdr + payload)


def dark_pct_from_panel(panel_bytes: bytes) -> float:
    white = sum(bin(b).count("1") for b in panel_bytes)
    total = PANEL_W * PANEL_H
    return ((total - white) * 100.0) / total


def update_baselines(baselines_path: Path, out_dir: Path) -> None:
    rows: dict[str, dict] = {}
    if baselines_path.is_file():
        rows = json.loads(baselines_path.read_text(encoding="utf-8"))
    valid_sleep = {SLOT_META[s][1] for s in (1, 2, 3, 4, 5, 6)}
    for k in list(rows.keys()):
        if k.startswith("sleep_") and k not in valid_sleep:
            del rows[k]
    for p in sorted(out_dir.glob("*.bmp")):
        b = p.read_bytes()
        w, h = struct.unpack_from("<ii", b, 18)
        bpp = struct.unpack_from("<H", b, 28)[0]
        stride = (w * 3 + 3) & ~3
        dark = 0
        for y in range(h):
            off = 54 + y * stride
            for x in range(w):
                if b[off + x * 3] < 128:
                    dark += 1
        rows[p.name] = {
            "width": w,
            "height": h,
            "bpp": bpp,
            "bytes": len(b),
            "darkPct": round(dark * 100.0 / (w * h), 2),
            "payloadSha256": hashlib.sha256(b[54:]).hexdigest(),
        }
    baselines_path.write_text(json.dumps(dict(sorted(rows.items())), indent=2) + "\n", encoding="utf-8", newline="\n")


def main() -> int:
    parser = argparse.ArgumentParser(description="Convert all 6 upright 480x800 sleep screens for X4C.")
    parser.add_argument("--src-dir", type=Path, default=Path("tools/art_src"))
    parser.add_argument("--out-dir", type=Path, default=Path("tools/sim/out"))
    parser.add_argument("--sd-dir", type=Path, default=Path("dist/sd_assets/screensavers"))
    parser.add_argument("--baselines", type=Path, default=Path("tools/sim/baselines.json"))
    parser.add_argument("--invert", action="store_true", help="Output dark-background scratchboard plates (white ink on black)")
    args = parser.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    args.sd_dir.mkdir(parents=True, exist_ok=True)

    mode_label = "DARK SCRATCHBOARD" if args.invert else "LIGHT PYROGRAPHY"
    print(f"Sleep Screen Summary ({mode_label}, all 6 upright 480x800):")
    for slot in (1, 2, 3, 4, 5, 6):
        src_path = find_slot_source(args.src_dir, slot)
        gray = preprocess_plate(src_path, args.invert)
        bits = atkinson_dither(gray)
        panel_bytes = pack_portrait_to_panel(bits)
        bmp_name = SLOT_META[slot][1]
        save_upright_bmp_from_bits(bits, PORTRAIT_W, PORTRAIT_H, args.out_dir / bmp_name)
        (args.sd_dir / f"slot{slot}.bin").write_bytes(panel_bytes)
        dark = dark_pct_from_panel(panel_bytes)
        sha = hashlib.sha256(panel_bytes).hexdigest()[:16]
        print(f"  Slot {slot}  {bmp_name:30s} {PORTRAIT_W}x{PORTRAIT_H}  dark={dark:5.2f}%  white={100-dark:5.2f}%  sha256={sha}...")

    update_baselines(args.baselines, args.out_dir)
    print(f"Exported raw 48 KB plates -> {args.sd_dir}")
    print(f"Updated {args.baselines}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
