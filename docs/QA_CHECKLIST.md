# X4C Study OS v12.16 — Hardware QA & Soak Checklist

Target hardware: **Xteink X4 Classic (`x4c`)** — ESP32-S3, 16 MB Flash, 8 MB PSRAM, 800×480 monochrome e-ink, button-only.

## 1. Boot, Safe Mode, Diagnostics & Refresh Calibration
- [ ] Cold boot renders custom framed woodcut leaf splash (`X4C // OS`, `v12.16 // FIRMWARE BOOT`, hero shrinking-joint battery meter).
- [ ] **v12.16 Closer Scroll-Wheel Previews + True 45° Mitered 3D Book Corners:** Confirm left/right carousel neighbor covers sit closer (`x=0..112` and `x=368..480`, `~112px` preview each instead of `38px`), sharing the same true 45° oblique depth vector (`+depth, -depth`) as the hero (`depth=12`) and bottom shelf spines (`kDepth=9`); confirm every `3px`-spaced page hairline turns an exact L-shaped corner pixel from horizontal top face into vertical right face with zero overhangs, zero merged ink slabs, and right-to-left shelf layering.
- [ ] **v12.15 3D Ribbed Hero Book, Pill Badge & Living Bookshelf:** Confirm `SHELF` keeps left/right peeking neighbor covers (`x=0..44`, `x=436..480`), upgrades center hero to an `18px` cylindrical ribbed spine (5 raised hubs + bright hinge crease), `8px` angled top page-edge block (2 hairlines), `10px` right page-edge stack (4 vertical hairlines + `2px` back board), `4px` grounded drop shadow, and bottom-left V-notched hanging ribbon (`14×22px`); confirm inverted `46×20px` `p.ink` `%` pill badge tracks the progress bar fill edge (`[92, 342]`); confirm bottom bookshelf features `10px` 3D top caps, cylindrical edge-stipple shading, `3px` right cast shadows, `+15px` recovered vertical title room (`tx = spX + (spW - smallLh) / 2`), `12px` lifted active book, `12px` perspective plank top, `14px` woodgrain fascia, and `22×20px` architectural corbel brackets (`x=48`, `x=432`).
- [ ] **v12.14 Museum-Grade 3D Reactive Bookshelf:** Confirm rotated vertical spine titles (`SMALL_FONT_ID`) center strictly with `tx = spX + (spW - smallLh) / 2` (zero right-border clipping, `>= 6px` clearance above monogram and below top raised band, clean `truncatedText()` ellipsis); confirm tight `2px` packing, `38..50×112..146px` skyline, `5px` 3D top page-block bevels, `2px` inter-book cast shadows, `12px` lifted active spine with `4px` cast shadow and recessed empty-slot footprint, 4 distinct binding styles (`Classic Linen`, `Dark Cloth w/ White Cartouche`, `Tooled Leather`, `Banded Edition`), `3px` mini progress bar, woodgrain front fascia with knot arcs, sculpted `20×18px` corbel brackets, and 100% Night Ink polarity safety.
- [ ] **v12.13 Dynamic Shifting Omnibus Covers + Audit Fixes:** Confirm `Home` `RESUME` hero and `SHELF` hero/side peeks resolve `/inkcards/omni_covers/<fnv1a32_hex8>_p<activePart>.bmp` first for omnibuses (`0/5→p1`, `1/5@25%→p2`, `5/5@100%→p5`) before falling back to the cached EPUB cover BMP; confirm `PRESS // MORNING ED.` uses exact-match boilerplate filtering (real headlines containing `"local"`, `"markets"`, `"weather"`, `"sports"`, `"index"`, `"editorial"` pass) and invalidates cache on EPUB size change; confirm `ReadingStats::sanitizeYearlyBuckets()` preserves >30-day yearly buckets when `!allIn30d`.
- [ ] **v12.12 Home Spacing + Shared 3D Hardcover & Aspect-Fill Cover Fitting:** Confirm Home hero (`y=42..290`, full-width progress bar at `y=268`, 2×3 grid `3×56px` at `y=292..460`, dynamic Author below Title with zero overlap, Goal Ring at `y=214`) uses the exact same `x4c::drawHardcoverChrome(...)` 3D spine/page-edge/shadow/ribbon frame as `SHELF`, and confirm all EPUB cover BMPs prefer full-res `cover.bmp`, center-crop (`cropX`/`cropY`) to fill the template edge-to-edge, and hug the 3D frame with zero white letterbox gaps.
- [ ] **v12.11 Legacy `(day / 30) % 12` October Bucket Migration:** Confirm `ReadingStats::sanitizeYearlyBuckets()` rebuilds `yearlyMinutes` / `yearlyPages` from the 30-day rolling history whenever `rollingMonthlyMinutes() >= totalMinutes` (or `monthlyPages() >= totalPages`), moving the legacy `[9]` (Oct) minutes/pages (`116m` / `291p`) into `[11]` (Dec) even when `sum(yearlyMinutes) == totalMinutes`.
- [ ] **v12.10 Tightened `PRESS // MORNING ED.` Headlines:** Confirm TOC extractor skips Roman-numeral prefixes (`I. `..`X. `), section/boilerplate names (`Front Page`, `Corroborated Wire`, etc.), and entries `< 18` chars; displays up to **5** real headlines (`cachedHeadlines[5][96]`) in `SMALL_FONT_ID` wrapped to 2 lines cleanly filling the broadsheet card.
- [ ] **v12.9 Photo-Accurate `SHELF`:** Confirm real EPUB cover BMPs render inside 3D hardcover frames for both the hero book (`230×330`) and clipped peeking side covers (`x=0..44`, `x=436..480`), V-notched hanging bookmark ribbon, `25% | 4h 13m` + `1/5 Omnibus` telemetry, floating `%` under the progress bar, vertical bottom-to-top spine titles (`drawTextRotated90CW`), `<`/`>` flanking arrows, woodgrain 3D shelf plank with brackets, and active inverted spine + pointer triangle.
- [ ] **v12.8 `06 SYSTEM` & Unified `X4cChrome` Polarity Fix:** Confirm `06 SYSTEM`, `FILE // TRANSFER`, `FILE // BROWSE`, `SYS // <Section>`, and all borderless footers render crisp black-on-white (and white-on-black in Night Ink) with zero white-on-white blank screens.
- [ ] **v12.8 `STATS // YEAR` Ghost-Bucket Sanitization:** Confirm phantom October (`O`) bars disappear automatically on boot/load when `sum(yearlyMinutes) > totalMinutes`, leaving exact December (`D`) minutes from the 30-day history.
- [ ] **v12.8 True Bookworm `SHELF`:** Confirm full-bleed 1-bit covers (`14×14` checkerboard, `10px` 45° diagonal, `16px` diamond lattice, `8/6` vertical bars), V-notched hanging bookmark ribbon, light receding side peeks, `6px` bracketed shelf plank with `14×14` brackets, textured spines, and apostrophe-safe monograms (`HG`, `AS`, `AC`, `CM`, `FS`).
- [ ] **v12.8 Home `RESUME` Hero, `03 NEWS` & 6 Custom Icons:** Confirm `130×178` 3D hardcover + author + `r=34` goal ring + omnibus telemetry on Home, renamed `03 NEWS` (no overlap), and 6 procedural `24×24` icons.
- [ ] **v12.8 `PRESS // MORNING ED.` Real Headlines:** Confirm miniature broadsheet card extracts up to 3 real TOC headlines from the selected EPUB (cached per path).
- [ ] **v12.7 Unified `X4cChrome` & Borderless Footers:** Confirm `SYS // SYSTEM`, `FILE // TRANSFER` (`01 USB Drive` first), `FILE // BROWSE`, and `LIB // INDEX` use crisp 44px headers, solid-black inverted selection bars (zero grey dither), and borderless 52px pipe-separated footers across Base/Lyra/RoundedRaff themes.
- [ ] **v12.7 Zero-Redundancy Home & `READ // HUB`:** Confirm Home 2×3 grid shows `01 SHELF`, `02 LIBRARY`, `03 MORNING ED.` (with READY dot when an issue exists), `04 INKCARDS`, `05 READ HUB`, `06 SYSTEM`; confirm `READ // HUB` has 3 rows (`Reading Stats`, `Field Notes Inbox`, `Highlights`) + live Today's Snapshot card.
- [ ] **v12.7 Editorial 3D Hardcover & Living Spine Shelf:** Confirm 4 jacket templates (Penguin Tri-Band, Folio Cloth, Swiss Modernist, Diagonal Editorial), right page-edge stack, article-stripped monograms, variable spine widths/heights, 4px mini progress bars, and telemetry-only band below hero cover (no duplicate title/author).
- [ ] **v12.6 Sun–Sat Weekly Stats & Footer:** Confirm `STATS // WEEK` aligns strictly to Sun–Sat (`dow = (lastReadDay + 4) % 7`) with a 2px underline under today's column, excludes prior-week days from bars and `WK:` total, and shows 4 distinct footer labels (`Back | <next> | Cards | Window`).
- [ ] **v12.6 Bookworm Hardcover Carousel (`SHELF`) & Home `RESUME`:** Confirm `SHELF` opens in Carousel View (230×330 hero hardcover, peeking side strips, metadata/progress band, spine bookshelf ledge at `y=720` with active inverted spine + triangle), toggles to List View via soft-key, and Home `RESUME` uses the compact procedural hardcover when no bitmap cover is cached.
- [ ] **v12.6 `PRESS // MORNING ED.` Front-Page Card:** Confirm selected issue renders the miniature front-page newspaper card below the issue list (`y=230..728`).
- [ ] **v12.5 Omnibus-Aware Unread Reconciliation:** Mark a book finished → mark unread → confirm `booksFinished` decrements immediately → re-finish → increments once; confirm an omnibus at 25% (`1/5` sub-books done, `finished == false`) preserves `totalFinishedCredits() == 1` and marking it unread clears `omnibusDoneMask`.
- [ ] **v12.5 `BKLD v2` Sync & Stale-Pull Guard:** Confirm `tools/sync_x4.py --pull-state` validates `BKLD v2` `books_stats.rev`, populates `study_status.json`, and refuses to overwrite newer local state with older remote SD state unless `--force` is passed.
- [ ] **v12.4 Normal Study SRS & Undo:** Confirm normal **Study** respects due dates and `Daily New Card Cap` (does not queue all cards), and **Undo** restores session reviewed/good accuracy counters.
- [ ] **v12.4 Set Date & Time Validation:** Confirm `SetDateTimeActivity` only persists `lastKnownEpochDay` / `clockHasBeenSynced` when clock set succeeds, and shows an error message while staying open on failure.
- [ ] **v12.3 3-Tab Reading Stats:** Open **Read Hub → Reading Stats (W/M/Y)** and cycle **30D → Week → Year** (`Select` or `Side Down`), verifying Best Streak, Active Days, Goal Hits, Books Started/Finished, Omnibus Parts, and Star Ratings.
- [ ] **v12.2 Home & Read Hub:** Confirm Home shows the `2×3` grid (no Games or standalone Stats tiles), leaf plate has clean top/bottom clearance, and **The Morning Edition** opens from **Read Hub**.
- [ ] **The Morning Edition (`/MorningEdition/`):** Confirm `Morning_Edition_YYYY-MM-DD.epub` issues appear newest-first under **Home → Hold Select → MORNING ED.** and **Almanac & Diag → Morning Edition** (including `/MorningEdition/archive/`), open cleanly in Reader, and are excluded from Library, `recent.json`, `books_stats.rev`, and `reading_stats.rev`.
- [ ] **Reader top-right timer clearance:** Confirm zero pixel overlap between the top-right reading time pill and the first line of body text at every font size, line spacing, and in `Night Ink` mode.
- [ ] **Home live clock sync:** Confirm `Home` status bar clock matches **System → Clock** to the exact minute immediately on wake, resume from child activity, and minute rollover.
- [ ] **Home `2×4` layout & Reading Hub:** Confirm balanced 2×4 grid with one-click `READ HUB` and `STATS 30D` tiles, zero dead space, and clean inverted selection in both Light and Night Ink modes.
- [ ] **Omnibus multi-book counting:** Test a 4-book omnibus with `/inkcards/omnibus/<hash>.breaks` (`4`): crossing 25% increments `booksFinished` once; paging back/forward never double-counts; crossing 50/75/100% credits Books 2, 3, and 4.
- [ ] **1–5 star ratings & Calibre sync:** Rate a book `1–5★` from `Library` / `READ` options menu; confirm persistence across reboot and verify `python tools/sync_x4.py --sync-ratings` pushes `rating:2..10` (or queues `sync/pending_ratings.json` cleanly when Calibre DB is locked / missing).
- [ ] Hold `Back` during boot (Safe Mode check) lands cleanly on minimal recovery menu bypassing custom themes/screensavers.
- [ ] **Post-reboot `SET DATE & TIME`:** Hard boot/flash with invalid RTC (`tm_year < 120`) prompts once (pre-filled from `lastKnownEpochDay` at `12:00`); deep-sleep wake skips straight to `Home`.
- [ ] **Persistent clock & battery %:** `HH:MM` persists across `Home`, `InkCards`, `Games`, `Set Date & Time`, and standard UI headers (`Library`, `Browse`, `Settings`/`System`). `Hide Battery Percentage` cleanly hides `%` on `Home` and `ReadHub` as well as standard screens.
- [ ] **Diagnostics** reports `Dark: 12/12 OK`, `Ref: 4/4` (`ref1.bin`–`ref4.bin`), `Fnt: 4/4`, free SD space, `Batt d<delta>%`, active cadence (`10/20/30/OFF`), and SD CRC32 round-trip PASS.
- [ ] Theme flips (`Night Ink` ↔ `Paper Classic`) trigger clean `HALF_REFRESH` / `FULL_REFRESH` clears without ghosting; theme-neutral menu hops stay `FAST_REFRESH`.
- [ ] Smart `Night Ink` does **not** double-invert prose or images when upstream `display.isInverted()` is enabled.

