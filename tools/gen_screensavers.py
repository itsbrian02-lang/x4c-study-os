#!/usr/bin/env python3
"""Procedural 800x480 1-bit e-ink sleep-screen generator for X4C Study OS.

Zero external dependencies (pure Python 3 stdlib). Renders 6 high-contrast
monochrome woodcut/stippled 800x480 sleep screens in CrossPoint's native
1bpp framebuffer format (MSB-first, 100 bytes/row, 48,000 bytes/screen,
bit 0 = black ink, bit 1 = white paper).

Outputs:
  - C++ header (default: scratch/screensaver_art.h or --header <path>)
  - Preview 24-bit uncompressed BMPs in tools/sim/out/sleep_*.bmp
"""

from __future__ import annotations

import argparse
import hashlib
import math
from pathlib import Path
import struct
import sys

WIDTH = 800
HEIGHT = 480
ROW_BYTES = WIDTH // 8
FB_SIZE = ROW_BYTES * HEIGHT  # 48,000 bytes

# 4x4 Bayer threshold matrix (0..15) for crisp e-ink ordered dithering.
BAYER4 = (
    (0, 8, 2, 10),
    (12, 4, 14, 6),
    (3, 11, 1, 9),
    (15, 7, 13, 5),
)

# Compact 5x7 uppercase/ASCII bitmap font for crisp e-ink display & CRT text.
FONT_5X7: dict[str, tuple[str, ...]] = {
    " ": ("00000", "00000", "00000", "00000", "00000", "00000", "00000"),
    "!": ("00100", "00100", "00100", "00100", "00100", "00000", "00100"),
    "#": ("01010", "01010", "11111", "01010", "11111", "01010", "01010"),
    "%": ("11001", "11010", "00100", "00100", "01011", "10011", "00000"),
    "&": ("01100", "10010", "10100", "01000", "10101", "10010", "01101"),
    "'": ("00100", "00100", "01000", "00000", "00000", "00000", "00000"),
    "(": ("00010", "00100", "01000", "01000", "01000", "00100", "00010"),
    ")": ("01000", "00100", "00010", "00010", "00010", "00100", "01000"),
    "*": ("00000", "00100", "10101", "01110", "10101", "00100", "00000"),
    "+": ("00000", "00100", "00100", "11111", "00100", "00100", "00000"),
    ",": ("00000", "00000", "00000", "00000", "00100", "00100", "01000"),
    "-": ("00000", "00000", "00000", "11111", "00000", "00000", "00000"),
    ".": ("00000", "00000", "00000", "00000", "00000", "01100", "01100"),
    "/": ("00001", "00010", "00010", "00100", "01000", "01000", "10000"),
    "\\": ("10000", "01000", "01000", "00100", "00010", "00010", "00001"),
    ":": ("00000", "01100", "01100", "00000", "01100", "01100", "00000"),
    ";": ("00000", "00100", "00100", "00000", "00100", "00100", "01000"),
    "<": ("00010", "00100", "01000", "10000", "01000", "00100", "00010"),
    "=": ("00000", "00000", "11111", "00000", "11111", "00000", "00000"),
    ">": ("01000", "00100", "00010", "00001", "00010", "00100", "01000"),
    "[": ("01110", "01000", "01000", "01000", "01000", "01000", "01110"),
    "]": ("01110", "00010", "00010", "00010", "00010", "00010", "01110"),
    "_": ("00000", "00000", "00000", "00000", "00000", "00000", "11111"),
    "|": ("00100", "00100", "00100", "00100", "00100", "00100", "00100"),
    "~": ("00000", "00000", "01000", "10101", "00010", "00000", "00000"),
    "^": ("00100", "01010", "10001", "00000", "00000", "00000", "00000"),
    "0": ("01110", "10001", "10011", "10101", "11001", "10001", "01110"),
    "1": ("00100", "01100", "00100", "00100", "00100", "00100", "01110"),
    "2": ("01110", "10001", "00001", "00110", "01000", "10000", "11111"),
    "3": ("11110", "00001", "00001", "01110", "00001", "00001", "11110"),
    "4": ("00010", "00110", "01010", "10010", "11111", "00010", "00010"),
    "5": ("11111", "10000", "11110", "00001", "00001", "10001", "01110"),
    "6": ("00110", "01000", "10000", "11110", "10001", "10001", "01110"),
    "7": ("11111", "00001", "00010", "00100", "01000", "01000", "01000"),
    "8": ("01110", "10001", "10001", "01110", "10001", "10001", "01110"),
    "9": ("01110", "10001", "10001", "01111", "00001", "00010", "01100"),
    "A": ("01110", "10001", "10001", "11111", "10001", "10001", "10001"),
    "B": ("11110", "10001", "10001", "11110", "10001", "10001", "11110"),
    "C": ("01110", "10001", "10000", "10000", "10000", "10001", "01110"),
    "D": ("11100", "10010", "10001", "10001", "10001", "10010", "11100"),
    "E": ("11111", "10000", "10000", "11110", "10000", "10000", "11111"),
    "F": ("11111", "10000", "10000", "11110", "10000", "10000", "10000"),
    "G": ("01110", "10001", "10000", "10111", "10001", "10001", "01110"),
    "H": ("10001", "10001", "10001", "11111", "10001", "10001", "10001"),
    "I": ("01110", "00100", "00100", "00100", "00100", "00100", "01110"),
    "J": ("00111", "00010", "00010", "00010", "10010", "10010", "01100"),
    "K": ("10001", "10010", "10100", "11000", "10100", "10010", "10001"),
    "L": ("10000", "10000", "10000", "10000", "10000", "10000", "11111"),
    "M": ("10001", "11011", "10101", "10101", "10001", "10001", "10001"),
    "N": ("10001", "11001", "10101", "10011", "10001", "10001", "10001"),
    "O": ("01110", "10001", "10001", "10001", "10001", "10001", "01110"),
    "P": ("11110", "10001", "10001", "11110", "10000", "10000", "10000"),
    "Q": ("01110", "10001", "10001", "10001", "10101", "10010", "01101"),
    "R": ("11110", "10001", "10001", "11110", "10100", "10010", "10001"),
    "S": ("01111", "10000", "10000", "01110", "00001", "00001", "11110"),
    "T": ("11111", "00100", "00100", "00100", "00100", "00100", "00100"),
    "U": ("10001", "10001", "10001", "10001", "10001", "10001", "01110"),
    "V": ("10001", "10001", "10001", "10001", "10001", "01010", "00100"),
    "W": ("10001", "10001", "10001", "10101", "10101", "11011", "10001"),
    "X": ("10001", "10001", "01010", "00100", "01010", "10001", "10001"),
    "Y": ("10001", "10001", "01010", "00100", "00100", "00100", "00100"),
    "Z": ("11111", "00001", "00010", "00100", "01000", "10000", "11111"),
    "a": ("00000", "00000", "01110", "00001", "01111", "10001", "01111"),
    "b": ("10000", "10000", "11110", "10001", "10001", "10001", "11110"),
    "c": ("00000", "00000", "01110", "10001", "10000", "10001", "01110"),
    "d": ("00001", "00001", "01111", "10001", "10001", "10001", "01111"),
    "e": ("00000", "00000", "01110", "10001", "11111", "10000", "01110"),
    "f": ("00110", "01001", "01000", "11100", "01000", "01000", "01000"),
    "g": ("00000", "01111", "10001", "01111", "00001", "10001", "01110"),
    "h": ("10000", "10000", "11110", "10001", "10001", "10001", "10001"),
    "i": ("00100", "00000", "01100", "00100", "00100", "00100", "01110"),
    "k": ("10000", "10000", "10010", "10100", "11000", "10100", "10010"),
    "l": ("01100", "00100", "00100", "00100", "00100", "00100", "01110"),
    "m": ("00000", "00000", "11010", "10101", "10101", "10001", "10001"),
    "n": ("00000", "00000", "11110", "10001", "10001", "10001", "10001"),
    "o": ("00000", "00000", "01110", "10001", "10001", "10001", "01110"),
    "p": ("00000", "00000", "11110", "10001", "11110", "10000", "10000"),
    "r": ("00000", "00000", "10110", "11001", "10000", "10000", "10000"),
    "s": ("00000", "00000", "01111", "10000", "01110", "00001", "11110"),
    "t": ("01000", "01000", "11110", "01000", "01000", "01001", "00110"),
    "u": ("00000", "00000", "10001", "10001", "10001", "10011", "01101"),
    "v": ("00000", "00000", "10001", "10001", "10001", "01010", "00100"),
    "w": ("00000", "00000", "10001", "10001", "10101", "10101", "01010"),
    "y": ("00000", "00000", "10001", "10001", "01111", "00001", "01110"),
}


