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
    7: ("SLEEP_INCENSE_BRASS", "sleep_07_incense_brass.bmp", "Incense & Brass"),
    8: ("SLEEP_LOWRIDER_HERBARIUM", "sleep_08_lowrider_herbarium.bmp", "Lowrider Herbarium"),
    9: ("SLEEP_LUNA_MOTH", "sleep_09_luna_moth.bmp", "Luna Moth"),
    10: ("SLEEP_HOURGLASS_FLORA", "sleep_10_hourglass_flora.bmp", "Hourglass Flora"),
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


def apply_local_clahe(gray: Image.Image, tiles_x: int = 4, tiles_y: int = 6, clip_limit: float = 2.0) -> Image.Image:
    """Fast pure-Pillow tiled Contrast-Limited Adaptive Histogram Equalization (CLAHE)."""
    w, h = gray.size
    raw = gray.get_flattened_data() if hasattr(gray, "get_flattened_data") else gray.getdata()
    src = list(raw)
    tw = w / tiles_x
    th = h / tiles_y
    cdfs: list[list[list[int]]] = []
    for ty in range(tiles_y):
        row_cdfs: list[list[int]] = []
        y0 = int(ty * th)
        y1 = min(h, int((ty + 1) * th))
        for tx in range(tiles_x):
            x0 = int(tx * tw)
            x1 = min(w, int((tx + 1) * tw))
            hist = [0] * 256
            count = 0
            for yy in range(y0, y1):
                off = yy * w
                for xx in range(x0, x1):
                    hist[src[off + xx]] += 1
                    count += 1
            if count == 0:
                row_cdfs.append(list(range(256)))
                continue
            limit = max(1, int(clip_limit * count / 256.0))
            excess = 0
            for i in range(256):
                if hist[i] > limit:
                    excess += hist[i] - limit
                    hist[i] = limit
            bonus = excess // 256
            rem = excess - bonus * 256
            for i in range(256):
                hist[i] += bonus + (1 if i < rem else 0)
            cdf = [0] * 256
            acc = 0
            for i in range(256):
                acc += hist[i]
                cdf[i] = min(255, int(round(acc * 255.0 / count)))
            row_cdfs.append(cdf)
        cdfs.append(row_cdfs)

    out = bytearray(w * h)
    for y in range(h):
        fy = (y + 0.5) / th - 0.5
        ty0 = max(0, min(tiles_y - 1, int(math.floor(fy))))
        ty1 = max(0, min(tiles_y - 1, ty0 + 1))
        wy = max(0.0, min(1.0, fy - ty0)) if ty1 != ty0 else 0.0
        off = y * w
        for x in range(w):
            fx = (x + 0.5) / tw - 0.5
            tx0 = max(0, min(tiles_x - 1, int(math.floor(fx))))
            tx1 = max(0, min(tiles_x - 1, tx0 + 1))
            wx = max(0.0, min(1.0, fx - tx0)) if tx1 != tx0 else 0.0
            v = src[off + x]
            c00 = cdfs[ty0][tx0][v]
            c10 = cdfs[ty0][tx1][v]
            c01 = cdfs[ty1][tx0][v]
            c11 = cdfs[ty1][tx1][v]
            top = c00 * (1.0 - wx) + c10 * wx
            bot = c01 * (1.0 - wx) + c11 * wx
            out[off + x] = max(0, min(255, int(round(top * (1.0 - wy) + bot * wy))))
    res = Image.new("L", (w, h))
    res.putdata(out)
    return res


def edge_aware_etching(gray: Image.Image, strength: float = 0.28) -> Image.Image:
    """Enhance fine woodcut/engraving linework without amplifying flat-ground speckle."""
    sharp = gray.filter(ImageFilter.UnsharpMask(radius=1.15, percent=135, threshold=5))
    edges = sharp.filter(ImageFilter.FIND_EDGES)
    raw_s = sharp.get_flattened_data() if hasattr(sharp, "get_flattened_data") else sharp.getdata()
    raw_e = edges.get_flattened_data() if hasattr(edges, "get_flattened_data") else edges.getdata()
    out = bytearray(sharp.size[0] * sharp.size[1])
    for i, (sv, ev) in enumerate(zip(raw_s, raw_e)):
        # Only reinforce dark ink edges (skip flat near-white paper)
        if sv < 238 and ev > 18:
            val = sv - (ev * strength)
        else:
            val = float(sv)
        out[i] = max(0, min(255, int(round(val))))
    res = Image.new("L", sharp.size)
    res.putdata(out)
    return res


BAYER_4X4 = (
    0, 8, 2, 10,
    12, 4, 14, 6,
    3, 11, 1, 9,
    15, 7, 13, 5,
)


