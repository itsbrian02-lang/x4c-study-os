# X4C Study OS — SD-Only Assets (`dist/sd_assets/`)

All heavy `800×480` 1-bit monochrome plates live on the microSD card (zero embedded Flash arrays). Each `.bin` file is exactly **`48,000` bytes** (MSB-first, bit `0` = black, bit `1` = white, upright `480×800` rotated into the X4 Classic's `800×480` panel via `phyX = ly, phyY = 479 - lx`).

## Sleep Screens (`/screensavers/` — Main 8-Slot Rotation)

| File | Plate | Framing |
|---|---|---|
| `slot1.bin` | Pine Squirrel | Double hairline + corner diamonds + finials |
| `slot2.bin` | Sonoran Nights | Unframed full-bleed night sky |
| `slot3.bin` | Smoke Dragon | Thin double-hairline scroll frame + corner brackets |
| `slot4.bin` | Desert Owl | Almanac double border, notched corners, 4-pt stars |
| `slot5.bin` | Botanica | Apothecary beaded frame, `FIG. 05 // BOTANICA` |
| `slot6.bin` | Botanical Skull | Victorian double border, stepped corners |
| `slot7.bin` | Ammonitida | Haeckel ammonite fossils, thin double-hairline frame |
| `slot8.bin` | Staghorn Ferns | Haeckel *Filicinae* plate, thin double-hairline frame |

All 8 plates are enabled via `HighScoreData::sleepMask = 0xFFu` and appear directly in **Sleep Screen Gallery (`01/08`–`08/08`)**, **Sleep Screen Manager**, **OS Diagnostics (`8/8 OK`)**, and automatic sleep rotation.

## Reference Sheets (`/refsheets/`)
- `ref1.bin` — Macroeconomics Formulas (`800×480` landscape, auto-inverts under `Night Ink`)
- `ref2.bin` — College Algebra Identities (`800×480` landscape, auto-inverts under `Night Ink`)
