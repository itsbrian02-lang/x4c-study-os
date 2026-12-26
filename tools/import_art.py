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

from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageOps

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
    7: ("SLEEP_AMMONITIDA", "sleep_07_ammonitida.bmp", "Ammonitida"),
    8: ("SLEEP_STAGHORN_FERNS", "sleep_08_staghorn_ferns.bmp", "Staghorn Ferns"),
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
    valid_sleep = {SLOT_META[s][1] for s in (1, 2, 3, 4, 5, 6, 7, 8)}
    for k in list(rows.keys()):
        base = k.split("/")[-1]
        if base.startswith("sleep_") and base not in valid_sleep:
            del rows[k]
    bmp_entries = [(p.name, p) for p in sorted(out_dir.glob("*.bmp"))]
    light_dir = out_dir / "light"
    if light_dir.is_dir():
        bmp_entries += [(f"light/{p.name}", p) for p in sorted(light_dir.glob("*.bmp"))]
    for key, p in bmp_entries:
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
        rows[key] = {
            "width": w,
            "height": h,
            "bpp": bpp,
            "bytes": len(b),
            "darkPct": round(dark * 100.0 / (w * h), 2),
            "payloadSha256": hashlib.sha256(b[54:]).hexdigest(),
        }
    baselines_path.write_text(json.dumps(dict(sorted(rows.items())), indent=2) + "\n", encoding="utf-8", newline="\n")


def draw_diamond(draw: ImageDraw.ImageDraw, cx: int, cy: int, r: int, fill: int | None = None, outline: int = 255) -> None:
    pts = [(cx, cy - r), (cx + r, cy), (cx, cy + r), (cx - r, cy)]
    draw.polygon(pts, fill=fill, outline=outline)


def draw_four_point_star(draw: ImageDraw.ImageDraw, cx: int, cy: int, outer: int, inner: int = 2, fill: int = 255) -> None:
    pts = [
        (cx, cy - outer), (cx + inner, cy - inner),
        (cx + outer, cy), (cx + inner, cy + inner),
        (cx, cy + outer), (cx - inner, cy + inner),
        (cx - outer, cy), (cx - inner, cy - inner),
    ]
    draw.polygon(pts, fill=fill)


def draw_botanical_corner(draw: ImageDraw.ImageDraw, ox: int, oy: int, sx: int, sy: int) -> None:
    # Crisp symmetrical 1-bit leaf-scroll flourish rooted at inner corner (ox, oy).
    draw.line([(ox, oy), (ox + sx * 22, oy + sy * 22)], fill=255, width=1)
    # Three delicate leaflet diamonds along the diagonal spray
    for step, r in ((9, 4), (17, 5), (26, 3)):
        lx = ox + sx * step
        ly = oy + sy * step
        draw_diamond(draw, lx, ly, r, fill=0, outline=255)
    # Two curling side fronds
    draw.line([(ox + sx * 6, oy + sy * 6), (ox + sx * 28, oy + sy * 4)], fill=255, width=1)
    draw_diamond(draw, ox + sx * 30, oy + sy * 4, 3, fill=255, outline=255)
    draw.line([(ox + sx * 6, oy + sy * 6), (ox + sx * 4, oy + sy * 28)], fill=255, width=1)
    draw_diamond(draw, ox + sx * 4, oy + sy * 30, 3, fill=255, outline=255)