def preprocess_plate(
    img_path: Path,
    invert_mode: bool,
    use_clahe: bool = True,
    clahe_blend: float = 0.28,
    etch_strength: float = 0.22,
    pad_margin: int = 24,
) -> Image.Image:
    """Multi-stage engraving prep: fit to 480x800, CLAHE blend, edge-aware etching, S-curve."""
    with Image.open(img_path) as im:
        if im.mode in ("RGBA", "LA") or (im.mode == "P" and "transparency" in im.info):
            rgba = im.convert("RGBA")
            bg = Image.new("RGBA", rgba.size, (255, 255, 255, 255))
            gray = Image.alpha_composite(bg, rgba).convert("L")
        else:
            gray = im.convert("L")

    w, h = gray.size
    already_dark = is_already_dark_bg(gray)
    bg_color = 0 if already_dark else 255

    # Auto-trim empty outer margin on light-background engravings so subjects fill the frame consistently.
    if not already_dark:
        inv_for_bbox = ImageOps.invert(gray).point(lambda v: 255 if v > 18 else 0)
        bbox = inv_for_bbox.getbbox()
        if bbox:
            pad_px = max(6, int(min(w, h) * 0.02))
            gray = gray.crop((max(0, bbox[0] - pad_px), max(0, bbox[1] - pad_px),
                              min(w, bbox[2] + pad_px), min(h, bbox[3] + pad_px)))

    # Fit cleanly inside frame padding so ornate borders & captions never clip the subject
    inner_w = PORTRAIT_W - pad_margin * 2
    inner_h = PORTRAIT_H - pad_margin * 2 - 40  # extra room below for plate caption
    contained = ImageOps.contain(gray, (inner_w, inner_h), method=Image.Resampling.LANCZOS)
    canvas = Image.new("L", (PORTRAIT_W, PORTRAIT_H), bg_color)
    ox = (PORTRAIT_W - contained.size[0]) // 2
    oy = pad_margin + max(0, (inner_h - contained.size[1]) // 2)
    canvas.paste(contained, (ox, oy))

    # Work in light-paper polarity during CLAHE & edge etching so ink darkening always targets lines
    work = ImageOps.invert(canvas) if already_dark else canvas

    if use_clahe and clahe_blend > 0.0:
        clahe = apply_local_clahe(work, tiles_x=4, tiles_y=6, clip_limit=2.0)
        work = Image.blend(work, clahe, clahe_blend)

    if etch_strength > 0.0:
        work = edge_aware_etching(work, strength=etch_strength)
    else:
        work = work.filter(ImageFilter.UnsharpMask(radius=1.2, percent=120, threshold=4))

    # Clean S-curve levels snap flat paper to #FFFFFF (255) and deep engraved shadows to #000000 (0)
    work = work.point(build_scurve_lut(black_pt=26, white_pt=224, gamma=0.92, s_strength=0.45))

    if invert_mode:
        return ImageOps.invert(work)
    return work


def atkinson_dither(gray: Image.Image, stipple_blend: float = 0.0) -> bytearray:
    """Atkinson + optional ordered Bayer 4x4 stipple blend (0=black, 1=white)."""
    w, h = gray.size
    raw = gray.get_flattened_data() if hasattr(gray, "get_flattened_data") else gray.getdata()
    buf = [float(p) for p in raw]
    out = bytearray(w * h)
    use_stipple = stipple_blend > 0.0
    for y in range(h):
        row = y * w
        by = (y & 3) << 2
        for x in range(w):
            idx = row + x
            old = buf[idx]
            thresh = 128.0
            if use_stipple and 20.0 < old < 235.0:
                bayer_off = ((BAYER_4X4[by | (x & 3)] + 0.5) / 16.0 - 0.5) * 96.0
                thresh += bayer_off * stipple_blend
            new = 255.0 if old >= thresh else 0.0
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
    valid_sleep = {SLOT_META[s][1] for s in range(1, 11)}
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


def add_plate_frame_and_caption(bits: bytearray, slot: int, dark_ground: bool = True) -> bytearray:
    """Apply museum-grade double hairline frame + corner filigree + plate caption for Slots 7 & 8."""
    im = Image.new("L", (PORTRAIT_W, PORTRAIT_H))
    im.putdata([255 if b else 0 for b in bits])
    d = ImageDraw.Draw(im)
    fg = 255 if dark_ground else 0
    bg = 0 if dark_ground else 255
    W, H = PORTRAIT_W, PORTRAIT_H
    m1, m2 = 12, 16
    d.rectangle([m1, m1, W - 1 - m1, H - 1 - m1], outline=fg, width=1)
    d.rectangle([m2, m2, W - 1 - m2, H - 1 - m2], outline=fg, width=1)
    for cx, sx in ((m1, 1), (W - 1 - m1, -1)):
        for cy, sy in ((m1, 1), (H - 1 - m1, -1)):
            draw_diamond(d, cx + sx * 4, cy + sy * 4, 6, fill=bg, outline=fg)
            draw_diamond(d, cx + sx * 4, cy + sy * 4, 2, fill=fg, outline=fg)
    # Center top/bottom hairline ticks
    for ty, dy in ((m1, 1), (H - 1 - m1, -1)):
        d.line([(W // 2 - 20, ty + dy * 2), (W // 2 + 20, ty + dy * 2)], fill=fg, width=1)
    # Engraved bottom caption band matching FIG. 05 // BOTANICA
    captions = {
        7: "FIG. 07 // INCENSE & BRASS",
        8: "FIG. 08 // LOWRIDER HERBARIUM",
        9: "FIG. 09 // LUNA MOTH",
        10: "FIG. 10 // HOURGLASS FLORA",
    }
    caption = captions.get(slot)
    if caption:
        font = _load_caption_font(13)
        bbox = d.textbbox((0, 0), caption, font=font)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        tx = (W - tw) // 2
        ty = 752
        d.rectangle([tx - 34, ty - 4, tx + tw + 34, ty + th + 6], fill=bg)
        d.line([(tx - 30, ty + th // 2 + 1), (tx - 10, ty + th // 2 + 1)], fill=fg, width=1)
        d.line([(tx + tw + 10, ty + th // 2 + 1), (tx + tw + 30, ty + th // 2 + 1)], fill=fg, width=1)
        d.text((tx, ty), caption, fill=fg, font=font)
    raw = im.get_flattened_data() if hasattr(im, "get_flattened_data") else im.getdata()
    return bytearray(1 if p >= 128 else 0 for p in raw)


def generate_contact_sheet(src_dir: Path, dst_path: Path, dark_mode: bool) -> None:
    """Write a labeled 5x2 side-by-side contact sheet PNG for all 10 slots."""
    bg = (22, 22, 24) if dark_mode else (234, 232, 228)
    fg = (232, 232, 236) if dark_mode else (26, 26, 28)
    muted = (150, 150, 160) if dark_mode else (90, 90, 96)
    cw, ch, pad, label_h, hdr_h = 220, 366, 14, 34, 36
    cols, rows = 5, 2
    canvas = Image.new("RGB", (cols * cw + (cols + 1) * pad, hdr_h + rows * (ch + label_h) + (rows + 1) * pad), bg)
    d = ImageDraw.Draw(canvas)
    hdr_font = _load_caption_font(15)
    lbl_font = _load_caption_font(11)
    title = "X4C STUDY OS // 10-SLOT DARK SCRATCHBOARD (NIGHT INK)" if dark_mode else "X4C STUDY OS // 10-SLOT PAPER PLATES (PAPER + RETRO)"
    d.text((pad, 10), title, fill=fg, font=hdr_font)
    for slot in range(1, 11):
        bmp_name = SLOT_META[slot][1]
        p = src_dir / bmp_name
        if not p.is_file():
            continue
        with Image.open(p) as im:
            g = im.convert("L")
            raw = g.get_flattened_data() if hasattr(g, "get_flattened_data") else g.getdata()
            ink = sum(1 for v in raw if v < 128) * 100.0 / (g.size[0] * g.size[1])
            tile = im.convert("RGB").resize((cw, ch), Image.Resampling.LANCZOS)
        r, c = divmod(slot - 1, cols)
        x = pad + c * (cw + pad)
        y = hdr_h + pad + r * (ch + label_h + pad)
        canvas.paste(tile, (x, y))
        d.rectangle([x - 1, y - 1, x + cw, y + ch], outline=muted, width=1)
        d.text((x + 2, y + ch + 4), f"{slot:02d}  {SLOT_META[slot][2]}", fill=fg, font=lbl_font)
        d.text((x + 2, y + ch + 18), f"ink {ink:.1f}%   48,000 B", fill=muted, font=lbl_font)
    dst_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(dst_path)
    print(f"Wrote contact sheet -> {dst_path} ({canvas.size[0]}x{canvas.size[1]})")


def main() -> int:
    parser = argparse.ArgumentParser(description="Convert upright 480x800 sleep screens for X4C.")
    parser.add_argument("--src-dir", type=Path, default=Path("tools/art_src"))
    parser.add_argument("--out-dir", type=Path, default=Path("tools/sim/out"))
    parser.add_argument("--sd-dir", type=Path, default=Path("dist/sd_assets/screensavers"))
    parser.add_argument("--baselines", type=Path, default=Path("tools/sim/baselines.json"))
    parser.add_argument("--slots", type=str, default="1,2,3,4,5,6,7,8,9,10", help="Comma-separated slot numbers to process")
    parser.add_argument("--invert", action="store_true", help="Output dark-background scratchboard plates (white ink on black)")
    parser.add_argument("--gild", action="store_true", help="Apply 1-bit frame/caption gilding")
    parser.add_argument("--light", action="store_true", help="Export light-mode paper plates to dist/sd_assets/screensavers/light/")
    parser.add_argument("--contact", action="store_true", help="Generate contact_dark.png and contact_light.png")
    parser.add_argument("--no-clahe", action="store_true", help="Disable tiled CLAHE local contrast")
    parser.add_argument("--clahe-blend", type=float, default=0.28, help="CLAHE blend strength (0..1)")
    parser.add_argument("--etch", type=float, default=0.22, help="Edge-aware etching strength")
    parser.add_argument("--stipple-blend", type=float, default=0.20, help="Bayer 4x4 ordered stipple blend into Atkinson")
    args = parser.parse_args()

    slot_list = [int(s.strip()) for s in args.slots.split(",") if s.strip()]
    args.out_dir.mkdir(parents=True, exist_ok=True)
    args.sd_dir.mkdir(parents=True, exist_ok=True)

    if args.contact and not (args.light or args.gild or args.invert):
        generate_contact_sheet(args.out_dir, args.out_dir / "contact_dark.png", dark_mode=True)
        generate_contact_sheet(args.out_dir / "light", args.out_dir / "contact_light.png", dark_mode=False)
        return 0

    if args.light:
        light_sd = args.sd_dir / "light"
        light_out = args.out_dir / "light"
        light_sd.mkdir(parents=True, exist_ok=True)
        light_out.mkdir(parents=True, exist_ok=True)
        print(f"Exporting Light Mode (paper ground, dark ink) sleep plates for Slots {slot_list}:")
        for slot in slot_list:
            bmp_name = SLOT_META[slot][1]
            bits = build_light_plate(slot, args.out_dir, args.src_dir)
            panel_bytes = pack_portrait_to_panel(bits)
            save_upright_bmp_from_bits(bits, PORTRAIT_W, PORTRAIT_H, light_out / bmp_name)
            (light_sd / f"slot{slot}.bin").write_bytes(panel_bytes)
            dark = dark_pct_from_panel(panel_bytes)
            sha = hashlib.sha256(panel_bytes).hexdigest()[:16]
            print(f"  Slot {slot}  light/{bmp_name:30s} {PORTRAIT_W}x{PORTRAIT_H}  ink={dark:5.2f}%  paper={100-dark:5.2f}%  sha256={sha}...")
        update_baselines(args.baselines, args.out_dir)
        if args.contact:
            generate_contact_sheet(args.out_dir, args.out_dir / "contact_dark.png", dark_mode=True)
            generate_contact_sheet(light_out, args.out_dir / "contact_light.png", dark_mode=False)
        print(f"Exported raw 48 KB light plates -> {light_sd}")
        print(f"Updated {args.baselines}")
        return 0

    mode_label = "DARK SCRATCHBOARD" if args.invert else "LIGHT PYROGRAPHY"
    print(f"Sleep Screen Summary ({mode_label}, slots={slot_list}, clahe={not args.no_clahe}, stipple={args.stipple_blend}):")
    for slot in slot_list:
        src_path = find_slot_source(args.src_dir, slot)
        gray = preprocess_plate(
            src_path,
            args.invert,
            use_clahe=not args.no_clahe,
            clahe_blend=args.clahe_blend,
            etch_strength=args.etch,
            pad_margin=24 if slot in (7, 8, 9, 10) else 18,
        )
        bits = atkinson_dither(gray, stipple_blend=args.stipple_blend)
        if args.gild:
            if slot in (7, 8, 9, 10):
                bits = add_plate_frame_and_caption(bits, slot, dark_ground=args.invert)
            elif args.invert:
                bits = gild_bits(slot, bits)
        panel_bytes = pack_portrait_to_panel(bits)
        bmp_name = SLOT_META[slot][1]
        save_upright_bmp_from_bits(bits, PORTRAIT_W, PORTRAIT_H, args.out_dir / bmp_name)
        (args.sd_dir / f"slot{slot}.bin").write_bytes(panel_bytes)
        dark = dark_pct_from_panel(panel_bytes)
        sha = hashlib.sha256(panel_bytes).hexdigest()[:16]
        print(f"  Slot {slot}  {bmp_name:30s} {PORTRAIT_W}x{PORTRAIT_H}  dark={dark:5.2f}%  white={100-dark:5.2f}%  sha256={sha}...")

    update_baselines(args.baselines, args.out_dir)
    if args.contact:
        generate_contact_sheet(args.out_dir, args.out_dir / "contact_dark.png", dark_mode=True)
        if (args.out_dir / "light").is_dir():
            generate_contact_sheet(args.out_dir / "light", args.out_dir / "contact_light.png", dark_mode=False)
    print(f"Exported raw 48 KB plates -> {args.sd_dir}")
    print(f"Updated {args.baselines}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
