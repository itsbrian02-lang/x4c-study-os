# X4C Study OS v14.0 — QA Checklist

## Automated Pre-Release Gates (CI + Local)

- [ ] Native git repo builds directly from root (`submodules: recursive`, zero `inkcards-x4c.patch`).
- [ ] `release_manifest.json` updated via `python tools/release.py --version v14.0` (contains `sourceAudit`, zero missing previews/assets, `rollbackFirmware` references `itsbrian02-lang/x4c-study-os`).
- [ ] `python -m py_compile scripts/*.py tools/*.py tools/sim/*.py` exits `0`.
- [ ] `python scripts/test_prune_x4c_deps.py` exits `0`.
- [ ] All 8 `decks/*.deck` pass byte-exact CSV round-trip and `tools/lint_deck.py --strict` (`0` errors, `0` warnings).
- [ ] `python tools/sync_x4.py --self-test` exits `0` (native audit, dedupe, 32 KB guard, stale-PID lock, backup prune, mock-HTTP rollback, explicit unmounted `--sd-root` check, Calibre 41 B prefix sync).
- [ ] `python tools/sync_x4.py --verify` exits `0` (`0` raw `HalFile::close()`, `0` large buffers `> 256 B`, `0` dead game hooks).
- [ ] `user_manual.epub` double-build (>2s apart) produces identical SHA-256 and passes strict XML validation on every entry.
- [ ] `cppcheck --enable=warning,performance,portability --error-exitcode=1` passes on `lib/inkcards_core`, `tools/sim`, `MorningEditionUtil.h`, `X4cStorage.cpp`, and `X4cTheme.cpp`.
- [ ] Host suites (`test_inkcards_core`, `test_storage_faults`, `test_torture_deck`, `x4c_sim`) pass under `-Werror` + ASan/UBSan.
- [ ] `tools/sim/verify_bmps.py` passes simulator BMPs and baselines.
- [ ] `pio run -e x4c` passes with **Flash < 75.0%** and **RAM <= 85.0%**.

## On-Device Hardware Verification (Xteink X4 Classic)

### Boot & Home (`01..06`)
- [ ] Boot splash renders `v14.0 // FIRMWARE BOOT` cleanly in both `Paper Classic` and `Night Ink`.
- [ ] Home displays exactly 6 tiles (`01 BOOKS`, `02 NEWS`, `03 STUDY`, `04 JOURNAL`, `05 STATS`, `06 SYSTEM`) with matching 24×24 1-bit icons and zero ghost 7th slot.
- [ ] `02 NEWS` ready dot accurately reflects valid `Morning_Edition_YYYY-MM-DD.epub` presence without SD polling lag in `loop()`.
- [ ] Hold `Confirm` opens the 5-action Quick Command Overlay (`Toggle Night Ink`, `New Day (+1)`, `Quick Transfer`, `Full Refresh`, `Sleep Now`).
- [ ] All-Time Ledger (`BOOKS`, `PAGES`, `TIME`, `BEST STREAK`) matches `BKLD v2` / `RDST v3`.

### `01 BOOKS` (Unified 3D Shelf <-> 5-Tab Index)
- [ ] Shelf opens by default on cold boot with `44px` `BOOKS // SHELF [x/y]` header and `52px` `Back | Open | Filter | Index` footer.
- [ ] 1-tap `Index` switches directly to the 5-tab Index with matching `44px` `BOOKS // <TAB> (N)` header, 5 vector-icon tabs + search icon, solid-black selection (zero grey dithered boxes), and `52px` `Back | Open | Shelf | Search` footer.
- [ ] 1-tap `Shelf` switches directly back to the 3D Shelf; last active sub-view persists in session RAM.
- [ ] `Back` from either `Shelf` or `Index` exits straight back to **Home** (never ping-ponging between sub-views).
- [ ] Side keys step books cleanly on Shelf and walk rows/tabs on Index; `Rate Book (1-5*)`, `Mark as Read / Move to Library`, and search across all 5 tabs including `READ` work cleanly.
- [ ] Mitered 45° corners, ribbed hardcover spine, hanging ribbon, and dynamic omnibus covers render cleanly.

### Reader Inline Timer & Focus Mode
- [ ] Borderless `SMALL_FONT_ID` timer (`+12m` or `+12m · 1h 18m`) aligns cleanly at top right with zero boxed pill chrome and zero double-stacked blank band (`max(SETTINGS.screenMargin, lineHeight(SMALL_FONT_ID) + 6)`).
- [ ] Holding `Confirm` (`0.65s`) toggles Focus Mode; when active, `x4cReaderHeaderReservedPx()` returns `0` and prose reclaims the full book margin with timer hidden.
- [ ] Holding `Left` (`0.9s`) captures a Quick Highlight; undo restores cleanly in 256 B chunks (`HL UNDONE`).
- [ ] Sleep/wake resumes reading timer without dropping elapsed seconds; `0` SD writes occur on page turns.
- [ ] Opening `/inkcards/docs/user_manual.epub` (any FAT32 casing) does not alter reading history or last-book hero.

### `02 NEWS` (`MorningEdition`)
- [ ] Headlines containing `"Local"`, `"Markets"`, `"Weather"`, `"Sports"`, `"Index"`, and `"Editorial"` appear normally.
- [ ] Boilerplate headers (`Cover`, `Front Page`, `Corroborated Wire`, `I. `..`X. `) are filtered out.
- [ ] Overwriting an EPUB with the same filename refreshes cached headlines immediately.

### `03 STUDY`
- [ ] Flagging an unstudied card does NOT mark it due and does NOT bypass `newCardsPerDay`.
- [ ] `Practice` (Study All) completes cleanly without mutating `ReviewStore`.
- [ ] Undo restores a single-grade delta while preserving unrelated card flags.
- [ ] Timed Mock Exam requires 3 distractors, refreshes timer every 5s, and counts unanswered questions at expiration.

### `04 JOURNAL`
- [ ] Displays Highlights (`/sync/highlights.md`), Field Notes (`/notes`), and Ratings & Finished Log (`BookLedger` cached in `onEnter()`).
- [ ] Opening a rated/finished book launches directly into Reader without re-scanning `/Books/`.

### `05 STATS`
- [ ] Unified 5 tabs cycle cleanly: `WEEK (1/5)`, `30D (2/5)`, `YEAR (3/5)`, `BOOKS (4/5)`, `CARDS (5/5)`.
- [ ] `Back` returns to **Home** when launched from `05 STATS`, or to **Decks** when launched from `03 STUDY`.

### `06 SYSTEM`, Sleep Art & Night Ink
- [ ] Lists all 9 entries (`File Transfer`, `File Browser`, `Display & Theme`, `Reader`, `Controls`, `Sleep Art (12 Slots)`, `Clock`, `Diagnostics`, `User Manual`).
- [ ] `Sleep Art (12 Slots)` scrolls cleanly to slots `11` (`Mario World`) and `12` (`LA Galaxy`), supports `CYCLE` vs `PIN`, and previews via `Page Forward`.
- [ ] `Diagnostics` displays `V14.0` and passes SD CRC32 round-trip self-test.
- [ ] **Night Ink Check**: Every screen renders crisp white-on-black with zero double-inversion and matching header/footer polarity.
- [ ] `python tools/sync_x4.py --verify --sd-root D:\` passes 12/12 sleep slots, dark/light leaves, 4 refsheets, `user_manual.epub`, `omni_covers/*.bmp`, and fonts.
