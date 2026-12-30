#include "ReaderActivity.h"

#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalClock.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <BookLedger.h>
#include <HighScoreStore.h>
#include <ReadingStats.h>
#include <TimeUtil.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "EpubReaderActivity.h"
#include "ReaderUtils.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "XtcReaderActivity.h"
#include "activities/RenderLock.h"
#include "activities/X4cTheme.h"
#include "fontIds.h"
#include "sync/ReadingSessionLog.h"
#include "util/PluginEvents.h"

ReaderActivity::ReaderActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput,
                               std::string bookPath, const bool allowFastInitialRefresh)
    : Activity(name, renderer, mappedInput), bookPath(std::move(bookPath)) {
  if (allowFastInitialRefresh) {
    const int refreshFrequency = SETTINGS.getRefreshFrequency();
    pagesUntilFullRefresh = refreshFrequency > 1 ? refreshFrequency : 2;
  }
}

std::unique_ptr<ReaderActivity> ReaderActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                       std::string path, const bool allowFastInitialRefresh) {
  // ActivityManager requires heap ownership; each branch allocates exactly one screen-lifetime object.
  std::unique_ptr<ReaderActivity> activity;
  if (FsHelpers::hasXtcExtension(path)) {
    activity = makeUniqueNoThrow<XtcReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
  } else {
    activity = makeUniqueNoThrow<EpubReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
  }

  if (!activity) {
    LOG_ERR("READER", "OOM: reader activity");
  }
  return activity;
}

void ReaderActivity::applyInitialOrientation() { ReaderUtils::applyOrientation(renderer, SETTINGS.orientation); }

void ReaderActivity::disableFastInitialRefresh() { pagesUntilFullRefresh = 0; }

