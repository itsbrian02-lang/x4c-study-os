# Xteink X4 Classic — Owner's Guide (X4C OS v12.16F)

Welcome to your **Xteink X4 Classic** running **X4C OS v12.16F**. Designed for distraction-free reading, spaced-repetition study, and quiet offline focus, your device pairs a crisp E-Ink screen with tactile physical buttons and weeks of battery life.

> **Read On-Device:** This entire guide is built into your X4 Classic under **06 GAMES → Almanac & Diag → User Manual** (it stays hidden from your Library and never alters your Recent Books or reading stats).

---

## 1. Quick Start (First 5 Minutes)

### Powering On & Boot Screen
* **Turn On / Wake:** Press and hold the **Power** button until the screen flashes.
* **Boot Screen:** You will see the woodcut leaf emblem, the **X4C // OS v12.16** title, and your **battery meter** at the bottom center.
* **Post-Reboot `SET DATE & TIME` Continuity Screen:** After a hard reboot, firmware flash, or full battery drain (when the ESP32-S3 RTC loses continuity), the device prompts once with **`SET DATE & TIME`**, pre-filled from your last known study day (defaulting to `12:00`). Use **Up/Down** (or **Left/Right**) to adjust `YEAR`, `MONTH`, `DAY`, `HOUR`, `MINUTE`, **Select** to advance/confirm, or **SKIP** to continue offline. Normal deep-sleep wakes skip straight to **Home**. You can also adjust the clock anytime in **Settings → Clock → Set Date & Time**.
* **Safe Mode (Recovery):** If you ever need to bypass custom themes, hold the **Back** button while powering on.

### Understanding the Battery Indicator
Your X4 Classic uses a **shrinking-joint battery meter** in both the Boot screen and the top-right status bar:
* **Full / High Charge:** A long rolled body with a lit tip and rising smoke wisp.
* **Low Charge (10% or below):** The meter shrinks down to a short stub.
* **Empty (0%):** The lit tip and smoke disappear.
* **Automatic Low-Battery Save Protection:** Below **10% battery**, the device automatically pauses background progress and settings writes to protect your reading history, flashcards, and game saves from corruption. Plug in a USB-C cable to charge before continuing.

### Loading Your First Books (USB Drive Mode)
1. From the **Home** screen, select **03 TRANSFER** (or press **Select** on **TRANSFER**).
2. Choose **USB Drive**.
3. Connect your X4 Classic to your computer using a USB-C data cable.
4. Open the drive on your computer and copy your `.epub` (or `.txt` / `.md` / `.xtc`) files into the **`Books/`** folder on the SD card.
5. **Always safely eject** the drive from your computer before unplugging the cable. Your device will return to the Home screen automatically.

---

## 2. Physical Controls & Navigation

Your X4 Classic has **four front buttons** along the bottom bezel, **two side page buttons**, and a **Power** button.

| Button | Short Press | Hold (Long Press) |
| :--- | :--- | :--- |
| **Power** | Sleep / Wake (configurable in Settings) | Power off / Restart |
| **Front 1 (Back)** | Go back / Close menu / On Home: resume last book | Hold at boot for Safe Mode |
| **Front 2 (Select)** | Open / Confirm / In Reader: open Reader Menu | **On Home:** Open Quick Commands<br>**In Library:** Reverse sort (or Row Options / Delete)<br>**In Reader:** Toggle Focus Mode (or custom action) |
| **Front 3 (Left / Up)** | Move selection up or left | **In Reader:** Save quick highlight (`SAVED`); hold again within 4s to undo (`HL UNDONE`) |
| **Front 4 (Right / Down)** | Move selection down or right | Continuous scroll / fast step |
| **Side Up (Page Back)** | **In Reader:** Previous page<br>**In InkCards / Games:** Step back one level (or Undo last card grade during Study) | Chapter skip (when enabled in Settings) |
| **Side Down (Page Forward)** | **In Reader:** Next page<br>**In InkCards:** Open Stats / Tools / Star card<br>**In Games:** Open Chill Tools / New Game / Next Puzzle | Chapter skip (when enabled in Settings) |

> **Tip:** You can customize front-button roles, side-button orientation, and power-button shortcuts anytime under **04 SETTINGS → Controls**.

