#!/usr/bin/env python3
"""Hybrid-orientation 1-bit e-ink sleep-screen generator for X4C Study OS.

Zero external dependencies (pure Python 3 stdlib). Generates the exact 6-slot
rotating sleep screen set in CrossPoint's native 800x480 1bpp panel framebuffer
format (MSB-first, 100 bytes/row, 48,000 bytes/screen, bit 0 = black ink,
bit 1 = white paper):

  Slot 1: SLEEP_SMOKE_POSTER   (Portrait 480x800, packed rotated for panel)
  Slot 2: SLEEP_SONORAN        (Landscape 800x480, kept verbatim as-is)
  Slot 3: SLEEP_DESERT_MOON    (Portrait 480x800, packed rotated for panel)
  Slot 4: SLEEP_MOUNTAIN_CABIN (Portrait 480x800, packed rotated for panel)
  Slot 5: SLEEP_BOTANICA       (Landscape 800x480, kept verbatim as-is)
  Slot 6: SLEEP_TOPO_MAP       (Portrait 480x800, packed rotated for panel)

Preview BMPs are exported upright in their natural orientation (480x800 for
portrait plates, 800x480 for landscape plates) to tools/sim/out/sleep_*.bmp.
"""

from __future__ import annotations

import argparse
import hashlib
import math
from pathlib import Path
import struct
import sys

PANEL_W = 800
PANEL_H = 480
PANEL_ROW_BYTES = PANEL_W // 8
FB_SIZE = PANEL_ROW_BYTES * PANEL_H  # 48,000 bytes

# 4x4 Bayer threshold matrix (0..15) for crisp e-ink ordered dithering.
BAYER4 = (
    (0, 8, 2, 10),
    (12, 4, 14, 6),
    (3, 11, 1, 9),
    (15, 7, 13, 5),
)

# Compact 5x7 font used ONLY by the preserved landscape plates (Slots 2 & 5).
FONT_5X7: dict[str, tuple[str, ...]] = {
    " ": ("00000", "00000", "00000", "00000", "00000", "00000", "00000"),
    ".": ("00000", "00000", "00000", "00000", "00000", "01100", "01100"),
    "/": ("00001", "00010", "00010", "00100", "01000", "01000", "10000"),
    "0": ("01110", "10001", "10011", "10101", "11001", "10001", "01110"),
    "1": ("00100", "01100", "00100", "00100", "00100", "00100", "01110"),
    "4": ("00010", "00110", "01010", "10010", "11111", "00010", "00010"),
    "A": ("01110", "10001", "10001", "11111", "10001", "10001", "10001"),
    "B": ("11110", "10001", "10001", "11110", "10001", "10001", "11110"),
    "C": ("01110", "10001", "10000", "10000", "10000", "10001", "01110"),
    "D": ("11100", "10010", "10001", "10001", "10001", "10010", "11100"),
    "E": ("11111", "10000", "10000", "11110", "10000", "10000", "11111"),
    "F": ("11111", "10000", "10000", "11110", "10000", "10000", "10000"),
    "G": ("01110", "10001", "10000", "10111", "10001", "10001", "01110"),
    "H": ("10001", "10001", "10001", "11111", "10001", "10001", "10001"),
    "I": ("01110", "00100", "00100", "00100", "00100", "00100", "01110"),
    "L": ("10000", "10000", "10000", "10000", "10000", "10000", "11111"),
    "M": ("10001", "11011", "10101", "10101", "10001", "10001", "10001"),
    "N": ("10001", "11001", "10101", "10011", "10001", "10001", "10001"),
    "O": ("01110", "10001", "10001", "10001", "10001", "10001", "01110"),
    "P": ("11110", "10001", "10001", "11110", "10000", "10000", "10000"),
    "R": ("11110", "10001", "10001", "11110", "10100", "10010", "10001"),
    "S": ("01111", "10000", "10000", "01110", "00001", "00001", "11110"),
    "T": ("11111", "00100", "00100", "00100", "00100", "00100", "00100"),
    "U": ("10001", "10001", "10001", "10001", "10001", "10001", "01110"),
    "X": ("10001", "10001", "01010", "00100", "01010", "10001", "10001"),
    "Y": ("10001", "10001", "01010", "00100", "00100", "00100", "00100"),
}

