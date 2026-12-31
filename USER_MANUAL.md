# X4C Study OS v1.5.0 — Owner's Guide

Welcome to **X4C Study OS v1.5.0** for the **Xteink X4 Classic** (`480×800` portrait, buttons-only 1-bit e-ink). This guide is also compiled deterministically onto your microSD card at `/inkcards/docs/user_manual.epub` and opens right from **05 SYSTEM -> User Manual**.

## Hardware Overview

The X4 Classic is a **buttons-only** e-reader (no touchscreen, no frontlight). Every screen uses two navigation zones:

- **Four Bottom Keys** (left to right): labeled directly along the bottom footer bar (`Back`, `Open`, `Prev`/`Up`, `Next`/`Down`, or study grades `Again`, `Hard`, `Good`, `Easy`).
- **Two Side Page Keys**: `Page Back` (step up / previous item / previous page) and `Page Forward` (advance / next item / next page).
- **Power / Sleep Button**: short press sleeps to your rotating 12-slot artwork gallery; hold powers off or wakes.

### Battery & Flash Protection

- Reading progress, flashcard state, ratings, and preferences use **CRC32-guarded atomic writes** (`.tmp` -> read-back verify -> `.bak` -> replace).
- When battery drops below **10%**, non-essential SD writes pause automatically to prevent FAT32 corruption.
- Keep your device clock accurate via **05 SYSTEM -> Clock** so streaks, daily goals, and 7-day / 30-day / yearly charts align to real calendar days.
- Reading streaks are tied to your **daily reading goal** (default `60` minutes): a day only starts or extends your streak once you hit `60` minutes, and missing the goal resets the streak on the next day rollover.

## Home Screen (`01..05` Editorial Index)

The Home header displays clean `X4C // OS` on the left, live `HH:MM` clock, a crisp 3-segment stepped 1-bit battery meter, and battery percentage on the right (no center clutter).

Below the header, the **Resume Hero** uses a strict two-column split:
- Left (`x=20..170`): active book cover with `1px` border and spine crease.
- Right (`x=186..460`): clean `RESUME` label, wrapped title, author, and a split lower lane keeping telemetry (`33% · 5h 38m`, `1/5 Omnibus`) strictly clear of the uniform-stroke `60m` circular goal ring.

Below the hero progress bar is the deliberate **5-item editorial index**:

1. **01 BOOKS** — Unified 3D hardcover bookshelf carousel and 5-tab indexed library (`RECENT` / `TITLE` / `AUTHOR` / `GENRE` / `READ`) with 1-tap `Index` / `Shelf` switching.
2. **02 NEWS** — **Morning Edition** daily briefing EPUB reader. A flush-right `READY` tag lights up cleanly left of `02` whenever a valid `Morning_Edition_YYYY-MM-DD.epub` is waiting in `/MorningEdition/`.
3. **03 STUDY** — Spaced-repetition flashcard studio backed by pure integer SM-2 scheduling, Practice mode, quizzes, and timed mock exams.
4. **04 STATS** — Unified 5-tab analytics dashboard (`WEEK`, `30D`, `YEAR`, `BOOKS`, `CARDS`). Pressing `Back` returns directly to whichever screen opened it (`Home` or `STUDY`).
5. **05 SYSTEM** — Device, files, logs, and settings: `File Transfer`, `File Browser`, `Display & Theme`, `Reader`, `Controls`, `Sleep Art (12 Slots)`, `Clock`, `Diagnostics`, `User Manual`, `Highlights`, `Field Notes`, `Ratings Log`, and `Device & Network` (`General`, `Library`, `Network`).

The bottom band uses symmetric `20px` outer margins: your flush-right tabular **ALL-TIME** ledger (`BOOKS`, `PAGES`, `TIME`, `BEST STREAK`) beside the centered botanical leaf plate.

### Quick Command Overlay (Hold `Confirm` on Home)

Holding `Confirm` on Home opens 5 instant actions:

1. **Toggle Night Ink** (`NIGHT` / `PAPER`)
2. **New Day (+1)** (offline-safe manual day rollover)
3. **Quick Transfer** (opens `File Transfer`)
4. **Full Refresh** (clears e-ink ghosting immediately)
5. **Sleep Now** (enters deep sleep and renders the sleep artwork screen; preserves Quick Resume / Transparent sleep frames)

