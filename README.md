# X4C Study OS (`v14.1`)

A focused, buttons-only reading and spaced-repetition study OS for the **Xteink X4 Classic** (`ESP32-S3-N16R8`, `480×800` portrait 1-bit e-ink), built natively on **CrossPoint Reader (`a7821a29`)** with `dessen` and `freeink-sdk` tracked as git submodules.

## Features

- **Native Git Source Tree (`v14.1`)**: Firmware (`src/`, `lib/`, `platformio.ini`) builds directly from the repository root with zero patch application step.
- **Deliberate 5-Item Editorial Home (`01..05`, Grid-Locked `480×800`)**:
  - Clean unboxed `X4C // OS` header (no floating center badge), live `HH:MM` clock, and crisp 3-segment stepped 1-bit battery meter + percentage.
  - Hard vertical hero split (`x=20..170` cover | `x=186..460` copy; lower lane strictly split `x=186..356` telemetry | `18px` gutter | `x=374..460` uniform-stroke `60m` circular goal ring).
  - `01 BOOKS` — Unified 3D hardcover bookshelf carousel ↔ 5-tab indexed library (`RECENT` / `TITLE` / `AUTHOR` / `GENRE` / `READ`), matching `44px` header and `52px` footer, 1-tap `Index` ↔ `Shelf` switch (session RAM), clean `Back` directly to Home, `1–5*` book ratings, dynamic omnibus covers, and search across all 5 tabs.
  - `02 NEWS` — `MorningEdition` daily briefing reader (`/MorningEdition/Morning_Edition_YYYY-MM-DD.epub`) with exact-match boilerplate filtering and flush-right `READY` tag.
  - `03 STUDY` — Pure integer SM-2 spaced-repetition flashcards with Study, Practice (non-mutating Study All), Multiple-Choice Quiz, True/False, Timed Mock Exam, Cloze deletions, and deck-only settings.
  - `04 STATS` — Unified 5-tab analytics dashboard (`WEEK` / `30D` / `YEAR` / `BOOKS` / `CARDS`); `Back` returns directly to caller (`Home` or `STUDY`).
  - `05 SYSTEM` — Device, files, and logs: `File Transfer`, `File Browser`, `Display & Theme`, `Reader`, `Controls`, `Sleep Art (12 Slots)`, `Clock`, `Diagnostics`, `User Manual`, `Highlights`, `Field Notes`, and `Ratings Log`.
  - Symmetric bottom band (`x=20..244` flush-right tabular `ALL-TIME` odometer | `16px` gutter | `x=260..460` centered woodcut leaf plate).
- **Reader Timer Pill & Focus Mode Hide**: Classic boxed top-right timer pill (`0m` or `12m | ~1h 18m`) with tightened `max(SETTINGS.screenMargin, lineHeight(SMALL_FONT_ID) + 10)` top margin (4px gap, no double-stacked void); Focus Mode (`Hold Confirm`) hides the pill and reclaims the full book margin.
- **Slim 5-Action Hold-Select Quick Command Overlay**: `Toggle Night Ink`, `New Day (+1)`, `Quick Transfer`, `Full Refresh`, `Sleep Now`.
- **Zero-Loss CRC32 Storage (Formats Frozen)**: `X4PR v1`, `BKLD v2`, `RDST v3`, `INKR v2` — atomic `.tmp` → read-back verify → `.bak` → `replaceFile()` with `< 10%` battery write guard.

## Build & Verify

```bash
git clone --recurse-submodules https://github.com/itsbrian02-lang/x4c-study-os.git
cd x4c-study-os
pio run -e x4c
```

## Tooling

- `python tools/build_manual_epub.py` — Deterministic reproducible EPUB build of `USER_MANUAL.md`
- `python tools/build_omni_covers.py` — Auto-generate 1-bit `omni_covers/<hash>_p<part>.bmp` sub-book covers
- `python tools/sync_x4.py --verify --sd-root D:\` — SHA-256 verification of SD assets and repo manifest (fails with exit code `1` if an explicit `--sd-root` is unmounted)
- `python tools/sync_x4.py --ip <IP> --all --snapshot --sync-ratings` — Atomic Wi-Fi sync + Calibre rating push
- `python tools/release.py --version v14.1` — Native tree audit, deck verification, and `release_manifest.json` generation

## Documentation

- [USER_MANUAL.md](USER_MANUAL.md) — Complete button-only owner's guide (bundled on-device as `user_manual.epub`)
- [ARCHITECTURE.md](ARCHITECTURE.md) — Module layout, binary schemas, Night Ink polarity, and CI gates
- [docs/QA_CHECKLIST.md](docs/QA_CHECKLIST.md) — Hardware verification checklist for `v14.1`
- [dist/sd_assets/README.md](dist/sd_assets/README.md) — SD card asset directory layout
