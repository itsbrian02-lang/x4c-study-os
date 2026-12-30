#include "GamesActivity.h"

#include <Arduino.h>
#include <Bitmap.h>
#include <BookLedger.h>
#include <Epub.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <esp_random.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include <HalDisplay.h>
#include "CrossPointSettings.h"
#include "activities/X4cTheme.h"
#include "activities/boot_sleep/SleepActivity.h"
#include <ReadingStats.h>
#include "RecentBooksStore.h"
#include "activities/inkcards/InkCardsActivity.h"
#include "util/BookProgress.h"
#include "activities/refsheets_art.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr char kGamesDir[] = "/games";
constexpr char kNotesDir[] = "/notes";
constexpr char kSudokuSave[] = "/games/sudoku.sav";
constexpr char k2048Save[] = "/games/2048.sav";
constexpr char kHighScoreSave[] = "/games/highscores.sav";
constexpr char kTodoSave[] = "/inkcards/todo.rev";
constexpr char kSelfTestTmp[] = "/games/.selftest.tmp";
constexpr int kFullRefreshEvery = 12;
constexpr int kMargin = 20;

// Reset HalFile without ever calling HalFile::close() (avoids impl==nullptr assert
// and double-close): ~Impl() takes StorageLock, closes FsFile, and nulls impl.
void safeClose(HalFile& f) { f = HalFile{}; }

bool writeAtomic(const char* path, const std::vector<uint8_t>& data) {
  const std::string temp = std::string(path) + ".tmp";
  HalFile f;
  if (!Storage.openFileForWrite("GAM", temp, f) || !f) {
    safeClose(f);
    return false;
  }
  const size_t wrote = data.empty() ? 0u : f.write(data.data(), data.size());
  safeClose(f);
  if (wrote != data.size()) {
    Storage.remove(temp.c_str());
    return false;
  }
  if (!Storage.replaceFile(temp.c_str(), path)) {
    Storage.remove(temp.c_str());
    return false;
  }
  return true;
}

bool readFileAll(const char* path, std::vector<uint8_t>& out, size_t maxBytes) {
  out.clear();
  if (!Storage.exists(path)) return false;
  HalFile f;
  if (!Storage.openFileForRead("GAM", path, f) || !f) {
    safeClose(f);
    return false;
  }
  const uint32_t sz = f.size();
  if (sz == 0u || sz > maxBytes) {
    safeClose(f);
    return false;
  }
  out.resize(sz);
  const int got = f.read(out.data(), sz);
  safeClose(f);
  if (got != static_cast<int>(sz)) {
    out.clear();
    return false;
  }
  return true;
}

const char* themeLabel(uint8_t id) {
  return (id == 1u) ? "Night Ink" : "Paper Classic";
}

constexpr int kQuoteCount = 24;
const char* const kChillQuotes[kQuoteCount] = {
    "Slow is smooth, and smooth is fast.",
    "One flashcard at a time beats zero flashcards every day.",
    "Stay hydrated, unclench your jaw, review your due queue.",
    "Deep breath in. Let the cramming panic float away.",
    "Spaced repetition is just legal cheat codes for your brain.",
    "You don't need to know it all tonight. Just tomorrow's piece.",
    "Good notes are a gift to your future sleepy self.",
    "If you can explain it simply, you actually own it.",
    "Progress hides in boring, consistent 15-minute sessions.",
    "Close the 40 browser tabs. Open one quiet page.",
    "A rested mind recalls twice as much as a fried one.",
    "Desert air, cold water, zero notifications.",
    "Curiosity > perfection. Keep asking why.",
    "Miss a card? Awesome — you just found a blind spot early.",
    "Don't mistake frantic rereading for actually remembering.",
    "Silence is a feature, not a missing soundtrack.",
    "Future you is going to love that you studied for 20 minutes today.",
    "Little hinges swing big doors. Do one more card.",
    "Keep your signal high and your mental noise floor low.",
    "Your attention is expensive. Spend it on what compounds.",
    "Take the 5-minute break before your focus snaps, not after.",
    "Read slowly enough to notice the good sentences.",
    "Peace is remembering you don't have to rush this.",
    "Stay high on curiosity, stay sharp on the fundamentals.",
};

constexpr int kPromptCount = 10;
const char* const kWriterPrompts[kPromptCount] = {
    "A train stops in the middle of the Sonoran desert at 3 AM. One door opens.",
    "Two rival librarians discover a book that writes back when annotated.",
    "Write the final voicemail someone refuses to delete.",
    "An astronaut notices a tiny campfire blinking on the dark side of the moon.",
    "Describe a diner where everyone orders a memory instead of coffee.",
    "A storm knocks out power across Tucson. Nobody checks their phone.",
    "Start a scene with: 'The receipt was dated six years from Tuesday.'",
    "Two old friends fix a broken radio and tune into tomorrow's weather.",
    "Write a 150-word portrait of a place that smells like rain on hot asphalt.",
    "Someone finds a locked matchbox inside a secondhand encyclopedia.",
};

std::string formatMmSs(uint32_t totalSec) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%02u:%02u", static_cast<unsigned>(totalSec / 60u),
                static_cast<unsigned>(totalSec % 60u));
  return buf;
}

std::string formatHhMmSs(uint32_t totalSec) {
  char buf[20];
  std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", static_cast<unsigned>(totalSec / 3600u),
                static_cast<unsigned>((totalSec / 60u) % 60u), static_cast<unsigned>(totalSec % 60u));
  return buf;
}

}  // namespace

namespace { bool s_openReadHubNext = false; bool s_openReadShelfNext = false; bool s_openMorningEditionNext = false; int s_lastShelfSel = 0; }
void GamesActivity::openReadHubNext() { s_openReadHubNext = true; }
void GamesActivity::openReadShelfNext() { s_openReadShelfNext = true; }
void GamesActivity::openMorningEditionNext() { s_openMorningEditionNext = true; }

namespace {
bool isDigitChar(char c) { return c >= '0' && c <= '9'; }

// Strict match for Morning_Edition_YYYY-MM-DD.epub (zero regex heap bloat).
bool parseMorningEditionDate(const std::string& name, std::string& outIso, std::string& outLabel) {
  constexpr size_t kLen = 31u;  // len("Morning_Edition_YYYY-MM-DD.epub")
  if (name.size() != kLen) return false;
  if (name.compare(0u, 16u, "Morning_Edition_") != 0) return false;
  if (name.compare(26u, 5u, ".epub") != 0 && name.compare(26u, 5u, ".EPUB") != 0) return false;
  if (name[20] != '-' || name[23] != '-') return false;
  for (size_t idx : {16u, 17u, 18u, 19u, 21u, 22u, 24u, 25u}) {
    if (!isDigitChar(name[idx])) return false;
  }
  outIso = name.substr(16u, 10u);
  const int yr = atoi(outIso.substr(0u, 4u).c_str());
  const int mo = atoi(outIso.substr(5u, 2u).c_str());
  const int dy = atoi(outIso.substr(8u, 2u).c_str());
  static const char* const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (mo < 1 || mo > 12 || dy < 1 || dy > 31) {
    outLabel = "Morning Edition · " + outIso;
    return true;
  }
  char buf[48];
  snprintf(buf, sizeof(buf), "%s %d, %04d", kMonths[mo - 1], dy, yr);
  outLabel = buf;
  return true;
}
}  // namespace

void GamesActivity::loadMorningEditions() {
  morningEditions.clear();
  auto scan = [this](const char* dirPath, bool archived) {
    HalFile dir = Storage.open(dirPath);
    if (!dir || !dir.isDirectory()) {
      safeClose(dir);
      return;
    }
    for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      char buf[128] = {};
      entry.getName(buf, sizeof(buf));
      const bool isDir = entry.isDirectory();
      safeClose(entry);
      if (isDir || buf[0] == '.' || buf[0] == '\0') continue;
      std::string iso;
      std::string lbl;
      if (!parseMorningEditionDate(buf, iso, lbl)) continue;
      morningEditions.push_back(MorningEditionItem{iso, lbl, std::string(dirPath) + "/" + buf, archived});
    }
    safeClose(dir);
  };
  scan("/MorningEdition", false);
  scan("/MorningEdition/archive", true);
  std::sort(morningEditions.begin(), morningEditions.end(),
            [](const MorningEditionItem& a, const MorningEditionItem& b) {
              if (a.dateIso != b.dateIso) return a.dateIso > b.dateIso;
              return !a.archived && b.archived;
            });
  if (morningSel >= static_cast<int>(morningEditions.size())) morningSel = 0;
}

void GamesActivity::onEnter() {
  Activity::onEnter();
  Storage.mkdir(kGamesDir);
  Storage.mkdir(kNotesDir);
  movesSinceFullRefresh = 0;
  comboStep = 0;
  seedCounter = esp_random() | 1u;
  loadHighScores();
  SleepActivity::setSleepMask(highScores.sleepMask);
  SleepActivity::setPinnedArt(highScores.pinnedSleep);
  SleepActivity::setSleepPolarityMode(highScores.sleepPolarityMode);
  sleepPreviewIdx = static_cast<int>(SleepActivity::currentArtIndex());
  quoteIdx = static_cast<int>(esp_random() % static_cast<uint32_t>(kQuoteCount));
  promptIdx = static_cast<int>(esp_random() % static_cast<uint32_t>(kPromptCount));
  chess.loadPuzzle(0u);
  loadTodos();
  resetPomo();
  if (s_openReadShelfNext) {
    s_openReadShelfNext = false;
    loadReadShelf();
    return show(Screen::ReadShelf);
  }
  if (s_openMorningEditionNext) {
    s_openMorningEditionNext = false;
    morningSel = 0;
    loadMorningEditions();
    return show(Screen::MorningEdition);
  }
  if (s_openReadHubNext) {
    s_openReadHubNext = false;
  }
  readHubSel = 0;
  show(Screen::ReadHub);
}

void GamesActivity::onExit() {
  if (screen == Screen::Sudoku) saveSudoku();
  if (screen == Screen::Game2048) save2048();
  if (highScoresDirty) saveHighScores();
  Activity::onExit();
}

int GamesActivity::releasedSlot() const {
  static constexpr MappedInputManager::Button kButtons[4] = {
      MappedInputManager::Button::Back,
      MappedInputManager::Button::Confirm,
      MappedInputManager::Button::Left,
      MappedInputManager::Button::Right,
  };
  const auto m = mappedInput.mapLabels("0", "1", "2", "3");
  const char* at[4] = {m.btn1, m.btn2, m.btn3, m.btn4};
  for (int i = 0; i < 4; ++i) {
    if (!at[i] || at[i][0] < '0' || at[i][0] > '3' || at[i][1] != '\0') continue;
    const int idx = at[i][0] - '0';
    if (mappedInput.wasReleased(kButtons[idx])) return i;
  }
  return -1;
}

void GamesActivity::show(Screen s) {
  screen = s;
  if (s == Screen::Pomodoro) {
    pomoLastTickMs = millis();
    pomoLastDrawnMin = 9999u;
  } else if (s == Screen::Breathing) {
    breathCycleStartMs = millis();
    breathLastSec = 9999u;
  } else if (s == Screen::SleepGallery) {
    sleepPreviewIdx = static_cast<int>(SleepActivity::currentArtIndex());
  } else if (s == Screen::NotesList) {
    loadNotesList();
  }
  requestUpdate();
}

void GamesActivity::loadHighScores() {
  highScoresDirty = false;
  std::vector<uint8_t> data;
  const char* const kPaths[2] = {kHighScoreSave, "/games/highscores.sav.bak"};
  for (const char* path : kPaths) {
    if (readFileAll(path, data, 128u) && highScores.deserialize(data.data(), data.size())) {
      return;
    }
  }
  highScores = games::HighScoreData{};
}

void GamesActivity::saveHighScores() {
  highScoresDirty = true;
  if (powerManager.getBatteryPercentage() < 10u) return;
  std::vector<uint8_t> data;
  highScores.serialize(data);
  const std::string temp = std::string(kHighScoreSave) + ".tmp";
  const std::string bak = std::string(kHighScoreSave) + ".bak";
  HalFile wf;
  if (!Storage.openFileForWrite("GAM", temp, wf) || !wf) {
    safeClose(wf);
    return;
  }
  const size_t wrote = wf.write(data.data(), data.size());
  safeClose(wf);
  if (wrote != data.size()) {
    Storage.remove(temp.c_str());
    return;
  }
  std::vector<uint8_t> back;
  games::HighScoreData verifyHs;
  if (!readFileAll(temp.c_str(), back, 128u) || !verifyHs.deserialize(back.data(), back.size())) {
    Storage.remove(temp.c_str());
    return;
  }
  bool rotatedBak = false;
  if (Storage.exists(kHighScoreSave)) {
    rotatedBak = Storage.replaceFile(kHighScoreSave, bak.c_str());
  }
  if (!Storage.replaceFile(temp.c_str(), kHighScoreSave)) {
    if (rotatedBak) (void)Storage.replaceFile(bak.c_str(), kHighScoreSave);
    Storage.remove(temp.c_str());
    return;
  }
  highScoresDirty = false;
}

void GamesActivity::loadSudoku() {
  std::vector<uint8_t> data;
  if (!readFileAll(kSudokuSave, data, 512u) || !sudoku.deserialize(data.data(), data.size())) {
    sudoku.newGame(menuSel == 1 ? 1u : 0u, seedCounter++);
  }
}

void GamesActivity::saveSudoku() {
  if (powerManager.getBatteryPercentage() < 10u) return;
  std::vector<uint8_t> data;
  sudoku.serialize(data);
  (void)writeAtomic(kSudokuSave, data);
}

void GamesActivity::load2048() {
  std::vector<uint8_t> data;
  if (!readFileAll(k2048Save, data, 256u) || !g2048.deserialize(data.data(), data.size())) {
    g2048.newGame(seedCounter++);
  }
}

void GamesActivity::save2048() {
  if (powerManager.getBatteryPercentage() < 10u) return;
  if (g2048.bestScore() > highScores.best2048) {
    highScores.best2048 = g2048.bestScore();
    saveHighScores();
  }
  std::vector<uint8_t> data;
  g2048.serialize(data);
  (void)writeAtomic(k2048Save, data);
}

void GamesActivity::loadNotesList() {
  noteFiles.clear();
  HalFile dir = Storage.open(kNotesDir);
  if (!dir || !dir.isDirectory()) {
    safeClose(dir);
    return;
  }
  for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    char buf[128] = {};
    entry.getName(buf, sizeof(buf));
    const std::string name = buf;
    const bool isDir = entry.isDirectory();
    safeClose(entry);
    if (isDir || name.empty() || name[0] == '.') continue;
    const bool isTxt = name.size() > 4u && name.compare(name.size() - 4u, 4u, ".txt") == 0;
    const bool isMd = name.size() > 3u && name.compare(name.size() - 3u, 3u, ".md") == 0;
    if (isTxt || isMd) noteFiles.push_back(name);
  }
  safeClose(dir);
  std::sort(noteFiles.begin(), noteFiles.end());
  if (noteSel >= static_cast<int>(noteFiles.size())) noteSel = 0;
}

void GamesActivity::openSelectedNote() {
  if (noteFiles.empty()) return;
  const std::string path = std::string(kNotesDir) + "/" + noteFiles[noteSel];
  std::vector<uint8_t> raw;
  if (!readFileAll(path.c_str(), raw, 16384u)) {
    noteContent = "(Could not read note)";
  } else {
    noteContent.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
  }
  noteOffset = 0u;
  show(Screen::NotesView);
}

void GamesActivity::loadTodos() {
  todos.clear();
  std::vector<uint8_t> data;
  if (!readFileAll(kTodoSave, data, 4096u) || data.size() < 8u) return;
  if (data[0] != 'T' || data[1] != 'D' || data[2] != 'O' || data[3] != '1') return;
  const size_t payloadLen = data.size() - 4u;
  if (games::crc32Bytes(data.data(), payloadLen) != games::readU32Le(&data[payloadLen])) return;
  size_t pos = 4u;
  while (pos < payloadLen) {
    const size_t nl = static_cast<size_t>(
        std::find(data.begin() + static_cast<std::ptrdiff_t>(pos),
                  data.begin() + static_cast<std::ptrdiff_t>(payloadLen), '\n') -
        data.begin());
    if (nl > pos + 1u) {
      TodoItem it;
      it.done = (data[pos] == '1');
      it.text.assign(reinterpret_cast<const char*>(&data[pos + 1u]), nl - (pos + 1u));
      todos.push_back(std::move(it));
    }
    pos = nl + 1u;
  }
  if (todos.empty()) {
    todos.push_back({"Review Macro CLEP deck", false});
    todos.push_back({"Read 20 pages", false});
    todos.push_back({"Hydrate & stretch", false});
  }
}