namespace {
constexpr char kReadingStatsPath[] = "/inkcards/state/reading_stats.rev";
constexpr char kReadingStatsBak[] = "/inkcards/state/reading_stats.rev.bak";
constexpr char kReadingStatsTmp[] = "/inkcards/state/reading_stats.rev.tmp";
constexpr char kBookLedgerPath[] = "/inkcards/state/books_stats.rev";
constexpr char kBookLedgerBak[] = "/inkcards/state/books_stats.rev.bak";
constexpr char kBookLedgerTmp[] = "/inkcards/state/books_stats.rev.tmp";
constexpr char kHighlightsPath[] = "/sync/highlights.md";
constexpr char kHighlightsBak[] = "/sync/highlights.md.bak";
constexpr char kHighlightsTmp[] = "/sync/highlights.md.tmp";

bool isSystemDocPath(const std::string& path) {
  return path.rfind("/inkcards/docs/", 0) == 0 || path.rfind("/MorningEdition/", 0) == 0;
}

uint32_t s_readStartMs = 0u;
uint32_t s_readSessionPages = 0u;
int32_t s_readStartBp = -1;
bool s_focusMode = false;
uint32_t s_hlBannerUntilMs = 0u;
uint32_t s_focusBannerUntilMs = 0u;
uint32_t s_lastHlUndoUntilMs = 0u;
const char* s_hlPillText = "SAVED";
std::string s_lastHlEntry;
uint8_t s_readerThemeId = 1u;
uint8_t s_readerLastThemeId = 0xFFu;

uint8_t loadReaderThemeId() {
  const char* const kPaths[2] = {"/games/highscores.sav", "/games/highscores.sav.bak"};
  for (const char* path : kPaths) {
    HalFile tf;
    if (Storage.exists(path) && Storage.openFileForRead("RDR", path, tf) && tf) {
      const size_t sz = tf.size();
      if (sz == games::HighScoreData::kTotalSize) {
        uint8_t buf[games::HighScoreData::kTotalSize] = {};
        if (tf.read(buf, sz) == static_cast<int>(sz)) {
          games::HighScoreData hs;
          if (hs.deserialize(buf, sz)) {
            tf = HalFile{};
            return hs.themeId;
          }
        }
      }
    }
    tf = HalFile{};
  }
  return 1u;
}

bool undoLastQuickHighlight() {
  const char* readPath = Storage.exists(kHighlightsPath) ? kHighlightsPath
                         : (Storage.exists(kHighlightsBak) ? kHighlightsBak : nullptr);
  if (s_lastHlEntry.empty() || readPath == nullptr) return false;
  if (powerManager.getBatteryPercentage() < 10u) return false;
  HalFile rf;
  if (!Storage.openFileForRead("HL", readPath, rf) || !rf) {
    rf = HalFile{};
    return false;
  }
  const size_t sz = rf.size();
  if (sz == 0u || sz > 32768u || sz < s_lastHlEntry.size()) {
    rf = HalFile{};
    return false;
  }
  std::string existing(sz, '\0');
  const int got = rf.read(existing.data(), sz);
  rf = HalFile{};
  if (got != static_cast<int>(sz)) return false;
  if (existing.compare(existing.size() - s_lastHlEntry.size(), s_lastHlEntry.size(), s_lastHlEntry) != 0) {
    return false;
  }
  existing.resize(existing.size() - s_lastHlEntry.size());
  HalFile wf;
  if (!Storage.openFileForWrite("HL", kHighlightsTmp, wf) || !wf) {
    wf = HalFile{};
    return false;
  }
  const size_t wrote = existing.empty() ? 0u : wf.write(existing.data(), existing.size());
  wf = HalFile{};
  if (wrote != existing.size()) {
    Storage.remove(kHighlightsTmp);
    return false;
  }
  bool rotatedBak = false;
  if (Storage.exists(kHighlightsPath)) {
    rotatedBak = Storage.replaceFile(kHighlightsPath, kHighlightsBak);
  }
  if (!Storage.replaceFile(kHighlightsTmp, kHighlightsPath)) {
    if (rotatedBak) (void)Storage.replaceFile(kHighlightsBak, kHighlightsPath);
    Storage.remove(kHighlightsTmp);
    return false;
  }
  s_lastHlEntry.clear();
  s_lastHlUndoUntilMs = 0u;
  s_hlPillText = "HL UNDONE";
  s_hlBannerUntilMs = millis() + 2200u;
  return true;
}

bool appendQuickHighlight(const char* title, int pct, uint32_t sessionMins) {
  if (powerManager.getBatteryPercentage() < 10u) {
    s_hlPillText = "LOW BATT";
    s_hlBannerUntilMs = millis() + 2200u;
    return false;
  }
  Storage.mkdir("/sync");
  const std::string dur = inkcards::ReadingStats::formatDuration(sessionMins);
  const std::string entry = "- **" + std::string(title && title[0] != '\0' ? title : "Book") + "** (" +
                            std::to_string(std::max(0, pct)) + "%" + (dur.empty() ? "" : (", " + dur)) + ")\n";
  const char* existingPath = Storage.exists(kHighlightsPath) ? kHighlightsPath
                             : (Storage.exists(kHighlightsBak) ? kHighlightsBak : nullptr);
  const bool hasExisting = (existingPath != nullptr);
  size_t existingSz = 0u;
  if (hasExisting) {
    HalFile rf;
    if (!Storage.openFileForRead("HL", existingPath, rf) || !rf) {
      rf = HalFile{};
      return false;
    }
    existingSz = rf.size();
    rf = HalFile{};
    if (existingSz > 32768u) {
      LOG_ERR("HL", "highlights.md exceeds 32KB cap (%u B); skipping write", static_cast<unsigned>(existingSz));
      return false;
    }
  }
  if (existingSz + 1u + entry.size() > 32768u && existingSz + entry.size() > 32768u) {
    s_hlPillText = "HL FULL";
    s_hlBannerUntilMs = millis() + 2200u;
    LOG_ERR("HL", "highlights.md would exceed 32KB cap; skipping write");
    return false;
  }
  HalFile wf;
  if (!Storage.openFileForWrite("HL", kHighlightsTmp, wf) || !wf) {
    wf = HalFile{};
    return false;
  }
  // Stream-copy existing highlights in 256 B chunks (zero 32 KB heap spike).
  bool copyOk = true;
  uint8_t lastByte = '\n';
  size_t copied = 0u;
  if (hasExisting && existingSz > 0u) {
    HalFile rf;
    if (!Storage.openFileForRead("HL", existingPath, rf) || !rf) {
      rf = HalFile{};
      wf = HalFile{};
      Storage.remove(kHighlightsTmp);
      return false;
    }
    uint8_t chunk[256] = {};
    while (copied < existingSz) {
      const size_t want = std::min(sizeof(chunk), existingSz - copied);
      const int got = rf.read(chunk, want);
      if (got <= 0) {
        copyOk = false;
        break;
      }
      if (wf.write(chunk, static_cast<size_t>(got)) != static_cast<size_t>(got)) {
        copyOk = false;
        break;
      }
      lastByte = chunk[got - 1];
      copied += static_cast<size_t>(got);
    }
    rf = HalFile{};
  }
  if (!copyOk || copied != existingSz) {
    wf = HalFile{};
    Storage.remove(kHighlightsTmp);
    return false;
  }
  const bool needNl = (existingSz > 0u && lastByte != '\n');
  if (existingSz + (needNl ? 1u : 0u) + entry.size() > 32768u) {
    wf = HalFile{};
    Storage.remove(kHighlightsTmp);
    s_hlPillText = "HL FULL";
    s_hlBannerUntilMs = millis() + 2200u;
    return false;
  }
  bool writeOk = true;
  if (needNl) {
    const char nl = '\n';
    writeOk = (wf.write(&nl, 1u) == 1u);
  }
  if (writeOk) {
    writeOk = (wf.write(entry.data(), entry.size()) == entry.size());
  }
  wf = HalFile{};
  if (!writeOk) {
    Storage.remove(kHighlightsTmp);
    return false;
  }
  bool rotatedBak = false;
  if (Storage.exists(kHighlightsPath)) {
    rotatedBak = Storage.replaceFile(kHighlightsPath, kHighlightsBak);
  }
  if (!Storage.replaceFile(kHighlightsTmp, kHighlightsPath)) {
    if (rotatedBak) (void)Storage.replaceFile(kHighlightsBak, kHighlightsPath);
    Storage.remove(kHighlightsTmp);
    return false;
  }
  s_lastHlEntry = entry;
  s_lastHlUndoUntilMs = millis() + 4000u;
  s_hlPillText = "SAVED";
  s_hlBannerUntilMs = millis() + 2500u;
  return true;
}

class ReaderStatsWriter final : public inkcards::ByteWriter {
 public:
  HalFile file;
  bool ok = true;
  size_t write(const void* src, size_t n) override {
    if (!file) {
      ok = false;
      return 0u;
    }
    const size_t done = file.write(src, n);
    ok = ok && (done == n);
    return done;
  }
};

class ReaderStatsReader final : public inkcards::ByteReader {
 public:
  HalFile file;
  bool seek(uint32_t pos) override { return file && pos <= size() && file.seek(pos); }
  uint32_t position() const override { return file ? file.position() : 0u; }
  uint32_t size() const override { return file ? const_cast<HalFile&>(file).size() : 0u; }
  size_t read(void* dst, size_t n) override {
    if (!file) return 0u;
    const int got = file.read(dst, n);
    return got > 0 ? static_cast<size_t>(got) : 0u;
  }
};

uint32_t readerTodayDay() {
  struct tm local = {};
  if (!halClock.localTime(local) || local.tm_year < 120) return 0u;
  int64_t y = local.tm_year + 1900;
  const unsigned m = static_cast<unsigned>(local.tm_mon + 1);
  const unsigned d = static_cast<unsigned>(local.tm_mday);
  y -= (m <= 2);
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int64_t days = era * 146097 + static_cast<int64_t>(doe) - 719468;
  return days > 0 ? inkcards::dayNumber(static_cast<uint64_t>(days) * inkcards::kSecondsPerDay, 0) : 0u;
}

void drawSessionSnapshot(const GfxRenderer& renderer, const inkcards::ReadingStats& st, uint32_t sessionMins) {
  const auto p = x4c::makePalette(s_readerThemeId);
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int cw = std::min(360, w - 40);
  const int ch = 224;
  const int cx = (w - cw) / 2;
  const int cy = (h - ch) / 2;
  renderer.clearScreen(p.bgByte);
  x4c::drawCardFrame(renderer, cx, cy, cw, ch, p, true);
  x4c::drawPillTag(renderer, SMALL_FONT_ID, cx + 16, cy + 16, "SESSION COMPLETE", p.ink, p.bg, 7, 2);
  const std::string dur = inkcards::ReadingStats::formatDuration(sessionMins);
  const std::string plus = "+" + (dur.empty() ? std::string("2m") : dur);
  renderer.drawText(UI_12_FONT_ID, cx + 16, cy + 50, plus.c_str(), p.ink, EpdFontFamily::BOLD);
  const std::string stLbl = std::to_string(st.streakDays) + "D STREAK";
  const int sw = renderer.getTextWidth(SMALL_FONT_ID, stLbl.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, cx + cw - sw - 16, cy + 58, stLbl.c_str(), p.ink, EpdFontFamily::BOLD);
  const std::string wmy = "W " + std::to_string(st.weeklyMinutes()) + "m   M " +
                          std::to_string(st.monthlyMinutes) + "m   Y " +
                          std::to_string(st.yearlyMinutesSum()) + "m";
  renderer.drawText(SMALL_FONT_ID, cx + 16, cy + 98, wmy.c_str(), p.ink, EpdFontFamily::BOLD);
  const std::string gLbl = "GOAL " + std::to_string(st.todayMinutes) + "/" +
                           std::to_string(st.dailyGoalMinutes >= 60u ? st.dailyGoalMinutes : 60u) + "m (" +
                           std::to_string(st.goalProgressPercent()) + "%)";
  renderer.drawText(SMALL_FONT_ID, cx + 16, cy + 132, gLbl.c_str(), p.ink);
  x4c::drawSegmentedBar(renderer, cx + 16, cy + 158, cw - 32, 14, st.todayMinutes,
                        st.dailyGoalMinutes >= 60u ? st.dailyGoalMinutes : 60u, 14, p.ink);
  const std::string foot = "TODAY " + std::to_string(st.todayPages) + "P  |  ALL " + std::to_string(st.totalPages) + "P";
  renderer.drawText(SMALL_FONT_ID, cx + 16, cy + 186, foot.c_str(), p.ink);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

uint32_t flushReadingStats(const char* path, const char* title, uint8_t pct,
                           inkcards::ReadingStats* outStats = nullptr, bool* outValid = nullptr) {
  if (outValid != nullptr) *outValid = false;
  const uint32_t pages = s_readSessionPages;
  const uint32_t elapsedMs = s_readStartMs > 0u ? (millis() - s_readStartMs) : 0u;
  const uint32_t seconds = elapsedMs / 1000u;
  s_readSessionPages = 0u;
  s_readStartMs = 0u;
  if (pages == 0u && seconds < 15u) return 0u;
  if (powerManager.getBatteryPercentage() < 10u) return 0u;

  Storage.mkdir("/inkcards");
  Storage.mkdir("/inkcards/state");

  inkcards::ReadingStats st;
  ReaderStatsReader pr;
  ReaderStatsReader bk;
  const bool hasPr = Storage.exists(kReadingStatsPath) && Storage.openFileForRead("RDST", kReadingStatsPath, pr.file) && pr.file;
  const bool hasBk = Storage.exists(kReadingStatsBak) && Storage.openFileForRead("RDST", kReadingStatsBak, bk.file) && bk.file;
  if (hasPr || hasBk) {
    bool usedBk = false;
    if (hasPr) {
      (void)inkcards::ReadingStats::loadWithBackup(pr, hasBk ? &bk : nullptr, st, usedBk);
    } else if (hasBk) {
      (void)st.load(bk);
    }
  }
  pr.file = HalFile{};
  bk.file = HalFile{};

  const uint32_t rtcDay = readerTodayDay();
  const uint32_t effDay = st.resolveEffectiveDay(rtcDay);
  if (rtcDay >= 10000u && rtcDay > st.lastKnownEpochDay) st.lastKnownEpochDay = rtcDay;

  inkcards::BookLedger ledger;
  ReaderStatsReader lpr;
  ReaderStatsReader lbk;
  const bool hasLp = Storage.exists(kBookLedgerPath) && Storage.openFileForRead("BKLD", kBookLedgerPath, lpr.file) && lpr.file;
  const bool hasLb = Storage.exists(kBookLedgerBak) && Storage.openFileForRead("BKLD", kBookLedgerBak, lbk.file) && lbk.file;
  if (hasLp || hasLb) {
    bool usedBk = false;
    if (hasLp) {
      (void)inkcards::BookLedger::loadWithBackup(lpr, hasLb ? &lbk : nullptr, ledger, usedBk);
    } else if (hasLb) {
      (void)ledger.load(lbk);
    }
  }
  lpr.file = HalFile{};
  lbk.file = HalFile{};

  // Optional omnibus sub-book override sidecar: /inkcards/omnibus/<hex_hash>.breaks containing integer 2..16
  auto loadOmnibusSubCount = [](uint32_t hash) -> uint8_t {
    char p[64];
    snprintf(p, sizeof(p), "/inkcards/omnibus/%08x.breaks", static_cast<unsigned>(hash));
    if (!Storage.exists(p)) return 0u;
    HalFile f;
    if (!Storage.openFileForRead("OMNI", p, f) || !f) {
      f = HalFile{};
      return 0u;
    }
    char buf[16] = {};
    const int got = f.read(buf, sizeof(buf) - 1u);
    f = HalFile{};
    if (got <= 0) return 0u;
    const int val = atoi(buf);
    if (val < 2) return 0u;
    return static_cast<uint8_t>(val > inkcards::kMaxOmnibusSubBooks ? inkcards::kMaxOmnibusSubBooks : val);
  };
  const bool finished = pct >= 99u;
  const uint32_t bookHash = inkcards::BookLedger::computeBookHash(path ? path : "", title ? title : "");
  const uint8_t omniSubCount = (bookHash != 0u) ? loadOmnibusSubCount(bookHash) : 0u;
  uint8_t newlySubFinished = 0u;
  if (omniSubCount >= 2u) {
    newlySubFinished = ledger.syncOmnibusProgress(bookHash, title, effDay, pct, omniSubCount);
    (void)ledger.recordSession(bookHash, title, pages, seconds, effDay, pct, false);
  }
  const bool newlyFinished =
      (bookHash != 0u && omniSubCount < 2u) &&
      ledger.recordSession(bookHash, title, pages, seconds, effDay, pct, finished);

  // Reconcile booksFinished directly against BookLedger when bookHash is valid.
  st.recordSessionSeconds(effDay, pages, seconds, title, pct, bookHash == 0u ? finished : false);
  if (bookHash != 0u) {
    const size_t credits = ledger.totalFinishedCredits();
    st.booksFinished = static_cast<uint16_t>(credits > 0xFFFFu ? 0xFFFFu : credits);
    if (newlySubFinished > 0u || newlyFinished) {
      st.lastFinishedBookHash = bookHash;
    }
  }
  if (outStats != nullptr) *outStats = st;
  if (outValid != nullptr) *outValid = true;

  // Atomic commit: books_stats.rev (BKLD v1)
  if (bookHash != 0u) {
    ReaderStatsWriter lwr;
    if (Storage.openFileForWrite("BKLD", kBookLedgerTmp, lwr.file) && lwr.file) {
      const bool lsaved = ledger.save(lwr) && lwr.ok;
      lwr.file = HalFile{};
      if (lsaved) {
        ReaderStatsReader lvf;
        const bool lok = Storage.openFileForRead("BKLD", kBookLedgerTmp, lvf.file) && lvf.file &&
                         inkcards::BookLedger::verifyCrc(lvf);
        lvf.file = HalFile{};
        if (lok) {
          bool rot = false;
          if (Storage.exists(kBookLedgerPath)) rot = Storage.replaceFile(kBookLedgerPath, kBookLedgerBak);
          if (!Storage.replaceFile(kBookLedgerTmp, kBookLedgerPath)) {
            if (rot) (void)Storage.replaceFile(kBookLedgerBak, kBookLedgerPath);
            Storage.remove(kBookLedgerTmp);
          }
        } else {
          Storage.remove(kBookLedgerTmp);
        }
      } else {
        Storage.remove(kBookLedgerTmp);
      }
    } else {
      lwr.file = HalFile{};
    }
  }

  // Atomic commit: reading_stats.rev (RDST v3)
  ReaderStatsWriter wr;
  if (!Storage.openFileForWrite("RDST", kReadingStatsTmp, wr.file) || !wr.file) {
    wr.file = HalFile{};
    return st.streakDays;
  }
  const bool saved = st.save(wr) && wr.ok;
  wr.file = HalFile{};
  if (!saved) {
    Storage.remove(kReadingStatsTmp);
    return st.streakDays;
  }
  ReaderStatsReader vf;
  const bool ok = Storage.openFileForRead("RDST", kReadingStatsTmp, vf.file) && vf.file &&
                  inkcards::ReadingStats::verifyCrc(vf);
  vf.file = HalFile{};
  if (!ok) {
    Storage.remove(kReadingStatsTmp);
    return st.streakDays;
  }
  bool rotatedBak = false;
  if (Storage.exists(kReadingStatsPath)) {
    rotatedBak = Storage.replaceFile(kReadingStatsPath, kReadingStatsBak);
  }
  if (!Storage.replaceFile(kReadingStatsTmp, kReadingStatsPath)) {
    if (rotatedBak) (void)Storage.replaceFile(kReadingStatsBak, kReadingStatsPath);
    Storage.remove(kReadingStatsTmp);
  }
  return st.streakDays;
}
}  // namespace

bool x4cIsReaderNightInk() { return s_readerThemeId == 1u; }

int x4cReaderHeaderReservedPx(const GfxRenderer& renderer) {
  return renderer.getLineHeight(SMALL_FONT_ID) + 12;
}

// Drawn inside EpubReaderActivity::renderBook() before its single displayBuffer() present
// so page turns never double-flash on e-ink. The body viewport reserves x4cReaderHeaderReservedPx()
// at the top so glyphs can never collide with this pill at any font size or margin.
void x4cDrawReaderHudPill(const GfxRenderer& renderer, int curBpRaw) {
  if (s_readStartBp < 0 && curBpRaw >= 0) s_readStartBp = curBpRaw;
  const uint32_t nowMs = millis();
  const bool showFocusAck = s_focusBannerUntilMs != 0u && static_cast<int32_t>(s_focusBannerUntilMs - nowMs) > 0;
  const bool showHlAck = s_hlBannerUntilMs != 0u && static_cast<int32_t>(s_hlBannerUntilMs - nowMs) > 0;
  if (showFocusAck || showHlAck || (!s_focusMode && s_readStartMs != 0u)) {
    std::string pill;
    if (showFocusAck) {
      pill = s_focusMode ? "FOCUS ON" : "FOCUS OFF";
    } else if (showHlAck) {
      pill = s_hlPillText;
    } else {
      const uint32_t elapsedSec = (nowMs - s_readStartMs) / 1000u;
      const uint32_t elapsedMins = elapsedSec / 60u;
      const std::string dur = inkcards::ReadingStats::formatDuration(elapsedMins);
      pill = dur.empty() ? "0m" : dur;
    }
    // Append remaining-book estimate when sample size is meaningful (>=3 turns, >=60s, >=0.25% moved).
    if (!showFocusAck && !showHlAck && s_readStartMs > 0u && s_readSessionPages >= 3u &&
        ((nowMs - s_readStartMs) / 1000u) >= 60u && s_readStartBp >= 0 && curBpRaw > s_readStartBp + 25) {
      const uint32_t elapsedSec = (nowMs - s_readStartMs) / 1000u;
      const uint32_t deltaBp = static_cast<uint32_t>(curBpRaw - s_readStartBp);
      const uint32_t remBp = curBpRaw < 10000 ? static_cast<uint32_t>(10000 - curBpRaw) : 0u;
      const uint32_t estMin = static_cast<uint32_t>(
          (static_cast<uint64_t>(remBp) * static_cast<uint64_t>(elapsedSec)) /
          (static_cast<uint64_t>(deltaBp) * 60u));
      const std::string estDur = (estMin > 0u && estMin < 6000u) ? inkcards::ReadingStats::formatDuration(estMin) : "";
      if (!estDur.empty()) pill += " | ~" + estDur;
    }
    const int pw = renderer.getTextWidth(SMALL_FONT_ID, pill.c_str(), EpdFontFamily::BOLD) + 12;
    const int px = renderer.getScreenWidth() - pw - 8;
    x4c::drawPillTag(renderer, SMALL_FONT_ID, px, 6, pill.c_str(), true, false, 6, 1);
  }
  // Theme-coupled dark mode reading: invert the full 1-bit framebuffer in-place for Night Ink
  // (margins, prose, status/progress bar, and HUD/highlight pills all become crisp white-on-black).
  if (s_readerThemeId == 1u && !display.isInverted()) {
    const_cast<GfxRenderer&>(renderer).invertScreen();
  }
}

void ReaderActivity::notePageTurn(const bool forward, const bool succeeded) {
  RenderLock lock(*this);
  if (forward && succeeded) ++s_readSessionPages;
  readerSession.noteTurn(forward, succeeded);
}

void ReaderActivity::onEnter() {
  Activity::onEnter();

  // Heap ledger for field crash reports: free vs largest block distinguishes a
  // leak (free falls) from fragmentation (free stable, largest collapses).
  LOG_INF("MEM", "reader enter: free=%u max_block=%u", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

  if (!Storage.exists(bookPath.c_str())) {
    LOG_ERR("READER", "File does not exist: %s", bookPath.c_str());
    finish();
    return;
  }

  // Clear remembered book after opening it
  if (!APP_STATE.openEpubPath.empty()) {
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
  }

  {
    RenderLock lock;
    sdFontSystem.ensureLoaded(renderer);
  }
  applyInitialOrientation();

  if (!loadBook()) {
    if (!handleLoadFailure()) finish();
    return;
  }
  s_readStartMs = millis();
  s_readSessionPages = 0u;
  s_readStartBp = -1;
  s_readerThemeId = loadReaderThemeId();
  // Force a single clean FULL_REFRESH on Night Ink entry or theme polarity change (keeps turn cadence unchanged).
  if (s_readerThemeId == 1u || s_readerLastThemeId != s_readerThemeId) {
    disableFastInitialRefresh();
  }
  s_readerLastThemeId = s_readerThemeId;

  requestUpdate();
}

void ReaderActivity::rememberBookOnceRendered() {
  if (bookRemembered || !pageRendered.load(std::memory_order_acquire)) return;
  bookRemembered = true;
  if (isSystemDocPath(bookPath)) return;
  APP_STATE.openEpubPath = bookPath;
  APP_STATE.saveToFile();
  RECENT_BOOKS.addBook(bookPath, getBookTitle(), getBookAuthor(), getBookThumbBmpPath());
  const pluginevents::Var openVars[] = {{"book", bookPath.c_str()}};
  pluginevents::emit(pluginevents::Event::ReaderOpen, openVars, 1);
}

void ReaderActivity::onExit() {
  Activity::onExit();

  // The first page can finish rendering after the last reader loop.
  rememberBookOnceRendered();

  // Keep rebuildable font buffers from pinning the heap between reading sessions.
  if (auto* fontCache = renderer.getFontCacheManager()) {
    fontCache->releaseSdFontCaches();
  }

  LOG_INF("MEM", "reader exit: free=%u max_block=%u", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

  if (isSystemDocPath(bookPath)) {
    readerSession.reset();
    s_readSessionPages = 0u;
    s_readStartMs = 0u;
  } else {
    // Flush BEFORE the ReaderExit event: the session's final progress must be
    // durable before a subscriber can act on the exit notification.
    flushReaderSession();
    const ScreenshotInfo rsInfo = getScreenshotInfo();
    const uint32_t rsPages = s_readSessionPages;
    const uint32_t rsMins = s_readStartMs > 0u ? ((millis() - s_readStartMs) / 60000u) : 0u;
    inkcards::ReadingStats rsSnap;
    bool rsOk = false;
    const uint32_t rsStreak = flushReadingStats(bookPath.c_str(), getBookTitle().c_str(),
                                                static_cast<uint8_t>(std::max(0, rsInfo.progressPercent)), &rsSnap, &rsOk);
    if (rsMins >= 2u && rsOk) {
      drawSessionSnapshot(renderer, rsSnap, rsMins);
      delay(1500);
    }
    if (rsPages > 0u) {
      LOG_INF("RDST", "Session +%up %um pct=%d%% streak=%ud", (unsigned)rsPages, (unsigned)rsMins,
              rsInfo.progressPercent, (unsigned)rsStreak);
    }
  }

  if (pluginevents::anySubscriber(pluginevents::Event::ReaderExit)) {
    const ScreenshotInfo info = getScreenshotInfo();
    char percent[8];
    char endPercent[8];
    snprintf(percent, sizeof(percent), "%d", info.progressPercent);
    snprintf(endPercent, sizeof(endPercent), "%d", info.endProgressPercent);
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()}, {"percent", percent}, {"end_percent", endPercent}};
    pluginevents::emit(pluginevents::Event::ReaderExit, vars, 3);
  }

  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  APP_STATE.readerActivityLoadCount = 0;
  APP_STATE.saveToFile();

  endOfBookOptions.reset();
  endOfBookOptionsReady.store(false, std::memory_order_release);
}

void ReaderActivity::prepareForSleep() {
  if (isSystemDocPath(bookPath)) {
    readerSession.reset();
    s_readSessionPages = 0u;
    s_readStartMs = 0u;
    return;
  }
  flushReaderSession();
  const ScreenshotInfo rsInfo = getScreenshotInfo();
  const uint32_t rsMins = s_readStartMs > 0u ? ((millis() - s_readStartMs) / 60000u) : 0u;
  inkcards::ReadingStats rsSnap;
  bool rsOk = false;
  (void)flushReadingStats(bookPath.c_str(), getBookTitle().c_str(),
                          static_cast<uint8_t>(std::max(0, rsInfo.progressPercent)), &rsSnap, &rsOk);
  if (rsMins >= 2u && rsOk) {
    drawSessionSnapshot(renderer, rsSnap, rsMins);
    delay(1200);
  }
}

void ReaderActivity::flushReaderSession() {
  if (!readerSession.isEmitWorthy()) {
    readerSession.reset();
    return;
  }

  // The history uses the id progress sync uses, so the server files a session under the same book.
  // Plugins always receive the binary id; hash the file only when one of the two needs it.
  const bool subscribed = pluginevents::anySubscriber(pluginevents::Event::ReaderSession);
  const bool binaryMatch = KOREADER_STORE.getMatchMethod() == DocumentMatchMethod::BINARY;
  const std::string document = (subscribed || binaryMatch) ? KOReaderDocumentId::calculate(bookPath) : std::string();
  readingSessionLog::append(binaryMatch ? document : KOReaderDocumentId::calculateFromFilename(bookPath), bookPath,
                            getBookTitle(), readerSession.startTime(), readerSession.startFromChip(),
                            readerSession.durationSeconds(), readerSession.startProgressBp(),
                            readerSession.endProgressBp());

  const bool validDocument =
      document.size() == 32 && std::all_of(document.begin(), document.end(), [](const unsigned char c) {
        return std::isdigit(c) || (c >= 'a' && c <= 'f');
      });
  if (subscribed && validDocument) {
    char startTime[24];
    char endTime[24];
    char duration[16];
    char startProgress[8];
    char endProgress[8];
    snprintf(startTime, sizeof(startTime), "%lld", static_cast<long long>(readerSession.startTime()));
    snprintf(endTime, sizeof(endTime), "%lld", static_cast<long long>(readerSession.endTime()));
    snprintf(duration, sizeof(duration), "%lu", static_cast<unsigned long>(readerSession.durationSeconds()));
    snprintf(startProgress, sizeof(startProgress), "%u", readerSession.startProgressBp());
    snprintf(endProgress, sizeof(endProgress), "%u", readerSession.endProgressBp());
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()},       {"document", document.c_str()},
                                      {"start_time", startTime},        {"end_time", endTime},
                                      {"duration_seconds", duration},   {"start_progress_bp", startProgress},
                                      {"end_progress_bp", endProgress}, {"progress_scale", "10000"}};
    pluginevents::emit(pluginevents::Event::ReaderSession, vars, 8);
  }
  readerSession.reset();
}

