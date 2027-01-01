#include "InkCardsActivity.h"

#include <Fnv.h>
#include <HalClock.h>
#include <InkCardsSerialization.h>
#include <Arduino.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>
#include <TimeUtil.h>
#include <esp_random.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <HalDisplay.h>
#include <SystemPrefs.h>
#include <Utf8Util.h>
#include "activities/X4cTheme.h"
#include "activities/boot_sleep/SleepActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/X4cStorage.h"

namespace {
constexpr char kRoot[] = "/inkcards";
constexpr char kDecks[] = "/inkcards/decks";
constexpr char kState[] = "/inkcards/state";
constexpr char kConfigPath[] = "/inkcards/config.ini";
constexpr size_t kQuizLength = 20;

uint32_t rtcToday() { return x4c::rtcTodayEpochDay(); }

std::string filenameStem(const std::string& filename) {
  if (filename.size() > 5 && filename.compare(filename.size() - 5, 5, ".deck") == 0) {
    return filename.substr(0, filename.size() - 5);
  }
  return filename;
}

std::string statePath(const std::string& filename) {
  return std::string(kState) + "/" + inkcards::deckIdHex(filename) + ".rev";
}

std::string backupPath(const std::string& filename) { return statePath(filename) + ".bak"; }

std::string trimAscii(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

std::string lowerAscii(std::string s) {
  for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  return s;
}

bool hasSingleHint(const std::string& hint) {
  return !trimAscii(hint).empty() && hint.find('|') == std::string::npos;
}

const char* flipDirectionLabel(int dir) {
  switch (dir) {
    case 1: return "Back->Front";
    case 2: return "Random";
    default: return "Front->Back";
  }
}

uint16_t nextValue(uint16_t cur, const uint16_t* vals, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (vals[i] == cur) return vals[(i + 1) % n];
  }
  return vals[0];
}

class FileWriter final : public inkcards::ByteWriter {
 public:
  HalFile file;
  bool ok = true;
  size_t write(const void* src, size_t n) override {
    if (!file) {
      ok = false;
      return 0u;
    }
    const size_t done = file.write(src, n);
    ok = ok && done == n;
    return done;
  }
};

void shuffle(std::vector<uint32_t>& v) {
  for (size_t i = v.size(); i > 1; --i) std::swap(v[i - 1], v[esp_random() % i]);
}

// Optional hand-written wrong answers: a hint field of the form "a|b|c".
// Trims whitespace, deduplicates case-insensitively, and excludes the answer.
std::vector<std::string> splitHint(const std::string& hint, const std::string& correctAnswer) {
  std::vector<std::string> out;
  std::vector<std::string> seen;
  seen.push_back(lowerAscii(trimAscii(correctAnswer)));
  size_t start = 0;
  while (start <= hint.size() && out.size() < 3u) {
    const size_t end = std::min(hint.find('|', start), hint.size());
    const std::string item = trimAscii(hint.substr(start, end - start));
    const std::string key = lowerAscii(item);
    if (!item.empty() && std::find(seen.begin(), seen.end(), key) == seen.end()) {
      seen.push_back(key);
      out.push_back(item);
    }
    if (end == hint.size()) break;
    start = end + 1;
  }
  return out;
}
}  // namespace

uint32_t InkCardsActivity::effectiveDay() const {
  if (dayOverride != 0) return dayOverride;
  const uint32_t r = rtcToday();
  if (r != 0) return r;
  return config.clocklessDay > 0 ? config.clocklessDay : 1u;
}

void InkCardsActivity::loadConfig() {
  config = Config{};
  std::string text;
  const char* const kCfgPaths[2] = {kConfigPath, "/inkcards/config.ini.bak"};
  for (const char* cp : kCfgPaths) {
    if (!Storage.exists(cp)) continue;
    HalFile f;
    if (!Storage.openFileForRead("INK", cp, f) || !f) {
      x4c::safeClose(f);
      continue;
    }
    const uint32_t sz = f.size();
    LOG_INF("INK", "loadConfig: reading %u bytes from %s", static_cast<unsigned>(sz), cp);
    if (sz > 0u && sz <= 2048u) {
      text.resize(sz);
      const int got = f.read(&text[0], sz);
      if (got > 0) text.resize(static_cast<size_t>(got));
      else text.clear();
    }
    x4c::safeClose(f);
    if (!text.empty()) break;
  }
  if (text.empty()) {
    LOG_INF("INK", "loadConfig: missing");
    return;
  }
  LOG_INF("INK", "loadConfig: closed");

  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    const std::string line = trimAscii(text.substr(start, end - start));
    start = end + 1;
    if (line.empty() || line[0] == '#') continue;
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = trimAscii(line.substr(0, eq));
    const std::string v = trimAscii(line.substr(eq + 1));
    const long n = std::strtol(v.c_str(), nullptr, 10);
    if (k == "dailyNewCap" && n >= 1 && n <= 200) config.dailyNewCap = static_cast<uint16_t>(n);
    else if (k == "fullRefreshEvery" && n >= 1 && n <= 100) config.fullRefreshEvery = static_cast<uint16_t>(n);
    else if (k == "flipDirection" && n >= 0 && n <= 2) config.flipDirection = static_cast<int>(n);
    else if (k == "autoSuspendLeeches") config.autoSuspendLeeches = (n != 0);
    else if (k == "clocklessDay" && n >= 1) config.clocklessDay = static_cast<uint32_t>(n);
  }
}

bool InkCardsActivity::saveConfig() {
  std::string out;
  out += "dailyNewCap=" + std::to_string(config.dailyNewCap) + "\n";
  out += "fullRefreshEvery=" + std::to_string(config.fullRefreshEvery) + "\n";
  out += "flipDirection=" + std::to_string(config.flipDirection) + "\n";
  out += "autoSuspendLeeches=" + std::string(config.autoSuspendLeeches ? "1" : "0") + "\n";
  out += "clocklessDay=" + std::to_string(config.clocklessDay) + "\n";
  return x4c::writeAtomicVerified("INK", kConfigPath, "/inkcards/config.ini.bak",
                                  reinterpret_cast<const uint8_t*>(out.data()), out.size(), nullptr, true);
}

namespace {
bool s_openReadingStatsNext = false;
bool s_openReadingStatsFromHome = false;
int s_lastDeckSel = 0;

bool saveDeckShuffleAndCadence(bool shuffleOn, uint8_t cadenceIdx) {
  inkcards::SystemPrefs prefs;
  if (!x4c::loadSystemPrefs(prefs) &&
      (Storage.exists(x4c::kSystemPrefsPath) || Storage.exists(x4c::kSystemPrefsBak))) {
    return false;
  }
  prefs.deckShuffle = shuffleOn ? 1u : 0u;
  prefs.refreshCadenceIdx = cadenceIdx <= 3u ? cadenceIdx : 0u;
  prefs.sanitize();
  return x4c::saveSystemPrefs(prefs);
}

bool loadReviewStoreWithBak(const std::string& rev, inkcards::ReviewStore& st) {
  const std::string bak = rev + ".bak";
  x4c::HalByteReader rr;
  x4c::HalByteReader br;
  const bool hasP = Storage.exists(rev.c_str()) && Storage.openFileForRead("INK", rev, rr.file) && rr.file;
  const bool hasB = Storage.exists(bak.c_str()) && Storage.openFileForRead("INK", bak, br.file) && br.file;
  bool ok = false;
  if (hasP) {
    bool usedBk = false;
    ok = inkcards::ReviewStore::loadWithBackup(rr, hasB ? &br : nullptr, st, usedBk);
  } else if (hasB) {
    ok = st.load(br);
  }
  x4c::safeClose(rr.file);
  x4c::safeClose(br.file);
  if (!ok) st.reset();
  return ok;
}
}  // namespace

void InkCardsActivity::openReadingStatsNext(bool fromHome) {
  s_openReadingStatsNext = true;
  s_openReadingStatsFromHome = fromHome;
}

void InkCardsActivity::onEnter() {
  LOG_INF("INK", "onEnter start");
  Activity::onEnter();
  flipsSinceFullRefresh = 0;
  dayOverride = 0;
  hasUndo = false;
  lastGradeAutoSuspended = false;
  suppressPageFwdRelease = false;
  suppressStatsConfirmRelease = false;
  statsReviewOpen = false;
  statsReviewYears.clear();
  statsReviewYearIdx = 0;
  statsReviewCache.reset();
  statsBookSort = 0u;
  statsFromHome = false;
  globalStatsLoaded = false;
  (void)x4c::loadStudyLog(studyLog);
  uiThemeId = 1u;
  {
    inkcards::SystemPrefs prefs;
    if (x4c::loadSystemPrefs(prefs)) {
      uiThemeId = prefs.themeId;
      deckShuffle = (prefs.deckShuffle != 0u);
      refreshCadenceIdx = prefs.refreshCadenceIdx;
    }
  }
  LOG_INF("INK", "onEnter mkdir");
  Storage.mkdir(kRoot);
  Storage.mkdir(kDecks);
  Storage.mkdir(kState);
  LOG_INF("INK", "onEnter loadConfig");
  loadConfig();
  config.fullRefreshEvery = inkcards::SystemPrefs::cadenceTurns(refreshCadenceIdx);
  LOG_INF("INK", "onEnter scanDecks");
  scanDecks();
  LOG_INF("INK", "onEnter show count=%u", static_cast<unsigned>(decks.size()));
  if (s_openReadingStatsNext) {
    s_openReadingStatsNext = false;
    statsFromHome = s_openReadingStatsFromHome;
    s_openReadingStatsFromHome = false;
    statsTab = 0u;  // default to WEEK on unified 5-tab STATS
    statsBookSel = 0;
    computeGlobalStats();
    globalStatsLoaded = true;
    show(Screen::Stats);
  } else {
    show(Screen::Decks);
  }
  LOG_INF("INK", "onEnter done");
}

void InkCardsActivity::onExit() {
  LOG_INF("INK", "onExit start");
  hasUndo = false;
  session.reset();
  deck.reset();
  x4c::safeClose(source.file);
  LOG_INF("INK", "onExit done");
  Activity::onExit();
}

