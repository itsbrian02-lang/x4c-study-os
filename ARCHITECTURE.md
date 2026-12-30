# X4C Study OS v14.0 — Architecture

## 1. Repository Layout (Native Git Source Tree)

The patched CrossPoint Reader (`a7821a29aa61677a0a768dd84dfc60a0404b74ff`) tree lives directly in the repository root with upstream dependencies registered as git submodules:

- `freeink-sdk/` (`dae6a49a6fcfa1709a090c25ed4e691e8df4316d`)
- `dessen/` (`015fbc04d2f94c95dbe57682c9057fba2f7336f9`)
- `lib/inkcards_core/` — Pure C++17 host-testable core libraries (SM-2, ReviewStore, Session, ReadingStats, BookLedger, SystemPrefs, DeckReader, StudyEngine, Fnv, Utf8Util, TimeUtil, MonogramUtil, InkCardsFormat/Serialization)
- `src/util/X4cStorage.{h,cpp}` — Shared ESP32/SdFat storage bridge (`safeClose()`, `HalByteReader`, `HalByteWriter`, atomic `.tmp` -> read-back verify -> `.bak` -> `replaceFile()`, `< 10%` battery guard, `load/saveSystemPrefs`, `load/saveReadingStats`, `load/saveBookLedger`, `rtcTodayEpochDay()`)
- `src/activities/X4cTheme.{h,cpp}` — Out-of-line 1-bit drawing primitives, palettes (`Paper Classic` / `Night Ink`), hardcover chrome, omnibus helpers, UTF-8 truncation, `kVersionStr = "v14.0"`
- `src/activities/home/HomeActivity.*` — Clean 6-tile `01 BOOKS`..`06 SYSTEM` command grid + Resume Hero + All-Time ledger + leaf plate + 5-action Hold-Confirm Quick Command Overlay
- `src/activities/games/GamesActivity.*` & `MorningEditionUtil.h` — Focused X4C screen host for `ReadShelf` (01 BOOKS 3D shelf), `MorningEdition` (02 NEWS), `Journal` (04 JOURNAL: `HighlightsView`, `FieldNotesView`, `RatingsLog`), `SleepManager`, `SleepGallery`, and `Diagnostics` (filename retained to avoid manifest/CI churn)
- `src/activities/inkcards/InkCardsActivity.*` — `03 STUDY` (spaced-repetition UI, Practice, Quiz, True/False, Timed Mock Exam) and unified `05 STATS` (`WEEK` / `30D` / `YEAR` / `BOOKS` / `CARDS` tabs returning to caller)
- `src/activities/library/LibraryListActivity.*` — `01 BOOKS` 5-tab index (`RECENT`, `TITLE`, `AUTHOR`, `GENRE`, `READ`), exact `44px` header + `52px` footer matching `ReadShelf`, `1–5*` ratings, capped sync genre enrichment, 1-tap `Shelf` ↔ `Index` switching (remembered in session RAM)
- `src/activities/settings/SettingsListActivity.*` — `06 SYSTEM` (9 strictly device/file entries: File Transfer, File Browser, Display & Theme, Reader, Controls, Sleep Art, Clock, Diagnostics, User Manual)
- `src/activities/reader/ReaderActivity.cpp` & `EpubReaderActivity.cpp` — EPUB/XTC reader with borderless inline top-margin timer, `orientedMarginTop = max(SETTINGS.screenMargin, x4cReaderHeaderReservedPx(renderer))`, Focus Mode full-margin reclaim, Quick Highlights, streaming 256 B undo, and sleep-safe reading timer
- `tools/` — Stdlib-first Python utilities (`sync_x4.py`, `release.py`, `art_util.py`, `lint_deck.py`, `csv2deck.py`, `watch_decks.py`, `import_decks.py`, `build_manual_epub.py`, `build_omni_covers.py`, `import_art.py`) and simulator (`tools/sim/`)
- `scripts/` — PlatformIO build helpers including `prune_x4c_deps.py` and `test_prune_x4c_deps.py`
- `tests/` — Host unit, property, fuzz, torture-deck, and storage-fault test suites

## 2. Binary Persistence Formats (Frozen, CRC32-Guarded, Little-Endian)