bool ReaderActivity::handleBackNavigation() {
  return ReaderUtils::handleBackNavigation(mappedInput, activityManager, bookPath.c_str(),
                                           {this, [](void* ctx) { static_cast<ReaderActivity*>(ctx)->onGoHome(); }});
}

bool ReaderActivity::handleEndOfBookReached() {
  if (!isAtEndOfBook()) {
    readerEndEmitted = false;
    return false;
  }
  if (readerEndEmitted) return false;
  readerEndEmitted = true;

  bool replacementArmed = false;
  if (pluginevents::anySubscriber(pluginevents::Event::ReaderEnd)) {
    const ScreenshotInfo info = getScreenshotInfo();
    char percent[8];
    char endPercent[8];
    snprintf(percent, sizeof(percent), "%d", info.progressPercent);
    snprintf(endPercent, sizeof(endPercent), "%d", info.endProgressPercent);
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()}, {"percent", percent}, {"end_percent", endPercent}};
    replacementArmed = pluginevents::emit(pluginevents::Event::ReaderEnd, vars, 3);
  }

  // Full takeover: only when a "replaces: end of book" handler actually armed
  // (passed metadata filtering), not merely because one is subscribed. If
  // filtering left no replacement, fall through so the firmware menu still draws.
  if (replacementArmed) {
    onEndOfBookReplaced();    // the book is finished; commit finished-book handling (subclass)
    onReturnFromEndOfBook();  // no redraw: the app covers the screen, and the reader repaints when it closes
    return true;
  }
  return false;
}