## 2. 12-Slot Canonical Screensaver Deck (RTC No-Repeat Shuffle Bag)
- [ ] Canonical dark slots 1–12 (`slot1.bin`–`slot12.bin`) all exact `48,000 B`; `home_leaf.bin` (`7,952 B`) present for both dark and light themes; 0 stale `light/slot*.bin` files.
- [ ] Randomized rotation visits every enabled slot once before repeating (zero back-to-back repeats).
- [ ] Single `kSleepClean` flash per sleep (no preceding blank white flash).
- [ ] Quick-Cmd `SLEEP MODE` cycles `AUTO` → `DARK` → `LIGHT` → `PIN` and persists atomically in `highscores.sav` (`32 B` CRC32).

## 3. InkCards Study & Analytics
- [ ] Enters and exits cleanly with empty `/inkcards/`, root `/inkcards/*.deck`, and `/inkcards/decks/*.deck` (zero `HalFile::close()` asserts).
- [ ] Home tile `05 INKCARDS` has **no** due-date numeric badge; Decks sort `A-Z` ↔ `LAST` with full-deck study (`includeAll`) and optional shuffle toggle (`deckShuffle`).
- [ ] Last deck cursor position is remembered in RAM when backing out.
- [ ] `Stats` `W / M / Y` switcher shows 7-day / 30-day / 12-month rollups, `GOAL X/20m`, `streakDays`, `7D` bar chart, and `RET A/H/G/E`.

