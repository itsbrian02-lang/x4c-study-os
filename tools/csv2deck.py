#!/usr/bin/env python3
"""Zero-dependency CSV to InkCards .deck (INKD v1) converter and verifier.

Usage:
  python3 tools/csv2deck.py input.csv -o output.deck --name "My Deck"
  python3 tools/csv2deck.py --verify decks/trivia.deck

CSV columns supported (by header name):
  front, back, pinyin, example, notes, hint, tags
Minimum required columns: front, back.
"""

from __future__ import annotations

import argparse
import csv
import os
from pathlib import Path
import struct
import sys

DECK_MAGIC = b"INKD"
DECK_VERSION = 1
DECK_FLAG_HAS_PINYIN = 1 << 0

FIELD_FRONT = 0
FIELD_BACK = 1
FIELD_PINYIN = 2
FIELD_EXAMPLE = 3
FIELD_NOTES = 4
FIELD_HINT = 5
FIELD_TAGS = 6

FIELD_COLUMNS = (
    ("front", FIELD_FRONT),
    ("back", FIELD_BACK),
    ("pinyin", FIELD_PINYIN),
    ("example", FIELD_EXAMPLE),
    ("notes", FIELD_NOTES),
    ("hint", FIELD_HINT),
    ("tags", FIELD_TAGS),
)

FIELD_NAMES = {fid: name for name, fid in FIELD_COLUMNS}


def encode_varint(value: int) -> bytes:
    if value < 0 or value > 0xFFFFFFFF:
        raise ValueError(f"varint out of uint32 range: {value}")
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def encode_string(text: str) -> bytes:
    raw = text.encode("utf-8")
    return encode_varint(len(raw)) + raw


def decode_varint(data: bytes, pos: int) -> tuple[int, int]:
    result = 0
    shift = 0
    for i in range(5):
        if pos >= len(data):
            raise ValueError(f"truncated varint at offset {pos}")
        byte = data[pos]
        pos += 1
        if i == 4 and (byte & 0xF0) != 0:
            raise ValueError(f"varint overflows uint32 at offset {pos - 1}")
        result |= (byte & 0x7F) << shift
        if (byte & 0x80) == 0:
            return result, pos
        shift += 7
    raise ValueError(f"overlong varint at offset {pos}")


def decode_string(data: bytes, pos: int) -> tuple[str, int]:
    length, pos = decode_varint(data, pos)
    if length > len(data) - pos:
        raise ValueError(f"string length {length} exceeds remaining bytes {len(data) - pos}")
    raw = data[pos : pos + length]
    return raw.decode("utf-8"), pos + length


def build_deck(
    rows: list[dict[str, str]],
    name: str,
    description: str = "",
    font_hint: str = "",
) -> bytes:
    encoded_cards: list[bytes] = []
    field_mask = 0
    flags = 0

    for idx, row in enumerate(rows, start=1):
        front_val = (row.get("front") or "").strip()
        if not front_val:
            raise ValueError(f"card {idx} has empty 'front' field")
        fields: list[tuple[int, str]] = []
        for col, fid in FIELD_COLUMNS:
            val = (row.get(col) or "").strip()
            if val:
                fields.append((fid, val))
                field_mask |= 1 << fid
                if fid == FIELD_PINYIN:
                    flags |= DECK_FLAG_HAS_PINYIN

        card_buf = bytearray()
        card_buf += struct.pack("<IB", idx, len(fields))
        for fid, val in fields:
            card_buf.append(fid)
            card_buf += encode_string(val)
        encoded_cards.append(bytes(card_buf))

    meta = encode_string(name) + encode_string(description) + encode_string(font_hint)
    fixed_header_size = 4 + 1 + 1 + 2 + 4 + 4 + 4
    offset_table_pos = fixed_header_size + len(meta)
    card_data_pos = offset_table_pos + len(encoded_cards) * 4

    offsets: list[int] = []
    cursor = card_data_pos
    for card_bytes in encoded_cards:
        offsets.append(cursor)
        cursor += len(card_bytes)

    header = DECK_MAGIC + struct.pack(
        "<BBHIII",
        DECK_VERSION,
        flags,
        field_mask,
        len(encoded_cards),
        offset_table_pos,
        card_data_pos,
    )
    offset_table = struct.pack(f"<{len(offsets)}I", *offsets) if offsets else b""
    return header + meta + offset_table + b"".join(encoded_cards)


