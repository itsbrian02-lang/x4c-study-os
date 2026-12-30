#include "GamesActivity.h"

#include <Arduino.h>
#include <Bitmap.h>
#include <BookLedger.h>
#include <Epub.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <InkCardsSerialization.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <ReadingStats.h>
#include <Utf8Util.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "RecentBooksStore.h"
#include "activities/X4cTheme.h"
#include "activities/boot_sleep/SleepActivity.h"
#include "activities/games/MorningEditionUtil.h"
#include "activities/inkcards/InkCardsActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/BookProgress.h"
#include "util/X4cStorage.h"

namespace {

constexpr char kSelfTestTmp[] = "/inkcards/state/.selftest.tmp";
constexpr int kMaxHeadlines = 5;

int s_lastShelfSel = 0;

const char* themeLabel(uint8_t id) { return (id == 1u) ? "Night Ink" : "Paper Classic"; }

std::string formatHhMmSs(uint32_t totalSec) {
  char buf[20];
  std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", static_cast<unsigned>(totalSec / 3600u),
                static_cast<unsigned>((totalSec / 60u) % 60u), static_cast<unsigned>(totalSec % 60u));
  return buf;
}

bool endsWithCi(const std::string& name, const char* ext) {
  const size_t extLen = std::strlen(ext);
  if (name.size() <= extLen) return false;
  const size_t off = name.size() - extLen;
  for (size_t i = 0u; i < extLen; ++i) {
    unsigned char a = static_cast<unsigned char>(name[off + i]);
    unsigned char b = static_cast<unsigned char>(ext[i]);
    if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
    if (a != b) return false;
  }
  return true;
}

bool titlesMatch(const std::string& a, const std::string& b) {
  auto norm = [](const std::string& s) {
    size_t i = 0u;
    size_t j = s.size();
    while (i < j && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    while (j > i && (s[j - 1u] == ' ' || s[j - 1u] == '\t' || s[j - 1u] == '\r' || s[j - 1u] == '\n')) --j;
    std::string out;
    out.reserve(j - i);
    for (size_t k = i; k < j; ++k) {
      const unsigned char c = static_cast<unsigned char>(s[k]);
      out.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c));
    }
    return out;
  };
  const std::string na = norm(a);
  const std::string nb = norm(b);
  if (na.empty() || nb.empty()) return false;
  if (na == nb) return true;
  const std::string& sh = na.size() < nb.size() ? na : nb;
  const std::string& lg = na.size() < nb.size() ? nb : na;
  const char sep = lg[sh.size()];
  return sh.size() >= 4u && lg.compare(0u, sh.size(), sh) == 0 &&
         (sep == ' ' || sep == '-' || sep == ':' || sep == '_');
}

std::string findShelfCoverPath(const std::string& basePath, int targetH) {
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
}

std::string formatSpineTitle(const std::string& raw) {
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
  if (startsCi("the ")) s.erase(0u, 4u);
  else if (startsCi("an ")) s.erase(0u, 3u);
  else if (startsCi("a ")) s.erase(0u, 2u);
  for (char& ch : s) {
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
  }
  if (s.size() > 18u) {
    s = inkcards::utf8Truncate(s, 17u);
    s.push_back('.');
  }
  return s;
}

int releasedSlotFor(const MappedInputManager& mappedInput) {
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

bool verifyRawProbeCrc(inkcards::ByteReader& r) {
  std::vector<uint8_t> buf;
  const uint32_t sz = r.size();
  if (sz < 5u || sz > 64u || !r.seek(0u)) return false;
  buf.resize(sz);
  if (r.read(buf.data(), sz) != sz) return false;
  const size_t pl = sz - 4u;
  return inkcards::crc32Bytes(buf.data(), pl) == inkcards::readU32Le(&buf[pl]);
}

}  // namespace

void GamesActivity::savePrefs() {
  prefs.sanitize();
  (void)x4c::saveSystemPrefs(prefs);
}

void GamesActivity::refreshJournalSnapshot() {
  snapHighlightCount = 0u;
  snapNoteCount = 0u;
  snapRatedCount = 0u;
  snapBooksFin = 0u;
  {
    std::vector<uint8_t> raw;
    if (x4c::readFileAll("JRN", "/sync/highlights.md", raw, 32768u) ||
        x4c::readFileAll("JRN", "/sync/highlights.md.bak", raw, 32768u)) {
      bool inLine = false;
      for (uint8_t b : raw) {
        if (b == '\n' || b == '\r') {
          inLine = false;
        } else if (!inLine && b != ' ' && b != '\t') {
          ++snapHighlightCount;
          inLine = true;
        }
      }
    }
  }
  {
    HalFile dir = Storage.open("/notes");
    if (dir && dir.isDirectory()) {
      for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
        char buf[128] = {};
        entry.getName(buf, sizeof(buf));
        const bool isDir = entry.isDirectory();
        x4c::safeClose(entry);
        if (!isDir && buf[0] != '.' && (endsWithCi(buf, ".md") || endsWithCi(buf, ".txt"))) {
          ++snapNoteCount;
        }
      }
    }
    x4c::safeClose(dir);
  }
  inkcards::BookLedger ledger;
  if (x4c::loadBookLedger(ledger)) {
    for (const auto& br : ledger.records()) {
      if (br.rating >= 1u && br.rating <= 5u) ++snapRatedCount;
    }
    const size_t creds = ledger.totalFinishedCredits();
    snapBooksFin = static_cast<uint16_t>(creds > 0xFFFFu ? 0xFFFFu : creds);
  }
}

void GamesActivity::loadFieldNotes() {
  fieldNotes.clear();
  fieldNoteOpen = false;
  fieldNoteContent.clear();
  fieldNoteOffset = 0u;
  HalFile dir = Storage.open("/notes");
  if (dir && dir.isDirectory()) {
    for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      char buf[128] = {};
      entry.getName(buf, sizeof(buf));
      const bool isDir = entry.isDirectory();
      x4c::safeClose(entry);
      if (isDir || buf[0] == '.' || buf[0] == '\0') continue;
      if (!endsWithCi(buf, ".md") && !endsWithCi(buf, ".txt")) continue;
      fieldNotes.push_back(FieldNoteItem{std::string(buf), std::string("/notes/") + buf});
    }
  }
  x4c::safeClose(dir);
  std::sort(fieldNotes.begin(), fieldNotes.end(),
            [](const FieldNoteItem& a, const FieldNoteItem& b) { return a.name < b.name; });
  if (fieldNoteSel >= static_cast<int>(fieldNotes.size())) fieldNoteSel = 0;
}

void GamesActivity::openSelectedFieldNote() {
  if (fieldNotes.empty() || fieldNoteSel < 0 || fieldNoteSel >= static_cast<int>(fieldNotes.size())) return;
  std::vector<uint8_t> raw;
  const auto& note = fieldNotes[static_cast<size_t>(fieldNoteSel)];
  if (x4c::readFileAll("JRN", note.fullPath.c_str(), raw, 32768u)) {
    fieldNoteContent.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
  } else {
    fieldNoteContent = "(Could not read note file.)";
  }
  fieldNoteOffset = 0u;
  fieldNoteOpen = true;
}

