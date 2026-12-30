# X4C Study OS v13.0 — Owner's Guide

Welcome to **X4C Study OS v13.0** for the **Xteink X4 Classic** (`480×800` portrait, buttons-only 1-bit e-ink). This guide is also compiled deterministically onto your microSD card at `/inkcards/docs/user_manual.epub` and opens right from **05 READ HUB -> User Manual**.

## Hardware Overview

The X4 Classic is a **buttons-only** e-reader (no touchscreen, no frontlight). Every screen uses two navigation zones:

- **Four Bottom Keys** (left to right): labeled directly along the bottom footer bar (`Back`, `Open`, `Prev`/`Up`, `Next`/`Down`, or study grades `Again`, `Hard`, `Good`, `Easy`).
- **Two Side Page Keys**: `Page Back` (step up / previous item / previous page) and `Page Forward` (advance / next item / next page).
- **Power / Sleep Button**: short press sleeps to your rotating 12-slot artwork gallery; hold powers off or wakes.

### Battery & Flash Protection

- Reading progress, flashcard state, ratings, and preferences use **CRC32-guarded atomic writes** (`.tmp` -> read-back verify -> `.bak` -> replace).
- When battery drops below **10%**, non-essential SD writes pause automatically to prevent FAT32 corruption.
- Keep your device clock accurate via **06 SYSTEM -> Date & Time** so streaks, daily goals, and 7-day / 30-day / yearly charts align to real calendar days.
- Reading streaks are tied to your **daily reading goal** (default `60` minutes): a day only starts or extends your streak once you hit `60` minutes, and missing the goal resets the streak on the next day rollover.

## Home Screen (`01..06` Command Grid)

The Home screen opens with a **Resume Hero** showing your active book cover, title, progress bar, daily goal ring, and omnibus part counter (when reading a multi-book omnibus).

Below the hero is the symmetrical **2×3 command grid**:

1. **01 SHELF** — Physical 3D bookshelf carousel with peeking neighbor covers, ribbed hardcover binding, mitered 45° corners, standing book spines, and a lifted active spine.
2. **02 LIBRARY** — Full EPUB/XTC catalog with Recent, Title, Author, Genre, and **READ** tabs, search filtering, and `1–5*` book ratings.
3. **03 NEWS** — **Morning Edition** daily briefing EPUB reader. A small square ready dot lights up next to `03` whenever a valid `Morning_Edition_YYYY-MM-DD.epub` is waiting in `/MorningEdition/`.
4. **04 INKCARDS** — Spaced-repetition flashcard studio backed by pure integer SM-2 scheduling.
5. **05 READ HUB** — Reading Stats (`WEEK`, `30D`, `YEAR`), Quick Highlights viewer, Sleep Art Manager (12 slots), Diagnostics & Theme, and this User Manual.
6. **06 SYSTEM** — CrossPoint Settings, File Browser, Wi-Fi File Transfer, Date & Time, and Night Ink polarity toggle.

The bottom split band shows your **ALL-TIME Reading Ledger** (`BOOKS`, `PAGES`, `TIME`, `BEST STREAK`) beside the SD-streamed botanical leaf plate.

## 01 SHELF — 3D Bookshelf & Shifting Omnibus Covers

- **Bottom buttons**: `Back` | `Open` | `Filter` (cycles `ALL` / `READING` / `FINISHED`) | `List` (toggles 3D shelf vs compact list).
- **Side keys**: `Page Back` moves left; `Page Forward` moves right; `Back` returns to Home or Read Hub.
- **Dynamic Omnibus Covers**: For multi-book omnibus EPUBs, X4C computes the active sub-book from your `BKLD v2` completion count and progress percentage (`>= 99%` credits the final book). If `/inkcards/omni_covers/<fnv1a32_hex8>_p<part>.bmp` exists on SD, it displays that exact sub-book cover before falling back to the cached EPUB cover or procedural hardcover binding.

## 02 LIBRARY — Reading, Search & Star Ratings

- Switch tabs to browse **Recent**, **Title**, **Author**, **Genre**, or **READ** (finished books).
- Search filters across every tab including **READ**.
- Long-press / open row options on **Recent**, **Title**, **Author**, or **READ** to:
  - **Mark as Read** or **Move to Library** (keeps `BKLD v2` omnibus masks and `booksFinished` credits reconciled).
  - **Rate Book (1–5*)** — saves into `books_stats.rev` and syncs to Calibre (`rating:2..10`) via `sync_x4.py --sync-ratings`.
  - **Rebuild Index** when adding new books directly to SD.

## Reading Mode Controls

- **Side Page Keys**: turn pages backward or forward.
- **Hold Left (0.9s)**: capture a **Quick Highlight** into `/sync/highlights.md` (with 32 KB non-truncating safety guard). Use the undo action immediately afterward (`HL UNDONE`) to remove the last captured line cleanly.
- **Hold Confirm (0.65s)**: toggle **Focus Mode** (hides chrome bars for distraction-free reading).
- **Sleep / Wake**: elapsed reading time flushes cleanly before sleep and resumes tracking automatically on wake.
- **System Docs**: opening `/inkcards/docs/user_manual.epub` does not pollute your personal reading stats or last-book hero.

## 03 NEWS — Morning Edition Reader

- Place daily generated EPUBs in `/MorningEdition/` (or `/MorningEdition/archive/`) named `Morning_Edition_YYYY-MM-DD.epub`.
- Calendar dates are strictly validated (including leap years) so the Home ready dot matches the reader list.
- Recurring section headers (`Cover`, `Front Page`, `Corroborated Wire`, `Table of Contents`, `I. `..`X. `, exact `Local`/`Markets`/`Weather`/`Sports`/`Index`/`Editorial`) are filtered cleanly while full news headlines pass intact.
- Changing or overwriting an EPUB with the same filename invalidates the headline cache using both path and file size.

