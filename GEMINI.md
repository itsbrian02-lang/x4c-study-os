# X4C Study OS (`inkcards-x4-classic`) — Workspace Rules

## 1. Version Bump on Every Change (Always)
Whenever you make **any** code, asset, or doc change in this repository—even if the user does not ask—bump the patch version (`vX.Y.Z` → `vX.Y.(Z+1)`, unless minor/major is requested):
1. Update `kVersionStr` (`"vX.Y.Z"`) and `kVersionUpper` (`"VX.Y.Z"`) in `src/activities/X4cTheme.h`.
2. Update version strings in `USER_MANUAL.md` and `docs/QA_CHECKLIST.md`.
3. Rebuild deterministic `dist/sd_assets/inkcards/docs/user_manual.epub` (`python tools/build_manual_epub.py`) and verify matching SHA-256 across two builds >2 s apart.
4. Refresh `release_manifest.json` via `python tools/release.py --version vX.Y.Z`.
5. Commit cleanly on `main`, create annotated tag `git tag -a vX.Y.Z -m "X4C OS vX.Y.Z"`, and push `main` and `vX.Y.Z`.

## 2. Artwork Policy
- Do **not** draw complex illustrative artwork (book covers, spines, engravings, sleep plates) procedurally in C++.
- Generate distinct artwork using `image-generator`, convert to crisp 1-bit SD `.bin` plates (preserving 1-to-1 edition correspondence across matching elements such as shelf covers and spines), and keep procedural C++ strictly for UI chrome and missing-SD fallbacks.

## 3. SD Card (`D:\`), Verification Gates & Git
- When `D:\` is mounted, sync repo-managed SD assets (`python tools/sync_x4.py --sync --sd-root D:\` and omnibus tools when relevant) without overwriting user state (`BKLD`, `RDST`, `settings.bin`, books, or decks).
- Before committing, run:
  - `python -m py_compile` across `scripts/*.py`, `tools/*.py`, `tools/sim/*.py` (expand paths in PowerShell 5.1)
  - `python scripts/test_prune_x4c_deps.py`
  - `python tools/sync_x4.py --self-test`
  - `python tools/sync_x4.py --verify --sd-root dist/sd_assets` (must exit `0`)
  - `python tools/sync_x4.py --verify --sd-root D:\` when mounted (note pre-existing `SD FONTS` warnings if `D:\Fonts` uses foldered fonts)
- On Windows PowerShell 5.1, use `;` and `$LASTEXITCODE` (never `&&`/`||` or POSIX utilities).
- After pushing, do **not** watch, poll, or wait for GitHub Actions. Note if no local C++ compiler (`pio`/`g++`) is in `PATH`.

## 4. Frozen On-Disk Contracts & Firmware Invariants
- Keep frozen binary/SD contracts untouched: `BKLD v2`, `RDST v3` (including byte `[5]` bit 7), `X4PR v1`, `INKR v2`, and `slot1.bin`..`slot12.bin`.
- Do **not** add legacy `highscores.sav` migration or rename `/driver/` to `/drivers/`.
- C++ invariants:
  - `-Werror` clean (`-Wconversion`, `-Wsign-conversion`, `-Wshadow`, `-Wpedantic`, `-Wunused-function`).
  - `0` raw `HalFile::close()` — use `x4c::safeClose()` only.
  - `0` stack/global buffers > 256 B.
  - `0` SD writes on page turns and `0` SD reads inside `render()`.
  - Night Ink & Paper Classic polarity safe (no double-inverts).
  - Status bars draw the right cluster before the center pill and clock so text never overlaps.
