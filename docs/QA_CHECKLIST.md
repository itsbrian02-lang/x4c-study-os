# X4C Study OS v9.5 — Hardware QA & Soak Checklist

Target hardware: **Xteink X4 Classic (`x4c`)** — ESP32-S3, 16 MB Flash, 8 MB PSRAM, 800×480 monochrome e-ink, button-only.

## 1. Boot, Safe Mode, Diagnostics & Refresh Calibration
- [ ] Cold boot renders custom framed **X4C // STUDY OS** splash (zero SD I/O, double-line border, corner ticks, firmware version footer).
- [ ] Hold `Back` during boot (Safe Mode check) lands cleanly on minimal recovery menu bypassing custom themes/screensavers.
- [ ] **Diagnostics (`X4C V9.5`)** reports `Dark: 8/8 OK`, `Light: 8/8 OK`, `Ref: 2/2`, `Fnt: 4/4`, free SD space, `Batt d<delta>%`, active cadence (`10/20/30/OFF`), and SD CRC32 round-trip PASS.
- [ ] Theme flips (`Night Ink` ↔ `Paper Classic` ↔ `Retro Term`) trigger clean `HALF_REFRESH` / `FULL_REFRESH` clears without ghosting; theme-neutral menu hops stay `FAST_REFRESH`.
- [ ] `Retro Terminal` uses tightened anti-ghosting cadence (half of configured prose cadence).

## 2. 8-Slot Dark + Light Screensaver Deck (RTC No-Repeat Shuffle Bag)
- [ ] Slots 1–8 (`Pine Squirrel`, `Sonoran Nights`, `Smoke Dragon`, `Desert Owl`, `Botanica`, `Botanical Skull`, `Incense & Brass`, `Lowrider Herbarium`) all exact `48,000 B`.
- [ ] `Night Ink` routes to `/screensavers/slot{1..8}.bin`; `Paper Classic` & `Retro Terminal` route to `/screensavers/light/slot{1..8}.bin` (natural-polarity Slot 6 skull preserved).
- [ ] Randomized rotation visits every enabled slot once before repeating (zero back-to-back repeats).
- [ ] Single `kSleepClean` flash per sleep (no preceding blank white flash).
- [ ] Quick-Cmd `06 SLEEP MODE` cycles `AUTO` → `DARK` → `LIGHT` → `PIN` and persists atomically in `highscores.sav` (`32 B` CRC32).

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
- [ ] `python tools/sync_x4.py --verify` checks `D:\` parity against `dist/sd_assets/` (`10/10` dark, `10/10` light, `4/4` fonts, `MANIFEST OK`).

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
