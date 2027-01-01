# X4C Study OS v2.6.7 — Owner's Guide

Welcome to **X4C Study OS v2.6.7** for the **Xteink X4 Classic** (`480×800` portrait, buttons-only 1-bit e-ink). This guide is also compiled deterministically onto your microSD card at `/inkcards/docs/user_manual.epub` and opens right from **05 SYSTEM -> User Manual**.

## What's New in v2.6.7

- **Reader Session Pill Alignment**: Lowered the in-session reading time pill by `2px` (`y=4 -> y=6`) so the top bezel/margin no longer clips the top of the pill.

## What's New in v2.6.6

- **Uniform 0% Shelf Removal**: Returning any book to `0%` (even when frontmatter puts `0%` on a spine index `> 0`, such as *Dungeon Crawler Carl*) now consistently removes it from the Home/Shelf recent books list on exit.

## What's New in v2.6.5

- **Clean Shelf Recents & 0% Auto-Removal**: Opening a book and backing out without turning a page—or returning an active book back to `spine 0, 0%`—automatically removes it from your Home/Shelf recent books list (`RECENT_BOOKS`) and updates `openEpubPath`.

## What's New in v2.6.4

- **Clean Shelf Recents**: Opening a book and backing out without turning a page or having prior progress no longer adds it to your Home/Shelf recent books list (`RECENT_BOOKS`) or `openEpubPath`.

## What's New in v2.6.3

- **Demo Mode (Zero-Risk Testing)**: Toggle **Demo Mode** from the Home Quick Command Overlay (hold `Confirm` -> `DEMO MODE` / `EXIT DEMO MODE`) or **05 SYSTEM -> Demo Mode**. While active, the Home header displays a `[ DEMO ]` pill and all progress writes (`reading_stats.rev`, `books_stats.rev`, `study_log.rev`, deck `.rev` files, `year_*.rev`, `progress.bin`, `recent.json`, `up_next.txt`, `news_seen.txt`, and `system_prefs.rev`) are sandboxed in memory so testers can freely read, flip pages, study decks, and explore — exiting Demo Mode leaves your real progress 100% intact. Persists across sleep/reboot via `/inkcards/state/demo_mode.flag`.
- **Annual Reading Cache & Year in Review (`YREV v1`)**: Every calendar year's reading totals, monthly pages/minutes, best streak, books finished, and top book are now archived atomically to `/inkcards/state/year_<YYYY>.rev` (+ `.bak`, 128 B, IEEE CRC32) before New Year rollovers wipe live `RDST` yearly buckets. Open **04 STATS -> YEAR** and **hold `Confirm` (`650ms`)** to view the **Year in Review** summary card (with a `DEC REVIEW` prompt badge every December, peak month highlight, active months, average/month, and top book spotlight; cycle multiple archived years with `PrevYr` / `NextYr`).
- **Home Grow Room Progression**: Replaced the static pot-leaf plate on the Home screen with a 5-stage woodcut indoor **grow room** (`/screensavers/[light/]grow_0..4.bin`, 224×284, 7,952 B each; `home_leaf.bin` updated to Stage 4 full bloom for boot and fallback). Your plant automatically progresses from seed (`0%`) -> seedling (`1–24%`) -> early veg (`25–49%`) -> mid veg (`50–74%`) -> full bloom (`75–100%`) based on your active book's reading progress.
- **Wealth of Nations Metadata Repair**: Added canonical title (`"The Wealth of Nations"`), author (`"Adam Smith"`), and subject (`"Economics"`) fix to `tools/audit_library_metadata.py` (run with `--books-dir D:\Books --apply` when SD is mounted).

## What's New in v2.6.2

- **CI Build Fix**: `EndOfBookOptions` Up Next lookup now passes `c_str()` to `Storage.exists()` so firmware builds compile.

## What's New in v2.6.1

- **CI Build Fix**: `GamesActivity.h` now includes `BookLedger.h` directly so `kMaxOmnibusSubBooks` resolves in firmware builds (v2.6.0 relied on a transitive include).

## What's New in v2.6.0

- **3D Bookshelf Always Accessible**: Removed the sticky session toggle that could trap `01 BOOKS` inside the 5-tab Library Index. `01 BOOKS` on Home now always opens the **3D Bookshelf**, and pressing `Back` (`Shelf`) from the top-level Library Index unwinds cleanly back to the 3D Bookshelf (while `3D Bookshelf` remains available in the Library View menu too).
- **Linked Reference Sheets (`03 STUDY` <-> `/refsheets/ref1..4.bin`)**: Study decks now pair automatically with their full-screen `800×480` landscape 1-bit reference plates (`REF 01` Macroeconomics CLEP, `REF 02` College Algebra, `REF 03` Logic, Fallacies & Biases, `REF 04` Field, Stoic & NATO) with native Paper Classic and Night Ink polarity:
  - Open from **DECK // OPTIONS -> 1. Reference Sheet**
  - Hold `Confirm` (`650ms`) on **DECK // MODE**
  - Hold `Page Forward` (Side Down, `650ms`) on **STUDY // DECKS**
  - Hold `Page Back` (Side Up, `650ms`) mid-card during study to quick-peek and return straight to the same card
  - Inside the viewer: `Prev`/`Next` (or Side Up/Down) flips across all 4 sheets, `Confirm` hides/shows the compact bottom HUD bar, and `Back` restores portrait cleanly.