def verify_deck(data: bytes) -> dict[str, object]:
    if len(data) < 20:
        raise ValueError(f"file too short ({len(data)} bytes)")
    if data[:4] != DECK_MAGIC:
        raise ValueError(f"bad magic: {data[:4]!r}")

    version, flags, field_mask, card_count, offset_table_pos, card_data_pos = struct.unpack_from(
        "<BBHIII", data, 4
    )
    if version != DECK_VERSION:
        raise ValueError(f"unsupported version: {version}")
    if (flags & ~DECK_FLAG_HAS_PINYIN) != 0:
        raise ValueError(f"unsupported header flags: 0x{flags:02x}")

    pos = 20
    name, pos = decode_string(data, pos)
    description, pos = decode_string(data, pos)
    font_hint, pos = decode_string(data, pos)

    if pos != offset_table_pos:
        raise ValueError(f"offsetTablePos mismatch: header={offset_table_pos}, actual={pos}")
    remaining = len(data) - offset_table_pos
    if card_count > remaining // 4:
        raise ValueError("offset table overflows file")

    offsets = list(struct.unpack_from(f"<{card_count}I", data, offset_table_pos))
    expected_data_pos = offset_table_pos + card_count * 4
    if card_data_pos != expected_data_pos:
        raise ValueError(f"cardDataPos mismatch: header={card_data_pos}, expected={expected_data_pos}")

    cards: list[dict[str, object]] = []
    seen_ids: set[int] = set()
    computed_mask = 0
    end_pos = card_data_pos
    for i, off in enumerate(offsets):
        if off < card_data_pos or off >= len(data):
            raise ValueError(f"card {i} offset {off} out of bounds [{card_data_pos}, {len(data)})")
        if off != end_pos:
            raise ValueError(f"card {i} non-contiguous offset: expected {end_pos}, got {off}")
        if off + 5 > len(data):
            raise ValueError(f"card {i} truncated header")
        card_id, field_count = struct.unpack_from("<IB", data, off)
        if card_id == 0 or card_id in seen_ids:
            raise ValueError(f"card {i} invalid or duplicate card_id: {card_id}")
        seen_ids.add(card_id)
        cpos = off + 5
        fields: dict[str, str] = {}
        seen_fids: set[int] = set()
        for _ in range(field_count):
            if cpos >= len(data):
                raise ValueError(f"card {i} truncated field type")
            fid = data[cpos]
            cpos += 1
            if fid in seen_fids:
                raise ValueError(f"card {i} duplicate field id {fid}")
            seen_fids.add(fid)
            if fid <= FIELD_TAGS:
                computed_mask |= 1 << fid
            val, cpos = decode_string(data, cpos)
            fields[FIELD_NAMES.get(fid, f"unknown_{fid}")] = val
        if not fields.get("front", "").strip():
            raise ValueError(f"card {i} (id={card_id}) missing non-empty 'front' field")
        cards.append({"id": card_id, "fields": fields})
        end_pos = cpos

    if field_mask != computed_mask:
        raise ValueError(f"field_mask mismatch: header=0x{field_mask:04x}, computed=0x{computed_mask:04x}")
    if end_pos != len(data):
        raise ValueError(f"trailing bytes: parsed {end_pos} of {len(data)} bytes")

    return {
        "name": name,
        "description": description,
        "font_hint": font_hint,
        "flags": flags,
        "field_mask": field_mask,
        "card_count": card_count,
        "offset_table_pos": offset_table_pos,
        "card_data_pos": card_data_pos,
        "offsets": offsets,
        "cards": cards,
    }


def read_csv_rows(csv_path: Path) -> list[dict[str, str]]:
    with csv_path.open("r", encoding="utf-8-sig", newline="") as fh:
        reader = csv.DictReader(fh)
        if not reader.fieldnames:
            raise ValueError("CSV file has no header row")
        normalized_names = {name.strip().lower(): name for name in reader.fieldnames if name}
        if "front" not in normalized_names or "back" not in normalized_names:
            raise ValueError("CSV must contain 'front' and 'back' columns")
        rows: list[dict[str, str]] = []
        for raw_row in reader:
            row = {k.strip().lower(): (v or "") for k, v in raw_row.items() if k}
            if row.get("front", "").strip() or row.get("back", "").strip():
                rows.append(row)
        return rows


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Convert CSV to InkCards .deck (INKD v1) or verify a .deck file.")
    parser.add_argument("input", type=Path, help="Input .csv file (or .deck file when --verify is set)")
    parser.add_argument("-o", "--output", type=Path, help="Output .deck file path")
    parser.add_argument("--name", default=None, help="Deck display name (defaults to input filename stem)")
    parser.add_argument("--description", default="", help="Optional deck description")
    parser.add_argument("--font-hint", default="", help="Optional font hint string")
    parser.add_argument("--verify", action="store_true", help="Verify an existing .deck file and exit")
    args = parser.parse_args(argv)

    if args.verify:
        data = args.input.read_bytes()
        info = verify_deck(data)
        print(
            f"OK: {args.input} ({len(data)} bytes) name={info['name']!r} "
            f"cards={info['card_count']} fieldMask=0x{info['field_mask']:04x} "
            f"offsets={info['offsets']}"
        )
        return 0

    if not args.output:
        parser.error("-o/--output is required when converting CSV to .deck")

    rows = read_csv_rows(args.input)
    name = args.name if args.name is not None else args.input.stem
    deck_bytes = build_deck(rows, name=name, description=args.description, font_hint=args.font_hint)
    # Always self-verify before writing.
    verify_deck(deck_bytes)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = args.output.with_suffix(args.output.suffix + ".tmp")
    tmp_path.write_bytes(deck_bytes)
    os.replace(tmp_path, args.output)
    print(f"Wrote {args.output} ({len(deck_bytes)} bytes, {len(rows)} cards)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:  # pragma: no cover
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