void GamesActivity::loadRatingsLog() {
  ratingsLog.clear();
  inkcards::BookLedger ledger;
  if (!x4c::loadBookLedger(ledger)) return;

  for (const auto& br : ledger.records()) {
    if (!br.isFinished() && br.rating == 0u && br.completedSubBookCount() == 0u) continue;
    LogEntry le;
    le.bookHash = br.bookHash;
    le.title = br.title[0] != '\0' ? std::string(br.title) : std::string("Book");
    le.minutes = br.totalMinutes();
    le.rating = br.rating;
    le.progress = br.progressPercent;
    le.finished = br.isFinished();
    if (br.omnibusSubCount >= 2u) {
      le.omniDone = br.completedSubBookCount();
      le.omniTotal = br.omnibusSubCount;
    }
    ratingsLog.push_back(std::move(le));
  }
  if (ratingsLog.empty()) {
    ratingsSel = 0;
    return;
  }

  // Resolve matching SD paths once outside render (RECENT_BOOKS first, then LibraryIndexFile).
  for (const auto& bk : RECENT_BOOKS.getBooks()) {
    if (RecentBooksStore::isMissing(bk)) continue;
    const uint32_t bh = inkcards::BookLedger::computeBookHash(bk.path, bk.title);
    for (auto& le : ratingsLog) {
      if (le.path.empty() && le.bookHash == bh) le.path = bk.path;
    }
  }
  bool anyMissing = false;
  for (const auto& le : ratingsLog) {
    if (le.path.empty()) {
      anyMissing = true;
      break;
    }
  }
  if (anyMissing) {
    const char* indexPath = library::libraryIndexPath();
    library::LibraryIndexFile index;
    if (indexPath && Storage.exists(indexPath) && index.open(indexPath)) {
      const uint16_t n = index.bookCount();
      std::string pth;
      std::string ttl;
      for (uint16_t i = 0u; i < n; ++i) {
        library::ClixRecord rec{};
        if (!index.readRecord(i, rec)) continue;
        pth.clear();
        ttl.clear();
        if (!index.readPath(rec, pth)) continue;
        if (!index.readTitle(rec, ttl) || ttl.empty()) index.readName(rec, ttl);
        const uint32_t bh = inkcards::BookLedger::computeBookHash(pth, ttl);
        for (auto& le : ratingsLog) {
          if (le.path.empty() && le.bookHash == bh) le.path = pth;
        }
      }
      index.close();
    }
  }

  std::sort(ratingsLog.begin(), ratingsLog.end(), [](const LogEntry& a, const LogEntry& b) {
    if (a.rating != b.rating) return a.rating > b.rating;
    if (a.finished != b.finished) return a.finished;
    if (a.minutes != b.minutes) return a.minutes > b.minutes;
    return a.title < b.title;
  });
  if (ratingsSel >= static_cast<int>(ratingsLog.size())) ratingsSel = 0;
}

void GamesActivity::loadMorningEditions() {
  morningEditions.clear();
  auto scan = [this](const char* dirPath, bool archived) {
    HalFile dir = Storage.open(dirPath);
    if (!dir || !dir.isDirectory()) {
      x4c::safeClose(dir);
      return;
    }
    for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      char buf[128] = {};
      entry.getName(buf, sizeof(buf));
      const bool isDir = entry.isDirectory();
      x4c::safeClose(entry);
      if (isDir || buf[0] == '.' || buf[0] == '\0') continue;
      std::string iso;
      std::string lbl;
      if (!x4c::parseMorningEditionDate(buf, iso, lbl)) continue;
      morningEditions.push_back(MorningEditionItem{iso, lbl, std::string(dirPath) + "/" + buf, archived});
    }
    x4c::safeClose(dir);
  };
  scan("/MorningEdition", false);
  scan("/MorningEdition/archive", true);
  std::sort(morningEditions.begin(), morningEditions.end(),
            [](const MorningEditionItem& a, const MorningEditionItem& b) {
              if (a.dateIso != b.dateIso) return a.dateIso > b.dateIso;
              return !a.archived && b.archived;
            });
  if (morningSel >= static_cast<int>(morningEditions.size())) morningSel = 0;
  refreshMorningHeadlines();
}

void GamesActivity::refreshMorningHeadlines() {
  if (morningEditions.empty() || morningSel < 0 ||
      morningSel >= static_cast<int>(morningEditions.size())) {
    cachedEdPath.clear();
    cachedEdSize = 0u;
    cachedHeadlines.clear();
    return;
  }
  const auto& selEd = morningEditions[static_cast<size_t>(morningSel)];
  uint32_t curSize = 0u;
  HalFile szf;
  if (Storage.openFileForRead("GAM", selEd.fullPath, szf) && szf) {
    curSize = szf.size();
  }
  x4c::safeClose(szf);

  if (cachedEdPath == selEd.fullPath && cachedEdSize == curSize) return;
  cachedEdPath = selEd.fullPath;
  cachedEdSize = curSize;
  cachedHeadlines.clear();

  Epub edEpub(selEd.fullPath, "/.crosspoint");
  if (!edEpub.load(false, true)) return;
  const int tocN = edEpub.getTocItemsCount();
  for (int ti = 0; ti < tocN && static_cast<int>(cachedHeadlines.size()) < kMaxHeadlines; ++ti) {
    const auto entry = edEpub.getTocItem(ti);
    if (entry.title.empty() || x4c::isMorningEditionBoilerplate(entry.title)) continue;
    size_t a = 0u;
    size_t b = entry.title.size();
    while (a < b && (entry.title[a] == ' ' || entry.title[a] == '\t' || entry.title[a] == '\r' ||
                     entry.title[a] == '\n')) {
      ++a;
    }
    while (b > a && (entry.title[b - 1u] == ' ' || entry.title[b - 1u] == '\t' || entry.title[b - 1u] == '\r' ||
                     entry.title[b - 1u] == '\n')) {
      --b;
    }
    if (b <= a) continue;
    cachedHeadlines.push_back(inkcards::utf8Truncate(entry.title.substr(a, b - a), 95u));
  }
}

void GamesActivity::loadHighlights() {
  std::vector<uint8_t> raw;
  if (x4c::readFileAll("GAM", "/sync/highlights.md", raw, 32768u) ||
      x4c::readFileAll("GAM", "/sync/highlights.md.bak", raw, 32768u)) {
    highlightsContent.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
  } else {
    highlightsContent = "No highlights yet.\nHold Left (0.9s) while reading to bookmark a highlight.";
  }
  highlightsOffset = 0u;
}