## 4. Reader, ReadHub, ReadShelf & Hardware Soak
- [ ] `Library` long-press `Up` (650 ms) jumps straight to **`ReadShelf`** (`PROGRESS %` / `TIME READ`, `ALL / ACTIVE / DONE` filter, active `< 99%` separated above finished `>= 99%`).
- [ ] `Reader` HUD/time pill is coalesced into **1 single present** per page turn (zero double-flash).
- [ ] Long-press `Confirm` toggles Focus Mode with `FOCUS ON` / `FOCUS OFF` pill feedback.
- [ ] Long-press `Left` saves a highlight to `/sync/highlights.md` (`SAVED` pill); second long-press within 4 s undoes the appended line (`HL UNDONE`).
- [ ] **Overwrite soak:** Confirm `/sync/highlights.md` (`32 KB` cap) and `/sync/inbox_notes.txt` (`16 KB` cap) fail closed with zero silent truncation.
- [ ] **Battery `< 10%` guard:** Non-critical SD writes (stats flush, highlight append, quick-capture inbox) skip cleanly below 10%.
- [ ] **`booksFinished` dedupe:** Exiting the same book at `99%+` multiple times increments `booksFinished` once only.
- [ ] **Session Snapshot:** Exiting/sleeping after `>= 2m` displays `+<dur>`, `W / M / Y`, goal bar, and streak once, then flushes `reading_stats.rev` atomically.
- [ ] **`Batt d<delta>%` soak:** Verify delta stays sane across 3+ sleep/wake cycles.