## 01 BOOKS — Unified Shelf & 5-Tab Index

`01 BOOKS` remembers whether you last used the **3D Shelf** or the **5-Tab Index** during the current session (defaulting to **3D Shelf** on cold boot). Both views share the exact same `44px` header and `52px` footer, and pressing `Back` from either view exits straight back to **Home**.

### 3D Shelf View

- **Header**: `BOOKS // SHELF`, `BOOKS // READING`, or `BOOKS // READ` with `[x/y]` badge.
- **Bottom buttons**: `Back` | `Open` | `Filter` (`ALL` / `READING` / `READ`) | `Index` (1-tap switch to 5-tab Index).
- **Side keys**: `Page Back` steps left; `Page Forward` steps right.
- **Dynamic Omnibus Covers**: Displays `/inkcards/omni_covers/<fnv1a32_hex8>_p<part>.bmp` when present before falling back to the cached EPUB cover or procedural hardcover binding.

### 5-Tab Index View

- **Header**: `BOOKS // RECENT (N)`, `BOOKS // TITLE (N)`, `BOOKS // AUTHOR (N)`, `BOOKS // GENRE (N)`, or `BOOKS // READ (N)` with crisp vector search icon. Inside a drilled-in section, the header shows `BOOKS // <TAB>: <SECTION> (N)`.
- **Auto-Condensed Sections**: `RECENT` shows opened (unfinished) books only. `TITLE` (letters), `AUTHOR`, and `GENRE` auto-condense into section rows with book counts; press `Confirm` to open a section and view its books.
- **Bottom buttons**:
  - On book/section rows: `Back` | `Open` | `Filter` (tap to cycle `RECENT`/`TITLE`/`AUTHOR`/`GENRE`/`READ`; hold for **Library View** picker & **3D Bookshelf**) | `Search` (filters across all 5 tabs including `READ`).
  - Inside a drilled-in section: `Sections` (`Back`) | `Open` | `Prev` (`Left`) | `Next` (`Right`) to step between sections without backing out.
  - On the 5-tab strip: `Back` (or `Sections`) | `Sort` (reverses direction) | `< Tab` (`Left`) | `Tab >` (`Right`).
- **Side keys**: `Page Back` / `Page Forward` move through rows and up to the 5 vector-icon tab strip.
- **Row Options** (hold `Confirm` on a book row): `Mark as Read` / `Move to Library`, `Rate Book (1–5*)`, `Delete`, `Rebuild Index`.

## Reading Mode Controls

- **Top-Right Timer Pill**: Classic bold boxed pill (`0m` or `12m | ~1h 18m`) with a tight 4px gap above line 1 (no double-stacked blank margin).
- **Side Page Keys**: turn pages backward or forward (`0` SD writes on page turns).
- **Hold Left (0.9s)**: capture a **Quick Highlight** into `/sync/highlights.md` (with 32 KB non-truncating safety guard and `HL UNDONE` undo).
- **Hold Confirm (0.65s)**: toggle **Focus Mode** — hides the inline timer and reclaims the full book margin.
- **Sleep / Wake**: elapsed reading time flushes cleanly before sleep and resumes tracking automatically on wake.
- **System Docs**: opening `/inkcards/docs/user_manual.epub` does not pollute your personal reading stats or last-book hero.

## 02 NEWS — Morning Edition Reader

- Place daily generated EPUBs in `/MorningEdition/` (or `/MorningEdition/archive/`) named `Morning_Edition_YYYY-MM-DD.epub`.
- Editions **7 or more days old** are automatically moved to `/MorningEdition/archive/` when opening **02 NEWS** (guarded by valid clock date, `< 10%` battery write protection, and non-overwrite check).
- Calendar dates are strictly validated (including leap years) so the Home `READY` tag matches unarchived editions waiting in `/MorningEdition/`.

## 03 STUDY — Spaced Repetition & Exam Studio

