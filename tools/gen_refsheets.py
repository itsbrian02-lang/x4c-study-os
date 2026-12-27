#!/usr/bin/env python3
"""Zero-dependency 800x480 1-bit reference sheet generator for X4C Study OS.

Renders crisp, high-contrast study cheat-sheets (Macroeconomics CLEP formulas
+ AD/AS graph, and College Algebra identities + parabola/unit-circle sketch)
into tools/sim/out/ref_*.bmp and a compact C++ header for on-device viewing.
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
FB_SIZE = ROW_BYTES * HEIGHT

# Import crisp font & Canvas primitives from gen_screensavers.py
sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_screensavers as gs  # noqa: E402

# Extend 5x7 font with math symbols needed on formula plates.
MATH_GLYPHS: dict[str, tuple[str, ...]] = {
    "!": ("00100", "00100", "00100", "00100", "00100", "00000", "00100"),
    '"': ("01010", "01010", "00000", "00000", "00000", "00000", "00000"),
    "#": ("01010", "01010", "11111", "01010", "11111", "01010", "01010"),
    "$": ("00100", "01111", "10100", "01110", "00101", "11110", "00100"),
    "%": ("11001", "11010", "00100", "00100", "01011", "10011", "00000"),
    "&": ("01100", "10010", "10100", "01000", "10101", "10010", "01101"),
    "'": ("00100", "00100", "01000", "00000", "00000", "00000", "00000"),
    "?": ("01110", "10001", "00001", "00110", "00100", "00000", "00100"),
    "+": ("00000", "00100", "00100", "11111", "00100", "00100", "00000"),
    "-": ("00000", "00000", "00000", "11111", "00000", "00000", "00000"),
    "=": ("00000", "00000", "11111", "00000", "11111", "00000", "00000"),
    "(": ("00010", "00100", "01000", "01000", "01000", "00100", "00010"),
    ")": ("01000", "00100", "00010", "00010", "00010", "00100", "01000"),
    "[": ("01110", "01000", "01000", "01000", "01000", "01000", "01110"),
    "]": ("01110", "00010", "00010", "00010", "00010", "00010", "01110"),
    "*": ("00000", "00100", "10101", "01110", "10101", "00100", "00000"),
    "^": ("00100", "01010", "10001", "00000", "00000", "00000", "00000"),
    ":": ("00000", "01100", "01100", "00000", "01100", "01100", "00000"),
    ";": ("00000", "00100", "00100", "00000", "00100", "00100", "01000"),
    ",": ("00000", "00000", "00000", "00000", "00100", "00100", "01000"),
    "<": ("00010", "00100", "01000", "10000", "01000", "00100", "00010"),
    ">": ("01000", "00100", "00010", "00001", "00010", "00100", "01000"),
    "|": ("00100", "00100", "00100", "00100", "00100", "00100", "00100"),
    "2": ("01110", "10001", "00001", "00110", "01000", "10000", "11111"),
    "3": ("11110", "00001", "00001", "01110", "00001", "00001", "11110"),
    "5": ("11111", "10000", "11110", "00001", "00001", "10001", "01110"),
    "6": ("00110", "01000", "10000", "11110", "10001", "10001", "01110"),
    "7": ("11111", "00001", "00010", "00100", "01000", "01000", "01000"),
    "8": ("01110", "10001", "10001", "01110", "10001", "10001", "01110"),
    "9": ("01110", "10001", "10001", "01111", "00001", "00010", "01100"),
    "J": ("00111", "00010", "00010", "00010", "10010", "10010", "01100"),
    "K": ("10001", "10010", "10100", "11000", "10100", "10010", "10001"),
    "Q": ("01110", "10001", "10001", "10001", "10101", "10010", "01101"),
    "V": ("10001", "10001", "10001", "10001", "10001", "01010", "00100"),
    "W": ("10001", "10001", "10001", "10101", "10101", "11011", "10001"),
    "Z": ("11111", "00001", "00010", "00100", "01000", "10000", "11111"),
    "_": ("00000", "00000", "00000", "00000", "00000", "00000", "11111"),
}
for _k, _v in MATH_GLYPHS.items():
    gs.FONT_5X7.setdefault(_k, _v)


def render_macro_ref() -> gs.Canvas:
    c = gs.Canvas(WIDTH, HEIGHT, bg_black=False)
    c.rect(12, 12, WIDTH - 24, HEIGHT - 24, True, 3)
    c.fill_rect(12, 12, WIDTH - 24, 42, True)
    c.draw_text(28, 25, "REF 01 // MACROECONOMICS CLEP FORMULAS", scale=2, black=False)
    c.draw_text(WIDTH - 120, 25, "X4C ED.", scale=2, black=False)

    # Left column: formulas
    formulas = (
        "GDP    = C + I + G + (X - M)",
        "UNEMP  = (UNEMP / LF) * 100",
        "DEFL   = (NOM / REAL) * 100",
        "RULE70 = 70 / GROWTH %",
        "SP.MUL = 1 / (1 - MPC) = 1/MPS",
        "TX.MUL = -MPC / (1 - MPC)",
        "MN.MUL = 1 / RR",
        "QTY    = M * V = P * Y",
        "FISHER : i = r + E[PI]",
    )
    y = 74
    for line in formulas:
        c.draw_text(28, y, line, scale=2, black=True, spacing=1)
        c.line(28, y + 22, 466, y + 22, True, 1)
        y += 38

    # Right column: crisp AD / SRAS / LRAS diagram
    gx0, gy0, gw, gh = 500, 92, 260, 250
    c.rect(gx0 - 12, gy0 - 24, gw + 28, gh + 66, True, 2)
    c.draw_text(gx0 + 18, gy0 - 16, "AD / SRAS / LRAS", scale=2, black=True)
    # Axes
    c.line(gx0, gy0 + 14, gx0, gy0 + gh, True, 3)
    c.line(gx0, gy0 + gh, gx0 + gw - 10, gy0 + gh, True, 3)
    c.draw_text(gx0 - 8, gy0 + 2, "P", scale=2, black=True)
    c.draw_text(gx0 + gw - 28, gy0 + gh + 10, "Y", scale=2, black=True)
    # LRAS vertical line
    lras_x = gx0 + 128
    c.line(lras_x, gy0 + 24, lras_x, gy0 + gh, True, 2)
    c.draw_text(lras_x - 24, gy0 + 26, "LRAS", scale=1, black=True)
    # SRAS upward curve
    c.line(gx0 + 28, gy0 + gh - 30, gx0 + 226, gy0 + 54, True, 3)
    c.draw_text(gx0 + 190, gy0 + 40, "SRAS", scale=1, black=True)
    # AD downward curve
    c.line(gx0 + 28, gy0 + 54, gx0 + 226, gy0 + gh - 30, True, 3)
    c.draw_text(gx0 + 232, gy0 + gh - 36, "AD", scale=1, black=True)
    # Equilibrium marker
    c.fill_circle(lras_x, gy0 + 138, 6, True)
    c.draw_text(gx0 + 14, gy0 + 132, "P*", scale=1, black=True)

    # Bottom policy strip
    c.fill_rect(26, 420, WIDTH - 52, 34, True)
    c.draw_text_centered(430, "BUY BONDS -> MS UP -> IR DOWN -> AD RIGHT", scale=2, black=False)
    return c


def render_algebra_ref() -> gs.Canvas:
    c = gs.Canvas(WIDTH, HEIGHT, bg_black=False)
    c.rect(12, 12, WIDTH - 24, HEIGHT - 24, True, 3)
    c.fill_rect(12, 12, WIDTH - 24, 42, True)
    c.draw_text(28, 25, "REF 02 // COLLEGE ALGEBRA IDENTITIES", scale=2, black=False)
    c.draw_text(WIDTH - 120, 25, "X4C ED.", scale=2, black=False)

    items = (
        "SLOPE   : m = (Y2-Y1)/(X2-X1)",
        "LINE    : Y = mX + b",
        "QUAD    : X = (-b +- RT)/2a",
        "DIFF SQ : A^2 - B^2 = (A-B)(A+B)",
        "SQUARE  : (A+B)^2 = A^2+2AB+B^2",
        "EXP     : A^M * A^N = A^(M+N)",
        "LOG     : LOG(AB) = LOG A+LOG B",
        "CHANGE  : LOG_B(X) = LN X / LN B",
        "CIRCLE  : (X-H)^2+(Y-K)^2 = R^2",
    )
    y = 74
    for line in items:
        c.draw_text(28, y, line, scale=2, black=True, spacing=1)
        c.line(28, y + 22, 466, y + 22, True, 1)
        y += 38

    # Right column: parabola + unit circle diagram
    gx0, gy0, gw, gh = 500, 92, 260, 250
    c.rect(gx0 - 12, gy0 - 24, gw + 28, gh + 66, True, 2)
    c.draw_text(gx0 + 18, gy0 - 16, "PARABOLA & CIRCLE", scale=2, black=True)
    cx, cy = gx0 + 130, gy0 + 134
    # Axes
    c.line(gx0 + 10, cy, gx0 + gw - 10, cy, True, 2)
    c.line(cx, gy0 + 20, cx, gy0 + gh - 10, True, 2)
    # Unit circle
    c.circle(cx, cy, 72, True, 2, dashed=4)
    # Parabola y = k * x^2 (pointing up)
    pts = []
    for dx in range(-86, 87, 3):
        py = cy + 68 - (dx * dx) * 0.022
        if gy0 + 20 <= py <= gy0 + gh - 12:
            pts.append((cx + dx, py))
    c.polyline(pts, True, 3)
    c.fill_circle(cx, cy + 68, 4, True)
    c.draw_text(gx0 + 16, gy0 + gh + 10, "R=1  |  Y = X^2", scale=2, black=True)

    c.fill_rect(26, 420, WIDTH - 52, 34, True)
    c.draw_text_centered(430, "DISC = B^2 - 4AC   (>0:2, =0:1, <0:0)", scale=2, black=False)
    return c


def render_logic_ref() -> gs.Canvas:
    c = gs.Canvas(WIDTH, HEIGHT, bg_black=False)
    c.rect(12, 12, WIDTH - 24, HEIGHT - 24, True, 3)
    c.fill_rect(12, 12, WIDTH - 24, 42, True)
    c.draw_text(28, 25, "REF 03 // LOGIC, FALLACIES & BIASES", scale=2, black=False)
    c.draw_text(WIDTH - 120, 25, "X4C ED.", scale=2, black=False)

    items = (
        "STRAWMAN : ATTACK WEAK COPY",
        "AD HOM   : ATTACK PERSON",
        "FALSE DI : ONLY A OR B",
        "SLIPPERY : EXTREME CHAIN",
        "SUNKCST  : PAST != FUTURE",
        "CONFIRM  : SEEK AGREEING",
        "SURVIVOR : IGNORE FAILURES",
        "ANCHOR   : FIRST # BIAS",
        "BAYES    : UPDATE W/ DATA",
    )
    y = 74
    for line in items:
        c.draw_text(28, y, line, scale=2, black=True, spacing=1)
        c.line(28, y + 22, 466, y + 22, True, 1)
        y += 38

    gx0, gy0, gw, gh = 500, 92, 260, 250
    c.rect(gx0 - 12, gy0 - 24, gw + 28, gh + 66, True, 2)
    c.draw_text(gx0 + 18, gy0 - 16, "DECISION MATRIX", scale=2, black=True)
    mx, my = gx0 + gw // 2, gy0 + gh // 2 + 6
    c.line(mx, gy0 + 14, mx, gy0 + gh - 6, True, 2)
    c.line(gx0 + 6, my, gx0 + gw - 6, my, True, 2)
    c.draw_text(gx0 + 18, gy0 + 48, "1-WAY", scale=2, black=True)
    c.draw_text(gx0 + 18, gy0 + 70, "SLOW", scale=2, black=True)
    c.draw_text(mx + 18, gy0 + 48, "2-WAY", scale=2, black=True)
    c.draw_text(mx + 18, gy0 + 70, "FAST", scale=2, black=True)
    c.draw_text(gx0 + 18, my + 24, "LUCKY", scale=2, black=True)
    c.draw_text(gx0 + 18, my + 46, "RISK", scale=2, black=True)
    c.draw_text(mx + 18, my + 24, "GOOD", scale=2, black=True)
    c.draw_text(mx + 18, my + 46, "BET", scale=2, black=True)
    c.draw_text(gx0 + 16, gy0 + gh + 10, "REVERSIBLE = MOVE", scale=2, black=True)

    c.fill_rect(26, 420, WIDTH - 52, 34, True)
    c.draw_text_centered(430, "STEELMAN BEFORE YOU CRITIQUE", scale=2, black=False)
    return c


def render_field_ref() -> gs.Canvas:
    c = gs.Canvas(WIDTH, HEIGHT, bg_black=False)
    c.rect(12, 12, WIDTH - 24, HEIGHT - 24, True, 3)
    c.fill_rect(12, 12, WIDTH - 24, 42, True)
    c.draw_text(28, 25, "REF 04 // FIELD, STOIC & NATO CODES", scale=2, black=False)
    c.draw_text(WIDTH - 120, 25, "X4C ED.", scale=2, black=False)

    nato_l = (
        "A ALFA      N NOVEMBR",
        "B BRAVO     O OSCAR",
        "C CHARLIE   P PAPA",
        "D DELTA     Q QUEBEC",
        "E ECHO      R ROMEO",
        "F FOXTROT   S SIERRA",
        "G GOLF      T TANGO",
        "H HOTEL     U UNIFORM",
        "I INDIA     V VICTOR",
        "J JULIETT   W WHISKEY",
        "K KILO      X X-RAY",
        "L LIMA      Y YANKEE",
        "M MIKE      Z ZULU",
    )
    y = 70
    for line in nato_l:
        c.draw_text(28, y, line, scale=2, black=True, spacing=1)
        y += 26

    # Right column: Unit conversions & Stoic rule
    rx0, ry0, rw, rh = 492, 74, 280, 326
    c.rect(rx0, ry0, rw, rh, True, 2)
    c.draw_text(rx0 + 18, ry0 + 12, "QUICK CONVERSIONS", scale=2, black=True)
    c.line(rx0 + 10, ry0 + 34, rx0 + rw - 10, ry0 + 34, True, 1)
    convs = (
        "1 IN = 2.54 CM",
        "1 MI = 1.61 KM",
        "1 LB = 0.45 KG",
        "1 GAL = 3.79 L",
        "C = (F-32)*5/9",
        "WATER: 100C/212F",
        "",
        "STOIC 4 VIRTUES:",
        "WISDOM - COURAGE",
        "JUSTICE - TEMPER.",
    )
    cy = ry0 + 50
    for ln in convs:
        if ln:
            c.draw_text(rx0 + 16, cy, ln, scale=2, black=True)
        cy += 26

    c.fill_rect(26, 420, WIDTH - 52, 34, True)
    c.draw_text_centered(430, "CONTROL YOUR MIND, ACCEPT THE REST", scale=2, black=False)
    return c


SHEETS = (
    ("REF_MACRO", "ref_01_macro_formulas.bmp", "Macro Formulas", render_macro_ref),
    ("REF_ALGEBRA", "ref_02_algebra_identities.bmp", "Algebra Identities", render_algebra_ref),
    ("REF_LOGIC", "ref_03_logic_biases.bmp", "Logic & Biases", render_logic_ref),
    ("REF_FIELD", "ref_04_field_nato.bmp", "Field & NATO", render_field_ref),
)


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate 1-bit reference sheets for X4C Study OS.")
    parser.add_argument("--out-dir", type=Path, default=Path("tools/sim/out"))
    parser.add_argument("--header", type=Path, default=Path("tools/sim/out/refsheets_art.h"))
    args = parser.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    lines = [
        "// Auto-generated by tools/gen_refsheets.py — do not edit by hand.",
        "// Built-in 800x480 1bpp reference plates (zero-lag SD-free viewer).",
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        f"constexpr int kRefSheetCount = {len(SHEETS)};",
        "constexpr size_t kRefSheetBytes = 48000u;",
        "",
    ]
    for sym, bmp_name, label, fn in SHEETS:
        c = fn()
        data = c.to_panel_bytes(False)
        bmp_path = args.out_dir / bmp_name
        c.save_bmp(bmp_path)
        sha = hashlib.sha256(data).hexdigest()[:16]
        print(f"OK {bmp_name:30s} {c.width}x{c.height}  dark={c.dark_ratio():5.2f}%  bytes={len(data)}  sha256={sha}...")
        lines.append(f"// {label} ({len(data)} bytes)")
        lines.append(f"static constexpr uint8_t {sym}[{len(data)}] = {{")
        for i in range(0, len(data), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 16])
            comma = "," if i + 16 < len(data) else ""
            lines.append(f"    {chunk}{comma}")
        lines.append("};")
        lines.append("")
    lines.append("static constexpr const uint8_t* kRefSheetFrames[kRefSheetCount] = {")
    for sym, _, _, _ in SHEETS:
        lines.append(f"    {sym},")
    lines.append("};")
    lines.append("static constexpr const char* kRefSheetNames[kRefSheetCount] = {")
    for _, _, label, _ in SHEETS:
        lines.append(f'    "{label}",')
    lines.append("};")
    lines.append("")
    args.header.parent.mkdir(parents=True, exist_ok=True)
    args.header.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"Wrote {args.header} ({args.header.stat().st_size:,} bytes)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
