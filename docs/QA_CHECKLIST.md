# X4C Study OS v13.0 — QA Checklist

## Automated Pre-Release Gates (CI + Local)

- [ ] Native git repo builds directly from root (`submodules: recursive`, zero `inkcards-x4c.patch`).
- [ ] `release_manifest.json` updated via `python tools/release.py --version v13.0` (contains `sourceAudit`, zero missing previews/assets, `rollbackFirmware` references `itsbrian02-lang/x4c-study-os`).
- [ ] `python -m py_compile tools/*.py tools/sim/*.py` exits `0`.
- [ ] All 8 `decks/*.deck` pass byte-exact CSV round-trip and `tools/lint_deck.py --strict` (`0` errors, `0` warnings).
- [ ] `python tools/sync_x4.py --self-test` exits `0` (native audit, dedupe, 32 KB guard, stale-PID lock, backup prune, mock-HTTP rollback, Calibre 41 B prefix sync).
- [ ] `python tools/sync_x4.py --verify` exits `0` (`0` raw `HalFile::close()`, `0` large buffers `> 256 B`, `0` dead game hooks).
- [ ] `user_manual.epub` double-build (>2s apart) produces identical SHA-256 and passes strict XML validation on every entry.
- [ ] `cppcheck --enable=warning,performance,portability --error-exitcode=1` passes on `lib/inkcards_core`, `tools/sim`, `MorningEditionUtil.h`, `X4cStorage.cpp`, and `X4cTheme.cpp`.
- [ ] Host suites (`test_inkcards_core`, `test_storage_faults`, `test_torture_deck`, `x4c_sim`) pass under `-Werror` + ASan/UBSan.
- [ ] `tools/sim/verify_bmps.py` passes simulator BMPs and baselines.
- [ ] `pio run -e x4c` passes with **Flash < 75.0%** and **RAM <= 85.0%**.

## On-Device Hardware Verification (Xteink X4 Classic)

### Boot & Home (`01..06`)
- [ ] Boot splash renders `v13.0 // FIRMWARE BOOT` cleanly in both `Paper Classic` and `Night Ink`.
- [ ] Home displays exactly 6 tiles (`01 SHELF`, `02 LIBRARY`, `03 NEWS`, `04 INKCARDS`, `05 READ HUB`, `06 SYSTEM`) with no ghost 7th slot.
- [ ] `03 NEWS` ready dot accurately reflects valid `Morning_Edition_YYYY-MM-DD.epub` presence without SD polling lag in `loop()`.
- [ ] Active book rollover updates streak and today's pages on `onEnter()`.
- [ ] All-Time Ledger (`BOOKS`, `PAGES`, `TIME`, `BEST STREAK`) matches `BKLD v2` / `RDST v3`.

### `01 SHELF` & Omnibus Covers
- [ ] Left/Right side keys and bottom keys step smoothly backward and forward with zero clipped spine text.
- [ ] Mitered 45° corners, ribbed hardcover spine, and hanging ribbon align cleanly.
- [ ] Multi-book omnibus displays matching `/inkcards/omni_covers/<hash>_p<part>.bmp` (falling back cleanly to EPUB cover / procedural hardcover).
- [ ] `Filter` cycles `ALL` / `READING` / `FINISHED`; `List` toggles compact list view; `#100` does not render as `00`.

### `02 LIBRARY` & Reader
- [ ] `READ` tab respects search queries and offers `Rate Book (1-5*)` + `Move to Library`.
- [ ] `Recent` tab offers `Rate Book (1-5*)`.
- [ ] Holding `Left` (`0.9s`) captures a Quick Highlight; undo restores cleanly in 256 B chunks (`HL UNDONE`).
- [ ] Holding `Confirm` (`0.65s`) toggles Focus Mode without requiring a page turn first.
- [ ] Sleep/wake resumes reading timer without dropping elapsed seconds.
- [ ] Opening `/inkcards/docs/user_manual.epub` (any FAT32 casing) does not alter reading history or last-book hero.

### `03 NEWS` (`MorningEdition`)
- [ ] Headlines containing `"Local"`, `"Markets"`, `"Weather"`, `"Sports"`, `"Index"`, and `"Editorial"` appear normally.
- [ ] Boilerplate headers (`Cover`, `Front Page`, `Corroborated Wire`, `I. `..`X. `) are filtered out.
- [ ] Overwriting an EPUB with the same filename refreshes cached headlines immediately.

### `04 INKCARDS`
- [ ] Flagging an unstudied card does NOT mark it due and does NOT bypass `newCardsPerDay`.
- [ ] `Practice` (Study All) completes cleanly without mutating `ReviewStore`.
- [ ] Undo restores a single-grade delta while preserving unrelated card flags.
- [ ] Timed Mock Exam requires 3 distractors, refreshes timer every 5s, and counts unanswered questions at expiration.
- [ ] Offline New Day advances streak to `0` if the previous day had zero reading.

### `05 READ HUB`, Sleep Art & Night Ink
- [ ] `Reading Stats` tab order is `WEEK (1/3)`, `30D (2/3)`, `YEAR (3/3)` with real weekday labels on `WEEK`.
- [ ] `Back` from Stats returns to `Read Hub` when launched from `Read Hub`, or `Decks` when launched from `InkCards`.
- [ ] `Sleep Art (12 Slots)` scrolls cleanly to slots `11` (`Mario World`) and `12` (`LA Galaxy`), supports `CYCLE` vs `PIN`, and previews via `Page Forward`.
- [ ] Cold boot sleep loads `SystemPrefs` before selecting the next art slot and honors `PIN` vs `CYCLE`.
- [ ] **Night Ink Check**: Every screen (`Home`, `Shelf`, `News`, `InkCards`, `Read Hub`, `Library`, `File Browser`, `Reader`, `Settings`, `Network Mode`, `Date & Time`, `Boot`, `Sleep`) renders crisp white-on-black with zero double-inversion and matching header/footer polarity.

### `06 SYSTEM` & SD Sync
- [ ] `Date & Time` accepts user-confirmed backward date changes and only updates `settimeofday()` if RTC write succeeds.
- [ ] `python tools/sync_x4.py --verify --sd-root D:\` passes 12/12 sleep slots, dark/light leaves, 4 refsheets, `user_manual.epub`, `omni_covers/*.bmp`, and fonts.
