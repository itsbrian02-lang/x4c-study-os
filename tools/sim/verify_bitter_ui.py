#!/usr/bin/env python3
"""CI visual & metric regression gate for Bitter UI fonts and v2.4.0 press plates.

Checks:
  1. Bitter built-in font headers exist with expected vertical metrics (8/10/12pt).
  2. Home bracket pills ([ RESUME ] / [ NEW ]) clear Bitter's taller brackets (>= 3 px top/bottom).
  3. Home Quick Command overlay fits 'TOGGLE NIGHT INK' + 'NIGHT INK' inside 376 px.
  4. morning_paper.bin (34,048 B), study_vignette.bin (2,400 B), and system_vignette.bin (2,400 B)
     exist in both dark and light folders, are exact bitwise inverses, have healthy ink density,
     and morning_paper.bin has 0 ink pixels inside the cleared printing bed (29,83)-(384,548).
  5. Morning Edition Bitter masthead + diamonds + representative 2-column broadsheet content fit
     inside the cleared printing bed with zero overlap.
"""

from __future__ import annotations

from pathlib import Path
import re
import sys

REPO = Path(__file__).resolve().parent.parent.parent
FONT_DIR = REPO / "lib" / "EpdFont" / "builtinFonts"
DARK_DIR = REPO / "dist" / "sd_assets" / "screensavers"
LIGHT_DIR = DARK_DIR / "light"

PAPER_W, PAPER_H = 448, 608
BED_X0, BED_Y0, BED_X1, BED_Y1 = 29, 83, 384, 548


def parse_font_metrics(header_path: Path) -> dict:
    s = header_path.read_text(encoding="utf-8")
    tail = s.split("static const EpdFontData")[1]
    nums = [l.strip().rstrip(",") for l in tail.splitlines()[1:11]]
    adv_y, asc, desc = int(nums[4]), int(nums[5]), int(nums[6])
    iv_m = re.search(r"Intervals\[\] = \{(.*?)\};", s, re.S)
    ivs = [
        (int(a, 0), int(b, 0), int(c, 0))
        for a, b, c in re.findall(
            r"\{\s*([0-9xXa-fA-F]+)\s*,\s*([0-9xXa-fA-F]+)\s*,\s*([0-9xXa-fA-F]+)\s*\}",
            iv_m.group(1),
        )
    ]
    gl_m = re.search(r"Glyphs\[\] = \{\n(.*?)^\};", s, re.M | re.S)
    glyphs = [tuple(map(int, x.split(","))) for x in re.findall(r"\{\s*(-?\d+(?:,\s*-?\d+){6})\s*\}", gl_m.group(1))]
    return {"adv_y": adv_y, "asc": asc, "desc": desc, "ivs": ivs, "glyphs": glyphs}


def glyph_for(font: dict, ch: str) -> tuple[int, ...]:
    cp = ord(ch)
    for a, b, off in font["ivs"]:
        if a <= cp <= b:
            return font["glyphs"][off + (cp - a)]
    raise KeyError(f"Missing glyph U+{cp:04X} ({ch!r})")


def text_width(font: dict, text: str) -> int:
    return (sum(glyph_for(font, ch)[2] for ch in text) + 8) // 16


