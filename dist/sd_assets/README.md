# X4C Study OS v14.0 — SD-Only Assets (`dist/sd_assets/`)

All heavy `800×480` 1-bit monochrome plates live on the microSD card (zero embedded Flash arrays). Each `.bin` file is exactly **`48,000` bytes** (MSB-first, bit `0` = black, bit `1` = white, upright `480×800` rotated into the X4 Classic's `800×480` panel via `phyX = ly, phyY = 479 - lx`).

## Sleep Screens (`/screensavers/` — 12 Canonical Slots)

| File | Plate | Notes |
|---|---|---|
| `slot1.bin` | Sonoran Diamondback | Canonical 48,000 B plate |
| `slot2.bin` | Recycler Rig | Canonical 48,000 B plate |
| `slot3.bin` | Outlaw Firearms | Canonical 48,000 B plate |
| `slot4.bin` | Botanical Leaf | Canonical 48,000 B plate |
| `slot5.bin` | Guitar & Joint | Canonical 48,000 B plate |
| `slot6.bin` | Chess Knight | Canonical 48,000 B plate |
| `slot7.bin` | Cliffside Pine | Canonical 48,000 B plate |
| `slot8.bin` | Books, Skull & Jar | Canonical 48,000 B plate |
| `slot9.bin` | Canyon Campfire | Canonical 48,000 B plate |
| `slot10.bin` | The Sublime Sun | Canonical 48,000 B plate |
| `slot11.bin` | Mario World | Canonical 48,000 B plate |
| `slot12.bin` | LA Galaxy | Canonical 48,000 B plate |

Home leaf plates (`7,952 B` each):
- `/screensavers/home_leaf.bin` (Night Ink)
- `/screensavers/light/home_leaf.bin` (Paper Classic)

Sleep art behavior is controlled via `X4PR` (`system_prefs.rev`):
- `sleepPolarityMode`: `0 = CYCLE` (cycles enabled slots in the 12-bit `sleepArtMask`), `1 = PIN` (shows `pinnedSleepSlot` `0..11`).
- Custom `.bmp` files added to `/screensavers/` are matched case-insensitively.

## Omnibus Part Covers (`/inkcards/omni_covers/`)

Generate matching 1-bit BMP covers for multi-book omnibus EPUBs:

```powershell
python tools/build_omni_covers.py --books-dir D:\Books --out-dir D:\inkcards\omni_covers
```

Named `<fnv1a32_hex8>_p<part>.bmp` (1-indexed), matching `BookLedger::computeBookHash()` byte-for-byte.

## Reference Plates (`/refsheets/`)

Four `800×480` 1-bit reference sheets (`48,000 B` each):
- `ref1.bin` — Macroeconomics Formulas
- `ref2.bin` — College Algebra Identities
- `ref3.bin` — Logic, Fallacies & Biases
- `ref4.bin` — Field, Stoic & NATO Codes

## Owner's Manual (`/inkcards/docs/`)

- `user_manual.epub` — Deterministic EPUB compiled from `USER_MANUAL.md` via `python tools/build_manual_epub.py`. Accessible from **06 SYSTEM -> User Manual**.

## Field Notes (`/notes/`)

Optional `.md` and `.txt` notes displayed in **04 JOURNAL -> Field Notes**.

## Verification

```powershell
python tools/sync_x4.py --verify --sd-root D:\
```

Checks all 12 canonical sleep slots, dark/light `home_leaf.bin`, 4 reference sheets, `user_manual.epub`, `omni_covers/*.bmp`, fonts, and `release_manifest.json` (`sourceAudit`). Exits `1` if an explicitly provided `--sd-root` is not mounted.
