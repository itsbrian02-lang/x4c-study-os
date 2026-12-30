# X4C Study OS v14.1 — Architecture

## 1. Repository Layout (Native Git Source Tree)

The patched CrossPoint Reader (`a7821a29aa61677a0a768dd84dfc60a0404b74ff`) tree lives directly in the repository root with upstream dependencies registered as git submodules:

- `freeink-sdk/` (`dae6a49a6fcfa1709a090c25ed4e691e8df4316d`)
- `dessen/` (`015fbc04d2f94c95dbe57682c9057fba2f7336f9`)
- `lib/inkcards_core/` — Pure C++17 host-testable core libraries (SM-2, ReviewStore, Session, ReadingStats, BookLedger, SystemPrefs, DeckReader, StudyEngine, Fnv, Utf8Util, TimeUtil, MonogramUtil, InkCardsFormat/Serialization)
- `src/util/X4cStorage.{h,cpp}` — Shared ESP32/SdFat storage bridge (`safeClose()`, `HalByteReader`, `HalByteWriter`, atomic `.tmp` -> read-back verify -> `.bak` -> `replaceFile()`, `< 10%` battery guard, `rtcTodayEpochDay()`)
- `src/activities/X4cTheme.{h,cpp}` — Out-of-line 1-bit primitives, sharp 3-segment battery meter, uniform-stroke annular goal ring, 5 Home icons (`0..4`), hardcover chrome, omnibus helpers, `kVersionStr = "v14.1"`
- `src/activities/home/HomeActivity.*` — Grid-locked `480×800` 5-item editorial Home (`01 BOOKS`..`05 SYSTEM`), hard-split hero lane (`x=20..170` cover, `x=186..356` telemetry, `18px` gutter, `x=374..460` goal ring), symmetric bottom band (`x=20..244` ledger, `16px` gutter, `x=260..460` leaf plate), 5-action Quick Command Overlay, `FULL_REFRESH` on polarity flip
- `src/activities/games/GamesActivity.*` & `MorningEditionUtil.h` — Focused X4C screen host for `ReadShelf`, `MorningEdition`, `HighlightsView`, `FieldNotesView`, `RatingsLog`, `SleepManager`, `SleepGallery`, and `Diagnostics`
- `src/activities/inkcards/InkCardsActivity.*` — `03 STUDY` and unified `04 STATS` (`WEEK` / `30D` / `YEAR` / `BOOKS` / `CARDS` tabs returning to caller)
- `src/activities/library/LibraryListActivity.*` — `01 BOOKS` 5-tab index (`RECENT`, `TITLE`, `AUTHOR`, `GENRE`, `READ`), exact `44px` header + `52px` footer matching `ReadShelf`, `1–5*` ratings, 1-tap `Shelf` ↔ `Index` switching
- `src/activities/settings/SettingsListActivity.*` — `05 SYSTEM` (12 items: File Transfer, File Browser, Display & Theme, Reader, Controls, Sleep Art, Clock, Diagnostics, User Manual, Highlights, Field Notes, Ratings Log)
- `src/activities/reader/ReaderActivity.cpp` & `EpubReaderActivity.cpp` — Classic boxed top-right timer pill (`y=4`), `orientedMarginTop = max(SETTINGS.screenMargin, x4cReaderHeaderReservedPx(renderer))` (`lh + 10`, tight 4px gap), Focus Mode full-margin reclaim, Quick Highlights, streaming 256 B undo, and sleep-safe reading timer
- `scripts/` — `prune_x4c_deps.py` and `test_prune_x4c_deps.py`
- `tools/` & `tests/` — Stdlib Python tooling, simulator, and host unit/property/fuzz/fault-injection suites

## 2. Binary Persistence Formats (Frozen, CRC32-Guarded, Little-Endian)

| File | Magic & Ver | Size | Key Fields |
|---|---|---|---|
| `/inkcards/state/system_prefs.rev` | `X4PR` v1 | `16 B` | `themeId` (0/1), `refreshCadenceIdx` (0..3), `deckShuffle`, `sleepPolarityMode` (`0=CYCLE`, `1=PIN`), `pinnedSleepSlot` (`0..11`/`0xFF`), `sleepArtMask` (`0x0FFF`), CRC32 |
| `/inkcards/state/books_stats.rev` | `BKLD` v2 | `12 + 64N + 4 B` | `bookHash`, `totalSeconds`, `pagesRead`, `lastReadDay`, `flags`, `progressPercent`, `rating` (0..5), `omnibusSubCount`, `omnibusDoneMask`, UTF-8 title (42 B slot), CRC32 |
| `/inkcards/state/reading_stats.rev` | `RDST` v3 | `320 B` | totals, streak/best, `dailyGoalMinutes` (floor `15`), `pagesPerDay[7]` & `minsPerDay[7]`, `pagesPerDay30[30]`, `minsPerDay30[30]`, `yearlyPages[12]`, `yearlyMinutes[12]`, `lastKnownEpochDay`, byte `[5]` bit 7 = persisted `skipNextSameDayStreakBump_`, CRC32 |
| `/inkcards/state/<deckId>.rev` | `INKR` v2 | `20 + 16N + 4 B` | `newIntroduced`, `lastReviewDay`, `streakDays`, sorted records, CRC32 |

## 3. Night Ink Polarity Architecture

- **Direct-Draw X4C Activities**: Always call `display.setInverted(false)` and draw strictly with `x4c::makePalette(themeId)` (`p.ink` / `p.bg`). Theme polarity flips trigger `HalDisplay::FULL_REFRESH`.
- **FreeInkUI & Reader Activities**: Paint black-on-white onto a `0xFF` canvas and apply a single in-place `renderer.invertScreen()` when Night Ink is active.

## 4. CI Gates (`.github/workflows/build.yml`)

- CSV-to-deck round-trip + `lint_deck.py --strict` on all 8 `decks/*.deck` + torture deck
- `cppcheck --enable=warning,performance,portability --error-exitcode=1 --std=c++17`
- Strict `-Werror` + ASan/UBSan host suites + `tools/sim/verify_bmps.py`
- `python3 -m py_compile scripts/*.py tools/*.py tools/sim/*.py`, `scripts/test_prune_x4c_deps.py`, `sync_x4.py --self-test`, `sync_x4.py --verify`
- `pio run -e x4c` enforcing **Flash < 75.0%** and **RAM <= 85.0%**
