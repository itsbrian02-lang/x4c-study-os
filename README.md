# X4C Study OS (`v14.0`)

A focused, buttons-only reading and spaced-repetition study OS for the **Xteink X4 Classic** (`ESP32-S3-N16R8`, `480×800` portrait 1-bit e-ink), built natively on **CrossPoint Reader (`a7821a29`)** with `dessen` and `freeink-sdk` tracked as git submodules.

## Features

- **Native Git Source Tree (`v14.0`)**: Firmware (`src/`, `lib/`, `platformio.ini`) builds directly from the repository root with zero patch application step.
- **Clean 6-Tile Command Home (`01..06`)**:
  - `01 BOOKS` — Unified 3D hardcover bookshelf carousel ↔ 5-tab indexed library (`RECENT` / `TITLE` / `AUTHOR` / `GENRE` / `READ`), matching `44px` header and `52px` footer, 1-tap `Index` ↔ `Shelf` switch (remembered in session RAM), clean `Back` directly to Home, `1–5*` book ratings, dynamic omnibus covers, and search across all 5 tabs.
  - `02 NEWS` — `MorningEdition` daily briefing reader (`/MorningEdition/Morning_Edition_YYYY-MM-DD.epub`) with exact-match boilerplate filtering and live Home ready dot.
  - `03 STUDY` — Pure integer SM-2 spaced-repetition flashcards with Study, Practice (non-mutating Study All), Multiple-Choice Quiz, True/False, Timed Mock Exam, Cloze deletions, and deck-only settings.
  - `04 JOURNAL` — Highlights (`/sync/highlights.md`), Field Notes (`/notes`), and Ratings & Finished Log (cached from `BookLedger` in `onEnter()`, quick open into Reader).
  - `05 STATS` — Unified 5-tab analytics dashboard (`WEEK` / `30D` / `YEAR` / `BOOKS` / `CARDS`); `Back` returns directly to the caller (`Home` or `STUDY`).
  - `06 SYSTEM` — Strictly device & files: `File Transfer`, `File Browser`, `Display & Theme`, `Reader`, `Controls`, `Sleep Art (12 Slots)`, `Clock`, `Diagnostics`, and `User Manual` (`/inkcards/docs/user_manual.epub`).
- **Quiet Inline Reader Timer & Focus Mode Hide**: Borderless top-margin `SMALL_FONT_ID` readout (`+12m` or `+12m · 1h 18m`), `orientedMarginTop = max(SETTINGS.screenMargin, lineHeight(SMALL_FONT_ID) + 6)` (no double-stacked blank band), and Focus Mode (`Hold Confirm`) reclaims the full book margin with zero timer chrome.
- **Slim 5-Action Hold-Select Quick Command Overlay**: `Toggle Night Ink`, `New Day (+1)`, `Quick Transfer`, `Full Refresh`, `Sleep Now`.
- **Zero-Loss CRC32 Storage (Formats Frozen)**:
  - `X4PR v1` (`/inkcards/state/system_prefs.rev`) — theme, refresh cadence, deck shuffle, sleep polarity mode (`CYCLE`/`PIN`), pinned slot, 12-bit sleep art mask.
  - `BKLD v2` (`/inkcards/state/books_stats.rev`) — per-book seconds, pages, progress %, `1–5*` rating, and omnibus completion bitmask.
  - `RDST v3` (`/inkcards/state/reading_stats.rev`) — lifetime totals, 7-day/30-day rolling windows, 12-month buckets, streak (with persisted unset-RTC same-day guard in byte `[5]` bit 7), and daily goal.
  - `INKR v2` (`/inkcards/state/<deckId>.rev`) — per-deck SM-2 scheduling and flags.
  - Every write uses atomic `.tmp` → read-back verify → `.bak` → `replaceFile()` with a `< 10%` battery write guard.

## Build & Verify

```bash
git clone --recurse-submodules https://github.com/itsbrian02-lang/x4c-study-os.git
cd x4c-study-os
pio run -e x4c
```

GitHub Actions (`.github/workflows/build.yml`) runs on every push and PR:
- CSV-to-deck byte-exact round-trip + strict lint across all 8 `decks/*.deck`
- `cppcheck --enable=warning,performance,portability --error-exitcode=1`
- Host unit, fault-injection, torture-deck, and simulator tests under `-Werror` + ASan/UBSan
- BMP regression gate (`tools/sim/verify_bmps.py`)
- `python3 -m py_compile scripts/*.py tools/*.py tools/sim/*.py`, `scripts/test_prune_x4c_deps.py`, `sync_x4.py --self-test`, and `sync_x4.py --verify`
- Native `pio run -e x4c` build enforcing **Flash < 75.0%** and **RAM <= 85.0%**

## Tooling

- `python tools/build_manual_epub.py` — Deterministic reproducible EPUB build of `USER_MANUAL.md`
- `python tools/build_omni_covers.py` — Auto-generate 1-bit `omni_covers/<hash>_p<part>.bmp` sub-book covers
- `python tools/sync_x4.py --verify --sd-root D:\` — SHA-256 verification of SD assets and repo manifest (fails with exit code `1` if an explicit `--sd-root` is unmounted)
- `python tools/sync_x4.py --ip <IP> --all --snapshot --sync-ratings` — Atomic Wi-Fi sync + Calibre rating push
- `python tools/release.py --version v14.0` — Native tree audit, deck verification, and `release_manifest.json` generation

## Documentation

- [USER_MANUAL.md](USER_MANUAL.md) — Complete button-only owner's guide (bundled on-device as `user_manual.epub`)
- [ARCHITECTURE.md](ARCHITECTURE.md) — Module layout, binary schemas, Night Ink polarity, and CI gates
- [docs/QA_CHECKLIST.md](docs/QA_CHECKLIST.md) — Hardware verification checklist for `v14.0`
- [dist/sd_assets/README.md](dist/sd_assets/README.md) — SD card asset directory layout