# Smooth vector-stroke serif/editorial alphabet (normalized 0..1 x, 0..1 y).
# Used for sharp display typography on Portrait editorial posters (no blocky pixels!).
SERIF_STROKES: dict[str, list[tuple[tuple[float, float], ...]]] = {
    "A": [((0.08, 1.0), (0.5, 0.0), (0.92, 1.0)), ((0.24, 0.64), (0.76, 0.64)), ((0.0, 1.0), (0.2, 1.0)), ((0.8, 1.0), (1.0, 1.0))],
    "B": [((0.14, 0.0), (0.14, 1.0)), ((0.04, 0.0), (0.62, 0.0), (0.86, 0.14), (0.86, 0.34), (0.62, 0.48), (0.14, 0.48)),
          ((0.62, 0.48), (0.9, 0.62), (0.9, 0.86), (0.64, 1.0), (0.04, 1.0))],
    "C": [((0.9, 0.18), (0.68, 0.0), (0.34, 0.0), (0.1, 0.22), (0.1, 0.78), (0.34, 1.0), (0.68, 1.0), (0.9, 0.82))],
    "D": [((0.14, 0.0), (0.14, 1.0)), ((0.04, 0.0), (0.56, 0.0), (0.88, 0.24), (0.88, 0.76), (0.56, 1.0), (0.04, 1.0))],
    "E": [((0.16, 0.0), (0.16, 1.0)), ((0.06, 0.0), (0.86, 0.0), (0.86, 0.1)), ((0.16, 0.48), (0.72, 0.48)), ((0.06, 1.0), (0.88, 1.0), (0.88, 0.9))],
    "F": [((0.16, 0.0), (0.16, 1.0)), ((0.06, 0.0), (0.86, 0.0), (0.86, 0.1)), ((0.16, 0.48), (0.7, 0.48)), ((0.06, 1.0), (0.3, 1.0))],
    "G": [((0.9, 0.18), (0.68, 0.0), (0.34, 0.0), (0.1, 0.24), (0.1, 0.76), (0.34, 1.0), (0.7, 1.0), (0.9, 0.8), (0.9, 0.54), (0.56, 0.54))],
    "H": [((0.14, 0.0), (0.14, 1.0)), ((0.86, 0.0), (0.86, 1.0)), ((0.14, 0.5), (0.86, 0.5)),
          ((0.04, 0.0), (0.26, 0.0)), ((0.74, 0.0), (0.96, 0.0)), ((0.04, 1.0), (0.26, 1.0)), ((0.74, 1.0), (0.96, 1.0))],
    "I": [((0.5, 0.0), (0.5, 1.0)), ((0.26, 0.0), (0.74, 0.0)), ((0.26, 1.0), (0.74, 1.0))],
    "K": [((0.16, 0.0), (0.16, 1.0)), ((0.86, 0.0), (0.16, 0.54), (0.9, 1.0)), ((0.06, 0.0), (0.28, 0.0)), ((0.06, 1.0), (0.28, 1.0))],
    "L": [((0.18, 0.0), (0.18, 1.0)), ((0.08, 0.0), (0.32, 0.0)), ((0.08, 1.0), (0.9, 1.0), (0.9, 0.88))],
    "M": [((0.08, 1.0), (0.12, 0.0), (0.5, 0.74), (0.88, 0.0), (0.92, 1.0)), ((0.0, 1.0), (0.2, 1.0)), ((0.8, 1.0), (1.0, 1.0))],
    "N": [((0.14, 1.0), (0.14, 0.0), (0.86, 1.0), (0.86, 0.0)), ((0.04, 0.0), (0.22, 0.0)), ((0.76, 0.0), (0.96, 0.0)), ((0.04, 1.0), (0.24, 1.0))],
    "O": [((0.5, 0.0), (0.8, 0.12), (0.92, 0.5), (0.8, 0.88), (0.5, 1.0), (0.2, 0.88), (0.08, 0.5), (0.2, 0.12), (0.5, 0.0))],
    "P": [((0.16, 0.0), (0.16, 1.0)), ((0.06, 0.0), (0.64, 0.0), (0.88, 0.14), (0.88, 0.4), (0.64, 0.54), (0.16, 0.54)), ((0.06, 1.0), (0.3, 1.0))],
    "Q": [((0.5, 0.0), (0.8, 0.12), (0.92, 0.5), (0.8, 0.88), (0.5, 1.0), (0.2, 0.88), (0.08, 0.5), (0.2, 0.12), (0.5, 0.0)), ((0.58, 0.72), (0.94, 1.04))],
    "R": [((0.16, 0.0), (0.16, 1.0)), ((0.06, 0.0), (0.64, 0.0), (0.88, 0.14), (0.88, 0.38), (0.64, 0.52), (0.16, 0.52)),
          ((0.52, 0.52), (0.9, 1.0)), ((0.06, 1.0), (0.3, 1.0))],
    "S": [((0.86, 0.16), (0.66, 0.0), (0.32, 0.0), (0.12, 0.18), (0.16, 0.38), (0.5, 0.5), (0.86, 0.64), (0.88, 0.84), (0.66, 1.0), (0.3, 1.0), (0.1, 0.82))],
    "T": [((0.5, 0.0), (0.5, 1.0)), ((0.06, 0.0), (0.94, 0.0)), ((0.06, 0.0), (0.06, 0.1)), ((0.94, 0.0), (0.94, 0.1)), ((0.32, 1.0), (0.68, 1.0))],
    "U": [((0.14, 0.0), (0.14, 0.72), (0.34, 1.0), (0.66, 1.0), (0.86, 0.72), (0.86, 0.0)), ((0.04, 0.0), (0.26, 0.0)), ((0.74, 0.0), (0.96, 0.0))],
    "V": [((0.08, 0.0), (0.5, 1.0), (0.92, 0.0)), ((0.0, 0.0), (0.22, 0.0)), ((0.78, 0.0), (1.0, 0.0))],
    "W": [((0.04, 0.0), (0.24, 1.0), (0.5, 0.32), (0.76, 1.0), (0.96, 0.0))],
    "X": [((0.1, 0.0), (0.9, 1.0)), ((0.9, 0.0), (0.1, 1.0)), ((0.0, 0.0), (0.24, 0.0)), ((0.76, 0.0), (1.0, 0.0)), ((0.0, 1.0), (0.24, 1.0)), ((0.76, 1.0), (1.0, 1.0))],
    "Y": [((0.08, 0.0), (0.5, 0.52), (0.92, 0.0)), ((0.5, 0.52), (0.5, 1.0)), ((0.32, 1.0), (0.68, 1.0))],
    "0": [((0.5, 0.0), (0.82, 0.16), (0.88, 0.5), (0.82, 0.84), (0.5, 1.0), (0.18, 0.84), (0.12, 0.5), (0.18, 0.16), (0.5, 0.0))],
    "1": [((0.3, 0.18), (0.54, 0.0), (0.54, 1.0)), ((0.28, 1.0), (0.8, 1.0))],
    "2": [((0.16, 0.2), (0.4, 0.0), (0.72, 0.0), (0.86, 0.22), (0.72, 0.48), (0.14, 1.0), (0.88, 1.0))],
    "3": [((0.16, 0.14), (0.46, 0.0), (0.78, 0.14), (0.78, 0.36), (0.46, 0.48), (0.82, 0.62), (0.82, 0.86), (0.5, 1.0), (0.14, 0.88))],
    "4": [((0.72, 1.0), (0.72, 0.0), (0.1, 0.68), (0.92, 0.68))],
    "6": [((0.78, 0.08), (0.42, 0.0), (0.16, 0.28), (0.16, 0.82), (0.48, 1.0), (0.82, 0.84), (0.82, 0.56), (0.48, 0.46), (0.16, 0.62))],
    "7": [((0.12, 0.0), (0.88, 0.0), (0.38, 1.0))],
    "8": [((0.5, 0.0), (0.8, 0.12), (0.8, 0.38), (0.5, 0.48), (0.2, 0.38), (0.2, 0.12), (0.5, 0.0)),
          ((0.5, 0.48), (0.84, 0.62), (0.84, 0.86), (0.5, 1.0), (0.16, 0.86), (0.16, 0.62), (0.5, 0.48))],
    "9": [((0.22, 0.92), (0.58, 1.0), (0.84, 0.72), (0.84, 0.18), (0.52, 0.0), (0.18, 0.16), (0.18, 0.44), (0.52, 0.54), (0.84, 0.38))],
    "-": [((0.16, 0.5), (0.84, 0.5))],
    "/": [((0.2, 1.0), (0.8, 0.0))],
    ".": [((0.46, 0.92), (0.54, 0.92), (0.54, 1.0), (0.46, 1.0))],
    ",": [((0.52, 0.88), (0.44, 1.08))],
    " ": [],
}