void InkCardsActivity::scanDecks() {
  decks.clear();
  const uint32_t day = effectiveDay();
  // Instant-open Deck Index sidecar cache (/inkcards/state/decks_index.bin, magic "DKIX" v2 + CRC32).
  struct DeckIdxRec {
    uint32_t deckHash;
    uint32_t cardCount;
    uint32_t dueCount;
    uint32_t lastReviewDay;
    uint32_t deckSize;
    uint32_t deckMtime;
    uint32_t revSize;
    uint32_t revMtime;
    uint32_t cachedDay;
    char title[48];
  };
  static_assert(sizeof(DeckIdxRec) == 84u, "DeckIdxRec must be 84 bytes");
  constexpr char kDeckIdxPath[] = "/inkcards/state/decks_index.bin";
  constexpr char kDeckIdxBak[] = "/inkcards/state/decks_index.bak";
  constexpr uint8_t kDeckIdxMagic[4] = {'D', 'K', 'I', 'X'};
  constexpr uint32_t kDeckIdxVer = 2u;  // v2 includes dailyNewCap in header [8..9]
  constexpr size_t kDeckIdxHdrSize = 12u;

  std::vector<DeckIdxRec> cached;
  {
    const char* const kPaths[2] = {kDeckIdxPath, kDeckIdxBak};
    for (const char* cp : kPaths) {
      HalFile cf;
      if (!Storage.openFileForRead("INK", cp, cf) || !cf) {
        x4c::safeClose(cf);
        continue;
      }
      const size_t sz = static_cast<size_t>(cf.fileSize());
      if (sz < kDeckIdxHdrSize + 4u || ((sz - (kDeckIdxHdrSize + 4u)) % sizeof(DeckIdxRec)) != 0u) {
        x4c::safeClose(cf);
        continue;
      }
      uint8_t hdr[kDeckIdxHdrSize] = {};
      if (cf.read(hdr, kDeckIdxHdrSize) != static_cast<int>(kDeckIdxHdrSize) ||
          std::memcmp(hdr, kDeckIdxMagic, 4u) != 0) {
        x4c::safeClose(cf);
        continue;
      }
      const uint16_t cnt = static_cast<uint16_t>(hdr[4] | (hdr[5] << 8));
      const uint16_t ver = static_cast<uint16_t>(hdr[6] | (hdr[7] << 8));
      const uint16_t cachedCap = static_cast<uint16_t>(hdr[8] | (hdr[9] << 8));
      if (ver != kDeckIdxVer || cachedCap != config.dailyNewCap ||
          sz != kDeckIdxHdrSize + 4u + static_cast<size_t>(cnt) * sizeof(DeckIdxRec)) {
        x4c::safeClose(cf);
        continue;
      }
      std::vector<uint8_t> buf(sz - 4u);
      std::memcpy(buf.data(), hdr, kDeckIdxHdrSize);
      const size_t body = static_cast<size_t>(cnt) * sizeof(DeckIdxRec);
      if (body > 0u && cf.read(buf.data() + kDeckIdxHdrSize, body) != static_cast<int>(body)) {
        x4c::safeClose(cf);
        continue;
      }
      uint8_t cb[4] = {};
      if (cf.read(cb, 4u) != 4) {
        x4c::safeClose(cf);
        continue;
      }
      x4c::safeClose(cf);
      const uint32_t stored = static_cast<uint32_t>(cb[0]) | (static_cast<uint32_t>(cb[1]) << 8) |
                              (static_cast<uint32_t>(cb[2]) << 16) | (static_cast<uint32_t>(cb[3]) << 24);
      const uint32_t actual = inkcards::crc32Finalize(inkcards::crc32Update(0xFFFFFFFFu, buf.data(), buf.size()));
      if (actual != stored) continue;
      cached.resize(cnt);
      if (body > 0u) std::memcpy(cached.data(), buf.data() + kDeckIdxHdrSize, body);
      break;
    }
  }

  std::vector<DeckIdxRec> nextCache;
  bool cacheDirty = false;
  auto statFile = [&](const std::string& p, uint32_t& outSz, uint32_t& outMt) {
    outSz = 0u;
    outMt = 0u;
    HalFile sf;
    if (Storage.exists(p.c_str()) && Storage.openFileForRead("INK", p, sf) && sf) {
      outSz = static_cast<uint32_t>(sf.fileSize());
      outMt = sf.modificationTime();
    }
    x4c::safeClose(sf);
  };

  auto scanDir = [&](const char* dirPath) {
    LOG_INF("INK", "scanDir open %s", dirPath);
    HalFile dir = Storage.open(dirPath);
    if (!dir || !dir.isDirectory()) {
      LOG_INF("INK", "scanDir skip %s open=%d", dirPath, dir ? 1 : 0);
      x4c::safeClose(dir);
      return;
    }
    for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      char buf[256] = {};
      entry.getName(buf, sizeof(buf));
      const std::string name = buf;
      const bool isDir = entry.isDirectory();
      const uint32_t deckSz = isDir ? 0u : static_cast<uint32_t>(entry.fileSize());
      const uint32_t deckMt = isDir ? 0u : entry.modificationTime();
      x4c::safeClose(entry);
      if (isDir || name.size() <= 5 || name[0] == '.' || name.compare(name.size() - 5, 5, ".deck") != 0) continue;
      const bool duplicate = std::any_of(decks.begin(), decks.end(),
                                         [&](const DeckEntry& existing) { return existing.filename == name; });
      if (duplicate) continue;

      DeckEntry info;
      info.filename = name;
      info.path = std::string(dirPath) + "/" + name;
      info.title = filenameStem(name);

      const uint32_t dh = inkcards::fnv1a32(name);
      const std::string rev = statePath(name);
      uint32_t revSz = 0u;
      uint32_t revMt = 0u;
      statFile(rev, revSz, revMt);

      bool hit = false;
      for (const auto& c : cached) {
        if (c.deckHash == dh && c.deckSize == deckSz && c.deckMtime == deckMt &&
            c.revSize == revSz && c.revMtime == revMt && c.cachedDay == day) {
          info.title = c.title[0] != '\0' ? std::string(c.title) : info.title;
          info.cardCount = c.cardCount;
          info.dueCount = c.dueCount;
          info.lastReviewDay = c.lastReviewDay;
          nextCache.push_back(c);
          hit = true;
          break;
        }
      }
      if (!hit) {
        cacheDirty = true;
        FileReader dr;
        if (Storage.openFileForRead("INK", info.path, dr.file) && dr.file) {
          inkcards::DeckReader reader(dr);
          if (reader.open()) {
            if (!reader.header().name.empty()) info.title = reader.header().name;
            info.cardCount = reader.cardCount();
            if (info.cardCount > 0) {
              inkcards::ReviewStore st;
              (void)loadReviewStoreWithBak(rev, st);
              uint32_t due = 0;
              uint32_t unseen = 0;
              for (uint32_t i = 0; i < info.cardCount; ++i) {
                uint32_t cid = 0;
                if (!reader.readCardId(i, cid)) continue;
                if (st.isSuspended(cid)) continue;
                const auto* sched = st.find(cid);
                if (!sched) {
                  ++unseen;
                } else if (inkcards::isDue(*sched, day)) {
                  ++due;
                }
              }
              const uint16_t introduced = (st.lastReviewDay != 0 && day <= st.lastReviewDay) ? st.newIntroduced : 0;
              const uint32_t budget = config.dailyNewCap > introduced ? (config.dailyNewCap - introduced) : 0;
              info.dueCount = due + std::min(unseen, budget);
              info.lastReviewDay = st.lastReviewDay;
            }
          }
        }
        x4c::safeClose(dr.file);
        DeckIdxRec nr{};
        nr.deckHash = dh;
        nr.cardCount = info.cardCount;
        nr.dueCount = info.dueCount;
        nr.lastReviewDay = info.lastReviewDay;
        nr.deckSize = deckSz;
        nr.deckMtime = deckMt;
        nr.revSize = revSz;
        nr.revMtime = revMt;
        nr.cachedDay = day;
        const std::string tTrunc = inkcards::utf8Truncate(info.title, sizeof(nr.title) - 1u);
        std::memcpy(nr.title, tTrunc.data(), tTrunc.size());
        nr.title[tTrunc.size()] = '\0';
        nextCache.push_back(nr);
      }
      decks.push_back(std::move(info));
    }
    x4c::safeClose(dir);
  };
  scanDir(kDecks);
  scanDir(kRoot);
  if (nextCache.size() != cached.size()) cacheDirty = true;
  if (cacheDirty) {
    const uint16_t cnt = static_cast<uint16_t>(nextCache.size());
    const size_t payloadSize = kDeckIdxHdrSize + static_cast<size_t>(cnt) * sizeof(DeckIdxRec);
    std::vector<uint8_t> outBuf(payloadSize + 4u);
    std::memcpy(outBuf.data(), kDeckIdxMagic, 4u);
    outBuf[4] = static_cast<uint8_t>(cnt & 0xFFu);
    outBuf[5] = static_cast<uint8_t>((cnt >> 8) & 0xFFu);
    outBuf[6] = static_cast<uint8_t>(kDeckIdxVer & 0xFFu);
    outBuf[7] = static_cast<uint8_t>((kDeckIdxVer >> 8) & 0xFFu);
    outBuf[8] = static_cast<uint8_t>(config.dailyNewCap & 0xFFu);
    outBuf[9] = static_cast<uint8_t>((config.dailyNewCap >> 8) & 0xFFu);
    outBuf[10] = 0u;
    outBuf[11] = 0u;
    if (cnt > 0u) {
      std::memcpy(outBuf.data() + kDeckIdxHdrSize, nextCache.data(),
                  static_cast<size_t>(cnt) * sizeof(DeckIdxRec));
    }
    const uint32_t crc = inkcards::crc32Bytes(outBuf.data(), payloadSize);
    inkcards::writeU32Le(outBuf.data() + payloadSize, crc);
    (void)x4c::writeAtomicVerified("INK", kDeckIdxPath, kDeckIdxBak, outBuf.data(), outBuf.size(), nullptr, true);
  }
  sortDecks();
}

void InkCardsActivity::sortDecks() {
  std::sort(decks.begin(), decks.end(), [this](const DeckEntry& a, const DeckEntry& b) {
    if (deckSortMode == 1u && a.lastReviewDay != b.lastReviewDay) return a.lastReviewDay > b.lastReviewDay;
    return a.filename < b.filename;
  });
  if (s_lastDeckSel >= 0 && s_lastDeckSel < static_cast<int>(decks.size())) deckSel = s_lastDeckSel;
  else if (deckSel >= static_cast<int>(decks.size())) deckSel = 0;
}