- **Streamlined 6-Button UI (Highlights, Bookmarks & Clippings Removed)**: Removed the unused Highlights viewer (`05 SYSTEM` `13 -> 12` rows), Quick Highlight hold gesture, EPUB Bookmark/Clipping menu entries & triggers, and replaced the `Book Inspector` Highlights card with **Book Details** (reading status, Up Next pin, whole-omnibus summary, and file path).

## What's New in v2.5.0

- **Per-Volume Omnibus Progress & ETA**: Home, the `01 BOOKS` 3D Shelf, and the Reader top-right HUD pill now track exact byte-level progress (`%`) and remaining reading time (`left`) for your *active omnibus volume* using cached spine boundaries instead of only whole-anthology percentage.
- **Real Passage Highlights**: Hold `Left` (`0.65s`) while reading an EPUB to save up to ~150 characters of real page text plus chapter title (and active omnibus volume title) to `/sync/highlights.md` with atomic `.bak` rotation and 4s undo (`PASSAGE SAVED`).
- **Up Next Queue & End-of-Book Integration**: Pin books from `01 BOOKS` Library row options (`Pin to Up Next` / `Remove from Up Next`, persisted at `/inkcards/state/up_next.txt`) or the Book Inspector; pinned books appear first on the End-of-Book screen and automatically unpin when opened.
- **Book Inspector (`BOOKS // INSPECT`)**: Hold `Select` (`0.65s`) on the `01 BOOKS` 3D Shelf (or pick `Inspect Book` in **Ratings Log**) to view woodcut cover emblem, rating, Up Next pin, per-volume progress/ETA, omnibus volume breakdown (`[x]`/`[>]`/`[ ]`), and **Book Details** (status, whole-omnibus summary, and file path).
- **`-46 KB` Font Flash Optimization**: Dropped kerning tables from built-in Bitter `8/10/12pt` UI fonts (`--no-kerning`) with identical glyphs and layout, keeping firmware comfortably below the `75.0%` CI Flash budget.

## What's New in v2.4.2

- **Flash Gate Fix (`-31 KB`)**: Trimmed built-in `bitter_6_regular.h` (`PRESS_FONT_ID`) to a compact press-Latin subset (`235` glyphs covering ASCII, Latin-1, smart quotes, dashes, ellipsis, and `·`/`°`) with no kerning tables (`3,711 B` `.rodata` down from `34,961 B`), keeping firmware cleanly under the `75.0%` CI Flash budget with identical broadsheet rendering.

## What's New in v2.4.1

- **Crisp 6pt Bitter Micro-Press Typography (`PRESS_FONT_ID`)**: Added built-in 1-bit `bitter_6_regular.h` (`SemiBold 600`, `15px` line height) exclusively for high-density **Morning Edition** broadsheet metadata and columns while keeping `12pt` masthead, `10pt` lead headline, and `8pt` section headers.
- **Refined Broadsheet Preview Layout**: Removed the redundant `"PRESS READ TO OPEN ISSUE"` colophon line and heavy solid-black header bars inside the newspaper, aligned the horizontal fold crease exactly to the engraved plate notches, stripped duplicate `"TUCSON"` from the weather sub-strip, added `toc.ncx` de-duplicated top-up for all **4 briefing stories**, added Stoic quote snippets with unclipped attribution (`— Marcus Aurelius`) inside a light-header double-rule card, and expanded `INSIDE` to all **6 sections** with crisp dot leaders.

## What's New in v2.4.0

- **Engraved SD Broadsheet Plate (`morning_paper.bin`)**: **02 NEWS** now streams a bespoke `448×608` antique woodcut stacked-broadsheet plate (`/screensavers/[light/]morning_paper.bin`, `34,048 B`, PSRAM-cached) with a Sonoran rising sun & botanical laurel crest, double Oxford rules, mid-height fold notches, and a spotless cleared printing bed for live Bitter headlines, wire desk credit, fold crease, `THE BRIEFING`, `DAILY STOIC`, and dot-leader `INSIDE` directory (falling back to procedural chrome if missing).
- **Study & System Woodcut Vignettes**: Added bespoke `160×120` paired dark/light woodcut plates (`study_vignette.bin` owl/flashcards/hourglass on **03 STUDY -> Decks**, and `system_vignette.bin` compass/gear/quill on **05 SYSTEM -> Diagnostics**, `2,400 B` each, PSRAM-cached for `0` SD reads in `render()`).
- **112/118 Bespoke Per-Book Woodcut Icons**: Generated and packed Sheets 08 and 10–14 (Fiction, Sci-Fi, Philosophy, Vietnam, McCullough, Red Rising, Gentleman Bastard) bringing coverage to **112/118** books & omnibus volumes (final Sheet 15 awaits image-gen quota reset).
- **Bitter & Press-Plate CI Regression Gate**: Added `tools/sim/verify_bitter_ui.py` to `.github/workflows/build.yml` enforcing exact Bitter metrics, `[ RESUME ]`/`[ NEW ]` bracket clearance, Quick Command fit, exact dark/light plate polarity, `0` stray pixels inside the newspaper printing bed, and masthead/ear/colophon fit.