void GamesActivity::loadReadShelf() {
  shelfItems.clear();
  std::string lastTitle;
  uint32_t lastMins = 0u;
  inkcards::ReadingStats rs;
  if (x4c::loadReadingStats(rs)) {
    lastTitle = rs.lastBookTitle;
    lastMins = rs.lastBookMinutes;
  }
  inkcards::BookLedger ledger;
  (void)x4c::loadBookLedger(ledger);

  for (const auto& bk : RECENT_BOOKS.getBooks()) {
    if (RecentBooksStore::isMissing(bk)) continue;
    ShelfItem it;
    it.path = bk.path;
    it.title = bk.title.empty() ? bk.path : bk.title;
    it.author = bk.author;
    it.coverBmpPath = bk.coverBmpPath;
    const int prog = loadBookProgress(bk.path);
    it.progress = prog > 0 ? std::min(100, prog) : 0;
    const uint32_t bh = inkcards::BookLedger::computeBookHash(bk.path, bk.title);
    it.bookHash = (bh == 0u) ? 1u : bh;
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

  std::sort(shelfItems.begin(), shelfItems.end(), [](const ShelfItem& a, const ShelfItem& b) {
    const bool aDone = a.progress >= 99;
    const bool bDone = b.progress >= 99;
    if (aDone != bDone) return !aDone;
    if (a.progress != b.progress) return a.progress > b.progress;
    if (a.minutes != b.minutes) return a.minutes > b.minutes;
    return a.path < b.path;
  });

  shelfSel = s_lastShelfSel;
  rebuildShelfView();
}

void GamesActivity::resolveShelfCovers() {
  if (shelfVisible.empty()) return;
  const int n = static_cast<int>(shelfVisible.size());
  const int idxs[3] = {shelfSel, (shelfSel + n - 1) % n, (shelfSel + 1) % n};
  const int count = (n > 1) ? 3 : 1;
  for (int i = 0; i < count; ++i) {
    auto& bkItem = shelfVisible[static_cast<size_t>(idxs[i])];
    if (!bkItem.resolvedCoverPath.empty()) continue;
    if (bkItem.omniTotal >= 2u) {
      const uint8_t actPart = x4c::computeActiveOmnibusPart(
          bkItem.omniDone, bkItem.omniTotal,
          static_cast<uint8_t>(std::max(0, std::min(100, bkItem.progress))));
      char omniBuf[64] = {};
      if (x4c::resolveOmnibusCoverPath(bkItem.path.c_str(), actPart, omniBuf, sizeof(omniBuf))) {
        bkItem.resolvedCoverPath = omniBuf;
        continue;
      }
    }
    bkItem.resolvedCoverPath = findShelfCoverPath(bkItem.coverBmpPath, i == 0 ? 332 : 278);
  }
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
  resolveShelfCovers();
}

void GamesActivity::refreshDiagnosticsAssets(bool scanFreeSpace) {
  diagSlotsOk = 0;
  diagLightSlotsOk = 0;
  for (int s = 1; s <= SleepActivity::artCount(); ++s) {
    const std::string dp = "/screensavers/slot" + std::to_string(s) + ".bin";
    HalFile df;
    if (Storage.openFileForRead("DIAG", dp, df) && df && df.size() == 48000u) ++diagSlotsOk;
    x4c::safeClose(df);
  }
  const char* const kLeafPaths[2] = {"/screensavers/home_leaf.bin", "/screensavers/light/home_leaf.bin"};
  for (const char* lp : kLeafPaths) {
    HalFile lf;
    if (Storage.openFileForRead("DIAG", lp, lf) && lf && lf.size() == 7952u) ++diagLightSlotsOk;
    x4c::safeClose(lf);
  }
  diagRefsOk = 0;
  for (int r = 1; r <= 4; ++r) {
    const std::string rp = "/refsheets/ref" + std::to_string(r) + ".bin";
    HalFile rf;
    if (Storage.openFileForRead("DIAG", rp, rf) && rf && rf.size() == 48000u) ++diagRefsOk;
    x4c::safeClose(rf);
  }
  diagFontsCount = 0;
  HalFile fdir = Storage.open("/Fonts");
  if (!fdir || !fdir.isDirectory()) {
    x4c::safeClose(fdir);
    fdir = Storage.open("/fonts");
  }
  if (fdir && fdir.isDirectory()) {
    for (HalFile entry = fdir.openNextFile(); entry; entry = fdir.openNextFile()) {
      char fbuf[128] = {};
      entry.getName(fbuf, sizeof(fbuf));
      const bool isDir = entry.isDirectory();
      x4c::safeClose(entry);
      if (!isDir && fbuf[0] != '.' && endsWithCi(fbuf, ".xtf")) {
        ++diagFontsCount;
      }
    }
  }
  x4c::safeClose(fdir);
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
  if (!x4c::batteryAllowsWrite()) {
    selfTestResult = "SKIP: Low batt (<10%)";
    return;
  }
  uint8_t probe[12] = {'X', '4', 'C', 'T', 1u, 2u, 3u, 4u, 0u, 0u, 0u, 0u};
  const uint32_t crc = inkcards::crc32Bytes(probe, 8u);
  inkcards::writeU32Le(&probe[8], crc);
  if (!x4c::writeAtomicVerified("DIAG", kSelfTestTmp, nullptr, probe, sizeof(probe), &verifyRawProbeCrc, true)) {
    selfTestResult = "FAIL: SD write/CRC error";
    return;
  }
  std::vector<uint8_t> back;
  const bool ok = x4c::readFileAll("DIAG", kSelfTestTmp, back, 64u) && back.size() == sizeof(probe) &&
                  inkcards::crc32Bytes(back.data(), 8u) == inkcards::readU32Le(&back[8]);
  Storage.remove(kSelfTestTmp);
  if (ok) refreshDiagnosticsAssets(true);
  selfTestResult = ok ? "PASS: SD CRC32 round-trip OK" : "FAIL: CRC32 mismatch";
}

void GamesActivity::show(Screen s) {
  screen = s;
  if (s == Screen::Journal) {
    refreshJournalSnapshot();
  } else if (s == Screen::SleepGallery) {
    sleepPreviewIdx = std::max(0, std::min(SleepActivity::artCount() - 1, sleepMgrSel));
  } else if (s == Screen::Diagnostics && !diagAssetsLoaded) {
    refreshDiagnosticsAssets(false);
  }
  requestUpdate();
}

void GamesActivity::returnFromSubScreen() {
  if (directSubScreen) {
    if (screen == Screen::ReadShelf) {
      activityManager.goHome(HomeMenuItem::FILE_BROWSER);
    } else {
      activityManager.popActivity();
    }
  } else {
    show(Screen::Journal);
  }
}

void GamesActivity::onEnter() {
  Activity::onEnter();
  movesSinceFullRefresh = 0;
  forceFullRefreshNext = false;
  (void)x4c::loadSystemPrefs(prefs);
  SleepActivity::setSleepMask(prefs.sleepArtMask);
  SleepActivity::setPinnedArt(prefs.pinnedSleepSlot);
  SleepActivity::setSleepPolarityMode(prefs.sleepPolarityMode);
  sleepPreviewIdx = static_cast<int>(SleepActivity::currentArtIndex());
  sleepMgrSel = sleepPreviewIdx;

  directSubScreen = (launchMode != LaunchMode::Journal);
  switch (launchMode) {
    case LaunchMode::ReadShelf:
      loadReadShelf();
      show(Screen::ReadShelf);
      return;
    case LaunchMode::MorningEdition:
      morningSel = 0;
      loadMorningEditions();
      show(Screen::MorningEdition);
      return;
    case LaunchMode::SleepManager:
      show(Screen::SleepManager);
      return;
    case LaunchMode::Diagnostics:
      refreshDiagnosticsAssets(false);
      show(Screen::Diagnostics);
      return;
    case LaunchMode::Journal:
    default:
      journalSel = 0;
      show(Screen::Journal);
      return;
  }
}

void GamesActivity::onExit() { Activity::onExit(); }

void GamesActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::PageBack)) {
    switch (screen) {
      case Screen::Journal:
        activityManager.goHome(HomeMenuItem::JOURNAL);
        return;
      case Screen::ReadShelf:
        if (!shelfVisible.empty()) {
          const int n = static_cast<int>(shelfVisible.size());
          shelfSel = (shelfSel + n - 1) % n;
          s_lastShelfSel = shelfSel;
          resolveShelfCovers();
          requestUpdate();
        }
        return;
      case Screen::RatingsLog:
        if (!ratingsLog.empty()) {
          const int n = static_cast<int>(ratingsLog.size());
          ratingsSel = (ratingsSel + n - 1) % n;
          requestUpdate();
        }
        return;
      case Screen::FieldNotesView:
        if (fieldNoteOpen) {
          fieldNoteOpen = false;
          requestUpdate();
        } else if (!fieldNotes.empty()) {
          const int n = static_cast<int>(fieldNotes.size());
          fieldNoteSel = (fieldNoteSel + n - 1) % n;
          requestUpdate();
        }
        return;
      case Screen::SleepGallery:
        return show(Screen::SleepManager);
      case Screen::MorningEdition:
      case Screen::SleepManager:
      case Screen::Diagnostics:
        return returnFromSubScreen();
      case Screen::HighlightsView:
        return show(Screen::Journal);
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::PageForward)) {
    switch (screen) {
      case Screen::ReadShelf:
        if (!shelfVisible.empty()) {
          const int n = static_cast<int>(shelfVisible.size());
          shelfSel = (shelfSel + 1) % n;
          s_lastShelfSel = shelfSel;
          resolveShelfCovers();
          requestUpdate();
        }
        return;
      case Screen::RatingsLog:
        if (!ratingsLog.empty()) {
          const int n = static_cast<int>(ratingsLog.size());
          ratingsSel = (ratingsSel + 1) % n;
          requestUpdate();
        }
        return;
      case Screen::FieldNotesView:
        if (!fieldNoteOpen && !fieldNotes.empty()) {
          const int n = static_cast<int>(fieldNotes.size());
          fieldNoteSel = (fieldNoteSel + 1) % n;
          requestUpdate();
        }
        return;
      case Screen::SleepManager:
        sleepPreviewIdx = sleepMgrSel;
        forceFullRefreshNext = true;
        return show(Screen::SleepGallery);
      case Screen::Diagnostics:
        prefs.refreshCadenceIdx = static_cast<uint8_t>((prefs.refreshCadenceIdx + 1u) % 4u);
        savePrefs();
        return requestUpdate();
      default:
        break;
    }
  }

  const int slot = releasedSlotFor(mappedInput);
  if (slot < 0) return;

  switch (screen) {
    case Screen::Journal:
      if (slot == 0) {
        activityManager.goHome(HomeMenuItem::JOURNAL);
        return;
      }
      if (slot == 1) {
        if (journalSel == 0) {
          loadHighlights();
          return show(Screen::HighlightsView);
        }
        if (journalSel == 1) {
          loadFieldNotes();
          return show(Screen::FieldNotesView);
        }
        loadRatingsLog();
        return show(Screen::RatingsLog);
      }
      journalSel = (journalSel + (slot == 2 ? 2 : 1)) % 3;
      return requestUpdate();

    case Screen::ReadShelf:
      if (slot == 0) return returnFromSubScreen();
      if (slot == 2) {
        shelfFilterMode = static_cast<uint8_t>((shelfFilterMode + 1u) % 3u);
        rebuildShelfView();
        return requestUpdate();
      }
      if (slot == 3) {
        (void)activityManager.goToLibrary();
        return;
      }
      if (shelfVisible.empty()) return;
      s_lastShelfSel = shelfSel;
      activityManager.goToReader(shelfVisible[static_cast<size_t>(shelfSel)].path);
      return;

    case Screen::MorningEdition:
      if (slot == 0) return returnFromSubScreen();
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
        refreshMorningHeadlines();
      }
      return requestUpdate();

    case Screen::HighlightsView: {
      constexpr size_t kStep = 420u;
      if (slot == 0 || slot == 1) return show(Screen::Journal);
      const size_t prev = highlightsOffset;
      if (slot == 2) {
        highlightsOffset = highlightsOffset >= kStep ? (highlightsOffset - kStep) : 0u;
        while (highlightsOffset > 0u &&
               inkcards::isUtf8Continuation(static_cast<unsigned char>(highlightsContent[highlightsOffset]))) {
          --highlightsOffset;
        }
      } else if (highlightsOffset + kStep < highlightsContent.size()) {
        highlightsOffset += kStep;
        while (highlightsOffset < highlightsContent.size() &&
               inkcards::isUtf8Continuation(static_cast<unsigned char>(highlightsContent[highlightsOffset]))) {
          ++highlightsOffset;
        }
      }
      if (highlightsOffset == prev) return;
      return requestUpdate();
    }

    case Screen::FieldNotesView: {
      constexpr size_t kStep = 420u;
      if (fieldNoteOpen) {
        if (slot == 0 || slot == 1) {
          fieldNoteOpen = false;
          return requestUpdate();
        }
        const size_t prev = fieldNoteOffset;
        if (slot == 2) {
          fieldNoteOffset = fieldNoteOffset >= kStep ? (fieldNoteOffset - kStep) : 0u;
          while (fieldNoteOffset > 0u &&
                 inkcards::isUtf8Continuation(static_cast<unsigned char>(fieldNoteContent[fieldNoteOffset]))) {
            --fieldNoteOffset;
          }
        } else if (fieldNoteOffset + kStep < fieldNoteContent.size()) {
          fieldNoteOffset += kStep;
          while (fieldNoteOffset < fieldNoteContent.size() &&
                 inkcards::isUtf8Continuation(static_cast<unsigned char>(fieldNoteContent[fieldNoteOffset]))) {
            ++fieldNoteOffset;
          }
        }
        if (fieldNoteOffset == prev) return;
        return requestUpdate();
      }
      if (slot == 0) return show(Screen::Journal);
      if (fieldNotes.empty()) return;
      if (slot == 1) {
        openSelectedFieldNote();
        return requestUpdate();
      }
      const int n = static_cast<int>(fieldNotes.size());
      fieldNoteSel = (fieldNoteSel + (slot == 2 ? n - 1 : 1)) % n;
      return requestUpdate();
    }

    case Screen::RatingsLog:
      if (slot == 0) return show(Screen::Journal);
      if (ratingsLog.empty()) return;
      if (slot == 1) {
        const auto& le = ratingsLog[static_cast<size_t>(ratingsSel)];
        if (!le.path.empty()) activityManager.goToReader(le.path);
        return;
      }
      {
        const int n = static_cast<int>(ratingsLog.size());
        ratingsSel = (ratingsSel + (slot == 2 ? n - 1 : 1)) % n;
      }
      return requestUpdate();

    case Screen::SleepManager: {
      const int artN = SleepActivity::artCount();
      if (slot == 0) return returnFromSubScreen();
      if (slot == 1) {
        const uint16_t bit = static_cast<uint16_t>(1u << static_cast<unsigned>(sleepMgrSel));
        const uint16_t nextMask = static_cast<uint16_t>(prefs.sleepArtMask ^ bit);
        const uint16_t finalMask = (nextMask & inkcards::kSleepArtFullMask) == 0u
                                       ? bit
                                       : static_cast<uint16_t>(nextMask & inkcards::kSleepArtFullMask);
        if (finalMask == prefs.sleepArtMask) return;
        prefs.sleepArtMask = finalMask;
        SleepActivity::setSleepMask(prefs.sleepArtMask);
        savePrefs();
      } else if (slot == 2) {
        if (prefs.sleepPolarityMode == inkcards::kSleepModePin &&
            prefs.pinnedSleepSlot == static_cast<uint8_t>(sleepMgrSel)) {
          prefs.sleepPolarityMode = inkcards::kSleepModeCycle;
          prefs.pinnedSleepSlot = inkcards::kSleepSlotUnpinned;
        } else {
          prefs.sleepPolarityMode = inkcards::kSleepModePin;
          prefs.pinnedSleepSlot = static_cast<uint8_t>(sleepMgrSel);
        }
        SleepActivity::setSleepPolarityMode(prefs.sleepPolarityMode);
        SleepActivity::setPinnedArt(prefs.pinnedSleepSlot);
        savePrefs();
      } else {
        sleepMgrSel = (sleepMgrSel + 1) % artN;
      }
      return requestUpdate();
    }

    case Screen::SleepGallery: {
      const int artN = SleepActivity::artCount();
      if (slot == 0) return show(Screen::SleepManager);
      if (slot == 1) {
        SleepActivity::setArtIndex(static_cast<uint8_t>(sleepPreviewIdx));
        prefs.sleepPolarityMode = inkcards::kSleepModePin;
        prefs.pinnedSleepSlot = static_cast<uint8_t>(sleepPreviewIdx);
        SleepActivity::setSleepPolarityMode(prefs.sleepPolarityMode);
        SleepActivity::setPinnedArt(prefs.pinnedSleepSlot);
        savePrefs();
        return show(Screen::SleepManager);
      }
      sleepPreviewIdx = (sleepPreviewIdx + (slot == 2 ? artN - 1 : 1)) % artN;
      forceFullRefreshNext = true;
      return requestUpdate();
    }

    case Screen::Diagnostics:
      if (slot == 0) return returnFromSubScreen();
      if (slot == 1) {
        runSelfTest();
      } else if (slot == 2) {
        prefs.themeId = (prefs.themeId == 1u) ? 0u : 1u;
        savePrefs();
        forceFullRefreshNext = true;
      } else {
        forceFullRefreshNext = true;
      }
      return requestUpdate();
  }
}