| File | Magic & Ver | Size | Key Fields |
|---|---|---|---|
| `/inkcards/state/system_prefs.rev` | `X4PR` v1 | `16 B` | `themeId` (0/1), `refreshCadenceIdx` (0..3), `deckShuffle`, `sleepPolarityMode` (`0=CYCLE`, `1=PIN`), `pinnedSleepSlot` (`0..11`/`0xFF`), `sleepArtMask` (`0x0FFF`), CRC32 |
| `/inkcards/state/books_stats.rev` | `BKLD` v2 | `12 + 64N + 4 B` | `bookHash` (FNV-1a 32-bit, nonzero), `totalSeconds`, `pagesRead`, `lastReadDay`, `flags`, `progressPercent`, `rating` (0..5), `omnibusSubCount`, `omnibusDoneMask`, UTF-8 title (42 B slot), CRC32 |
| `/inkcards/state/reading_stats.rev` | `RDST` v3 | `320 B` | totals, streak/best, `dailyGoalMinutes` (floor `15`), `pagesPerDay[7]` & `minsPerDay[7]` (`Sun=0..Sat=6`), `pagesPerDay30[30]`, `minsPerDay30[30]`, `yearlyPages[12]`, `yearlyMinutes[12]`, `lastKnownEpochDay`, byte `[5]` bit 7 = persisted `skipNextSameDayStreakBump_`, CRC32 |
| `/inkcards/state/<deckId>.rev` | `INKR` v2 | `20 + 16N + 4 B` | `newIntroduced`, `lastReviewDay`, `streakDays`, sorted records (`cardId`, `dueDay`, `intervalDays`, `easinessMilli`, `reps`, `lapses`, `lastGrade`, `flags`), CRC32 |

### Key Invariants

- **Fixed-Point SM-2**: Zero `double` floating-point math; `easinessMilli` clamped to `[1300, 5000]`; `dueDay` saturates cleanly at `UINT32_MAX`.
- **Flagged Unstudied Isolation**: `isDue()` and `ReviewStore::dueCount()` require `reps > 0 || lapses > 0`. Flagging an unseen card never classifies it as due.
- **Bounded Undo**: `Session::Snapshot` is a single-grade delta (`static_assert(sizeof(Snapshot) <= 64u)`) that preserves unrelated card flags on `restore()`.
- **Omnibus 99% Parity**: `BookLedger::syncOmnibusProgress()` and `computeActiveOmnibusPart()` agree on `>= 99%` completion, and `completeOmnibusSubBook()` uses the stored `omnibusSubCount`.
- **Low-Battery Write Guard**: `x4c::batteryAllowsWrite()` checks `>= 10%` before clearing session counters or mutating SD files.
- **Zero Raw `HalFile::close()`**: X4C code uses `x4c::safeClose(HalFile&)` exclusively.
- **Stack/Global Buffer Limit**: `0` char/byte arrays `> 256 B` in X4C code (dynamic headline/path buffers use heap-backed `std::string` / `std::vector`).

## 3. Night Ink Polarity Architecture

- **Direct-Draw X4C Activities**: `HomeActivity`, `InkCardsActivity`, `GamesActivity`, `BootActivity`, `SleepActivity`, `SetDateTimeActivity`, `SettingsListActivity`, and `NetworkModeSelectionActivity` always call `display.setInverted(false)` and draw strictly using `x4c::makePalette(themeId)` (`p.ink` / `p.bg`).
- **FreeInkUI & Reader Activities**: `UiListActivity` / `UiTabListActivity` (covering `LibraryListActivity`, `FileBrowserActivity`, `SettingsActivity`) and `ReaderActivity` paint black-on-white onto a `0xFF` canvas, call `display.setInverted(false)`, and perform a single in-place `renderer.invertScreen()` when `x4c::cachedThemeId() == 1u` (`s_readerThemeId == 1u && !display.isInverted()` in Reader).

## 4. CI Gates (`.github/workflows/build.yml`)

Triggered on `push`, `pull_request`, and `workflow_dispatch`:
1. **`host-tests`**:
   - CSV-to-deck byte-exact round-trip + `lint_deck.py --strict` on all 8 `decks/*.deck` + torture deck build
   - `cppcheck --enable=warning,performance,portability --error-exitcode=1 --std=c++17` on `lib/inkcards_core`, `tools/sim`, `MorningEditionUtil.h`, `X4cStorage.cpp`, and `X4cTheme.cpp`
   - `-Wall -Wextra -Werror -Wshadow -Wconversion -Wsign-conversion -Wpedantic -Wnull-dereference -Wdouble-promotion -Wformat=2 -fsanitize=address,undefined` across `test_inkcards_core`, `test_storage_faults`, `test_torture_deck`, and `x4c_sim`
   - `tools/sim/verify_bmps.py` visual regression check
   - `python3 -m py_compile scripts/*.py tools/*.py tools/sim/*.py`, `scripts/test_prune_x4c_deps.py`, `sync_x4.py --self-test`, and `sync_x4.py --verify`
2. **`build`**:
   - Native repo-root checkout with `submodules: recursive`
   - `pio run -e x4c` enforcing **Flash < 75.0%** and **RAM <= 85.0%**
   - Shared `[x4c_common]` across `x4c`, `x4c-gh_release`, and `x4c-gh_release_rc` (`en` only, `-DCROSSPOINT_DESSEN_APPS=0`, `scripts/prune_x4c_deps.py`)
   - Uploads `.pio/build/x4c/firmware.bin` as `inkcards-x4c-firmware`
