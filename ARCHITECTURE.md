# X4C Study OS Architecture

Target: **Xteink X4 Classic (`x4c`)** — ESP32-S3, 16 MB Flash + PSRAM, 800×480 monochrome e-ink, button-only (no touch / no frontlight), built on pinned `crosspoint-reader` commit `a7821a29aa61677a0a768dd84dfc60a0404b74ff`.

## Binary Wire Formats (All Little-Endian)

### `.deck` (`INKD` v1) — read-only deck content
| Offset | Size | Field | Notes |
|---|---|---|---|
| `0` | 4 | `magic` | `49 4E 4B 44` (`"INKD"`) |
| `4` | 1 | `version` | `1` |
| `5` | 1 | `flags` | bit 0 = `DECK_FLAG_HAS_PINYIN` |
| `6` | 2 | `fieldMask` | bitmask of present `FieldType` (0..6) |
| `8` | 4 | `cardCount` | number of cards (`u32`) |
| `12` | 4 | `offsetTablePos` | byte offset of offset table (`>= 20`) |
| `16` | 4 | `cardDataPos` | byte offset of card payload (`>= offsetTablePos + cardCount * 4`) |
| `20` | var | `name`, `description`, `fontHint` | LEB128 length-prefixed UTF-8 strings |
| `offsetTablePos` | `4 * N` | `offsets[N]` | absolute `u32` byte offsets into card data |
| `cardDataPos` | var | `cards[N]` | `cardId (u32)`, `fieldCount (u8)`, `[fieldType (u8), len (varint), utf8]...` |

Generated and verified by `tools/csv2deck.py`. Parsed streaming-style by `DeckReader` (at most one card in RAM).

### `.rev` (`INKR` v2) — crash-safe per-deck review state
| Offset | Size | Field | Notes |
|---|---|---|---|
| `0` | 4 | `magic` | `49 4E 4B 52` (`"INKR"`) |
| `4` | 1 | `version` | `2` (CRC32 trailer + `flags` byte); legacy `1` accepted on load |
| `5` | 1 | `reserved` | `0` |
| `6` | 2 | `newIntroduced` | new cards introduced on `lastReviewDay` |
| `8` | 4 | `lastReviewDay` | integer local day number (or clockless monotonic day) |
| `12` | 4 | `streakDays` | consecutive-day study streak |
| `16` | 4 | `recordCount` | number of 16-byte records (`M`) |
| `20` | `16 * M` | `records[M]` | sorted ascending by `cardId`: `cardId (u32)`, `dueDay (u32)`, `intervalDays (u16)`, `easinessMilli (u16)`, `reps (u8)`, `lapses (u8)`, `lastGrade (u8)`, `flags (u8, bit 0 = flagged)` |
| `20 + 16 * M` | 4 | `crc32` | IEEE 802.3 CRC32 (poly `0xEDB88320`) over bytes `[0, 20 + 16 * M)` |

Exact v2 size: `20 + 16 * M + 4` bytes. Legacy v1 files (`20 + 16 * M` bytes, no CRC32 trailer) load transparently with `flags = 0` and upgrade to v2 on next save.

### Atomic Write-Ahead Commit Protocol (`.rev`)
1. Write full v2 payload + CRC32 trailer to `<deck>.rev.tmp`.
2. Close `.tmp`, re-open and verify exact byte length + CRC32 before mutating live files.
3. Rotate existing `<deck>.rev` → `<deck>.rev.bak`.
4. Rename `<deck>.rev.tmp` → `<deck>.rev`.
5. On load: if `<deck>.rev` is missing or fails magic/version/bounds/CRC32 validation, fall back automatically to `<deck>.rev.bak` via `ReviewStore::loadWithBackup()` and display `"Recovered backup"` in the UI.

### Game Saves (`/games/`)
- `/games/sudoku.sav`: magic `"GSD1"`, 81-byte grid + 81-byte fixed mask + cursor + difficulty + IEEE CRC32 trailer.
- `/games/2048.sav`: magic `"G204"`, 16× `u16` tiles + `score` (`u32`) + `bestScore` (`u32`) + PRNG state (`u32`) + IEEE CRC32 trailer.
- Atomic save uses `.tmp` → `Storage.replaceFile(...)` with `.tmp` cleanup on error.

## Failure-Mode Matrix

| Failure Mode | Mitigation | Covering Test(s) |
|---|---|---|
| Corrupt / bit-flipped `.rev` file | IEEE CRC32 trailer validation + automatic `.rev.bak` fallback | `testRevFaultInjectionAndBackup` (`tests/test_inkcards_core.cpp`) |
| Truncated `.rev` or power loss mid-write | Write-ahead `.tmp` + verify + `.bak` rotation; every truncation offset rejected | `testRevFaultInjectionAndBackup` (`tests/test_inkcards_core.cpp`) |
| Corrupt `.rev` with huge `recordCount` | Overflow-safe `count <= (payloadEnd - pos) / 16u` check before `reserve()` | `testMalformedDecksAndVarints` (`tests/test_inkcards_core.cpp`) |
| Malformed / fuzzed `.deck` header, varint, or offsets | Byte-5 varint overflow check, remaining-byte cap before `resize()`, local `DeckHeader` commit only on success | `testMalformedDecksAndVarints`, `testDeckReaderFuzz` (`tests/test_inkcards_core.cpp`) |
| Empty valid deck (`cardCount == 0`) | `InkCardsActivity::openDeck()` calls `deck.reset()` and returns to `Screen::Decks` | `testMalformedDecksAndVarints` (`tests/test_inkcards_core.cpp`) |
| Backward RTC jump or unset clock | `Session` preserves `streakDays`, `lastReviewDay`, `newIntroduced`; clockless `config.clocklessDay` + `"New Day"` fallback | `testSessionAndBackwardClock` (`tests/test_inkcards_core.cpp`) |
| Failed save during Study grade or Undo | Full `Session::Snapshot` rollback (`queue`, `pos`, `reviewedToday`, `store`) | `testSm2PropertyInvariants`, `testSessionAndBackwardClock` (`tests/test_inkcards_core.cpp`) |
| Legacy v1 `.rev` upgrade | Loads v1 with `flags = 0`, re-saves as v2 with CRC32 + `flagged` bit | `testLegacyV1AndFlaggedCram` (`tests/test_inkcards_core.cpp`) |
| Games core stack overflow / corrupt save | Iterative 81-cell Minesweeper flood-fill; CRC32-guarded Sudoku & 2048 saves | `testSudoku`, `testGame2048`, `testMinesweeper` (`tests/test_games_core.cpp`) |

## Strict Verification
All pure C++17 core libraries (`lib/inkcards_core/` and `lib/games_core/`) have zero Arduino/SdFat/display dependencies and are compiled in GitHub Actions with:
```text
-std=c++17 -Wall -Wextra -Werror -Wshadow -Wconversion -Wpedantic -fsanitize=address,undefined
```
