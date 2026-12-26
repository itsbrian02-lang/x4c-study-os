# SD-Backed Extra Font Packs (`/Fonts/`)

Keep built-in Flash fonts lean by placing `.xtf` font packs on the microSD card under `D:\Fonts\` (FAT32 is case-insensitive, so `/fonts/` and `/Fonts/` resolve identically).

CrossPoint's `SdCardFontSystem` loads `.xtf` packs on demand with safe missing-file fallback to the default Flash font. Select active fonts from **Settings → Font**.

## Currently Staged Packs on X4 Classic SD (`D:\Fonts\`)
- `26-Bitter.xtf` (276 KB) — serif slab editorial
- `26-Lexend.xtf` (220 KB) — high-legibility sans
- `26-NotoSerif.xtf` (288 KB) — classic serif (26pt)
- `30-NotoSerif.xtf` (368 KB) — classic serif (30pt)

Diagnostics (`Almanac → Diagnostics & Theme`) scans `/Fonts/` and reports the live `.xtf` count.