#if FREEINK_CAP_TOUCH
bool ReaderActivity::handleTapZone(const bool rtlBook) {
  const auto action = ReaderUtils::tappedZoneAction(renderer, mappedInput, rtlBook);
  if (action == tap_zones::Action::None || action == tap_zones::Action::Prev || action == tap_zones::Action::Next ||
      action == tap_zones::Action::Menu) {
    return false;
  }
  return onTapZoneAction(action);
}

bool ReaderActivity::onTapZoneAction(const tap_zones::Action action) {
  switch (action) {
    case tap_zones::Action::Back:
      haptic_feedback::touchAction();
      if (SETTINGS.backShortToFileBrowser) {
        activityManager.goToFileBrowser(bookPath);
      } else {
        onGoHome();
      }
      return true;
    case tap_zones::Action::FullRefresh:
      haptic_feedback::touchAction();
      handleForcedRefresh();
      return true;
    default:
      return false;
  }
}
#endif

void ReaderActivity::clearEndOfBookOptionsIfNeeded() {
  if (isAtEndOfBook() || !endOfBookOptionsReady.load(std::memory_order_acquire)) return;

  RenderLock lock(*this);
  endOfBookOptionsReady.store(false, std::memory_order_release);
  endOfBookOptions.reset();
}

bool ReaderActivity::endOfBookMenuActive() const {
  return isAtEndOfBook() && endOfBookOptionsReady.load(std::memory_order_acquire) && endOfBookOptions->menuActive();
}