def hash2d(x: int, y: int, seed: int = 1337) -> float:
    n = (x * 374761393 + y * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    n = n ^ (n >> 16)
    return n / 4294967295.0


class Canvas:
    """1bpp monochrome canvas (bit 1 = white paper, bit 0 = black ink)."""

    def __init__(self, width: int, height: int, bg_black: bool = False) -> None:
        self.width = width
        self.height = height
        self.row_bytes = width // 8
        size = self.row_bytes * height
        self.buf = bytearray(b"\x00" * size if bg_black else b"\xFF" * size)

    def set_px(self, x: float, y: float, black: bool = True) -> None:
        ix = int(round(x))
        iy = int(round(y))
        if 0 <= ix < self.width and 0 <= iy < self.height:
            idx = iy * self.row_bytes + (ix >> 3)
            mask = 0x80 >> (ix & 7)
            if black:
                self.buf[idx] &= ~mask
            else:
                self.buf[idx] |= mask

    def is_black(self, x: int, y: int) -> bool:
        if 0 <= x < self.width and 0 <= y < self.height:
            return (self.buf[y * self.row_bytes + (x >> 3)] & (0x80 >> (x & 7))) == 0
        return False

    def dither_px(self, x: int, y: int, darkness: float) -> None:
        if darkness <= 0.0:
            return
        if darkness >= 1.0 or (darkness * 16.0) > BAYER4[y & 3][x & 3]:
            self.set_px(x, y, True)

    def line(self, x0: float, y0: float, x1: float, y1: float, black: bool = True, width: int = 1) -> None:
        ix0, iy0, ix1, iy1 = int(round(x0)), int(round(y0)), int(round(x1)), int(round(y1))
        dx = abs(ix1 - ix0)
        dy = abs(iy1 - iy0)
        sx = 1 if ix0 < ix1 else -1
        sy = 1 if iy0 < iy1 else -1
        err = dx - dy
        r = (width - 1) // 2
        while True:
            if width <= 1:
                self.set_px(ix0, iy0, black)
            else:
                for oy in range(-r, r + 1):
                    for ox in range(-r, r + 1):
                        if ox * ox + oy * oy <= r * r + r:
                            self.set_px(ix0 + ox, iy0 + oy, black)
            if ix0 == ix1 and iy0 == iy1:
                break
            e2 = 2 * err
            if e2 > -dy:
                err -= dy
                ix0 += sx
            if e2 < dx:
                err += dx
                iy0 += sy

    def rect(self, x: int, y: int, w: int, h: int, black: bool = True, width: int = 1) -> None:
        for t in range(width):
            self.line(x + t, y + t, x + w - 1 - t, y + t, black)
            self.line(x + t, y + h - 1 - t, x + w - 1 - t, y + h - 1 - t, black)
            self.line(x + t, y + t, x + t, y + h - 1 - t, black)
            self.line(x + w - 1 - t, y + t, x + w - 1 - t, y + h - 1 - t, black)

    def fill_rect(self, x: int, y: int, w: int, h: int, black: bool = True) -> None:
        x0, x1 = max(0, x), min(self.width, x + w)
        y0, y1 = max(0, y), min(self.height, y + h)
        for py in range(y0, y1):
            for px in range(x0, x1):
                self.set_px(px, py, black)

    def circle(self, cx: float, cy: float, r: float, black: bool = True, width: int = 1, dashed: int = 0) -> None:
        steps = max(48, int(2 * math.pi * r * 1.4))
        for i in range(steps):
            if dashed and (i // dashed) % 2 == 1:
                continue
            a = 2.0 * math.pi * i / steps
            px = cx + r * math.cos(a)
            py = cy + r * math.sin(a)
            if width <= 1:
                self.set_px(px, py, black)
            else:
                rr = width // 2
                for oy in range(-rr, rr + 1):
                    for ox in range(-rr, rr + 1):
                        if ox * ox + oy * oy <= rr * rr + 1:
                            self.set_px(px + ox, py + oy, black)

    def fill_circle(self, cx: float, cy: float, r: float, black: bool = True) -> None:
        r2 = r * r
        for py in range(max(0, int(cy - r) - 1), min(self.height, int(cy + r) + 2)):
            dy = py - cy
            for px in range(max(0, int(cx - r) - 1), min(self.width, int(cx + r) + 2)):
                dx = px - cx
                if dx * dx + dy * dy <= r2:
                    self.set_px(px, py, black)

    def fill_polygon(self, pts: list[tuple[float, float]], black: bool = True) -> None:
        if len(pts) < 3:
            return
        min_y = max(0, int(min(p[1] for p in pts)))
        max_y = min(self.height - 1, int(max(p[1] for p in pts)))
        n = len(pts)
        for py in range(min_y, max_y + 1):
            xs: list[float] = []
            for i in range(n):
                x1, y1 = pts[i]
                x2, y2 = pts[(i + 1) % n]
                if (y1 <= py < y2) or (y2 <= py < y1):
                    t = (py - y1) / (y2 - y1)
                    xs.append(x1 + t * (x2 - x1))
            xs.sort()
            for i in range(0, len(xs) - 1, 2):
                x0 = max(0, int(round(xs[i])))
                x1 = min(self.width - 1, int(round(xs[i + 1])))
                for px in range(x0, x1 + 1):
                    self.set_px(px, py, black)

    def polyline(self, pts: list[tuple[float, float]], black: bool = True, width: int = 1) -> None:
        for i in range(len(pts) - 1):
            self.line(pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], black, width)

    def bezier(self, p0, p1, p2, p3, black: bool = True, width: int = 2, steps: int = 80) -> None:
        pts = []
        for i in range(steps + 1):
            t = i / steps
            u = 1.0 - t
            x = u**3 * p0[0] + 3 * u**2 * t * p1[0] + 3 * u * t**2 * p2[0] + t**3 * p3[0]
            y = u**3 * p0[1] + 3 * u**2 * t * p1[1] + 3 * u * t**2 * p2[1] + t**3 * p3[1]
            pts.append((x, y))
        self.polyline(pts, black, width)

    def draw_text(self, x: int, y: int, text: str, scale: int = 2, black: bool = True, spacing: int = 1) -> None:
        cx = x
        for ch in text:
            glyph = FONT_5X7.get(ch) or FONT_5X7.get(ch.upper()) or FONT_5X7[" "]
            for ry, row in enumerate(glyph):
                for rx, bit in enumerate(row):
                    if bit == "1":
                        self.fill_rect(cx + rx * scale, y + ry * scale, scale, scale, black)
            cx += (5 + spacing) * scale

    def text_width(self, text: str, scale: int = 2, spacing: int = 1) -> int:
        if not text:
            return 0
        return len(text) * (5 + spacing) * scale - spacing * scale

    def draw_text_centered(self, y: int, text: str, scale: int = 2, black: bool = True, spacing: int = 1) -> None:
        w = self.text_width(text, scale, spacing)
        self.draw_text((self.width - w) // 2, y, text, scale, black, spacing)

    def draw_serif_text_centered(self, y: int, text: str, cap_h: int, char_w: int, tracking: int, stroke: int = 2, black: bool = True) -> None:
        total_w = len(text) * char_w + max(0, len(text) - 1) * tracking
        cx = (self.width - total_w) // 2
        for ch in text:
            strokes = SERIF_STROKES.get(ch.upper(), [])
            for path in strokes:
                pts = [(cx + px * char_w, y + py * cap_h) for px, py in path]
                self.polyline(pts, black=black, width=stroke)
            cx += char_w + tracking

    def dark_ratio(self) -> float:
        white_bits = sum(bin(b).count("1") for b in self.buf)
        total = self.width * self.height
        return ((total - white_bits) * 100.0) / total

    def to_panel_bytes(self, is_portrait: bool) -> bytes:
        """Pack directly into X4C's physical 800x480 framebuffer (48,000 bytes).

        Matches CrossPoint GfxRenderer::rotateCoordinates(Portrait):
          phyX = logicalY, phyY = 479 - logicalX.
        """
        if not is_portrait:
            if self.width != PANEL_W or self.height != PANEL_H:
                raise ValueError("Landscape canvas must be 800x480")
            return bytes(self.buf)

        if self.width != PANEL_H or self.height != PANEL_W:
            raise ValueError("Portrait canvas must be 480x800")
        out = bytearray(b"\xFF" * FB_SIZE)
        for ly in range(self.height):
            for lx in range(self.width):
                if self.is_black(lx, ly):
                    phy_x = ly
                    phy_y = PANEL_H - 1 - lx
                    out[phy_y * PANEL_ROW_BYTES + (phy_x >> 3)] &= ~(0x80 >> (phy_x & 7))
        return bytes(out)

    def save_bmp(self, path: Path) -> None:
        """Save upright uncompressed 24-bit BMP matching this canvas's dimensions."""
        w, h = self.width, self.height
        row_stride = (w * 3 + 3) & ~3
        payload = bytearray(row_stride * h)
        for y in range(h - 1, -1, -1):
            dst = (h - 1 - y) * row_stride
            row_off = y * self.row_bytes
            for bx in range(self.row_bytes):
                byte = self.buf[row_off + bx]
                for bit in range(7, -1, -1):
                    v = 255 if ((byte >> bit) & 1) else 0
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


# ---------------------------------------------------------------------------
# Preserved Horizontal 800x480 Plates (Slots 2 & 5 — kept 100% unchanged!)
# ---------------------------------------------------------------------------

def draw_leaf_blade(c: Canvas, bx: float, by: float, angle: float, length: float, max_w: float) -> None:
    dx, dy = math.cos(angle), math.sin(angle)
    nx, ny = -dy, dx
    left_pts: list[tuple[float, float]] = []
    right_pts: list[tuple[float, float]] = []
    segs = 26
    for i in range(segs + 1):
        t = i / segs
        profile = math.sin(math.pi * (t ** 0.72)) * (1.0 - 0.16 * t)
        serr = 1.0 + (0.22 if (i % 2 == 1 and 2 <= i <= segs - 2) else -0.05)
        w = max_w * profile * serr
        px = bx + dx * (length * t)
        py = by + dy * (length * t)
        left_pts.append((px + nx * w, py + ny * w))
        right_pts.append((px - nx * w, py - ny * w))
    poly = left_pts + list(reversed(right_pts))
    c.fill_polygon(poly, black=True)
    c.line(bx + dx * 6, by + dy * 6, bx + dx * (length * 0.94), by + dy * (length * 0.94), black=False, width=2)
    for i in range(3, segs - 2, 3):
        t = i / segs
        px = bx + dx * (length * t)
        py = by + dy * (length * t)
        w = max_w * math.sin(math.pi * (t ** 0.72)) * 0.72
        c.line(px, py, px + dx * 12 + nx * w, py + dy * 12 + ny * w, black=False, width=1)
        c.line(px, py, px + dx * 12 - nx * w, py + dy * 12 - ny * w, black=False, width=1)
    c.polyline(poly + [poly[0]], black=True, width=1)


def draw_corner_flourish(c: Canvas, ox: int, oy: int, sx: int, sy: int) -> None:
    c.line(ox, oy, ox + sx * 68, oy, True, 2)
    c.line(ox, oy, ox, oy + sy * 68, True, 2)
    c.line(ox + sx * 12, oy + sy * 12, ox + sx * 48, oy + sy * 12, True, 1)
    c.line(ox + sx * 12, oy + sy * 12, ox + sx * 12, oy + sy * 48, True, 1)
    c.fill_circle(ox + sx * 16, oy + sy * 16, 4, True)
    c.circle(ox + sx * 30, oy + sy * 30, 8, True, 1)
    c.line(ox + sx * 22, oy + sy * 22, ox + sx * 52, oy + sy * 52, True, 1)
    c.fill_circle(ox + sx * 52, oy + sy * 52, 2.5, True)


def draw_saguaro(c: Canvas, bx: int, by: int, h: int, w: int) -> None:
    c.fill_rect(bx - w // 2, by - h, w, h, True)
    c.fill_circle(bx, by - h, w // 2, True)
    arm_w = max(8, int(w * 0.72))
    ly = by - int(h * 0.56)
    lw = int(h * 0.24)
    lh = int(h * 0.28)
    c.fill_rect(bx - lw, ly, lw, arm_w, True)
    c.fill_rect(bx - lw, ly - lh, arm_w, lh + arm_w, True)
    c.fill_circle(bx - lw + arm_w // 2, ly - lh, arm_w // 2, True)
    ry = by - int(h * 0.44)
    rw = int(h * 0.22)
    rh = int(h * 0.25)
    c.fill_rect(bx, ry, rw, arm_w, True)
    c.fill_rect(bx + rw - arm_w, ry - rh, arm_w, rh + arm_w, True)
    c.fill_circle(bx + rw - arm_w // 2, ry - rh, arm_w // 2, True)
    c.line(bx - 3, by - h + 8, bx - 3, by - 4, False, 1)
    c.line(bx + 3, by - h + 12, bx + 3, by - 4, False, 1)


def render_sonoran() -> Canvas:
    """Slot 2 — Horizontal 800x480 (kept unchanged)."""
    c = Canvas(800, 480, bg_black=False)
    for y in range(280):
        t = (1.0 - y / 280.0) * 0.28
        for x in range(800):
            c.dither_px(x, y, t)
    for cx0, cy0, cw in ((95, 92, 165), (560, 74, 185), (140, 152, 120), (590, 148, 130)):
        c.line(cx0, cy0, cx0 + cw, cy0, True, 2)
        c.line(cx0 + 18, cy0 + 8, cx0 + cw - 24, cy0 + 8, True, 2)
        c.bezier((cx0 + 10, cy0), (cx0 + cw * 0.3, cy0 - 18), (cx0 + cw * 0.7, cy0 - 14), (cx0 + cw - 12, cy0), True, 2)
    sx, sy, sr = 400, 268, 138
    c.fill_circle(sx, sy, sr, True)
    for stripe_y, thickness in ((218, 4), (234, 6), (254, 9), (278, 12), (306, 15), (338, 18)):
        c.fill_rect(sx - sr - 4, stripe_y, sr * 2 + 8, thickness, False)
    far_ridge = [
        (0, 316), (60, 286), (130, 304), (210, 262), (288, 292),
        (360, 274), (445, 298), (528, 254), (620, 288), (710, 266), (800, 302),
        (800, 480), (0, 480),
    ]
    c.fill_polygon(far_ridge, black=False)
    for i in range(len(far_ridge) - 3):
        c.line(far_ridge[i][0], far_ridge[i][1], far_ridge[i + 1][0], far_ridge[i + 1][1], True, 2)
    mid_ridge = [
        (0, 348), (90, 326), (175, 340), (265, 318), (345, 342),
        (465, 328), (575, 348), (690, 322), (800, 344), (800, 480), (0, 480),
    ]
    c.fill_polygon(mid_ridge, black=True)
    for y in range(350, 480, 9):
        for x in range(800):
            if (x + y * 7) % 19 > 6:
                c.set_px(x, y, False)
    c.fill_rect(0, 424, 800, 56, True)
    draw_saguaro(c, 132, 434, 212, 24)
    draw_saguaro(c, 672, 434, 232, 26)
    draw_saguaro(c, 268, 432, 118, 16)
    draw_saguaro(c, 558, 432, 102, 14)
    c.rect(14, 14, 772, 452, True, 3)
    c.draw_text_centered(442, "SONORAN NIGHTS  //  TUCSON  //  X4C", scale=2, black=False, spacing=2)
    return c


def render_botanica() -> Canvas:
    """Slot 5 — Horizontal 800x480 (kept unchanged)."""
    c = Canvas(800, 480, bg_black=False)
    cx, cy = 400.0, 240.0
    c.rect(14, 14, 772, 452, True, 3)
    c.rect(24, 24, 752, 432, True, 1)
    draw_corner_flourish(c, 34, 34, 1, 1)
    draw_corner_flourish(c, 765, 34, -1, 1)
    draw_corner_flourish(c, 34, 445, 1, -1)
    draw_corner_flourish(c, 765, 445, -1, -1)
    for i in range(72):
        ang = 2.0 * math.pi * i / 72.0
        r0 = 138 if i % 2 == 0 else 152
        r1 = 212 if i % 3 == 0 else 198
        c.line(cx + r0 * math.cos(ang), cy + r0 * math.sin(ang),
               cx + r1 * math.cos(ang), cy + r1 * math.sin(ang), True, 1)
    for py in range(36, 444, 2):
        for px in range(36, 764, 2):
            d = math.hypot(px - cx, py - cy)
            if 185 < d < 228 and hash2d(px, py, 11) > 0.72:
                c.set_px(px, py, True)
    c.fill_circle(cx, cy, 178, False)
    c.circle(cx, cy, 178, True, 3)
    c.circle(cx, cy, 168, True, 1)
    c.circle(cx, cy, 158, True, 2, dashed=4)
    c.circle(cx, cy, 132, True, 1)
    for i in range(16):
        ang = 2.0 * math.pi * i / 16.0
        px = cx + 145 * math.cos(ang)
        py = cy + 145 * math.sin(ang)
        c.fill_circle(px, py, 4.5, True)
        c.fill_circle(px, py, 1.8, False)
    stem_x, stem_y = cx, cy + 78
    c.line(stem_x, stem_y - 6, stem_x, stem_y + 72, True, 5)
    blades = (
        (-math.pi / 2.0, 178, 22),
        (-math.pi / 2.0 - 0.56, 148, 19),
        (-math.pi / 2.0 + 0.56, 148, 19),
        (-math.pi / 2.0 - 1.12, 112, 15),
        (-math.pi / 2.0 + 1.12, 112, 15),
        (-math.pi / 2.0 - 1.66, 70, 11),
        (-math.pi / 2.0 + 1.66, 70, 11),
    )
    for ang, length, w in blades:
        draw_leaf_blade(c, stem_x, stem_y, ang, length, w)
    c.fill_circle(stem_x, stem_y, 7, True)
    c.fill_circle(stem_x, stem_y, 2.5, False)
    c.draw_text(52, 228, "FIG. 01", scale=2, black=True)
    c.draw_text(652, 228, "X4C ED.", scale=2, black=True)
    cap = "BOTANICA  //  STUDY MODE SLEEP"
    cw = c.text_width(cap, 2) + 28
    c.fill_rect((800 - cw) // 2, 426, cw, 28, False)
    c.rect((800 - cw) // 2, 426, cw, 28, True, 1)
    c.draw_text_centered(434, cap, scale=2, black=True)
    return c


# ---------------------------------------------------------------------------
# New Upright Portrait 480x800 Editorial Plates (Slots 1, 3, 4, 6)
# ---------------------------------------------------------------------------

def render_smoke_poster() -> Canvas:
    """Slot 1 — Portrait 480x800 editorial matchbook/poster with fine curling smoke."""
    c = Canvas(480, 800, bg_black=False)
    # Matchbook double-line editorial border with inner corner ornaments
    c.rect(18, 18, 444, 764, True, 4)
    c.rect(30, 30, 420, 740, True, 1)
    for ox, oy, sx, sy in ((38, 38, 1, 1), (441, 38, -1, 1), (38, 761, 1, -1), (441, 761, -1, -1)):
        c.line(ox, oy, ox + sx * 28, oy, True, 2)
        c.line(ox, oy, ox, oy + sy * 28, True, 2)
        c.fill_circle(ox + sx * 10, oy + sy * 10, 3, True)

    # Top matchbook band (rich black ink header for balanced 20-35% density)
    c.fill_rect(38, 46, 404, 86, True)
    c.rect(44, 52, 392, 74, False, 1)
    c.draw_serif_text_centered(69, "AFTER HOURS", cap_h=38, char_w=21, tracking=7, stroke=3, black=False)

    # Subtle vertical matchbook side rules
    c.draw_serif_text_centered(154, "X4C STUDY OS", cap_h=16, char_w=10, tracking=6, stroke=1, black=True)
    c.line(86, 182, 394, 182, True, 1)

    # Fine vertical curling smoke plume rising smoothly up the center
    cx = 240.0
    for phase, amp, width, y_end in (
        (0.0, 52.0, 3, 212),
        (0.55, 38.0, 2, 232),
        (1.15, 28.0, 1, 250),
        (-0.45, 44.0, 2, 224),
        (-1.05, 22.0, 1, 266),
    ):
        pts = []
        for y in range(558, y_end, -3):
            t = (558 - y) / float(558 - y_end)
            env = math.sin(math.pi * t * 0.92) * (0.45 + 0.8 * t)
            x = cx + math.sin(t * 7.8 + phase) * amp * env + math.cos(t * 3.4 - phase) * (10.0 * env)
            pts.append((x, float(y)))
        c.polyline(pts, black=True, width=width)

    # Delicate stipple halo framing the smoke
    for py in range(210, 540, 3):
        for px in range(110, 370, 3):
            d = abs(px - cx)
            if 55 < d < 120 and hash2d(px, py, 71) > 0.78:
                c.set_px(px, py, True)

    # Minimalist matchstick / incense base
    c.fill_rect(226, 558, 28, 14, True)
    c.fill_rect(180, 572, 120, 10, True)
    c.line(130, 586, 350, 586, True, 2)
    c.fill_rect(236, 546, 8, 12, True)
    c.fill_circle(240, 544, 6, False)
    c.circle(240, 544, 6, True, 1)

    # Crisp editorial lower panel (black block + crisp serif lettering)
    c.line(66, 616, 414, 616, True, 2)
    c.draw_serif_text_centered(632, "STAY HIGH", cap_h=30, char_w=20, tracking=8, stroke=3, black=True)
    c.draw_serif_text_centered(676, "STAY SHARP", cap_h=30, char_w=20, tracking=8, stroke=3, black=True)
    c.fill_rect(38, 720, 404, 34, True)
    c.draw_serif_text_centered(729, "NO. 01  /  TUCSON", cap_h=15, char_w=10, tracking=5, stroke=1, black=False)
    return c


def render_desert_moon() -> Canvas:
    """Slot 3 — Portrait 480x800 vertical woodcut: crescent moon over hatched ridge."""
    c = Canvas(480, 800, bg_black=False)
    # Softly dark indigo-style woodcut sky gradient with horizontal lines
    for y in range(28, 520):
        t = (1.0 - (y - 28) / 492.0) * 0.44 + 0.04
        if y % 3 == 0:
            t += 0.08
        for x in range(28, 452):
            c.dither_px(x, y, t)

    # Crisp stars punched out of the upper sky
    for i in range(95):
        sx = int(hash2d(i, 3, 211) * 400) + 40
        sy = int(hash2d(i, 4, 211) * 320) + 48
        if math.hypot(sx - 240, sy - 235) < 110:
            continue
        c.fill_circle(sx, sy, 2.0 if i % 9 == 0 else 1.2, False)
        if i % 19 == 0:
            c.line(sx - 6, sy, sx + 6, sy, False, 1)
            c.line(sx, sy - 6, sx, sy + 6, False, 1)

    # Large bold crescent moon carved cleanly against the sky dither
    mx, my = 240, 235
    c.fill_circle(mx, my, 92, False)
    c.circle(mx, my, 92, True, 2)
    for yy in range(my - 98, my + 62):
        t = (1.0 - (yy - 28) / 492.0) * 0.44 + 0.04
        if yy % 3 == 0:
            t += 0.08
        for xx in range(mx - 46, mx + 118):
            if math.hypot(xx - (mx + 34), yy - (my - 20)) < 76:
                c.set_px(xx, yy, (t * 16.0) > BAYER4[yy & 3][xx & 3])
    c.circle(mx + 34, my - 20, 76, True, 1)

    # Jagged far desert ridge (white peak silhouettes with crisp ink outlines)
    far = [(0, 488), (58, 422), (112, 452), (178, 378), (236, 434), (308, 356), (374, 428), (432, 392), (480, 444), (480, 800), (0, 800)]
    c.fill_polygon(far, black=False)
    for i in range(len(far) - 3):
        c.line(far[i][0], far[i][1], far[i + 1][0], far[i + 1][1], True, 3)

    # Diagonal woodcut hatching on far ridge shadow faces
    for px in range(0, 480, 4):
        for py in range(360, 560):
            # Simple ridge face fill: hatch right-sloping flanks
            if (178 < px < 236 and py > 378 + (px - 178) * 0.96) or (308 < px < 374 and py > 356 + (px - 308) * 1.09) or (58 < px < 112 and py > 422 + (px - 58) * 0.55):
                if (px + py) % 6 == 0:
                    c.set_px(px, py, True)

    # Bold mid ridge & foreground mesa (lighter diagonal engraving for 25-33% density)
    mid = [(0, 564), (72, 504), (156, 542), (242, 486), (328, 536), (406, 496), (480, 548), (480, 800), (0, 800)]
    c.fill_polygon(mid, black=True)
    for k in range(-200, 900, 6):
        c.line(k, 504, k + 260, 764, False, 1)

    # Clean black footer band + caption
    c.fill_rect(28, 704, 424, 68, True)
    c.line(44, 712, 436, 712, False, 1)
    c.draw_serif_text_centered(726, "DESERT MOON", cap_h=24, char_w=16, tracking=6, stroke=2, black=False)

    # Outer double woodcut border
    c.rect(16, 16, 448, 768, True, 4)
    c.rect(26, 26, 428, 748, True, 2)
    return c


def draw_pine_tree(c: Canvas, bx: int, by: int, h: int, half_w: int) -> None:
    c.fill_rect(bx - 3, by - 14, 6, 16, True)
    tiers = 5
    for i in range(tiers):
        t0 = i / tiers
        t1 = (i + 1.15) / tiers
        y_top = by - h + t0 * (h * 0.78)
        y_bot = by - h + min(1.0, t1) * (h * 0.88)
        w = half_w * (0.36 + 0.64 * (i / (tiers - 1)))
        c.fill_polygon([(bx, y_top), (bx - w, y_bot), (bx + w, y_bot)], black=True)


def render_mountain_cabin() -> Canvas:
    """Slot 4 — Portrait 480x800 pine trees, rolling ridges & stippled fog bands."""
    c = Canvas(480, 800, bg_black=False)
    # Soft pale sky with subtle top engraving lines
    for y in range(36, 260, 6):
        c.line(32, y, 448, y, True, 1)
    # Clear calm disk behind the mountain peak
    c.fill_circle(240, 210, 82, False)
    c.circle(240, 210, 82, True, 2)

    # Distant rolling ridge
    r1 = [(0, 360), (95, 286), (192, 326), (298, 258), (392, 314), (480, 284), (480, 800), (0, 800)]
    c.fill_polygon(r1, black=False)
    for i in range(len(r1) - 3):
        c.line(r1[i][0], r1[i][1], r1[i + 1][0], r1[i + 1][1], True, 2)
    # Horizontal stippled fog lines drifting across the valley
    for y in range(330, 560, 5):
        density = 0.25 + 0.22 * math.sin((y - 330) * 0.045)
        for x in range(28, 452, 2):
            if hash2d(x, y, 404) < density:
                c.set_px(x, y, True)

    # Mid-ground silhouette ridge with tiny cabin nestled on shoulder
    r2 = [(0, 520), (88, 474), (190, 502), (286, 466), (382, 498), (480, 478), (480, 800), (0, 800)]
    c.fill_polygon(r2, black=True)
    # Tiny woodcut cabin with glowing white window & rising chimney wisp
    cx, cy = 282, 468
    c.fill_polygon([(cx - 26, cy), (cx, cy - 22), (cx + 26, cy)], black=True)
    c.fill_rect(cx - 20, cy, 40, 26, True)
    c.fill_rect(cx - 6, cy + 7, 12, 11, False)  # lit window
    c.fill_rect(cx + 10, cy - 20, 6, 14, True)  # chimney
    c.bezier((cx + 13, cy - 22), (cx + 24, cy - 48), (cx + 4, cy - 72), (cx + 18, cy - 102), True, 2)

    # Layered horizontal white fog bands behind foreground pines
    for fy, fh in ((548, 26), (588, 22), (626, 16), (658, 12)):
        c.fill_rect(26, fy, 428, fh, False)
        for x in range(28, 452, 3):
            if hash2d(x, fy, 88) > 0.42:
                c.set_px(x, fy + fh // 2, True)

    # Foreground pine tree silhouettes drawn cleanly in front of the mist
    for bx, h, hw in ((58, 222, 42), (114, 178, 34), (168, 130, 26), (350, 152, 30), (406, 232, 44), (446, 184, 34)):
        draw_pine_tree(c, bx, 728, h, hw)
    c.fill_rect(0, 718, 480, 82, True)
    c.draw_serif_text_centered(738, "QUIET PINES", cap_h=24, char_w=16, tracking=7, stroke=2, black=False)

    # Frame
    c.rect(16, 16, 448, 768, True, 4)
    c.rect(26, 26, 428, 748, True, 1)
    return c


def render_topo_map() -> Canvas:
    """Slot 6 — Portrait 480x800 pure minimal black-on-paper topographic contours."""
    c = Canvas(480, 800, bg_black=False)
    # Sum of smooth Gaussian peaks mimicking a Sonoran mountain topo quad
    peaks = (
        (170.0, 260.0, 130.0, 1.00),
        (335.0, 495.0, 145.0, 0.92),
        (135.0, 585.0, 100.0, 0.68),
        (355.0, 215.0, 95.0, 0.62),
        (240.0, 400.0, 220.0, 0.45),
    )

    def elev(x: float, y: float) -> float:
        z = 0.0
        for px, py, sig, amp in peaks:
            d2 = (x - px) ** 2 + (y - py) ** 2
            z += amp * math.exp(-d2 / (2.0 * sig * sig))
        # Subtle organic ridge ripple
        z += 0.025 * math.sin(x * 0.028 + y * 0.017) + 0.018 * math.cos(y * 0.032 - x * 0.012)
        return z

    # Fast marching-squares contour extraction on a 2x2 grid step (full peak range!)
    step = 2
    cols = (480 - 44) // step
    rows = (800 - 110) // step
    x0, y0 = 22, 28
    grid = [[elev(x0 + cx * step, y0 + ry * step) for cx in range(cols + 1)] for ry in range(rows + 1)]
    z_min = min(min(r) for r in grid)
    z_max = max(max(r) for r in grid)
    levels = [z_min + (z_max - z_min) * (i + 1) / 22.0 for i in range(21)]

    for li, lv in enumerate(levels):
        major = (li % 4 == 0)
        for ry in range(rows):
            r_top = grid[ry]
            r_bot = grid[ry + 1]
            for cx in range(cols):
                v0 = r_top[cx]
                v1 = r_top[cx + 1]
                v2 = r_bot[cx + 1]
                v3 = r_bot[cx]
                bits = (1 if v0 >= lv else 0) | (2 if v1 >= lv else 0) | (4 if v2 >= lv else 0) | (8 if v3 >= lv else 0)
                if bits != 0 and bits != 15:
                    px = x0 + cx * step
                    py = y0 + ry * step
                    if major:
                        c.fill_rect(px, py, 2, 2, True)
                    else:
                        c.set_px(px, py, True)

    # Subtle survey crosshair ticks
    for tx, ty in ((170, 260), (335, 495)):
        c.line(tx - 10, ty, tx + 10, ty, True, 2)
        c.line(tx, ty - 10, tx, ty + 10, True, 2)
        c.circle(tx, ty, 5, True, 1)

    # Clean minimal map frame + coordinates footer
    c.rect(18, 18, 444, 764, True, 4)
    c.rect(26, 26, 428, 748, True, 1)
    c.fill_rect(26, 706, 428, 68, True)
    c.draw_serif_text_centered(720, "TOPO  QUAD  //  X4C", cap_h=18, char_w=12, tracking=5, stroke=2, black=False)
    c.draw_serif_text_centered(748, "32.22 N   110.97 W", cap_h=12, char_w=9, tracking=4, stroke=1, black=False)
    return c


# Exact 6-slot order & hybrid orientation requested:
# (symbol, bmp_name, label, is_portrait, render_fn)
SCREENS = (
    ("SLEEP_SMOKE_POSTER", "sleep_01_smoke_poster.bmp", "Smoke Poster", True, render_smoke_poster),
    ("SLEEP_SONORAN", "sleep_02_sonoran.bmp", "Sonoran Nights", False, render_sonoran),
    ("SLEEP_DESERT_MOON", "sleep_03_desert_moon.bmp", "Desert Moon", True, render_desert_moon),
    ("SLEEP_MOUNTAIN_CABIN", "sleep_04_mountain_cabin.bmp", "Mountain Cabin", True, render_mountain_cabin),
    ("SLEEP_BOTANICA", "sleep_05_botanica.bmp", "Botanica", False, render_botanica),
    ("SLEEP_TOPO_MAP", "sleep_06_topo_map.bmp", "Topo Map", True, render_topo_map),
)


def format_header(rendered: list[tuple[str, str, bool, bytes]]) -> str:
    out: list[str] = [
        "// Auto-generated by tools/gen_screensavers.py — do not edit by hand.",
        "// Six 48,000-byte 1bpp sleep screens in CrossPoint's native 800x480 panel",
        "// framebuffer format (MSB-first, bit 0 = black ink, bit 1 = white paper).",
        "// Portrait plates (Slots 1, 3, 4, 6) are pre-rotated to match Portrait mode.",
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "constexpr int kSleepArtWidth = 800;",
        "constexpr int kSleepArtHeight = 480;",
        "constexpr size_t kSleepArtBytes = 48000u;",
        f"constexpr int kSleepArtCount = {len(rendered)};",
        "",
    ]
    for sym, label, is_port, data in rendered:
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
    for sym, _, _, _ in rendered:
        out.append(f"    {sym},")
    out.append("};")
    out.append("")
    out.append("static constexpr const char* kSleepArtNames[kSleepArtCount] = {")
    for _, label, _, _ in rendered:
        out.append(f'    "{label}",')
    out.append("};")
    out.append("")
    out.append("static constexpr bool kSleepArtPortrait[kSleepArtCount] = {")
    for _, _, is_port, _ in rendered:
        out.append(f"    {'true' if is_port else 'false'},")
    out.append("};")
    out.append("")
    return "\n".join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate 6 hybrid-orientation 1-bit sleep screens.")
    parser.add_argument("--out-dir", type=Path, default=Path("tools/sim/out"), help="BMP preview directory")
    parser.add_argument("--header", type=Path, default=Path("tools/sim/out/screensaver_art.h"), help="Output C++ header")
    args = parser.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    rendered: list[tuple[str, str, bool, bytes]] = []
    for sym, bmp_name, label, is_port, fn in SCREENS:
        canvas = fn()
        panel_bytes = canvas.to_panel_bytes(is_port)
        if len(panel_bytes) != FB_SIZE:
            raise ValueError(f"{sym}: panel buffer size {len(panel_bytes)} != {FB_SIZE}")
        bmp_path = args.out_dir / bmp_name
        canvas.save_bmp(bmp_path)
        dark = canvas.dark_ratio()
        sha = hashlib.sha256(panel_bytes).hexdigest()[:16]
        print(
            f"OK {bmp_name:30s} {canvas.width}x{canvas.height}  "
            f"dark={dark:5.2f}%  bytes={len(panel_bytes)}  sha256={sha}..."
        )
        rendered.append((sym, label, is_port, panel_bytes))

    args.header.parent.mkdir(parents=True, exist_ok=True)
    args.header.write_text(format_header(rendered), encoding="utf-8", newline="\n")
    print(f"Wrote {args.header} ({args.header.stat().st_size:,} bytes)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
