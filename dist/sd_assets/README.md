# X4C Study OS — SD Card Assets

Copy these folders to the root of your Xteink X4 Classic microSD card (`D:\`):

- `screensavers/slot1.bin` .. `slot6.bin` -> `D:\screensavers\` (all 6 upright `480x800` dark scratchboard, pre-rotated for panel)
  - Slot 1: Pine Squirrel
  - Slot 2: Sonoran Nights
  - Slot 3: Smoke Dragon
  - Slot 4: Desert Owl
  - Slot 5: Botanica
  - Slot 6: Botanical Skull
- `refsheets/ref1.bin`, `ref2.bin` -> `D:\refsheets\` (`800x480`)
  - `ref1.bin`: Macroeconomics CLEP Formulas + AD/SRAS/LRAS graph
  - `ref2.bin`: College Algebra Identities + Parabola/Unit Circle

Each `.bin` file is a raw 48,000-byte 1bpp CrossPoint panel framebuffer (MSB-first, `bit 0 = black`, `bit 1 = white`). Moving them out of Flash reclaims **384,000 bytes** of firmware space. If an asset is missing from SD, the firmware displays a clean built-in typography fallback card without crashing.