## What's New in v2.3.12

- **Exact Spine-Based Omnibus Partitions**: Omnibus volume transitions (cover plate, title, woodcut icon, `Book X/N`, finished credits, and per-volume time/ratings) now match real EPUB spine boundaries from `/.crosspoint/<hash>/book.bin` TOC against `/inkcards/omnibus/<hash8>.breaks` titles—plus optional explicit `title|spineIndex` entries emitted by `tools/build_omni_covers.py`—instead of relying on equal `progressPct / N` slices.
- **Automatic State Self-Healing**: Home, the `01 BOOKS` 3D Shelf, and Reader exit/sleep (even on brief visits or TOC jumps) now advance and persist exact `BKLD v2` omnibus completion automatically when you cross into a later sub-book.

## What's New in v2.3.11

- **Thickened Home Banners & Pills for Bitter**: Expanded `[ RESUME ]` / `[ NEW ]` bracket-pill padding (`+16 px` width, `+6 px` height, centered `+4 px` top offset), aligned the Home header to `44 px`, and bumped portrait index banners (`01 BOOKS..05 SYSTEM`) from `44 -> 46 px` tall so Bitter's taller brackets and slab serifs breathe cleanly.
- **Unseen-Only `02 NEWS` Notification**: Replaced the always-on `[ READY ]` pill with an unseen-only `[ NEW ]` badge tracked atomically in `/inkcards/state/news_seen.txt` (plus `.bak`). Home only shows `[ NEW ]` when a newer non-archived Morning Edition exists that hasn't been viewed in **02 NEWS** or opened in the reader yet.
- **Print-Realistic Morning Edition Broadsheet**: Parses full untruncated headlines, wire desk credit, lead deck, briefing bullets, section story counts (`OEBPS/front.xhtml`), and Daily Stoic author attribution (`OEBPS/stoic.xhtml`) inside a 3-sheet fanned newsprint stack with stippled shadow, framed `TUCSON, AZ` / `NO. 364 · FINAL` ear boxes, diamond printer ornaments, thick-thin Oxford & folio rules, dashed horizontal fold crease, double-bordered `DAILY STOIC` card, and dot-leader `INSIDE` directory.

## What's New in v2.3.10

