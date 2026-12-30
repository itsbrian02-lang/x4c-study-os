#!/usr/bin/env python3
"""Shared 1-bit e-ink canvas, font, and framebuffer helpers for X4C Study OS tooling (stdlib only).

Used by tools/lint_deck.py and tools/import_art.py. Replaces legacy Flash-array generators
while keeping CrossPoint's native 800x480 1bpp panel format (48,000 bytes, MSB-first,
bit 0 = black ink, bit 1 = white paper) in one single source of truth.
"""

from __future__ import annotations

import math
from pathlib import Path
import struct

PORTRAIT_W = 480
PORTRAIT_H = 800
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

# Flat 16-entry form for fast inner-loop lookup.
BAYER_4X4 = (
    0, 8, 2, 10,
    12, 4, 14, 6,
    3, 11, 1, 9,
    15, 7, 13, 5,
)

# Full printable ASCII 5x7 bitmap font (uppercase + digits + math symbols).
FONT_5X7: dict[str, tuple[str, ...]] = {
    " ": ("00000", "00000", "00000", "00000", "00000", "00000", "00000"),
    "!": ("00100", "00100", "00100", "00100", "00100", "00000", "00100"),
    '"': ("01010", "01010", "00000", "00000", "00000", "00000", "00000"),
    "#": ("01010", "01010", "11111", "01010", "11111", "01010", "01010"),
    "$": ("00100", "01111", "10100", "01110", "00101", "11110", "00100"),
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
    ":": ("00000", "01100", "01100", "00000", "01100", "01100", "00000"),
    ";": ("00000", "00100", "00100", "00000", "00100", "00100", "01000"),
    "<": ("00010", "00100", "01000", "10000", "01000", "00100", "00010"),
    "=": ("00000", "00000", "11111", "00000", "11111", "00000", "00000"),
    ">": ("01000", "00100", "00010", "00001", "00010", "00100", "01000"),
    "?": ("01110", "10001", "00001", "00110", "00100", "00000", "00100"),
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
    "[": ("01110", "01000", "01000", "01000", "01000", "01000", "01110"),
    "]": ("01110", "00010", "00010", "00010", "00010", "00010", "01110"),
    "^": ("00100", "01010", "10001", "00000", "00000", "00000", "00000"),
    "_": ("00000", "00000", "00000", "00000", "00000", "00000", "11111"),
    "|": ("00100", "00100", "00100", "00100", "00100", "00100", "00100"),
}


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

    def dark_ratio(self) -> float:
        white_bits = sum(bin(b).count("1") for b in self.buf)
        total = self.width * self.height
        return ((total - white_bits) * 100.0) / total

    def to_panel_bytes(self, is_portrait: bool) -> bytes:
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