void GamesActivity::saveTodos() {
  if (powerManager.getBatteryPercentage() < 10u) return;
  std::vector<uint8_t> buf = {'T', 'D', 'O', '1'};
  for (const auto& it : todos) {
    buf.push_back(it.done ? '1' : '0');
    buf.insert(buf.end(), it.text.begin(), it.text.end());
    buf.push_back('\n');
  }
  const uint32_t crc = games::crc32Bytes(buf.data(), buf.size());
  const size_t off = buf.size();
  buf.resize(off + 4u);
  games::appendU32Le(&buf[off], crc);
  (void)writeAtomic(kTodoSave, buf);
}

void GamesActivity::loadReadShelf() {
  shelfItems.clear();
  std::string lastTitle;
  uint32_t lastMins = 0u;
  {
    const char* const kRsPaths[2] = {"/inkcards/state/reading_stats.rev", "/inkcards/state/reading_stats.rev.bak"};
    for (const char* rp : kRsPaths) {
      std::vector<uint8_t> raw;
      if (!readFileAll(rp, raw, 512u)) continue;
      const bool isV1 = (raw.size() == 128u && raw[4] == 1u);
      const bool isV2 = (raw.size() == 256u && raw[4] == 2u);
      const bool isV3 = (raw.size() == 320u && raw[4] == 3u);
      if ((!isV1 && !isV2 && !isV3) || raw[0] != 'R' || raw[1] != 'D' || raw[2] != 'S' || raw[3] != 'T') continue;
      const size_t pl = isV1 ? 124u : (isV2 ? 252u : 316u);
      if (games::crc32Bytes(raw.data(), pl) != games::readU32Le(&raw[pl])) continue;
      lastTitle.assign(reinterpret_cast<const char*>(&raw[46]), strnlen(reinterpret_cast<const char*>(&raw[46]), 64u));
      lastMins = games::readU32Le(&raw[110]);
      break;
    }
  }
  auto normTitle = [](const std::string& s) {
    size_t a = 0u;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1u] == ' ' || s[b - 1u] == '\t' || s[b - 1u] == '\r' || s[b - 1u] == '\n')) --b;
    std::string out;
    out.reserve(b - a);
    for (size_t i = a; i < b; ++i) {
      const unsigned char c = static_cast<unsigned char>(s[i]);
      out.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c));
    }
    return out;
  };
  auto isSep = [](char c) { return c == ' ' || c == '-' || c == ':' || c == '_'; };
  auto titlesMatch = [&](const std::string& a, const std::string& b) {
    const std::string na = normTitle(a);
    const std::string nb = normTitle(b);
    if (na.empty() || nb.empty()) return false;
    if (na == nb) return true;
    const std::string& sh = na.size() < nb.size() ? na : nb;
    const std::string& lg = na.size() < nb.size() ? nb : na;
    return sh.size() >= 4u && lg.compare(0u, sh.size(), sh) == 0 && isSep(lg[sh.size()]);
  };
  auto fnvHash = [](const std::string& s) -> uint32_t {
    uint32_t h = 2166136261u;
    for (unsigned char ch : s) {
      h ^= static_cast<uint32_t>(ch);
      h *= 16777619u;
    }
    return h == 0u ? 1u : h;
  };
  // Load BKLD v2 ledger once so every shelf item gets real minutes & omnibus sub-book counts.
  inkcards::BookLedger ledger;
  {
    const char* const kLdPaths[2] = {"/inkcards/state/books_stats.rev", "/inkcards/state/books_stats.rev.bak"};
    for (const char* lp : kLdPaths) {
      std::vector<uint8_t> raw;
      if (!readFileAll(lp, raw, 16384u) || raw.size() < 16u) continue;
      inkcards::MemoryReader mr(raw);
      if (ledger.load(mr)) break;
    }
  }
  for (const auto& bk : RECENT_BOOKS.getBooks()) {
    if (RecentBooksStore::isMissing(bk)) continue;
    ShelfItem it;
    it.path = bk.path;
    it.title = bk.title.empty() ? bk.path : bk.title;
    it.author = bk.author;
    it.coverBmpPath = bk.coverBmpPath;
    const int p = loadBookProgress(bk.path);
    it.progress = p > 0 ? std::min(100, p) : 0;
    it.bookHash = fnvHash(bk.path);
    const uint32_t bh = inkcards::BookLedger::computeBookHash(bk.path, bk.title);
    const auto* rec = (bh != 0u) ? ledger.find(bh) : nullptr;
    if (rec != nullptr) {
      it.minutes = rec->totalMinutes();
      if (rec->omnibusSubCount >= 2u) {
        it.omniDone = rec->completedSubBookCount();
        it.omniTotal = rec->omnibusSubCount;
      }
    } else if (!lastTitle.empty() && titlesMatch(bk.title, lastTitle)) {
      it.minutes = lastMins;
    }
    shelfItems.push_back(std::move(it));
  }
  sortReadShelf();
  shelfSel = s_lastShelfSel;
  rebuildShelfView();
}

void GamesActivity::rebuildShelfView() {
  shelfVisible.clear();
  for (const auto& it : shelfItems) {
    const bool done = it.progress >= 99;
    if (shelfFilterMode == 1u && done) continue;
    if (shelfFilterMode == 2u && !done) continue;
    shelfVisible.push_back(it);
  }
  if (shelfSel >= static_cast<int>(shelfVisible.size())) shelfSel = 0;
  s_lastShelfSel = shelfSel;
}

void GamesActivity::sortReadShelf() {
  // Keep active (<99%) grouped above finished (>=99%), preserving chosen sort within each group.
  std::sort(shelfItems.begin(), shelfItems.end(), [this](const ShelfItem& a, const ShelfItem& b) {
    const bool aDone = a.progress >= 99;
    const bool bDone = b.progress >= 99;
    if (aDone != bDone) return !aDone;
    if (shelfSortMode == 1u) {
      if (a.minutes != b.minutes) return a.minutes > b.minutes;
      if (a.progress != b.progress) return a.progress > b.progress;
    } else {
      if (a.progress != b.progress) return a.progress > b.progress;
      if (a.minutes != b.minutes) return a.minutes > b.minutes;
    }
    return a.path < b.path;
  });
  rebuildShelfView();
}

void GamesActivity::appendInboxNote(const char* tag) {
  if (powerManager.getBatteryPercentage() < 10u) {
    captureStatus = "Low batt (<10%); skipped";
    return;
  }
  Storage.mkdir("/sync");
  std::string existing;
  const char* inboxReadPath = nullptr;
  if (Storage.exists("/sync/inbox_notes.txt")) {
    inboxReadPath = "/sync/inbox_notes.txt";
  } else if (Storage.exists("/sync/inbox_notes.txt.bak")) {
    inboxReadPath = "/sync/inbox_notes.txt.bak";
  }
  if (inboxReadPath != nullptr) {
    HalFile rf;
    if (!Storage.openFileForRead("NOTE", inboxReadPath, rf) || !rf) {
      safeClose(rf);
      captureStatus = "Read failed; skipped";
      return;
    }
    const size_t sz = rf.size();
    if (sz > 16384u) {
      safeClose(rf);
      captureStatus = "Inbox >16KB; skipped";
      return;
    }
    if (sz > 0u) {
      existing.resize(sz);
      const int got = rf.read(existing.data(), sz);
      if (got != static_cast<int>(sz)) {
        safeClose(rf);
        captureStatus = "Short read; skipped";
        return;
      }
    }
    safeClose(rf);
  }
  const bool needNl = (!existing.empty() && existing.back() != '\n');
  const std::string entry = "[" + std::string(tag) + "] " + formatHhMmSs(millis() / 1000u) + "\n";
  if (existing.size() + (needNl ? 1u : 0u) + entry.size() > 16384u) {
    captureStatus = "Inbox >16KB; skipped";
    return;
  }
  if (needNl) existing.push_back('\n');
  existing += entry;
  HalFile wf;
  if (!Storage.openFileForWrite("NOTE", "/sync/inbox_notes.txt.tmp", wf) || !wf) {
    safeClose(wf);
    captureStatus = "Write failed";
    return;
  }
  const size_t wrote = wf.write(existing.data(), existing.size());
  safeClose(wf);
  if (wrote != existing.size()) {
    Storage.remove("/sync/inbox_notes.txt.tmp");
    captureStatus = "Short write";
    return;
  }
  bool rotatedBak = false;
  if (Storage.exists("/sync/inbox_notes.txt")) {
    rotatedBak = Storage.replaceFile("/sync/inbox_notes.txt", "/sync/inbox_notes.txt.bak");
  }
  if (!Storage.replaceFile("/sync/inbox_notes.txt.tmp", "/sync/inbox_notes.txt")) {
    if (rotatedBak) (void)Storage.replaceFile("/sync/inbox_notes.txt.bak", "/sync/inbox_notes.txt");
    Storage.remove("/sync/inbox_notes.txt.tmp");
    captureStatus = "Commit failed";
    return;
  }
  captureStatus = std::string("Saved: ") + tag;
}

void GamesActivity::refreshDiagnosticsAssets(bool scanFreeSpace) {
  diagSlotsOk = 0;
  diagLightSlotsOk = 0;
  for (int s = 1; s <= 12; ++s) {
    const std::string dp = "/screensavers/slot" + std::to_string(s) + ".bin";
    HalFile df;
    if (Storage.openFileForRead("DIAG", dp, df) && df && df.size() == 48000u) ++diagSlotsOk;
    safeClose(df);
  }
  {
    const char* const kLeafPaths[2] = {"/screensavers/home_leaf.bin", "/screensavers/light/home_leaf.bin"};
    for (const char* lp : kLeafPaths) {
      HalFile lf;
      if (Storage.openFileForRead("DIAG", lp, lf) && lf && lf.size() == 7952u) ++diagLightSlotsOk;
      safeClose(lf);
    }
  }
  diagRefsOk = 0;
  for (int r = 1; r <= 4; ++r) {
    const std::string rp = "/refsheets/ref" + std::to_string(r) + ".bin";
    HalFile rf;
    if (Storage.openFileForRead("DIAG", rp, rf) && rf && rf.size() == 48000u) ++diagRefsOk;
    safeClose(rf);
  }
  diagFontsCount = 0;
  HalFile fdir = Storage.open("/Fonts");
  if (!fdir || !fdir.isDirectory()) {
    safeClose(fdir);
    fdir = Storage.open("/fonts");
  }
  if (fdir && fdir.isDirectory()) {
    for (HalFile entry = fdir.openNextFile(); entry; entry = fdir.openNextFile()) {
      char fbuf[128] = {};
      entry.getName(fbuf, sizeof(fbuf));
      const bool isDir = entry.isDirectory();
      safeClose(entry);
      const std::string fn = fbuf;
      if (!isDir && fn.size() > 4u && fn[0] != '.' &&
          (fn.compare(fn.size() - 4u, 4u, ".xtf") == 0 || fn.compare(fn.size() - 4u, 4u, ".XTF") == 0)) {
        ++diagFontsCount;
      }
    }
  }
  safeClose(fdir);
  // Full FAT32 cluster walk (Storage.sdUsedBytes) freezes UI ~5-15s on entry;
  // only run it when explicitly requested by the on-demand "Test SD" button.
  if (scanFreeSpace) {
    const uint64_t totalB = Storage.sdTotalBytes();
    uint64_t usedB = 0u;
    if (totalB > 0u && Storage.sdUsedBytes(usedB) && totalB >= usedB) {
      diagSdFreeMB = (totalB - usedB) / (1024u * 1024u);
      diagSdFreeValid = true;
    } else {
      diagSdFreeMB = 0u;
      diagSdFreeValid = false;
    }
  }
  diagAssetsLoaded = true;
}

void GamesActivity::runSelfTest() {
  if (powerManager.getBatteryPercentage() < 10u) {
    selfTestResult = "SKIP: Low batt (<10%)";
    return;
  }
  std::vector<uint8_t> probe = {'X', '4', 'C', 'T', 1, 2, 3, 4};
  const uint32_t crc = games::crc32Bytes(probe.data(), probe.size());
  const size_t off = probe.size();
  probe.resize(off + 4u);
  games::appendU32Le(&probe[off], crc);
  if (!writeAtomic(kSelfTestTmp, probe)) {
    selfTestResult = "FAIL: SD write error";
    return;
  }
  std::vector<uint8_t> back;
  const bool ok = readFileAll(kSelfTestTmp, back, 64u) && back.size() == probe.size() &&
                  games::crc32Bytes(back.data(), off) == games::readU32Le(&back[off]);
  Storage.remove(kSelfTestTmp);
  if (ok) refreshDiagnosticsAssets(true);
  selfTestResult = ok ? "PASS: SD CRC32 round-trip OK" : "FAIL: CRC32 mismatch";
}

void GamesActivity::resetPomo() {
  pomoRunning = false;
  pomoBreak = false;
  pomoRemainingSec = (pomoDeepMode ? 50u : 25u) * 60u;
  pomoLastTickMs = millis();
  pomoLastDrawnMin = 9999u;
}

void GamesActivity::rollDice(int kind) {
  if (kind == 0) {
    diceLabel = "COIN FLIP";
    diceResult = (esp_random() & 1u) != 0u ? "HEADS" : "TAILS";
  } else if (kind == 1) {
    diceLabel = "D6 ROLL";
    diceResult = std::to_string((esp_random() % 6u) + 1u);
  } else if (kind == 2) {
    diceLabel = "D20 ROLL";
    diceResult = std::to_string((esp_random() % 20u) + 1u);
  } else {
    const uint32_t a = (esp_random() % 6u) + 1u;
    const uint32_t b = (esp_random() % 6u) + 1u;
    diceLabel = "2D6 ROLL";
    diceResult = std::to_string(a + b) + " (" + std::to_string(a) + "+" + std::to_string(b) + ")";
  }
  if (!diceHistory.empty()) diceHistory = diceResult + " | " + diceHistory;
  else diceHistory = diceResult;
  if (diceHistory.size() > 40u) diceHistory.resize(40u);
}

void GamesActivity::checkEasterEgg(int slot) {
  if (slot == 2) {
    comboStep = (comboStep == 0u || comboStep == 1u) ? static_cast<uint8_t>(comboStep + 1u) : 1u;
  } else if (slot == 3) {
    if (comboStep == 2u) {
      comboStep = 3u;
    } else if (comboStep == 3u) {
      comboStep = 0u;
      show(Screen::SmokeLounge);
    } else {
      comboStep = 0u;
    }
  } else {
    comboStep = 0u;
  }
}

void GamesActivity::openSelected() {
  movesSinceFullRefresh = 0;
  switch (menuSel) {
    case 0:
    case 1: loadSudoku(); return show(Screen::Sudoku);
    case 2: load2048(); return show(Screen::Game2048);
    case 3: mines.newGame(seedCounter++); return show(Screen::Minesweeper);
    case 4: chess.loadPuzzle(chess.puzzleIndex()); return show(Screen::ChessPuzzles);
    case 5: return show(Screen::HighScores);
    case 6: return show(Screen::ChillHub);
    default: return show(Screen::AlmanacHub);
  }
}

void GamesActivity::openChillSelected() {
  movesSinceFullRefresh = 0;
  switch (chillSel) {
    case 0: return show(Screen::Pomodoro);
    case 1: return show(Screen::DiceLab);
    case 2: return show(Screen::Breathing);
    case 3: return show(Screen::Quotes);
    case 4: return show(Screen::SleepGallery);
    default: return show(Screen::SleepManager);
  }
}

void GamesActivity::openAlmanacSelected() {
  movesSinceFullRefresh = 0;
  switch (almanacSel) {
    case 0: return show(Screen::RefSheets);
    case 1: return show(Screen::NotesList);
    case 2:
      if (todos.empty()) {
        todos.push_back({"Review Macro CLEP deck", false});
        todos.push_back({"Read 20 pages", false});
        todos.push_back({"Hydrate & stretch", false});
      }
      return show(Screen::Checklist);
    case 3: return show(Screen::WriterPrompt);
    case 4: captureStatus = "Tap Select to log quick tag"; return show(Screen::QuickCapture);
    case 5:
      if (!diagAssetsLoaded) refreshDiagnosticsAssets(false);
      return show(Screen::Diagnostics);
    case 6:
      if (!Storage.exists("/inkcards/docs/user_manual.epub")) {
        captureStatus = "Manual not found on SD";
        return requestUpdate();
      }
      activityManager.goToReader("/inkcards/docs/user_manual.epub");
      return;
    default:
      morningSel = 0;
      loadMorningEditions();
      return show(Screen::MorningEdition);
  }
}

void GamesActivity::drawCellBox(int x, int y, int w, int h, int thickness) {
  renderer.fillRect(x, y, w, thickness);
  renderer.fillRect(x, y + h - thickness, w, thickness);
  renderer.fillRect(x, y, thickness, h);
  renderer.fillRect(x + w - thickness, y, thickness, h);
}