---

## 3. The Home Screen Explained

Your Home screen is organized into four clean zones:

1. **Top Status Bar:**
   * **Left:** `X4C // OS` branding.
   * **Right:** Your **reading streak** badge (e.g., `5D` once you have an active daily streak), your **battery percentage**, and the **shrinking-joint battery glyph**.
2. **Active Book Card (Hero):**
   * Displays your current book's cover, **RESUME** badge, title, author, and a bottom readout showing **completion %** and **total time spent in this book** (e.g., `42% · 1h 12m`).
   * **60m Daily Goal Ring:** Positioned on the right side of the hero card, the circular ring fills clockwise toward your daily **60-minute** reading target and displays a checkmark once met.
   * **Progress Bar:** Runs full-width beneath the hero card.
3. **Command Grid (`01`–`06`):**
   * `01 BROWSE` — Browse raw folders and files on your SD card.
   * `02 LIBRARY` — Your organized book catalog with tabs, search, and your `READ` shelf.
   * `03 TRANSFER` — Connect via USB Drive, Wi-Fi, Calibre, or Web transfer.
   * `04 SETTINGS` — Display, Reader, Controls, Clock, Fonts, and System preferences.
   * `05 INKCARDS` — Spaced-repetition flashcards, quizzes, exams, and 30-day stats.
   * `06 READ HUB` — Shelf (Pct / Time), full Library, File Browser, **The Morning Edition**, **Reading Stats (W/M/Y)**, Field Notes Inbox, and Highlights.
   *(If Plugins or OPDS servers are enabled, an extra tile appears in the grid.)*
4. **Bottom Split Band:**
   * **Left (`ALL-TIME` Ledger):** Shows your lifetime **BOOKS** finished, **PAGES** turned, **TIME** read, and **BEST STREAK**.
   * **Right:** Woodcut botanical leaf artwork.

### Quick Commands Overlay (Hold Select on Home)
Hold **Select** on the Home screen to open the **Quick Command** menu with 7 instant shortcuts:
1. **SLEEP NOW** — Put the device to sleep immediately.
2. **INKCARDS** — Jump straight to your flashcard decks.
3. **READ HUB** — Open the dedicated Reading Hub (shelf, Morning Edition, stats, highlights, quick capture).
4. **THEME TOGGLE** — Switch between **Night Ink** (white text on black) and **Paper Classic** (black text on white).
5. **MORNING ED.** — Open the newest-first Morning Edition archive browser.
6. **NEW DAY (+1)** — Manually advance your logical reading day by 1 day (useful when traveling or reading completely offline without Wi-Fi clock sync).
7. **SLEEP MODE** — Cycle screensaver mode between **AUTO**, **DARK**, **LIGHT**, and **PIN**.

---

## 4. Your Library & The `READ` Shelf

Open **02 LIBRARY** to browse all books on your SD card.

### The 5 Icon Tabs
Use the Left/Right or Up/Down buttons to highlight the top tab bar and switch between:
1. **RECENT** *(Clock icon)* — Recently opened books first, followed by newly added books.
2. **TITLE** *(Book icon)* — Alphabetical by book title.
3. **AUTHOR** *(Person icon)* — Grouped by author name.
4. **GENRE** *(Tag icon)* — Grouped by EPUB subject/genre (`Uncategorized` appears at the end).
5. **READ** *(Checkmark box)* — Your dedicated shelf of completed books.

* **Dynamic Header:** The top header updates to show the active tab and book count, such as `TITLE (14)` or `READ (3)`.
* **Reverse Sort:** Highlight the active tab in the top bar and hold **Select** to flip between ascending and descending order (shown by a small sort triangle next to the tab icon).
* **Search:** When focused on the tab bar, press **Previous / Left** to open the on-screen keyboard and filter by title, author, or genre. Press **Back** to clear the search.
* **Automatic & Manual `READ` Shelf:**
  * Reaching **99% or higher** in any book automatically marks it as finished, increments your `ALL-TIME` **BOOKS** counter, and moves it to the **READ** tab.
  * To move a book manually, highlight it and hold **Select** to open Row Options, then choose **Mark as Read** (or **Move to Library** when inside the **READ** tab).
