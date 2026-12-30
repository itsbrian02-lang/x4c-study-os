# X4C Study OS v14.1 — SD-Only Assets (`dist/sd_assets/`)

All heavy `800×480` 1-bit monochrome plates live on the microSD card (zero embedded Flash arrays). Each `.bin` file is exactly **`48,000` bytes** (MSB-first, bit `0` = black, bit `1` = white, upright `480×800` rotated into the X4 Classic's `800×480` panel via `phyX = ly, phyY = 479 - lx`).

## Sleep Screens (`/screensavers/` — 12 Canonical Slots)

`slot1.bin`..`slot12.bin` (48,000 B each) + dark/light home leaves (`7,952 B` each):
- `/screensavers/home_leaf.bin` (Night Ink)
- `/screensavers/light/home_leaf.bin` (Paper Classic)

Home renders `home_leaf.bin` centered inside the right column (`x=260..460`, `200px` wide) without modifying the underlying file dimensions.

## Omnibus Part Covers (`/inkcards/omni_covers/`)

```powershell
python tools/build_omni_covers.py --books-dir D:\Books --out-dir D:\inkcards\omni_covers
```

## Reference Plates (`/refsheets/`)

Four `800×480` 1-bit reference sheets (`48,000 B` each): `ref1.bin`..`ref4.bin`.

## Owner's Manual (`/inkcards/docs/`)

- `user_manual.epub` — Deterministic EPUB compiled from `USER_MANUAL.md` via `python tools/build_manual_epub.py`. Accessible from **05 SYSTEM -> User Manual**.

## Field Notes (`/notes/`)

Optional `.md` and `.txt` notes displayed in **05 SYSTEM -> Field Notes**.

## Verification

```powershell
python tools/sync_x4.py --verify --sd-root D:\
```