void GamesActivity::loop() {
  if (screen == Screen::Pomodoro && pomoRunning) {
    const uint32_t now = millis();
    const uint32_t elapsedSec = (now - pomoLastTickMs) / 1000u;
    if (elapsedSec > 0u) {
      pomoLastTickMs += elapsedSec * 1000u;
      if (elapsedSec >= pomoRemainingSec) {
        pomoBreak = !pomoBreak;
        pomoRemainingSec = pomoBreak ? (pomoDeepMode ? 10u * 60u : 5u * 60u)
                                     : (pomoDeepMode ? 50u * 60u : 25u * 60u);
        pomoLastDrawnMin = 9999u;
        requestUpdate();
      } else {
        pomoRemainingSec -= elapsedSec;
        const uint32_t curMin = (pomoRemainingSec + 59u) / 60u;
        if (curMin != pomoLastDrawnMin) {
          pomoLastDrawnMin = curMin;
          requestUpdate();
        }
      }
    }
  } else if (screen == Screen::Breathing && breathRunning) {
    const uint32_t totalCycle = breathBoxMode ? 16u : 19u;
    const uint32_t elapsedSec = ((millis() - breathCycleStartMs) / 1000u) % totalCycle;
    if (elapsedSec != breathLastSec) {
      breathLastSec = elapsedSec;
      requestUpdate();
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::PageBack)) {
    if (screen == Screen::Hub) return onGoHome();
    if (screen == Screen::NotesView) return show(Screen::NotesList);
    if (screen == Screen::Pomodoro || screen == Screen::DiceLab || screen == Screen::Breathing ||
        screen == Screen::Quotes || screen == Screen::SleepGallery || screen == Screen::SleepManager ||
        screen == Screen::SmokeLounge) {
      return show(Screen::ChillHub);
    }
    if (screen == Screen::HighlightsView || screen == Screen::ReadShelf || screen == Screen::MorningEdition) {
      return show(Screen::ReadHub);
    }
    if (screen == Screen::ReadHub) return onGoHome();
    if (screen == Screen::RefSheets || screen == Screen::NotesList || screen == Screen::Checklist ||
        screen == Screen::WriterPrompt || screen == Screen::QuickCapture || screen == Screen::Diagnostics) {
      return show(Screen::AlmanacHub);
    }
    if (screen == Screen::Sudoku) saveSudoku();
    if (screen == Screen::Game2048) save2048();
    return show(Screen::Hub);
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::PageForward)) {
    if (screen == Screen::Hub) return show(Screen::ChillHub);
    if (screen == Screen::Sudoku) {
      sudoku.newGame(menuSel == 1 ? 1u : 0u, seedCounter++);
      saveSudoku();
      movesSinceFullRefresh = kFullRefreshEvery;
      return requestUpdate();
    }
    if (screen == Screen::Game2048) {
      g2048.newGame(seedCounter++);
      save2048();
      movesSinceFullRefresh = kFullRefreshEvery;
      return requestUpdate();
    }
    if (screen == Screen::Minesweeper) {
      mines.newGame(seedCounter++);
      movesSinceFullRefresh = kFullRefreshEvery;
      return requestUpdate();
    }
    if (screen == Screen::ChessPuzzles) {
      chess.nextPuzzle();
      return requestUpdate();
    }
    if (screen == Screen::ReadShelf) {
      if (!shelfVisible.empty()) {
        const int n = static_cast<int>(shelfVisible.size());
        shelfSel = (shelfSel + 1) % n;
        s_lastShelfSel = shelfSel;
      }
      return requestUpdate();
    }
    if (screen == Screen::ReadHub) {
      loadReadShelf();
      for (const auto& it : shelfItems) {
        if (it.progress < 99) {
          activityManager.goToReader(it.path);
          return;
        }
      }
      return show(Screen::ReadShelf);
    }
    if (screen == Screen::Diagnostics) {
      highScores.refreshCadenceIdx = static_cast<uint8_t>((highScores.refreshCadenceIdx + 1u) % 4u);
      saveHighScores();
      return requestUpdate();
    }
    if (screen == Screen::NotesView) {
      noteLargeFont = !noteLargeFont;
      return requestUpdate();
    }
  }

  const int slot = releasedSlot();
  if (slot < 0) return;

  switch (screen) {
    case Screen::Hub:
      if (slot == 0) return onGoHome();
      if (slot == 1) return openSelected();
      menuSel = (menuSel + (slot == 2 ? 7 : 1)) % 8;
      checkEasterEgg(slot);
      if (screen == Screen::Hub) requestUpdate();
      return;
    case Screen::ChillHub:
      if (slot == 0) return show(Screen::Hub);
      if (slot == 1) return openChillSelected();
      chillSel = (chillSel + (slot == 2 ? 5 : 1)) % 6;
      checkEasterEgg(slot);
      if (screen == Screen::ChillHub) requestUpdate();
      return;
    case Screen::AlmanacHub:
      if (slot == 0) {
        captureStatus.clear();
        return show(Screen::Hub);
      }
      if (slot == 1) return openAlmanacSelected();
      captureStatus.clear();
      almanacSel = (almanacSel + (slot == 2 ? 7 : 1)) % 8;
      return requestUpdate();
    case Screen::MorningEdition:
      if (slot == 0) return show(Screen::ReadHub);
      if (slot == 1) {
        if (!morningEditions.empty() && morningSel >= 0 &&
            morningSel < static_cast<int>(morningEditions.size())) {
          activityManager.goToReader(morningEditions[static_cast<size_t>(morningSel)].fullPath);
        }
        return;
      }
      if (!morningEditions.empty()) {
        const int n = static_cast<int>(morningEditions.size());
        morningSel = (morningSel + (slot == 2 ? n - 1 : 1)) % n;
      }
      return requestUpdate();
    case Screen::ReadHub:
      if (slot == 0) return onGoHome();
      if (slot == 1) {
        switch (readHubSel) {
          case 0: InkCardsActivity::openReadingStatsNext(); activityManager.goToInkCards(); return;
          case 1: captureStatus = "Tap Select to log quick tag"; return show(Screen::QuickCapture);
          default: {
            std::vector<uint8_t> raw;
            if (readFileAll("/sync/highlights.md", raw, 32768u) ||
                readFileAll("/sync/highlights.md.bak", raw, 32768u)) {
              noteContent.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
            } else {
              noteContent = "No highlights yet.\nHold Left (0.9s) while reading to capture a bookmark.";
            }
            noteOffset = 0u;
            return show(Screen::HighlightsView);
          }
        }
      }
      readHubSel = (readHubSel + (slot == 2 ? 2 : 1)) % 3;
      return requestUpdate();
    case Screen::ReadShelf:
      if (slot == 0) return show(Screen::ReadHub);
      if (slot == 2) {
        shelfFilterMode = static_cast<uint8_t>((shelfFilterMode + 1u) % 3u);
        rebuildShelfView();
        return requestUpdate();
      }
      if (slot == 3) {
        shelfListView = !shelfListView;
        return requestUpdate();
      }
      if (shelfVisible.empty()) return;
      s_lastShelfSel = shelfSel;
      activityManager.goToReader(shelfVisible[static_cast<size_t>(shelfSel)].path);
      return;
    case Screen::HighlightsView: {
      const size_t step = 420u;
      if (slot == 0 || slot == 1) return show(Screen::ReadHub);
      const size_t prev = noteOffset;
      if (slot == 2) noteOffset = noteOffset >= step ? (noteOffset - step) : 0u;
      else if (noteOffset + step < noteContent.size()) noteOffset += step;
      if (noteOffset == prev) return;
      return requestUpdate();
    }
    case Screen::RefSheets:
      if (slot == 0) return show(Screen::AlmanacHub);
      refSheetIdx = (refSheetIdx + 1) % kRefSheetCount;
      movesSinceFullRefresh = kFullRefreshEvery;
      return requestUpdate();
    case Screen::NotesList:
      if (slot == 0) return show(Screen::AlmanacHub);
      if (noteFiles.empty()) return;
      if (slot == 1) return openSelectedNote();
      noteSel = (noteSel + (slot == 2 ? static_cast<int>(noteFiles.size()) - 1 : 1)) %
                static_cast<int>(noteFiles.size());
      return requestUpdate();
    case Screen::NotesView: {
      const size_t pageStep = noteLargeFont ? 280u : 480u;
      if (slot == 0) return show(Screen::NotesList);
      const size_t prev = noteOffset;
      if (slot == 1) noteLargeFont = !noteLargeFont;
      else if (slot == 2) noteOffset = noteOffset >= pageStep ? (noteOffset - pageStep) : 0u;
      else if (noteOffset + pageStep < noteContent.size()) noteOffset += pageStep;
      if (slot != 1 && noteOffset == prev) return;
      return requestUpdate();
    }
    case Screen::Checklist:
      if (slot == 0) return show(Screen::AlmanacHub);
      if (todos.empty()) return;
      if (slot == 1) {
        todos[todoSel].done = !todos[todoSel].done;
        saveTodos();
      } else {
        todoSel = (todoSel + (slot == 2 ? static_cast<int>(todos.size()) - 1 : 1)) %
                  static_cast<int>(todos.size());
      }
      return requestUpdate();
    case Screen::WriterPrompt:
      if (slot == 0) return show(Screen::AlmanacHub);
      if (slot == 1) {
        promptIdx = static_cast<int>(esp_random() % static_cast<uint32_t>(kPromptCount));
      } else if (slot == 2) {
        draftWords += 10u;
      } else {
        ++draftBeats;
      }
      return requestUpdate();
    case Screen::QuickCapture: {
      static const char* kTags[6] = {"STUDY IDEA", "BOOK QUOTE", "FOLLOW UP", "VOCAB", "TODO", "NOTE"};
      if (slot == 0) return show(Screen::AlmanacHub);
      if (slot == 1) appendInboxNote(kTags[captureSel % 6]);
      else captureSel = (captureSel + (slot == 2 ? 5 : 1)) % 6;
      return requestUpdate();
    }
    case Screen::Diagnostics:
      if (slot == 0) return show(Screen::AlmanacHub);
      if (slot == 1) {
        runSelfTest();
      } else if (slot == 2) {
        highScores.themeId = (highScores.themeId == 1u) ? 0u : 1u;
        saveHighScores();
        forceFullRefreshNext = true;  // clean polarity switch even when cadence is OFF
      } else {
        forceFullRefreshNext = true;  // explicit full-refresh ghosting scrub
      }
      return requestUpdate();
    case Screen::SleepManager: {
      if (slot == 0) return show(Screen::ChillHub);
      if (slot == 1) {
        const uint16_t bit = static_cast<uint16_t>(1u << static_cast<unsigned>(sleepMgrSel));
        const uint16_t nextMask = static_cast<uint16_t>(highScores.sleepMask ^ bit);
        const uint16_t finalMask = nextMask == 0u ? bit : nextMask;
        if (finalMask == highScores.sleepMask) return;
        highScores.sleepMask = finalMask;
        SleepActivity::setSleepMask(highScores.sleepMask);
        saveHighScores();
      } else if (slot == 2) {
        highScores.pinnedSleep = (highScores.pinnedSleep == static_cast<uint8_t>(sleepMgrSel))
                                     ? 0xFFu
                                     : static_cast<uint8_t>(sleepMgrSel);
        SleepActivity::setPinnedArt(highScores.pinnedSleep);
        saveHighScores();
      } else {
        sleepMgrSel = (sleepMgrSel + 1) % SleepActivity::artCount();
      }
      return requestUpdate();
    }
    case Screen::HighScores:
      return show(Screen::Hub);
    case Screen::ChessPuzzles:
      if (slot == 0) chess.moveCursor(0, 1);
      else if (slot == 1) chess.moveCursor(1, 0);
      else if (slot == 2) {
        if (chess.selectOrMove() == 2u) {
          ++highScores.chessSolved;
          saveHighScores();
        }
      } else {
        chess.nextPuzzle();
      }
      return requestUpdate();
    case Screen::Pomodoro:
      if (slot == 0) return show(Screen::ChillHub);
      if (slot == 1) {
        pomoRunning = !pomoRunning;
        pomoLastTickMs = millis();
        pomoLastDrawnMin = 9999u;
      } else if (slot == 2) {
        resetPomo();
      } else {
        pomoDeepMode = !pomoDeepMode;
        resetPomo();
      }
      return requestUpdate();
    case Screen::DiceLab:
      rollDice(slot);
      return requestUpdate();
    case Screen::Breathing:
      if (slot == 0) return show(Screen::ChillHub);
      if (slot == 1) {
        breathRunning = !breathRunning;
        breathCycleStartMs = millis();
        breathLastSec = 9999u;
      } else {
        breathBoxMode = !breathBoxMode;
        breathCycleStartMs = millis();
        breathLastSec = 9999u;
      }
      return requestUpdate();
    case Screen::Quotes:
      if (slot == 0) return show(Screen::ChillHub);
      if (slot == 1) quoteIdx = static_cast<int>(esp_random() % static_cast<uint32_t>(kQuoteCount));
      else if (slot == 2) quoteIdx = (quoteIdx + kQuoteCount - 1) % kQuoteCount;
      else quoteIdx = (quoteIdx + 1) % kQuoteCount;
      return requestUpdate();
    case Screen::SleepGallery: {
      const int n = SleepActivity::artCount();
      if (slot == 0) return show(Screen::ChillHub);
      if (slot == 1) {
        SleepActivity::setArtIndex(static_cast<uint8_t>(sleepPreviewIdx));
        highScores.pinnedSleep = static_cast<uint8_t>(sleepPreviewIdx);
        SleepActivity::setPinnedArt(highScores.pinnedSleep);
        saveHighScores();
        return show(Screen::ChillHub);
      }
      sleepPreviewIdx = (sleepPreviewIdx + (slot == 2 ? n - 1 : 1)) % n;
      forceFullRefreshNext = true;
      return requestUpdate();
    }
    case Screen::SmokeLounge:
      return show(Screen::ChillHub);
    case Screen::Sudoku:
      if (slot == 0) sudoku.moveCursor(0, 1);
      else if (slot == 1) sudoku.moveCursor(1, 0);
      else if (slot == 2) sudoku.cycleDigit();
      else sudoku.setDigit(0);
      if (sudoku.isSolved()) {
        ++highScores.sudokuSolved;
        saveHighScores();
      }
      saveSudoku();
      return requestUpdate();
    case Screen::Game2048: {
      games::Dir2048 dir = games::Dir2048::Left;
      if (slot == 1) dir = games::Dir2048::Up;
      else if (slot == 2) dir = games::Dir2048::Down;
      else if (slot == 3) dir = games::Dir2048::Right;
      g2048.move(dir, true);
      save2048();
      return requestUpdate();
    }
    case Screen::Minesweeper:
      if (slot == 0) mines.moveCursor(0, 1);
      else if (slot == 1) mines.moveCursor(1, 0);
      else if (slot == 2) {
        (void)mines.reveal();
        if (mines.isWon()) {
          ++highScores.minesWon;
          saveHighScores();
        }
      } else {
        mines.toggleFlag();
      }
      return requestUpdate();
  }
}

