# X4C Study OS (`inkcards-x4-classic`) — Workspace Rules

## 1. Version Bump on Every Change (Always)
Whenever you make **any** code, asset, or doc change in this repository—even if the user does not ask—bump the patch version (`vX.Y.Z` → `vX.Y.(Z+1)`, unless minor/major is requested):
1. Update `kVersionStr` (`"vX.Y.Z"`) and `kVersionUpper` (`"VX.Y.Z"`) in `src/activities/X4cTheme.cpp`.
2. Update version strings in `USER_MANUAL.md` and `docs/QA_CHECKLIST.md`.
3. Rebuild deterministic `dist/sd_assets/inkcards/docs/user_manual.epub` (`python tools/build_manual_epub.py`) and verify matching SHA-256 across two builds >2 s apart.
4. Refresh `release_manifest.json` via `python tools/release.py --version vX.Y.Z`.
5. Commit cleanly on `main`, create annotated tag `git tag -a vX.Y.Z -m "X4C OS vX.Y.Z"`, and push `main` and `vX.Y.Z`.

## 2. Artwork Policy
- Do **not** draw complex illustrative artwork (book covers, spines, engravings, sleep plates) procedurally in C++.
- Generate distinct artwork using `image-generator`, convert to crisp 1-bit SD `.bin` plates (preserving 1-to-1 edition correspondence across matching elements such as shelf covers and spines), and keep procedural C++ strictly for UI chrome and missing-SD fallbacks.

## 3. SD Card (`D:\`), Verification Gates & Git
- Local Windows toolchain paths (usable directly even if an older shell hasn't refreshed `PATH`):
  - Host C++ & static analysis: `C:\msys64\ucrt64\bin\g++.exe` and `C:\msys64\ucrt64\bin\cppcheck.exe` (prepend `C:\msys64\ucrt64\bin` to `PATH` when running compiled host binaries).
  - PlatformIO firmware build: `C:\Users\brian\.platformio-venv\Scripts\pio.exe` with `PLATFORMIO_CORE_DIR=C:\pio` (short path avoids Windows `MAX_PATH` during `esp32-core` extraction).
- When `D:\` is mounted, sync repo-managed SD assets (`python tools/sync_x4.py --sync --sd-root D:\` and omnibus tools when relevant) without overwriting user state (`BKLD`, `RDST`, `settings.bin`, books, or decks).
- Before committing, run:
  - `python -m py_compile` across `scripts/*.py`, `tools/*.py`, `tools/sim/*.py` (expand paths in PowerShell 5.1)
  - `python scripts/test_prune_x4c_deps.py`
  - `python scripts/use_ccache.py --self-test`
  - `python tools/study_dashboard.py --self-test`
  - `python tools/test_deck_tools.py`
  - `python tools/sync_x4.py --self-test`
  - `python tools/sync_x4.py --verify --sd-root dist/sd_assets` (must exit `0`)
  - `python tools/sync_x4.py --verify --sd-root D:\` when mounted (note pre-existing `SD FONTS` warnings if `D:\Fonts` uses foldered fonts)
- When changing C++ code, also run local C++ gates:
  - `cppcheck --language=c++ --enable=warning,performance,portability --error-exitcode=1 --std=c++17 --suppress=missingIncludeSystem --suppress=missingInclude --suppress=unknownMacro -Ilib/inkcards_core -Isrc/activities/games -Itools/sim lib/inkcards_core tools/sim src/activities/games/MorningEditionUtil.h src/util/X4cStorage.cpp src/activities/X4cTheme.cpp`
  - MSYS2 `g++` `-std=c++17 -O2 -Wall -Wextra -Werror -Wshadow -Wconversion -Wsign-conversion -Wpedantic` host suites (`test_inkcards_core`, `test_storage_faults`, `test_torture_deck`, and `x4c_sim` + `tools/sim/verify_bmps.py`) using a temp scratch folder outside the repo.
  - Skip local `pio run -e x4c` during routine C++ changes (Windows LDF + Defender takes 13–25 min locally vs ~2–4 min on GitHub Actions Linux with warm `ccache`); rely on the fast (~30 s) local `cppcheck` + MSYS2 `g++ -Werror` host suites + simulator gates and only run local `pio run -e x4c` (with `PLATFORMIO_CORE_DIR=C:\pio` after checking `Get-Process pio -ErrorAction SilentlyContinue`) when the user explicitly requests a local firmware build or direct USB flash.
- On Windows PowerShell 5.1, use `;` and `$LASTEXITCODE` (never `&&`/`||` or POSIX utilities).
- After pushing, do **not** watch, poll, or wait for GitHub Actions.

## 4. Frozen On-Disk Contracts & Firmware Invariants
- Keep frozen binary/SD contracts untouched: `BKLD v2`, `RDST v3` (including byte `[5]` bit 7), `X4PR v1`, `INKR v2`, `STLG v1`, and `slot1.bin`..`slot12.bin`.
- Do **not** add legacy `highscores.sav` migration or rename `/driver/` to `/drivers/`.
- C++ invariants:
  - `-Werror` clean (`-Wconversion`, `-Wsign-conversion`, `-Wshadow`, `-Wpedantic`, `-Wunused-function`).
  - `0` raw `HalFile::close()` — use `x4c::safeClose()` only.
  - `0` stack/global buffers > 256 B.
  - `0` SD writes on page turns and `0` SD reads inside `render()`.
  - Night Ink & Paper Classic polarity safe (no double-inverts).
  - Status bars draw the right cluster before the center pill and clock so text never overlaps.
