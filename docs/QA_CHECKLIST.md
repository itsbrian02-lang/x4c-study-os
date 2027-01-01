# X4C Study OS v2.6.5 — QA Checklist

## Automated Pre-Release Gates (CI + Local)

- [ ] `release_manifest.json` updated via `python tools/release.py --version v2.6.5` matching committed `HEAD`.
- [ ] `python -m py_compile scripts/*.py tools/*.py tools/sim/*.py` exits `0`.
- [ ] `python scripts/test_prune_x4c_deps.py` exits `0`.
- [ ] `python scripts/use_ccache.py --self-test` exits `0`.
- [ ] All 8 `decks/*.deck` pass byte-exact CSV round-trip and `tools/lint_deck.py --strict` (`0` errors, `0` warnings).
- [ ] `python tools/sync_x4.py --self-test` exits `0` (includes `STLG v1` round-trip and CRC rejection).
- [ ] `python tools/study_dashboard.py --self-test` exits `0` (XSS escape, `omniPart` filtering, 4 SVG charts, deterministic HTML).
- [ ] `python tools/test_deck_tools.py` exits `0` (`import_decks.py` SQLite `.apkg`/TSV/HTML + `watch_decks.py` MD/TXT/`--once` exit codes).
- [ ] `python tools/sync_x4.py --verify` exits `0` (`MANIFEST OK`, `0` raw `.close()`, `0` large buffers, `0` dead hooks).
- [ ] `user_manual.epub` double-build (>2s apart) produces identical SHA-256 and passes strict XML validation.
- [ ] `python tools/sim/verify_bitter_ui.py` exits `0` (Bitter metrics, bracket clearance, Quick CMD fit, dark/light plate inverses, spotless `morning_paper.bin` bed).
- [ ] `cppcheck`, strict `-Werror` + ASan/UBSan host suites (including `StudyLog`, multi-cloze, leech/suspend, `StudyLog` fault injection, midnight session partitioning, and New Year/month/leap/week rollover), `480×800` portrait BMP gate (4 snapshots), and `pio run -e x4c` (Flash `< 75.0%`, RAM `<= 85.0%`).

## On-Device Hardware Verification (Xteink X4 Classic)

### Boot, Polarity & `01..05` Home Front Page
- [ ] Boot splash renders `v2.6.5 // FIRMWARE BOOT` in both `Paper Classic` and `Night Ink`.
- [ ] Home & OS top bars are optically vertically centered (cap-height aligned to bar midline for title, streak flame, clock, pill badges, and battery glyph).
- [ ] `Activity::PolarityMode` cleanly switches between `HardwareInvert`, `NativePalette`, and `FramebufferInvert` with zero double-inversion across all screens and popups.
- [ ] Header shows `X4C // OS` left, NO floating center `3D` token, live `HH:MM` + crisp 3-segment battery meter + percentage right.
- [ ] Hero left (`x=20..170`) shows cover with `1px` border and spine crease; right (`x=186..460`) left-aligns telemetry and omnibus lines at `x=186` with the enlarged uniform-stroke `60m` goal ring (`r=44`, `88px` outer / `80px` inner diameter, fits 3-digit minute counts like `120/60m`) hugging `14px` immediately after the measured text width (clamped within `x<=460`).
- [ ] Home command index shows exactly 5 rows (`01 BOOKS`, `02 NEWS`, `03 STUDY`, `04 STATS`, `05 SYSTEM`, `46 px` tall) with thickened `[ RESUME ]` / `[ NEW ]` bracket pills, zero crosshairs, zero empty 6th tile, and `[ NEW ]` shown on `02 NEWS` **only** when an unseen, unarchived Morning Edition exists (cleared upon opening `02 NEWS` or reading the issue).
- [ ] Bottom band uses symmetric `20px` outer margins: `ALL-TIME` odometer (`x=20..244`) with true flush-right values at `x=244`, `16px` gutter, and leaf plate centered inside `x=260..460`.
- [ ] Hold `Confirm` opens the 5-action Quick Command Overlay; theme flip triggers `FULL_REFRESH`.

