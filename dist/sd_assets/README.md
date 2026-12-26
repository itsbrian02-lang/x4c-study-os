# X4C Study OS — SD-Only Assets (`dist/sd_assets/`)

All heavy `800×480` 1-bit monochrome plates live on the microSD card (zero embedded Flash arrays). Each `.bin` file is exactly **`48,000` bytes** (MSB-first, bit `0` = black, bit `1` = white, upright `480×800` rotated into the X4 Classic's `800×480` panel via `phyX = ly, phyY = 479 - lx`).

## Sleep Screens (`/screensavers/`)

| File | Plate | Framing | Rotation Status |
|---|---|---|---|
| `slot1.bin` | Pine Squirrel | Double hairline + corner diamonds + finials | Active (Slots 1–6) |
| `slot2.bin` | Sonoran Nights | Unframed full-bleed night sky | Active (Slots 1–6) |
| `slot3.bin` | Smoke Dragon | Thin double-hairline scroll frame + corner brackets | Active (Slots 1–6) |
| `slot4.bin` | Desert Owl | Almanac double border, notched corners, 4-pt stars | Active (Slots 1–6) |
| `slot5.bin` | Botanica | Apothecary beaded frame, `FIG. 05 // BOTANICA` | Active (Slots 1–6) |
| `slot6.bin` | Botanical Skull | Victorian double border, stepped corners | Active (Slots 1–6) |
| `slot7.bin` | **Incense & Brass** | Hairline frame, rising smoke ribbons, `FIG. 07 // SMOKE` | **Bonus SD-only** |
| `slot8.bin` | **Lowrider Herbarium** | Wire-spoke wheel + 7-blade leaf, `FIG. 08 // HERBARIUM` | **Bonus SD-only** |

### Using Bonus Plates (`slot7.bin`, `slot8.bin`)
`HighScoreData::sleepMask` is a fixed 6-bit mask (`0x3Fu`) keeping `games_core` and `.sav` binary compatibility untouched. To swap a bonus plate into your active rotation without reflashing, simply back up any of `slot1.bin`–`slot6.bin` and copy `slot7.bin` or `slot8.bin` into that slot filename on `D:\screensavers\`.

## Reference Sheets (`/refsheets/`)
- `ref1.bin` — Macroeconomics Formulas (`800×480` landscape, auto-inverts under `Night Ink`)
- `ref2.bin` — College Algebra Identities (`800×480` landscape, auto-inverts under `Night Ink`)