void GamesActivity::render(RenderLock&&) {
  const auto p = x4c::makePalette(highScores.themeId);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const int footerH = UITheme::getInstance().getMetrics().buttonHintsHeight;
  const int pad = x4c::kEdgeMargin;
  const int innerW = screenW - 2 * pad;
  const int usableH = screenH - footerH - x4c::kHeaderH - 42;
  const char* hint[4] = {"", "", "", ""};
  auto set = [&hint](const char* a, const char* b, const char* c, const char* d) {
    hint[0] = a, hint[1] = b, hint[2] = c, hint[3] = d;
  };

  if (screen == Screen::SleepGallery) {
    display.setInverted(false);
    const bool isPort = SleepActivity::isArtPortrait(static_cast<uint8_t>(sleepPreviewIdx));
    const auto prevOrientation = renderer.getOrientation();
    renderer.setOrientation(isPort ? GfxRenderer::Orientation::Portrait
                                   : GfxRenderer::Orientation::LandscapeCounterClockwise);
    SleepActivity::drawArt(renderer, static_cast<uint8_t>(sleepPreviewIdx));
    const int gw = renderer.getScreenWidth();
    const int gh = renderer.getScreenHeight();
    const int sn = sleepPreviewIdx + 1;
    const std::string tag = (sn < 10 ? "0" : "") + std::to_string(sn) + "/" +
                            std::to_string(SleepActivity::artCount()) + "  " +
                            SleepActivity::artName(static_cast<uint8_t>(sleepPreviewIdx));
    const auto galPal = x4c::makePalette(1u);
    renderer.fillRect(0, 0, gw, 36, galPal.bg);
    renderer.fillRect(0, 35, gw, 1, galPal.ink);
    renderer.drawCenteredText(SMALL_FONT_ID, 10, tag.c_str(), galPal.ink, EpdFontFamily::BOLD);
    const char* galFoot[4] = {"Back", "Pin", "Prev", "Next"};
    x4c::drawFooterBar(renderer, gw, gh, footerH, galFoot, galPal, SMALL_FONT_ID);
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    ++fullRefreshes;
    renderer.setOrientation(prevOrientation);
    return;
  }

  if (screen == Screen::RefSheets) {
    display.setInverted(false);
    const auto prevOrientation = renderer.getOrientation();
    renderer.setOrientation(GfxRenderer::Orientation::LandscapeCounterClockwise);
    const int idx = refSheetIdx % kRefSheetCount;
    bool loaded = false;
    uint8_t* fb = renderer.getFrameBuffer();
    if (fb != nullptr && renderer.getDisplayWidth() == 800 && renderer.getDisplayHeight() == 480 &&
        renderer.getBufferSize() >= kRefSheetBytes) {
      HalFile rf;
      if (Storage.exists(kRefSheetFiles[idx]) && Storage.openFileForRead("REF", kRefSheetFiles[idx], rf) && rf) {
        if (rf.size() == kRefSheetBytes && rf.read(fb, kRefSheetBytes) == static_cast<int>(kRefSheetBytes)) {
          loaded = true;
        }
      }
      safeClose(rf);
    }
    if (loaded && p.night) {
      // Auto-invert white-paper reference plates so Night Ink never blinds the reader.
      renderer.invertScreen();
    }
    if (!loaded) {
      renderer.clearScreen(p.bgByte);
      x4c::drawCardFrame(renderer, 24, 24, 752, 400, p, false);
      renderer.drawCenteredText(UI_12_FONT_ID, 56, kRefSheetNames[idx], p.ink, EpdFontFamily::BOLD);
      if (idx == 0) {
        renderer.drawText(UI_10_FONT_ID, 48, 112, "GDP = C + I + G + (X-M)   |   Rule of 70 = 70 / g", p.ink);
        renderer.drawText(UI_10_FONT_ID, 48, 148, "Spending Mult = 1/(1-MPC) |   Tax Mult = -MPC/(1-MPC)", p.ink);
        renderer.drawText(UI_10_FONT_ID, 48, 184, "Money Mult = 1/rr         |   MV = PY   |   i = r + E[pi]", p.ink);
      } else {
        renderer.drawText(UI_10_FONT_ID, 48, 112, "Slope m = (y2-y1)/(x2-x1) |   y = mx + b", p.ink);
        renderer.drawText(UI_10_FONT_ID, 48, 148, "Quadratic: (-b +- sqrt(b^2 - 4ac)) / 2a", p.ink);
        renderer.drawText(UI_10_FONT_ID, 48, 184, "log(ab) = log a + log b   |   (x-h)^2 + (y-k)^2 = r^2", p.ink);
      }
      renderer.drawCenteredText(SMALL_FONT_ID, 360, "Copy dist/sd_assets/refsheets/ to SD for full diagram plates", p.ink);
    }
    const char* refFoot[4] = {"Back", "Next", "Swap", "Swap"};
    x4c::drawFooterBar(renderer, 800, 480, footerH, refFoot, p, SMALL_FONT_ID);
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    ++fullRefreshes;
    renderer.setOrientation(prevOrientation);
    return;
  }

  display.setInverted(false);
  renderer.clearScreen(p.bgByte);
  int y = x4c::kHeaderH + 16;

  switch (screen) {
    case Screen::Hub: {
      static const char* items[8] = {"Sudoku (Easy)", "Sudoku (Medium)", "2048",           "Minesweeper",
                                     "Chess Puzzles", "High Scores",     "Chill Tools",    "Almanac & Diag"};
      x4c::drawStatusBar(renderer, screenW, "GAMES", "// ARCADE", themeLabel(highScores.themeId), nullptr, false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      const int rowH = 54;
      for (int i = 0; i < 8; ++i) {
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, items[i], nullptr, i == menuSel, p, UI_10_FONT_ID,
                          SMALL_FONT_ID);
        y += rowH;
      }
      set("Home", "Open", "Up", "Down");
      break;
    }
    case Screen::ChillHub: {
      static const char* items[6] = {
          "Pomodoro Focus Timer", "Dice & Coin Lab",      "Breathing Pacer",
          "Daily Chill Quote",    "Sleep Screen Gallery", "Sleep Screen Manager",
      };
      x4c::drawStatusBar(renderer, screenW, "CHILL", "// TOOLS", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int rowH = 58;
      for (int i = 0; i < 6; ++i) {
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, items[i], nullptr, i == chillSel, p, UI_10_FONT_ID,
                          SMALL_FONT_ID);
        y += rowH;
      }
      set("Back", "Open", "Up", "Down");
      break;
    }
    case Screen::AlmanacHub: {
      static const char* items[8] = {
          "Reference Sheets", "Field Notes (/notes)", "Daily Checklist",
          "Pocket Writer",    "Quick Capture Inbox",  "Diagnostics & Theme",
          "User Manual",      "Morning Edition",
      };
      x4c::drawStatusBar(renderer, screenW, "ALMANAC", "// SYSTEM", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int rowH = 44;
      for (int i = 0; i < 8; ++i) {
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, items[i], nullptr, i == almanacSel, p, UI_10_FONT_ID,
                          SMALL_FONT_ID);
        y += rowH;
      }
      if (!captureStatus.empty()) {
        renderer.drawText(SMALL_FONT_ID, pad, y + 12, captureStatus.c_str(), p.ink, EpdFontFamily::BOLD);
      }
      set("Back", "Open", "Up", "Down");
      break;
    }
    case Screen::MorningEdition: {
      x4c::drawStatusBar(renderer, screenW, "PRESS", "// MORNING ED.", nullptr, nullptr, true,
                         powerManager.getBatteryPercentage(), p, UI_10_FONT_ID, SMALL_FONT_ID);
      if (morningEditions.empty()) {
        renderer.drawText(UI_10_FONT_ID, pad, y + 24, "No editions found on SD.", p.ink, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, pad, y + 54, "Drop Morning_Edition_YYYY-MM-DD.epub into /MorningEdition/",
                          p.ink, EpdFontFamily::REGULAR);
        set("Back", "", "", "");
      } else {
        const int rowH = 50;
        const int maxRows = 3;
        const int start = morningSel >= maxRows ? (morningSel - maxRows + 1) : 0;
        for (int i = start; i < static_cast<int>(morningEditions.size()) && i < start + maxRows; ++i) {
          const auto& ed = morningEditions[static_cast<size_t>(i)];
          const char* badge = (i == 0) ? "LATEST" : (ed.archived ? "ARCH" : "ISSUE");
          x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, ed.label.c_str(), badge, i == morningSel, p,
                            UI_10_FONT_ID, SMALL_FONT_ID);
          y += rowH;
        }
        // Procedural miniature newspaper front-page card (y = 230..728) with up to 5 real EPUB headlines
        const auto& selEd = morningEditions[static_cast<size_t>(morningSel)];
        static constexpr int kMaxHeadlines = 5;
        static char cachedEpubPath[128] = {};
        static uint32_t cachedEpubSize = 0u;
        static char cachedHeadlines[kMaxHeadlines][96] = {};
        static int cachedHeadlineCount = 0;
        uint32_t curEpubSize = 0u;
        {
          HalFile szf;
          if (Storage.openFileForRead("GAM", selEd.fullPath, szf) && szf) {
            curEpubSize = static_cast<uint32_t>(szf.size());
          }
          safeClose(szf);
        }
        if (std::strcmp(cachedEpubPath, selEd.fullPath.c_str()) != 0 || cachedEpubSize != curEpubSize) {
          std::strncpy(cachedEpubPath, selEd.fullPath.c_str(), sizeof(cachedEpubPath) - 1u);
          cachedEpubPath[sizeof(cachedEpubPath) - 1u] = '\0';
          cachedEpubSize = curEpubSize;
          cachedHeadlineCount = 0;
          for (int hi = 0; hi < kMaxHeadlines; ++hi) cachedHeadlines[hi][0] = '\0';
          Epub edEpub(selEd.fullPath, "/.crosspoint");
          if (edEpub.load(false, true)) {
            const int tocN = edEpub.getTocItemsCount();
            for (int ti = 0; ti < tocN && cachedHeadlineCount < kMaxHeadlines; ++ti) {
              const auto entry = edEpub.getTocItem(ti);
              if (entry.title.empty() || inkcards::isMorningEditionBoilerplate(entry.title)) continue;
              size_t a = 0u;
              size_t b = entry.title.size();
              while (a < b && (entry.title[a] == ' ' || entry.title[a] == '\t' || entry.title[a] == '\r' || entry.title[a] == '\n')) ++a;
              while (b > a && (entry.title[b - 1u] == ' ' || entry.title[b - 1u] == '\t' || entry.title[b - 1u] == '\r' || entry.title[b - 1u] == '\n')) --b;
              const size_t copyLen = std::min<size_t>(95u, b - a);
              std::memcpy(cachedHeadlines[cachedHeadlineCount], entry.title.c_str() + a, copyLen);
              cachedHeadlines[cachedHeadlineCount][copyLen] = '\0';
              ++cachedHeadlineCount;
            }
          }
        }
        const int cardX = 36;
        const int cardY = 230;
        const int cardW = screenW - 72;
        const int cardH = 498;
        // 4px drop shadow
        renderer.fillRect(cardX + 4, cardY + 4, cardW, cardH, p.ink);
        renderer.fillRect(cardX, cardY, cardW, cardH, p.bg);
        renderer.drawRect(cardX, cardY, cardW, cardH, 2, p.ink);
        // Double top rule
        renderer.fillRect(cardX + 14, cardY + 18, cardW - 28, 2, p.ink);
        renderer.fillRect(cardX + 14, cardY + 23, cardW - 28, 1, p.ink);
        renderer.drawCenteredText(UI_12_FONT_ID, cardY + 34, "THE MORNING EDITION", p.ink, EpdFontFamily::BOLD);
        const std::string subLine = selEd.label + "  |  TUCSON, AZ - DAILY BRIEFING";
        renderer.drawCenteredText(SMALL_FONT_ID, cardY + 68, subLine.c_str(), p.ink, EpdFontFamily::REGULAR);
        renderer.fillRect(cardX + 14, cardY + 92, cardW - 28, 2, p.ink);
        if (cachedHeadlineCount > 0) {
          const int hBottomLimit = cardY + cardH - 54;
          const int hAreaH = hBottomLimit - (cardY + 106);
          const int hLh = renderer.getLineHeight(SMALL_FONT_ID);
          const int slotGap = std::max(6, (hAreaH - cachedHeadlineCount * (hLh * 2)) / (cachedHeadlineCount + 1));
          int hy = cardY + 106 + slotGap / 2;
          for (int hi = 0; hi < cachedHeadlineCount; ++hi) {
            if (hy + hLh > hBottomLimit) break;
            const auto hLines = renderer.wrappedText(SMALL_FONT_ID, cachedHeadlines[hi], cardW - 44, 2);
            for (const auto& hln : hLines) {
              if (hy + hLh > hBottomLimit) break;
              renderer.drawText(SMALL_FONT_ID, cardX + 22, hy, hln.c_str(), p.ink,
                                hi == 0 ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
              hy += hLh;
            }
            if (hi + 1 < cachedHeadlineCount) {
              hy += slotGap / 2;
              if (hy + 2 < hBottomLimit) {
                renderer.fillRect(cardX + 22, hy, cardW - 44, 1, p.ink);
              }
              hy += slotGap - slotGap / 2;
            }
          }
        } else {
          // Fallback: lead headline block + 2-column hairline article preview lines
          const int colGap = 20;
          const int colW = (cardW - 48 - colGap) / 2;
          const int col1X = cardX + 24;
          const int col2X = col1X + colW + colGap;
          renderer.fillRect(col1X, cardY + 114, cardW - 48, 18, p.ink);
          renderer.fillRect(col1X, cardY + 140, (cardW - 48) * 3 / 4, 8, p.ink);
          renderer.fillRect(col1X + colW + colGap / 2, cardY + 168, 1, 250, p.ink);
          for (int lineIdx = 0; lineIdx < 16; ++lineIdx) {
            const int ly = cardY + 174 + lineIdx * 15;
            const int w1 = (lineIdx % 5 == 4) ? (colW * 2 / 3) : colW;
            const int w2 = (lineIdx % 4 == 3) ? (colW * 3 / 5) : colW;
            renderer.fillRect(col1X, ly, w1, (lineIdx == 0) ? 2 : 1, p.ink);
            renderer.fillRect(col2X, ly, w2, (lineIdx == 0) ? 2 : 1, p.ink);
          }
        }
        renderer.fillRect(cardX + 14, cardY + cardH - 46, cardW - 28, 1, p.ink);
        renderer.drawCenteredText(SMALL_FONT_ID, cardY + cardH - 34, "Press Read to open issue", p.ink,
                                  EpdFontFamily::BOLD);
        set("Back", "Read", "Up", "Down");
      }
      break;
    }
    case Screen::SleepManager: {
      x4c::drawStatusBar(renderer, screenW, "SLEEP", "// PLATES", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int rowH = 52;
      const int smFirst = sleepMgrSel >= 9 ? 1 : 0;
      for (int i = smFirst; i < SleepActivity::artCount() && i < smFirst + 9; ++i) {
        const bool enabled = (highScores.sleepMask & (1u << static_cast<unsigned>(i))) != 0u;
        const bool pinned = highScores.pinnedSleep == static_cast<uint8_t>(i);
        const char* tag = pinned ? "PIN" : (enabled ? "ON" : "OFF");
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, SleepActivity::artName(static_cast<uint8_t>(i)), tag,
                          i == sleepMgrSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }
      y += 14;
      renderer.drawText(SMALL_FONT_ID, pad, y, "Custom BMPs in /screensavers/ override defaults.", p.ink);
      set("Back", "Toggle", "Pin", "Next");
      break;
    }
    case Screen::HighScores: {
      x4c::drawStatusBar(renderer, screenW, "ARCADE", "// RECORDS", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawIndexRow(renderer, pad, y, innerW, 56, 1, "2048 Best Score",
                        std::to_string(highScores.best2048).c_str(), false, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 58;
      x4c::drawIndexRow(renderer, pad, y, innerW, 56, 2, "Sudoku Solved",
                        std::to_string(highScores.sudokuSolved).c_str(), false, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 58;
      x4c::drawIndexRow(renderer, pad, y, innerW, 56, 3, "Mines Cleared",
                        std::to_string(highScores.minesWon).c_str(), false, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 58;
      x4c::drawIndexRow(renderer, pad, y, innerW, 56, 4, "Chess Mates",
                        std::to_string(highScores.chessSolved).c_str(), false, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 82;
      const bool badgeUnlocked = highScores.chessSolved >= 3u || highScores.best2048 >= 512u || highScores.sudokuSolved >= 1u;
      x4c::drawCardFrame(renderer, pad, y, innerW, 74, p, badgeUnlocked);
      renderer.drawCenteredText(SMALL_FONT_ID, y + 28,
                                badgeUnlocked ? "BADGE UNLOCKED: NIGHT SCHOLAR" : "Solve 1 Sudoku or 3 Mates to unlock",
                                p.ink, EpdFontFamily::BOLD);
      set("Back", "Back", "Back", "Back");
      break;
    }
    case Screen::ChessPuzzles: {
      const char* badge = chess.isSolved() ? "MATE" : (chess.lastWrong() ? "RETRY" : nullptr);
      x4c::drawStatusBar(renderer, screenW, "CHESS", chess.title(), badge, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int boardPx = (screenW - 2 * pad) < (usableH - 28) ? (screenW - 2 * pad) : (usableH - 28);
      const int cellPx = boardPx / 8;
      const int bx = (screenW - cellPx * 8) / 2;
      const int by = y + 8;
      x4c::drawBracketFrame(renderer, bx - 4, by - 4, cellPx * 8 + 8, cellPx * 8 + 8, 12, 2, p.ink);
      renderer.drawRect(bx - 1, by - 1, cellPx * 8 + 2, cellPx * 8 + 2, 1, p.ink);
      for (size_t r = 0u; r < 8u; ++r) {
        for (size_t c = 0u; c < 8u; ++c) {
          const int cx = bx + static_cast<int>(c) * cellPx;
          const int cy = by + static_cast<int>(r) * cellPx;
          const bool darkSq = ((r + c) & 1u) != 0u;
          const bool cur = (r == chess.cursorRow() && c == chess.cursorCol());
          const bool sel = chess.hasSelection() && r == chess.selRow() && c == chess.selCol();
          if (darkSq) renderer.fillRect(cx, cy, cellPx, cellPx, p.ink);
          if (cur) renderer.drawRect(cx + 1, cy + 1, cellPx - 2, cellPx - 2, 3, darkSq ? p.bg : p.ink);
          if (sel) renderer.drawRect(cx + 4, cy + 4, cellPx - 8, cellPx - 8, 2, darkSq ? p.bg : p.ink);
          const char pc = chess.pieceAt(r, c);
          if (pc != '.') {
            const std::string lbl(1, pc);
            renderer.drawText(UI_10_FONT_ID, cx + cellPx / 3, cy + cellPx / 4, lbl.c_str(), darkSq ? p.bg : p.ink,
                              EpdFontFamily::BOLD);
          }
        }
      }
      renderer.drawCenteredText(SMALL_FONT_ID, by + cellPx * 8 + 12, chess.hint(), p.ink);
      set("Right", "Down", "Pick/Go", "Next");
      break;
    }
    case Screen::NotesList: {
      x4c::drawStatusBar(renderer, screenW, "NOTES", "// /notes", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      if (noteFiles.empty()) {
        x4c::drawCardFrame(renderer, pad, y + 12, innerW, 100, p, false);
        renderer.drawCenteredText(SMALL_FONT_ID, y + 52, "Add .txt or .md files to /notes/", p.ink);
      } else {
        for (size_t i = 0u; i < noteFiles.size() && i < 10u; ++i) {
          x4c::drawIndexRow(renderer, pad, y, innerW, 50, static_cast<int>(i) + 1, noteFiles[i].c_str(), nullptr,
                            static_cast<int>(i) == noteSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
          y += 50;
        }
      }
      set("Back", "Open", "Up", "Down");
      break;
    }
    case Screen::NotesView: {
      x4c::drawStatusBar(renderer, screenW, "NOTE", "// READER", noteLargeFont ? "LARGE" : "STD", nullptr, false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      const int fid = noteLargeFont ? UI_12_FONT_ID : UI_10_FONT_ID;
      const int lh = renderer.getLineHeight(fid);
      const std::string slice = noteOffset < noteContent.size() ? noteContent.substr(noteOffset, 900u) : "";
      const auto lines = renderer.wrappedText(fid, slice.c_str(), innerW, 24);
      for (const auto& ln : lines) {
        if (y + lh > screenH - footerH - 12) break;
        renderer.drawText(fid, pad, y, ln.c_str(), p.ink);
        y += lh;
      }
      set("Back", "Size", "Prev", "Next");
      break;
    }
    case Screen::Checklist: {
      x4c::drawStatusBar(renderer, screenW, "TASKS", "// todo.rev", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      for (size_t i = 0u; i < todos.size() && i < 10u; ++i) {
        x4c::drawIndexRow(renderer, pad, y, innerW, 54, static_cast<int>(i) + 1, todos[i].text.c_str(),
                          todos[i].done ? "DONE" : "OPEN", static_cast<int>(i) == todoSel, p, UI_10_FONT_ID,
                          SMALL_FONT_ID);
        y += 54;
      }
      set("Back", "Toggle", "Up", "Down");
      break;
    }
    case Screen::WriterPrompt: {
      x4c::drawStatusBar(renderer, screenW, "WRITER", "// PROMPT", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y + 12, innerW, screenH - footerH - y - 36, p, false);
      const int lh = renderer.getLineHeight(UI_10_FONT_ID);
      const auto lines = renderer.wrappedText(UI_10_FONT_ID, kWriterPrompts[promptIdx], innerW - 48, 6);
      int ty = y + 58;
      for (const auto& ln : lines) {
        renderer.drawCenteredText(UI_10_FONT_ID, ty, ln.c_str(), p.ink);
        ty += lh;
      }
      ty += 34;
      renderer.drawCenteredText(UI_12_FONT_ID, ty, ("WORDS: " + std::to_string(draftWords)).c_str(), p.ink,
                                EpdFontFamily::BOLD);
      ty += 34;
      renderer.drawCenteredText(SMALL_FONT_ID, ty, ("BEATS: " + std::to_string(draftBeats)).c_str(), p.ink);
      set("Back", "Prompt", "+10w", "+Beat");
      break;
    }
    case Screen::Diagnostics: {
      x4c::drawStatusBar(renderer, screenW, "SYSTEM", "// DIAG", "X4C V9.5", themeLabel(highScores.themeId), false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 1, "Active Theme", themeLabel(highScores.themeId), false, p,
                        UI_10_FONT_ID, SMALL_FONT_ID);
      y += 48;
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 2, "Free Heap",
                        (std::to_string(ESP.getFreeHeap() / 1024u) + " KB").c_str(), false, p, UI_10_FONT_ID,
                        SMALL_FONT_ID);
      y += 48;
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 3, "Uptime", formatHhMmSs(millis() / 1000u).c_str(), false, p,
                        UI_10_FONT_ID, SMALL_FONT_ID);
      y += 48;
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 4, "Panel Refreshes",
                        ("P" + std::to_string(partialRefreshes) + " F" + std::to_string(fullRefreshes)).c_str(), false,
                        p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 48;
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 5, "Safe Mode", SleepActivity::isSafeMode() ? "ON" : "OFF", false,
                        p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 60;
      // SD Asset Health card inside precision bracket frame
      x4c::drawCardFrame(renderer, pad, y, innerW, 114, p, false);
      x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 14, y + 12, "SD ASSET HEALTH", p.ink, p.bg, 7, 2);
      const std::string slotLine = "Slots: " + std::to_string(diagSlotsOk) + "/12  Leaf: " +
                                   std::to_string(diagLightSlotsOk) + "/2  Ref: " + std::to_string(diagRefsOk) + "/2";
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 42, slotLine.c_str(), p.ink);
      std::string freeStr = "SD: (Test)";
      if (diagSdFreeValid) {
        if (diagSdFreeMB >= 1024u) {
          freeStr = "SD: " + std::to_string(diagSdFreeMB / 1024u) + "." +
                    std::to_string(((diagSdFreeMB % 1024u) * 10u) / 1024u) + "GB";
        } else {
          freeStr = "SD: " + std::to_string(diagSdFreeMB) + "MB";
        }
      }
      const int16_t bDelta = SleepActivity::lastSleepBattDelta();
      const uint16_t rawCad = games::HighScoreData::cadenceTurns(highScores.refreshCadenceIdx);
      const std::string cadLbl = rawCad == 0u ? "OFF" : std::to_string(rawCad);
      const std::string fwLine = freeStr + "  Fnt:" + std::to_string(diagFontsCount) + "/4  Cad:" + cadLbl +
                                 "  d" + std::to_string(bDelta) + "%  v9.5/T" + std::to_string(highScores.themeId);
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 66, fwLine.c_str(), p.ink);
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 90, selfTestResult.c_str(), p.ink);
      set("Back", "Test SD", "Theme", "Scrub");
      break;
    }
    case Screen::ReadHub: {
      static const char* kReadItems[3] = {
          "Reading Stats (W/M/Y)",
          "Field Notes Inbox",
          "Highlights (/sync)",
      };
      const uint16_t hbPct = powerManager.getBatteryPercentage();
      const bool showBattPct =
          SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS;
      const std::string hbStr = showBattPct ? (std::to_string(hbPct > 100u ? 100u : hbPct) + "%") : "";
      x4c::drawStatusBar(renderer, screenW, "READ", "// HUB", "V12.16",
                         hbStr.empty() ? nullptr : hbStr.c_str(), true, hbPct, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      const int rowH = 56;
      for (int i = 0; i < 3; ++i) {
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, kReadItems[i], nullptr, i == readHubSel, p,
                          UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }

      // Live Today's Snapshot card (fills lower half purposefully)
      uint32_t snapTodayMins = 0u;
      uint32_t snapGoalMins = 60u;
      uint32_t snapStreak = 0u;
      uint16_t snapBooksFin = 0u;
      {
        const char* const kRsPaths[2] = {"/inkcards/state/reading_stats.rev", "/inkcards/state/reading_stats.rev.bak"};
        for (const char* rp : kRsPaths) {
          std::vector<uint8_t> raw;
          if (!readFileAll(rp, raw, 512u)) continue;
          const bool isV1 = (raw.size() == 128u && raw[4] == 1u);
          const bool isV2 = (raw.size() == 256u && raw[4] == 2u);
          const bool isV3 = (raw.size() == 320u && raw[4] == 3u);
          if ((!isV1 && !isV2 && !isV3) || raw[0] != 'R' || raw[1] != 'D' || raw[2] != 'S' || raw[3] != 'T') continue;
          const size_t pl = isV1 ? 124u : (isV2 ? 252u : 316u);
          if (games::crc32Bytes(raw.data(), pl) != games::readU32Le(&raw[pl])) continue;
          snapBooksFin = static_cast<uint16_t>(raw[8] | (static_cast<uint16_t>(raw[9]) << 8));
          snapStreak = games::readU32Le(&raw[24]) & 0xFFFFu;
          if (isV2 || isV3) {
            const uint16_t dg = static_cast<uint16_t>(raw[118] | (static_cast<uint16_t>(raw[119]) << 8));
            if (dg >= 15u) snapGoalMins = dg;
            snapTodayMins = games::readU32Le(&raw[120]);
          }
          break;
        }
      }
      y += 28;
      const int snapH = 196;
      x4c::drawCardFrame(renderer, pad, y, innerW, snapH, p, false);
      x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 16, y + 14, "TODAY'S SNAPSHOT", p.ink, p.bg, 7, 2);
      const std::string tRead = (snapTodayMins == 0u ? std::string("0m") : inkcards::ReadingStats::formatDuration(snapTodayMins)) +
                                " / " + std::to_string(snapGoalMins) + "m GOAL";
      renderer.drawText(UI_12_FONT_ID, pad + 16, y + 52, tRead.c_str(), p.ink, EpdFontFamily::BOLD);
      const int gBarW = innerW - 32;
      renderer.drawRect(pad + 16, y + 92, gBarW, 12, 1, p.ink);
      if (snapTodayMins > 0u && snapGoalMins > 0u) {
        const uint32_t fillW = std::min<uint32_t>(static_cast<uint32_t>(gBarW - 4),
                                                  static_cast<uint32_t>((static_cast<uint64_t>(gBarW - 4) * snapTodayMins) / snapGoalMins));
        renderer.fillRect(pad + 18, y + 94, static_cast<int>(std::max<uint32_t>(4u, fillW)), 8, p.ink);
      }
      renderer.fillRect(pad + 16, y + 122, innerW - 32, 1, p.ink);
      const std::string strkTxt = "STREAK: " + std::to_string(snapStreak) + "d";
      const std::string finTxt = "BOOKS FINISHED: " + std::to_string(snapBooksFin);
      renderer.drawText(UI_10_FONT_ID, pad + 16, y + 140, strkTxt.c_str(), p.ink, EpdFontFamily::BOLD);
      const int fw = renderer.getTextWidth(UI_10_FONT_ID, finTxt.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, pad + innerW - 16 - fw, y + 140, finTxt.c_str(), p.ink, EpdFontFamily::BOLD);

      renderer.drawText(SMALL_FONT_ID, pad, y + snapH + 20, "Tip: Hold Left in reader to bookmark highlight.", p.ink);
      set("Home", "Open", "Up", "Down");
      break;
    }
    case Screen::ReadShelf: {
      const char* fTag = shelfFilterMode == 1u ? "// READING" : (shelfFilterMode == 2u ? "// READ" : "// ALL");
      const char* fWord = shelfFilterMode == 1u ? "READING" : (shelfFilterMode == 2u ? "READ" : "ALL");
      std::string countBadge;
      if (!shelfVisible.empty()) {
        countBadge = std::to_string(shelfSel + 1) + "/" + std::to_string(shelfVisible.size());
      }
      x4c::drawStatusBar(renderer, screenW, "SHELF", fTag, countBadge.empty() ? nullptr : countBadge.c_str(),
                         nullptr, true, powerManager.getBatteryPercentage(), p, UI_10_FONT_ID, SMALL_FONT_ID);
      if (shelfVisible.empty()) {
        const std::string emptyTitle = std::string("No books in ") + fWord;
        x4c::drawCardFrame(renderer, pad, 240, innerW, 112, p, false);
        renderer.drawCenteredText(UI_10_FONT_ID, 272, emptyTitle.c_str(), p.ink, EpdFontFamily::BOLD);
        renderer.drawCenteredText(SMALL_FONT_ID, 308, "Press Filter to switch", p.ink);
        set("Back", "", "Filter", shelfListView ? "Shelf" : "List");
        break;
      }
      if (shelfListView) {
        const int first = (shelfSel / 9) * 9;
        const int rowH = 54;
        bool drewDivider = false;
        for (size_t i = static_cast<size_t>(first); i < shelfVisible.size() && i < static_cast<size_t>(first + 9); ++i) {
          const auto& it = shelfVisible[i];
          const bool done = it.progress >= 99;
          if (!drewDivider && shelfFilterMode == 0u && i > static_cast<size_t>(first) && done && shelfVisible[i - 1u].progress < 99) {
            renderer.fillRect(pad, y, innerW, 2, p.ink);
            y += 6;
            drewDivider = true;
          }
          const std::string tag = (done ? "* " : "") +
                                  (shelfSortMode == 1u
                                       ? (it.minutes > 0u ? inkcards::ReadingStats::formatDuration(it.minutes) : "0m")
                                       : (std::to_string(it.progress) + "%"));
          x4c::drawIndexRow(renderer, pad, y, innerW, rowH, static_cast<int>(i) + 1, it.title.c_str(), tag.c_str(),
                            static_cast<int>(i) == shelfSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
          y += rowH;
        }
        set("Back", "Open", "Filter", "Shelf");
        break;
      }

      // Photo-accurate Bookworm Carousel View (480x800 exact layout)
      const int totalBooks = static_cast<int>(shelfVisible.size());
      const auto& cur = shelfVisible[static_cast<size_t>(shelfSel)];
      const bool curDone = cur.progress >= 99;

      auto findShelfCover = [](const std::string& basePath, int targetH) -> std::string {
        if (basePath.empty()) return "";
        if (Storage.exists(basePath.c_str())) return basePath;
        const std::string pHi =
            UITheme::getCoverThumbPath(basePath, UITheme::getInstance().getMetrics().homeCoverHeight);
        if (!pHi.empty() && Storage.exists(pHi.c_str())) return pHi;
        const std::string p1 = UITheme::getCoverThumbPath(basePath, targetH);
        if (!p1.empty() && Storage.exists(p1.c_str())) return p1;
        const std::string p2 = UITheme::getCoverThumbPath(basePath, 226);
        if (!p2.empty() && Storage.exists(p2.c_str())) return p2;
        return "";
      };

      auto drawBookIn3dFrame = [&](const ShelfItem& bkItem, int bx, int by, int bw, int bh, bool isHero) {
        std::string bmpPath;
        if (bkItem.omniTotal >= 2u) {
          const uint8_t actPart = x4c::computeActiveOmnibusPart(
              bkItem.omniDone, bkItem.omniTotal,
              static_cast<uint8_t>(std::max(0, std::min(100, bkItem.progress))));
          char omniBuf[64] = {};
          if (x4c::resolveOmnibusCoverPath(bkItem.path.c_str(), actPart, omniBuf, sizeof(omniBuf))) {
            bmpPath = omniBuf;
          }
        }
        if (bmpPath.empty()) {
          bmpPath = findShelfCover(bkItem.coverBmpPath, bh);
        }
        if (bmpPath.empty()) {
          const std::string bdg = bkItem.progress >= 99
                                      ? std::string("DONE")
                                      : (bkItem.progress == 0 ? std::string("NEW")
                                                              : (std::to_string(bkItem.progress) + "%"));
          x4c::drawHardcoverBook(renderer, bx, by, bw, bh, bkItem.title.c_str(),
                                 bkItem.author.empty() ? nullptr : bkItem.author.c_str(),
                                 bdg.c_str(), bkItem.bookHash, p, UI_10_FONT_ID, SMALL_FONT_ID, !isHero,
                                 bkItem.progress);
          return;
        }
        // Aspect-fill crop + mathematically exact 45-degree oblique mitered 3D hardcover book.
        const int spineW = isHero ? 18 : 10;
        const int depth = isHero ? 12 : 7;
        const int maxCovW = std::max(16, bw - spineW - depth - 4);
        const int maxCovH = std::max(24, bh - depth - 4);
        bool drewBmp = false;
        HalFile cf;
        if (Storage.openFileForRead("GAM", bmpPath, cf) && cf) {
          Bitmap bmp(cf);
          if (bmp.parseHeaders() == BmpReaderError::Ok && bmp.getWidth() > 0 && bmp.getHeight() > 0) {
            const float fbw = static_cast<float>(bmp.getWidth());
            const float fbh = static_cast<float>(bmp.getHeight());
            const float targetAspect = static_cast<float>(maxCovW) / static_cast<float>(maxCovH);
            const float bmpAspect = fbw / fbh;
            float cropX = 0.0f;
            float cropY = 0.0f;
            if (!bmp.is1Bit()) {
              if (bmpAspect > targetAspect) {
                cropX = std::max(0.0f, std::min(0.45f, 1.0f - (targetAspect / bmpAspect)));
              } else if (bmpAspect < targetAspect) {
                cropY = std::max(0.0f, std::min(0.45f, 1.0f - (bmpAspect / targetAspect)));
              }
            }
            const float effW = fbw * (1.0f - cropX);
            const float effH = fbh * (1.0f - cropY);
            float fit = std::min(static_cast<float>(maxCovW) / effW, static_cast<float>(maxCovH) / effH);
            if (fit > 1.0f) fit = 1.0f;  // GfxRenderer::drawBitmap never upscales
            const int dW = std::max(1, static_cast<int>(std::floor(effW * fit)));
            const int dH = std::max(1, static_cast<int>(std::floor(effH * fit)));
            const int frameW = dW + spineW + 4;
            const int frameH = dH + 4;
            const int totalW = frameW + depth;
            const int totalH = frameH + depth;
            const int fx = bx + (bw - totalW) / 2;
            const int fy = by + depth + std::max(0, (bh - totalH) / 2);
            const int frontR = fx + frameW - 1;
            const int covX = fx + spineW + 2;
            const int covY = fy + 2;

            // 1. True 45-degree oblique right page-edge parallelogram (x = frontR + 1 .. frontR + depth)
            for (int d = 1; d <= depth; ++d) {
              const int colTop = fy - d;
              const int colBot = fy + frameH - 1 - d;
              const bool isBackBoard = (d >= depth - 1);
              renderer.fillRect(frontR + d, colTop, 1, colBot - colTop + 1, isBackBoard ? p.ink : p.bg);
              renderer.drawPixel(frontR + d, colTop, p.ink);
              renderer.drawPixel(frontR + d, colBot, p.ink);
            }

            // 2. True 45-degree oblique top page-edge parallelogram (y = fy - 1 .. fy - depth)
            for (int d = 1; d <= depth; ++d) {
              const int xL = fx + d;
              const int xR = frontR + d;
              const bool isBackBoard = (d >= depth - 1);
              renderer.fillRect(xL, fy - d, xR - xL + 1, 1, isBackBoard ? p.ink : p.bg);
              renderer.drawPixel(xL, fy - d, p.ink);
              renderer.drawPixel(xR, fy - d, p.ink);
            }

            // 3. Continuous L-shaped page-edge hairlines turning the EXACT 45-degree miter corner!
            //    Spaced every 3px so 2 crisp p.bg paper pixels separate every hairline on BOTH faces.
            for (int pg = 3; pg < depth - 1; pg += 3) {
              const int py = fy - pg;
              const int pxCorner = frontR + pg;
              const int topLeft = fx + spineW + pg;
              if (pxCorner >= topLeft) {
                renderer.fillRect(topLeft, py, pxCorner - topLeft + 1, 1, p.ink);
              }
              const int yEnd = fy + frameH - 2 - pg;
              if (yEnd >= py) {
                renderer.fillRect(pxCorner, py, 1, yEnd - py + 1, p.ink);
              }
            }

            // 4. Curved spine crown seamlessly joining front spine edge to back top board
            for (int d = 1; d <= depth; ++d) {
              const int xL = fx + d;
              if (d < depth - 1) {
                renderer.fillRect(xL, fy - d, spineW, 1, p.bg);
                if (isHero && (d == 1 || d == 2)) {
                  renderer.drawPixel(xL + 2, fy - d, p.ink);
                }
                renderer.drawPixel(xL, fy - d, p.ink);
                renderer.drawPixel(xL + spineW, fy - d, p.ink);
              } else {
                renderer.fillRect(xL, fy - d, spineW, 1, p.ink);
              }
            }

            // 5. Front cover face (real EPUB/omnibus bitmap)
            renderer.fillRect(fx, fy, frameW, frameH, p.bg);
            const auto prevClip = renderer.getClipRect();
            const int cL = std::max(covX, prevClip[0]);
            const int cT = std::max(covY, prevClip[1]);
            const int cW = std::max(0, std::min(covX + dW, prevClip[0] + prevClip[2]) - cL);
            const int cH = std::max(0, std::min(covY + dH, prevClip[1] + prevClip[3]) - cT);
            renderer.setClipRect(cL, cT, cW, cH);
            renderer.fillRect(covX, covY, dW, dH, false);
            drewBmp = renderer.drawBitmap(bmp, covX, covY, dW, dH, cropX, cropY);
            renderer.setClipRect(prevClip[0], prevClip[1], prevClip[2], prevClip[3]);
            if (drewBmp) {
              // 6. Front cylindrical ribbed spine (18px w/ 5 raised hubs on hero, 10px stippled on side peeks)
              renderer.fillRect(fx, fy, spineW, frameH, p.bg);
              if (isHero) {
                for (int sy = fy + 2; sy < fy + frameH - 2; ++sy) {
                  for (int dx = 0; dx < spineW; ++dx) {
                    if (dx <= 2) {
                      renderer.drawPixel(fx + dx, sy, p.ink);
                    } else if (dx <= 6) {
                      if (((dx + sy) & 1) == 0) renderer.drawPixel(fx + dx, sy, p.ink);
                    } else if (dx <= 10) {
                      if ((dx & 1) == 0 && (sy & 1) == 0) renderer.drawPixel(fx + dx, sy, p.ink);
                    } else if (dx == 15) {
                      renderer.drawPixel(fx + dx, sy, p.ink);
                    }
                  }
                }
                for (int rIdx = 0; rIdx < 5; ++rIdx) {
                  const int ribY = fy + ((frameH * (rIdx + 1)) / 6);
                  renderer.fillRect(fx + 1, ribY - 1, spineW - 2, 1, p.ink);
                  renderer.fillRect(fx + 1, ribY, spineW - 2, 1, p.bg);
                  renderer.fillRect(fx + 1, ribY + 1, spineW - 2, 1, p.ink);
                }
              } else {
                for (int sy = fy + 2; sy < fy + frameH - 2; ++sy) {
                  for (int dx = 0; dx < spineW; ++dx) {
                    if (dx <= 1 || (dx <= 5 && ((dx + sy) & 1) == 0) || dx == spineW - 2) {
                      renderer.drawPixel(fx + dx, sy, p.ink);
                    }
                  }
                }
              }
              // Crisp 2px outer front-board border + 1px cover crease
              renderer.drawRect(fx, fy, frameW, frameH, 2, p.ink);
              renderer.fillRect(covX - 1, fy + 2, 1, frameH - 4, p.ink);

              // 7. Grounded drop shadow hugging bottom front board + exact mitered diagonal bevel
              if (isHero) {
                renderer.fillRect(fx + 3, fy + frameH, frameW - 1, 3, p.ink);
                for (int d = 1; d <= depth; ++d) {
                  renderer.fillRect(frontR + d, fy + frameH - d, 1, 2, p.ink);
                }
                // V-notched hanging ribbon bookmark (14x22px) at bottom-left spine crease
                if (bkItem.progress > 0 && bkItem.progress < 100) {
                  const int ribX = fx + spineW + 2;
                  const int ribY = fy + frameH - 1;
                  constexpr int kRibW = 14;
                  constexpr int kRibH = 22;
                  constexpr int kNotchH = 7;
                  for (int ry = 0; ry < kRibH; ++ry) {
                    if (ry < kRibH - kNotchH) {
                      renderer.fillRect(ribX, ribY + ry, kRibW, 1, p.ink);
                    } else {
                      const int cut = ry - (kRibH - kNotchH) + 1;
                      const int sideW = std::max(1, (kRibW / 2) - cut);
                      renderer.fillRect(ribX, ribY + ry, sideW, 1, p.ink);
                      renderer.fillRect(ribX + kRibW - sideW, ribY + ry, sideW, 1, p.ink);
                    }
                  }
                  renderer.fillRect(ribX + 2, ribY + 1, 1, kRibH - kNotchH - 2, p.bg);
                  renderer.fillRect(ribX + kRibW - 3, ribY + 1, 1, kRibH - kNotchH - 2, p.bg);
                }
              }
            }
          }
        }
        safeClose(cf);
        if (!drewBmp) {
          const std::string bdg = bkItem.progress >= 99
                                      ? std::string("DONE")
                                      : (bkItem.progress == 0 ? std::string("NEW")
                                                              : (std::to_string(bkItem.progress) + "%"));
          x4c::drawHardcoverBook(renderer, bx, by, bw, bh, bkItem.title.c_str(),
                                 bkItem.author.empty() ? nullptr : bkItem.author.c_str(),
                                 bdg.c_str(), bkItem.bookHash, p, UI_10_FONT_ID, SMALL_FONT_ID, !isHero,
                                 bkItem.progress);
        }
      };

      // Left & Right peeking neighbor covers brought close for rich ~110px preview each!
      if (totalBooks > 1) {
        const auto savedClip = renderer.getClipRect();
        // Left peek: x=0..112 (right edge sits ~14px beside hero spine, showing >half the cover!)
        const auto& prevBk = shelfVisible[static_cast<size_t>((shelfSel + totalBooks - 1) % totalBooks)];
        renderer.setClipRect(0, 74, 112, 304);
        drawBookIn3dFrame(prevBk, -104, 86, 212, 278, false);
        renderer.setClipRect(savedClip[0], savedClip[1], savedClip[2], savedClip[3]);
        // Right peek: x=368..480 (left edge sits ~14px beside hero 3D page edge, showing >half the cover!)
        const auto& nextBk = shelfVisible[static_cast<size_t>((shelfSel + 1) % totalBooks)];
        renderer.setClipRect(368, 74, 112, 304);
        drawBookIn3dFrame(nextBk, 372, 86, 212, 278, false);
        renderer.setClipRect(savedClip[0], savedClip[1], savedClip[2], savedClip[3]);
      }

      // Center hero 3D hardcover drawn LAST, proud in front: w=228, h=332 at x=126, y=56
      drawBookIn3dFrame(cur, 126, 56, 228, 332, true);

      // Telemetry Band matching photo: "25% | 4h 13m", subtitle "1/5 Omnibus" (or Author), progress bar + floating %
      std::string teleLine;
      if (curDone) {
        teleLine = "FINISHED";
        if (cur.minutes > 0u) teleLine += "  |  " + inkcards::ReadingStats::formatDuration(cur.minutes);
      } else if (cur.progress == 0) {
        teleLine = "NEW  |  Unopened";
      } else {
        teleLine = std::to_string(cur.progress) + "%";
        if (cur.minutes > 0u) teleLine += "  |  " + inkcards::ReadingStats::formatDuration(cur.minutes);
      }
      renderer.drawCenteredText(UI_12_FONT_ID, 428, teleLine.c_str(), p.ink, EpdFontFamily::BOLD);
      std::string subMeta;
      if (cur.omniTotal >= 2u) {
        subMeta = std::to_string(cur.omniDone) + "/" + std::to_string(cur.omniTotal) + " Omnibus";
      } else if (!cur.author.empty()) {
        subMeta = cur.author;
      }
      if (!subMeta.empty()) {
        renderer.drawCenteredText(SMALL_FONT_ID, 464, subMeta.c_str(), p.ink, EpdFontFamily::REGULAR);
      }

      // Crisp 296x8 progress bar at x=92, y=492 + inverted 46x20 solid p.ink pill badge tracking fill edge
      constexpr int kPbX = 92;
      constexpr int kPbY = 492;
      constexpr int kPbW = 296;
      constexpr int kPbH = 8;
      renderer.drawRect(kPbX, kPbY, kPbW, kPbH, 1, p.ink);
      int fillEndX = kPbX;
      if (cur.progress > 0) {
        const int fw = std::max(4, ((kPbW - 2) * std::min(100, cur.progress)) / 100);
        renderer.fillRect(kPbX + 1, kPbY + 1, fw, kPbH - 2, p.ink);
        fillEndX = kPbX + 1 + fw;
      }
      const std::string floatPct = std::to_string(cur.progress) + "%";
      constexpr int kBadgeW = 46;
      constexpr int kBadgeH = 20;
      const int badgeX = std::max(kPbX, std::min(kPbX + kPbW - kBadgeW, fillEndX - kBadgeW / 2));
      const int badgeY = kPbY + kPbH + 5;
      renderer.fillRect(badgeX, badgeY, kBadgeW, kBadgeH, p.ink);
      // 1px corner trim for crisp rounded-pill look on 1-bit e-ink
      renderer.drawPixel(badgeX, badgeY, p.bg);
      renderer.drawPixel(badgeX + kBadgeW - 1, badgeY, p.bg);
      renderer.drawPixel(badgeX, badgeY + kBadgeH - 1, p.bg);
      renderer.drawPixel(badgeX + kBadgeW - 1, badgeY + kBadgeH - 1, p.bg);
      const int fpw = renderer.getTextWidth(SMALL_FONT_ID, floatPct.c_str(), EpdFontFamily::BOLD);
      const int fplh = renderer.getLineHeight(SMALL_FONT_ID);
      renderer.drawText(SMALL_FONT_ID, badgeX + (kBadgeW - fpw) / 2, badgeY + (kBadgeH - fplh) / 2,
                        floatPct.c_str(), p.bg, EpdFontFamily::BOLD);

      // Helper: uppercase article-stripped title for vertical spine label
      auto formatSpineTitle = [](const std::string& raw) -> std::string {
        std::string s = raw;
        auto startsCi = [&](const char* pref) -> bool {
          size_t k = 0u;
          while (pref[k] != '\0') {
            if (k >= s.size()) return false;
            const char c = (s[k] >= 'A' && s[k] <= 'Z') ? static_cast<char>(s[k] - 'A' + 'a') : s[k];
            if (c != pref[k]) return false;
            ++k;
          }
          return true;
        };
        if (startsCi("the ")) s = s.substr(4u);
        else if (startsCi("an ")) s = s.substr(3u);
        else if (startsCi("a ")) s = s.substr(2u);
        for (char& ch : s) {
          if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        }
        if (s.size() > 18u) {
          s.resize(17u);
          s.push_back('.');
        }
        return s;
      };

      // Living 3D Woodcut Shelf Plank & Thick Tactile Spines (y = 530..744)
      constexpr int kPlankHorizonY = 696;
      constexpr int kPlankSeatY = 704;
      constexpr int kPlankFrontTopY = 708;
      constexpr int kPlankFaceH = 14;
      constexpr int kPlankBottomY = kPlankFrontTopY + kPlankFaceH;  // 722
      constexpr int kActiveLift = 12;
      constexpr int kSpineGap = 2;
      constexpr int kMaxSpines = 7;

      const int winCount = std::min(totalBooks, kMaxSpines);
      int winStart = shelfSel - (winCount / 2);
      if (winStart < 0) winStart = 0;
      if (winStart + winCount > totalBooks) winStart = totalBooks - winCount;

      int totalShelfW = 0;
      for (int sIdx = 0; sIdx < winCount; ++sIdx) {
        const auto& sp = shelfVisible[static_cast<size_t>(winStart + sIdx)];
        totalShelfW += 38 + static_cast<int>(sp.bookHash % 13u);
        if (sIdx + 1 < winCount) totalShelfW += kSpineGap;
      }
      const int shelfStartX = (screenW - totalShelfW) / 2;

      // 1. Chunkier 3D Perspective Shelf Plank (12px top ledge y=696..708, 14px woodgrain fascia y=708..722)
      for (int row = 0; row < (kPlankFrontTopY - kPlankHorizonY); ++row) {
        const int inset = ((kPlankFrontTopY - kPlankHorizonY - 1 - row) * 10) / 11;
        const int lx = 26 + inset;
        const int rx = 454 - inset;
        renderer.fillRect(lx, kPlankHorizonY + row, rx - lx, 1, p.bg);
      }
      // Top horizon edge + angled perspective side bevels
      renderer.fillRect(36, kPlankHorizonY, 408, 1, p.ink);
      renderer.drawLine(36, kPlankHorizonY, 26, kPlankFrontTopY, 1, p.ink);
      renderer.drawLine(444, kPlankHorizonY, 454, kPlankFrontTopY, 1, p.ink);
      // Subtle horizontal top woodgrain ticks across the 12px perspective surface
      renderer.fillRect(44, kPlankHorizonY + 3, 34, 1, p.ink);
      renderer.fillRect(108, kPlankHorizonY + 6, 40, 1, p.ink);
      renderer.fillRect(212, kPlankHorizonY + 4, 30, 1, p.ink);
      renderer.fillRect(298, kPlankHorizonY + 7, 42, 1, p.ink);
      renderer.fillRect(388, kPlankHorizonY + 3, 38, 1, p.ink);

      // Woodgrain front fascia (x=26..454, y=708..722, 14px tall, 2px outer frame)
      renderer.fillRect(26, kPlankFrontTopY, 428, kPlankFaceH, p.bg);
      renderer.fillRect(32, 711, 96, 1, p.ink);
      renderer.fillRect(148, 711, 130, 1, p.ink);
      renderer.fillRect(302, 711, 142, 1, p.ink);
      renderer.fillRect(42, 714, 144, 1, p.ink);
      renderer.fillRect(210, 714, 110, 1, p.ink);
      renderer.fillRect(336, 714, 108, 1, p.ink);
      renderer.fillRect(34, 717, 126, 1, p.ink);
      renderer.fillRect(184, 717, 148, 1, p.ink);
      renderer.fillRect(356, 717, 88, 1, p.ink);
      renderer.fillRect(60, 719, 92, 1, p.ink);
      renderer.fillRect(244, 719, 106, 1, p.ink);
      renderer.fillRect(376, 719, 64, 1, p.ink);
      // Two subtle curved wood-knot arcs inside fascia
      renderer.drawRect(132, 712, 10, 4, 1, p.ink);
      renderer.fillRect(134, 713, 6, 2, p.bg);
      renderer.drawPixel(137, 714, p.ink);
      renderer.drawRect(324, 713, 12, 5, 1, p.ink);
      renderer.fillRect(326, 714, 8, 3, p.bg);
      renderer.drawPixel(330, 715, p.ink);
      renderer.drawRect(26, kPlankFrontTopY, 428, kPlankFaceH, 2, p.ink);

      // 2px underside cast shadow below y=722
      renderer.fillRect(30, kPlankBottomY, 426, 2, p.ink);

      // Architectural 22x20px 3D corbel brackets at x=48 and x=432 (y=722..742)
      for (int by = 0; by < 20; ++by) {
        const int strutW = std::max(5, 22 - (by * 17) / 19);
        // Left corbel (x=48..70) + wall cast shadow + dark inner recess + 1px highlight bevel
        renderer.fillRect(48 + strutW, kPlankBottomY + by, 3, 1, p.ink);
        renderer.fillRect(48, kPlankBottomY + by, strutW, 1, p.ink);
        if (by >= 3 && by < 16 && strutW > 8) {
          renderer.fillRect(51, kPlankBottomY + by, strutW - 6, 1, p.bg);
          renderer.fillRect(52, kPlankBottomY + by, std::max(1, strutW - 9), 1, p.ink);
        }
        // Right corbel (x=410..432) + wall cast shadow + dark inner recess + 1px highlight bevel
        const int rLeft = 432 - strutW;
        renderer.fillRect(432, kPlankBottomY + by, 3, 1, p.ink);
        renderer.fillRect(rLeft, kPlankBottomY + by, strutW, 1, p.ink);
        if (by >= 3 && by < 16 && strutW > 8) {
          renderer.fillRect(rLeft + 3, kPlankBottomY + by, strutW - 6, 1, p.bg);
          renderer.fillRect(rLeft + 5, kPlankBottomY + by, std::max(1, strutW - 9), 1, p.ink);
        }
      }
      renderer.fillRect(48, kPlankBottomY, 22, 2, p.ink);
      renderer.fillRect(410, kPlankBottomY, 22, 2, p.ink);
      renderer.drawLine(51, kPlankBottomY + 17, 67, kPlankBottomY + 3, 1, p.bg);
      renderer.drawLine(429, kPlankBottomY + 17, 413, kPlankBottomY + 3, 1, p.bg);

      // Flanking < / > navigation arrows centered vertically at y=640 (x=22, x=458)
      if (totalBooks > 1) {
        const bool hasLeft = (winStart > 0);
        const bool hasRight = (winStart + winCount < totalBooks);
        for (int ar = 0; ar < 7; ++ar) {
          if (hasLeft) {
            renderer.fillRect(22 - 3 + ar, 640 - ar, 1, ar * 2 + 1, p.ink);
          } else if (ar == 0 || ar == 6 || (ar & 1) == 0) {
            renderer.drawPixel(22 - 3 + ar, 640 - ar, p.ink);
            renderer.drawPixel(22 - 3 + ar, 640 + ar, p.ink);
          }
          if (hasRight) {
            renderer.fillRect(458 + 3 - ar, 640 - ar, 1, ar * 2 + 1, p.ink);
          } else if (ar == 0 || ar == 6 || (ar & 1) == 0) {
            renderer.drawPixel(458 + 3 - ar, 640 - ar, p.ink);
            renderer.drawPixel(458 + 3 - ar, 640 + ar, p.ink);
          }
        }
      }

      // Compute exact spine slots once so contact shadows, unselected books & lifted active book align 1:1
      const int smallLh = renderer.getLineHeight(SMALL_FONT_ID);
      struct SpineLayout {
        int bkIdx = 0;
        int x = 0;
        int w = 0;
        int h = 0;
        int bottomY = 0;
        int topY = 0;
        bool active = false;
      };
      SpineLayout layouts[kMaxSpines];
      int curSpX = shelfStartX;
      for (int sIdx = 0; sIdx < winCount; ++sIdx) {
        const int bkIdx = winStart + sIdx;
        const auto& sp = shelfVisible[static_cast<size_t>(bkIdx)];
        const bool isActive = (bkIdx == shelfSel);
        const int spW = 38 + static_cast<int>(sp.bookHash % 13u);
        const int spH = 112 + static_cast<int>((sp.bookHash >> 4) % 35u);
        const int bottomY = isActive ? (kPlankSeatY - kActiveLift) : kPlankSeatY;
        layouts[sIdx] = SpineLayout{bkIdx, curSpX, spW, spH, bottomY, bottomY - spH, isActive};
        curSpX += spW + kSpineGap;
      }

      // Helper: exact 45-degree oblique mitered top page block + optional exposed right side face
      // Depth vector = (+kDepth, -kDepth). Every page line turns the exact corner pixel cleanly!
      auto drawTopCap = [&](int spX, int spY, int spW, int spH, bool showRightFace, bool isActiveBook) {
        constexpr int kDepth = 9;
        const int frontR = spX + spW - 1;
        // 1. Right side face parallelogram on exposed active / rightmost / taller-neighbor spine
        if (showRightFace) {
          for (int d = 1; d <= kDepth; ++d) {
            const int colTop = spY - d;
            const int colBot = spY + spH - 1 - d;
            const bool isBack = (d >= kDepth - 1);
            renderer.fillRect(frontR + d, colTop, 1, colBot - colTop + 1, (isBack || isActiveBook) ? p.ink : p.bg);
            renderer.drawPixel(frontR + d, colTop, p.ink);
            renderer.drawPixel(frontR + d, colBot, p.ink);
          }
        }
        // 2. Top page-block parallelogram (exact same width spW, ZERO skew!)
        for (int d = 1; d <= kDepth; ++d) {
          const int xL = spX + d;
          const int xR = frontR + d;
          const bool isBack = (d >= kDepth - 1);
          renderer.fillRect(xL, spY - d, xR - xL + 1, 1, isBack ? p.ink : p.bg);
          renderer.drawPixel(xL, spY - d, p.ink);
          renderer.drawPixel(xR, spY - d, p.ink);
        }
        // 3. Continuous L-shaped page-edge hairlines spaced 3px apart (2px crisp paper between!)
        for (int pg = 3; pg < kDepth - 1; pg += 3) {
          const int py = spY - pg;
          const int pxCorner = frontR + pg;
          const int xStart = spX + pg + 2;
          if (pxCorner >= xStart) {
            renderer.fillRect(xStart, py, pxCorner - xStart + 1, 1, p.ink);
          }
          if (showRightFace && !isActiveBook) {
            const int yEnd = spY + spH - 2 - pg;
            if (yEnd >= py) {
              renderer.fillRect(pxCorner, py, 1, yEnd - py + 1, p.ink);
            }
          }
        }
        // 4. Front-spine crown lip (crisp 1px shadow line separating cloth front from pages)
        renderer.fillRect(spX + 1, spY - 1, std::max(1, spW - 2), 1, p.ink);
      };

      // Helper: draw one complete 3D spine (Pass A = unselected, Pass B = pulled-out active)
      auto drawSpine = [&](const SpineLayout& lay, int listIdx) {
        const auto& sp = shelfVisible[static_cast<size_t>(lay.bkIdx)];
        const int spX = lay.x;
        const int spY = lay.topY;
        const int spW = lay.w;
        const int spH = lay.h;
        const int spBot = lay.bottomY;
        const bool isActive = lay.active;
        const uint32_t style = sp.bookHash % 4u;
        const bool isRightmost = (listIdx == winCount - 1);
        const bool showFullRight = isActive || isRightmost;

        // Cast shadow down right side (4px stippled/solid on pulled-out active, 2px inter-book shadow)
        if (isActive) {
          for (int sy = spY + 2; sy <= spBot + 4; ++sy) {
            renderer.fillRect(spX + spW + 9, sy - 9, 2, 1, p.ink);
            if ((sy & 1) == 0) {
              renderer.drawPixel(spX + spW + 11, sy - 9, p.ink);
            }
          }
        } else if (!isRightmost) {
          renderer.fillRect(spX + spW, spY, 2, spH, p.ink);
        }

        // Exact 45-degree oblique mitered 3D top cap (+ exposed right side face on active & rightmost!)
        drawTopCap(spX, spY, spW, spH, showFullRight, isActive);

        // Spine body & binding style (+ cylindrical 2-3px vertical edge-stipple shading on unselected)
        bool textInk = isActive ? p.bg : p.ink;
        if (isActive) {
          renderer.fillRect(spX, spY, spW, spH, p.ink);
          renderer.drawRect(spX, spY, spW, spH, 2, p.ink);
          renderer.fillRect(spX + 3, spY + 6, spW - 6, 1, p.bg);
          renderer.fillRect(spX + 3, spY + 9, spW - 6, 1, p.bg);
          renderer.fillRect(spX + 3, spBot - 9, spW - 6, 1, p.bg);
          renderer.fillRect(spX + 3, spBot - 7, spW - 6, 1, p.bg);
        } else if (style == 0u) {
          // 0: Classic Linen — clean bg, cylindrical edges, embossed double bands
          renderer.fillRect(spX, spY, spW, spH, p.bg);
          renderer.drawRect(spX, spY, spW, spH, 1, p.ink);
          renderer.fillRect(spX + 3, spY + 2, 1, spH - 4, p.ink);
          renderer.fillRect(spX + 4, spY + 2, 1, spH - 4, p.bg);
          renderer.fillRect(spX + 2, spY + 6, spW - 4, 1, p.ink);
          renderer.fillRect(spX + 2, spY + 7, spW - 4, 1, p.bg);
          renderer.fillRect(spX + 2, spY + 8, spW - 4, 1, p.ink);
          renderer.fillRect(spX + 2, spBot - 9, spW - 4, 1, p.ink);
          renderer.fillRect(spX + 2, spBot - 8, spW - 4, 1, p.bg);
          renderer.fillRect(spX + 2, spBot - 7, spW - 4, 1, p.ink);
        } else if (style == 1u) {
          // 1: Dark Cloth w/ White Cartouche — 50% ribbed stipple + solid bg inset title plate
          renderer.fillRect(spX, spY, spW, spH, p.bg);
          for (int sy = spY + 2; sy < spBot - 2; ++sy) {
            for (int sx = spX + 2; sx < spX + spW - 2; ++sx) {
              if (((sx + sy) & 1) == 0) renderer.drawPixel(sx, sy, p.ink);
            }
          }
          renderer.drawRect(spX, spY, spW, spH, 1, p.ink);
          const int plateX = spX + 4;
          const int plateY = spY + 11;
          const int plateW = spW - 8;
          const int plateH = std::max(28, (spBot - 9) - plateY);
          renderer.fillRect(plateX, plateY, plateW, plateH, p.bg);
          renderer.drawRect(plateX, plateY, plateW, plateH, 1, p.ink);
        } else if (style == 2u) {
          // 2: Tooled Leather — solid bg, 1px inner frame, 3-line raised hubs, monogram badge box
          renderer.fillRect(spX, spY, spW, spH, p.bg);
          renderer.drawRect(spX, spY, spW, spH, 1, p.ink);
          renderer.drawRect(spX + 3, spY + 2, spW - 6, spH - 4, 1, p.ink);
          renderer.fillRect(spX + 3, spY + 5, spW - 6, 1, p.ink);
          renderer.fillRect(spX + 3, spY + 7, spW - 6, 1, p.ink);
          renderer.fillRect(spX + 3, spY + 9, spW - 6, 1, p.ink);
          renderer.fillRect(spX + 3, spBot - 10, spW - 6, 1, p.ink);
          renderer.fillRect(spX + 3, spBot - 8, spW - 6, 1, p.ink);
          renderer.fillRect(spX + 3, spBot - 6, spW - 6, 1, p.ink);
          renderer.drawRect(spX + 6, spBot - 37, spW - 12, 16, 1, p.ink);
        } else {
          // 3: Banded Edition — light 25% stipple, 7px solid ink caps, clean bg center strip
          renderer.fillRect(spX, spY, spW, spH, p.bg);
          for (int sy = spY + 8; sy < spBot - 8; sy += 2) {
            for (int sx = spX + 2; sx < spX + spW - 2; sx += 2) {
              renderer.drawPixel(sx, sy, p.ink);
            }
          }
          renderer.fillRect(spX, spY, spW, 7, p.ink);
          renderer.fillRect(spX + 2, spY + 7, spW - 4, 1, p.bg);
          renderer.fillRect(spX, spBot - 7, spW, 7, p.ink);
          renderer.fillRect(spX + 2, spBot - 8, spW - 4, 1, p.bg);
          renderer.drawRect(spX, spY, spW, spH, 1, p.ink);
          const int stripW = std::min(spW - 10, smallLh + 2);
          const int stripX = spX + (spW - stripW) / 2;
          renderer.fillRect(stripX, spY + 11, stripW, std::max(24, (spBot - 10) - (spY + 11)), p.bg);
        }

        // Cylindrical 2-3px vertical edge-stipple shading on unselected spines (curved 3D volume)
        if (!isActive) {
          for (int sy = spY + 2; sy < spBot - 2; ++sy) {
            if ((sy & 1) == 0) {
              renderer.drawPixel(spX + 1, sy, p.ink);
              renderer.drawPixel(spX + 2, sy, p.ink);
              renderer.drawPixel(spX + spW - 2, sy, p.ink);
              renderer.drawPixel(spX + spW - 3, sy, p.ink);
            } else {
              renderer.drawPixel(spX + 1, sy, p.ink);
              renderer.drawPixel(spX + spW - 2, sy, p.ink);
            }
          }
        }

        // Proven v12.14 drawTextRotated90CW anchor math with +15px recovered titleAvailH:
        //   tx = spX + (spW - smallLh) / 2 strictly centers both em-box & uppercase ink inside [spX+4, spX+spW-4].
        const int titleTopY = spY + 15;
        const int titleBottomY = spBot - 41;
        const int titleAvailH = titleBottomY - titleTopY;
        if (titleAvailH >= 12) {
          const std::string spTitle = formatSpineTitle(sp.title);
          const std::string shownTitle =
              renderer.truncatedText(SMALL_FONT_ID, spTitle.c_str(), titleAvailH, EpdFontFamily::REGULAR);
          if (!shownTitle.empty()) {
            const int tx = spX + (spW - smallLh) / 2;
            const int tw = renderer.getTextWidth(SMALL_FONT_ID, shownTitle.c_str(), EpdFontFamily::REGULAR);
            const int ty = titleBottomY - std::max(0, (titleAvailH - tw) / 2);
            const auto sClip = renderer.getClipRect();
            renderer.setClipRect(spX + 4, titleTopY - 1, std::max(1, spW - 8), titleAvailH + 2);
            renderer.drawTextRotated90CW(SMALL_FONT_ID, tx, ty, shownTitle.c_str(), textInk, EpdFontFamily::REGULAR);
            renderer.setClipRect(sClip[0], sClip[1], sClip[2], sClip[3]);
          }
        }

        // Compact bottom monogram + 2-digit shelf index (+6px recovered title room!)
        char mono[3] = {'B', 'K', '\0'};
        x4c::formatArticleStrippedMonogram(sp.title, mono);
        const int mw = renderer.getTextWidth(SMALL_FONT_ID, mono, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, spX + (spW - mw) / 2, spBot - 39, mono, textInk, EpdFontFamily::BOLD);

        char idxStr[4];
        const int shownNum = (lay.bkIdx + 1) % 100;
        idxStr[0] = static_cast<char>('0' + (shownNum / 10));
        idxStr[1] = static_cast<char>('0' + (shownNum % 10));
        idxStr[2] = '\0';
        const int iw = renderer.getTextWidth(SMALL_FONT_ID, idxStr, EpdFontFamily::REGULAR);
        renderer.drawText(SMALL_FONT_ID, spX + (spW - iw) / 2, spBot - 25, idxStr, textInk, EpdFontFamily::REGULAR);

        // Integrated 3px mini progress bar at bottom when progress > 0
        if (sp.progress > 0) {
          const int barX = spX + 4;
          const int barW = std::max(6, spW - 8);
          const int barY = spBot - 5;
          renderer.drawRect(barX, barY, barW, 3, 1, textInk);
          const int pfw = std::max(1, ((barW - 2) * std::min(100, sp.progress)) / 100);
          renderer.fillRect(barX + 1, barY + 1, pfw, 1, textInk);
        }

        // Upward 8px pointer triangle centered on plank front face under pulled-out active spine
        if (isActive) {
          const int triCx = spX + spW / 2;
          for (int row = 0; row < 8; ++row) {
            renderer.fillRect(triCx - row - 1, kPlankFrontTopY + 3 + row, row * 2 + 3, 1, p.bg);
            renderer.fillRect(triCx - row, kPlankFrontTopY + 3 + row, row * 2 + 1, 1, p.ink);
          }
        }
      };

      // 2. Contact shadows on shelf top (resting shadow strips + recessed footprint under lifted active slot)
      for (int sIdx = 0; sIdx < winCount; ++sIdx) {
        const auto& lay = layouts[sIdx];
        if (lay.active) {
          for (int sy = kPlankSeatY - 3; sy <= kPlankSeatY + 2; ++sy) {
            for (int sx = lay.x + 2; sx < lay.x + lay.w; ++sx) {
              if (((sx + sy) & 1) == 0 || sy >= kPlankSeatY) {
                renderer.drawPixel(sx, sy, p.ink);
              }
            }
          }
        } else {
          renderer.fillRect(lay.x + 1, kPlankSeatY, lay.w + 2, 2, p.ink);
        }
      }

      // 3. Pass A: all unselected resting spines (drawn right-to-left so receding 3D tops layer cleanly!)
      for (int sIdx = winCount - 1; sIdx >= 0; --sIdx) {
        if (!layouts[sIdx].active) drawSpine(layouts[sIdx], sIdx);
      }
      // 4. Pass B: pulled-out active spine drawn LAST so it overlaps cleanly with its 3D right board & shadow
      for (int sIdx = 0; sIdx < winCount; ++sIdx) {
        if (layouts[sIdx].active) drawSpine(layouts[sIdx], sIdx);
      }

      set("Back", "Open", "Filter", "List");
      break;
    }
    case Screen::HighlightsView: {
      x4c::drawStatusBar(renderer, screenW, "HIGHLIGHTS", "// .MD", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int lh = renderer.getLineHeight(UI_10_FONT_ID);
      const std::string slice = noteOffset < noteContent.size() ? noteContent.substr(noteOffset, 900u) : "";
      const auto lines = renderer.wrappedText(UI_10_FONT_ID, slice.c_str(), innerW, 24);
      for (const auto& ln : lines) {
        if (y + lh > screenH - footerH - 12) break;
        renderer.drawText(UI_10_FONT_ID, pad, y, ln.c_str(), p.ink);
        y += lh;
      }
      set("Back", "Back", "Prev", "Next");
      break;
    }
    case Screen::QuickCapture: {
      static const char* kTags[6] = {"STUDY IDEA", "BOOK QUOTE", "FOLLOW UP", "VOCAB", "TODO", "NOTE"};
      x4c::drawStatusBar(renderer, screenW, "INBOX", "// CAPTURE", "SD SYNC", nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int rowH = 52;
      for (int i = 0; i < 6; ++i) {
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, kTags[i], nullptr, i == captureSel, p, UI_10_FONT_ID,
                          SMALL_FONT_ID);
        y += rowH;
      }
      y += 16;
      renderer.drawText(SMALL_FONT_ID, pad, y, captureStatus.c_str(), p.ink);
      set("Back", "Log", "Up", "Down");
      break;
    }
    case Screen::Pomodoro: {
      const uint32_t totalSec = pomoBreak ? (pomoDeepMode ? 10u * 60u : 5u * 60u)
                                          : (pomoDeepMode ? 50u * 60u : 25u * 60u);
      const uint32_t doneSec = totalSec >= pomoRemainingSec ? (totalSec - pomoRemainingSec) : 0u;
      x4c::drawStatusBar(renderer, screenW, "TIMER", pomoDeepMode ? "// 50/10" : "// 25/5",
                         pomoBreak ? "BREAK" : "FOCUS", nullptr, false, 0u, p, UI_10_FONT_ID, SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y + 36, innerW, 210, p, pomoRunning);
      renderer.drawCenteredText(UI_12_FONT_ID, y + 84, formatMmSs(pomoRemainingSec).c_str(), p.ink,
                                EpdFontFamily::BOLD);
      x4c::drawSegmentedBar(renderer, pad + 24, y + 150, innerW - 48, 16, doneSec, totalSec, 20, p.ink);
      renderer.drawCenteredText(SMALL_FONT_ID, y + 190,
                                pomoRunning ? "RUNNING (1-MIN E-INK REFRESH)" : "PAUSED - PRESS START", p.ink);
      set("Back", pomoRunning ? "Pause" : "Start", "Reset", pomoDeepMode ? "25/5" : "50/10");
      break;
    }
    case Screen::DiceLab: {
      x4c::drawStatusBar(renderer, screenW, "DICE", "// RANDOM", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y + 40, innerW, 180, p, true);
      renderer.drawCenteredText(SMALL_FONT_ID, y + 72, diceLabel.c_str(), p.ink, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_12_FONT_ID, y + 118, diceResult.c_str(), p.ink, EpdFontFamily::BOLD);
      if (!diceHistory.empty()) {
        renderer.drawCenteredText(SMALL_FONT_ID, y + 244, ("RECENT: " + diceHistory).c_str(), p.ink);
      }
      set("Coin", "D6", "D20", "2D6");
      break;
    }
    case Screen::Breathing: {
      const uint32_t d1 = 4u;
      const uint32_t d2 = breathBoxMode ? 4u : 7u;
      const uint32_t d3 = breathBoxMode ? 4u : 8u;
      const uint32_t d4 = breathBoxMode ? 4u : 0u;
      const uint32_t total = d1 + d2 + d3 + d4;
      const uint32_t t = breathRunning ? (((millis() - breathCycleStartMs) / 1000u) % total) : 0u;
      const char* phase = "INHALE";
      uint32_t rem = d1;
      int boxSize = 110;
      if (t < d1) {
        phase = "INHALE";
        rem = d1 - t;
        boxSize = 84 + static_cast<int>((140u * (t + 1u)) / d1);
      } else if (t < d1 + d2) {
        phase = "HOLD";
        rem = (d1 + d2) - t;
        boxSize = 224;
      } else if (t < d1 + d2 + d3) {
        phase = "EXHALE";
        rem = (d1 + d2 + d3) - t;
        boxSize = 224 - static_cast<int>((140u * (t - d1 - d2 + 1u)) / d3);
      } else {
        phase = "REST";
        rem = total - t;
        boxSize = 84;
      }
      x4c::drawStatusBar(renderer, screenW, "BREATH", breathBoxMode ? "// BOX" : "// 4-7-8", phase, nullptr, false, 0u,
                         p, UI_10_FONT_ID, SMALL_FONT_ID);
      const int bx = (screenW - boxSize) / 2;
      const int by = (screenH - footerH - boxSize + x4c::kHeaderH) / 2;
      x4c::drawBracketFrame(renderer, bx, by, boxSize, boxSize, 22, 4, p.ink);
      renderer.drawRect(bx + 10, by + 10, boxSize - 20, boxSize - 20, 1, p.ink);
      renderer.drawCenteredText(UI_12_FONT_ID, by + boxSize / 2 - 22, phase, p.ink, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, by + boxSize / 2 + 14, std::to_string(rem).c_str(), p.ink);
      set("Back", breathRunning ? "Pause" : "Start", "Mode", "Mode");
      break;
    }
    case Screen::Quotes: {
      const std::string qBadge = std::to_string(quoteIdx + 1) + "/" + std::to_string(kQuoteCount);
      x4c::drawStatusBar(renderer, screenW, "QUOTE", "// CHILL", qBadge.c_str(), nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int cardH = screenH - footerH - y - 40;
      x4c::drawCardFrame(renderer, pad, y + 10, innerW, cardH, p, false);
      const int lh = renderer.getLineHeight(UI_12_FONT_ID);
      const auto lines = renderer.wrappedText(UI_12_FONT_ID, kChillQuotes[quoteIdx], innerW - 56, 7);
      int ty = y + 10 + (cardH - static_cast<int>(lines.size()) * lh) / 2;
      for (const auto& ln : lines) {
        renderer.drawCenteredText(UI_12_FONT_ID, ty, ln.c_str(), p.ink);
        ty += lh;
      }
      set("Back", "Rand", "Prev", "Next");
      break;
    }
    case Screen::SmokeLounge: {
      x4c::drawStatusBar(renderer, screenW, "LOUNGE", "// SECRET", "UNLOCKED", nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y + 16, innerW, screenH - footerH - y - 48, p, true);
      static const char* kAscii[7] = {
          "     (  )   (   )  )",
          "  ) (   )  (  (     ",
          "  ( )  (    ) )     ",
          "  _____________     ",
          " <_____________> __ ",
          " |  STAY CHILL ||_||",
          "  \\___________/____/",
      };
      int ay = y + 72;
      for (const char* line : kAscii) {
        renderer.drawCenteredText(SMALL_FONT_ID, ay, line, p.ink);
        ay += renderer.getLineHeight(SMALL_FONT_ID) + 3;
      }
      ay += 32;
      renderer.drawCenteredText(UI_10_FONT_ID, ay, ("UPTIME: " + formatHhMmSs(millis() / 1000u)).c_str(), p.ink,
                                EpdFontFamily::BOLD);
      ay += renderer.getLineHeight(UI_10_FONT_ID) + 10;
      renderer.drawCenteredText(SMALL_FONT_ID, ay, ("FREE HEAP: " + std::to_string(ESP.getFreeHeap() / 1024u) + " KB").c_str(),
                                p.ink);
      set("Exit", "Exit", "Exit", "Exit");
      break;
    }
    case Screen::Sudoku: {
      x4c::drawStatusBar(renderer, screenW, "SUDOKU", sudoku.difficulty() == 0 ? "// EASY" : "// MED",
                         sudoku.isSolved() ? "SOLVED" : nullptr, nullptr, false, 0u, p, UI_10_FONT_ID, SMALL_FONT_ID);
      const int boardPx = (screenW - 2 * pad) < usableH ? (screenW - 2 * pad) : usableH;
      const int cellPx = boardPx / 9;
      const int bx = (screenW - cellPx * 9) / 2;
      const int by = y + 8;
      renderer.drawRect(bx, by, cellPx * 9, cellPx * 9, 2, p.ink);
      for (size_t i = 1; i < 9; ++i) {
        const int t = (i % 3 == 0) ? 2 : 1;
        renderer.fillRect(bx, by + static_cast<int>(i) * cellPx, cellPx * 9, t, p.ink);
        renderer.fillRect(bx + static_cast<int>(i) * cellPx, by, t, cellPx * 9, p.ink);
      }
      for (size_t r = 0; r < 9; ++r) {
        for (size_t c = 0; c < 9; ++c) {
          const size_t idx = r * 9 + c;
          const int cx = bx + static_cast<int>(c) * cellPx;
          const int cy = by + static_cast<int>(r) * cellPx;
          const bool cur = (r == sudoku.cursorRow() && c == sudoku.cursorCol());
          if (cur) renderer.fillRect(cx + 2, cy + 2, cellPx - 4, cellPx - 4, p.ink);
          const uint8_t v = sudoku.cell(idx);
          if (v != 0) {
            std::string label = std::to_string(v);
            if (sudoku.hasConflict(idx)) label += "!";
            renderer.drawText(UI_10_FONT_ID, cx + cellPx / 3, cy + cellPx / 4, label.c_str(), cur ? p.bg : p.ink,
                              sudoku.isFixed(idx) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
          }
        }
      }
      set("Right", "Down", "Num+", "Clear");
      break;
    }
    case Screen::Game2048: {
      const char* badge = g2048.isGameOver() ? "OVER" : (g2048.hasWon() ? "2048!" : nullptr);
      x4c::drawStatusBar(renderer, screenW, "2048", ("BEST " + std::to_string(g2048.bestScore())).c_str(), badge,
                         std::to_string(g2048.score()).c_str(), false, 0u, p, UI_10_FONT_ID, SMALL_FONT_ID);
      const int boardPx = (screenW - 2 * pad) < usableH ? (screenW - 2 * pad) : usableH;
      const int cellPx = boardPx / 4;
      const int bx = (screenW - cellPx * 4) / 2;
      const int by = y + 12;
      for (size_t r = 0; r < 4; ++r) {
        for (size_t c = 0; c < 4; ++c) {
          const int cx = bx + static_cast<int>(c) * cellPx;
          const int cy = by + static_cast<int>(r) * cellPx;
          const uint16_t v = g2048.tile(r, c);
          if (v >= 128u) {
            renderer.fillRect(cx + 3, cy + 3, cellPx - 6, cellPx - 6, p.ink);
          } else {
            renderer.drawRect(cx + 3, cy + 3, cellPx - 6, cellPx - 6, v > 0u ? 2 : 1, p.ink);
          }
          if (v != 0) {
            const std::string label = std::to_string(v);
            const int lw = renderer.getTextWidth(UI_12_FONT_ID, label.c_str(), EpdFontFamily::BOLD);
            renderer.drawText(UI_12_FONT_ID, cx + (cellPx - lw) / 2,
                              cy + (cellPx - renderer.getLineHeight(UI_12_FONT_ID)) / 2, label.c_str(),
                              v >= 128u ? p.bg : p.ink, EpdFontFamily::BOLD);
          }
        }
      }
      set("Left", "Up", "Down", "Right");
      break;
    }
    case Screen::Minesweeper: {
      const char* badge = mines.isLost() ? "BOOM" : (mines.isWon() ? "CLEAR" : nullptr);
      x4c::drawStatusBar(renderer, screenW, "MINES", "// 9x9", badge, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int boardPx = (screenW - 2 * pad) < usableH ? (screenW - 2 * pad) : usableH;
      const int cellPx = boardPx / 9;
      const int bx = (screenW - cellPx * 9) / 2;
      const int by = y + 8;
      for (size_t r = 0; r < 9; ++r) {
        for (size_t c = 0; c < 9; ++c) {
          const int cx = bx + static_cast<int>(c) * cellPx;
          const int cy = by + static_cast<int>(r) * cellPx;
          const bool cur = (r == mines.cursorRow() && c == mines.cursorCol());
          if (cur) renderer.fillRect(cx + 1, cy + 1, cellPx - 2, cellPx - 2, p.ink);
          else renderer.drawRect(cx + 1, cy + 1, cellPx - 2, cellPx - 2, 1, p.ink);
          const char* glyph = "";
          std::string num;
          if (mines.isRevealed(r, c)) {
            if (mines.hasMine(r, c)) glyph = "*";
            else if (mines.adjCount(r, c) > 0) {
              num = std::to_string(mines.adjCount(r, c));
              glyph = num.c_str();
            }
          } else if (mines.isLost() && mines.hasMine(r, c)) {
            glyph = "X";
          } else if (mines.isFlagged(r, c)) {
            glyph = "F";
          } else {
            glyph = ".";
          }
          renderer.drawText(UI_10_FONT_ID, cx + cellPx / 3, cy + cellPx / 4, glyph, cur ? p.bg : p.ink,
                            EpdFontFamily::BOLD);
        }
      }
      set("Right", "Down", "Open", "Flag");
      break;
    }
    case Screen::SleepGallery:
    case Screen::RefSheets:
      break;
  }

  x4c::drawFooterBar(renderer, screenW, screenH, footerH, hint, p, SMALL_FONT_ID);
  const uint16_t baseCad = games::HighScoreData::cadenceTurns(highScores.refreshCadenceIdx);
  const int effCad = static_cast<int>(baseCad);
  if (forceFullRefreshNext || (effCad > 0 && movesSinceFullRefresh >= effCad)) {
    forceFullRefreshNext = false;
    movesSinceFullRefresh = 0;
    ++fullRefreshes;
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
  } else {
    ++movesSinceFullRefresh;
    ++partialRefreshes;
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}
