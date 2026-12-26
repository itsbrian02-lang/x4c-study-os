# X4C Study OS — Hardware QA Acceptance Checklist

Target hardware: **Xteink X4 Classic (`x4c`)** — ESP32-S3, 16 MB Flash, 8 MB PSRAM, 800×480 monochrome e-ink, button-only.

## 1. Boot, Safe Mode & Telemetry
- [ ] Cold boot renders custom framed **X4C // STUDY OS** splash (zero SD I/O, double-line border, corner ticks, firmware version footer).
- [ ] Hold `Back` during boot (Safe Mode check) lands cleanly on minimal recovery menu bypassing custom themes/screensavers.
- [ ] **Self-Test Diagnostics** confirms button mapping, SD CRC32 read/write round-trip, RTC readout, and full-refresh ghosting scrub.
- [ ] Crash history ring buffer retains last 5 crash tags without SD write spam.

## 2. Hybrid 6-Slot Sleep Screen Rotation
- [ ] Slot 1 — `SLEEP_SMOKE_POSTER` renders upright in Portrait (`480×800`), crisp serif lettering, balanced ink density.
- [ ] Slot 2 — `SLEEP_SONORAN` renders horizontally (`800×480`), unchanged Tucson woodcut.
- [ ] Slot 3 — `SLEEP_DESERT_MOON` renders upright in Portrait (`480×800`), crescent moon + hatched ridges.
- [ ] Slot 4 — `SLEEP_MOUNTAIN_CABIN` renders upright in Portrait (`480×800`), quiet pines + fog bands.
- [ ] Slot 5 — `SLEEP_BOTANICA` renders horizontally (`800×480`), unchanged circular leaf engraving.
- [ ] Slot 6 — `SLEEP_TOPO_MAP` renders upright in Portrait (`480×800`), clean contour lines.
- [ ] Power button sleep cycles sequentially through enabled slots across deep-sleep wakes (`RTC_DATA_ATTR`).
- [ ] **Sleep Screen Manager** allows pinning a favorite, toggling individual slots on/off, and loading custom 1-bit `.bmp` files from `/screensavers/`.

## 3. InkCards Smart Study, Analytics & Exam Simulator
- [ ] Enters and exits InkCards cleanly with empty `/inkcards/`, root `/inkcards/*.deck`, and `/inkcards/decks/*.deck` (zero `HalFile::close()` asserts).
- [ ] Cloze deletion (`{{c1::blank}}`) prompts hide answers until flipped.
- [ ] **Daily Brief** merges due cards across multiple decks into one capped session.
- [ ] **Hard Only / Missed Today** temporary cram filter never alters long-term SM-2 intervals.
- [ ] **Timed Mock Exam** shows countdown bar, score %, time/question, readiness score (0–100%), and weak-card review filter.
- [ ] **Stats Dashboard** displays decks, cards, Due/New/Learn/Master bars, retention %, 7-day heatmap, and rank badge (`FRESHMAN`..`GRANDMASTER`).

## 4. Reference Sheets, Field Almanac & Pocket Writer
- [ ] **Macroeconomics** and **College Algebra** 1-bit reference plates render instantaneously with crisp diagrams.
- [ ] Offline Markdown/Text viewer opens `/notes/*.txt` and `/notes/*.md` with font-size toggle.
- [ ] Daily checklist persists atomically in `/inkcards/todo.rev` with CRC32 integrity.
- [ ] Pocket Writing Prompt & word counter operates smoothly with zero heap leaks.

## 5. Games Hub v2, Themes & Chill Tools
- [ ] **Sudoku**, **2048**, and **Minesweeper** save mid-game states atomically and track **Arcade High Scores**.
- [ ] **Chess Puzzles** (mate-in-1 / mate-in-2) render cleanly in 1-bit monochrome and accept button moves.
- [ ] **Global Theme Switcher** toggles Paper Classic / Night Ink / Retro Terminal persistently.
- [ ] **Battery & Refresh Profiler** reports voltage estimate, heap/PSRAM headroom, SD space, and partial-vs-full refresh counters.
- [ ] `Up, Up, Down, Down` unlocks the **Smoke Break Lounge** Easter egg.
- [ ] 7-day InkCards streak unlocks the bonus badge/plate status.

## 6. Two-Way Wi-Fi Sync (`tools/sync_x4.py`)
- [ ] `python tools/sync_x4.py --ip <IP> --decks --pull-state --pull-reading` pushes new `.deck` files, skips unchanged files, pulls `.rev` states to `sync/state/`, and writes `sync/study_status.json` + `sync/reading_progress.json`.
- [ ] `python tools/watch_decks.py --once` compiles CSV/MD/TXT dropped in `sync/inbox/` into verified `.deck` files.
- [ ] `python tools/lint_deck.py decks/macro_econ.deck --contact-sheet tools/sim/out/contact_macro.bmp` flags zero errors.