def hash2d(x: int, y: int, seed: int = 1337) -> float:
    n = (x * 374761393 + y * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    n = n ^ (n >> 16)
    return n / 4294967295.0


class Canvas:
    """800x480 1bpp canvas: True/1 = black ink, False/0 = white paper."""

    def __init__(self, bg_black: bool = False) -> None:
        self.buf = bytearray(FB_SIZE) if not bg_black else bytearray(b"\x00" * FB_SIZE)
        if not bg_black:
            self.buf[:] = b"\xFF" * FB_SIZE  # bit 1 = white, bit 0 = black

    def set_px(self, x: int, y: int, black: bool = True) -> None:
        ix = int(round(x))
        iy = int(round(y))
        if 0 <= ix < WIDTH and 0 <= iy < HEIGHT:
            idx = iy * ROW_BYTES + (ix >> 3)
            mask = 0x80 >> (ix & 7)
            if black:
                self.buf[idx] &= ~mask
            else:
                self.buf[idx] |= mask

    def is_black(self, x: int, y: int) -> bool:
        if 0 <= x < WIDTH and 0 <= y < HEIGHT:
            return (self.buf[y * ROW_BYTES + (x >> 3)] & (0x80 >> (x & 7))) == 0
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
        x0, x1 = max(0, x), min(WIDTH, x + w)
        y0, y1 = max(0, y), min(HEIGHT, y + h)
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
        for py in range(max(0, int(cy - r) - 1), min(HEIGHT, int(cy + r) + 2)):
            dy = py - cy
            for px in range(max(0, int(cx - r) - 1), min(WIDTH, int(cx + r) + 2)):
                dx = px - cx
                if dx * dx + dy * dy <= r2:
                    self.set_px(px, py, black)

    def fill_polygon(self, pts: list[tuple[float, float]], black: bool = True) -> None:
        if len(pts) < 3:
            return
        min_y = max(0, int(min(p[1] for p in pts)))
        max_y = min(HEIGHT - 1, int(max(p[1] for p in pts)))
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
                x1 = min(WIDTH - 1, int(round(xs[i + 1])))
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

    def draw_text(self, x: int, y: int, text: str, scale: int = 2, black: bool = True, spacing: int = 1, bold: bool = False) -> None:
        cx = x
        for ch in text:
            glyph = FONT_5X7.get(ch) or FONT_5X7.get(ch.upper()) or FONT_5X7[" "]
            for ry, row in enumerate(glyph):
                for rx, bit in enumerate(row):
                    if bit == "1":
                        self.fill_rect(cx + rx * scale, y + ry * scale, scale + (1 if bold else 0), scale, black)
            cx += (5 + spacing) * scale

    def text_width(self, text: str, scale: int = 2, spacing: int = 1) -> int:
        if not text:
            return 0
        return len(text) * (5 + spacing) * scale - spacing * scale

    def draw_text_centered(self, y: int, text: str, scale: int = 2, black: bool = True, spacing: int = 1, bold: bool = False) -> None:
        w = self.text_width(text, scale, spacing)
        self.draw_text((WIDTH - w) // 2, y, text, scale, black, spacing, bold)

    def dark_ratio(self) -> float:
        white_bits = sum(bin(b).count("1") for b in self.buf)
        total = WIDTH * HEIGHT
        return ((total - white_bits) * 100.0) / total

    def save_bmp(self, path: Path) -> None:
        """Save as uncompressed 24-bit 800x480 BMP (1,152,054 bytes, bottom-up)."""
        payload = bytearray(WIDTH * HEIGHT * 3)
        dst = 0
        for y in range(HEIGHT - 1, -1, -1):
            row_off = y * ROW_BYTES
            for bx in range(ROW_BYTES):
                byte = self.buf[row_off + bx]
                for bit in range(7, -1, -1):
                    v = 255 if ((byte >> bit) & 1) else 0
                    payload[dst] = v
                    payload[dst + 1] = v
                    payload[dst + 2] = v
                    dst += 3
        file_size = 54 + len(payload)
        hdr = struct.pack(
            "<2sIHHI", b"BM", file_size, 0, 0, 54
        ) + struct.pack(
            "<IiiHHIIiiII", 40, WIDTH, HEIGHT, 1, 24, 0, len(payload), 2835, 2835, 0, 0
        )
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(hdr + payload)


def draw_leaf_blade(c: Canvas, bx: float, by: float, angle: float, length: float, max_w: float) -> None:
    """Draw a serrated woodcut botanical blade with central vein and hatching."""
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
    # Crisp white midrib and side veins for vintage engraving contrast.
    c.line(bx + dx * 6, by + dy * 6, bx + dx * (length * 0.94), by + dy * (length * 0.94), black=False, width=2)
    for i in range(3, segs - 2, 3):
        t = i / segs
        px = bx + dx * (length * t)
        py = by + dy * (length * t)
        w = max_w * math.sin(math.pi * (t ** 0.72)) * 0.72
        c.line(px, py, px + dx * 12 + nx * w, py + dy * 12 + ny * w, black=False, width=1)
        c.line(px, py, px + dx * 12 - nx * w, py + dy * 12 - ny * w, black=False, width=1)
    # Crisp outer highlight stroke on left edge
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


def render_botanical() -> Canvas:
    c = Canvas(bg_black=False)
    cx, cy = WIDTH / 2.0, HEIGHT / 2.0
    # Outer woodcut frame
    c.rect(14, 14, WIDTH - 28, HEIGHT - 28, True, 3)
    c.rect(24, 24, WIDTH - 48, HEIGHT - 48, True, 1)
    # Corner flourishes
    draw_corner_flourish(c, 34, 34, 1, 1)
    draw_corner_flourish(c, WIDTH - 35, 34, -1, 1)
    draw_corner_flourish(c, 34, HEIGHT - 35, 1, -1)
    draw_corner_flourish(c, WIDTH - 35, HEIGHT - 35, -1, -1)

    # Radial woodcut hatch rays behind mandala
    for i in range(72):
        ang = 2.0 * math.pi * i / 72.0
        r0 = 138 if i % 2 == 0 else 152
        r1 = 212 if i % 3 == 0 else 198
        c.line(cx + r0 * math.cos(ang), cy + r0 * math.sin(ang),
               cx + r1 * math.cos(ang), cy + r1 * math.sin(ang), True, 1)

    # Subtle outer stipple halo
    for py in range(36, HEIGHT - 36, 2):
        for px in range(36, WIDTH - 36, 2):
            d = math.hypot(px - cx, py - cy)
            if 185 < d < 228 and hash2d(px, py, 11) > 0.72:
                c.set_px(px, py, True)

    # Double-ring sacred geometry mandala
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

    # Stylized 7-blade botanical leaf centered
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

    # Vertical botanical plate labels
    c.draw_text(52, 228, "FIG. 01", scale=2, black=True)
    c.draw_text(WIDTH - 148, 228, "X4C ED.", scale=2, black=True)
    cap = "BOTANICA  //  STUDY MODE SLEEP"
    cw = c.text_width(cap, 2) + 28
    c.fill_rect((WIDTH - cw) // 2, HEIGHT - 54, cw, 28, False)
    c.rect((WIDTH - cw) // 2, HEIGHT - 54, cw, 28, True, 1)
    c.draw_text_centered(HEIGHT - 46, cap, scale=2, black=True)
    return c


def render_cosmic() -> Canvas:
    c = Canvas(bg_black=False)
    # Night-sky dark field with dithered fade toward the bottom horizon
    for y in range(HEIGHT):
        fade = 1.0 - max(0.0, (y - 310) / 170.0)
        for x in range(WIDTH):
            if y < 310 or fade * 16.0 > BAYER4[y & 3][x & 3]:
                c.set_px(x, y, True)

    # Twinkling starfield (white pixels & 4-point sparkles)
    for i in range(260):
        sx = int(hash2d(i, 1, 99) * (WIDTH - 20)) + 10
        sy = int(hash2d(i, 2, 99) * 340) + 10
        c.fill_circle(sx, sy, 1.0 if i % 5 else 2.0, False)
        if i % 17 == 0:
            r = 7 if i % 34 == 0 else 5
            c.line(sx - r, sy, sx + r, sy, False, 1)
            c.line(sx, sy - r, sx, sy + r, False, 1)

    # Crescent moon (upper-left)
    mx, my = 165, 132
    c.fill_circle(mx, my, 62, False)
    c.fill_circle(mx + 24, my - 14, 52, True)
    # Subtle stippled craters on crescent
    for dx, dy, cr in ((-34, 10, 6), (-22, 34, 4.5), (-40, -14, 4)):
        c.circle(mx + dx, my + dy, cr, True, 1)

    # Ringed planet (upper-right)
    px, py = 625, 138
    c.fill_circle(px, py, 48, False)
    # Retro striped bands on planet
    for by in range(-36, 40, 10):
        half = math.sqrt(max(0.0, 48 * 48 - by * by))
        c.line(px - half + 4, py + by, px + half - 4, py + by, True, 2)
    # Tilted rings (front arc drawn across)
    for rr in (78, 86, 94):
        pts = []
        for i in range(120):
            a = 2.0 * math.pi * i / 120.0
            rx = rr * math.cos(a)
            ry = (rr * 0.28) * math.sin(a)
            tx = px + rx * math.cos(-0.28) - ry * math.sin(-0.28)
            ty = py + rx * math.sin(-0.28) + ry * math.cos(-0.28)
            if not (math.hypot(tx - px, ty - py) < 46 and math.sin(a) < 0):
                pts.append((tx, ty))
            elif len(pts) > 1:
                c.polyline(pts, False, 2)
                pts = []
        if len(pts) > 1:
            c.polyline(pts, False, 2)

    # Smooth continuous curling smoke plumes drifting behind the helmet
    plumes = (
        ((30, 388), (200, 290), (420, 410), (770, 285)),
        ((30, 340), (260, 225), (490, 365), (770, 250)),
    )
    for p0, p1, p2, p3 in plumes:
        for off in (-12, -4, 4, 12):
            c.bezier((p0[0], p0[1] + off), (p1[0], p1[1] + off * 1.1),
                     (p2[0], p2[1] - off * 0.7), (p3[0], p3[1] + off * 0.5),
                     black=False, width=3)

    # Floating astronaut helmet silhouette (center)
    hx, hy = 400, 232
    c.fill_circle(hx, hy, 88, True)
    c.circle(hx, hy, 88, False, 4)
    c.circle(hx, hy, 78, False, 1)
    # Collar ring
    c.fill_rect(hx - 62, hy + 68, 124, 22, False)
    c.fill_rect(hx - 54, hy + 73, 108, 12, True)
    # Visor (dark glass with bright curved highlight)
    pts_visor = []
    for i in range(60):
        a = 2.0 * math.pi * i / 60.0
        pts_visor.append((hx + 58 * math.cos(a), hy - 2 + 44 * math.sin(a)))
    c.fill_polygon(pts_visor, black=False)
    for i in range(60):
        a = 2.0 * math.pi * i / 60.0
        vx = hx + 50 * math.cos(a)
        vy = hy - 2 + 37 * math.sin(a)
        c.set_px(vx, vy, True)
    c.fill_circle(hx, hy - 2, 39, True)
    # Visor reflection arcs
    for off in range(3):
        pts_glare = []
        for i in range(20):
            a = math.pi * 1.08 + i * 0.045
            pts_glare.append((hx + (34 - off * 5) * math.cos(a), hy - 2 + (24 - off * 4) * math.sin(a)))
        c.polyline(pts_glare, False, 2)
    # Side ear pods & antenna
    c.fill_rect(hx - 98, hy - 18, 14, 42, False)
    c.fill_rect(hx + 84, hy - 18, 14, 42, False)
    c.line(hx + 66, hy - 58, hx + 86, hy - 106, False, 3)
    c.fill_circle(hx + 86, hy - 106, 5, False)

    # Frame & high-contrast caption pill
    c.rect(14, 14, WIDTH - 28, HEIGHT - 28, False, 2)
    cap = "DRIFTING IN ORBIT  //  X4C STUDY OS"
    cw = c.text_width(cap, 2) + 28
    c.fill_rect((WIDTH - cw) // 2, HEIGHT - 56, cw, 28, True)
    c.rect((WIDTH - cw) // 2, HEIGHT - 56, cw, 28, False, 1)
    c.draw_text_centered(HEIGHT - 48, cap, scale=2, black=False)
    return c


def render_chill() -> Canvas:
    c = Canvas(bg_black=False)
    c.rect(20, 20, WIDTH - 40, HEIGHT - 40, True, 3)
    c.rect(32, 32, WIDTH - 64, HEIGHT - 64, True, 1)

    # Top tiny editorial header
    c.draw_text_centered(58, "- - -   OFFLINE  MODE   - - -", scale=2, black=True)

    # Bold centered headline
    c.draw_text_centered(148, "STAY HIGH,", scale=6, black=True, spacing=2, bold=True)
    c.draw_text_centered(216, "STAY SHARP", scale=6, black=True, spacing=2, bold=True)

    # Clean monoline curling-smoke divider with tiny leaf center
    dy = 304
    c.bezier((110, dy), (210, dy - 38), (275, dy + 34), (368, dy), True, 3)
    c.bezier((690, dy), (590, dy - 38), (525, dy + 34), (432, dy), True, 3)
    c.bezier((150, dy + 10), (245, dy - 16), (300, dy + 22), (372, dy), True, 1)
    c.bezier((650, dy + 10), (555, dy - 16), (500, dy + 22), (428, dy), True, 1)
    c.fill_circle(400, dy, 10, True)
    c.fill_circle(400, dy, 5, False)
    draw_leaf_blade(c, 400, dy, -math.pi / 2.0, 26, 6)

    # Subtitle
    c.draw_text_centered(346, "X4C // STUDY OS  -  RECHARGING", scale=2, black=True, spacing=2)

    # Bottom minimal rule & hint
    c.line(220, 402, WIDTH - 220, 402, True, 2)
    c.draw_text_centered(418, "PRESS POWER TO RESUME", scale=2, black=True)
    return c


def draw_saguaro(c: Canvas, bx: int, by: int, h: int, w: int) -> None:
    # Main trunk
    c.fill_rect(bx - w // 2, by - h, w, h, True)
    c.fill_circle(bx, by - h, w // 2, True)
    # Left arm
    arm_w = max(8, int(w * 0.72))
    ly = by - int(h * 0.56)
    lw = int(h * 0.24)
    lh = int(h * 0.28)
    c.fill_rect(bx - lw, ly, lw, arm_w, True)
    c.fill_rect(bx - lw, ly - lh, arm_w, lh + arm_w, True)
    c.fill_circle(bx - lw + arm_w // 2, ly - lh, arm_w // 2, True)
    # Right arm
    ry = by - int(h * 0.44)
    rw = int(h * 0.22)
    rh = int(h * 0.25)
    c.fill_rect(bx, ry, rw, arm_w, True)
    c.fill_rect(bx + rw - arm_w, ry - rh, arm_w, rh + arm_w, True)
    c.fill_circle(bx + rw - arm_w // 2, ry - rh, arm_w // 2, True)
    # Subtle woodcut rib highlight lines
    c.line(bx - 3, by - h + 8, bx - 3, by - 4, False, 1)
    c.line(bx + 3, by - h + 12, bx + 3, by - 4, False, 1)


def render_desert_sun() -> Canvas:
    c = Canvas(bg_black=False)
    # Subtle sky dithering gradient (darker near top)
    for y in range(280):
        t = (1.0 - y / 280.0) * 0.28
        for x in range(WIDTH):
            c.dither_px(x, y, t)

    # Drifting cloud wisps
    for cx0, cy0, cw in ((95, 92, 165), (560, 74, 185), (140, 152, 120), (590, 148, 130)):
        c.line(cx0, cy0, cx0 + cw, cy0, True, 2)
        c.line(cx0 + 18, cy0 + 8, cx0 + cw - 24, cy0 + 8, True, 2)
        c.bezier((cx0 + 10, cy0), (cx0 + cw * 0.3, cy0 - 18), (cx0 + cw * 0.7, cy0 - 14), (cx0 + cw - 12, cy0), True, 2)

    # Giant striped retro setting sun
    sx, sy, sr = 400, 268, 138
    c.fill_circle(sx, sy, sr, True)
    # Horizontal cutout stripes across lower half (classic Tucson retro print)
    for stripe_y, thickness in ((218, 4), (234, 6), (254, 9), (278, 12), (306, 15), (338, 18)):
        c.fill_rect(sx - sr - 4, stripe_y, sr * 2 + 8, thickness, False)

    # Far layered mountain ridge
    far_ridge = [
        (0, 316), (60, 286), (130, 304), (210, 262), (288, 292),
        (360, 274), (445, 298), (528, 254), (620, 288), (710, 266), (800, 302),
        (800, 480), (0, 480),
    ]
    c.fill_polygon(far_ridge, black=False)
    for i in range(len(far_ridge) - 3):
        c.line(far_ridge[i][0], far_ridge[i][1], far_ridge[i + 1][0], far_ridge[i + 1][1], True, 2)

    # Stipple-shaded mid-ground mesa ridge
    mid_ridge = [
        (0, 348), (90, 326), (175, 340), (265, 318), (345, 342),
        (465, 328), (575, 348), (690, 322), (800, 344), (800, 480), (0, 480),
    ]
    c.fill_polygon(mid_ridge, black=True)
    # White horizontal woodcut desert striations
    for y in range(350, HEIGHT, 9):
        for x in range(0, WIDTH):
            if (x + y * 7) % 19 > 6:
                c.set_px(x, y, False)
    # Clean foreground ground bar
    c.fill_rect(0, 424, WIDTH, 56, True)

    # Bold Tucson saguaro silhouettes
    draw_saguaro(c, 132, 434, 212, 24)
    draw_saguaro(c, 672, 434, 232, 26)
    draw_saguaro(c, 268, 432, 118, 16)
    draw_saguaro(c, 558, 432, 102, 14)

    # Outer border + crisp footer title
    c.rect(14, 14, WIDTH - 28, HEIGHT - 28, True, 3)
    c.draw_text_centered(442, "SONORAN NIGHTS  //  TUCSON  //  X4C", scale=2, black=False, spacing=2)
    return c


def render_retro_terminal() -> Canvas:
    c = Canvas(bg_black=True)
    # Outer CRT bezel frame
    c.rect(20, 20, WIDTH - 40, HEIGHT - 40, False, 3)
    c.rect(30, 30, WIDTH - 60, HEIGHT - 60, False, 1)
    # Header title bar
    c.fill_rect(30, 30, WIDTH - 60, 40, False)
    c.draw_text(48, 42, "X4C://SLEEP.SYS  [v2.1]", scale=2, black=True)
    c.draw_text(WIDTH - 196, 42, "[LOW PWR]", scale=2, black=True)

    # Subtle scanline dots along the bottom/sides
    c.draw_text(60, 96, "> status: AFK // VIBING", scale=3, black=False)
    c.draw_text(60, 136, "> mode:   E-INK DEEP SLEEP", scale=2, black=False)

    # ASCII smoke cloud art (right column)
    ascii_art = (
        "        (  )   (   )  )",
        "     ) (   )  (  (     ",
        "     ( )  (    ) )     ",
        "     _____________     ",
        "    <_____________> ___",
        "    |             |/ _ \\",
        "    |   CHILL     | | | |",
        "    |    OS       |_| |_|",
        "     \\___________/_____/",
    )
    ay = 180
    for row in ascii_art:
        c.draw_text(388, ay, row, scale=2, black=False, spacing=0)
        ay += 20

    # Faux system telemetry bars (left column)
    c.draw_text(60, 198, "BATT  [||||||||||.] 92%", scale=2, black=False, spacing=0)
    c.draw_text(60, 228, "CHILL [|||||||||||] MAX", scale=2, black=False, spacing=0)
    c.draw_text(60, 258, "HEAP  [||||||.....] OK ", scale=2, black=False, spacing=0)
    c.draw_text(60, 288, "DECKS [SYNCED     ] READY", scale=2, black=False, spacing=0)

    # Visual hatched bar gauges
    for by, fill_w in ((326, 260), (348, 290)):
        c.rect(60, by, 300, 14, False, 2)
        for px in range(64, 64 + fill_w, 6):
            c.fill_rect(px, by + 3, 4, 8, False)

    # Divider & prompt
    c.line(48, 386, WIDTH - 48, 386, False, 2)
    c.draw_text(60, 408, "> press power to resume", scale=3, black=False)
    c.fill_rect(488, 407, 16, 23, False)
    return c


def render_sacred_eye() -> Canvas:
    c = Canvas(bg_black=False)
    cx, cy = WIDTH / 2.0, HEIGHT / 2.0 - 16.0
    c.rect(16, 16, WIDTH - 32, HEIGHT - 32, True, 3)
    c.rect(26, 26, WIDTH - 52, HEIGHT - 52, True, 1)

    # Stippled radiating sunburst rays
    for i in range(64):
        ang = 2.0 * math.pi * i / 64.0
        r0 = 154 if i % 2 == 0 else 168
        r1 = 228 if i % 4 == 0 else 206
        for r in range(r0, r1, 2 if i % 2 else 1):
            c.set_px(cx + r * math.cos(ang), cy + r * math.sin(ang), True)

    # Concentric sacred rings
    c.circle(cx, cy, 198, True, 1, dashed=5)
    c.circle(cx, cy, 174, True, 2)
    c.circle(cx, cy, 162, True, 1)

    # Outer geometric triangle
    top = (cx, cy - 146)
    bl = (cx - 166, cy + 122)
    br = (cx + 166, cy + 122)
    c.polyline([top, bl, br, top], True, 5)
    c.polyline([(cx, cy - 122), (cx - 140, cy + 106), (cx + 140, cy + 106), (cx, cy - 122)], True, 2)

    # All-seeing eye inside triangle
    ey = cy + 28
    upper = []
    lower = []
    for i in range(61):
        t = (i - 30) / 30.0
        ex = cx + t * 88
        dy = (1.0 - t * t) * 44
        upper.append((ex, ey - dy))
        lower.append((ex, ey + dy))
    c.polyline(upper, True, 4)
    c.polyline(lower, True, 4)
    c.fill_circle(cx, ey, 30, True)
    c.fill_circle(cx, ey, 22, False)
    c.fill_circle(cx, ey, 11, True)
    c.fill_circle(cx - 5, ey - 5, 3.5, False)

    # Tiny botanical leaf finial above apex
    draw_leaf_blade(c, cx, cy - 146, -math.pi / 2.0, 42, 10)

    # Symmetrical border leaf motifs on left and right
    for side in (-1, 1):
        lx = cx + side * 292
        c.line(lx, 74, lx, HEIGHT - 74, True, 2)
        for ly, tilt in ((128, 0.7), (192, 0.85), (256, 0.9), (320, 0.85), (384, 0.7)):
            draw_leaf_blade(c, lx, ly, -math.pi / 2.0 + side * tilt, 58, 11)
            draw_leaf_blade(c, lx, ly, -math.pi / 2.0 - side * tilt, 44, 9)

    cap = "AWAKEN  //  X4C STUDY OS"
    cw = c.text_width(cap, 2, spacing=2) + 30
    c.fill_rect((WIDTH - cw) // 2, HEIGHT - 56, cw, 28, False)
    c.rect((WIDTH - cw) // 2, HEIGHT - 56, cw, 28, True, 1)
    c.draw_text_centered(HEIGHT - 48, cap, scale=2, black=True, spacing=2)
    return c


SCREENS = (
    ("SLEEP_BOTANICAL", "sleep_01_botanical.bmp", "Botanical Woodcut", render_botanical),
    ("SLEEP_COSMIC", "sleep_02_cosmic.bmp", "Cosmic Smoke", render_cosmic),
    ("SLEEP_CHILL", "sleep_03_chill.bmp", "Minimalist Chill", render_chill),
    ("SLEEP_DESERT_SUN", "sleep_04_desert_sun.bmp", "Desert Sunset", render_desert_sun),
    ("SLEEP_RETRO_TERMINAL", "sleep_05_retro_terminal.bmp", "Retro Terminal", render_retro_terminal),
    ("SLEEP_SACRED_EYE", "sleep_06_sacred_eye.bmp", "Sacred Eye", render_sacred_eye),
)


def format_header(rendered: list[tuple[str, str, bytes]]) -> str:
    out: list[str] = [
        "// Auto-generated by tools/gen_screensavers.py — do not edit by hand.",
        "// Six 800x480 1bpp sleep screens (MSB-first, 100 B/row, 48,000 B each;",
        "// bit 0 = black ink, bit 1 = white paper — native CrossPoint X4C format).",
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
    for sym, label, data in rendered:
        out.append(f"// {label} ({len(data)} bytes)")
        out.append(f"static constexpr uint8_t {sym}[{len(data)}] = {{")
        for i in range(0, len(data), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 16])
            comma = "," if i + 16 < len(data) else ""
            out.append(f"    {chunk}{comma}")
        out.append("};")
        out.append("")

    out.append("static constexpr const uint8_t* kSleepArtFrames[kSleepArtCount] = {")
    for sym, _, _ in rendered:
        out.append(f"    {sym},")
    out.append("};")
    out.append("")
    out.append("static constexpr const char* kSleepArtNames[kSleepArtCount] = {")
    for _, label, _ in rendered:
        out.append(f'    "{label}",')
    out.append("};")
    out.append("")
    return "\n".join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate 6 800x480 1-bit sleep screens for X4C Study OS.")
    parser.add_argument("--out-dir", type=Path, default=Path("tools/sim/out"), help="BMP preview directory")
    parser.add_argument("--header", type=Path, default=Path("tools/sim/out/screensaver_art.h"), help="Output C++ header")
    args = parser.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    rendered: list[tuple[str, str, bytes]] = []
    for sym, bmp_name, label, fn in SCREENS:
        canvas = fn()
        if len(canvas.buf) != FB_SIZE:
            raise ValueError(f"{sym}: buffer size {len(canvas.buf)} != {FB_SIZE}")
        bmp_path = args.out_dir / bmp_name
        canvas.save_bmp(bmp_path)
        dark = canvas.dark_ratio()
        if not (3.0 <= dark <= 90.0):
            raise ValueError(f"{sym}: dark ratio {dark:.2f}% outside balanced range [3%, 90%]")
        sha = hashlib.sha256(canvas.buf).hexdigest()[:16]
        print(f"OK {bmp_name:28s}  dark={dark:5.2f}%  bytes={len(canvas.buf)}  sha256={sha}...")
        rendered.append((sym, label, bytes(canvas.buf)))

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