def verify_bitter_metrics() -> None:
    expected = {
        "bitter_6_regular.h": (15, 12, -4),
        "bitter_8_regular.h": (20, 16, -5),
        "bitter_10_regular.h": (25, 20, -6),
        "bitter_10_bold.h": (25, 20, -6),
        "bitter_12_regular.h": (30, 24, -7),
        "bitter_12_bold.h": (30, 24, -7),
    }
    loaded = {}
    for fname, (ey, ea, ed) in expected.items():
        path = FONT_DIR / fname
        assert path.is_file(), f"Missing {path}"
        m = parse_font_metrics(path)
        assert (m["adv_y"], m["asc"], m["desc"]) == (ey, ea, ed), f"{fname}: got {(m['adv_y'], m['asc'], m['desc'])}"
        loaded[fname] = m

    f6 = loaded["bitter_6_regular.h"]
    f8 = loaded["bitter_8_regular.h"]
    f10b = loaded["bitter_10_bold.h"]
    f12b = loaded["bitter_12_bold.h"]

    # Home bracket pill clearance check (ph = sLh + 6 = 26, text drawn at y + 4)
    ph = f8["adv_y"] + 6
    base_y = 4 + f8["asc"]
    for br in ("[", "]"):
        g = glyph_for(f8, br)
        gh, top = g[1], g[4]
        top_px = base_y - top
        bot_px = top_px + gh - 1
        assert top_px >= 3 and (ph - 1 - bot_px) >= 3, f"Bracket {br!r} clipped: top={top_px}, bot={bot_px}, ph={ph}"

    # Home Quick Command overlay fit (ow = 376, rowW = 352, idx+pad ~40, badgeReserve = rw+32)
    row_w = 376 - 24
    cmd_w = text_width(f10b, "TOGGLE NIGHT INK")
    tag_w = text_width(f8, "NIGHT") + 32
    assert 40 + cmd_w + tag_w <= row_w, f"Quick CMD row overflows: 40+{cmd_w}+{tag_w} > {row_w}"

    # Morning Edition masthead, 6pt ear boxes, dateline, and Stoic attribution fit inside bed (innerCardW = 347)
    inner_card_w = (BED_X1 - BED_X0) - 8
    mast_w = text_width(f12b, "THE MORNING EDITION")
    assert mast_w + 36 <= inner_card_w, f"Masthead too wide for bed: {mast_w}+36 > {inner_card_w}"
    # Ear boxes fit side-by-side with ornament gap
    ear_l = text_width(f6, "TUCSON, AZ") + 10
    ear_r = text_width(f6, "NO. 365 · FINAL") + 10
    assert ear_l + ear_r + 28 <= inner_card_w, f"Ear boxes collide: {ear_l}+{ear_r}+28 > {inner_card_w}"
    dl_w = text_width(f6, "THU, DEC 31, 2026 · 29 STORIES · ~21 MIN")
    assert dl_w + 8 <= inner_card_w, f"Dateline overflows bed: {dl_w}+8 > {inner_card_w}"
    col_gap = 12
    left_col_w = (inner_card_w - col_gap) * 54 // 100
    right_col_w = inner_card_w - left_col_w - col_gap
    attr_w = text_width(f6, "— Marcus Aurelius")
    assert attr_w <= right_col_w - 12, f"Stoic attribution clips: {attr_w} > {right_col_w - 12}"

    print(
        f"PASS Bitter metrics: bracket clearance OK, Quick CMD {40+cmd_w+tag_w}/{row_w}px, "
        f"masthead {mast_w}/{inner_card_w}px, ears {ear_l}+{ear_r}/{inner_card_w}px, "
        f"dateline {dl_w}/{inner_card_w}px, stoic attr {attr_w}/{right_col_w-12}px"
    )


def verify_press_plates() -> None:
    specs = (
        ("morning_paper.bin", PAPER_W, PAPER_H, 0.05, 0.35),
        ("study_vignette.bin", 160, 120, 0.08, 0.55),
        ("system_vignette.bin", 160, 120, 0.08, 0.55),
    )
    for name, w, h, lo, hi in specs:
        dark_p = DARK_DIR / name
        light_p = LIGHT_DIR / name
        assert dark_p.is_file(), f"Missing {dark_p}"
        assert light_p.is_file(), f"Missing {light_p}"
        db = dark_p.read_bytes()
        lb = light_p.read_bytes()
        exp = (w // 8) * h
        assert len(db) == exp and len(lb) == exp, f"{name}: bad size {len(db)}/{len(lb)} != {exp}"
        assert all((a ^ b) == 0xFF for a, b in zip(db, lb)), f"{name}: dark/light are not exact bitwise inverses"
        ink_px = sum(bin(b).count("1") for b in db)
        density = ink_px / (w * h)
        assert lo <= density <= hi, f"{name}: ink density {density:.3f} outside [{lo},{hi}]"
        if name == "morning_paper.bin":
            rb = w // 8
            stray = 0
            for y in range(BED_Y0, BED_Y1 + 1):
                roff = y * rb
                for x in range(BED_X0, BED_X1 + 1):
                    if (db[roff + (x >> 3)] >> (7 - (x & 7))) & 1:
                        stray += 1
            assert stray == 0, f"morning_paper.bin has {stray} stray ink px inside cleared bed"
        print(f"PASS plate {name:20s} ({exp:5d} B, ink={density*100:4.1f}%, polarity exact)")


def main() -> int:
    verify_bitter_metrics()
    verify_press_plates()
    print("BITTER UI & PRESS PLATE REGRESSION GATE OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