bool ReaderActivity::handleEndOfBookMenu(const bool suppressConfirmRelease) {
  if (suppressConfirmRelease || !endOfBookMenuActive()) {
    return false;
  }

  std::string openPath;
  switch (endOfBookOptions->handleMenuInput(mappedInput, &openPath)) {
    case EndOfBookOptions::Action::OpenBook:
      activityManager.goToReader(openPath);
      return true;
    case EndOfBookOptions::Action::GoHome:
      onGoHome();
      return true;
    case EndOfBookOptions::Action::LastPage:
      onReturnFromEndOfBook();
      requestUpdate();
      return true;
    case EndOfBookOptions::Action::Redraw:
      requestUpdate();
      return true;
    case EndOfBookOptions::Action::None:
      return false;
  }

  return false;
}

bool ReaderActivity::handleEndOfBookPageTurn(const bool prevTriggered, const bool nextTriggered) {
  if (!isAtEndOfBook()) return false;

  if (endOfBookOptionsReady.load(std::memory_order_acquire) && endOfBookOptions->menuActive()) {
    return true;
  }
  if (nextTriggered) {
    onGoHome();
  } else if (prevTriggered) {
    onReturnFromEndOfBook();
    requestUpdate();
  }
  return true;
}

void ReaderActivity::loop() {
  rememberBookOnceRendered();
  clearEndOfBookOptionsIfNeeded();
  if (handleEndOfBookReached()) return;
  if (handleEndOfBookMenu()) return;
  if (handleFormatInput()) return;
  if (handleBackNavigation()) return;
#if FREEINK_CAP_TOUCH
  if (!isAtEndOfBook() && handleTapZone()) return;
#endif

  const auto touch = ReaderUtils::detectTouchPageTurn(renderer, mappedInput);
  auto [prevTriggered, nextTriggered, fromTilt] = ReaderUtils::detectPageTurn(mappedInput);
  prevTriggered = prevTriggered || touch.prev;
  nextTriggered = nextTriggered || touch.next;
  if (!prevTriggered && !nextTriggered) return;
  if (handleEndOfBookPageTurn(prevTriggered, nextTriggered)) return;

  // Long-press Left saves a quick highlight; second hold within 4s undoes the last appended line.
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Left, 900)) {
    if (s_lastHlUndoUntilMs != 0u && static_cast<int32_t>(s_lastHlUndoUntilMs - millis()) > 0 &&
        !s_lastHlEntry.empty()) {
      (void)undoLastQuickHighlight();
    } else {
      const ScreenshotInfo hi = getScreenshotInfo();
      const uint32_t sMins = s_readStartMs > 0u ? ((millis() - s_readStartMs) / 60000u) : 0u;
      (void)appendQuickHighlight(getBookTitle().c_str(), hi.progressPercent, sMins);
    }
    requestUpdate();
    return;
  }
  // Long-press Confirm toggles Focus Mode with brief pill confirmation.
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 650)) {
    s_focusMode = !s_focusMode;
    s_focusBannerUntilMs = millis() + 2000u;
    requestUpdate();
    return;
  }
  const unsigned long heldMs = (touch.prev || touch.next) ? touch.heldMs : mappedInput.getHeldTime();
  const bool skip =
      !fromTilt && SETTINGS.longPressButtonBehavior == SETTINGS.CHAPTER_SKIP && heldMs >= ReaderUtils::SKIP_HOLD_MS;

  const bool changed = skip ? skipPages(prevTriggered ? -10 : 10) : pageTurn(!prevTriggered);
  // A skip is navigation, not reading: it never counts toward session dwell.
  notePageTurn(!skip && !prevTriggered, changed);
  if (changed && (touch.prev || touch.next)) haptic_feedback::touchAction(skip);
  requestUpdate();
}