## 04 INKCARDS — Spaced Repetition & Exam Studio

Copy `.deck` files into `/inkcards/` (or `/inkcards/decks/`). Eight built-in decks are included in `decks/`:
- World Trivia (`100` cards)
- Science Foundations (`40` cards)
- US History (`40` cards)
- World Geography (`40` cards)
- College Algebra (`35` cards)
- Lit & Philosophy (`35` cards)
- Logic & Sharp Vocab (`35` cards)
- Macroeconomics CLEP (`22` cards)

### Study Modes

- **Study**: Pure integer SM-2 queue honoring due reviews and your daily new-card cap. Unstudied cards that are only flagged are NOT treated as overdue reviews.
- **Practice (Study All)**: Steps through cards without modifying `ReviewStore` scheduling history or streak state.
- **Quiz (Multiple Choice)**: Picks 3 distinct distractors (from `hint` pipe-delimited values or other deck cards).
- **True / False**: Picks 1 distractor for rapid recall drills.
- **Timed Mock Exam**: Enforces a 3-distractor requirement, tracks elapsed/remaining time every 5 seconds, and automatically counts unanswered questions when time expires.
- **Cloze Deletions**: Supports `{{c1::answer}}` and `{{c1::answer::hint}}` with numeric cloze validation.

### Grading Keys (Answer Revealed)

| Key | Grade | Effect |
|---|---|---|
| 1 | `Again` | Resets reps, logs lapse, re-queues intraday (capped per card) |
| 2 | `Hard` | Shortest positive interval (`1d` on fresh cards) |
| 3 | `Good` | Standard SM-2 interval (`2d` -> `6d` -> scaled) |
| 4 | `Easy` | Longest interval (`4d` on fresh cards, EF capped at `5.0`) |

Undo restores a compact single-grade delta without wiping unrelated card flags.

## 05 READ HUB & Reading Stats

1. **Reading Stats** — Cycle across 3 tabs:
   - **WEEK (1/3)**: Sun–Sat calendar week bar chart with real weekday labels.
   - **30D (2/3)**: Rolling 30-day pages & minutes (`minsPerDay30`) and pages/hour velocity.
   - **YEAR (3/3)**: 12-month bar chart preserving >30-day history across rollovers.
2. **Highlights** — Scroll saved excerpts from `/sync/highlights.md` (with `.bak` fallback and UTF-8-safe paging).
3. **Sleep Art (12 Slots)** — Toggle individual plates in the 12-bit mask, pin a single plate (`PIN`), or cycle all enabled plates (`CYCLE`). Press `Page Forward` to preview any slot full-screen.
4. **Diagnostics & Theme** — View firmware version (`V13.0`), `X4PR`/`BKLD`/`RDST` status, SD health, refresh cadence (`10` / `20` / `30` / `OFF`), and toggle **Paper Classic** vs **Night Ink**.
5. **User Manual** — Opens this guide right from `/inkcards/docs/user_manual.epub`.

### Included Sleep Art Plates (`48,000 B` each)

| Slot | Plate |
|---|---|
| 1 | Sonoran Diamondback |
| 2 | Recycler Rig |
| 3 | Outlaw Firearms |
| 4 | Botanical Leaf |
| 5 | Guitar & Joint |
| 6 | Chess Knight |
| 7 | Cliffside Pine |
| 8 | Books, Skull & Jar |
| 9 | Canyon Campfire |
| 10 | The Sublime Sun |
| 11 | Mario World |
| 12 | LA Galaxy |

## Night Ink & Paper Classic Polarity

- Toggle between **Paper Classic** (`themeId = 0`, dark ink on white) and **Night Ink** (`themeId = 1`, crisp white ink on black).
- Direct-draw X4C screens (`Home`, `Shelf`, `News`, `InkCards`, `Read Hub`, `Boot`, `Sleep`, `Date & Time`, `Settings List`, `Network Mode`) paint directly in the active palette with `display.setInverted(false)`.
- List/Reader views (`Library`, `File Browser`, `Reader`) paint cleanly on a white canvas and apply one single in-place screen invert under Night Ink — zero double-inversion and zero mismatched chrome.

## Wi-Fi Sync & Desktop Tools

Start **06 SYSTEM -> File Transfer** on the X4 Classic, then run from your computer:

```powershell
# Pull state, notes, and highlights atomically with snapshot rollback + Calibre ratings
python tools/sync_x4.py --ip <DEVICE_IP> --all --snapshot --sync-ratings

# Push decks and EPUB library (preserving subdirectories)
python tools/sync_x4.py --ip <DEVICE_IP> --decks --books "C:\path\to\books"

# Verify SD card assets (12 sleep plates, home leaves, 4 refsheets, manual, omni_covers)
python tools/sync_x4.py --verify --sd-root D:\
```

Build omnibus part covers for any multi-book EPUBs on your SD card:

```powershell
python tools/build_omni_covers.py --books-dir D:\Books --out-dir D:\inkcards\omni_covers
```

## Troubleshooting

- **Missing Manual**: Ensure `user_manual.epub` is copied to `D:\inkcards\docs\user_manual.epub`.
- **Clock Reset After Deep Discharge**: Set the date and time under **06 SYSTEM -> Date & Time**. Backward date adjustments ask for confirmation before updating `lastKnownEpochDay`.
- **Corrupt State File**: Firmware automatically falls back to `.rev.bak` on CRC32 failure. Use `python tools/sync_x4.py --verify --sd-root D:\` to inspect every SD asset.
- **Calibre DB Locked**: Close Calibre GUI or retry later; deferred ratings stay safely queued in `sync/pending_ratings.json`.