// Physical position (0 = leftmost) of the bottom button released this frame, or -1.
// Uses MappedInputManager::mapLabels so hints and presses stay aligned across
// Portrait and Landscape orientations.
int InkCardsActivity::releasedSlot() const {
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

void InkCardsActivity::show(Screen s) {
  screen = s;
  requestUpdate();
}

void InkCardsActivity::fail(const char* text) {
  message = text;
  show(Screen::Message);
}

void InkCardsActivity::openDeck() {
  RenderLock lock(*this);
  hasUndo = false;
  session.reset();
  deck.reset();
  x4c::safeClose(source.file);
  deckKey = decks[deckSel].filename;
  deckTitle = decks[deckSel].title;
  const std::string path = decks[deckSel].path;
  LOG_INF("INK", "openDeck %s", path.c_str());
  if (!Storage.openFileForRead("INK", path, source.file) || !source.file) {
    x4c::safeClose(source.file);
    return fail("Cannot open deck");
  }
  deck = std::make_unique<inkcards::DeckReader>(source);
  if (!deck->open() || deck->cardCount() == 0) {
    deck.reset();
    x4c::safeClose(source.file);
    return fail("Deck is empty or damaged");
  }
  if (!deck->header().name.empty()) deckTitle = deck->header().name;

  store.reset();
  statusNotice.clear();
  const std::string state = statePath(deckKey);
  const std::string bak = backupPath(deckKey);
  FileReader primary;
  FileReader backup;
  const bool hasPrimary =
      Storage.exists(state.c_str()) && Storage.openFileForRead("INK", state, primary.file) && primary.file;
  const bool hasBackup =
      Storage.exists(bak.c_str()) && Storage.openFileForRead("INK", bak, backup.file) && backup.file;
  if (hasPrimary || hasBackup) {
    bool usedBackup = false;
    if (hasPrimary) {
      inkcards::ReviewStore::loadWithBackup(primary, hasBackup ? &backup : nullptr, store, usedBackup);
    } else if (hasBackup && store.load(backup)) {
      usedBackup = true;
    }
    if (usedBackup) statusNotice = "Recovered backup";
  }
  x4c::safeClose(primary.file);
  x4c::safeClose(backup.file);
  refreshModeStats();
  show(Screen::Modes);
}

void InkCardsActivity::computeGlobalStats() {
  globalStats = GlobalStats{};
  globalStats.totalDecks = static_cast<uint32_t>(decks.size());
  readingStats.reset();
  bookLedger.reset();
  (void)x4c::loadReadingStats(readingStats);
  (void)x4c::loadBookLedger(bookLedger);
  (void)x4c::loadStudyLog(studyLog);
  (void)x4c::listCachedYears(statsReviewYears);
  const uint32_t day = effectiveDay();
  const uint32_t effDay = readingStats.resolveEffectiveDay(day);
  if (effDay != 0u && readingStats.lastReadDay != 0u && effDay > readingStats.lastReadDay) {
    readingStats.rolloverToDay(effDay);
  }
  const uint16_t curYr = inkcards::YearCache::yearFromEpochDay(effDay != 0u ? effDay : readingStats.lastReadDay);
  if (curYr != 0u &&
      std::find(statsReviewYears.begin(), statsReviewYears.end(), curYr) == statsReviewYears.end()) {
    statsReviewYears.insert(statsReviewYears.begin(), curYr);
  }
  if (statsReviewYearIdx >= static_cast<int>(statsReviewYears.size())) statsReviewYearIdx = 0;
  loadYearReviewForCurrent();
  for (const auto& d : decks) {
    globalStats.totalCards += d.cardCount;
    FileReader dr;
    if (!Storage.openFileForRead("INK", d.path, dr.file) || !dr.file) {
      x4c::safeClose(dr.file);
      continue;
    }
    inkcards::DeckReader reader(dr);
    if (reader.open() && reader.cardCount() > 0u) {
      inkcards::ReviewStore st;
      (void)loadReviewStoreWithBak(statePath(d.filename), st);
      if (st.streakDays > globalStats.maxStreak &&
          (st.lastReviewDay == 0u || day <= st.lastReviewDay || (day - st.lastReviewDay) <= 1u)) {
        globalStats.maxStreak = st.streakDays;
      }
      if (st.lastReviewDay != 0u && day >= st.lastReviewDay) {
        const uint32_t age = day - st.lastReviewDay;
        const uint32_t activeDays = st.streakDays > 0u ? st.streakDays : 1u;
        for (uint32_t s = 0u; s < activeDays && s < 7u; ++s) {
          const uint32_t offset = age + s;
          if (offset < 7u) {
            const uint32_t weight = (offset == age && st.newIntroduced > 0u) ? st.newIntroduced : 1u;
            globalStats.last7Days[6u - offset] += weight;
          }
        }
      }
      for (const auto& rec : st.records()) {
        globalStats.totalReps += rec.sched.reps;
        globalStats.totalLapses += rec.sched.lapses;
        if (rec.sched.reps > 0u) {
          if (rec.sched.easinessMilli < 2200u) ++globalStats.hardCount;
          else if (rec.sched.easinessMilli > 2700u) ++globalStats.easyCount;
          else ++globalStats.goodCount;
        }
      }
      for (uint32_t i = 0u; i < reader.cardCount(); ++i) {
        uint32_t cid = 0u;
        if (!reader.readCardId(i, cid)) continue;
        if (st.isSuspended(cid)) continue;
        const auto* sched = st.find(cid);
        if (!sched) {
          ++globalStats.newCards;
        } else if (inkcards::isDue(*sched, day)) {
          ++globalStats.dueToday;
        } else if (sched->reps >= 2u && sched->intervalDays >= 7u) {
          ++globalStats.mastered;
        } else {
          ++globalStats.learning;
        }
      }
    }
    x4c::safeClose(dr.file);
  }
}

void InkCardsActivity::drawProgressBar(int x, int y, int w, int h, uint32_t value, uint32_t total) {
  const auto p = x4c::makePalette(uiThemeId);
  renderer.drawRect(x, y, w, h, 1, p.ink);
  if (total == 0u || value == 0u) return;
  const uint32_t clamped = value > total ? total : value;
  const int inner = w - 4;
  if (inner <= 0) return;
  const int fillW = static_cast<int>((static_cast<uint64_t>(inner) * clamped) / total);
  if (fillW > 0) renderer.fillRect(x + 2, y + 2, fillW, h - 4, p.ink);
}

void InkCardsActivity::refreshModeStats() {
  modeDueCount = 0;
  modeNewCount = 0;
  modeFlaggedCount = store.flaggedCount();
  modeWeakCount = 0;
  modeSuspendedCount = store.suspendedCount();
  if (!deck || !deck->isOpen()) return;
  const uint32_t day = effectiveDay();
  uint32_t unseen = 0;
  for (uint32_t i = 0; i < deck->cardCount(); ++i) {
    uint32_t cid = 0;
    if (!deck->readCardId(i, cid)) continue;
    if (store.isSuspended(cid)) continue;
    const auto* sched = store.find(cid);
    if (!sched) {
      ++unseen;
    } else {
      if (inkcards::isDue(*sched, day)) ++modeDueCount;
      if (inkcards::isStudied(*sched) && (sched->lapses > 0u || sched->lastGrade <= inkcards::GRADE_HARD)) {
        ++modeWeakCount;
      }
    }
  }
  const uint16_t introduced = (store.lastReviewDay != 0 && day <= store.lastReviewDay) ? store.newIntroduced : 0;
  const uint32_t budget = config.dailyNewCap > introduced ? (config.dailyNewCap - introduced) : 0;
  modeNewCount = std::min(unseen, budget);
  uint32_t mastered = 0u, reps = 0u, lapses = 0u;
  for (const auto& rec : store.records()) {
    reps += rec.sched.reps;
    lapses += rec.sched.lapses;
    if (rec.sched.reps >= 2u && rec.sched.intervalDays >= 7u) ++mastered;
  }
  inkcards::ReadinessInputs ri{deck->cardCount(), mastered, reps, lapses, store.streakDays};
  modeReadiness = inkcards::computeReadinessScore(ri);
}

bool InkCardsActivity::saveState() {
  if (x4c::isDemoMode()) return true;
  if (!x4c::batteryAllowsWrite()) return false;
  const std::string path = statePath(deckKey);
  const std::string bak = backupPath(deckKey);
  const std::string temp = path + ".tmp";
  FileWriter writer;
  if (!Storage.openFileForWrite("INK", temp, writer.file) || !writer.file) {
    x4c::safeClose(writer.file);
    return false;
  }
  const bool ok = store.save(writer) && writer.ok;
  x4c::safeClose(writer.file);
  if (!ok) {
    Storage.remove(temp.c_str());
    return false;
  }
  FileReader verify;
  const bool verified = Storage.openFileForRead("INK", temp, verify.file) && verify.file &&
                        verify.size() == inkcards::ReviewStore::expectedSerializedSize(store.recordCount()) &&
                        inkcards::ReviewStore::verifyCrc(verify);
  x4c::safeClose(verify.file);
  if (!verified) {
    Storage.remove(temp.c_str());
    return false;
  }
  bool rotatedBak = false;
  if (Storage.exists(path.c_str())) {
    FileReader pf;
    const bool pOpen = Storage.openFileForRead("INK", path, pf.file) && pf.file;
    const bool primaryValid = pOpen && inkcards::ReviewStore::verifyCrc(pf);
    x4c::safeClose(pf.file);
    if (primaryValid) {
      rotatedBak = Storage.replaceFile(path.c_str(), bak.c_str());
      if (!rotatedBak) {
        Storage.remove(temp.c_str());
        return false;
      }
    }
  }
  if (!Storage.replaceFile(temp.c_str(), path.c_str())) {
    if (rotatedBak) (void)Storage.replaceFile(bak.c_str(), path.c_str());
    Storage.remove(temp.c_str());
    return false;
  }
  return true;
}

void InkCardsActivity::startStudy(bool flaggedOnly, bool practice, bool weakOnly) {
  hasUndo = false;
  practiceMode = practice;
  sessionReviewed = 0u;
  sessionGoodCount = 0u;
  mode = Mode::Study;
  inkcards::SessionConfig cfg;
  cfg.newCardsPerDay = config.dailyNewCap;
  cfg.flaggedOnly = flaggedOnly;
  cfg.weakOnly = weakOnly;
  cfg.includeAll = practice;
  cfg.shuffleSeed = deckShuffle ? (effectiveDay() ^ 0xA5A55A5Au) : 0u;
  session = std::make_unique<inkcards::Session>(*deck, store, cfg);
  if (!session->build(effectiveDay())) return fail("Could not start session");
  if (flaggedOnly && !session->hasCurrent()) return fail("No flagged cards yet. Use Side Next while studying.");
  if (weakOnly && !session->hasCurrent()) return fail("No weak cards yet. Missed cards appear here.");
  loadStudyCard();
}

void InkCardsActivity::startExam() {
  if (!deck || deck->cardCount() == 0u) return fail("Open a deck first");
  queue = inkcards::sampleCards(deck->cardCount(), 15u, esp_random);
  shuffle(queue);
  missed.clear();
  pos = 0u;
  score = 0;
  mode = Mode::Exam;
  examStartMs = millis();
  lastTimerTick = 0u;
  exam.start(static_cast<uint32_t>(queue.size()), static_cast<uint32_t>(queue.size()) * 30u, 0u);
  loadQuestion();
}

void InkCardsActivity::loadStudyCard() {
  while (session->hasCurrent() && store.isSuspended(session->currentCardId())) {
    session->suspendCurrent();
  }
  if (!session->hasCurrent()) {
    refreshModeStats();
    if (sessionReviewed > 0u) return show(Screen::SessionSummary);
    return fail("Nothing due. Options > Side Next > Study All.");
  }
  if (!deck->readCard(session->currentIndex(), card)) return fail("Card read error");
  cloze = inkcards::parseCloze(card.front);
  hintShown = false;
  if (config.flipDirection == 1) {
    cardReversed = true;
  } else if (config.flipDirection == 2) {
    cardReversed = (esp_random() & 1u) != 0;
  } else {
    cardReversed = false;
  }
  cardShownMs = millis();
  show(Screen::Front);
}

void InkCardsActivity::startQuiz(Mode m, std::vector<uint32_t> cards) {
  mode = m;
  if (cards.empty()) {
    cards = inkcards::sampleCards(deck->cardCount(), static_cast<uint32_t>(kQuizLength), esp_random);
    shuffle(cards);
  }
  queue = std::move(cards);
  missed.clear();
  pos = 0;
  score = 0;
  loadQuestion();
}

void InkCardsActivity::loadQuestion() {
  if (pos >= queue.size()) {
    if (mode == Mode::Exam) {
      exam.finish(examSeconds());
      return show(Screen::ExamSummary);
    }
    return show(Screen::Results);
  }
  if (!deck->readCard(queue[pos], card)) return fail("Card read error");
  cloze = inkcards::parseCloze(card.front);
  const std::string quizAns =
      (cloze.hasCloze && !trimAscii(cloze.answerText).empty()) ? trimAscii(cloze.answerText) : trimAscii(card.back);
  if (quizAns.empty()) return fail("Card has no answer");

  std::vector<std::string> wrong = splitHint(card.hint, quizAns);
  if (card.hint.find('|') == std::string::npos) wrong.clear();
  const size_t need = inkcards::alternativesNeeded(mode == Mode::TrueFalse);
  inkcards::DeckCard other;
  auto consider = [&](uint32_t i) {
    if (wrong.size() >= need || !deck->readCard(i, other)) return;
    std::string cand = trimAscii(other.back);
    if (cand.empty()) {
      const auto otherCloze = inkcards::parseCloze(other.front);
      if (otherCloze.hasCloze) cand = trimAscii(otherCloze.answerText);
    }
    const std::string candKey = lowerAscii(cand);
    if (cand.empty() || candKey == lowerAscii(quizAns)) return;
    for (const auto& w : wrong) {
      if (lowerAscii(w) == candKey) return;
    }
    wrong.push_back(cand);
  };
  const uint32_t count = deck->cardCount();
  for (int tries = 0; tries < 24 && wrong.size() < need; ++tries) consider(esp_random() % count);
  for (uint32_t i = 0; i < count && wrong.size() < need; ++i) consider(i);
  if (wrong.size() < need) return fail("This quiz needs more distinct answers in the deck");

  if (mode == Mode::Choice || mode == Mode::Exam) {
    correct = esp_random() % 4;
    for (int i = 0, w = 0; i < 4; ++i) options[i] = i == correct ? quizAns : wrong[w++];
  } else {
    correct = esp_random() % 2;
    options[0] = correct == 0 ? quizAns : wrong[0];
  }
  show(mode == Mode::Exam ? Screen::Exam : Screen::Question);
}

void InkCardsActivity::loadYearReviewForCurrent() {
  statsReviewCache.reset();
  if (statsReviewYears.empty()) {
    const uint16_t yr = inkcards::YearCache::yearFromEpochDay(
        readingStats.lastReadDay != 0u ? readingStats.lastReadDay : readingStats.resolveEffectiveDay(effectiveDay()));
    statsReviewCache.updateFromStats(yr != 0u ? yr : 2026u, readingStats, readingStats.lastReadDay);
    return;
  }
  if (statsReviewYearIdx < 0) statsReviewYearIdx = 0;
  if (statsReviewYearIdx >= static_cast<int>(statsReviewYears.size())) {
    statsReviewYearIdx = static_cast<int>(statsReviewYears.size()) - 1;
  }
  const uint16_t targetYr = statsReviewYears[static_cast<size_t>(statsReviewYearIdx)];
  const bool loaded = x4c::loadYearCache(targetYr, statsReviewCache);
  const uint16_t liveYr = inkcards::YearCache::yearFromEpochDay(readingStats.lastReadDay);
  if (!loaded || liveYr == targetYr) {
    std::string topT;
    uint32_t topM = 0u;
    uint32_t topH = 0u;
    const auto top = bookLedger.topBooks(1u);
    if (!top.empty()) {
      topT = top[0].title;
      topM = top[0].totalMinutes();
      topH = top[0].bookHash;
    }
    if (!loaded && liveYr != targetYr) {
      statsReviewCache.year = targetYr;
    } else {
      statsReviewCache.updateFromStats(targetYr, readingStats, readingStats.lastReadDay, topT.c_str(), topM, topH);
    }
  }
}

void InkCardsActivity::advanceDay() {
  const uint32_t r = rtcToday();
  if (r == 0) {
    const uint32_t previousDay = config.clocklessDay;
    const uint32_t base = std::max(config.clocklessDay, store.lastReviewDay);
    if (base < 0xFFFFFFFFu) config.clocklessDay = base + 1u;
    if (!saveConfig()) {
      config.clocklessDay = previousDay;
      return fail("Day not saved. Check battery and SD card.");
    }
    dayOverride = 0;
  } else {
    const uint32_t base = std::max(effectiveDay(), store.lastReviewDay);
    dayOverride = (base < 0xFFFFFFFFu) ? (base + 1u) : base;
  }
  hasUndo = false;
  refreshModeStats();
  fail("Advanced to next study day");
}

void InkCardsActivity::resetDeckProgress() {
  auto previous = std::move(store);
  store.reset();
  if (!saveState()) {
    store = std::move(previous);
    return fail("Reset failed. Progress retained.");
  }
  const std::string path = statePath(deckKey);
  FileReader verify;
  const bool verifiedReset =
      Storage.openFileForRead("INK", path, verify.file) && verify.file &&
      verify.size() == inkcards::ReviewStore::expectedSerializedSize(store.recordCount()) &&
      inkcards::ReviewStore::verifyCrc(verify);
  x4c::safeClose(verify.file);
  const std::string bak = backupPath(deckKey);
  if (verifiedReset && Storage.exists(bak.c_str())) Storage.remove(bak.c_str());
  const bool retained = Storage.exists(bak.c_str());
  session.reset();
  statusNotice.clear();
  hasUndo = false;
  dayOverride = 0;
  refreshModeStats();
  if (!verifiedReset) {
    fail("Reset verify failed. Old backup kept.");
  } else {
    fail(retained ? "Reset saved. Old backup remains on SD." : "Deck progress reset");
  }
}

uint32_t InkCardsActivity::examSeconds() const {
  return static_cast<uint32_t>(millis() - examStartMs) / 1000u;
}

bool InkCardsActivity::expireExam() {
  if (!exam.isExpired(examSeconds())) return false;
  RenderLock lock(*this);
  exam.finish(exam.limitSeconds());
  while (pos < queue.size()) missed.push_back(queue[pos++]);
  show(Screen::ExamSummary);
  return true;
}

void InkCardsActivity::openRefSheet(uint8_t sheetIdx, Screen returnTo) {
  refSheetIdx = inkcards::normalizeRefSheetIndex(sheetIdx);
  refReturnScreen = returnTo;
  refSheetHudVisible = true;
  show(Screen::RefSheet);
}

void InkCardsActivity::loop() {
  if (screen == Screen::Exam) {
    if (expireExam()) return;
    const uint32_t tick = examSeconds() / 5u;
    if (tick != lastTimerTick) {
      lastTimerTick = tick;
      requestUpdate();
    }
  }
  if (screen == Screen::Decks && mappedInput.wasLongPressed(MappedInputManager::Button::PageForward, 650)) {
    suppressPageFwdRelease = true;
    uint8_t targetSheet = 1u;
    if (!decks.empty() && deckSel >= 0 && deckSel < static_cast<int>(decks.size())) {
      const auto& d = decks[static_cast<size_t>(deckSel)];
      targetSheet = inkcards::linkedRefSheetForDeck(d.filename + " " + d.title);
    }
    return openRefSheet(targetSheet, Screen::Decks);
  }
  if ((screen == Screen::Front || screen == Screen::Back) &&
      mappedInput.wasLongPressed(MappedInputManager::Button::PageBack, 650)) {
    suppressPageBackRelease = true;
    return openRefSheet(inkcards::linkedRefSheetForDeck(deckKey + " " + deckTitle), screen);
  }
  if (screen == Screen::Modes && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 650)) {
    suppressModesConfirmRelease = true;
    return openRefSheet(inkcards::linkedRefSheetForDeck(deckKey + " " + deckTitle), Screen::Modes);
  }
  if (suppressModesConfirmRelease && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    suppressModesConfirmRelease = false;
    return;
  }
  if ((screen == Screen::Front || screen == Screen::Back) && session && session->hasCurrent() &&
      mappedInput.wasLongPressed(MappedInputManager::Button::PageForward, 650)) {
    RenderLock lock(*this);
    suppressPageFwdRelease = true;
    const uint32_t cid = session->currentCardId();
    const bool existed = store.find(cid) != nullptr;
    const bool prevSusp = store.isSuspended(cid);
    store.setSuspended(cid, true);
    if (!saveState()) {
      if (existed) store.setSuspended(cid, prevSusp);
      else store.eraseRecord(cid);
      return fail("Could not suspend card");
    }
    hasUndo = false;
    session->suspendCurrent();
    refreshModeStats();
    return loadStudyCard();
  }
  if (screen == Screen::Settings && mappedInput.wasLongPressed(MappedInputManager::Button::PageForward, 650)) {
    suppressPageFwdRelease = true;
    config.autoSuspendLeeches = !config.autoSuspendLeeches;
    return requestUpdate();
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::PageForward)) {
    if (suppressPageFwdRelease) {
      suppressPageFwdRelease = false;
      return;
    }
    if (screen == Screen::RefSheet) {
      refSheetIdx = static_cast<uint8_t>((refSheetIdx % inkcards::kRefSheetCount) + 1u);
      return requestUpdate();
    }
    if (screen == Screen::Decks) {
      statsFromHome = false;
      statsTab = 4u;  // CARDS tab when opened from 03 STUDY
      statsBookSel = 0;
      computeGlobalStats();
      globalStatsLoaded = true;
      return show(Screen::Stats);
    }
    if (screen == Screen::Stats) {
      if (statsReviewOpen) {
        if (statsReviewYears.size() > 1u) {
          statsReviewYearIdx = (statsReviewYearIdx + 1) % static_cast<int>(statsReviewYears.size());
          loadYearReviewForCurrent();
        }
        return requestUpdate();
      }
      statsTab = static_cast<uint8_t>((statsTab + 1u) % 5u);
      if (!globalStatsLoaded) {
        computeGlobalStats();
        globalStatsLoaded = true;
      }
      return requestUpdate();
    }
    if (screen == Screen::Tools) {
      RenderLock lock(*this);
      return show(Screen::Practice);
    }
    if (screen == Screen::Settings) {
      deckShuffle = !deckShuffle;
      return requestUpdate();
    }
    if (screen == Screen::Modes && deck && deck->isOpen()) {
      toolsSel = 0;
      return show(Screen::Tools);
    }
    if ((screen == Screen::Front || screen == Screen::Back) && session && session->hasCurrent()) {
      RenderLock lock(*this);
      const uint32_t cid = session->currentCardId();
      const bool existed = store.find(cid) != nullptr;
      const bool prevFlag = store.isFlagged(cid);
      store.setFlagged(cid, !prevFlag);
      if (!saveState()) {
        if (existed) store.setFlagged(cid, prevFlag);
        else store.eraseRecord(cid);
        return fail("Could not save flag");
      }
      return requestUpdate();
    }
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::PageBack)) {
    if (suppressPageBackRelease) {
      suppressPageBackRelease = false;
      return;
    }
    if (screen == Screen::RefSheet) {
      refSheetIdx = (refSheetIdx <= 1u) ? inkcards::kRefSheetCount : static_cast<uint8_t>(refSheetIdx - 1u);
      return requestUpdate();
    }
    if ((screen == Screen::Front || screen == Screen::Back) && hasUndo && session) {
      RenderLock lock(*this);
      session->restore(lastSnap);
      if (lastGradeAutoSuspended) {
        store.setSuspended(lastSnap.id, false);
      }
      if (!saveState()) {
        if (lastGradeAutoSuspended) {
          store.setSuspended(lastSnap.id, true);
        }
        session->grade(lastGrade, lastGradeDay);
        return fail("Could not undo last grade");
      }
      studyLog = lastStudyLog;
      (void)x4c::saveStudyLog(studyLog);
      hasUndo = false;
      lastGradeAutoSuspended = false;
      sessionReviewed = lastSessionReviewed;
      sessionGoodCount = lastSessionGoodCount;
      return loadStudyCard();
    }
    if (screen == Screen::Settings) {
      config = savedConfig;
      refreshCadenceIdx = savedRefreshCadenceIdx;
      deckShuffle = savedDeckShuffle;
      return show(Screen::Tools);
    }
    if (screen == Screen::ConfirmReset) {
      return show(Screen::Tools);
    }
    if (screen == Screen::Decks) return onGoHome();
    if (screen == Screen::Stats) {
      if (statsReviewOpen) {
        statsReviewOpen = false;
        return requestUpdate();
      }
      if (statsFromHome) {
        activityManager.goHome(HomeMenuItem::STATS);
        return;
      }
      return show(Screen::Decks);
    }
    if (screen == Screen::Modes || !deck || !deck->isOpen()) {
      scanDecks();
      return show(Screen::Decks);
    }
    refreshModeStats();
    return show(Screen::Modes);
  }
  if (screen == Screen::Stats && (statsTab == 2u || statsTab == 3u) && !statsReviewOpen &&
      mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 650)) {
    suppressStatsConfirmRelease = true;
    if (statsTab == 2u) {
      statsReviewOpen = true;
      loadYearReviewForCurrent();
    } else {
      statsBookSort = static_cast<uint8_t>((statsBookSort + 1u) % 3u);
      statsBookSel = 0;
    }
    return requestUpdate();
  }
  if (suppressStatsConfirmRelease && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    suppressStatsConfirmRelease = false;
    return;
  }
  if (screen == Screen::Decks && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 650)) {
    deckSortMode = static_cast<uint8_t>((deckSortMode + 1u) % 2u);
    sortDecks();
    deckSel = 0;
    return requestUpdate();
  }
  const int slot = releasedSlot();
  if (slot < 0) return;

  switch (screen) {
    case Screen::Decks: {
      if (slot == 0) return onGoHome();
      if (decks.empty()) return;
      const int n = static_cast<int>(decks.size());
      if (slot == 1) { s_lastDeckSel = deckSel; return openDeck(); }
      deckSel = (deckSel + (slot == 2 ? n - 1 : 1)) % n;
      s_lastDeckSel = deckSel;
      return requestUpdate();
    }
    case Screen::Stats:
      if (statsReviewOpen) {
        if (slot == 0) {
          statsReviewOpen = false;
          return requestUpdate();
        }
        if (statsReviewYears.size() > 1u) {
          const int yn = static_cast<int>(statsReviewYears.size());
          if (slot == 1 || slot == 3) {
            statsReviewYearIdx = (statsReviewYearIdx + 1) % yn;
          } else if (slot == 2) {
            statsReviewYearIdx = (statsReviewYearIdx + yn - 1) % yn;
          }
          loadYearReviewForCurrent();
        } else if (slot == 1) {
          statsReviewOpen = false;
        }
        return requestUpdate();
      }
      if (slot == 0) {
        if (statsFromHome) {
          activityManager.goHome(HomeMenuItem::STATS);
          return;
        }
        return show(Screen::Decks);
      }
      if (slot == 1) {
        if (statsTab == 3u) {
          const int totalBooks = static_cast<int>(bookLedger.recordCount());
          if (totalBooks > 0) {
            statsBookSel = (statsBookSel + 1) % totalBooks;
            return requestUpdate();
          }
        }
        statsTab = static_cast<uint8_t>((statsTab + 1u) % 5u);
      } else if (slot == 2) {
        if (statsTab == 3u) {
          const int totalBooks = static_cast<int>(bookLedger.recordCount());
          if (totalBooks > 0) {
            statsBookSel = (statsBookSel + totalBooks - 1) % totalBooks;
            return requestUpdate();
          }
        }
        statsTab = static_cast<uint8_t>((statsTab + 4u) % 5u);
      } else {
        statsTab = (statsTab == 4u) ? 0u : 4u;
      }
      if (!globalStatsLoaded) {
        computeGlobalStats();
        globalStatsLoaded = true;
      }
      return requestUpdate();
    case Screen::Modes: {
      RenderLock lock(*this);
      if (slot == 0) {
        scanDecks();
        return show(Screen::Decks);
      }
      if (slot == 1) return startStudy(false);
      return startQuiz(slot == 2 ? Mode::Choice : Mode::TrueFalse, {});
    }
    case Screen::Tools: {
      RenderLock lock(*this);
      if (slot == 0) {
        refreshModeStats();
        return show(Screen::Modes);
      }
      if (slot == 2) {
        toolsSel = (toolsSel + 6) % 7;
        return requestUpdate();
      }
      if (slot == 3) {
        toolsSel = (toolsSel + 1) % 7;
        return requestUpdate();
      }
      if (toolsSel == 0) {
        return openRefSheet(inkcards::linkedRefSheetForDeck(deckKey + " " + deckTitle), Screen::Tools);
      }
      if (toolsSel == 1) return startStudy(true, false, false);
      if (toolsSel == 2) return startStudy(false, false, true);
      if (toolsSel == 3) return startExam();
      if (toolsSel == 4) {
        savedConfig = config;
        savedRefreshCadenceIdx = refreshCadenceIdx;
        savedDeckShuffle = deckShuffle;
        return show(Screen::Settings);
      }
      if (toolsSel == 5) return show(Screen::ConfirmReset);
      if (store.suspendedCount() == 0u) return fail("No suspended cards");
      auto prevStore = store;
      const uint32_t count = store.unsuspendAll();
      if (!saveState()) {
        store = std::move(prevStore);
        return fail("Could not save state");
      }
      refreshModeStats();
      message = "Unsuspended " + std::to_string(count) + (count == 1u ? " card" : " cards");
      return show(Screen::Message);
    }
    case Screen::Practice: {
      RenderLock lock(*this);
      if (slot == 0) return show(Screen::Tools);
      if (slot == 1) return startStudy(false, true);
      if (slot == 3 && rtcToday() == 0u) return advanceDay();
      return;
    }
    case Screen::Settings: {
      static constexpr uint16_t kNewCaps[] = {5, 10, 15, 20, 30, 50, 100};
      if (slot == 0) {
        config.fullRefreshEvery = inkcards::SystemPrefs::cadenceTurns(refreshCadenceIdx);
        if (!saveConfig() || !saveDeckShuffleAndCadence(deckShuffle, refreshCadenceIdx)) {
          config = savedConfig;
          refreshCadenceIdx = savedRefreshCadenceIdx;
          deckShuffle = savedDeckShuffle;
          return fail("Could not save config");
        }
        refreshModeStats();
        return show(Screen::Tools);
      }
      if (slot == 1) config.dailyNewCap = nextValue(config.dailyNewCap, kNewCaps, 7);
      if (slot == 2) {
        refreshCadenceIdx = static_cast<uint8_t>((refreshCadenceIdx + 1u) % 4u);
        config.fullRefreshEvery = inkcards::SystemPrefs::cadenceTurns(refreshCadenceIdx);
      }
      if (slot == 3) config.flipDirection = (config.flipDirection + 1) % 3;
      return requestUpdate();
    }
    case Screen::ConfirmReset: {
      if (slot == 0) return show(Screen::Tools);
      if (slot == 1) return resetDeckProgress();
      return;
    }
    case Screen::Front:
      if (slot == 0 && hasSingleHint(card.hint)) {
        hintShown = !hintShown;
        return requestUpdate();
      }
      return show(Screen::Back);
    case Screen::Back: {
      RenderLock lock(*this);
      if (!session) return show(Screen::Modes);
      const auto snap = session->snapshot();
      if (!practiceMode) {
        const uint32_t day = effectiveDay();
        const uint32_t gradedCid = session->currentCardId();
        const bool wasSuspended = store.isSuspended(gradedCid);
        session->grade(static_cast<inkcards::Grade>(slot), day);
        bool autoSuspendedNow = false;
        if (config.autoSuspendLeeches && slot == 0 && !wasSuspended) {
          const auto* upd = store.find(gradedCid);
          if (upd != nullptr && inkcards::ReviewStore::isLeech(*upd)) {
            store.setSuspended(gradedCid, true);
            autoSuspendedNow = true;
          }
        }
        if (!saveState()) {
          if (autoSuspendedNow) store.setSuspended(gradedCid, false);
          session->restore(snap);
          return fail("Could not save progress");
        }
        lastStudyLog = studyLog;
        const uint32_t elapsedSec = std::min<uint32_t>(
            inkcards::kStudyLogMaxCardSeconds, static_cast<uint32_t>(millis() - cardShownMs) / 1000u);
        studyLog.recordReview(day, static_cast<inkcards::Grade>(slot), elapsedSec);
        (void)x4c::saveStudyLog(studyLog);
        lastGradeDay = day;
        lastGrade = static_cast<inkcards::Grade>(slot);
        lastGradeAutoSuspended = autoSuspendedNow;
        if (autoSuspendedNow) statusNotice = "Leech auto-suspended";
      } else {
        lastGradeAutoSuspended = false;
        session->practiceNext();
      }
      lastSessionReviewed = sessionReviewed;
      lastSessionGoodCount = sessionGoodCount;
      ++sessionReviewed;
      if (slot >= 2) ++sessionGoodCount;
      lastSnap = snap;
      hasUndo = !practiceMode;
      loadStudyCard();
      return;
    }
    case Screen::Exam: {
      if (expireExam()) return;
      RenderLock lock(*this);
      const bool ok = (slot == correct);
      exam.recordAnswer(queue[pos], ok);
      if (ok) ++score;
      else missed.push_back(queue[pos]);
      ++pos;
      return loadQuestion();
    }
    case Screen::ExamSummary:
      if (slot == 0) {
        refreshModeStats();
        return show(Screen::Modes);
      }
      if (slot == 1 && !missed.empty()) return startQuiz(Mode::Choice, missed);
      return;
    case Screen::SessionSummary:
      refreshModeStats();
      return show(Screen::Modes);
    case Screen::Question:
      if (mode == Mode::TrueFalse && slot > 1) return;
      chosen = slot;
      if (chosen == correct) {
        ++score;
      } else {
        missed.push_back(queue[pos]);
      }
      return show(Screen::Feedback);
    case Screen::Feedback: {
      RenderLock lock(*this);
      ++pos;
      return loadQuestion();
    }
    case Screen::Results: {
      RenderLock lock(*this);
      if (slot == 0) {
        refreshModeStats();
        return show(Screen::Modes);
      }
      if (slot == 1 && !missed.empty()) return startQuiz(mode, missed);
      return;
    }
    case Screen::RefSheet:
      if (slot == 0) {
        flipsSinceFullRefresh = 999;
        return show(refReturnScreen);
      }
      if (slot == 1) {
        refSheetHudVisible = !refSheetHudVisible;
        return requestUpdate();
      }
      if (slot == 2) {
        refSheetIdx = (refSheetIdx <= 1u) ? inkcards::kRefSheetCount : static_cast<uint8_t>(refSheetIdx - 1u);
      } else {
        refSheetIdx = static_cast<uint8_t>((refSheetIdx % inkcards::kRefSheetCount) + 1u);
      }
      return requestUpdate();
    case Screen::Message:
      if (deck && deck->isOpen()) {
        refreshModeStats();
        return show(Screen::Modes);
      }
      scanDecks();
      return show(Screen::Decks);
  }
}

