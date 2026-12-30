# X4C Study OS v13.0 — Architecture

## 1. Repository Layout (Native Git Source Tree)

Starting in **v13.0**, the monolithic `inkcards-x4c.patch` workflow is retired. The patched CrossPoint Reader (`a7821a29aa61677a0a768dd84dfc60a0404b74ff`) tree lives directly in the repository root with upstream dependencies registered as git submodules:

- `freeink-sdk/` (`dae6a49a6fcfa1709a090c25ed4e691e8df4316d`)
- `dessen/` (`015fbc04d2f94c95dbe57682c9057fba2f7336f9`)
- `lib/inkcards_core/` — Pure C++17 host-testable core libraries (SM-2, ReviewStore, Session, ReadingStats, BookLedger, SystemPrefs, DeckReader, StudyEngine, Fnv, Utf8Util, TimeUtil, MonogramUtil, InkCardsFormat/Serialization)
- `src/util/X4cStorage.{h,cpp}` — Shared ESP32/SdFat storage bridge (`safeClose()`, `HalByteReader`, `HalByteWriter`, atomic `.tmp` -> read-back verify -> `.bak` -> `replaceFile()`, `< 10%` battery guard, `load/saveSystemPrefs`, `load/saveReadingStats`, `load/saveBookLedger`, `rtcTodayEpochDay()`)
- `src/activities/X4cTheme.{h,cpp}` — Out-of-line 1-bit drawing primitives, palettes (`Paper Classic` / `Night Ink`), hardcover chrome, omnibus helpers, UTF-8 truncation
- `src/activities/home/HomeActivity.*` — 6-tile `01..06` command grid + Resume Hero + All-Time ledger + leaf plate
- `src/activities/games/GamesActivity.*` & `MorningEditionUtil.h` — Focused reading/system host for `ReadShelf`, `MorningEdition`, `ReadHub`, `HighlightsView`, `SleepManager`, `SleepGallery`, and `Diagnostics` (all Games/Chill/Almanac screens removed)
- `src/activities/inkcards/InkCardsActivity.*` — Spaced-repetition UI, Practice mode, Quiz, True/False, Timed Mock Exam, `WEEK`/`30D`/`YEAR` telemetry
- `src/activities/library/LibraryListActivity.*` — Indexed book catalog, `READ` tab, `1–5*` ratings, capped sync genre enrichment
- `src/activities/reader/ReaderActivity.cpp` — EPUB/XTC reader with long-press Focus Mode & Quick Highlights, streaming 256 B undo, and sleep-safe reading timer
- `tools/` — Stdlib-first Python utilities (`sync_x4.py`, `release.py`, `art_util.py`, `lint_deck.py`, `csv2deck.py`, `watch_decks.py`, `import_decks.py`, `build_manual_epub.py`, `build_omni_covers.py`, `import_art.py`) and simulator (`tools/sim/`)
- `tests/` — Host unit, property, fuzz, torture-deck, and storage-fault test suites

## 2. Binary Persistence Formats (CRC32-Guarded, Little-Endian)

| File | Magic & Ver | Size | Key Fields |
|---|---|---|---|
| `/inkcards/state/system_prefs.rev` | `X4PR` v1 | `16 B` | `themeId` (0/1), `refreshCadenceIdx` (0..3), `deckShuffle`, `sleepPolarityMode` (`0=CYCLE`, `1=PIN`), `pinnedSleepSlot` (`0..11`/`0xFF`), `sleepArtMask` (`0x0FFF`), CRC32 |
| `/inkcards/state/books_stats.rev` | `BKLD` v2 | `12 + 64N + 4 B` | `bookHash` (FNV-1a 32-bit, nonzero), `totalSeconds`, `pagesRead`, `lastReadDay`, `flags`, `progressPercent`, `rating` (0..5), `omnibusSubCount`, `omnibusDoneMask`, UTF-8 title (42 B slot), CRC32 |
| `/inkcards/state/reading_stats.rev` | `RDST` v3 | `320 B` | totals, streak/best, `dailyGoalMinutes` (floor `15`), `pagesPerDay[7]` & `minsPerDay[7]` (`Sun=0..Sat=6`), `pagesPerDay30[30]`, `minsPerDay30[30]`, `yearlyPages[12]`, `yearlyMinutes[12]`, `lastKnownEpochDay`, CRC32 |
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
- **FreeInkUI & Reader Activities**: `UiListActivity` / `UiTabListActivity` (covering `LibraryListActivity`, `FileBrowserActivity`, `SettingsActivity`) and `ReaderActivity` paint black-on-white onto a `0xFF` canvas, call `display.setInverted(false)`, and perform a single in-place `renderer.invertScreen()` when `x4c::cachedThemeId() == 1u`.

## 4. Excised Subsystems (v13.0 Flash Recovery)

Removed to recover Flash headroom (`< 75.0%` CI gate) and eliminate flash-wear/backdoor loops:
- `lib/games_core/` and `tests/test_games_core.cpp`
- `src/activities/refsheets_art.h` and legacy Flash-array generators (`tools/gen_screensavers.py`, `tools/gen_refsheets.py`)
- Orphaned `GamesActivity` screens (`Hub`, `GamesHub`, `ChillHub`, `AlmanacHub`, `Sudoku`, `Game2048`, `Minesweeper`, `Chess`, `Pomodoro`, `Dice`, `Breathing`, `Quotes`, `Writer`, `Checklist`, `RefSheets`, `QuickCapture`)

## 5. CI Gates (`.github/workflows/build.yml`)

Triggered on `push`, `pull_request`, and `workflow_dispatch`:
1. **`host-tests`**:
   - CSV-to-deck byte-exact round-trip + `lint_deck.py --strict` on all 8 `decks/*.deck` + torture deck build
   - `cppcheck --enable=warning,performance,portability --error-exitcode=1 --std=c++17` on `lib/inkcards_core`, `tools/sim`, `MorningEditionUtil.h`, `X4cStorage.cpp`, and `X4cTheme.cpp`
   - `-Wall -Wextra -Werror -Wshadow -Wconversion -Wsign-conversion -Wpedantic -Wnull-dereference -Wdouble-promotion -Wformat=2 -fsanitize=address,undefined` across `test_inkcards_core`, `test_storage_faults`, `test_torture_deck`, and `x4c_sim`
   - `tools/sim/verify_bmps.py` visual regression check
   - `python3 -m py_compile tools/*.py tools/sim/*.py`, `sync_x4.py --self-test`, and `sync_x4.py --verify`
2. **`build`**:
   - Native repo-root checkout with `submodules: recursive`
   - `pio run -e x4c` enforcing **Flash < 75.0%** and **RAM <= 85.0%**
   - Uploads `.pio/build/x4c/firmware.bin` as `inkcards-x4c-firmware`