void GamesActivity::render(RenderLock&&) {
  const auto p = x4c::makePalette(prefs.themeId);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const int footerH = (screen == Screen::ReadShelf) ? 52 : UITheme::getInstance().getMetrics().buttonHintsHeight;
  const int pad = x4c::kEdgeMargin;
  const int innerW = screenW - 2 * pad;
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
    renderer.fillRect(0, 0, gw, 36, p.bg);
    renderer.fillRect(0, 35, gw, 1, p.ink);
    renderer.drawCenteredText(SMALL_FONT_ID, 10, tag.c_str(), p.ink, EpdFontFamily::BOLD);
    const char* galFoot[4] = {"Back", "Pin", "Prev", "Next"};
    x4c::drawFooterBar(renderer, gw, gh, footerH, galFoot, p, SMALL_FONT_ID);
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    ++fullRefreshes;
    renderer.setOrientation(prevOrientation);
    return;
  }

  display.setInverted(false);
  renderer.clearScreen(p.bgByte);
  int y = x4c::kHeaderH + 16;

  switch (screen) {
    case Screen::Journal: {
      const uint16_t hbPct = powerManager.getBatteryPercentage();
      const bool showBattPct =
          SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS;
      const std::string hbStr = showBattPct ? (std::to_string(hbPct > 100u ? 100u : hbPct) + "%") : "";
      x4c::drawStatusBar(renderer, screenW, "JOURNAL", "// LOG", nullptr,
                         hbStr.empty() ? nullptr : hbStr.c_str(), true, hbPct, p, UI_10_FONT_ID, SMALL_FONT_ID);
      const std::string hlBadge = std::to_string(snapHighlightCount);
      const std::string noteBadge = std::to_string(snapNoteCount);
      const std::string logBadge = std::to_string(snapRatedCount) + "*/" + std::to_string(snapBooksFin);
      const char* const kLabels[3] = {"Highlights (/sync)", "Field Notes (/notes)", "Ratings & Finished"};
      const char* const kBadges[3] = {hlBadge.c_str(), noteBadge.c_str(), logBadge.c_str()};
      const int rowH = 56;
      for (int i = 0; i < 3; ++i) {
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, kLabels[i], kBadges[i], i == journalSel, p,
                          UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }
      y += 24;
      x4c::drawCardFrame(renderer, pad, y, innerW, 112, p, false);
      x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 16, y + 14, "JOURNAL SUMMARY", p.ink, p.bg, 7, 2);
      const std::string sLine = "Highlights: " + std::to_string(snapHighlightCount) +
                                "   Notes: " + std::to_string(snapNoteCount);
      const std::string rLine = "Rated: " + std::to_string(snapRatedCount) +
                                "   Finished: " + std::to_string(snapBooksFin);
      renderer.drawText(UI_10_FONT_ID, pad + 16, y + 48, sLine.c_str(), p.ink, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, pad + 16, y + 80, rLine.c_str(), p.ink);
      set("Home", "Open", "Up", "Down");
      break;
    }

    case Screen::FieldNotesView: {
      if (fieldNoteOpen && fieldNoteSel >= 0 && fieldNoteSel < static_cast<int>(fieldNotes.size())) {
        const auto& note = fieldNotes[static_cast<size_t>(fieldNoteSel)];
        x4c::drawStatusBar(renderer, screenW, "NOTES", note.name.c_str(), nullptr, nullptr, false, 0u, p,
                           UI_10_FONT_ID, SMALL_FONT_ID);
        const int lh = renderer.getLineHeight(UI_10_FONT_ID);
        const std::string slice = fieldNoteOffset < fieldNoteContent.size()
                                      ? inkcards::utf8Truncate(fieldNoteContent.substr(fieldNoteOffset), 900u)
                                      : "";
        const auto lines = renderer.wrappedText(UI_10_FONT_ID, slice.c_str(), innerW, 24);
        for (const auto& ln : lines) {
          if (y + lh > screenH - footerH - 12) break;
          renderer.drawText(UI_10_FONT_ID, pad, y, ln.c_str(), p.ink);
          y += lh;
        }
        set("Back", "List", "Prev", "Next");
        break;
      }
      x4c::drawStatusBar(renderer, screenW, "JOURNAL", "// NOTES", nullptr, nullptr, false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      if (fieldNotes.empty()) {
        x4c::drawCardFrame(renderer, pad, y + 12, innerW, 110, p, false);
        renderer.drawCenteredText(UI_10_FONT_ID, y + 40, "No field notes yet", p.ink, EpdFontFamily::BOLD);
        renderer.drawCenteredText(SMALL_FONT_ID, y + 72, "Add .md or .txt files to /notes/", p.ink);
        set("Back", "", "", "");
        break;
      }
      const int rowH = 52;
      const int first = (fieldNoteSel / 10) * 10;
      for (int i = first; i < static_cast<int>(fieldNotes.size()) && i < first + 10; ++i) {
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, fieldNotes[static_cast<size_t>(i)].name.c_str(),
                          nullptr, i == fieldNoteSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }
      set("Back", "Open", "Up", "Down");
      break;
    }

    case Screen::RatingsLog: {
      std::string countTag = std::to_string(ratingsLog.size());
      x4c::drawStatusBar(renderer, screenW, "JOURNAL", "// LOG", countTag.c_str(), nullptr, false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      if (ratingsLog.empty()) {
        x4c::drawCardFrame(renderer, pad, y + 12, innerW, 110, p, false);
        renderer.drawCenteredText(UI_10_FONT_ID, y + 40, "No rated or finished books", p.ink, EpdFontFamily::BOLD);
        renderer.drawCenteredText(SMALL_FONT_ID, y + 72, "Hold a book in 01 BOOKS to rate or finish.", p.ink);
        set("Back", "", "", "");
        break;
      }
      const int rowH = 54;
      const int first = (ratingsSel / 10) * 10;
      for (int i = first; i < static_cast<int>(ratingsLog.size()) && i < first + 10; ++i) {
        const auto& le = ratingsLog[static_cast<size_t>(i)];
        std::string badge;
        if (le.rating >= 1u && le.rating <= 5u) badge += std::to_string(le.rating) + "* ";
        if (le.omniTotal >= 2u) {
          badge += std::to_string(le.omniDone) + "/" + std::to_string(le.omniTotal) + " ";
        } else if (le.finished) {
          badge += "DONE ";
        }
        badge += (le.minutes == 0u ? std::string("<1m") : inkcards::ReadingStats::formatDuration(le.minutes));
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, le.title.c_str(), badge.c_str(),
                          i == ratingsSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }
      const bool canOpen = !ratingsLog[static_cast<size_t>(ratingsSel)].path.empty();
      set("Back", canOpen ? "Open" : "", "Up", "Down");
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
        break;
      }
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

      const auto& selEd = morningEditions[static_cast<size_t>(morningSel)];
      const int cardX = std::max(pad, 36);
      const int cardY = std::max(y + 12, 230);
      const int cardW = screenW - 2 * cardX;
      const int cardH = std::max(180, screenH - footerH - cardY - 26);
      renderer.fillRect(cardX + 4, cardY + 4, cardW, cardH, p.ink);
      renderer.fillRect(cardX, cardY, cardW, cardH, p.bg);
      renderer.drawRect(cardX, cardY, cardW, cardH, 2, p.ink);
      renderer.fillRect(cardX + 14, cardY + 18, cardW - 28, 2, p.ink);
      renderer.fillRect(cardX + 14, cardY + 23, cardW - 28, 1, p.ink);
      renderer.drawCenteredText(UI_12_FONT_ID, cardY + 34, "THE MORNING EDITION", p.ink, EpdFontFamily::BOLD);
      const std::string subLine = selEd.label + "  |  DAILY BRIEFING";
      renderer.drawCenteredText(SMALL_FONT_ID, cardY + 68, subLine.c_str(), p.ink, EpdFontFamily::REGULAR);
      renderer.fillRect(cardX + 14, cardY + 92, cardW - 28, 2, p.ink);

      const int hCount = static_cast<int>(cachedHeadlines.size());
      if (hCount > 0) {
        const int hBottomLimit = cardY + cardH - 54;
        const int hAreaH = std::max(0, hBottomLimit - (cardY + 106));
        const int hLh = renderer.getLineHeight(SMALL_FONT_ID);
        const int slotGap = std::max(6, (hAreaH - hCount * (hLh * 2)) / (hCount + 1));
        int hy = cardY + 106 + slotGap / 2;
        for (int hi = 0; hi < hCount; ++hi) {
          if (hy + hLh > hBottomLimit) break;
          const auto hLines =
              renderer.wrappedText(SMALL_FONT_ID, cachedHeadlines[static_cast<size_t>(hi)].c_str(), cardW - 44, 2);
          for (const auto& hln : hLines) {
            if (hy + hLh > hBottomLimit) break;
            renderer.drawText(SMALL_FONT_ID, cardX + 22, hy, hln.c_str(), p.ink,
                              hi == 0 ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
            hy += hLh;
          }
          if (hi + 1 < hCount) {
            hy += slotGap / 2;
            if (hy + 2 < hBottomLimit) renderer.fillRect(cardX + 22, hy, cardW - 44, 1, p.ink);
            hy += slotGap - slotGap / 2;
          }
        }
      } else {
        const int colGap = 20;
        const int colW = (cardW - 48 - colGap) / 2;
        const int col1X = cardX + 24;
        const int col2X = col1X + colW + colGap;
        const int ruleH = std::max(40, cardH - 224);
        renderer.fillRect(col1X, cardY + 114, cardW - 48, 18, p.ink);
        renderer.fillRect(col1X, cardY + 140, (cardW - 48) * 3 / 4, 8, p.ink);
        renderer.fillRect(col1X + colW + colGap / 2, cardY + 168, 1, ruleH, p.ink);
        for (int lineIdx = 0; lineIdx < 16; ++lineIdx) {
          const int ly = cardY + 174 + lineIdx * 15;
          if (ly >= cardY + cardH - 54) break;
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
      break;
    }

    case Screen::SleepManager: {
      const int artN = SleepActivity::artCount();
      x4c::drawStatusBar(renderer, screenW, "SLEEP", "// PLATES",
                         prefs.sleepPolarityMode == inkcards::kSleepModePin ? "PIN" : "CYCLE", nullptr, false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      const int rowH = 52;
      const int smFirst = std::max(0, std::min(sleepMgrSel - 4, std::max(0, artN - 9)));
      for (int i = smFirst; i < artN && i < smFirst + 9; ++i) {
        const bool enabled = (prefs.sleepArtMask & (1u << static_cast<unsigned>(i))) != 0u;
        const bool pinned = (prefs.sleepPolarityMode == inkcards::kSleepModePin &&
                             prefs.pinnedSleepSlot == static_cast<uint8_t>(i));
        const char* tag = pinned ? "PIN" : (enabled ? "ON" : "OFF");
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, SleepActivity::artName(static_cast<uint8_t>(i)), tag,
                          i == sleepMgrSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }
      y += 14;
      renderer.drawText(SMALL_FONT_ID, pad, y, "Custom BMPs override defaults. PgFwd: Preview.", p.ink);
      set("Back", "Toggle", "Pin", "Next");
      break;
    }

    case Screen::Diagnostics: {
      x4c::drawStatusBar(renderer, screenW, "SYSTEM", "// DIAG", x4c::kVersionUpper, themeLabel(prefs.themeId), false,
                         0u, p, UI_10_FONT_ID, SMALL_FONT_ID);
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 1, "Active Theme", themeLabel(prefs.themeId), false, p,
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

      x4c::drawCardFrame(renderer, pad, y, innerW, 114, p, false);
      x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 14, y + 12, "SD ASSET HEALTH", p.ink, p.bg, 7, 2);
      const std::string slotLine = "Slots: " + std::to_string(diagSlotsOk) + "/12  Leaf: " +
                                   std::to_string(diagLightSlotsOk) + "/2  Ref: " + std::to_string(diagRefsOk) + "/4";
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
      const uint16_t rawCad = inkcards::SystemPrefs::cadenceTurns(prefs.refreshCadenceIdx);
      const std::string cadLbl = rawCad == 0u ? "OFF" : std::to_string(rawCad);
      const std::string fwLine = freeStr + "  Fnt:" + std::to_string(diagFontsCount) + "/4  Cad:" + cadLbl +
                                 "  d" + std::to_string(bDelta) + "%  " + x4c::kVersionStr + "/T" +
                                 std::to_string(prefs.themeId);
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 66, fwLine.c_str(), p.ink);
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 90, selfTestResult.c_str(), p.ink);
      set("Back", "Test SD", "Theme", "Scrub");
      break;
    }

    case Screen::HighlightsView: {
      x4c::drawStatusBar(renderer, screenW, "HIGHLIGHTS", "// .MD", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int lh = renderer.getLineHeight(UI_10_FONT_ID);
      const std::string slice = highlightsOffset < highlightsContent.size()
                                    ? inkcards::utf8Truncate(highlightsContent.substr(highlightsOffset), 900u)
                                    : "";
      const auto lines = renderer.wrappedText(UI_10_FONT_ID, slice.c_str(), innerW, 24);
      for (const auto& ln : lines) {
        if (y + lh > screenH - footerH - 12) break;
        renderer.drawText(UI_10_FONT_ID, pad, y, ln.c_str(), p.ink);
        y += lh;
      }
      set("Back", "Back", "Prev", "Next");
      break;
    }

    case Screen::ReadShelf: {
      const char* fTag = shelfFilterMode == 1u ? "// READING" : (shelfFilterMode == 2u ? "// READ" : "// SHELF");
      const char* fWord = shelfFilterMode == 1u ? "READING" : (shelfFilterMode == 2u ? "READ" : "SHELF");
      std::string countBadge;
      if (!shelfVisible.empty()) {
        countBadge = std::to_string(shelfSel + 1) + "/" + std::to_string(shelfVisible.size());
      }
      x4c::drawStatusBar(renderer, screenW, "BOOKS", fTag, countBadge.empty() ? nullptr : countBadge.c_str(), nullptr,
                         true, powerManager.getBatteryPercentage(), p, UI_10_FONT_ID, SMALL_FONT_ID);
      if (shelfVisible.empty()) {
        const std::string emptyTitle = std::string("No books in ") + fWord;
        x4c::drawCardFrame(renderer, pad, std::max(80, screenH / 3 - 40), innerW, 112, p, false);
        renderer.drawCenteredText(UI_10_FONT_ID, std::max(112, screenH / 3 - 8), emptyTitle.c_str(), p.ink,
                                  EpdFontFamily::BOLD);
        renderer.drawCenteredText(SMALL_FONT_ID, std::max(148, screenH / 3 + 28), "Press Filter or Index", p.ink);
        set("Back", "", "Filter", "Index");
        break;
      }
      if (shelfListView) {
        const int first = (shelfSel / 9) * 9;
        const int rowH = 54;
        bool drewDivider = false;
        for (size_t i = static_cast<size_t>(first); i < shelfVisible.size() && i < static_cast<size_t>(first + 9);
             ++i) {
          const auto& it = shelfVisible[i];
          const bool done = it.progress >= 99;
          if (!drewDivider && shelfFilterMode == 0u && i > static_cast<size_t>(first) && done &&
              shelfVisible[i - 1u].progress < 99) {
            renderer.fillRect(pad, y, innerW, 2, p.ink);
            y += 6;
            drewDivider = true;
          }
          const std::string tag = (done ? "* " : "") + std::to_string(it.progress) + "%";
          x4c::drawIndexRow(renderer, pad, y, innerW, rowH, static_cast<int>(i) + 1, it.title.c_str(), tag.c_str(),
                            static_cast<int>(i) == shelfSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
          y += rowH;
        }
        set("Back", "Open", "Filter", "Shelf");
        break;
      }

      // v12.16 45-degree oblique mitered 3D carousel + living woodcut bookshelf
      const int totalBooks = static_cast<int>(shelfVisible.size());
      const auto& cur = shelfVisible[static_cast<size_t>(shelfSel)];
      const bool curDone = cur.progress >= 99;

      auto drawBookIn3dFrame = [&](const ShelfItem& bkItem, int bx, int by, int bw, int bh, bool isHero) {
        const std::string& bmpPath = bkItem.resolvedCoverPath;
        if (bmpPath.empty()) {
          const std::string bdg = bkItem.progress >= 99
                                      ? std::string("DONE")
                                      : (bkItem.progress == 0 ? std::string("NEW")
                                                              : (std::to_string(bkItem.progress) + "%"));
          x4c::drawHardcoverBook(renderer, bx, by, bw, bh, bkItem.title.c_str(),
                                 bkItem.author.empty() ? nullptr : bkItem.author.c_str(), bdg.c_str(),
                                 bkItem.bookHash, p, UI_10_FONT_ID, SMALL_FONT_ID, !isHero, bkItem.progress);
          return;
        }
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
            if (fit > 1.0f) fit = 1.0f;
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

            for (int d = 1; d <= depth; ++d) {
              const int colTop = fy - d;
              const int colBot = fy + frameH - 1 - d;
              const bool isBackBoard = (d >= depth - 1);
              renderer.fillRect(frontR + d, colTop, 1, colBot - colTop + 1, isBackBoard ? p.ink : p.bg);
              renderer.drawPixel(frontR + d, colTop, p.ink);
              renderer.drawPixel(frontR + d, colBot, p.ink);
            }
            for (int d = 1; d <= depth; ++d) {
              const int xL = fx + d;
              const int xR = frontR + d;
              const bool isBackBoard = (d >= depth - 1);
              renderer.fillRect(xL, fy - d, xR - xL + 1, 1, isBackBoard ? p.ink : p.bg);
              renderer.drawPixel(xL, fy - d, p.ink);
              renderer.drawPixel(xR, fy - d, p.ink);
            }
            for (int pg = 3; pg < depth - 1; pg += 3) {
              const int py = fy - pg;
              const int pxCorner = frontR + pg;
              const int topLeft = fx + spineW + pg;
              if (pxCorner >= topLeft) renderer.fillRect(topLeft, py, pxCorner - topLeft + 1, 1, p.ink);
              const int yEnd = fy + frameH - 2 - pg;
              if (yEnd >= py) renderer.fillRect(pxCorner, py, 1, yEnd - py + 1, p.ink);
            }
            for (int d = 1; d <= depth; ++d) {
              const int xL = fx + d;
              if (d < depth - 1) {
                renderer.fillRect(xL, fy - d, spineW, 1, p.bg);
                if (isHero && (d == 1 || d == 2)) renderer.drawPixel(xL + 2, fy - d, p.ink);
                renderer.drawPixel(xL, fy - d, p.ink);
                renderer.drawPixel(xL + spineW, fy - d, p.ink);
              } else {
                renderer.fillRect(xL, fy - d, spineW, 1, p.ink);
              }
            }

            renderer.fillRect(fx, fy, frameW, frameH, p.bg);
            const auto prevClip = renderer.getClipRect();
            const int cL = std::max(covX, prevClip[0]);
            const int cT = std::max(covY, prevClip[1]);
            const int cW = std::max(0, std::min(covX + dW, prevClip[0] + prevClip[2]) - cL);
            const int cH = std::max(0, std::min(covY + dH, prevClip[1] + prevClip[3]) - cT);
            renderer.setClipRect(cL, cT, cW, cH);
            // Physical white canvas under cover bitmap so non-Night cover art never double-inverts.
            renderer.fillRect(covX, covY, dW, dH, false);
            drewBmp = renderer.drawBitmap(bmp, covX, covY, dW, dH, cropX, cropY);
            renderer.setClipRect(prevClip[0], prevClip[1], prevClip[2], prevClip[3]);
            if (drewBmp) {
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
              renderer.drawRect(fx, fy, frameW, frameH, 2, p.ink);
              renderer.fillRect(covX - 1, fy + 2, 1, frameH - 4, p.ink);

              if (isHero) {
                renderer.fillRect(fx + 3, fy + frameH, frameW - 1, 3, p.ink);
                for (int d = 1; d <= depth; ++d) {
                  renderer.fillRect(frontR + d, fy + frameH - d, 1, 2, p.ink);
                }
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
        x4c::safeClose(cf);
        if (!drewBmp) {
          const std::string bdg = bkItem.progress >= 99
                                      ? std::string("DONE")
                                      : (bkItem.progress == 0 ? std::string("NEW")
                                                              : (std::to_string(bkItem.progress) + "%"));
          x4c::drawHardcoverBook(renderer, bx, by, bw, bh, bkItem.title.c_str(),
                                 bkItem.author.empty() ? nullptr : bkItem.author.c_str(), bdg.c_str(),
                                 bkItem.bookHash, p, UI_10_FONT_ID, SMALL_FONT_ID, !isHero, bkItem.progress);
        }
      };

      const int heroW = 228;
      const int heroH = 332;
      const int heroX = (screenW - heroW) / 2;
      const int heroY = 56;
      if (totalBooks > 1) {
        const auto savedClip = renderer.getClipRect();
        const int peekW = std::max(40, heroX - 14);
        const auto& prevBk = shelfVisible[static_cast<size_t>((shelfSel + totalBooks - 1) % totalBooks)];
        renderer.setClipRect(0, 74, peekW, 304);
        drawBookIn3dFrame(prevBk, heroX - 230, 86, 212, 278, false);
        renderer.setClipRect(savedClip[0], savedClip[1], savedClip[2], savedClip[3]);
        const auto& nextBk = shelfVisible[static_cast<size_t>((shelfSel + 1) % totalBooks)];
        renderer.setClipRect(screenW - peekW, 74, peekW, 304);
        drawBookIn3dFrame(nextBk, heroX + heroW + 18, 86, 212, 278, false);
        renderer.setClipRect(savedClip[0], savedClip[1], savedClip[2], savedClip[3]);
      }
      drawBookIn3dFrame(cur, heroX, heroY, heroW, heroH, true);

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

      const int pbW = std::min(296, innerW - 32);
      const int pbX = (screenW - pbW) / 2;
      constexpr int kPbY = 492;
      constexpr int kPbH = 8;
      renderer.drawRect(pbX, kPbY, pbW, kPbH, 1, p.ink);
      int fillEndX = pbX;
      if (cur.progress > 0) {
        const int fw = std::max(4, ((pbW - 2) * std::min(100, cur.progress)) / 100);
        renderer.fillRect(pbX + 1, kPbY + 1, fw, kPbH - 2, p.ink);
        fillEndX = pbX + 1 + fw;
      }
      const std::string floatPct = std::to_string(cur.progress) + "%";
      constexpr int kBadgeW = 46;
      constexpr int kBadgeH = 20;
      const int badgeX = std::max(pbX, std::min(pbX + pbW - kBadgeW, fillEndX - kBadgeW / 2));
      const int badgeY = kPbY + kPbH + 5;
      renderer.fillRect(badgeX, badgeY, kBadgeW, kBadgeH, p.ink);
      renderer.drawPixel(badgeX, badgeY, p.bg);
      renderer.drawPixel(badgeX + kBadgeW - 1, badgeY, p.bg);
      renderer.drawPixel(badgeX, badgeY + kBadgeH - 1, p.bg);
      renderer.drawPixel(badgeX + kBadgeW - 1, badgeY + kBadgeH - 1, p.bg);
      const int fpw = renderer.getTextWidth(SMALL_FONT_ID, floatPct.c_str(), EpdFontFamily::BOLD);
      const int fplh = renderer.getLineHeight(SMALL_FONT_ID);
      renderer.drawText(SMALL_FONT_ID, badgeX + (kBadgeW - fpw) / 2, badgeY + (kBadgeH - fplh) / 2,
                        floatPct.c_str(), p.bg, EpdFontFamily::BOLD);

      // Living 3D Woodcut Shelf Plank & Tactile Spines
      const int plankW = std::min(428, screenW - 52);
      const int plankL = (screenW - plankW) / 2;
      const int plankR = plankL + plankW;
      constexpr int kPlankHorizonY = 696;
      constexpr int kPlankSeatY = 704;
      constexpr int kPlankFrontTopY = 708;
      constexpr int kPlankFaceH = 14;
      constexpr int kPlankBottomY = kPlankFrontTopY + kPlankFaceH;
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

      for (int row = 0; row < (kPlankFrontTopY - kPlankHorizonY); ++row) {
        const int inset = ((kPlankFrontTopY - kPlankHorizonY - 1 - row) * 10) / 11;
        renderer.fillRect(plankL + inset, kPlankHorizonY + row, plankW - 2 * inset, 1, p.bg);
      }
      renderer.fillRect(plankL + 10, kPlankHorizonY, plankW - 20, 1, p.ink);
      renderer.drawLine(plankL + 10, kPlankHorizonY, plankL, kPlankFrontTopY, 1, p.ink);
      renderer.drawLine(plankR - 10, kPlankHorizonY, plankR, kPlankFrontTopY, 1, p.ink);
      renderer.fillRect(plankL + 18, kPlankHorizonY + 3, 34, 1, p.ink);
      renderer.fillRect(plankL + 82, kPlankHorizonY + 6, 40, 1, p.ink);
      renderer.fillRect(plankL + 186, kPlankHorizonY + 4, 30, 1, p.ink);
      renderer.fillRect(plankL + 272, kPlankHorizonY + 7, 42, 1, p.ink);
      renderer.fillRect(plankR - 66, kPlankHorizonY + 3, 38, 1, p.ink);

      renderer.fillRect(plankL, kPlankFrontTopY, plankW, kPlankFaceH, p.bg);
      renderer.fillRect(plankL + 6, 711, std::max(20, plankW / 4 - 11), 1, p.ink);
      renderer.fillRect(plankL + plankW / 3 - 20, 711, std::max(20, plankW / 3 - 12), 1, p.ink);
      renderer.fillRect(plankL + (plankW * 2) / 3 - 10, 711, std::max(20, plankW / 3 - 4), 1, p.ink);
      renderer.fillRect(plankL + 16, 714, std::max(20, plankW / 3), 1, p.ink);
      renderer.fillRect(plankL + plankW / 2 - 30, 714, std::max(20, plankW / 4), 1, p.ink);
      renderer.fillRect(plankR - std::max(40, plankW / 4) - 8, 714, std::max(40, plankW / 4), 1, p.ink);
      renderer.fillRect(plankL + 8, 717, std::max(20, plankW / 3 - 16), 1, p.ink);
      renderer.fillRect(plankL + plankW / 3 + 16, 717, std::max(20, plankW / 3), 1, p.ink);
      renderer.fillRect(plankR - std::max(40, plankW / 5) - 10, 717, std::max(40, plankW / 5), 1, p.ink);
      renderer.fillRect(plankL + 34, 719, 92, 1, p.ink);
      renderer.fillRect(plankL + plankW / 2 + 4, 719, 106, 1, p.ink);
      renderer.fillRect(plankR - 78, 719, 64, 1, p.ink);
      renderer.drawRect(plankL + 106, 712, 10, 4, 1, p.ink);
      renderer.fillRect(plankL + 108, 713, 6, 2, p.bg);
      renderer.drawPixel(plankL + 111, 714, p.ink);
      renderer.drawRect(plankR - 130, 713, 12, 5, 1, p.ink);
      renderer.fillRect(plankR - 128, 714, 8, 3, p.bg);
      renderer.drawPixel(plankR - 124, 715, p.ink);
      renderer.drawRect(plankL, kPlankFrontTopY, plankW, kPlankFaceH, 2, p.ink);
      renderer.fillRect(plankL + 4, kPlankBottomY, plankW - 2, 2, p.ink);

      const int corbL = plankL + 22;
      const int corbR = plankR - 22;
      for (int by = 0; by < 20; ++by) {
        const int strutW = std::max(5, 22 - (by * 17) / 19);
        renderer.fillRect(corbL + strutW, kPlankBottomY + by, 3, 1, p.ink);
        renderer.fillRect(corbL, kPlankBottomY + by, strutW, 1, p.ink);
        if (by >= 3 && by < 16 && strutW > 8) {
          renderer.fillRect(corbL + 3, kPlankBottomY + by, strutW - 6, 1, p.bg);
          renderer.fillRect(corbL + 4, kPlankBottomY + by, std::max(1, strutW - 9), 1, p.ink);
        }
        const int rLeft = corbR - strutW;
        renderer.fillRect(corbR, kPlankBottomY + by, 3, 1, p.ink);
        renderer.fillRect(rLeft, kPlankBottomY + by, strutW, 1, p.ink);
        if (by >= 3 && by < 16 && strutW > 8) {
          renderer.fillRect(rLeft + 3, kPlankBottomY + by, strutW - 6, 1, p.bg);
          renderer.fillRect(rLeft + 5, kPlankBottomY + by, std::max(1, strutW - 9), 1, p.ink);
        }
      }
      renderer.fillRect(corbL, kPlankBottomY, 22, 2, p.ink);
      renderer.fillRect(corbR - 22, kPlankBottomY, 22, 2, p.ink);
      renderer.drawLine(corbL + 3, kPlankBottomY + 17, corbL + 19, kPlankBottomY + 3, 1, p.bg);
      renderer.drawLine(corbR - 3, kPlankBottomY + 17, corbR - 19, kPlankBottomY + 3, 1, p.bg);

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
            renderer.fillRect(screenW - 22 + 3 - ar, 640 - ar, 1, ar * 2 + 1, p.ink);
          } else if (ar == 0 || ar == 6 || (ar & 1) == 0) {
            renderer.drawPixel(screenW - 22 + 3 - ar, 640 - ar, p.ink);
            renderer.drawPixel(screenW - 22 + 3 - ar, 640 + ar, p.ink);
          }
        }
      }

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

      auto drawTopCap = [&](int spX, int spY, int spW, int spH, bool showRightFace, bool isActiveBook) {
        constexpr int kDepth = 9;
        const int frontR = spX + spW - 1;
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
        for (int d = 1; d <= kDepth; ++d) {
          const int xL = spX + d;
          const int xR = frontR + d;
          const bool isBack = (d >= kDepth - 1);
          renderer.fillRect(xL, spY - d, xR - xL + 1, 1, isBack ? p.ink : p.bg);
          renderer.drawPixel(xL, spY - d, p.ink);
          renderer.drawPixel(xR, spY - d, p.ink);
        }
        for (int pg = 3; pg < kDepth - 1; pg += 3) {
          const int py = spY - pg;
          const int pxCorner = frontR + pg;
          const int xStart = spX + pg + 2;
          if (pxCorner >= xStart) renderer.fillRect(xStart, py, pxCorner - xStart + 1, 1, p.ink);
          if (showRightFace && !isActiveBook) {
            const int yEnd = spY + spH - 2 - pg;
            if (yEnd >= py) renderer.fillRect(pxCorner, py, 1, yEnd - py + 1, p.ink);
          }
        }
        renderer.fillRect(spX + 1, spY - 1, std::max(1, spW - 2), 1, p.ink);
      };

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

        // Extend active spine cast shadow cleanly down to spBot (not spBot - 5).
        if (isActive) {
          for (int sy = spY - 7; sy <= spBot; ++sy) {
            renderer.fillRect(spX + spW + 9, sy, 2, 1, p.ink);
            if ((sy & 1) == 0) renderer.drawPixel(spX + spW + 11, sy, p.ink);
          }
        } else if (!isRightmost) {
          renderer.fillRect(spX + spW, spY, 2, spH, p.ink);
        }

        drawTopCap(spX, spY, spW, spH, showFullRight, isActive);

        const bool textInk = isActive ? p.bg : p.ink;
        if (isActive) {
          renderer.fillRect(spX, spY, spW, spH, p.ink);
          renderer.drawRect(spX, spY, spW, spH, 2, p.ink);
          renderer.fillRect(spX + 3, spY + 6, spW - 6, 1, p.bg);
          renderer.fillRect(spX + 3, spY + 9, spW - 6, 1, p.bg);
          renderer.fillRect(spX + 3, spBot - 9, spW - 6, 1, p.bg);
          renderer.fillRect(spX + 3, spBot - 7, spW - 6, 1, p.bg);
        } else if (style == 0u) {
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
          renderer.fillRect(spX, spY, spW, spH, p.bg);
          for (int sy = spY + 8; sy < spBot - 8; sy += 2) {
            for (int sx = spX + 2; sx < spX + spW - 2; sx += 2) renderer.drawPixel(sx, sy, p.ink);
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

        // Proven v12.14 drawTextRotated90CW centering anchor math.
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

        char mono[3] = {'B', 'K', '\0'};
        x4c::formatArticleStrippedMonogram(sp.title, mono);
        const int mw = renderer.getTextWidth(SMALL_FONT_ID, mono, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, spX + (spW - mw) / 2, spBot - 39, mono, textInk, EpdFontFamily::BOLD);

        char idxStr[6];
        const int shownNum = std::min(999, lay.bkIdx + 1);
        std::snprintf(idxStr, sizeof(idxStr), "%02d", shownNum);
        const int iw = renderer.getTextWidth(SMALL_FONT_ID, idxStr, EpdFontFamily::REGULAR);
        renderer.drawText(SMALL_FONT_ID, spX + (spW - iw) / 2, spBot - 25, idxStr, textInk, EpdFontFamily::REGULAR);

        if (sp.progress > 0) {
          const int barX = spX + 4;
          const int barW = std::max(6, spW - 8);
          const int barY = spBot - 5;
          renderer.drawRect(barX, barY, barW, 3, 1, textInk);
          const int pfw = std::max(1, ((barW - 2) * std::min(100, sp.progress)) / 100);
          renderer.fillRect(barX + 1, barY + 1, pfw, 1, textInk);
        }

        if (isActive) {
          const int triCx = spX + spW / 2;
          for (int row = 0; row < 8; ++row) {
            renderer.fillRect(triCx - row - 1, kPlankFrontTopY + 3 + row, row * 2 + 3, 1, p.bg);
            renderer.fillRect(triCx - row, kPlankFrontTopY + 3 + row, row * 2 + 1, 1, p.ink);
          }
        }
      };

      for (int sIdx = 0; sIdx < winCount; ++sIdx) {
        const auto& lay = layouts[sIdx];
        if (lay.active) {
          for (int sy = kPlankSeatY - 3; sy <= kPlankSeatY + 2; ++sy) {
            for (int sx = lay.x + 2; sx < lay.x + lay.w; ++sx) {
              if (((sx + sy) & 1) == 0 || sy >= kPlankSeatY) renderer.drawPixel(sx, sy, p.ink);
            }
          }
        } else {
          renderer.fillRect(lay.x + 1, kPlankSeatY, lay.w + 2, 2, p.ink);
        }
      }
      for (int sIdx = winCount - 1; sIdx >= 0; --sIdx) {
        if (!layouts[sIdx].active) drawSpine(layouts[sIdx], sIdx);
      }
      for (int sIdx = 0; sIdx < winCount; ++sIdx) {
        if (layouts[sIdx].active) drawSpine(layouts[sIdx], sIdx);
      }

      set("Back", "Open", "Filter", "Index");
      break;
    }

    case Screen::SleepGallery:
      break;
  }

  x4c::drawFooterBar(renderer, screenW, screenH, footerH, hint, p, SMALL_FONT_ID);
  const int effCad = static_cast<int>(inkcards::SystemPrefs::cadenceTurns(prefs.refreshCadenceIdx));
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