void ReaderActivity::render(RenderLock&&) {
  if (isAtEndOfBook()) {
    if (!endOfBookOptions) {
      endOfBookOptions = makeUniqueNoThrow<EndOfBookOptions>(renderer);
      if (!endOfBookOptions) LOG_ERR("READER", "OOM: EndOfBookOptions");
    }
    renderer.clearScreen();
    if (endOfBookOptions) {
      endOfBookOptions->loadOnce(bookPath);
      // Release-publish AFTER loadOnce() so the main task's acquire load can't
      // observe an object whose names/selector are still being populated.
      endOfBookOptionsReady.store(true, std::memory_order_release);
      endOfBookOptions->render(renderer, mappedInput);
    }
    renderer.displayBuffer();
    onEndOfBookRendered();
    markPageRendered();
    bool fromChip = false;
    const int64_t epoch = readingSessionLog::clockNow(&fromChip);
    readerSession.onRenderComplete(millis(), epoch, fromChip, getProgressBasisPoints());
    return;
  }

  renderBook();
  bool fromChip = false;
  const int64_t epoch = readingSessionLog::clockNow(&fromChip);
  readerSession.onRenderComplete(millis(), epoch, fromChip, getProgressBasisPoints());
}

bool ReaderActivity::handleForcedRefresh() {
  {
    RenderLock lock(*this);
    pagesUntilFullRefresh = 1;
    forcedRefreshPending = true;
  }
  requestUpdate();
  return true;
}