int InkCardsActivity::drawBlock(int font, int y, const std::string& text, int maxLines, int maxBottomY) {
  const auto p = x4c::makePalette(uiThemeId);
  const int lh = renderer.getLineHeight(font);
  if (y + lh > maxBottomY) return y;
  for (const auto& line : renderer.wrappedText(font, text.c_str(), renderer.getScreenWidth() - 2 * x4c::kEdgeMargin, maxLines)) {
    if (y + lh > maxBottomY) break;
    renderer.drawText(font, x4c::kEdgeMargin, y, line.c_str(), p.ink);
    y += lh;
  }
  return std::min(y + 14, maxBottomY);
}

void InkCardsActivity::render(RenderLock&&) {
  const auto p = x4c::makePalette(uiThemeId);
  display.setInverted(false);

  if (screen == Screen::RefSheet) {
    constexpr int kRefW = 800;
    constexpr int kRefH = 480;
    constexpr size_t kRefBytes = 48000u;
    const auto prevOrientation = renderer.getOrientation();
    renderer.setOrientation(GfxRenderer::Orientation::LandscapeCounterClockwise);
    const uint8_t idx = inkcards::normalizeRefSheetIndex(refSheetIdx);
    const std::string refPath = "/refsheets/ref" + std::to_string(static_cast<unsigned>(idx)) + ".bin";
    bool loaded = false;
    uint8_t* fb = renderer.getFrameBuffer();
    if (fb != nullptr && renderer.getDisplayWidth() == kRefW && renderer.getDisplayHeight() == kRefH &&
        renderer.getBufferSize() >= kRefBytes) {
      HalFile rf;
      if (Storage.exists(refPath.c_str()) && Storage.openFileForRead("REF", refPath.c_str(), rf) && rf) {
        if (rf.size() == kRefBytes && rf.read(fb, kRefBytes) == static_cast<int>(kRefBytes)) {
          loaded = true;
        }
      }
      x4c::safeClose(rf);
    }
    if (loaded) {
      if (uiThemeId == 1u) {
        renderer.invertScreen();
      }
    } else {
      renderer.clearScreen(p.bgByte);
      renderer.drawRect(20, 20, kRefW - 40, kRefH - 40, 3, p.ink);
      renderer.drawRect(30, 30, kRefW - 60, kRefH - 60, 1, p.ink);
      renderer.drawCenteredText(UI_12_FONT_ID, kRefH / 2 - 28, "Reference Sheet Not Found", p.ink, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, kRefH / 2 + 12, refPath.c_str(), p.ink);
    }
    if (refSheetHudVisible) {
      constexpr int kHudH = 28;
      const int hy = kRefH - kHudH;
      renderer.fillRect(0, hy, kRefW, kHudH, p.bg);
      renderer.fillRect(0, hy, kRefW, 1, p.ink);
      const uint8_t linkedIdx =
          (deck && deck->isOpen()) ? inkcards::linkedRefSheetForDeck(deckKey + " " + deckTitle) : 0u;
      std::string leftTxt = std::string(inkcards::refSheetShortBadge(idx)) + "/0" +
                            std::to_string(static_cast<unsigned>(inkcards::kRefSheetCount)) + " // " +
                            inkcards::refSheetTitle(idx);
      if (linkedIdx == idx) leftTxt += "  [LINKED]";
      const char* rightTxt = "Back | Sel:Hide | Prev | Next";
      const int rw = renderer.getTextWidth(SMALL_FONT_ID, rightTxt, EpdFontFamily::BOLD);
      const int textY = hy + std::max(2, (kHudH - renderer.getLineHeight(SMALL_FONT_ID)) / 2);
      renderer.drawText(SMALL_FONT_ID, kRefW - rw - 14, textY, rightTxt, p.ink, EpdFontFamily::BOLD);
      const std::string leftShown = renderer.truncatedText(SMALL_FONT_ID, leftTxt.c_str(), std::max(80, kRefW - rw - 38));
      renderer.drawText(SMALL_FONT_ID, 14, textY, leftShown.c_str(), p.ink, EpdFontFamily::BOLD);
    }
    x4c::noteDisplayRefresh(true);
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    renderer.setOrientation(prevOrientation);
    flipsSinceFullRefresh = 0;
    lastRenderedThemeId = uiThemeId;
    return;
  }

  renderer.clearScreen(p.bgByte);

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const int footerH = UITheme::getInstance().getMetrics().buttonHintsHeight;
  const int pad = x4c::kEdgeMargin;
  const int innerW = screenW - 2 * pad;
  const int maxBottomY = screenH - footerH - 12;
  const char* hint[4] = {"", "", "", ""};
  auto set = [&hint](const char* a, const char* b, const char* c, const char* d) {
    hint[0] = a, hint[1] = b, hint[2] = c, hint[3] = d;
  };
  int y = x4c::kHeaderH + 16;

  auto drawBarChart = [&](const char* heading, const uint32_t vals[7]) {
    if (y + 104 > maxBottomY) return;
    renderer.drawText(SMALL_FONT_ID, pad, y, heading, p.ink, EpdFontFamily::BOLD);
    uint32_t peak = 0u;
    int peakIdx = 0;
    for (int d = 0; d < 7; ++d) {
      if (vals[d] > peak) {
        peak = vals[d];
        peakIdx = d;
      }
    }
    const uint32_t scale = peak > 0u ? peak : 1u;
    const int labelY = y + 20;
    const int chartY = labelY + renderer.getLineHeight(SMALL_FONT_ID) + 2;
    const int chartH = std::max(44, std::min(72, maxBottomY - chartY - 26));
    const int colW = innerW / 7;
    static const char* const kDowNames[7] = {"S", "M", "T", "W", "T", "F", "S"};
    const uint32_t effToday = effectiveDay();
    const int todayDowIdx = (effToday >= 10000u) ? static_cast<int>(((effToday % 7u) + 4u) % 7u) : 6;
    for (int d = 0; d < 7; ++d) {
      const int dow = (todayDowIdx - (6 - d) + 7) % 7;
      const char* dLbl = kDowNames[dow];
      const int bx = pad + d * colW + 5;
      const int bw = std::max(10, colW - 10);
      const int bh = static_cast<int>((static_cast<uint64_t>(chartH) * vals[d]) / scale);
      renderer.drawRect(bx, chartY, bw, chartH, 1, p.ink);
      if (bh > 0) renderer.fillRect(bx + 2, chartY + chartH - bh, bw - 4, bh, p.ink);
      if (peak > 0u && d == peakIdx) {
        const std::string pk = std::to_string(peak);
        const int pw = renderer.getTextWidth(SMALL_FONT_ID, pk.c_str(), EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, bx + (bw - pw) / 2, labelY, pk.c_str(), p.ink, EpdFontFamily::BOLD);
      }
      const int dw = renderer.getTextWidth(SMALL_FONT_ID, dLbl);
      renderer.drawText(SMALL_FONT_ID, bx + (bw - dw) / 2, chartY + chartH + 5, dLbl, p.ink);
    }
  };

  switch (screen) {
    case Screen::Decks: {
      const int total = static_cast<int>(decks.size());
      const int pages = total > 0 ? (total + 9) / 10 : 1;
      const int page = total > 0 ? (deckSel / 10) + 1 : 1;
      const char* sortLbl = deckSortMode == 1u ? "LAST" : "A-Z";
      const std::string badge = total > 10 ? (std::string(sortLbl) + " P" + std::to_string(page) + "/" + std::to_string(pages))
                                           : (std::string(sortLbl) + " " + std::to_string(total));
      x4c::drawStatusBar(renderer, screenW, "STUDY", "// DECKS", badge.c_str(), "STATS>", false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      if (decks.empty()) {
        x4c::drawCardFrame(renderer, pad, y + 12, innerW, 110, p, false);
        renderer.drawCenteredText(UI_10_FONT_ID, y + 40, "No decks found", p.ink, EpdFontFamily::BOLD);
        renderer.drawCenteredText(SMALL_FONT_ID, y + 72, "Add .deck files to /inkcards/", p.ink);
      } else {
        const int first = deckSel / 10 * 10;
        const int rowH = 54;
        for (int i = first; i < total && i < first + 10 && y + rowH <= maxBottomY; ++i) {
          const auto& d = decks[i];
          std::string rightTag;
          if (d.dueCount > 0u) {
            rightTag = std::to_string(d.dueCount) + " DUE";
          } else if (d.cardCount > 0u) {
            rightTag = std::to_string(d.cardCount) + " OK";
          }
          x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, d.title.c_str(),
                            rightTag.empty() ? nullptr : rightTag.c_str(), i == deckSel, p, UI_10_FONT_ID,
                            SMALL_FONT_ID);
          y += rowH;
        }
        if (y + 24 <= maxBottomY) {
          const std::string deckHint =
              renderer.truncatedText(SMALL_FONT_ID, "Hold Sel: Sort · Side Dn: Stats · Hold Dn: Ref", innerW);
          renderer.drawText(SMALL_FONT_ID, pad, y + 6, deckHint.c_str(), p.ink);
          y += 28;
        }
        const int vigSpace = maxBottomY - y;
        if (vigSpace >= 128) {
          const char* studyVigPath =
              p.night ? "/screensavers/study_vignette.bin" : "/screensavers/light/study_vignette.bin";
          (void)x4c::streamPlateBin(renderer, studyVigPath, (screenW - 160) / 2, y + (vigSpace - 120) / 2, 160, 120,
                                    p.ink, p.night);
        }
      }
      set("Home", "Open", "Up", "Down");
      break;
    }
    case Screen::Stats: {
      if (statsReviewOpen) {
        const inkcards::YearCache& yc = statsReviewCache;
        const std::string yrStr = std::to_string(yc.year > 0u ? yc.year : 2026u);
        const uint32_t effDay = readingStats.resolveEffectiveDay(effectiveDay());
        const bool isDec = inkcards::YearCache::isDecember(effDay);
        x4c::drawStatusBar(renderer, screenW, "STATS", "// REVIEW", isDec ? "DEC WRAP" : nullptr, yrStr.c_str(),
                           false, 0u, p, UI_10_FONT_ID, SMALL_FONT_ID);

        // Hero year banner
        x4c::drawCardFrame(renderer, pad, y, innerW, 92, p, true);
        const std::string heroTitle = yrStr + " IN REVIEW";
        renderer.drawText(UI_12_FONT_ID, pad + 16, y + 16, heroTitle.c_str(), p.ink, EpdFontFamily::BOLD);
        const std::string heroSub = isDec ? "DECEMBER ARCHIVE  ·  CACHED ON SD" : "ANNUAL READING ARCHIVE  ·  CACHED";
        renderer.drawText(SMALL_FONT_ID, pad + 16, y + 54, heroSub.c_str(), p.ink);
        y += 106;

        // 2x2 KPI tiles
        const int halfW = (innerW - 12) / 2;
        const int kpiH = 74;
        const std::string timeDur = yc.totalMinutes == 0u ? std::string("0m")
                                                          : inkcards::ReadingStats::formatDuration(yc.totalMinutes);
        const std::string pagesStr = std::to_string(yc.totalPages);
        const std::string booksStr = std::to_string(yc.booksFinished);
        const std::string streakStr = std::to_string(yc.bestStreakDays) + "d";
        const char* kLabels[4] = {"TOTAL TIME", "PAGES READ", "BOOKS DONE", "BEST STREAK"};
        const char* kVals[4] = {timeDur.c_str(), pagesStr.c_str(), booksStr.c_str(), streakStr.c_str()};
        for (int ki = 0; ki < 4; ++ki) {
          const int col = ki & 1;
          const int row = ki >> 1;
          const int bx = pad + col * (halfW + 12);
          const int by = y + row * (kpiH + 10);
          x4c::drawCardFrame(renderer, bx, by, halfW, kpiH, p, false);
          renderer.drawText(SMALL_FONT_ID, bx + 12, by + 10, kLabels[ki], p.ink);
          renderer.drawText(UI_12_FONT_ID, bx + 12, by + 34, kVals[ki], p.ink, EpdFontFamily::BOLD);
        }
        y += 2 * (kpiH + 10) + 6;

        // 12-month bar chart card
        x4c::drawCardFrame(renderer, pad, y, innerW, 188, p, false);
        const int peakIdx = yc.peakMonthIndex();
        std::string peakTag = "JAN-DEC (MIN)";
        if (peakIdx >= 0) {
          const std::string pdur = inkcards::ReadingStats::formatDuration(yc.monthlyMinutes[static_cast<size_t>(peakIdx)]);
          peakTag = std::string("PEAK: ") + inkcards::YearCache::monthShortName(peakIdx) +
                    (pdur.empty() ? "" : (" · " + pdur));
        }
        x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 14, y + 10, peakTag.c_str(), p.ink, p.bg, 6, 2);
        const int cX = pad + 14;
        const int cW = innerW - 28;
        const int cY = y + 42;
        const int cH = 92;
        uint32_t peakM = 60u;
        for (int i = 0; i < 12; ++i) {
          if (yc.monthlyMinutes[i] > peakM) peakM = yc.monthlyMinutes[i];
        }
        static const char* const kMon[12] = {"J", "F", "M", "A", "M", "J", "J", "A", "S", "O", "N", "D"};
        const int slotW = cW / 12;
        const int barW = std::max(8, slotW - 6);
        for (int i = 0; i < 12; ++i) {
          const uint32_t mv = yc.monthlyMinutes[i];
          const int bx = cX + i * slotW + (slotW - barW) / 2;
          const int bh = mv > 0u ? std::max(3, static_cast<int>((static_cast<uint64_t>(cH) * mv) / peakM)) : 0;
          if (bh > 0) renderer.fillRect(bx, cY + cH - bh, barW, bh, p.ink);
          else renderer.fillRect(bx, cY + cH - 1, barW, 1, p.ink);
          const int lw = renderer.getTextWidth(SMALL_FONT_ID, kMon[i]);
          renderer.drawText(SMALL_FONT_ID, bx + (barW - lw) / 2, cY + cH + 6, kMon[i], p.ink,
                            (i == peakIdx) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
        }
        const uint32_t avgMo = yc.averageMinutesPerActiveMonth();
        const std::string avgDur = avgMo == 0u ? std::string("0m") : inkcards::ReadingStats::formatDuration(avgMo);
        const std::string footSum = "ACTIVE: " + std::to_string(yc.activeMonths) + "/12 MO   ·   AVG: " + avgDur + "/MO";
        renderer.drawText(SMALL_FONT_ID, pad + 14, y + 160, footSum.c_str(), p.ink, EpdFontFamily::BOLD);
        y += 202;

        // Top book spotlight
        if (y + 84 <= maxBottomY) {
          x4c::drawCardFrame(renderer, pad, y, innerW, 82, p, false);
          x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 14, y + 10, "TOP BOOK", p.ink, p.bg, 6, 2);
          const std::string topTitle =
              yc.topBookTitle[0] != '\0' ? std::string(yc.topBookTitle) : std::string("Read more to spotlight!");
          const std::string topShown = renderer.truncatedText(UI_10_FONT_ID, topTitle.c_str(), innerW - 28);
          renderer.drawText(UI_10_FONT_ID, pad + 14, y + 42, topShown.c_str(), p.ink, EpdFontFamily::BOLD);
          if (yc.topBookMinutes > 0u) {
            const std::string tDur = inkcards::ReadingStats::formatDuration(yc.topBookMinutes);
            const int tw = renderer.getTextWidth(SMALL_FONT_ID, tDur.c_str(), EpdFontFamily::BOLD);
            renderer.drawText(SMALL_FONT_ID, pad + innerW - 14 - tw, y + 12, tDur.c_str(), p.ink, EpdFontFamily::BOLD);
          }
        }
        const bool multiYr = statsReviewYears.size() > 1u;
        set("Back", multiYr ? "NextYr" : "Close", multiYr ? "PrevYr" : "", "");
        break;
      }
      uint32_t readPulse[7];
      // Rolling 7-day read pulse aligned with STUDY pulse ([6] = today).
      for (int d = 0; d < 7; ++d) readPulse[d] = readingStats.pagesPerDay30[static_cast<size_t>(23 + d)];
      const int pulseH = 66;
      if (statsTab == 3u) {
        // BOOKS tab: full Book Ledger breakdown from books_stats.rev (BKLD v2)
        const char* sortTag = (statsBookSort == 1u) ? "RATE" : (statsBookSort == 2u ? "RECENT" : "TIME");
        x4c::drawStatusBar(renderer, screenW, "STATS", "// BOOKS", sortTag, "4/5", false, 0u, p,
                           UI_10_FONT_ID, SMALL_FONT_ID);
        uint32_t ratedCount = 0u;
        uint32_t ratingSum = 0u;
        uint32_t omnibusDoneTotal = 0u;
        uint32_t totalBookPages = 0u;
        uint32_t totalBookSecs = 0u;
        for (const auto& br : bookLedger.records()) {
          if (!br.isOmniPart()) {
            totalBookPages += br.pagesRead;
            totalBookSecs += br.totalSeconds;
          }
          if (br.rating >= 1u && br.rating <= 5u) {
            ++ratedCount;
            ratingSum += br.rating;
          }
          if (br.omnibusSubCount >= 2u) {
            omnibusDoneTotal += br.completedSubBookCount();
          }
        }
        std::string avgRatingStr = "--";
        if (ratedCount > 0u) {
          const uint32_t tenths = (ratingSum * 10u) / ratedCount;
          avgRatingStr = std::to_string(tenths / 10u) + "." + std::to_string(tenths % 10u) + "*";
        }
        x4c::drawCardFrame(renderer, pad, y, innerW, 96, p, false);
        const std::string bKpi = std::to_string(bookLedger.totalFinishedCredits()) + " finished  |  " +
                                 std::to_string(bookLedger.recordCount()) + " tracked";
        renderer.drawText(UI_12_FONT_ID, pad + 14, y + 14, bKpi.c_str(), p.ink, EpdFontFamily::BOLD);
        const std::string bSub1 = "TIME: " + (totalBookSecs < 60u ? std::string("0m")
                                                                  : inkcards::ReadingStats::formatDuration(totalBookSecs / 60u)) +
                                  "   PAGES: " + std::to_string(totalBookPages);
        const std::string bSub2 = "RATED: " + std::to_string(ratedCount) + " (AVG " + avgRatingStr +
                                  ")   OMNIBUS: " + std::to_string(omnibusDoneTotal);
        renderer.drawText(SMALL_FONT_ID, pad + 14, y + 48, bSub1.c_str(), p.ink);
        renderer.drawText(SMALL_FONT_ID, pad + 14, y + 70, bSub2.c_str(), p.ink);
        y += 110;
        auto allBooks = bookLedger.topBooks(bookLedger.recordCount());
        if (statsBookSort != 0u && allBooks.size() > 1u) {
          std::sort(allBooks.begin(), allBooks.end(),
                    [this](const inkcards::BookLedgerRecord& a, const inkcards::BookLedgerRecord& b) {
                      if (statsBookSort == 1u && a.rating != b.rating) return a.rating > b.rating;
                      if (statsBookSort == 2u && a.lastReadDay != b.lastReadDay) return a.lastReadDay > b.lastReadDay;
                      if (a.totalSeconds != b.totalSeconds) return a.totalSeconds > b.totalSeconds;
                      return std::strcmp(a.title, b.title) < 0;
                    });
        }
        if (allBooks.empty()) {
          renderer.drawText(SMALL_FONT_ID, pad, y + 12, "Read a book session to populate ledger.", p.ink);
        } else {
          const int bCount = static_cast<int>(allBooks.size());
          if (statsBookSel >= bCount) statsBookSel = bCount - 1;
          if (statsBookSel < 0) statsBookSel = 0;
          const int firstB = std::max(0, std::min(statsBookSel - 4, std::max(0, bCount - 9)));
          for (int i = firstB; i < bCount && i < firstB + 9; ++i) {
            if (y + 46 > maxBottomY) break;
            const auto& br = allBooks[static_cast<size_t>(i)];
            const std::string dur = br.totalMinutes() == 0u ? std::string("<1m")
                                                            : inkcards::ReadingStats::formatDuration(br.totalMinutes());
            std::string badge;
            if (br.rating >= 1u && br.rating <= 5u) badge += std::to_string(br.rating) + "* ";
            if (br.omnibusSubCount >= 2u) {
              badge += std::to_string(br.completedSubBookCount()) + "/" + std::to_string(br.omnibusSubCount) + " ";
            } else if (br.isFinished()) {
              badge += "DONE ";
            }
            badge += dur;
            x4c::drawIndexRow(renderer, pad, y, innerW, 44, i + 1,
                              br.title[0] != '\0' ? br.title : "Book", badge.c_str(), i == statsBookSel, p,
                              UI_10_FONT_ID, SMALL_FONT_ID);
            y += 46;
          }
          if (y + 20 <= maxBottomY) {
            renderer.drawText(SMALL_FONT_ID, pad, y + 4, "Hold Next: Sort (Time / Rate / Recent)", p.ink);
          }
        }
        set("Back", "Next", "Prev", "Cards");
        break;
      }
      if (statsTab <= 2u) {
        const uint8_t statsWindowMode = statsTab;
        readingStats.sanitizeYearlyBuckets();
        const uint32_t effGoal = readingStats.dailyGoalMinutes >= inkcards::kMinDailyGoalMinutes
                                     ? readingStats.dailyGoalMinutes
                                     : inkcards::kDefaultDailyGoalMinutes;
        const uint32_t pph = readingStats.averagePagesPerHour30d();
        const uint32_t bestStreak =
            readingStats.bestStreakDays > readingStats.streakDays ? readingStats.bestStreakDays : readingStats.streakDays;
        const uint32_t roll30Mins = readingStats.rollingMonthlyMinutes();
        const uint32_t roll30Pages = readingStats.monthlyPages();
        // Sun-Sat calendar-week alignment from 30-day rolling history (1970-01-01 = Thursday (4)).
        uint32_t weekMins[7] = {0u, 0u, 0u, 0u, 0u, 0u, 0u};
        uint32_t wkMins = 0u;
        uint32_t wkPages = 0u;
        int todayDow = -1;
        const uint32_t anchorDay = readingStats.lastReadDay > 0u
                                       ? readingStats.lastReadDay
                                       : readingStats.resolveEffectiveDay(effectiveDay());
        if (anchorDay > 0u && (readingStats.lastReadDay > 0u || anchorDay >= 10000u)) {
          todayDow = static_cast<int>(((anchorDay % 7u) + 4u) % 7u);
          if (readingStats.lastReadDay > 0u) {
            for (int wSlot = 0; wSlot <= todayDow; ++wSlot) {
              const int daysAgo = todayDow - wSlot;
              const int histIdx = 29 - daysAgo;
              const uint32_t wm = readingStats.minsForDaysAgo(static_cast<uint32_t>(daysAgo));
              weekMins[wSlot] = wm;
              wkMins += wm;
              if (histIdx >= 0 && histIdx < 30) {
                wkPages += static_cast<uint32_t>(readingStats.pagesPerDay30[static_cast<size_t>(histIdx)]);
              }
            }
          }
        }
        const uint32_t yrMins = readingStats.yearlyMinutesSum();
        const uint32_t yrPages = readingStats.yearlyPagesSum();

        // Compute rated / omnibus / active-day aggregates straight from loaded RAM state
        uint32_t ratedCount = 0u;
        uint32_t ratingSum = 0u;
        uint32_t omnibusDoneTotal = 0u;
        for (const auto& br : bookLedger.records()) {
          if (br.rating >= 1u && br.rating <= 5u) {
            ++ratedCount;
            ratingSum += br.rating;
          }
          if (br.omnibusSubCount >= 2u) {
            omnibusDoneTotal += br.completedSubBookCount();
          }
        }
        uint32_t activeDays30 = 0u;
        uint32_t goalDays30 = 0u;
        for (uint32_t d = 0u; d < 30u; ++d) {
          const uint32_t mv = readingStats.minsForDaysAgo(d);
          if (mv > 0u) ++activeDays30;
          if (mv >= effGoal) ++goalDays30;
        }

        // Tab order: 0=WEEK 1/5, 1=30D 2/5, 2=YEAR 3/5, 3=BOOKS 4/5, 4=CARDS 5/5
        const char* modeHdr = (statsWindowMode == 0u) ? "// WEEK" : (statsWindowMode == 2u ? "// YEAR" : "// 30-DAY");
        const char* tabLbl = (statsWindowMode == 0u) ? "1/5" : (statsWindowMode == 2u ? "3/5" : "2/5");
        const char* nextBtn = (statsWindowMode == 0u) ? "30D" : (statsWindowMode == 1u ? "Year" : "Books");
        const char* decBadge =
            (statsWindowMode == 2u && inkcards::YearCache::isDecember(anchorDay)) ? "DEC REVIEW" : nullptr;
        x4c::drawStatusBar(renderer, screenW, "STATS", modeHdr, decBadge, tabLbl, false, 0u, p,
                           UI_10_FONT_ID, SMALL_FONT_ID);

        x4c::drawCardFrame(renderer, pad, y, innerW, 112, p, false);
        const uint32_t kpiMins = (statsWindowMode == 0u) ? wkMins : (statsWindowMode == 2u ? yrMins : roll30Mins);
        const uint32_t kpiPages = (statsWindowMode == 0u) ? wkPages : (statsWindowMode == 2u ? yrPages : roll30Pages);
        const std::string kpiDur = kpiMins == 0u ? std::string("0m") : inkcards::ReadingStats::formatDuration(kpiMins);
        const std::string kpi = kpiDur + "  |  " + std::to_string(pph) + " p/hr  |  " +
                                std::to_string(readingStats.streakDays) + "d";
        renderer.drawText(UI_12_FONT_ID, pad + 14, y + 14, kpi.c_str(), p.ink, EpdFontFamily::BOLD);
        const char* winTag = (statsWindowMode == 0u) ? "WK: " : (statsWindowMode == 2u ? "YR: " : "30D: ");
        const std::string sub = std::string(winTag) + std::to_string(kpiPages) + "p   BEST: " +
                                std::to_string(bestStreak) + "d   DONE: " +
                                std::to_string(readingStats.booksFinished);
        renderer.drawText(SMALL_FONT_ID, pad + 14, y + 50, sub.c_str(), p.ink);
        const std::string gLbl = "GOAL " + std::to_string(readingStats.todayMinutes) + "/" + std::to_string(effGoal) +
                                 "m (" + std::to_string(readingStats.goalProgressPercent()) + "%)";
        renderer.drawText(SMALL_FONT_ID, pad + 14, y + 74, gLbl.c_str(), p.ink, EpdFontFamily::BOLD);
        x4c::drawSegmentedBar(renderer, pad + 168, y + 76, innerW - 182, 12, readingStats.todayMinutes, effGoal, 12,
                              p.ink);
        y += 126;

        x4c::drawCardFrame(renderer, pad, y, innerW, 166, p, false);
        const int cX = pad + 14;
        const int cW = innerW - 28;
        const int cY = y + 38;
        const int cH = 98;
        if (statsWindowMode == 0u) {
          // WEEK (Sun-Sat calendar week aligned strictly to todayDow; future slots remain 0)
          static const char* kDow[7] = {"S", "M", "T", "W", "T", "F", "S"};
          x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 14, y + 10, "SUN-SAT WEEK (MIN)", p.ink, p.bg, 6, 2);
          uint32_t peakM = effGoal;
          for (int wIdx = 0; wIdx < 7; ++wIdx) {
            if (static_cast<uint32_t>(weekMins[wIdx]) > peakM) peakM = static_cast<uint32_t>(weekMins[wIdx]);
          }
          const int goalY = cY + cH - static_cast<int>((static_cast<uint64_t>(cH) * effGoal) / peakM);
          for (int gx = cX; gx < cX + cW; gx += 6) renderer.fillRect(gx, goalY, 3, 1, p.ink);
          const int slotW = cW / 7;
          const int barW = std::max(14, slotW - 12);
          const int lblLh = renderer.getLineHeight(SMALL_FONT_ID);
          for (int wIdx = 0; wIdx < 7; ++wIdx) {
            const uint32_t mv = static_cast<uint32_t>(weekMins[wIdx]);
            const int bx = cX + wIdx * slotW + (slotW - barW) / 2;
            const int bh = mv > 0u ? std::max(3, static_cast<int>((static_cast<uint64_t>(cH) * mv) / peakM)) : 0;
            if (bh > 0) renderer.fillRect(bx, cY + cH - bh, barW, bh, p.ink);
            else renderer.fillRect(bx, cY + cH - 1, barW, 1, p.ink);
            const int lw = renderer.getTextWidth(SMALL_FONT_ID, kDow[wIdx]);
            const int lx = bx + (barW - lw) / 2;
            const int ly = cY + cH + 6;
            renderer.drawText(SMALL_FONT_ID, lx, ly, kDow[wIdx], p.ink, EpdFontFamily::BOLD);
            if (wIdx == todayDow) {
              renderer.fillRect(lx - 2, ly + lblLh + 1, lw + 4, 2, p.ink);
            }
          }
        } else if (statsWindowMode == 2u) {
          // YEAR (Jan-Dec calendar months)
          static const char* kMon[12] = {"J", "F", "M", "A", "M", "J", "J", "A", "S", "O", "N", "D"};
          x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 14, y + 10, "JAN-DEC YEAR (MIN)", p.ink, p.bg, 6, 2);
          uint32_t peakM = 60u;
          for (int i = 0; i < 12; ++i) {
            if (readingStats.yearlyMinutes[i] > peakM) peakM = readingStats.yearlyMinutes[i];
          }
          const int slotW = cW / 12;
          const int barW = std::max(8, slotW - 6);
          for (int i = 0; i < 12; ++i) {
            const uint32_t mv = readingStats.yearlyMinutes[i];
            const int bx = cX + i * slotW + (slotW - barW) / 2;
            const int bh = mv > 0u ? std::max(3, static_cast<int>((static_cast<uint64_t>(cH) * mv) / peakM)) : 0;
            if (bh > 0) renderer.fillRect(bx, cY + cH - bh, barW, bh, p.ink);
            else renderer.fillRect(bx, cY + cH - 1, barW, 1, p.ink);
            const int lw = renderer.getTextWidth(SMALL_FONT_ID, kMon[i]);
            renderer.drawText(SMALL_FONT_ID, bx + (barW - lw) / 2, cY + cH + 6, kMon[i], p.ink, EpdFontFamily::BOLD);
          }
        } else {
          // 30-DAY rolling activity bar chart
          x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 14, y + 10, "30-DAY ACTIVITY (MIN)", p.ink, p.bg, 6, 2);
          uint32_t peakM = effGoal;
          for (uint32_t d = 0u; d < 30u; ++d) {
            const uint32_t v = readingStats.minsForDaysAgo(d);
            if (v > peakM) peakM = v;
          }
          const int goalY = cY + cH - static_cast<int>((static_cast<uint64_t>(cH) * effGoal) / peakM);
          for (int gx = cX; gx < cX + cW; gx += 6) renderer.fillRect(gx, goalY, 3, 1, p.ink);
          const int slotW = std::max(4, cW / 30);
          const int barW = std::max(3, slotW - 3);
          for (int i = 0; i < 30; ++i) {
            const uint32_t daysAgo = static_cast<uint32_t>(29 - i);
            const uint32_t mv = readingStats.minsForDaysAgo(daysAgo);
            const int bx = cX + i * slotW;
            const int bh = mv > 0u ? std::max(3, static_cast<int>((static_cast<uint64_t>(cH) * mv) / peakM)) : 0;
            if (bh > 0) renderer.fillRect(bx, cY + cH - bh, barW, bh, p.ink);
            else renderer.fillRect(bx, cY + cH - 1, barW, 1, p.ink);
          }
          renderer.drawText(SMALL_FONT_ID, cX, cY + cH + 6, "-29d", p.ink);
          const std::string gTag = std::to_string(effGoal) + "m goal";
          const int gtw = renderer.getTextWidth(SMALL_FONT_ID, gTag.c_str());
          renderer.drawText(SMALL_FONT_ID, cX + (cW - gtw) / 2, cY + cH + 6, gTag.c_str(), p.ink);
          const int tdw = renderer.getTextWidth(SMALL_FONT_ID, "TODAY");
          renderer.drawText(SMALL_FONT_ID, cX + cW - tdw, cY + cH + 6, "TODAY", p.ink, EpdFontFamily::BOLD);
        }
        y += 180;

        // Compact 2x2 Breakdown Card with extended telemetry
        x4c::drawCardFrame(renderer, pad, y, innerW, 92, p, false);
        const int halfW = (innerW - 28) / 2;
        const int col2X = pad + 14 + halfW + 8;
        const std::string allDur =
            readingStats.totalMinutes == 0u ? std::string("0m")
                                            : inkcards::ReadingStats::formatDuration(readingStats.totalMinutes);
        std::string avgRatingStr = "--";
        if (ratedCount > 0u) {
          const uint32_t tenths = (ratingSum * 10u) / ratedCount;
          avgRatingStr = std::to_string(tenths / 10u) + "." + std::to_string(tenths % 10u) + "* (" +
                         std::to_string(ratedCount) + ")";
        }
        const std::string s1 = "ALL-TIME: " + allDur;
        const std::string s2 = "PAGES: " + std::to_string(readingStats.totalPages);
        const std::string s3 = (statsWindowMode == 1u)
                                   ? ("ACTIVE: " + std::to_string(activeDays30) + "/30d")
                                   : ("STARTED: " + std::to_string(readingStats.booksStarted));
        const std::string s4 = (statsWindowMode == 1u)
                                   ? ("GOAL HIT: " + std::to_string(goalDays30) + "/30d")
                                   : ("AVG RATE: " + avgRatingStr);
        renderer.drawText(SMALL_FONT_ID, pad + 14, y + 14, s1.c_str(), p.ink, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, col2X, y + 14, s2.c_str(), p.ink, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, pad + 14, y + 40, s3.c_str(), p.ink);
        renderer.drawText(SMALL_FONT_ID, col2X, y + 40, s4.c_str(), p.ink);
        const uint32_t avg30Min = roll30Mins / 30u;
        const std::string s5 = "OMNIBUS PARTS: " + std::to_string(omnibusDoneTotal) +
                               "   GOAL: " + std::to_string(effGoal) + "m/d" +
                               "   PACE: " + std::to_string(avg30Min) + "m/d";
        renderer.drawText(SMALL_FONT_ID, pad + 14, y + 66, s5.c_str(), p.ink);
        y += 106;

        // Top / recently finished books from books_stats.rev (BKLD v2) with star rating
        renderer.drawText(SMALL_FONT_ID, pad, y,
                          statsWindowMode == 2u ? "BOOK LEDGER (Hold Next: Year in Review)" : "BOOK LEDGER", p.ink,
                          EpdFontFamily::BOLD);
        y += renderer.getLineHeight(SMALL_FONT_ID) + 6;
        renderer.fillRect(pad, y, innerW, 1, p.ink);
        y += 6;
        const auto top = bookLedger.topBooks(3u);
        if (top.empty()) {
          renderer.drawText(SMALL_FONT_ID, pad, y + 6, "Read a book session to populate ledger.", p.ink);
        } else {
          for (size_t i = 0u; i < top.size(); ++i) {
            if (y + 42 > maxBottomY) break;
            const auto& br = top[i];
            const std::string dur = br.totalMinutes() == 0u ? std::string("<1m")
                                                            : inkcards::ReadingStats::formatDuration(br.totalMinutes());
            std::string badge;
            if (br.rating >= 1u && br.rating <= 5u) badge += std::to_string(br.rating) + "* ";
            if (br.omnibusSubCount >= 2u) {
              badge += std::to_string(br.completedSubBookCount()) + "/" + std::to_string(br.omnibusSubCount) + " ";
            } else if (br.isFinished()) {
              badge += "DONE ";
            }
            badge += dur;
            x4c::drawIndexRow(renderer, pad, y, innerW, 40, static_cast<int>(i + 1),
                              br.title[0] != '\0' ? br.title : "Book", badge.c_str(), false, p, UI_10_FONT_ID,
                              SMALL_FONT_ID);
            y += 42;
          }
        }
        set("Back", nextBtn, "Prev", "Cards");
        break;
      }
      inkcards::StudyLog dispLog = studyLog;
      dispLog.rolloverToDay(effectiveDay());
      const bool useStudyLog = (dispLog.totalReviews > 0u);
      uint32_t studyPulse[7] = {};
      for (int d = 0; d < 7; ++d) {
        studyPulse[d] = useStudyLog ? dispLog.reviewsPerDay30[static_cast<size_t>(23 + d)] : globalStats.last7Days[d];
      }
      const uint32_t studyStreak = useStudyLog ? dispLog.streakDays : globalStats.maxStreak;
      const uint32_t cAgain = useStudyLog ? dispLog.gradeCounts[0] : globalStats.totalLapses;
      const uint32_t cHard = useStudyLog ? dispLog.gradeCounts[1] : globalStats.hardCount;
      const uint32_t cGood = useStudyLog ? dispLog.gradeCounts[2] : globalStats.goodCount;
      const uint32_t cEasy = useStudyLog ? dispLog.gradeCounts[3] : globalStats.easyCount;
      const uint32_t reviews = useStudyLog ? dispLog.totalReviews : (globalStats.totalReps + globalStats.totalLapses);
      const uint32_t retention =
          useStudyLog ? dispLog.retentionPercent()
                      : (reviews > 0u ? (globalStats.totalReps * 100u) / reviews : 0u);
      x4c::drawStatusBar(renderer, screenW, "STATS", "// CARDS", nullptr, "5/5", false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      x4c::drawPulsePair(renderer, pad, y, innerW, pulseH, "STUDY", studyStreak, studyPulse,
                         "READ", readingStats.streakDays, readPulse, p, SMALL_FONT_ID);
      y += pulseH + 14;
      x4c::drawCardFrame(renderer, pad, y, innerW, 92, p, false);
      renderer.drawText(UI_12_FONT_ID, pad + 14, y + 18,
                        (std::to_string(globalStats.totalDecks) + " decks  |  " +
                         std::to_string(globalStats.totalCards) + " cards")
                            .c_str(),
                        p.ink, EpdFontFamily::BOLD);
      const std::string retStr = reviews > 0u ? (std::to_string(retention) + "%") : "--";
      std::string kpiLine2 = "Streak: " + std::to_string(studyStreak) + "d   Ret: " + retStr +
                             "   Rev: " + std::to_string(reviews);
      if (useStudyLog && dispLog.totalStudySeconds >= 60u) {
        kpiLine2 += "   " + inkcards::ReadingStats::formatDuration(dispLog.totalStudySeconds / 60u);
      }
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 58, kpiLine2.c_str(), p.ink);
      y += 104;
      auto rowBar = [&](const char* label, uint32_t val) {
        if (y + 30 > maxBottomY) return;
        const std::string ltxt = std::string(label) + "  " + std::to_string(val);
        renderer.drawText(SMALL_FONT_ID, pad, y + 1, ltxt.c_str(), p.ink, EpdFontFamily::BOLD);
        x4c::drawSegmentedBar(renderer, pad + 118, y + 2, innerW - 118, 12, val, globalStats.totalCards, 14, p.ink);
        y += 30;
      };
      rowBar("DUE", globalStats.dueToday);
      rowBar("NEW", globalStats.newCards);
      rowBar("LEARN", globalStats.learning);
      rowBar("MASTER", globalStats.mastered);
      if (y + 38 < maxBottomY) {
        const uint32_t totB = cAgain + cHard + cGood + cEasy;
        const std::string rLbl = "RET  A" + std::to_string(cAgain) + " H" + std::to_string(cHard) +
                                 " G" + std::to_string(cGood) + " E" + std::to_string(cEasy);
        renderer.drawText(SMALL_FONT_ID, pad, y, rLbl.c_str(), p.ink, EpdFontFamily::BOLD);
        y += renderer.getLineHeight(SMALL_FONT_ID) + 2;
        renderer.drawRect(pad, y, innerW, 10, 1, p.ink);
        if (totB > 0u) {
          int cx = pad + 1;
          const int usable = innerW - 2;
          const int wA = static_cast<int>((static_cast<uint64_t>(usable) * cAgain) / totB);
          const int wH = static_cast<int>((static_cast<uint64_t>(usable) * cHard) / totB);
          const int wG = static_cast<int>((static_cast<uint64_t>(usable) * cGood) / totB);
          const int wE = std::max(0, usable - wA - wH - wG);
          if (wA > 0) { renderer.fillRect(cx, y + 1, wA, 8, p.ink); cx += wA; }
          if (wH > 0) { for (int dx = 0; dx < wH; dx += 3) renderer.fillRect(cx + dx, y + 1, 2, 8, p.ink); cx += wH; }
          if (wG > 0) { renderer.fillRect(cx, y + 3, wG, 4, p.ink); cx += wG; }
          if (wE > 0) { renderer.fillRect(cx, y + 1, wE, 2, p.ink); renderer.fillRect(cx, y + 7, wE, 2, p.ink); }
        }
        y += 16;
      }
      drawBarChart("7-DAY STUDY ACTIVITY", studyPulse);
      set("Back", "Next", "Prev", "Week");
      break;
    }
    case Screen::Modes: {
      x4c::drawStatusBar(renderer, screenW, "DECK", "// MODE",
                         (std::to_string(modeReadiness) + "% READY").c_str(), nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y, innerW, 134, p, false);
      y = y + 16;
      const auto tLines = renderer.wrappedText(UI_12_FONT_ID, deckTitle.c_str(), innerW - 28, 2);
      for (const auto& ln : tLines) {
        renderer.drawText(UI_12_FONT_ID, pad + 14, y, ln.c_str(), p.ink, EpdFontFamily::BOLD);
        y += renderer.getLineHeight(UI_12_FONT_ID);
      }
      const std::string meta = std::to_string(deck->cardCount()) + " cards  |  " + std::to_string(modeDueCount) +
                               " due  |  " + std::to_string(modeNewCount) + " new";
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 10, meta.c_str(), p.ink);
      y += 42;
      x4c::drawSegmentedBar(renderer, pad + 14, y, innerW - 28, 12, modeReadiness, 100u, 16, p.ink);
      y = x4c::kHeaderH + 174;
      if (!statusNotice.empty()) y = drawBlock(SMALL_FONT_ID, y, statusNotice, 1, maxBottomY);
      x4c::drawIndexRow(renderer, pad, y, innerW, 54, 1, "Study Due + New", "SEL", true, p, UI_10_FONT_ID,
                        SMALL_FONT_ID);
      y += 58;
      x4c::drawIndexRow(renderer, pad, y, innerW, 54, 2, "Multiple Choice Quiz", "QUIZ", false, p, UI_10_FONT_ID,
                        SMALL_FONT_ID);
      y += 58;
      x4c::drawIndexRow(renderer, pad, y, innerW, 54, 3, "True / False Rapid", "T/F", false, p, UI_10_FONT_ID,
                        SMALL_FONT_ID);
      y += 68;
      if (y + 20 < maxBottomY) {
        std::string optLine = "Side Dn: Options (" + std::to_string(modeFlaggedCount) + " flag, " +
                              std::to_string(modeWeakCount) + " weak";
        if (modeSuspendedCount > 0u) optLine += ", " + std::to_string(modeSuspendedCount) + " susp";
        optLine += ")";
        renderer.drawText(SMALL_FONT_ID, pad, y, optLine.c_str(), p.ink);
        y += renderer.getLineHeight(SMALL_FONT_ID) + 6;
      }
      if (y + 20 < maxBottomY) {
        const uint8_t linkedIdx = inkcards::linkedRefSheetForDeck(deckKey + " " + deckTitle);
        const std::string refLine = "Hold Sel: " + std::string(inkcards::refSheetShortBadge(linkedIdx)) + " (" +
                                    inkcards::refSheetTitle(linkedIdx) + ")";
        const std::string refShown = renderer.truncatedText(SMALL_FONT_ID, refLine.c_str(), innerW);
        renderer.drawText(SMALL_FONT_ID, pad, y, refShown.c_str(), p.ink);
      }
      set("Back", "Study", "Quiz", "T/F");
      break;
    }
    case Screen::Tools: {
      x4c::drawStatusBar(renderer, screenW, "DECK", "// OPTIONS", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const uint8_t linkedIdx = inkcards::linkedRefSheetForDeck(deckKey + " " + deckTitle);
      const int rowH = 44;
      const int rowStep = 46;
      x4c::drawIndexRow(renderer, pad, y, innerW, rowH, 1, "Reference Sheet",
                        inkcards::refSheetShortBadge(linkedIdx), toolsSel == 0, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += rowStep;
      x4c::drawIndexRow(renderer, pad, y, innerW, rowH, 2, "Cram Flagged Cards",
                        std::to_string(modeFlaggedCount).c_str(), toolsSel == 1, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += rowStep;
      x4c::drawIndexRow(renderer, pad, y, innerW, rowH, 3, "Cram Weak Cards",
                        std::to_string(modeWeakCount).c_str(), toolsSel == 2, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += rowStep;
      x4c::drawIndexRow(renderer, pad, y, innerW, rowH, 4, "Timed Mock Exam", "EXAM", toolsSel == 3, p, UI_10_FONT_ID,
                        SMALL_FONT_ID);
      y += rowStep;
      x4c::drawIndexRow(renderer, pad, y, innerW, rowH, 5, "Deck Settings",
                        std::to_string(config.dailyNewCap).c_str(), toolsSel == 4, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += rowStep;
      x4c::drawIndexRow(renderer, pad, y, innerW, rowH, 6, "Reset .rev Progress", "WARN", toolsSel == 5, p, UI_10_FONT_ID,
                        SMALL_FONT_ID);
      y += rowStep;
      x4c::drawIndexRow(renderer, pad, y, innerW, rowH, 7, "Unsuspend Cards",
                        std::to_string(modeSuspendedCount).c_str(), toolsSel == 6, p, UI_10_FONT_ID, SMALL_FONT_ID);
      renderer.drawText(SMALL_FONT_ID, pad, y + rowStep + 10, "Side Dn: Practice / Offline Day", p.ink);
      set("Back", "Open", "Up", "Down");
      break;
    }
    case Screen::Practice: {
      const bool offline = rtcToday() == 0u;
      x4c::drawStatusBar(renderer, screenW, "DECK", "// PRACTICE", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      y = drawBlock(UI_10_FONT_ID, y, "Study All leaves your schedule unchanged.", 3, maxBottomY);
      if (offline) {
        drawBlock(UI_10_FONT_ID, y + 32, "No clock. New Day advances your study date by one day.", 4, maxBottomY);
      }
      set("Back", "Study All", "", offline ? "New Day" : "");
      break;
    }
    case Screen::Settings: {
      x4c::drawStatusBar(renderer, screenW, "INKCARDS", "// SETTINGS", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawIndexRow(renderer, pad, y, innerW, 54, 1, "Daily New Cap", std::to_string(config.dailyNewCap).c_str(),
                        false, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 56;
      const uint16_t curCad = inkcards::SystemPrefs::cadenceTurns(refreshCadenceIdx);
      const std::string cadStr = curCad == 0u ? "OFF" : (std::to_string(curCad) + " FLIPS");
      x4c::drawIndexRow(renderer, pad, y, innerW, 54, 2, "Full Refresh Every", cadStr.c_str(), false, p, UI_10_FONT_ID,
                        SMALL_FONT_ID);
      y += 56;
      x4c::drawIndexRow(renderer, pad, y, innerW, 54, 3, "Flip Direction", flipDirectionLabel(config.flipDirection),
                        false, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 56;
      x4c::drawIndexRow(renderer, pad, y, innerW, 54, 4, "Deck Shuffle (Side Next)",
                        deckShuffle ? "ON" : "OFF", false, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 56;
      x4c::drawIndexRow(renderer, pad, y, innerW, 54, 5, "Auto-Suspend Leeches (Hold Side Dn)",
                        config.autoSuspendLeeches ? "ON" : "OFF", false, p, UI_10_FONT_ID, SMALL_FONT_ID);
      set("Save", "New+", "Refr+", "Flip");
      break;
    }
    case Screen::ConfirmReset: {
      x4c::drawStatusBar(renderer, screenW, "RESET", "// CONFIRM", "WARN", nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y + 40, innerW, 170, p, true);
      renderer.drawCenteredText(UI_12_FONT_ID, y + 70, "Reset Progress?", p.ink, EpdFontFamily::BOLD);
      const auto wl = renderer.wrappedText(SMALL_FONT_ID,
                                           (std::string("Delete saved .rev history for \"") + deckTitle + "\"? Your .deck stays.").c_str(),
                                           innerW - 40, 3);
      int wy = y + 114;
      for (const auto& ln : wl) {
        renderer.drawCenteredText(SMALL_FONT_ID, wy, ln.c_str(), p.ink);
        wy += renderer.getLineHeight(SMALL_FONT_ID) + 2;
      }
      set("Cancel", "Reset", "", "");
      break;
    }
    case Screen::Front:
    case Screen::Back: {
      std::string pill = session && session->isFlaggedOnly()
                             ? "CRAM"
                             : (session && session->isWeakOnly()
                                    ? "WEAK"
                                    : (session && session->currentIsNew() ? "NEW" : "STUDY"));
      std::string rightTxt;
      if (session) {
        const auto st = session->stats();
        rightTxt = std::to_string(st.remaining) + " LEFT";
      }
      x4c::drawStatusBar(renderer, screenW, "STUDY", "// CARD", pill.c_str(),
                         rightTxt.empty() ? nullptr : rightTxt.c_str(), false, 0u, p, UI_10_FONT_ID, SMALL_FONT_ID);
      const std::string clozePrompt = cloze.hasCloze ? cloze.maskedPrompt : card.front;
      const std::string clozeAnswer = cloze.hasCloze ? cloze.answerText : card.back;
      const std::string& prompt = cardReversed ? clozeAnswer : clozePrompt;
      const std::string& answer = cardReversed ? clozePrompt : clozeAnswer;

      const int cardH = screen == Screen::Front ? std::min(340, maxBottomY - y - 48) : std::min(220, (maxBottomY - y) / 2 - 12);
      x4c::drawCardFrame(renderer, pad, y, innerW, cardH, p, false);
      int py = y + 18;
      const uint32_t curId = session ? session->currentCardId() : 0u;
      const auto* curRec = session ? store.find(curId) : nullptr;
      const bool curFlagged = store.isFlagged(curId);
      const bool curLeech = (curRec != nullptr) && inkcards::ReviewStore::isLeech(*curRec);
      if (curFlagged || curLeech) {
        int bx = pad + 14;
        if (curFlagged) {
          bx += x4c::drawPillTag(renderer, SMALL_FONT_ID, bx, py, "FLAGGED", p.ink, p.bg, 6, 2) + 8;
        }
        if (curLeech) {
          (void)x4c::drawPillTag(renderer, SMALL_FONT_ID, bx, py, "LEECH", p.ink, p.bg, 6, 2);
        }
        py += renderer.getLineHeight(SMALL_FONT_ID) + 12;
      }
      for (const auto& ln : renderer.wrappedText(UI_12_FONT_ID, prompt.c_str(), innerW - 32, 7)) {
        if (py + renderer.getLineHeight(UI_12_FONT_ID) > y + cardH - 12) break;
        renderer.drawText(UI_12_FONT_ID, pad + 16, py, ln.c_str(), p.ink, EpdFontFamily::BOLD);
        py += renderer.getLineHeight(UI_12_FONT_ID);
      }

      if (screen == Screen::Front) {
        const bool canHint = hasSingleHint(card.hint);
        if (canHint && hintShown) {
          y += cardH + 16;
          drawBlock(UI_10_FONT_ID, y, "Hint: " + trimAscii(card.hint), 3, maxBottomY);
        }
        set(canHint ? (hintShown ? "Hide" : "Hint") : "Show", "Show", "Show", "Show");
        break;
      }

      y += cardH + 16;
      const int ansH = std::max(120, maxBottomY - y - 10);
      x4c::drawCardFrame(renderer, pad, y, innerW, ansH, p, true);
      int ay = y + 16;
      x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 14, ay, "ANSWER", p.ink, p.bg, 7, 2);
      ay += renderer.getLineHeight(SMALL_FONT_ID) + 12;
      const std::string* fields[] = {&card.pinyin, &answer, &card.example, &card.notes};
      for (const std::string* field : fields) {
        if (field->empty()) continue;
        const int fid = (field == &answer) ? UI_12_FONT_ID : UI_10_FONT_ID;
        const auto sty = (field == &answer) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
        for (const auto& ln : renderer.wrappedText(fid, field->c_str(), innerW - 32, 4)) {
          if (ay + renderer.getLineHeight(fid) > y + ansH - 12) break;
          renderer.drawText(fid, pad + 16, ay, ln.c_str(), p.ink, sty);
          ay += renderer.getLineHeight(fid);
        }
        ay += 6;
      }
      static std::string gradeLbl[4];
      if (!practiceMode && session && session->hasCurrent()) {
        const auto* curSched = store.find(session->currentCardId());
        const inkcards::CardSchedule baseSched = curSched ? *curSched : inkcards::CardSchedule{};
        uint16_t iv[4] = {};
        inkcards::sm2PreviewIntervals(baseSched, iv);
        gradeLbl[0] = "Ag " + inkcards::formatIntervalCompact(iv[0]);
        gradeLbl[1] = "Hd " + inkcards::formatIntervalCompact(iv[1]);
        gradeLbl[2] = "Gd " + inkcards::formatIntervalCompact(iv[2]);
        gradeLbl[3] = "Es " + inkcards::formatIntervalCompact(iv[3]);
        set(gradeLbl[0].c_str(), gradeLbl[1].c_str(), gradeLbl[2].c_str(), gradeLbl[3].c_str());
      } else {
        set("Again", "Hard", "Good", "Easy");
      }
      break;
    }
    case Screen::Question:
    case Screen::Feedback: {
      const std::string qCount = std::to_string(pos + 1) + "/" + std::to_string(queue.size());
      x4c::drawStatusBar(renderer, screenW, "QUIZ", "// ACTIVE", qCount.c_str(), nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const std::string qPrompt = cloze.hasCloze ? cloze.maskedPrompt : card.front;
      y = drawBlock(UI_12_FONT_ID, y, qPrompt, 5, maxBottomY);
      const bool done = screen == Screen::Feedback;
      if (mode == Mode::Choice) {
        for (int i = 0; i < 4; ++i) {
          const bool sel = done && i == correct;
          const std::string tag = done ? (i == correct ? "OK" : (i == chosen ? "YOU" : "")) : "";
          const int rowH = 54;
          if (y + rowH > maxBottomY) break;
          x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, options[i].c_str(),
                            tag.empty() ? nullptr : tag.c_str(), sel, p, UI_10_FONT_ID, SMALL_FONT_ID);
          y += rowH + 6;
        }
        set("A", "B", "C", "D");
      } else {
        x4c::drawCardFrame(renderer, pad, y + 12, innerW, 120, p, false);
        renderer.drawCenteredText(UI_12_FONT_ID, y + 54, (options[0] + " ?").c_str(), p.ink, EpdFontFamily::BOLD);
        y += 148;
        set("True", "False", "", "");
      }
      if (done) {
        x4c::drawPillTag(renderer, UI_10_FONT_ID, pad, y + 6, chosen == correct ? "CORRECT" : "WRONG", p.ink, p.bg, 8, 3);
        y += 40;
        if (mode == Mode::TrueFalse && correct == 1) {
          const std::string qAns =
              (cloze.hasCloze && !trimAscii(cloze.answerText).empty()) ? cloze.answerText : card.back;
          y = drawBlock(UI_10_FONT_ID, y, "Answer: " + qAns, 2, maxBottomY);
        }
        if (!card.notes.empty()) drawBlock(SMALL_FONT_ID, y, card.notes, 3, maxBottomY);
        set("Next", "Next", "Next", "Next");
      }
      break;
    }
    case Screen::Exam: {
      const uint32_t nowSec = examSeconds();
      const uint32_t rem = exam.remainingSeconds(nowSec);
      const std::string tStr = std::to_string(rem / 60u) + ":" + (rem % 60u < 10u ? "0" : "") + std::to_string(rem % 60u);
      const std::string qBadge = std::to_string(pos + 1) + "/" + std::to_string(queue.size());
      x4c::drawStatusBar(renderer, screenW, "EXAM", "// TIMED", qBadge.c_str(), tStr.c_str(), false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      x4c::drawSegmentedBar(renderer, pad, y, innerW, 12, rem, exam.limitSeconds(), 20, p.ink);
      y += 28;
      const std::string exPrompt = cloze.hasCloze ? cloze.maskedPrompt : card.front;
      y = drawBlock(UI_12_FONT_ID, y, exPrompt, 5, maxBottomY);
      for (int i = 0; i < 4; ++i) {
        const int rowH = 54;
        if (y + rowH > maxBottomY) break;
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, options[i].c_str(), nullptr, false, p, UI_10_FONT_ID,
                          SMALL_FONT_ID);
        y += rowH + 6;
      }
      set("A", "B", "C", "D");
      break;
    }
    case Screen::ExamSummary: {
      const uint32_t nowSec = examSeconds();
      x4c::drawStatusBar(renderer, screenW, "EXAM", "// COMPLETE", (std::to_string(exam.scorePercent()) + "%").c_str(),
                         nullptr, false, 0u, p, UI_10_FONT_ID, SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y + 20, innerW, 190, p, true);
      renderer.drawCenteredText(UI_12_FONT_ID, y + 50, ("SCORE: " + std::to_string(exam.scorePercent()) + "%").c_str(),
                                p.ink, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, y + 96,
                                (std::to_string(exam.correctCount()) + "/" + std::to_string(exam.totalQuestions()) +
                                 "  |  " + std::to_string(exam.avgSecPerQuestion(nowSec)) + "s/q")
                                    .c_str(),
                                p.ink);
      renderer.drawCenteredText(SMALL_FONT_ID, y + 132,
                                ("UNANSWERED: " + std::to_string(exam.totalQuestions() - exam.answeredCount())).c_str(),
                                p.ink);
      x4c::drawSegmentedBar(renderer, pad + 24, y + 162, innerW - 48, 12, exam.scorePercent(), 100u, 16, p.ink);
      set("Done", missed.empty() ? "" : "Mistakes", "", "");
      break;
    }
    case Screen::SessionSummary: {
      const uint32_t acc = sessionReviewed > 0u ? (sessionGoodCount * 100u) / sessionReviewed : 0u;
      x4c::drawStatusBar(renderer, screenW, "SESSION", "// SUMMARY", "DONE", nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y + 20, innerW, 190, p, true);
      renderer.drawCenteredText(UI_12_FONT_ID, y + 50, ("+" + std::to_string(sessionReviewed) + " REVIEWED").c_str(),
                                p.ink, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, y + 96, ("ACCURACY: " + std::to_string(acc) + "%").c_str(), p.ink);
      renderer.drawCenteredText(SMALL_FONT_ID, y + 132, ("READINESS: " + std::to_string(modeReadiness) + "%").c_str(),
                                p.ink);
      x4c::drawSegmentedBar(renderer, pad + 24, y + 162, innerW - 48, 12, acc, 100u, 16, p.ink);
      set("Done", "Done", "Done", "Done");
      break;
    }
    case Screen::Results:
      x4c::drawStatusBar(renderer, screenW, "QUIZ", "// RESULTS", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y + 30, innerW, 150, p, true);
      renderer.drawCenteredText(UI_12_FONT_ID, y + 66,
                                ("SCORE: " + std::to_string(score) + " / " + std::to_string(queue.size())).c_str(), p.ink,
                                EpdFontFamily::BOLD);
      x4c::drawSegmentedBar(renderer, pad + 24, y + 124, innerW - 48, 12, static_cast<uint32_t>(score),
                            static_cast<uint32_t>(queue.size()), 12, p.ink);
      set("Done", missed.empty() ? "" : "Missed", "", "");
      break;
    case Screen::RefSheet:
      break;
    case Screen::Message:
      x4c::drawStatusBar(renderer, screenW, "INKCARDS", "// NOTICE", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      x4c::drawCardFrame(renderer, pad, y + 40, innerW, 160, p, false);
      drawBlock(UI_10_FONT_ID, y + 70, message, 4, maxBottomY);
      set("OK", "OK", "OK", "OK");
      break;
  }

  x4c::drawFooterBar(renderer, screenW, screenH, footerH, hint, p, SMALL_FONT_ID);
  const uint16_t cfgCad = inkcards::SystemPrefs::cadenceTurns(refreshCadenceIdx);
  const int refreshEvery = static_cast<int>(cfgCad);
  const bool themeChanged = (lastRenderedThemeId != 0xFFu && lastRenderedThemeId != uiThemeId);
  const bool statsTabChanged = (screen == Screen::Stats && lastRenderedStatsTab != 0xFFu && lastRenderedStatsTab != statsTab);
  lastRenderedThemeId = uiThemeId;
  lastRenderedStatsTab = (screen == Screen::Stats) ? statsTab : 0xFFu;
  if ((refreshEvery > 0 && flipsSinceFullRefresh >= refreshEvery) || themeChanged || statsTabChanged) {
    flipsSinceFullRefresh = 0;
    x4c::noteDisplayRefresh(true);
    renderer.displayBuffer((themeChanged || statsTabChanged) ? HalDisplay::HALF_REFRESH : HalDisplay::FULL_REFRESH);
  } else {
    ++flipsSinceFullRefresh;
    x4c::noteDisplayRefresh(false);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}