### `01 BOOKS`, Reader, `02 NEWS`, `03 STUDY`, `04 STATS`, `05 SYSTEM`
- [ ] `01 BOOKS` on Home always opens the **3D Shelf** (no sticky `Index` trap); pressing `Back` (`Shelf`) from top-level 5-Tab Index unwinds back to the 3D Shelf; pressing `Back` from the 3D Shelf returns straight to Home.
- [ ] Every book cover on Home, the `01 BOOKS` 3D Shelf hero, and Shelf side previews renders its crisp bespoke woodcut emblem (`/inkcards/book_icons/<hash8>[_p<part>].bin`, falling back to `/screensavers/book_icons.bin`) under the title in both Paper Classic and Night Ink (with medallion on editions `0` & `2` and halo-cleared silhouettes on `1`, `3`, `4`, `5`).
- [ ] Classic boxed Reader timer pill (`0m` / `12m · 1h 18m left`) sits cleanly at `y=4` with a tight 4px gap; Focus Mode hides pill and reclaims full book margin; `0` page-turn SD writes.
- [ ] Reading past midnight (e.g., `23:30 -> 00:20` on `12/31 -> 01/01`) shows total session time (`+50m`) with per-day split (`12/31 30m · 01/01 20m`), credits each day's time/pages and daily goal accurately, clears old year buckets on `01/01`, and refreshes Home live if open across midnight.
- [ ] Highlights, Bookmarks & Clippings UI are removed from `05 SYSTEM`, `BookInspector`, `ReaderActivity`, and `EpubReaderMenuActivity` (`buildMenuItems` / `buildMoreActions`).
- [ ] **Linked Reference Sheets (`03 STUDY` <-> `/refsheets/ref1..4.bin`)**: `DECK // OPTIONS` Row 1 (`Reference Sheet`), Hold `Confirm` on `DECK // MODE`, Hold `Page Forward` on `STUDY // DECKS`, and Hold `Page Back` mid-card open the deck's linked `800×480` landscape plate in native Paper Classic & Night Ink polarity; `Prev`/`Next`/Side keys flip `1..4`, `Confirm` toggles the bottom HUD bar, and `Back` restores portrait cleanly with a full refresh.
- [ ] `03 STUDY` shows live SM-2 v1.5 interval previews (`Ag/Hd/Gd/Es`), masks multiple `{{c1::...}}`/`{{c2::...}}` clozes cleanly, displays `LEECH` badge at `>= 8` lapses, supports optional **Auto-Suspend Leeches** (Hold `Page Forward` in `Deck Settings`), displays live `flag`/`weak`/`susp` counts on `DECK // MODE` & `DECK // OPTIONS`, suspends on Hold `Page Forward` (`650ms`) without toggling flag on release, and restores via `DECK // OPTIONS -> 6. Unsuspend Cards`.
- [ ] Grading cards writes real telemetry to `/inkcards/state/study_log.rev` (`STLG v1`, `176 B`), and `Page Back` undo restores both `.rev`, auto-suspend flag, and `study_log.rev`.
- [ ] `04 STATS` opens immediately with real `WEEK`/`30D`/`YEAR`/`BOOKS`/`CARDS` data (never zeroed until `CARDS`), cycles all 5 tabs and returns to caller (`Home` or `STUDY`); `BOOKS` cycles `TIME`/`RATE`/`RECENT` sort on Hold `Next`; `CARDS` reflects real `STLG v1` streak, retention, reviews, study time, `A/H/G/E` bar, and 7-day study activity.
- [ ] Built-in UI uses **Bitter** slab-serif (`SemiBold 600` / `ExtraBold 800`) across `8/10/12pt` with zero clipping or top-bar/footer drift, and Home Quick Command (`TOGGLE NIGHT INK`) fits cleanly inside the `376px` overlay.
- [ ] `01 BOOKS` `GENRE` tab shows clean canonical genres (zero `Epub3`, `sci_history`, `sci_culture`, `Non-Fiction`, or `Uncategorized` buckets) and properly capitalized titles/authors.
- [ ] `02 NEWS` renders the `448×608` engraved `morning_paper.bin` plate with 4-tier Bitter typography (`12pt` masthead, `10pt` lead, `8pt` headers, `6pt` micro-copy `PRESS_FONT_ID`), notch-aligned fold crease, city-stripped weather strip, framed `[LEAD STORY]` left-stripe kicker + wire credit, lead-deck teaser, **4/4** `THE BRIEFING` stories, light-header double-rule `DAILY STOIC` card with quote & unclipped attribution (`— Marcus Aurelius`), and all **6/6** dot-leader `INSIDE` sections; no redundant `"PRESS READ TO OPEN ISSUE"` colophon.
- [ ] Omnibus books (e.g., Hitchhiker's 5-book anthology) switch cover plate, sub-book title, woodcut icon, `Book X/N`, and `BKLD v2` completion immediately upon entering each volume's real EPUB spine boundary (auto-resolved from `book.bin` TOC or explicit `title|spine` in `.breaks`), including after brief visits/TOC jumps.
- [ ] `02 NEWS` streams the `448×608` engraved `morning_paper.bin` plate (Sonoran rising sun crest, double Oxford rules, fold notches, fanned edges) in both Paper Classic and Night Ink with live Bitter content aligned cleanly inside the cleared bed; `03 STUDY -> Decks` shows `study_vignette.bin` and `05 SYSTEM -> Diagnostics` shows `system_vignette.bin` when room permits.
- [ ] `05 SYSTEM` lists all 13 items (`File Transfer` .. `User Manual`, `Field Notes`, `Ratings Log`, `Device & Network`, `Demo Mode`); `07 Clock` opens the unified Clock Hub; `Clock`, `About`, and `Status Bar` use the `44px` `SYS // ...` header; `Diagnostics` shows `v2.6.5`, real `P`/`F` refresh counters, and recursive `/Fonts` count.
- [ ] **v2.5.0 / v2.6.5 Reading UX**: Home/3D Shelf/Reader HUD show per-volume omnibus `%` & ETA; Demo Mode shows `[ DEMO ]` pill and blocks all progress writes; `04 STATS -> YEAR` Hold `Confirm` opens **Year in Review** backed by `year_<YYYY>.rev`; Home bottom-right renders the 5-stage grow room (`grow_0..4.bin`) scaled to active book progress; opening a book without reading (`0` page turns at spine `0`, `0%`) or returning a book to `spine 0, 0%` removes it from the Shelf.
- [ ] **USB Drive**: unplugging the USB cable exits automatically within ~1 s (VBUS debounce), Hold `Back` (`650ms`) safely disconnects while connected, and returning to Home performs a clean refresh with no leftover `"USB Drive"` ghosting.
- [ ] `05 SYSTEM -> Device & Network` opens `General`, `Library`, and `Network` popups cleanly in both Paper Classic and Night Ink.
- [ ] Home Quick Command `Sleep Now` enters real deep sleep and preserves `QUICK_RESUME` / `TRANSPARENT_*` sleep frames.
- [ ] `InkCards -> Tools` highlights all 7 rows (`Reference Sheet` + 6 tools) with `Up`/`Down`, `Back` returns to `Modes`, `ConfirmReset` `Cancel` returns to `Tools`, and cancelling `Deck Settings` reverts `deckShuffle`.
