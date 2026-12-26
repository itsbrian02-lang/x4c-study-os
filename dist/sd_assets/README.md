# X4C Study OS — SD-Only Assets (`dist/sd_assets/`)

All heavy `800×480` 1-bit monochrome plates live on the microSD card (zero embedded Flash arrays). Each `.bin` file is exactly **`48,000` bytes** (MSB-first, bit `0` = black, bit `1` = white, upright `480×800` rotated into the X4 Classic's `800×480` panel via `phyX = ly, phyY = 479 - lx`).

## Sleep Screens (`/screensavers/` — Main 10-Slot Rotation)

| File | Plate | Dark Ground (`Night Ink` / `Retro`) | Light Ground (`Paper Classic`) |
|---|---|---|---|
| `slot1.bin` | Pine Squirrel | `/screensavers/slot1.bin` | `/screensavers/light/slot1.bin` |
| `slot2.bin` | Sonoran Nights | `/screensavers/slot2.bin` | `/screensavers/light/slot2.bin` |
| `slot3.bin` | Smoke Dragon | `/screensavers/slot3.bin` | `/screensavers/light/slot3.bin` |
| `slot4.bin` | Desert Owl | `/screensavers/slot4.bin` | `/screensavers/light/slot4.bin` |
| `slot5.bin` | Botanica | `/screensavers/slot5.bin` | `/screensavers/light/slot5.bin` |
| `slot6.bin` | Botanical Skull | `/screensavers/slot6.bin` | `/screensavers/light/slot6.bin` *(natural polarity)* |
| `slot7.bin` | Incense & Brass | `/screensavers/slot7.bin` | `/screensavers/light/slot7.bin` |
| `slot8.bin` | Lowrider Herbarium | `/screensavers/slot8.bin` | `/screensavers/light/slot8.bin` |
| `slot9.bin` | Luna Moth | `/screensavers/slot9.bin` | `/screensavers/light/slot9.bin` |
| `slot10.bin` | Hourglass Flora | `/screensavers/slot10.bin` | `/screensavers/light/slot10.bin` |

### Theme Routing Behavior
- **`Paper Classic` (`themeId == 0`) & `Retro Terminal` (`themeId == 2`):** Loads `/screensavers/light/slot{N}.bin` first; falls back cleanly to `/screensavers/slot{N}.bin` if missing.
- **`Night Ink` (`themeId == 1`):** Loads `/screensavers/slot{N}.bin` (dark ground, white ink).

### Copy Steps for Your microSD Card (`D:\`)
```powershell
New-Item -ItemType Directory -Path 'D:\screensavers\light' -Force | Out-Null
Copy-Item 'dist\sd_assets\screensavers\slot*.bin' 'D:\screensavers\' -Force
Copy-Item 'dist\sd_assets\screensavers\light\slot*.bin' 'D:\screensavers\light\' -Force
```

To regenerate plates (with CLAHE, edge-aware etching, Bayer+Atkinson stipple blend, and contact sheets):
```powershell
python tools/import_art.py --slots 7,8 --invert --gild --clahe-blend 0.25 --etch 0.26 --stipple-blend 0.22
python tools/import_art.py --slots 7,8 --light --contact
```

## Reference Sheets (`/refsheets/`)
- `ref1.bin` — Macroeconomics Formulas (`800×480` landscape, auto-inverts under `Night Ink`)
- `ref2.bin` — College Algebra Identities (`800×480` landscape, auto-inverts under `Night Ink`)

## Extra SD Fonts (`/Fonts/`)
Place additional `.xtf` e-ink font packs directly in `D:\Fonts\` (FAT32 case-insensitive; CrossPoint's `SdCardFontSystem` loads them on demand with safe fallback to the built-in Flash font if missing). See `dist/sd_assets/fonts/README.md` for details.
