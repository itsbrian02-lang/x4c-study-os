#!/usr/bin/env python3
"""Deck health linter & contact-sheet BMP renderer for X4C Study OS (stdlib only).

Flags:
  - Duplicate front prompts (case-insensitive)
  - Overly long front/back strings that wrap awkwardly at 480x800
  - Missing hints
  - Characters outside basic printable ASCII / common Latin punctuation

Optional --contact-sheet <out.bmp> renders up to 6 sample cards onto an
800x480 monochrome contact sheet BMP so layouts can be checked before syncing.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import csv2deck  # noqa: E402
import gen_refsheets as _gr  # noqa: E402, F401  (loads full ASCII font table)
import gen_screensavers as gs  # noqa: E402

SAFE_NON_ASCII = set("—–‘’“”×÷π€°·•éèêàáíóúñçü")


def lint_deck(path: Path, max_front: int = 120, max_back: int = 200) -> tuple[dict, list[str], list[str]]:
    info = csv2deck.verify_deck(path.read_bytes())
    errors: list[str] = []
    warnings: list[str] = []
    seen_fronts: dict[str, int] = {}

    for idx, card in enumerate(info["cards"], start=1):
        fields = card["fields"]
        front = fields.get("front", "").strip()
        back = fields.get("back", "").strip()
        hint = fields.get("hint", "").strip()

        if not front:
            errors.append(f"card {idx}: empty front")
        if not back:
            errors.append(f"card {idx}: empty back")

        key = front.lower()
        if key in seen_fronts:
            warnings.append(f"card {idx}: duplicate front (matches card {seen_fronts[key]})")
        elif key:
            seen_fronts[key] = idx

        if len(front) > max_front:
            warnings.append(f"card {idx}: front length {len(front)} > {max_front} (may crowd 480x800)")
        if len(back) > max_back:
            warnings.append(f"card {idx}: back length {len(back)} > {max_back} (may wrap off-screen)")
        if not hint:
            warnings.append(f"card {idx}: missing hint")

        for field_name, val in (("front", front), ("back", back), ("hint", hint)):
            bad = sorted({ch for ch in val if ord(ch) > 127 and ch not in SAFE_NON_ASCII})
            if bad:
                codes = ", ".join(f"U+{ord(ch):04X}" for ch in bad)
                warnings.append(f"card {idx}: {field_name} has uncommon glyph(s): {codes}")

    return info, errors, warnings


def wrap_text(text: str, max_chars: int, max_lines: int) -> list[str]:
    words = text.split()
    lines: list[str] = []
    cur = ""
    for w in words:
        cand = f"{cur} {w}".strip()
        if len(cand) <= max_chars:
            cur = cand
        else:
            if cur:
                lines.append(cur)
            cur = w[:max_chars]
            if len(lines) >= max_lines:
                break
    if cur and len(lines) < max_lines:
        lines.append(cur)
    return lines


def render_contact_sheet(info: dict, out_path: Path) -> None:
    c = gs.Canvas(800, 480, bg_black=False)
    c.rect(8, 8, 784, 464, True, 2)
    title = f"CONTACT SHEET: {str(info['name']).upper()} ({info['card_count']} CARDS)"
    c.fill_rect(8, 8, 784, 34, True)
    c.draw_text(22, 18, title[:62], scale=2, black=False, spacing=0)

    cards = info["cards"][:6]
    cols, rows = 3, 2
    cell_w, cell_h = 250, 202
    for i, card in enumerate(cards):
        col = i % cols
        row = i // cols
        x = 20 + col * (cell_w + 5)
        y = 54 + row * (cell_h + 10)
        c.rect(x, y, cell_w, cell_h, True, 2)
        c.draw_text(x + 8, y + 8, f"CARD #{i + 1}", scale=1, black=True)
        c.line(x + 6, y + 20, x + cell_w - 6, y + 20, True, 1)
        fy = y + 28
        for ln in wrap_text(card["fields"].get("front", ""), 36, 4):
            c.draw_text(x + 8, fy, ln, scale=1, black=True, spacing=0)
            fy += 12
        c.line(x + 8, y + 92, x + cell_w - 8, y + 92, True, 1)
        by = y + 102
        for ln in wrap_text(card["fields"].get("back", ""), 36, 6):
            c.draw_text(x + 8, by, ln, scale=1, black=True, spacing=0)
            by += 12
        hint = card["fields"].get("hint", "")
        if hint:
            c.draw_text(x + 8, y + cell_h - 18, ("HINT: " + hint)[:38], scale=1, black=True, spacing=0)

    c.save_bmp(out_path)
    print(f"Wrote contact sheet: {out_path} ({c.width}x{c.height}, dark={c.dark_ratio():.2f}%)")


def main() -> int:
    parser = argparse.ArgumentParser(description="Lint an InkCards .deck binary and optionally render a BMP contact sheet.")
    parser.add_argument("deck", type=Path)
    parser.add_argument("--max-front", type=int, default=120)
    parser.add_argument("--max-back", type=int, default=200)
    parser.add_argument("--contact-sheet", type=Path, default=None)
    parser.add_argument("--strict", action="store_true", help="Exit nonzero on warnings as well as errors")
    args = parser.parse_args()

    info, errors, warnings = lint_deck(args.deck, args.max_front, args.max_back)
    print(f"Lint {args.deck}: name={info['name']!r}, cards={info['card_count']}, errors={len(errors)}, warnings={len(warnings)}")
    for msg in errors:
        print(f"  ERROR: {msg}")
    for msg in warnings:
        print(f"  WARN:  {msg}")

    if args.contact_sheet:
        render_contact_sheet(info, args.contact_sheet)

    if errors or (args.strict and warnings):
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
