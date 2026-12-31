# X4C Study OS (`v2.6.3`)

A focused, buttons-only reading and spaced-repetition operating system for the **Xteink X4 Classic** (`ESP32-S3-N16R8`, `480×800` portrait 1-bit e-ink).

This repository contains the native firmware source tree. It is built directly over pinned **CrossPoint Reader** (`a7821a29aa61677a0a768dd84dfc60a0404b74ff`) code, with `dessen` and `freeink-sdk` tracked as git submodules.

## Current Features

- **Native Firmware Tree:** `src/`, `lib/`, `platformio.ini`, and generated assets build directly from the repository root.
- **Editorial 5-Item Home:** `01 BOOKS`, `02 NEWS`, `03 STUDY`, `04 STATS`, and `05 SYSTEM`, with a live clock, battery, reading streak, active-book hero, daily goal ring, all-time stats, and Quick Commands.
- **Books and Reading:** 3D hardcover shelf, 5-tab library (`RECENT` / `TITLE` / `AUTHOR` / `GENRE` / `READ`), ratings, per-volume omnibus progress, EPUB reader, and reader Focus Mode.
- **Morning Edition:** Daily `/MorningEdition/Morning_Edition_YYYY-MM-DD.epub` briefings with an engraved broadsheet plate and archived issues.
- **Study:** Pure-integer SM-2 spaced repetition, practice, multiple-choice quiz, true/false, timed mock exam, multi-cloze cards, flags, leeches, and suspended-card queues across 8 bundled decks.
- **Analytics:** Live `WEEK`, `30D`, `YEAR`, `BOOKS`, and `CARDS` tabs.
- **System:** File transfer/browser, display and theme, reader and control settings, 12-slot sleep art, clock, diagnostics, user manual, highlights, field notes, and ratings.
- **Frozen CRC32 Storage:** `X4PR v1`, `BKLD v2`, `RDST v3`, `INKR v2`, and `STLG v1` use atomic verified writes and backup recovery.
- **SD and Desktop Tools:** Wi-Fi/SD sync, deterministic EPUB builds, omnibus cover generation, deck tooling, simulator checks, dashboards, and release manifests.

## Build

```bash
git clone --recurse-submodules https://github.com/itsbrian02-lang/x4c-study-os.git
cd x4c-study-os
pio run -e x4c
```

## Verify

```bash
python -m py_compile scripts/*.py tools/*.py tools/sim/*.py
python scripts/test_prune_x4c_deps.py
python scripts/use_ccache.py --self-test
python tools/study_dashboard.py --self-test
python tools/test_deck_tools.py
python tools/sync_x4.py --self-test
python tools/sync_x4.py --verify --sd-root dist/sd_assets
```

## Tooling

- `python tools/build_manual_epub.py` — Deterministic reproducible EPUB build of `USER_MANUAL.md`
- `python tools/build_omni_covers.py` — Auto-generate 1-bit `omni_covers/<hash>_p<part>.bmp` sub-book covers
- `python tools/sync_x4.py --verify --sd-root D:\` — SHA-256 verification of SD assets and repo manifest (fails with exit code `1` if an explicit `--sd-root` is unmounted)
- `python tools/sync_x4.py --ip <IP> --all --snapshot --sync-ratings` — Atomic Wi-Fi sync + Calibre rating push
- `python tools/release.py --version v2.6.3` — Native tree audit, deck verification, and `release_manifest.json` generation

## Documentation

- [USER_MANUAL.md](USER_MANUAL.md) — Complete button-only owner's guide (bundled on-device as `user_manual.epub`)
- [ARCHITECTURE.md](ARCHITECTURE.md) — Module layout, binary schemas, Night Ink polarity, and CI gates
- [docs/QA_CHECKLIST.md](docs/QA_CHECKLIST.md) — Hardware verification checklist for `v2.6.3`
- [dist/sd_assets/README.md](dist/sd_assets/README.md) — SD card asset directory layout