Eight built-in decks are included in `decks/` (`World Trivia`, `Science Foundations`, `US History`, `World Geography`, `College Algebra`, `Lit & Philosophy`, `Logic & Sharp Vocab`, `Macroeconomics CLEP`). Supports **Study** (fixed-point SM-2), **Practice** (non-mutating Study All), **Multiple-Choice Quiz**, **True/False**, **Timed Mock Exam**, and **Cloze deletions**.

| Key | Grade | Effect |
|---|---|---|
| 1 | `Again` | Resets reps, logs lapse, re-queues intraday |
| 2 | `Hard` | Shortest positive interval (`1d` on fresh cards) |
| 3 | `Good` | Standard SM-2 interval (`2d` -> `6d` -> scaled) |
| 4 | `Easy` | Longest interval (`4d` on fresh cards, EF capped at `5.0`) |

## 04 STATS — Unified 5-Tab Analytics

Cycle across all 5 tabs with `Next` / `Prev` / `Page Forward`:
1. **WEEK (1/5)**: Sun–Sat calendar week bar chart.
2. **30D (2/5)**: Rolling 30-day pages & minutes and pages/hour velocity.
3. **YEAR (3/5)**: 12-month bar chart preserving >30-day history.
4. **BOOKS (4/5)**: Full `BookLedger` breakdown with finished count, total time/pages, average star rating, omnibus progress, and top books.
5. **CARDS (5/5)**: Flashcard readiness, retention, deck/card counts, and 7-day study activity.

Pressing `Back` returns straight to **Home** when launched from `04 STATS`, or to **Decks** when launched from `03 STUDY`.

## 05 SYSTEM — Device, Files & Logs

1. **File Transfer** — USB Drive, Wi-Fi upload/sync, Calibre, and OPDS.
2. **File Browser** — Direct microSD card browsing.
3. **Display & Theme** — Toggle **Paper Classic** vs **Night Ink** (`FULL_REFRESH` on polarity flip).
4. **Reader** — Font, margin, spacing, and reading behavior.
5. **Controls** — Front/side button layout preferences.
6. **Sleep Art (12 Slots)** — View all 12 plates on one screen, navigate with Side `Up`/`Down`, toggle plates in the 12-bit mask, `PIN` or `CYCLE`, and press `Preview` for full-screen gallery inspection.
7. **Clock** — Set date and time (`lastKnownEpochDay` continuity).
8. **Diagnostics** — Firmware version (`V1.5.0`), real process-wide panel refresh counts (`P`/`F`), recursive `/Fonts` count, refresh cadence row (`10` / `20` / `30` / `OFF`), and CRC32 SD self-test.
9. **User Manual** — Opens this guide right from `/inkcards/docs/user_manual.epub`.
10. **Highlights** — Excerpts from `/sync/highlights.md`.
11. **Field Notes** — Browse and read `.md`/`.txt` notes in `/notes/`.
12. **Ratings Log** — Rated and finished books (including individual completed omnibus parts) cached from `BookLedger` with inline 1–5★ rating, clear, per-volume time tracking (`~` marks a proportional legacy estimate), and quick `Open` into Reader.
13. **Device & Network** — Submenu opening `General` (language, keyboard, OTA/SD update, About), `Library` (rebuild index, metadata, recents), and `Network` (Wi-Fi, Bluetooth page turner, KOReader sync, OPDS).

## Night Ink & Paper Classic Polarity

- Toggle between **Paper Classic** (`themeId = 0`) and **Night Ink** (`themeId = 1`) from Home Quick Command, `Display & Theme -> Night Mode`, Reader Menu, or Diagnostics; all entry points share a single active theme source with `HALF_REFRESH` / `FULL_REFRESH` on polarity flips.
- Direct-draw X4C screens paint directly in the active palette with `display.setInverted(false)`.
- List/Reader views and popups keep consistent Night Ink polarity with zero double-inversion; 2-bit grayscale XTC comic/manga art preserves natural polarity.

## Wi-Fi Sync & Desktop Tools

```powershell
python tools/sync_x4.py --ip <DEVICE_IP> --all --snapshot --sync-ratings
python tools/sync_x4.py --ip <DEVICE_IP> --decks --books "C:\path\to\books"
python tools/sync_x4.py --verify --sd-root D:\
python tools/build_omni_covers.py --books-dir D:\Books --out-dir D:\inkcards\omni_covers
```