* **Pro Shortcut:** Hold **Up** inside the Library to jump straight to the **Read Shelf** sorted by completion percentage and time read.

---

## 5. Reading Books

### Turning Pages & Navigation
* **Next / Previous Page:** Press **Side Down** / **Side Up** (or tap/swipe if touch is enabled).
* **Chapter Skip:** Hold a side page button (if enabled in **Settings → Controls → Side Buttons**) to jump forward or backward by chapter.
* **Reader Menu:** Press **Select** while reading to open the Reader Menu:
  * **Select Chapter** — Jump to any chapter in the table of contents.
  * **Bookmarks / Toggle Bookmark** — Save or jump to bookmarked pages.
  * **Go to Percent** — Jump to an exact percentage in the book.
  * **Text Settings** — Adjust font family (from `/Fonts/`), font size, line spacing, margins, and alignment.
  * **Rotate Screen** — Switch between Portrait and Landscape orientations.

### Night Ink vs. Paper Classic
* Flip your theme anytime from **Home → Hold Select → THEME TOGGLE**.
* In **Night Ink**, pages render as crisp white text on a true black background, while embedded book covers and illustrations automatically preserve their **normal polarity** so artwork and photos never look like photo negatives.

### Focus Mode, Quick Highlights & Session Summary
* **Reading Timer Pill (Non-Overlapping Header):** By default, a small pill in the top-right corner shows your current session time (e.g., `12m`). In `v12.0`, a dedicated top header band is reserved so body text never overlaps the timer pill at any font size or margin. Once you have read at least 3 pages and 1 minute, it also estimates your remaining time in the book (e.g., `12m | ~2h 10m`).
* **Omnibus Sub-Book Counting & Dynamic Part Covers:** Multi-book omnibus EPUBs can define exact sub-book counts (`2–16`) via `/inkcards/omnibus/<bookHash>.breaks`, crediting each sub-book to `booksFinished` once as you cross its boundary without double-counting. In `v12.13`, running `python tools/build_omni_covers.py --sd-root D:\` generates crisp 1-bit BMP covers (`/inkcards/omni_covers/<hash>_p<part>.bmp`) for every sub-book; **Home** and **SHELF** automatically shift to the active part cover as you progress.
* **1–5 Star Book Ratings & Calibre Sync:** Rate any book `1–5★` from the **Library** or **READ** options menu (**Rate Book (1-5*)**). Ratings persist crash-safely in `books_stats.rev` (`BKLD v2`) and sync to Calibre (`0–10` scale) via `python tools/sync_x4.py --sync-ratings`.
* **The Morning Edition (Daily Paper):** Place `Morning_Edition_YYYY-MM-DD.epub` issues in `/MorningEdition/` (older issues in `/MorningEdition/archive/`). Open the newest-first Archive browser via **Home → 06 READ HUB → The Morning Edition** or **Home → Hold Select → MORNING ED.** Issues are automatically excluded from your Book Library, Recent Books, and reading stats.
* **Focus Mode:** Hold **Select** while reading to hide the timer pill (`FOCUS ON` / `FOCUS OFF`) for a completely clean page.
* **Quick Highlight:** Hold **Left** (`0.9s`) while reading to append a timestamped entry for your current book and page percentage to `/sync/highlights.md` (`SAVED`). Hold **Left** again within 4 seconds to undo (`HL UNDONE`).
* **Automatic Session Tracking:** When you exit a book or put the device to sleep after reading for **2 minutes or more**, a **Session Complete** card briefly summarizes your `+Xm` read, active streak, weekly/monthly/yearly totals, and daily goal progress.

---

## 6. Daily Goals, Streaks & Offline Clock

* **60-Minute Daily Goal:** Every reading session automatically adds your pages and minutes to today's total. The Home screen ring and `STATS 30D` bar chart track your progress toward **60 minutes per day**.
* **Streaks:** Reading on consecutive days builds your daily streak (`1D`, `2D`, etc.) and updates your **BEST STREAK** record.
* **Setting the Clock (Wi-Fi Sync or Manual):** Go to **04 SETTINGS → System → Clock → Sync Time** to sync via Wi-Fi, or **Set Date & Time** to set the clock manually. Once set, the clock persists across every screen's status bar.
* **Calendar Weeks, Months & Years:** Weekly stats follow a true **Sunday–Saturday** calendar week (resetting every Sunday at midnight), yearly buckets map to distinct **Gregorian calendar months (Jan–Dec)**, and crossing **Jan 1** resets yearly totals so prior-year stats never bleed into the new year—all while **preserving your daily reading streak** across Sunday, month-end, leap-day (Feb 29), and New Year's rollovers.
* **Offline Day Anchoring & `NEW DAY`:** Your X4 Classic remembers your last known date across reboots even without Wi-Fi. If you are traveling or staying completely offline, use **Home → Hold Select → NEW DAY (+1)** to roll over to a new day cleanly—resetting your daily `60m` ring while preserving your streak.
* **STATS 30D Screen (3 Views):** Open **Home → 06 READ HUB → Reading Stats (W/M/Y)** (or press **Side Down** from InkCards Decks) to view the full telemetry dashboard. Press **Select** (or **Side Down**) to cycle **30D** (rolling 30-day chart, Active Days, Goal Hits), **WEEK** (Sun–Sat calendar week chart), and **YEAR** (Jan–Dec calendar months chart). Every view displays your reading time, pages, avg `p/hr`, current & **Best Streak**, **Books Started / Finished**, **Omnibus Parts**, average **star rating**, and **Book Ledger** with `★` ratings and `DONE` badges. Press **Up / Down** to toggle between Reading stats and **Cards** study stats.

---

## 7. InkCards (Flashcards & Quizzes)

Open **05 INKCARDS** to study with spaced repetition or test yourself with quizzes.

### Studying & Rating Cards
1. Highlight a deck and press **Open** (`Select`). *(Hold **Select** on the Decks list to toggle deck sorting.)*
2. Choose **Study Due + New** for scheduled reviews and the remaining daily allowance of new cards.
   * On the front of a card, press **Hint** (button 1, if the card has a hint) or any other front button to reveal the answer.
   * Rate your recall using the 4 bottom buttons: **Again** (1), **Hard** (2), **Good** (3), or **Easy** (4).
   * Press **Side Down** to **Star / Flag** a card; press **Side Up** to **Undo** your last grade.
3. **Quiz & True/False:** From the deck menu, choose **Quiz** (4-choice `A/B/C/D`) or **True/False** for quick practice without altering your spaced-repetition schedule.
4. **Tools & Settings:** Press **Side Down** on a deck's Mode screen to open **Tools** (Flagged Cards, Timed Exam, Deck Settings, or Reset Progress).
   * Inside **Deck Settings**, you can adjust your **Daily New Card Cap** (`5` to `100`, default `20`), **Full Refresh Cadence**, and **Flip Direction** (`Front->Back`, `Back->Front`, or `Random`).

### Extra practice and timed exams

* From the deck mode screen, press **Side Down** twice, then **Study All**. Each rating advances one card. The session score is temporary. Practice grades leave due dates, streaks and new-card counts unchanged. Flag changes still save.
* When the study clock is unavailable, this menu also offers **New Day**. Use it once at the start of a new study day. It advances the offline study date across decks.
* Press **Side Down** once from the deck mode screen, then **Exam**. The exam samples up to 15 cards and gives you 30 seconds per question as one shared time limit. The timer refreshes every five seconds. Unanswered questions count against the score and appear in **Mistakes**.
* Four-choice exams and quizzes need three distinct wrong answers for each card. Add alternatives separated by vertical bars in the hint field, or use a deck with at least four distinct answers.
* **Reset Progress** replaces the selected deck’s review history with an empty verified save. Back up your SD card before resetting. If a warning says the old backup remains, check the card before continuing.

### Adding Custom Decks
Copy `.deck` files into **`/inkcards/`** or **`/inkcards/decks/`** on your SD card. They will appear automatically the next time you open InkCards.

---

## 8. Games, Chill Tools & Almanac

Open **06 GAMES** to access offline games and study utilities.

### Included Games
* **Sudoku (Easy & Medium):**
  * **Buttons:** `Right` (1), `Down` (2), `Num+` (3), `Clear` (4).
  * **Side Up:** Save & exit to Hub. **Side Down:** Start a new puzzle.
* **2048:**
  * **Buttons:** Slide `Left` (1), `Up` (2), `Down` (3), `Right` (4).
  * **Side Up:** Save & exit to Hub. **Side Down:** New game.
* **Minesweeper (9×9):**
  * **Buttons:** `Right` (1), `Down` (2), `Open` (3), `Flag` (4).
  * **Side Up:** Exit to Hub. **Side Down:** New board.
* **Chess Puzzles:**
  * **Buttons:** `Right` (1), `Down` (2), `Pick/Go` (3), `Next` (4).
  * **Side Up:** Exit to Hub. **Side Down:** Next puzzle.
* **High Scores:** View your best 2048 score, Sudoku solves, Minesweeper clears, and Chess mates.

### Chill Tools (Press Side Down from Games Hub, or select "Chill Tools")
* **Pomodoro Focus Timer:** Switch between `25/5` and `50/10` focus/break intervals (`Start`/`Pause`, `Reset`, `25/5` or `50/10`).
* **Dice & Coin Lab:** Roll `Coin`, `D6`, `D20`, or `2D6`.
* **Breathing Pacer:** Guided `4-7-8` or `Box (4-4-4-4)` breathing box animation.
* **Daily Chill Quote:** Browse 24 offline focus quotes (`Rand`, `Prev`, `Next`).
* **Sleep Screen Gallery & Manager:** Preview all **12 built-in sleep plates**, toggle individual plates `ON`/`OFF`, or **Pin** your favorite plate. *(Custom `.bmp` images placed in `/screensavers/` override the built-in plates.)*

### Almanac & Diagnostics (Select "Almanac & Diag" from Games Hub)
* **Reference Sheets:** View 4 built-in reference plates (`/refsheets/ref1.bin`–`ref4.bin`: Macro Formulas, Algebra Identities, Logic & Biases, and Field & NATO).
* **Field Notes (`/notes`):** Read `.txt` or `.md` notes stored in `/notes/` (press **Side Down** to toggle larger text).
* **Daily Checklist:** Interactive 5-item study checklist.
* **Pocket Writer:** Browse 10 creative writing prompts.
* **Quick Capture Inbox:** Log quick timestamped tags (`NOTE`, `IDEA`, `QUOTE`, `TASK`) to `/sync/inbox_notes.txt`.
* **Diagnostics & Theme:** Check SD card asset health, free space, battery, and switch themes.

---

## 9. Connectivity, File Transfer & Settings

Open **03 TRANSFER** from the Home screen to move books, fonts, or flashcards:
* **Join Network:** Connect to your Wi-Fi network for clock sync, OPDS catalogs, or wireless transfer.
* **Connect to Calibre:** Stream books directly from Calibre's wireless device server on your local network.
* **Create Hotspot / Web Server:** Turn your X4 Classic into a local Wi-Fi hotspot and upload files from any phone or computer web browser.
* **USB Drive:** Mount the SD card directly over USB-C (always eject safely before unplugging).

Open **04 SETTINGS** to configure:
* **Display:** Sleep timeout, sleep screen style, and Home layout.
* **Reader:** Text Settings (fonts, size, margins, spacing), orientation, and status bar options.
* **Controls:** Power button actions, Front button remapping, Side button layout, and Touch/Tap zones.
* **Library:** Metadata indexing, Recent-only mode, and automatic `READ` folder behavior.
* **General:** Language, Keyboard layout, Clock & Timezone, Wi-Fi, SD Firmware Update, and About.

---

## 10. SD Card Folder Reference

| Folder Path | Purpose |
| :--- | :--- |
| `/Books/` | Place your `.epub`, `.txt`, `.md`, and `.xtc` e-books here. |
| `/Fonts/` | Place custom `.xtf` font files here. |
| `/inkcards/` & `/inkcards/decks/` | Place `.deck` flashcard files here. |
| `/screensavers/` | Optional custom `.bmp` sleep screens (overrides the 12 built-in plates). |
| `/notes/` | Plain-text `.txt` or `.md` files readable in Almanac → Field Notes. |
| `/refsheets/` | Reference sheet plates (`ref1.bin`–`ref4.bin`). |
| `/sync/highlights.md` | Quick highlights saved while reading. |
| `/sync/inbox_notes.txt` | Quick Capture tags logged from Almanac / Read Hub. |
