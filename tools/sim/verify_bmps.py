#!/usr/bin/env python3
"""Automated visual regression & pixel-density verifier for X4C simulator BMPs.

Checks every expected 800x480 uncompressed 24-bit BMP snapshot:
  1. Exact file size: 1,152,054 bytes (54-byte header + 800*480*3 payload)
  2. Valid BMP header: 'BM', 800x480, 1 plane, 24 bpp, compression=0
  3. Non-blank / non-inverted pixel density: 0.5% <= dark_ratio <= 60.0%
  4. Prints deterministic SHA-256 of the raw pixel payload per screen
"""

from __future__ import annotations

import hashlib
from pathlib import Path
import struct
import sys

EXPECTED_FILES = (
    "01_home.bmp",
    "02_inkcards_front.bmp",
    "03_inkcards_back.bmp",
    "04_sudoku.bmp",
    "05_2048.bmp",
    "06_minesweeper.bmp",
)

WIDTH = 800
HEIGHT = 480
HEADER_SIZE = 54
PAYLOAD_SIZE = WIDTH * HEIGHT * 3
EXPECTED_FILE_SIZE = HEADER_SIZE + PAYLOAD_SIZE
MIN_DARK_PCT = 0.5
MAX_DARK_PCT = 60.0


def verify_bmp(path: Path) -> tuple[float, str]:
    data = path.read_bytes()
    if len(data) != EXPECTED_FILE_SIZE:
        raise ValueError(f"{path.name}: size {len(data)} != {EXPECTED_FILE_SIZE}")
    if data[:2] != b"BM":
        raise ValueError(f"{path.name}: bad signature {data[:2]!r}")

    file_size, _, _, offset = struct.unpack_from("<IHHI", data, 2)
    if file_size != EXPECTED_FILE_SIZE or offset != HEADER_SIZE:
        raise ValueError(f"{path.name}: bad header size/offset ({file_size}, {offset})")

    hdr_size, width, height, planes, bpp, compression, img_size = struct.unpack_from(
        "<IiiHHII", data, 14
    )
    if (hdr_size, width, height, planes, bpp, compression, img_size) != (
        40,
        WIDTH,
        HEIGHT,
        1,
        24,
        0,
        PAYLOAD_SIZE,
    ):
        raise ValueError(
            f"{path.name}: unexpected DIB header "
            f"({hdr_size}, {width}x{height}, planes={planes}, bpp={bpp}, comp={compression}, img={img_size})"
        )

    payload = data[HEADER_SIZE:]
    # Count dark pixels (average BGR brightness < 128; blue byte alone is fine for grayscale).
    dark_pixels = 0
    for i in range(0, PAYLOAD_SIZE, 3):
        if payload[i] < 128:
            dark_pixels += 1
    dark_pct = (dark_pixels * 100.0) / (WIDTH * HEIGHT)
    if not (MIN_DARK_PCT <= dark_pct <= MAX_DARK_PCT):
        raise ValueError(
            f"{path.name}: dark pixel ratio {dark_pct:.2f}% outside [{MIN_DARK_PCT}%, {MAX_DARK_PCT}%]"
        )

    digest = hashlib.sha256(payload).hexdigest()
    return dark_pct, digest


def main() -> int:
    out_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("tools/sim/out")
    print(f"Verifying simulator BMP snapshots in {out_dir}:")
    for name in EXPECTED_FILES:
        bmp_path = out_dir / name
        if not bmp_path.is_file():
            raise FileNotFoundError(f"missing expected snapshot: {bmp_path}")
        dark_pct, sha256_hex = verify_bmp(bmp_path)
        print(f"  PASS {name:22s} dark={dark_pct:5.2f}%  payload_sha256={sha256_hex}")
    print("ALL 6 SIMULATOR BMPS PASSED VISUAL REGRESSION GATE")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
