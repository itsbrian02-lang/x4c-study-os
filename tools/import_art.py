#!/usr/bin/env python3
"""Pyrography / wood-burning 1-bit sleep screen pipeline for X4C Study OS.

Reads upright illustrations from tools/art_src/slot{1,3,4,6}.* and:
  1. Converts to grayscale and smart-fits to upright 480x800 (Lanczos).
  2. Applies gentle unsharp masking + S-curve / levels contrast so dark
     wood-burn lines stay crisp black and light backgrounds snap to pure white.
  3. Applies Atkinson dithering (cleaner than Floyd-Steinberg on 1-bit e-ink).
  4. Rotates and packs each 480x800 plate into X4C's 800x480 1bpp framebuffer
     format (48,000 bytes, MSB-first, bit 0 = black, bit 1 = white;
     phyX = ly, phyY = 479 - lx).
  5. Leaves Slot 2 (SLEEP_SONORAN) and Slot 5 (SLEEP_BOTANICA) bit-for-bit
     identical to the existing header in inkcards-x4c.patch.
  6. Exports upright 480x800 24-bit uncompressed preview BMPs into
     tools/sim/out/sleep_*.bmp and updates tools/sim/baselines.json.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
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
    1: ("SLEEP_SMOKE_POSTER", "sleep_01_pine_squirrel.bmp", "Pine Squirrel", True),
    2: ("SLEEP_SONORAN", "sleep_02_sonoran.bmp", "Sonoran Nights", False),
    3: ("SLEEP_DESERT_MOON", "sleep_03_smoke_dragon.bmp", "Smoke Dragon", True),
    4: ("SLEEP_MOUNTAIN_CABIN", "sleep_04_desert_owl.bmp", "Desert Owl", True),
    5: ("SLEEP_BOTANICA", "sleep_05_botanica.bmp", "Botanica", False),
    6: ("SLEEP_TOPO_MAP", "sleep_06_botanical_skull.bmp", "Botanical Skull", True),
}


def find_slot_source(src_dir: Path, slot: int) -> Path:
    for ext in SRC_EXTS:
        cand = src_dir / f"slot{slot}{ext}"
        if cand.is_file():
            return cand
    raise FileNotFoundError(f"Missing source artwork for slot {slot} in {src_dir} (expected slot{slot}.*)")


def extract_array_from_header_text(header_text: str, symbol: str) -> bytes:
    m = re.search(rf"static\s+constexpr\s+uint8_t\s+{re.escape(symbol)}\s*\[\s*\d+\s*\]\s*=\s*\{{([^}}]+)\}}", header_text)
    if not m:
        raise ValueError(f"Could not find {symbol} array in existing screensaver_art.h")
    vals = [int(tok, 16) for tok in re.findall(r"0x[0-9A-Fa-f]{2}", m.group(1))]
    if len(vals) != FB_SIZE:
        raise ValueError(f"{symbol}: expected {FB_SIZE} bytes, found {len(vals)}")
    return bytes(vals)


def extract_header_from_patch(patch_path: Path) -> str:
    text = patch_path.read_text(encoding="utf-8")
    marker = "diff --git a/src/activities/screensaver_art.h b/src/activities/screensaver_art.h"
    idx = text.find(marker)
    if idx < 0:
        raise ValueError(f"screensaver_art.h section not found in {patch_path}")
    end = text.find("\ndiff --git ", idx + len(marker))
    section = text[idx:] if end < 0 else text[idx:end]
    lines = section.split("\n")
    hunk_idx = next(i for i, l in enumerate(lines) if l.startswith("@@ "))
    body = [l[1:] for l in lines[hunk_idx + 1 :] if l.startswith("+")]
    return "\n".join(body) + "\n"


def build_scurve_lut(black_pt: int = 24, white_pt: int = 236, gamma: float = 0.92, s_strength: float = 0.35) -> list[int]:
    """Levels clip + mild smoothstep S-curve for crisp wood-burn ink on white."""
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


def preprocess_plate(img_path: Path) -> Image.Image:
    """Convert to grayscale, smart-fit/pad to upright 480x800, sharpen, S-curve."""
    with Image.open(img_path) as im:
        # Handle transparency cleanly over pure white paper.
        if im.mode in ("RGBA", "LA") or (im.mode == "P" and "transparency" in im.info):
            rgba = im.convert("RGBA")
            bg = Image.new("RGBA", rgba.size, (255, 255, 255, 255))
            gray = Image.alpha_composite(bg, rgba).convert("L")
        else:
            gray = im.convert("L")

    w, h = gray.size
    # If source is much wider than portrait (e.g. a square-ish etching), trim outer
    # faint plate margins and pad cleanly onto pure white so subjects are never cropped.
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
        return fitted.filter(ImageFilter.UnsharpMask(radius=1.0, percent=110, threshold=4))

    fitted = ImageOps.fit(gray, (PORTRAIT_W, PORTRAIT_H), method=Image.Resampling.LANCZOS, centering=(0.5, 0.5))
    sharpened = fitted.filter(ImageFilter.UnsharpMask(radius=1.2, percent=120, threshold=4))
    lut = build_scurve_lut()
    return sharpened.point(lut)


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
            err = (old - new) * 0.125  # 1/8 to each of 6 neighbors (6/8 total)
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
    """Save uncompressed 24-bit bottom-up BMP (exact 1,152,054 bytes for 480x800)."""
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


def format_header(frames: dict[int, bytes]) -> str:
    out: list[str] = [
        "// Auto-generated by tools/import_art.py — do not edit by hand.",
        "// Six 48,000-byte 1bpp sleep screens in CrossPoint's native 800x480 panel",
        "// framebuffer format (MSB-first, bit 0 = black ink, bit 1 = white paper).",
        "// Slots 1, 3, 4, 6 are upright 480x800 pyrography plates pre-rotated for",
        "// Portrait mode. Slots 2 & 5 (Sonoran Nights, Botanica) are untouched.",
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "constexpr int kSleepArtWidth = 800;",
        "constexpr int kSleepArtHeight = 480;",
        "constexpr size_t kSleepArtBytes = 48000u;",
        "constexpr int kSleepArtCount = 6;",
        "",
    ]
    for slot in (1, 2, 3, 4, 5, 6):
        sym, _, label, is_port = SLOT_META[slot]
        data = frames[slot]
        orient = "Portrait 480x800" if is_port else "Landscape 800x480"
        out.append(f"// {label} ({orient}, {len(data)} bytes)")
        out.append(f"static constexpr uint8_t {sym}[{len(data)}] = {{")
        for i in range(0, len(data), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 16])
            comma = "," if i + 16 < len(data) else ""
            out.append(f"    {chunk}{comma}")
        out.append("};")
        out.append("")

    out.append("static constexpr const uint8_t* kSleepArtFrames[kSleepArtCount] = {")
    for slot in (1, 2, 3, 4, 5, 6):
        out.append(f"    {SLOT_META[slot][0]},")
    out.append("};")
    out.append("")
    out.append("static constexpr const char* kSleepArtNames[kSleepArtCount] = {")
    for slot in (1, 2, 3, 4, 5, 6):
        out.append(f'    "{SLOT_META[slot][2]}",')
    out.append("};")
    out.append("")
    out.append("static constexpr bool kSleepArtPortrait[kSleepArtCount] = {")
    for slot in (1, 2, 3, 4, 5, 6):
        out.append(f"    {'true' if SLOT_META[slot][3] else 'false'},")
    out.append("};")
    out.append("")
    return "\n".join(out)


def update_baselines(baselines_path: Path, out_dir: Path) -> None:
    rows: dict[str, dict] = {}
    if baselines_path.is_file():
        rows = json.loads(baselines_path.read_text(encoding="utf-8"))
    # Remove superseded sleep preview keys if replaced.
    valid_sleep_names = {SLOT_META[s][1] for s in (1, 2, 3, 4, 5, 6)}
    for k in list(rows.keys()):
        if k.startswith("sleep_") and k not in valid_sleep_names:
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


def replace_header_in_patch(patch_path: Path, header_text: str) -> None:
    raw = patch_path.read_bytes()
    if b"\r" in raw:
        raise ValueError("patch contains CR bytes")
    text = raw.decode("utf-8")
    marker = "diff --git a/src/activities/screensaver_art.h b/src/activities/screensaver_art.h"
    idx = text.find(marker)
    if idx < 0:
        raise ValueError("screensaver_art.h section not found in patch")
    end = text.find("\ndiff --git ", idx + len(marker))
    tail = "" if end < 0 else text[end + 1 :]
    body_lines = ["+" + l for l in header_text.rstrip("\n").split("\n")]
    new_section = "\n".join(
        [
            marker,
            "new file mode 100644",
            "index 0000000..0000001",
            "--- /dev/null",
            "+++ b/src/activities/screensaver_art.h",
            f"@@ -0,0 +1,{len(body_lines)} @@",
            *body_lines,
            "",
        ]
    )
    updated = text[:idx] + new_section + tail
    patch_path.write_bytes(updated.encode("utf-8"))


def main() -> int:
    parser = argparse.ArgumentParser(description="Convert pyrography art plates into X4C 1-bit sleep screens.")
    parser.add_argument("--src-dir", type=Path, default=Path("tools/art_src"))
    parser.add_argument("--out-dir", type=Path, default=Path("tools/sim/out"))
    parser.add_argument("--patch", type=Path, default=Path("inkcards-x4c.patch"))
    parser.add_argument("--header-out", type=Path, default=None, help="Optional standalone header output path")
    parser.add_argument("--baselines", type=Path, default=Path("tools/sim/baselines.json"))
    args = parser.parse_args()

    existing_header = extract_header_from_patch(args.patch)
    frames: dict[int, bytes] = {
        2: extract_array_from_header_text(existing_header, "SLEEP_SONORAN"),
        5: extract_array_from_header_text(existing_header, "SLEEP_BOTANICA"),
    }
    slot2_sha_before = hashlib.sha256(frames[2]).hexdigest()
    slot5_sha_before = hashlib.sha256(frames[5]).hexdigest()

    # Remove old superseded preview BMPs for replaced slots so out/ stays clean.
    for obsolete in ("sleep_01_smoke_poster.bmp", "sleep_03_desert_moon.bmp", "sleep_04_mountain_cabin.bmp", "sleep_06_topo_map.bmp"):
        old_path = args.out_dir / obsolete
        if old_path.is_file():
            old_path.unlink()

    for slot in (1, 3, 4, 6):
        src_path = find_slot_source(args.src_dir, slot)
        gray = preprocess_plate(src_path)
        bits = atkinson_dither(gray)
        panel_bytes = pack_portrait_to_panel(bits)
        frames[slot] = panel_bytes
        bmp_path = args.out_dir / SLOT_META[slot][1]
        save_upright_bmp_from_bits(bits, PORTRAIT_W, PORTRAIT_H, bmp_path)

    # Strict bit-for-bit integrity assertion on preserved Slots 2 & 5.
    assert hashlib.sha256(frames[2]).hexdigest() == slot2_sha_before, "Slot 2 modified!"
    assert hashlib.sha256(frames[5]).hexdigest() == slot5_sha_before, "Slot 5 modified!"

    header_text = format_header(frames)
    if args.header_out:
        args.header_out.parent.mkdir(parents=True, exist_ok=True)
        args.header_out.write_text(header_text, encoding="utf-8", newline="\n")
    replace_header_in_patch(args.patch, header_text)
    update_baselines(args.baselines, args.out_dir)

    print("Sleep Screen Summary:")
    for slot in (1, 2, 3, 4, 5, 6):
        sym, bmp_name, label, is_port = SLOT_META[slot]
        dims = f"{PORTRAIT_W}x{PORTRAIT_H}" if is_port else f"{PANEL_W}x{PANEL_H}"
        dark = dark_pct_from_panel(frames[slot])
        sha = hashlib.sha256(frames[slot]).hexdigest()[:16]
        note = " [PRESERVED BIT-FOR-BIT]" if slot in (2, 5) else " [ATKINSON PYROGRAPHY]"
        print(f"  Slot {slot}  {bmp_name:30s} {dims}  dark={dark:5.2f}%  sha256={sha}...{note}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
