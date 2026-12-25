# InkCards + quizzes for the Xteink X4 Classic
CrossPoint Reader (keeps e-book reading) plus an InkCards home-menu entry. Both projects are MIT licensed.

## Build
1. Create a GitHub repo and upload everything in this folder, including `.github`.
2. Actions tab > Build X4 Classic firmware > Run workflow.
3. Download the `inkcards-x4c-firmware` artifact (firmware.bin).

## Install
Back up the stock firmware first. Easiest route: install official CrossPoint (X4 Classic) from its web flasher,
copy firmware.bin to the SD card, then use CrossPoint's SD firmware update in Settings.
X4 Classic only. Some China-market units block custom firmware.

## Decks
Copy .deck files to `/inkcards/decks/`. Make them with the InkCards companion:
`inkcards convert my.csv -o my.deck --name "My deck"` (columns: front, back, hint, notes).
For your own wrong answers, set hint to `wrong1|wrong2|wrong3`. Otherwise they come from other cards.

## Controls (bottom buttons, left to right)
| Screen | 1 | 2 | 3 | 4 |
|---|---|---|---|---|
| Deck list | Home | Open | Up | Down |
| Mode | Back | Study | Quiz | True/False |
| Study, answer shown | Again | Hard | Good | Easy |
| Quiz | A | B | C | D |
| True/False | True | False | | |
| Score | Done | Retry missed | | |

Side page-back button: go up one level. Study needs the clock set. Quizzes don't change study scheduling.
Home entry appears in list themes, not the cover-grid theme.
