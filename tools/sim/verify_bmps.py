#!/usr/bin/env python3
"""Automated visual regression & baseline verifier for X4C simulator & asset BMPs."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import struct
import sys

SIM_FILES = (
    "01_home.bmp",
    "02_inkcards_front.bmp",
    "03_inkcards_back.bmp",
    "04_stats_cards.bmp",
)

WIDTH = 480
HEIGHT = 800
HEADER_SIZE = 54
MIN_DARK_PCT = 0.5
MAX_DARK_PCT = 60.0
DARK_PCT_TOLERANCE = 0.15


def inspect_bmp(path: Path, exp_w: int = WIDTH, exp_h: int = HEIGHT) -> tuple[int, float, str]:
    data = path.read_bytes()
    payload_size = exp_w * exp_h * 3
    exp_file_size = HEADER_SIZE + payload_size
    if len(data) != exp_file_size:
        raise ValueError(f"{path.name}: size {len(data)} != {exp_file_size}")
    if data[:2] != b"BM":
        raise ValueError(f"{path.name}: bad signature {data[:2]!r}")

    file_size, _, _, offset = struct.unpack_from("<IHHI", data, 2)
    if file_size != exp_file_size or offset != HEADER_SIZE:
        raise ValueError(f"{path.name}: bad header size/offset ({file_size}, {offset})")

    hdr_size, width, height, planes, bpp, compression, img_size = struct.unpack_from(
        "<IiiHHII", data, 14
    )
    if (hdr_size, width, height, planes, bpp, compression, img_size) != (
        40,
        exp_w,
        exp_h,
        1,
        24,
        0,
        payload_size,
    ):
        raise ValueError(
            f"{path.name}: unexpected DIB header "
            f"({hdr_size}, {width}x{height}, planes={planes}, bpp={bpp}, comp={compression}, img={img_size})"
        )

    payload = data[HEADER_SIZE:]
    # Use perceptual RGB luminance (BMP pixel order is BGR).
    dark_pixels = 0
    for i in range(0, payload_size, 3):
        b = payload[i]
        g = payload[i + 1]
        r = payload[i + 2]
        lum = 0.299 * r + 0.587 * g + 0.114 * b
        if lum < 128.0:
            dark_pixels += 1
    dark_pct = (dark_pixels * 100.0) / (exp_w * exp_h)
    digest = hashlib.sha256(payload).hexdigest()
    return len(data), dark_pct, digest


def verify_baselines(base_dir: Path, baselines_path: Path) -> int:
    data = json.loads(baselines_path.read_text(encoding="utf-8"))
    if not isinstance(data, dict) or not data:
        raise ValueError(f"invalid baselines file: {baselines_path}")
    checked = 0
    for rel, spec in sorted(data.items()):
        p = base_dir / rel
        if not p.is_file():
            raise FileNotFoundError(f"missing baseline BMP: {p}")
        size, dark_pct, sha256_hex = inspect_bmp(p, int(spec["width"]), int(spec["height"]))
        if int(spec["bpp"]) != 24 or size != int(spec["bytes"]):
            raise ValueError(f"{rel}: size/bpp mismatch ({size} vs {spec['bytes']})")
        exp_dark = float(spec["darkPct"])
        if abs(dark_pct - exp_dark) > DARK_PCT_TOLERANCE:
            raise ValueError(f"{rel}: darkPct {dark_pct:.2f}% outside baseline {exp_dark:.2f}% +/- {DARK_PCT_TOLERANCE}%")
        exp_sha = str(spec["payloadSha256"])
        if sha256_hex != exp_sha:
            raise ValueError(f"{rel}: payload SHA-256 mismatch ({sha256_hex} != {exp_sha})")
        print(f"  PASS baseline {rel:38s} dark={dark_pct:5.2f}%")
        checked += 1
    return checked


def main() -> int:
    args = sys.argv[1:]
    if "--baselines" in args:
        idx = args.index("--baselines")
        base_dir = Path(args[idx + 1]) if idx + 1 < len(args) else Path("tools/sim/out")
        baselines_path = Path("tools/sim/baselines.json")
        n = verify_baselines(base_dir, baselines_path)
        print(f"ALL {n} BASELINE BMPS MATCHED {baselines_path}")
        return 0

    out_dir = Path(args[0]) if args else Path("tools/sim/out")
    print(f"Verifying simulator BMP snapshots in {out_dir}:")
    for name in SIM_FILES:
        bmp_path = out_dir / name
        if not bmp_path.is_file():
            raise FileNotFoundError(f"missing expected snapshot: {bmp_path}")
        _, dark_pct, sha256_hex = inspect_bmp(bmp_path, WIDTH, HEIGHT)
        if not (MIN_DARK_PCT <= dark_pct <= MAX_DARK_PCT):
            raise ValueError(
                f"{name}: dark pixel ratio {dark_pct:.2f}% outside [{MIN_DARK_PCT}%, {MAX_DARK_PCT}%]"
            )
        print(f"  PASS {name:22s} dark={dark_pct:5.2f}%  payload_sha256={sha256_hex}")

    baselines_path = Path("tools/sim/baselines.json")
    asset_dir = Path("tools/sim/out")
    if baselines_path.is_file() and (asset_dir / "contact_macro.bmp").is_file():
        n = verify_baselines(asset_dir, baselines_path)
        print(f"ALL {n} ASSET BASELINES MATCHED {baselines_path}")
    print("ALL 4 SIMULATOR BMPS PASSED VISUAL REGRESSION GATE")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