- **Bitter Slab-Serif Built-In UI Font**: Replaced Ubuntu Sans across the built-in `8/10/12pt` UI faces with **Bitter SemiBold (`600`)** and **Bitter ExtraBold (`800`)**, keeping exact 1:1 vertical line metrics, Noto fallback scripts, and glyph compaction (`+13 KB` net), and widened the Home Quick Command overlay (`340 -> 376 px`) so `TOGGLE NIGHT INK` has clean breathing room.
- **Library Genre & Metadata Audit**: Added `tools/audit_library_metadata.py` (repaired 19 EPUBs on `D:\Books\`), bumped `CLIX_FOLD_VERSION` to `7` and `GENRE_VERSION` to `2`, filtered junk OPF subject tags (`Epub3`, `sci_history`, `sci_culture`, `Non-Fiction`), canonicalized genre/title/author casing, and added `/Books/<Folder>` fallback so valid books never fall into `Uncategorized`.
- **Morning Edition Broadsheet Preview**: Upgraded **02 NEWS** with a compact 3-row issue strip and stacked multi-sheet broadsheet front page featuring Oxford top rules, `TUCSON, AZ` / `FINAL ED.` ears, Bitter masthead centered on the front sheet, live dateline & Tucson weather ticker from `OEBPS/front.xhtml`, `[ LEAD STORY ]` banner, and a 2-column `THE BRIEFING` + framed `DAILY STOIC` + `INSIDE` sections index.

## What's New in v2.3.9

- **Alphabetical Library Sort Ignores `"The "`**: The `01 BOOKS` Index (`TITLE` sort and letter-bucket groups) now disregards leading `"The "` (so *The Black Swan* files under **B**, *The Road* under **R**, and *The Wealth of Nations* under **W**), while keeping search matching intact. Bumping `CLIX_FOLD_VERSION` rebuilds the index automatically while preserving arrival history.
- **Crisp Spine Titles & Smart Abbreviations**: Standing bookshelf spines (`136–152 px` tall for `40–56 px` clean panels) now strip subtitles first, then pick the cleanest vertical script: full bold `5×6` → full compact `3×5` → smart dotted monogram (skipping stop words) or clean single-word prefix.
- **Larger Cover Emblems (`40×40` / `32×32`)**: Upgraded shelf hero woodcut emblems from `32×32` → `40×40` and Home/side-preview emblems from `24×24` → `32×32` (`/screensavers/book_icons.bin`, `5,248 B`; per-book `/inkcards/book_icons/*.bin`, `328 B` each).

## What's New in v2.3.8

- **Idempotent i18n Codegen & Faster Workflow**: `scripts/gen_i18n.py` now skips rewriting generated `lib/I18n` files when their contents are unchanged, preventing unnecessary downstream C++ recompiles on incremental builds. Routine local verification skips slow Windows `pio run` (13–25 min) in favor of the ~30 s `cppcheck` + MSYS2 `-Werror` host suites + simulator gates, leaving full ESP32-S3 builds to GitHub Actions warm `ccache` (~2–4 min).

## What's New in v2.3.7

- **Bespoke Per-Book Woodcut Cover Emblems**: Every book cover on Home, the 3D Bookshelf hero, and the Shelf side previews now displays a perspective-tilted vintage woodcut emblem under the title. Individual per-book emblems live at `/inkcards/book_icons/<hash8>.bin` (and `<hash8>_p<part>.bin` for omnibus volumes, `200 B` each: `32×32` + `24×24`, PSRAM-cached with negative caching for `0` SD reads in `render()`), with a 16-icon keyword-matched atlas at `/screensavers/book_icons.bin` (`3,200 B`) serving as automatic fallback for newly added books.

## What's New in v2.3.6

- **Midnight Session Partitioning & Rollover Hardening**: Reading sessions that cross midnight (including New Year's Eve `12/31 -> 01/01`, month-ends, leap years, and Saturday -> Sunday week boundaries) now display your full session total on the `SESSION COMPLETE` card (e.g., `+50m`) with a compact per-day split line (`12/31 30m · 01/01 20m`), while partitioning time and page turns accurately into each local calendar day so daily goals, streaks, and `YEAR` / `WEEK` / `30D` buckets stay exact.
- **Immediate `04 STATS` Loading**: Opening `04 STATS` from Home now loads `reading_stats.rev`, `books_stats.rev`, and `study_log.rev` immediately instead of showing zeroed `WEEK`/`30D`/`YEAR` tabs until you cycle through `CARDS`. Also highlights today's weekday on fresh devices and filters out expired per-deck streaks.
- **Live Home Midnight Rollover & Unset-RTC Continuity**: Leaving Home open across midnight refreshes the daily goal ring and streak flame immediately, `StudyLog` and per-deck `Session` preserve streaks across unset-RTC -> valid-RTC jumps, and low-battery sleep deferral preserves in-progress reading timers.

## What's New in v2.3.5

- **Larger Daily Reading Goal Ring (`88px`)**: Enlarged the Home Hero goal ring (`r=44`, `80px` inner diameter) so 3-digit minute counts (`120/60m`, `180/120m`) fit comfortably with an automatic unit-drop fallback for unusually wide counts, while still hugging `14px` immediately after the left-aligned telemetry/omnibus text.
- **Faster ~2-Minute CI Pipeline**: `host-tests`, `build-x4c`, and `build-x4c-release` now start together in parallel (with parallelized `cppcheck` + host C++ suites inside `host-tests`), `kVersionStr`/`kVersionUpper` moved from `X4cTheme.h` to `X4cTheme.cpp` so version bumps no longer invalidate 20+ translation units in `ccache`, CI caches a slim `~/.pio-venv` and `.pio/libdeps/<env>`, and `push` triggers are scoped to `main` so tagging no longer spawns duplicate runs.

## What's New in v2.3.4

- **Home Hero Goal Ring Hugs Text**: The daily reading goal ring now sits `14px` immediately to the right of the left-aligned telemetry/omnibus text (clamped within `x<=460`) instead of leaving an empty gap to the right edge.

## What's New in v2.3.3

- **`cppcheck 2.23+` Cleanup (`ReviewStore::save()`)**: Made the chunk-buffer reset (`pos = 0u`) explicit after `flush()` in `lib/inkcards_core/ReviewState.cpp` to eliminate `[arrayIndexOutOfBoundsCond]` warnings without changing `INKR v2` output bytes.
- **Local Windows C++ & PlatformIO Gates**: Added `cppcheck`, MSYS2 `g++` `-Werror` host suites, `x4c_sim` BMP checks, and non-colliding local `pio run -e x4c` (`PLATFORMIO_CORE_DIR=C:\pio`) to `GEMINI.md` workspace verification rules.

## What's New in v2.3.2

- **Home Hero Alignment**: The daily reading goal ring now sits flush-right (`x=388..460`) above the progress bar while telemetry and omnibus lines stay left-aligned at `x=186` (flush with `[ RESUME ]`, book title, author, and the progress bar, with a `14px` gutter before the ring).
- **Bookshelf Omnibus Part Number**: The `01 BOOKS` 3D Bookshelf metadata line now displays the active omnibus volume (`Book X/N Omnibus`, via `computeActiveOmnibusPart`) matching Home and the cover plate instead of the completed count.

## What's New in v2.3.1

- **`use_ccache` `projenv["ENV"]["PATH"]` Fix**: `scripts/use_ccache.py` now mutates `target_env["ENV"]` directly instead of calling `.get("ENV")` / `isinstance(..., dict)`, preserving the toolchain `PATH` for `src/` compilation under PlatformIO/SCons.

## What's New in v2.3.0

- **Sub-8-Minute Parallel Cached CI Builds**: GitHub Actions now runs `build-x4c` and `build-x4c-release` in parallel with workflow concurrency cancellation, PlatformIO toolchain/package and pip wheel caching (`actions/cache@v4`), and rolling `ccache` compiler caching (`CCACHE_COMPILERCHECK=content`).
- **Opt-In `ccache` Hook (`scripts/use_ccache.py`)**: PlatformIO routes X4C compiler calls through `ccache` masquerade symlinks only when `X4C_CCACHE_BIN` is set (keeping local builds unchanged), and propagates `CCACHE_*` variables into SCons environments.
- **Idempotent Codegen & Patch Writes**: `scripts/build_html.py` and `scripts/patch_wolfssl.py` now skip rewriting unchanged headers so incremental timestamps stay intact.

## What's New in v2.2.3

- **CI Firmware Artifact Staging Fix**: GitHub Actions now stages and SHA-256-verifies `firmware_out/firmware.bin` immediately after the `x4c` build so the `inkcards-x4c-firmware` artifact is preserved and uploaded cleanly across the subsequent `x4c-gh_release` verification build.

## What's New in v2.2.2

- **Reliable USB Drive Disconnect Exit**: `UsbDriveActivity` now detects hardware USB VBUS loss (`600ms` debounce on boards with a dedicated `usbDetect` pin), tightens host-suspend timeout to `1.2s`, adds a **Hold `Back`** (`650ms`) manual disconnect escape hatch while connected, and triggers a clean first Home refresh after exiting.

## What's New in v2.2.0

- **Optical Top-Bar Vertical Centering**: Home (`BOOKWORM`) and OS status bars now align text, flame streak, clock, separator, pill badges, and battery glyph to the cap-height optical midline of the top bar instead of raw `lineHeight`.
- **Unified `07 Clock` Hub & `44px` Settings Chrome**: **05 SYSTEM -> Clock** now opens the complete Clock Hub (Timezone, DST, 12/24h Format, Header Clock toggle, Manual `Set Date & Time`, and `Sync Now (NTP)` on RTC boards). `Clock`, `About`, and `Status Bar` settings share the unified `44px` `SYS // ...` header (and `Status Bar` honors Night Ink cleanly).
- **Consolidated Atomic Writers & Error Hardening**: `InkCards` config/deck-index cache and `Library` genre/sort caches now share `x4c::writeAtomicVerified()` (`.tmp` -> verify -> `.bak` -> replace) and `inkcards::crc32Bytes()`. `Session::build()` now fails loudly on non-empty decks whose card records are unreadable.
- **Morning Edition Sync & Tooling Tests**: Added `python tools/sync_x4.py --morning-edition <dir>` (strict leap-year-validated `Morning_Edition_YYYY-MM-DD.epub` sync), expanded `test_storage_faults.cpp` (`RDST v3`, `X4PR v1`), and added `tools/test_deck_tools.py` to CI.

## Highlights from v2.1.0

- **Auto-Suspend Leeches (Optional Toggle)**: In **DECK // SETTINGS**, hold `Page Forward` (`650ms`) to toggle **Auto-Suspend Leeches** (`autoSuspendLeeches` in `/inkcards/config.ini`). When enabled, grading a card `Again` that hits `8+` lapses suspends it immediately (and `Page Back` undo cleanly restores it).
- **Live Queue Counts**: `DECK // MODE` shows live `flag`, `weak`, and `susp` counts, and `DECK // OPTIONS -> 2. Cram Weak Cards` displays the exact weak-card count.
- **Sortable `04 STATS -> BOOKS` Ledger**: Hold `Confirm` / `Next` on the `BOOKS` tab to cycle sort order across **TIME**, **RATE**, and **RECENT** (displayed in the header badge).
- **Offline Desktop Study & Reading Dashboard**: Run `python tools/study_dashboard.py` or `python tools/sync_x4.py --dashboard` to generate a single self-contained HTML5 report (`sync/dashboard.html`) with inline SVG charts (`30-day reading`, `30-day flashcard reviews`, `12-month reading`, and `A/H/G/E` grade bar), Paper/Night theme toggle, and sortable/searchable Book Ledger.

## Highlights from v2.0.0

- **Real 30-Day Study Analytics (`STLG v1`)**: Flashcard reviews now log exact daily counts, `Again / Hard / Good / Easy` grade distributions, study duration (capped at 5 min/card), streaks, and best streaks into CRC32-guarded `/inkcards/state/study_log.rev` (`176 B`, `.tmp`/`.bak` atomic writes). `04 STATS -> CARDS` displays genuine retention, study time, grade distribution, and 7-day activity (falling back gracefully to deck `.rev` history prior to your first v2.0 review).
- **Study Engine v2.0 (Multi-Cloze, Leech Detection & Card Suspend)**:
  - **Multi-Cloze Deletions**: Prompts with multiple `{{c1::...}}` and `{{c2::...}}` tokens mask every blank cleanly and show combined answers.
  - **Leech Detection**: Cards with `8+` lapses automatically display a `LEECH` badge alongside `FLAGGED` during study.
  - **Card Suspend / Unsuspend**: Hold `Page Forward` (`650ms`) on a study card to suspend it immediately out of standard, flagged, and weak-card queues (`INKR v2` compatible flag bit 1). Restore suspended cards from **DECK // OPTIONS -> 6. Unsuspend Cards**.
- **Unified OS Polarity Contract (`Activity::PolarityMode`)**: `ActivityManager` enforces a single declarative polarity mode (`HardwareInvert`, `NativePalette`, or `FramebufferInvert`) per screen across Night Ink and Paper Classic with zero double-inversion.
- **Native `480×800` Portrait Host Simulator**: Automated CI visual verification now renders authentic portrait `Home`, `Study Front`, `Study Back` (with live SM-2 v1.5 interval previews), and `STATS // CARDS` (`STLG v1` + `RDST v3`).
- **Highlights from v1.2–v1.5**: Zero-SD-read cached Home/Shelf UI plates, SM-2 v1.5 distinct interval previews (`Ag/Hd/Gd/Es`), `Cram Weak Cards`, global lock-free `P`/`F` panel refresh counters, recursive `/Fonts` scanning, 2-tier `650ms` Quick Highlight hold, hold-to-repeat Clock setter (`420ms`/`120ms`), single-pass File Browser, and full `.bak` clobber protection across all state files.

## Hardware Overview

The X4 Classic is a **buttons-only** e-reader (no touchscreen, no frontlight). Every screen uses two navigation zones:

- **Four Bottom Keys** (left to right): labeled directly along the bottom footer bar (`Back`, `Open`, `Prev`/`Up`, `Next`/`Down`, or study grades `Ag/Hd/Gd/Es`).
- **Two Side Page Keys**: `Page Back` (step up / previous item / previous page / undo last grade) and `Page Forward` (advance / next item / next page / flag card; hold `650ms` while studying to suspend card).
- **Power / Sleep Button**: short press sleeps to your rotating 12-slot artwork gallery; hold powers off or wakes.

### Battery & Flash Protection

- Reading progress, flashcard state, study logs, ratings, and preferences use **CRC32-guarded atomic writes** (`.tmp` -> read-back verify -> `.bak` -> replace).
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
3. **03 STUDY** — Spaced-repetition flashcard studio backed by pure integer SM-2 v1.5 scheduling, Practice mode, quizzes, timed mock exams, multi-cloze, leech detection, and card suspend.
4. **04 STATS** — Unified 5-tab analytics dashboard (`WEEK`, `30D`, `YEAR`, `BOOKS`, `CARDS`). Pressing `Back` returns directly to whichever screen opened it (`Home` or `STUDY`).
5. **05 SYSTEM** — Device, files, logs, and settings: `File Transfer`, `File Browser`, `Display & Theme`, `Reader`, `Controls`, `Sleep Art (12 Slots)`, `Clock`, `Diagnostics`, `User Manual`, `Field Notes`, `Ratings Log`, and `Device & Network` (`General`, `Library`, `Network`).

The bottom band uses symmetric `20px` outer margins: your flush-right tabular **ALL-TIME** ledger (`BOOKS`, `PAGES`, `TIME`, `BEST STREAK`) beside the centered botanical leaf plate.

### Quick Command Overlay (Hold `Confirm` on Home)

Holding `Confirm` on Home opens 5 instant actions:

1. **Toggle Night Ink** (`NIGHT` / `PAPER`)
2. **New Day (+1)** (offline-safe manual day rollover)
3. **Quick Transfer** (opens `File Transfer`)
4. **Full Refresh** (clears e-ink ghosting immediately)
5. **Sleep Now** (enters deep sleep and renders the sleep artwork screen; preserves Quick Resume / Transparent sleep frames)

## 01 BOOKS — Unified Shelf & 5-Tab Index

`01 BOOKS` on Home always opens the **3D Shelf**. Both views share the exact same `44px` header and `52px` footer: pressing `Index` switches from the 3D Shelf to the 5-Tab Index, and pressing `Back` (`Shelf`) from the top-level Index unwinds cleanly back to the 3D Shelf (and `Back` on the 3D Shelf returns straight to **Home**).

### 3D Shelf View

- **Header**: `BOOKS // SHELF`, `BOOKS // READING`, or `BOOKS // READ` with `[x/y]` badge.
- **Bottom buttons**: `Back` | `Open` | `Filter` (`ALL` / `READING` / `READ`) | `Index` (1-tap switch to 5-tab Index).
- **Side keys**: `Page Back` steps left; `Page Forward` steps right.
- **Dynamic Omnibus Covers**: Displays `/inkcards/omni_covers/<fnv1a32_hex8>_p<part>.bmp` when present before falling back to the cached EPUB cover or procedural hardcover binding.

### 5-Tab Index View

- **Header**: `BOOKS // RECENT (N)`, `BOOKS // TITLE (N)`, `BOOKS // AUTHOR (N)`, `BOOKS // GENRE (N)`, or `BOOKS // READ (N)` with crisp vector search icon. Inside a drilled-in section, the header shows `BOOKS // <TAB>: <SECTION> (N)`.
- **Auto-Condensed Sections**: `RECENT` shows opened (unfinished) books only. `TITLE` (letters), `AUTHOR`, and `GENRE` auto-condense into section rows with book counts; press `Confirm` to open a section and view its books.
- **Bottom buttons**:
  - On book/section rows: `Shelf` (`Back` returns to 3D Shelf) | `Open` | `Filter` (tap to cycle `RECENT`/`TITLE`/`AUTHOR`/`GENRE`/`READ`; hold for **Library View** picker & **3D Bookshelf**) | `Search` (filters across all 5 tabs including `READ`).
  - Inside a drilled-in section: `Sections` (`Back`) | `Open` | `Prev` (`Left`) | `Next` (`Right`) to step between sections without backing out.
  - On the 5-tab strip: `Shelf` (or `Sections`) | `Sort` (reverses direction) | `< Tab` (`Left`) | `Tab >` (`Right`).
- **Side keys**: `Page Back` / `Page Forward` move through rows and up to the 5 vector-icon tab strip.
- **Row Options** (hold `Confirm` on a book row): `Mark as Read` / `Move to Library`, `Rate Book (1–5*)`, `Pin to Up Next` / `Remove from Up Next`, `Delete`, `Rebuild Index`.

## Reading Mode Controls

- **Top-Right Timer Pill**: Classic bold boxed pill (`0m` or `12m · 1h 18m left`) with a tight 4px gap above line 1 (no double-stacked blank margin).
- **Side Page Keys**: turn pages backward or forward (`0` SD writes on page turns).
- **Hold Confirm (0.65s)**: toggle **Focus Mode** — hides the inline timer and reclaims the full book margin.
- **Sleep / Wake**: elapsed reading time flushes cleanly before sleep and resumes tracking automatically on wake.
- **System Docs**: opening `/inkcards/docs/user_manual.epub` does not pollute your personal reading stats or last-book hero.

## 02 NEWS — Morning Edition Reader

- Place daily generated EPUBs in `/MorningEdition/` (or `/MorningEdition/archive/`) named `Morning_Edition_YYYY-MM-DD.epub`.
- Editions **7 or more days old** are automatically moved to `/MorningEdition/archive/` when opening **02 NEWS** (guarded by valid clock date, `< 10%` battery write protection, and non-overwrite check).
- Calendar dates are strictly validated (including leap years) so the Home `READY` tag matches unarchived editions waiting in `/MorningEdition/`.

## 03 STUDY — Spaced Repetition & Exam Studio

Eight built-in decks are included in `decks/` (`World Trivia`, `Science Foundations`, `US History`, `World Geography`, `College Algebra`, `Lit & Philosophy`, `Logic & Sharp Vocab`, `Macroeconomics CLEP`). Supports **Study** (fixed-point SM-2 v1.5 with live footer interval previews), **Practice** (non-mutating Study All), **Cram Flagged**, **Cram Weak Cards**, **Multiple-Choice Quiz**, **True/False**, **Timed Mock Exam**, **Multi-Cloze deletions**, **Leech badges** (`>= 8` lapses), and **Card Suspend/Unsuspend**.

| Key | Grade | Effect |
|---|---|---|
| 1 | `Again` (`Ag`) | Resets reps, logs lapse, re-queues intraday |
| 2 | `Hard` (`Hd`) | Shortest positive interval (`3d` at `reps=1`, distinct scaled interval at `reps>=2`) |
| 3 | `Good` (`Gd`) | Standard SM-2 interval (`6d` at `reps=1`, EF-scaled thereafter) |
| 4 | `Easy` (`Es`) | Longest interval (`8d` at `reps=1`, EF capped at `5.0`) |

- **Tap `Page Forward`**: toggle flag on current card.
- **Hold `Page Forward` (`650ms`)**: suspend current card out of normal/flagged/weak study queues.
- **Tap `Page Back`**: undo the previous grade (restores both `.rev` schedule and `study_log.rev` telemetry).
- **Hold `Page Back` (`650ms`)**: quick-peek the deck's linked `800×480` landscape **Reference Sheet** (returns straight to the same card on `Back`).
- **Hold `Confirm` on `DECK // MODE` / Hold `Page Forward` on `STUDY // DECKS`**: open the linked Reference Sheet directly (`REF 01` Macroeconomics CLEP, `REF 02` College Algebra, `REF 03` Logic, Fallacies & Biases, `REF 04` Field, Stoic & NATO).
- **Inside Reference Sheet Viewer**: `Prev`/`Next` (or Side Up/Down) flips across all 4 plates, `Confirm` toggles the slim bottom HUD bar, and `Back` restores portrait cleanly.
- **DECK // OPTIONS (7 rows)**: `Reference Sheet`, `Cram Flagged Cards`, `Cram Weak Cards` (with live weak count), `Timed Mock Exam`, `Deck Settings` (including **Auto-Suspend Leeches** via Hold `Page Forward`), `Reset .rev Progress`, `Unsuspend Cards`.

## 04 STATS — Unified 5-Tab Analytics

Cycle across all 5 tabs with `Next` / `Prev` / `Page Forward`:
1. **WEEK (1/5)**: Sun–Sat calendar week bar chart.
2. **30D (2/5)**: Rolling 30-day pages & minutes and pages/hour velocity.
3. **YEAR (3/5)**: 12-month bar chart preserving >30-day history.
4. **BOOKS (4/5)**: Full `BookLedger` breakdown with finished count, total time/pages, average star rating, omnibus progress, and top books. Hold `Next` / `Confirm` to cycle sort order (**TIME** / **RATE** / **RECENT**).
5. **CARDS (5/5)**: Dual `STUDY` / `READ` 7-day pulse bars, real `STLG v1` streak, retention %, total reviews, study time, `A/H/G/E` grade bar, deck/card counts, and 7-day study activity chart.

Pressing `Back` returns straight to **Home** when launched from `04 STATS`, or to **Decks** when launched from `03 STUDY`.

## 05 SYSTEM — Device, Files & Logs

1. **File Transfer** — USB Drive (auto-exits on VBUS unplug or Hold `Back` to safely disconnect), Wi-Fi upload/sync, Calibre, and OPDS.
2. **File Browser** — Direct microSD card browsing (single-pass scan with `[MIXED]` folder badges).
3. **Display & Theme** — Toggle **Paper Classic** vs **Night Ink** (`FULL_REFRESH` on polarity flip).
4. **Reader** — Font, margin, spacing, and reading behavior.
5. **Controls** — Front/side button layout preferences.
6. **Sleep Art (12 Slots)** — View all 12 plates on one screen, navigate with Side `Up`/`Down`, toggle plates in the 12-bit mask, `PIN` or `CYCLE`, and press `Preview` for full-screen gallery inspection.
7. **Clock** — Unified Clock Hub (Timezone, DST, 12/24h Format, Header Clock toggle, Manual `Set Date & Time` with hold-to-repeat `420ms`/`120ms`, and `Sync Now (NTP)`).
8. **Diagnostics** — Firmware version (`V2.6.7`), real process-wide panel refresh counts (`P`/`F`), recursive `/Fonts` count, refresh cadence row (`10` / `20` / `30` / `OFF`), and CRC32 SD self-test.
9. **User Manual** — Opens this guide right from `/inkcards/docs/user_manual.epub`.
10. **Field Notes** — Browse and read `.md`/`.txt` notes in `/notes/`.
11. **Ratings Log** — Rated and finished books (including individual completed omnibus parts) cached from `BookLedger` with inline 1–5★ rating, clear, per-volume time tracking (`~` marks a proportional legacy estimate), and quick `Open` / `Inspect Book`.
12. **Device & Network** — Submenu opening `General` (language, keyboard, OTA/SD update, About), `Library` (rebuild index, metadata, recents), and `Network` (Wi-Fi, Bluetooth page turner, KOReader sync, OPDS).
13. **Demo Mode** — Toggle sandboxed testing mode (`ON`/`OFF`) so others can test the device without modifying your reading progress, stats, or deck reviews.

## Night Ink & Paper Classic Polarity

- Every `Activity` declares a single authoritative `PolarityMode` (`HardwareInvert`, `NativePalette`, or `FramebufferInvert`) enforced centrally by `ActivityManager::renderTaskLoop()`.
- Toggle between **Paper Classic** (`themeId = 0`) and **Night Ink** (`themeId = 1`) from Home Quick Command, `Display & Theme -> Night Mode`, Reader Menu, or Diagnostics; all entry points share a single active theme source with `HALF_REFRESH` / `FULL_REFRESH` on polarity flips.
- List/Reader views and popups keep consistent Night Ink polarity with zero double-inversion; 1-bit XTC comic/manga art preserves natural positive polarity.

## Wi-Fi Sync & Desktop Tools

```powershell
python tools/sync_x4.py --ip <DEVICE_IP> --all --snapshot --sync-ratings --dashboard
python tools/sync_x4.py --summarize-local --dashboard
python tools/study_dashboard.py --status sync/study_status.json --out sync/dashboard.html
python tools/sync_x4.py --ip <DEVICE_IP> --decks --books "C:\path\to\books"
python tools/sync_x4.py --verify --sd-root D:\
python tools/sync_x4.py --sync --sd-root D:\ --morning-edition "C:\path\to\MorningEdition"
python tools/build_omni_covers.py --books-dir D:\Books --out-dir D:\inkcards\omni_covers
```

`sync_x4.py` validates `INKR v2`, `RDST v3`, `BKLD v2`, `X4PR v1`, and `STLG v1` (`study_log.rev`) in memory with IEEE CRC32 checks, includes the parsed 30-day study log inside `sync/study_status.json`, and builds an offline HTML dashboard when `--dashboard` is passed.
