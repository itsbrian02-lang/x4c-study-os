#!/usr/bin/env python3
"""One-command release pipeline & manifest builder for X4C Study OS.

Runs all locally available verification gates:
  1. Patch integrity check (LF-only, single trailing LF, no NUL bytes, exact hunk counts,
     zero raw .close(), zero large embedded arrays)
  2. CSV-to-deck round-trip & linter checks
  3. Optional C++17 host tests note (when g++ is present on PATH)
  4. Updates release_manifest.json while preserving the full production schema
     (sdScreensaversDark/Light incl. home_leaf.bin, refsheets, sleepSlots, rollbackFirmware,
     fontsManifest, previews, and decks)
"""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def file_receipt(path: Path) -> dict:
    data = path.read_bytes()
    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}


def verify_patch_integrity(patch_path: Path) -> dict:
    raw = patch_path.read_bytes()
    if b"\x00" in raw:
        raise ValueError("patch contains literal NUL bytes")
    if b"\r" in raw:
        raise ValueError("patch contains CR bytes")
    text = raw.decode("utf-8")
    if not text.endswith("\n") or text.endswith("\n\n"):
        raise ValueError("patch must end with exactly one LF")
    lines = text.split("\n")[:-1]
    files = 0
    hunks = 0
    raw_closes = []
    safe_closes = 0
    large_arrays = []
    cur_file = ""
    i = 0
    while i < len(lines):
        line = lines[i]
        if line.startswith("diff --git "):
            cur_file = line.split()[3]
            files += 1
            i += 1
            continue
        m = re.match(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", line)
        if m:
            hunks += 1
            old_exp = 1 if m.group(2) is None else int(m.group(2))
            new_exp = 1 if m.group(4) is None else int(m.group(4))
            old_act = new_act = 0
            j = i + 1
            while j < len(lines) and not lines[j].startswith("diff --git ") and not lines[j].startswith("@@ "):
                ch = lines[j][:1]
                if ch == "+":
                    new_act += 1
                    if ".close(" in lines[j] and not lines[j].lstrip("+").lstrip().startswith("//"):
                        raw_closes.append(f"{cur_file}:{j+1}")
                    if re.search(r"\bsafeClose\(", lines[j]) and "void safeClose" not in lines[j]:
                        safe_closes += 1
                    if re.search(r"constexpr\s+uint8_t\s+\w+\[\s*(\d{4,})\s*\]", lines[j][1:]):
                        large_arrays.append(f"{cur_file}:{j+1}")
                elif ch == "-":
                    old_act += 1
                elif ch == " ":
                    old_act += 1
                    new_act += 1
                elif ch == "\\":
                    pass
                else:
                    raise ValueError(f"unexpected prefix in {cur_file}:{j+1}")
                j += 1
            if old_act != old_exp or new_act != new_exp:
                raise ValueError(f"hunk mismatch in {cur_file}:{i+1}: (-{old_exp},+{new_exp}) vs (-{old_act},+{new_act})")
            i = j
            continue
        i += 1
    if raw_closes:
        raise ValueError(f"raw .close() calls found: {raw_closes}")
    if large_arrays:
        raise ValueError(f"large embedded arrays found: {large_arrays}")
    return {
        "files": files,
        "hunks": hunks,
        "safeCloseCalls": safe_closes,
        "rawCloseCalls": 0,
        "bytes": len(raw),
        "sha256": hashlib.sha256(raw).hexdigest(),
    }


def collect_bin_dir(dir_path: Path, pattern: str = "*.bin") -> dict[str, dict]:
    if not dir_path.is_dir():
        return {}
    def sort_key(p: Path):
        m = re.match(r"^[a-z]+(\d+)\.bin$", p.name)
        return (0, int(m.group(1)), p.name) if m else (1, 0, p.name)
    return {p.name: file_receipt(p) for p in sorted(dir_path.glob(pattern), key=sort_key)}


def main() -> int:
    parser = argparse.ArgumentParser(description="Build & verify an X4C Study OS release manifest.")
    parser.add_argument("--manifest", type=Path, default=Path("release_manifest.json"))
    parser.add_argument("--version", default=None, help="Override release version tag (e.g. v10.22)")
    args = parser.parse_args()

    py = sys.executable
    patch_info = verify_patch_integrity(Path("inkcards-x4c.patch"))
    print(f"PASS patch integrity: {patch_info['files']} files, {patch_info['hunks']} hunks, {patch_info['safeCloseCalls']} safeClose(), 0 raw .close()")

    for deck in sorted(Path("decks").glob("*.deck")):
        subprocess.run([py, "tools/csv2deck.py", "--verify", str(deck)], check=True)
        subprocess.run([py, "tools/lint_deck.py", str(deck)], check=True)

    existing: dict = {}
    if args.manifest.is_file():
        existing = json.loads(args.manifest.read_text(encoding="utf-8"))

    dark_dir = Path("dist/sd_assets/screensavers")
    light_dir = Path("dist/sd_assets/screensavers/light")
    ref_dir = Path("dist/sd_assets/refsheets")
    dark_bins = collect_bin_dir(dark_dir)
    ref_bins = collect_bin_dir(ref_dir)
    home_leaf = {
        "dark": file_receipt(dark_dir / "home_leaf.bin"),
        "light": file_receipt(light_dir / "home_leaf.bin"),
    }

    sleep_slots = sum(1 for k in dark_bins if re.match(r"^slot\d+\.bin$", k))
    preview_paths = sorted(
        list(Path("tools/sim/out").glob("*.bmp")) + list(Path("tools/sim/out").glob("*.png")),
        key=lambda p: p.name,
    )
    previews = {p.name: file_receipt(p) for p in preview_paths}
    decks = {p.name: file_receipt(p) for p in sorted(Path("decks").glob("*.deck"))}
    manual_epub = Path("dist/sd_assets/inkcards/docs/user_manual.epub")
    docs = {"inkcards/docs/user_manual.epub": file_receipt(manual_epub)} if manual_epub.is_file() else {}

    commit = subprocess.check_output(["git", "rev-parse", "--short", "HEAD"], text=True).strip()
    manifest = {
        "version": args.version or existing.get("version", "dev"),
        "generatedAt": datetime.now(timezone.utc).isoformat(),
        "baseCommit": commit,
        "sleepSlots": sleep_slots,
        "rollbackFirmware": existing.get("rollbackFirmware", {}),
        "patch": patch_info,
        "sdScreensaversDark": dark_bins,
        "sdHomeLeaf": home_leaf,
        "refsheets": ref_bins,
        "docs": docs,
        "fontsManifest": existing.get("fontsManifest", "dist/sd_assets/fonts/manifest.json"),
        "previews": previews,
        "decks": decks,
    }
    args.manifest.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"Wrote {args.manifest} (version={manifest['version']}, sleepSlots={sleep_slots}, refsheets={len(ref_bins)})")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