## 5. Field Sync Bridge (`tools/sync_x4.py`)
- [ ] `python tools/sync_x4.py --ip <IP> --all` prints compact summary (`+X notes, +Y highlights, Z rev updated`), saves timestamped backup snapshots, and writes `sync/study_status.json`, `sync/highlights_digest.json`, and `sync/inbox_digest.json`.
- [ ] `python tools/sync_x4.py --verify` checks `D:\` parity against `dist/sd_assets/` (`12/12` canonical slots, dark/light `home_leaf.bin`, `4/4` refsheets `ref1.bin`–`ref4.bin`, `user_manual.epub`, `4/4` fonts, `MANIFEST OK`).
- [ ] **Almanac & Diag → Reference Sheets** cycles all 4 plates (`ref1.bin`–`ref4.bin`: Macro Formulas, Algebra Identities, Logic & Biases, Field & NATO).
- [ ] **Almanac & Diag → User Manual** opens `/inkcards/docs/user_manual.epub` cleanly; rebuilding Library excludes `/inkcards/` from Library & total book count, and reading the manual never modifies `recent.json`, `books_stats.rev`, or `reading_stats.rev`.
- [ ] **Calendar rollover (`ReadingStats`):** Weekly totals reset every **Sunday** (Sunday–Saturday buckets); monthly buckets map to distinct **Jan–Dec** months; crossing **Jan 1** clears prior-year totals while preserving `streakDays` across Sunday, month-end, leap-day (`Feb 29`), and New Year's rollovers.

## 6. v9.7 On-Glass Panel Characterization Log (Physical Hardware Sign-Off)
> Fill in once `v9.7` `firmware.bin` is flashed to the X4 Classic (keep `v9.5` run `51969184278` as rollback).

| Theme | Cadence Preset | Effective Cadence | Dense Plate Check (`slot7` Incense & Brass / `slot9` Luna Moth / `slot10` Hourglass Flora) | Prose Turn Flash / Ghosting | Pass |
|---|---|---|---|---|---|
| `Paper Classic` (`0`) | `10` / `20` / `30` / `OFF` | `10` / `20` / `30` / `OFF` | _Pending on-glass check_ | _Pending_ | [ ] |
| `Night Ink` (`1`) | `10` / `20` / `30` / `OFF` | `10` / `20` / `30` / `OFF` | _Pending on-glass check_ | _Pending_ | [ ] |
| `Retro Terminal` (`2`) | `10` / `20` / `30` / `OFF` | `5` / `10` / `15` / `OFF` | _Pending on-glass check_ | _Pending_ | [ ] |

- [ ] `Home` → `Library` → `ReadShelf` → `Reader` → `InkCards`: confirm zero redundant `HALF_REFRESH` / `FULL_REFRESH` strobing on theme-neutral hops.
- [ ] `XTF0` font packs (`26-Bitter.xtf`, `26-Lexend.xtf`, `26-NotoSerif.xtf`, `30-NotoSerif.xtf`) visually paired with `ReaderActivity` HUD pill, `FOCUS ON`/`OFF` toast, and `ReadShelf` divider + `*` marker.
- [ ] `04 Deck Shuffle` (`ON` / `OFF`) verified across multi-card session + sleep/wake + resume with zero repeats/drops on real `.deck` files.

## 7. v9.9 Adversarial Hardware Soak & Fault-Recovery Sign-Off
> Keep `v9.5` run `51969184278` untouched as the rollback image. Automated host checks cover CRC32 `.rev`/`.rev.bak` flips & truncations, corrupt `highscores.sav` defaults, and `sync_x4.py --all --snapshot` mock-HTTP rollback.

### Automated Fault-Recovery Verification (Completed on Host)
- [x] `ReadingStats::loadWithBackup()`: header (`[4]`), payload (`[20]`), CRC trailer flips + truncations (`0`, `127`, `255 B`) fall back cleanly to `.rev.bak`; dual corruption returns `false` without crashing.
- [x] `HighScoreData::deserialize()`: single-byte flips (`0`, `4`, `24`, `27`, `31`), truncations (`0`, `4`, `28`, `31 B`), oversize (`33 B`), and invalid `themeId` preserve safe defaults (`sleepMask = 0x03FFu`, `refreshCadenceIdx = 0u`, `pinnedSleep = 0xFFu`). Valid CRC with `sleepMask = 0` / `pinnedSleep = 10` clamps to `0x03FFu` / `0xFFu`.
- [x] `tools/sync_x4.py --self-test`: live mock-HTTP `--all --snapshot` mid-sync HTTP 500 exits non-zero, prints `SYNC FAILURE REPORT` + `ROLLBACK`, and restores `deck1.rev` & `highlights.md` byte-for-byte.
- [x] `< 10%` low-battery SD write guards verified present in `flushReadingStats`, `appendQuickHighlight`, `undoLastQuickHighlight`, and `appendInboxNote`; `32 KB` highlights cap and `HL UNDONE` confirmed in `inkcards-x4c.patch`.

### Multi-Day Hardware Soak Log (Fill In on Physical X4 Classic)
| Carry / Test Window | Start Batt % | End Batt % | `Batt d<delta>%` | Activity (Turns / Sleep-Wake Cycles) | Notes / Anomalies | Pass |
|---|---|---|---|---|---|---|
| Tucson Daily Carry (Day 1) | _Pending_ | _Pending_ | _Pending_ | _Pending_ | _Pending_ | [ ] |
| 100 Page Turns Prose Stress | _Pending_ | _Pending_ | _Pending_ | 100 page turns (`FAST_REFRESH` + cadence) | _Pending_ | [ ] |
| Sleep/Wake 10-Plate Dark (`slot1..10.bin`) | _Pending_ | _Pending_ | _Pending_ | 10 sleep/wake cycles (`Night Ink`) | _Pending_ | [ ] |
| Sleep/Wake 10-Plate Light (`light/slot1..10.bin`) | _Pending_ | _Pending_ | _Pending_ | 10 sleep/wake cycles (`Paper`/`Retro`) | _Pending_ | [ ] |

### Rapid Navigation & HomeActivity Refresh Stress
- [ ] `Home` → `Library` → hold-`Up` (`ReadShelf`) → `ALL / ACTIVE / DONE` filters → `FileBrowser` (confirm 8 genre folders + untouched active book resume path for *Dungeon Crawler Carl*) → `InkCards` (`04 Deck Shuffle` ON/OFF across sleep/wake) → `SleepGallery` (`01/10..10/10`).
- [ ] Confirm `HomeActivity` double-hairline bookplate frame, bottom smoking joint wisp, hero card, and locked centered botanical leaf watermark trigger **zero** extra full-screen strobes during normal navigation.
- [ ] Confirm rapid hold-`Left` capture + 4-second undo (`HL UNDONE`) back-to-back leaves `/sync/highlights.md` intact, and oversized `> 32 KB` test file refuses truncation.
- [ ] Confirm `< 10%` battery skips non-critical SD flushes cleanly with zero corrupt `.rev` / `.sav` / `.md` files.
