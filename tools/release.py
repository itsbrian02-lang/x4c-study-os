#!/usr/bin/env python3
"""One-command release pipeline & manifest builder for X4C Study OS (native git source tree).

Runs all locally available verification gates:
  1. Native source-tree integrity audit (shared with tools/sync_x4.py):
     0 raw HalFile::close(), 0 NUL bytes, 0 stack/global buffers > 256 B, 0 dead game hooks
  2. CSV-to-deck round-trip & strict linter checks across all decks/*.deck
  3. Updates release_manifest.json with sourceAudit, SD assets, docs, previews, and decks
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

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sync_x4  # noqa: E402


def file_receipt(path: Path) -> dict:
    data = path.read_bytes()
    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}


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
    parser.add_argument("--version", default=None, help="Override release version tag (e.g. v13.0)")
    args = parser.parse_args()

    py = sys.executable
    audit = sync_x4.audit_native_tree(Path("."))
    print(
        f"PASS native source audit: {audit['filesScanned']} files, "
        f"{audit['safeCloseCalls']} safeClose(), 0 raw .close(), 0 large buffers, 0 dead hooks"
    )

    for deck in sorted(Path("decks").glob("*.deck")):
        subprocess.run([py, "tools/csv2deck.py", "--verify", str(deck)], check=True)
        subprocess.run([py, "tools/lint_deck.py", "--strict", str(deck)], check=True)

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
    if sleep_slots != 12:
        raise RuntimeError(f"Expected 12 sleep slots in {dark_dir}, found {sleep_slots}")
    if len(ref_bins) != 4:
        raise RuntimeError(f"Expected 4 refsheets in {ref_dir}, found {len(ref_bins)}")
    if home_leaf["dark"]["bytes"] != 7952 or home_leaf["light"]["bytes"] != 7952:
        raise RuntimeError(f"Unexpected home_leaf.bin size: {home_leaf}")
    preview_paths = sorted(
        list(Path("tools/sim/out").glob("*.bmp")) + list(Path("tools/sim/out").glob("*.png")),
        key=lambda p: p.name,
    )
    previews = {p.name: file_receipt(p) for p in preview_paths}
    decks = {p.name: file_receipt(p) for p in sorted(Path("decks").glob("*.deck"))}
    if len(decks) != 8:
        raise RuntimeError(f"Expected 8 decks, found {len(decks)}")
    manual_epub = Path("dist/sd_assets/inkcards/docs/user_manual.epub")
    docs = {"inkcards/docs/user_manual.epub": file_receipt(manual_epub)} if manual_epub.is_file() else {}
    if not docs:
        raise RuntimeError(f"Missing required manual EPUB: {manual_epub}")

    commit = subprocess.check_output(["git", "rev-parse", "--short", "HEAD"], text=True).strip()
    rollback = existing.get("rollbackFirmware", {})
    if isinstance(rollback, dict) and rollback.get("runUrl") and "itsbrian02-lang/x4c-study-os" not in str(rollback.get("runUrl")):
        rollback = {}

    manifest = {
        "version": args.version or existing.get("version", "dev"),
        "generatedAt": datetime.now(timezone.utc).isoformat(),
        "baseCommit": commit,
        "sleepSlots": sleep_slots,
        "rollbackFirmware": rollback,
        "sourceAudit": audit,
        "sdScreensaversDark": dark_bins,
        "sdHomeLeaf": home_leaf,
        "refsheets": ref_bins,
        "docs": docs,
        "fontsManifest": existing.get("fontsManifest", "dist/sd_assets/fonts/manifest.json"),
        "previews": previews,
        "decks": decks,
    }
    sync_x4.atomic_write_text(args.manifest, json.dumps(manifest, indent=2) + "\n")
    fonts_manifest_path = Path(manifest["fontsManifest"])
    if fonts_manifest_path.is_file():
        fm = json.loads(fonts_manifest_path.read_text(encoding="utf-8"))
        if isinstance(fm, dict) and fm.get("version") != manifest["version"]:
            fm["version"] = manifest["version"]
            sync_x4.atomic_write_text(fonts_manifest_path, json.dumps(fm, indent=2) + "\n")
    if sync_x4.verify_repo_integrity(args.manifest, Path(".")) != 0:
        raise RuntimeError(f"Manifest self-verification failed for {args.manifest}")
    print(f"Wrote {args.manifest} (version={manifest['version']}, sleepSlots={sleep_slots}, refsheets={len(ref_bins)})")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