def gild_bits(slot: int, bits: bytearray) -> bytearray:
    """Apply precision 1-bit white-on-black ornamental gilding to Slots 1, 3, 4, 5, 6 (Slot 2 stays full-bleed)."""
    if slot == 2:
        return bits  # Keep full-bleed Sonoran Nights unframed!

    im = Image.new("L", (PORTRAIT_W, PORTRAIT_H))
    im.putdata([255 if b else 0 for b in bits])
    d = ImageDraw.Draw(im)
    W, H = PORTRAIT_W, PORTRAIT_H

    if slot == 1:
        # Pine Squirrel: double hairline border (18px margin, 6px gap) + corner diamond filigree + top/bottom finials
        m1, m2 = 18, 24
        d.rectangle([m1, m1, W - 1 - m1, H - 1 - m1], outline=255, width=1)
        d.rectangle([m2, m2, W - 1 - m2, H - 1 - m2], outline=255, width=1)
        # Corner diamond filigree
        for cx, cy in ((m1 + 3, m1 + 3), (W - 1 - m1 - 3, m1 + 3), (m1 + 3, H - 1 - m1 - 3), (W - 1 - m1 - 3, H - 1 - m1 - 3)):
            draw_diamond(d, cx, cy, 8, fill=0, outline=255)
            draw_diamond(d, cx, cy, 3, fill=255, outline=255)
        # Tiny top/bottom center finials
        for fy, dy in ((m1, 1), (H - 1 - m1, -1)):
            d.rectangle([W // 2 - 22, fy - 4, W // 2 + 22, fy + 10 if dy > 0 else fy + 4], fill=0)
            d.line([(W // 2 - 22, fy), (W // 2 + 22, fy)], fill=255, width=1)
            d.line([(W // 2 - 14, fy + dy * 6), (W // 2 + 14, fy + dy * 6)], fill=255, width=1)
            draw_diamond(d, W // 2, fy + dy * 3, 5, fill=255, outline=255)
            draw_diamond(d, W // 2 - 18, fy + dy * 3, 2, fill=255, outline=255)
            draw_diamond(d, W // 2 + 18, fy + dy * 3, 2, fill=255, outline=255)

    elif slot == 3:
        # Smoke Dragon: thin double-hairline scroll frame (1px outer, 1px inner, tight 4px gap) + corner brackets
        # Clears bbox (47, 50, 432, 778) and leaves all 4 corners clean around horn & tail clouds.
        m1, m2, br = 12, 16, 26
        d.rectangle([m1, m1, W - 1 - m1, H - 1 - m1], outline=255, width=1)
        d.rectangle([m2, m2, W - 1 - m2, H - 1 - m2], outline=255, width=1)
        # Scroll corner brackets with small hollow square tips
        for cx, sx in ((m1, 1), (W - 1 - m1, -1)):
            for cy, sy in ((m1, 1), (H - 1 - m1, -1)):
                d.line([(cx + sx * 10, cy + sy * 10), (cx + sx * br, cy + sy * 10)], fill=255, width=1)
                d.line([(cx + sx * 10, cy + sy * 10), (cx + sx * 10, cy + sy * br)], fill=255, width=1)
                d.rectangle([min(cx + sx * (br - 1), cx + sx * (br + 4)), min(cy + sy * 8, cy + sy * 12),
                             max(cx + sx * (br - 1), cx + sx * (br + 4)), max(cy + sy * 8, cy + sy * 12)], outline=255, width=1)
                d.rectangle([min(cx + sx * 8, cx + sx * 12), min(cy + sy * (br - 1), cy + sy * (br + 4)),
                             max(cx + sx * 8, cx + sx * 12), max(cy + sy * (br - 1), cy + sy * (br + 4))], outline=255, width=1)
                draw_diamond(d, cx + sx * 10, cy + sy * 10, 3, fill=255, outline=255)

    elif slot == 4:
        # Desert Owl: Almanac double border with notched corner cutouts, midpoint tick marks, top-corner 4-pt stars
        m1, m2, notch = 12, 18, 16
        # Outer notched frame
        outer_pts = [
            (m1 + notch, m1), (W - 1 - m1 - notch, m1),
            (W - 1 - m1, m1 + notch), (W - 1 - m1, H - 1 - m1 - notch),
            (W - 1 - m1 - notch, H - 1 - m1), (m1 + notch, H - 1 - m1),
            (m1, H - 1 - m1 - notch), (m1, m1 + notch),
        ]
        d.polygon(outer_pts, outline=255)
        # Inner notched frame
        ni = notch - 3
        inner_pts = [
            (m2 + ni, m2), (W - 1 - m2 - ni, m2),
            (W - 1 - m2, m2 + ni), (W - 1 - m2, H - 1 - m2 - ni),
            (W - 1 - m2 - ni, H - 1 - m2), (m2 + ni, H - 1 - m2),
            (m2, H - 1 - m2 - ni), (m2, m2 + ni),
        ]
        d.polygon(inner_pts, outline=255)
        # Midpoint tick marks (top/bottom/left/right)
        for tx in (W // 2 - 8, W // 2, W // 2 + 8):
            h_len = 12 if tx == W // 2 else 7
            d.line([(tx, m1 - 4), (tx, m1 + h_len)], fill=255, width=1)
            d.line([(tx, H - 1 - m1 + 4), (tx, H - 1 - m1 - h_len)], fill=255, width=1)
        for ty in (H // 2 - 8, H // 2, H // 2 + 8):
            w_len = 12 if ty == H // 2 else 7
            d.line([(m1 - 4, ty), (m1 + w_len, ty)], fill=255, width=1)
            d.line([(W - 1 - m1 + 4, ty), (W - 1 - m1 - w_len, ty)], fill=255, width=1)
        # Crisp 4-point star accents in empty top corners (well clear of owl bbox x=96..386)
        draw_four_point_star(d, 52, 56, 12, 3, fill=255)
        draw_four_point_star(d, 74, 38, 5, 1, fill=255)
        draw_four_point_star(d, W - 52, 56, 12, 3, fill=255)
        draw_four_point_star(d, W - 74, 38, 5, 1, fill=255)

    elif slot == 5:
        # Botanica: ornate apothecary specimen frame + beaded inner rule + corner flourishes + caption
        m1, m2, m3 = 10, 14, 19
        d.rectangle([m1, m1, W - 1 - m1, H - 1 - m1], outline=255, width=1)
        d.rectangle([m2, m2, W - 1 - m2, H - 1 - m2], outline=255, width=1)
        # Inner beaded/dashed rule
        for x in range(m3, W - m3, 8):
            d.line([(x, m3), (min(x + 3, W - 1 - m3), m3)], fill=255, width=1)
            d.line([(x, H - 1 - m3), (min(x + 3, W - 1 - m3), H - 1 - m3)], fill=255, width=1)
        for y in range(m3, H - m3, 8):
            d.line([(m3, y), (m3, min(y + 3, H - 1 - m3))], fill=255, width=1)
            d.line([(W - 1 - m3, y), (W - 1 - m3, min(y + 3, H - 1 - m3))], fill=255, width=1)
        # Symmetrical botanical corner flourishes
        draw_botanical_corner(d, m3 + 2, m3 + 2, 1, 1)
        draw_botanical_corner(d, W - 1 - m3 - 2, m3 + 2, -1, 1)
        draw_botanical_corner(d, m3 + 2, H - 1 - m3 - 2, 1, -1)
        draw_botanical_corner(d, W - 1 - m3 - 2, H - 1 - m3 - 2, -1, -1)
        # Tiny bottom plate caption (FIG. 05 // BOTANICA) well below botanica bbox (ends y=690)
        caption = "FIG. 05 // BOTANICA"
        try:
            font = ImageFont.truetype("C:/Windows/Fonts/consola.ttf", 14)
        except Exception:
            font = ImageFont.load_default()
        bbox = d.textbbox((0, 0), caption, font=font)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        tx = (W - tw) // 2
        ty = 738
        d.line([(tx - 38, ty + th // 2 + 1), (tx - 12, ty + th // 2 + 1)], fill=255, width=1)
        d.line([(tx + tw + 12, ty + th // 2 + 1), (tx + tw + 38, ty + th // 2 + 1)], fill=255, width=1)
        d.text((tx, ty), caption, fill=255, font=font)

    elif slot == 6:
        # Botanical Skull / Memento Mori: Victorian double border, stepped corners, rules above/below skull
        m1, m2, st = 16, 22, 18
        d.rectangle([m1, m1, W - 1 - m1, H - 1 - m1], outline=255, width=1)
        d.rectangle([m2, m2, W - 1 - m2, H - 1 - m2], outline=255, width=1)
        # Stepped corner ornaments
        for cx, sx in ((m1, 1), (W - 1 - m1, -1)):
            for cy, sy in ((m1, 1), (H - 1 - m1, -1)):
                d.rectangle([min(cx, cx + sx * st), min(cy, cy + sy * st),
                             max(cx, cx + sx * st), max(cy, cy + sy * st)], outline=255, width=1)
                d.rectangle([min(cx + sx * 6, cx + sx * (st + 10)), min(cy + sy * 6, cy + sy * (st + 10)),
                             max(cx + sx * 6, cx + sx * (st + 10)), max(cy + sy * 6, cy + sy * (st + 10))], outline=255, width=1)
                draw_diamond(d, cx + sx * 12, cy + sy * 12, 3, fill=255, outline=255)
        # Subtle horizontal rule accents above (y=152) and below (y=632) skull bbox (y=192..587)
        for ry in (150, 636):
            d.line([(72, ry), (W // 2 - 14, ry)], fill=255, width=1)
            d.line([(W // 2 + 14, ry), (W - 72, ry)], fill=255, width=1)
            draw_diamond(d, W // 2, ry, 5, fill=0, outline=255)
            draw_diamond(d, W // 2, ry, 2, fill=255, outline=255)
            d.rectangle([70, ry - 1, 74, ry + 1], fill=255)
            d.rectangle([W - 74, ry - 1, W - 70, ry + 1], fill=255)

    # Snap strictly to pure 1-bit {0, 1} with zero grey speckle.
    raw = im.get_flattened_data() if hasattr(im, "get_flattened_data") else im.getdata()
    return bytearray(1 if p >= 128 else 0 for p in raw)


def _load_caption_font(size: int = 14) -> ImageFont.ImageFont:
    for cand in ("C:/Windows/Fonts/consola.ttf", "C:/Windows/Fonts/cour.ttf"):
        if Path(cand).is_file():
            try:
                return ImageFont.truetype(cand, size)
            except Exception:
                pass
    return ImageFont.load_default()


def add_thin_double_frame(bits: bytearray) -> bytearray:
    """Apply clean thin double-hairline frame + corner diamonds for Slots 7 & 8."""
    im = Image.new("L", (PORTRAIT_W, PORTRAIT_H))
    im.putdata([255 if b else 0 for b in bits])
    d = ImageDraw.Draw(im)
    m1, m2 = 10, 14
    d.rectangle([m1, m1, PORTRAIT_W - 1 - m1, PORTRAIT_H - 1 - m1], outline=255, width=1)
    d.rectangle([m2, m2, PORTRAIT_W - 1 - m2, PORTRAIT_H - 1 - m2], outline=255, width=1)
    for cx, sx in ((m1, 1), (PORTRAIT_W - 1 - m1, -1)):
        for cy, sy in ((m1, 1), (PORTRAIT_H - 1 - m1, -1)):
            draw_diamond(d, cx + sx * 4, cy + sy * 4, 4, fill=255, outline=255)
    raw = im.get_flattened_data() if hasattr(im, "get_flattened_data") else im.getdata()
    return bytearray(1 if p >= 128 else 0 for p in raw)


def build_light_plate(slot: int, out_dir: Path, src_dir: Path) -> bytearray:
    """Create a light-mode 480x800 1-bit plate (white paper ground, dark engraving ink)."""
    bmp_name = SLOT_META[slot][1]
    if slot == 6:
        # Keep Slot 6's natural anatomical polarity (white bone, dark cross-hatching, hollow black eye socket!)
        # by flipping ONLY the outer background around the skull from black -> white, then drawing dark gilding.
        from collections import deque
        with Image.open(src_dir / "slot6.jpg") as im:
            g = im.convert("L")
            g = g.resize((PORTRAIT_W, PORTRAIT_H), Image.Resampling.LANCZOS) if g.size != (PORTRAIT_W, PORTRAIT_H) else g
            px = g.load()
            W, H = g.size
            bg = bytearray(W * H)
            q = deque([(0, 0), (W - 1, 0), (0, H - 1), (W - 1, H - 1)])
            for sx, sy in q:
                if px[sx, sy] < 32:
                    bg[sy * W + sx] = 1
            while q:
                cx, cy = q.popleft()
                for nx, ny in ((cx - 1, cy), (cx + 1, cy), (cx, cy - 1), (cx, cy + 1)):
                    if 0 <= nx < W and 0 <= ny < H and not bg[ny * W + nx] and px[nx, ny] < 32:
                        bg[ny * W + nx] = 1
                        q.append((nx, ny))
            for y in range(H):
                row = y * W
                for x in range(W):
                    if bg[row + x]:
                        px[x, y] = 255
            bits = atkinson_dither(g)
        # Overlay Victorian double border + stepped corners + diamond rules in DARK ink (0)
        im_out = Image.new("L", (PORTRAIT_W, PORTRAIT_H))
        im_out.putdata([255 if b else 0 for b in bits])
        d = ImageDraw.Draw(im_out)
        W, H = PORTRAIT_W, PORTRAIT_H
        m1, m2, st = 16, 22, 18
        d.rectangle([m1, m1, W - 1 - m1, H - 1 - m1], outline=0, width=1)
        d.rectangle([m2, m2, W - 1 - m2, H - 1 - m2], outline=0, width=1)
        for cx, sx in ((m1, 1), (W - 1 - m1, -1)):
            for cy, sy in ((m1, 1), (H - 1 - m1, -1)):
                d.rectangle([min(cx, cx + sx * st), min(cy, cy + sy * st),
                             max(cx, cx + sx * st), max(cy, cy + sy * st)], outline=0, width=1)
                d.rectangle([min(cx + sx * 6, cx + sx * (st + 10)), min(cy + sy * 6, cy + sy * (st + 10)),
                             max(cx + sx * 6, cx + sx * (st + 10)), max(cy + sy * 6, cy + sy * (st + 10))], outline=0, width=1)
                draw_diamond(d, cx + sx * 12, cy + sy * 12, 3, fill=0, outline=0)
        for ry in (150, 636):
            d.line([(72, ry), (W // 2 - 14, ry)], fill=0, width=1)
            d.line([(W // 2 + 14, ry), (W - 72, ry)], fill=0, width=1)
            draw_diamond(d, W // 2, ry, 5, fill=255, outline=0)
            draw_diamond(d, W // 2, ry, 2, fill=0, outline=0)
            d.rectangle([70, ry - 1, 74, ry + 1], fill=0)
            d.rectangle([W - 74, ry - 1, W - 70, ry + 1], fill=0)
        raw = im_out.get_flattened_data() if hasattr(im_out, "get_flattened_data") else im_out.getdata()
        return bytearray(1 if p >= 128 else 0 for p in raw)

    # Slots 1, 2, 3, 4, 5, 7, 8: invert finalized dark gilded plate -> crisp dark ink on pure #FFFFFF paper!
    with Image.open(out_dir / bmp_name) as im:
        g = im.convert("L")
        raw = g.get_flattened_data() if hasattr(g, "get_flattened_data") else g.getdata()
        return bytearray(0 if p >= 128 else 1 for p in raw)


def main() -> int:
    parser = argparse.ArgumentParser(description="Convert all 8 upright 480x800 sleep screens for X4C.")
    parser.add_argument("--src-dir", type=Path, default=Path("tools/art_src"))
    parser.add_argument("--out-dir", type=Path, default=Path("tools/sim/out"))
    parser.add_argument("--sd-dir", type=Path, default=Path("dist/sd_assets/screensavers"))
    parser.add_argument("--baselines", type=Path, default=Path("tools/sim/baselines.json"))
    parser.add_argument("--invert", action="store_true", help="Output dark-background scratchboard plates (white ink on black)")
    parser.add_argument("--gild", action="store_true", help="Apply 1-bit white-on-black gilding frames to Slot 3 + 7,8")
    parser.add_argument("--light", action="store_true", help="Export light-mode paper plates to dist/sd_assets/screensavers/light/")
    args = parser.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    args.sd_dir.mkdir(parents=True, exist_ok=True)

    if args.light:
        light_sd = args.sd_dir / "light"
        light_out = args.out_dir / "light"
        light_sd.mkdir(parents=True, exist_ok=True)
        light_out.mkdir(parents=True, exist_ok=True)
        print("Exporting Light Mode (paper ground, dark ink) sleep plates for Slots 1-8:")
        for slot in (1, 2, 3, 4, 5, 6, 7, 8):
            bmp_name = SLOT_META[slot][1]
            bits = build_light_plate(slot, args.out_dir, args.src_dir)
            panel_bytes = pack_portrait_to_panel(bits)
            save_upright_bmp_from_bits(bits, PORTRAIT_W, PORTRAIT_H, light_out / bmp_name)
            (light_sd / f"slot{slot}.bin").write_bytes(panel_bytes)
            dark = dark_pct_from_panel(panel_bytes)
            sha = hashlib.sha256(panel_bytes).hexdigest()[:16]
            print(f"  Slot {slot}  light/{bmp_name:28s} {PORTRAIT_W}x{PORTRAIT_H}  ink={dark:5.2f}%  paper={100-dark:5.2f}%  sha256={sha}...")
        update_baselines(args.baselines, args.out_dir)
        print(f"Exported raw 48 KB light plates -> {light_sd}")
        print(f"Updated {args.baselines}")
        return 0

    if args.gild:
        # Gild Slot 3 from existing packed plate (keeps Slots 2, 1, 4, 5, 6 untouched — or re-gilds 3 only),
        # and export bonus SD-only plates Slots 7 & 8 (zero embedded Flash bloat!).
        print("Applying --gild pass to Slot 3 + generating SD-only bonus plates 7 & 8:")
        for slot in (3,):
            bmp_name = SLOT_META[slot][1]
            with Image.open(args.out_dir / bmp_name) as im:
                g = im.convert("L")
                raw = g.get_flattened_data() if hasattr(g, "get_flattened_data") else g.getdata()
                bits = bytearray(1 if p >= 128 else 0 for p in raw)
            gilded = gild_bits(slot, bits)
            panel_bytes = pack_portrait_to_panel(gilded)
            save_upright_bmp_from_bits(gilded, PORTRAIT_W, PORTRAIT_H, args.out_dir / bmp_name)
            (args.sd_dir / f"slot{slot}.bin").write_bytes(panel_bytes)
            dark = dark_pct_from_panel(panel_bytes)
            sha = hashlib.sha256(panel_bytes).hexdigest()[:16]
            print(f"  Slot {slot}  {bmp_name:30s} {PORTRAIT_W}x{PORTRAIT_H}  dark={dark:5.2f}%  white={100-dark:5.2f}%  sha256={sha}...")
        for slot in (7, 8):
            bmp_name = SLOT_META[slot][1]
            with Image.open(args.out_dir / bmp_name) as im:
                g = im.convert('L')
                raw = g.get_flattened_data() if hasattr(g, 'get_flattened_data') else g.getdata()
                bits = add_thin_double_frame(bytearray(1 if p >= 128 else 0 for p in raw))
            panel_bytes = pack_portrait_to_panel(bits)
            save_upright_bmp_from_bits(bits, PORTRAIT_W, PORTRAIT_H, args.out_dir / bmp_name)
            (args.sd_dir / f"slot{slot}.bin").write_bytes(panel_bytes)
            dark = dark_pct_from_panel(panel_bytes)
            sha = hashlib.sha256(panel_bytes).hexdigest()[:16]
            print(f"  Slot {slot}  {bmp_name:30s} {PORTRAIT_W}x{PORTRAIT_H}  dark={dark:5.2f}%  white={100-dark:5.2f}%  sha256={sha}...")
        update_baselines(args.baselines, args.out_dir)
        print(f"Updated {args.baselines}")
        return 0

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
