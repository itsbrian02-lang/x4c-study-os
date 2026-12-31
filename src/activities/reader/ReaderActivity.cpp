#include "ReaderActivity.h"

#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalClock.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <BookLedger.h>
#include <ReadingStats.h>
#include <ReadingUxUtil.h>
#include <SystemPrefs.h>
#include <TimeUtil.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>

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
#include "util/X4cStorage.h"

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
constexpr char kHighlightsPath[] = "/sync/highlights.md";
constexpr char kHighlightsBak[] = "/sync/highlights.md.bak";
constexpr char kHighlightsTmp[] = "/sync/highlights.md.tmp";

bool startsWithCi(const std::string& path, const char* prefix) {
  const size_t n = std::strlen(prefix);
  if (path.size() < n) return false;
  for (size_t i = 0u; i < n; ++i) {
    const unsigned char a = static_cast<unsigned char>(path[i]);
    const unsigned char b = static_cast<unsigned char>(prefix[i]);
    if (std::tolower(a) != std::tolower(b)) return false;
  }
  return true;
}

bool isSystemDocPath(const std::string& path) {
  return startsWithCi(path, "/inkcards/docs/") || startsWithCi(path, "/morningedition/");
}

bool s_readSessionActive = false;
uint32_t s_readStartMs = 0u;
time_t s_readStartUtc = 0;
uint32_t s_readSessionPages = 0u;
constexpr size_t kMaxSessionDayPages = 4u;
inkcards::SessionDaySegment s_readDayPages[kMaxSessionDayPages] = {};
size_t s_readDayPagesCount = 0u;
int32_t s_etaStartBp = -1;
uint32_t s_etaStartMs = 0u;
uint32_t s_etaStartPages = 0u;
bool s_focusMode = false;
uint32_t s_hlBannerUntilMs = 0u;
uint32_t s_focusBannerUntilMs = 0u;
uint32_t s_lastHlUndoUntilMs = 0u;
const char* s_hlPillText = "SAVED";
std::string s_lastHlEntry;
uint8_t s_readerThemeId = 1u;
uint8_t s_readerLastThemeId = 0xFFu;

constexpr time_t kMinValidUtcEpoch = 1577836800;  // 2020-01-01T00:00:00Z
constexpr int64_t kMaxClockDriftSec = 300;        // Guard against mid-session NTP/manual clock jumps

bool getValidUtc(time_t& outUtc) {
  time_t now = 0;
  if (halClock.utcNow(now) && now >= kMinValidUtcEpoch) {
    struct tm local = {};
    if (localtime_r(&now, &local) != nullptr && local.tm_year >= 120) {
      outUtc = now;
      return true;
    }
  }
  const time_t sysNow = time(nullptr);
  if (sysNow >= kMinValidUtcEpoch) {
    struct tm local = {};
    if (localtime_r(&sysNow, &local) != nullptr && local.tm_year >= 120) {
      outUtc = sysNow;
      return true;
    }
  }
  outUtc = 0;
  return false;
}

void clearReadSessionTimer() {
  s_readSessionActive = false;
  s_readSessionPages = 0u;
  s_readStartMs = 0u;
  s_readStartUtc = 0;
  s_readDayPagesCount = 0u;
  for (size_t i = 0u; i < kMaxSessionDayPages; ++i) s_readDayPages[i] = inkcards::SessionDaySegment{};
  s_etaStartBp = -1;
  s_etaStartMs = 0u;
  s_etaStartPages = 0u;
}

void armReadSessionTimer() {
  s_readStartMs = static_cast<uint32_t>(millis());
  s_readStartUtc = 0;
  (void)getValidUtc(s_readStartUtc);
  s_readSessionActive = true;
  s_readSessionPages = 0u;
  s_readDayPagesCount = 0u;
  for (size_t i = 0u; i < kMaxSessionDayPages; ++i) s_readDayPages[i] = inkcards::SessionDaySegment{};
  s_etaStartBp = -1;
  s_etaStartMs = s_readStartMs;
  s_etaStartPages = 0u;
}

void recordPageTurnDay() {
  const uint32_t day = x4c::rtcTodayEpochDay();
  if (day < 10000u) return;
  if (s_readDayPagesCount > 0u && s_readDayPages[s_readDayPagesCount - 1u].epochDay == day) {
    ++s_readDayPages[s_readDayPagesCount - 1u].pages;
    return;
  }
  for (size_t i = 0u; i < s_readDayPagesCount; ++i) {
    if (s_readDayPages[i].epochDay == day) {
      ++s_readDayPages[i].pages;
      return;
    }
  }
  if (s_readDayPagesCount < kMaxSessionDayPages) {
    s_readDayPages[s_readDayPagesCount] = inkcards::SessionDaySegment{day, 0u, 1u};
    ++s_readDayPagesCount;
  } else {
    ++s_readDayPages[kMaxSessionDayPages - 1u].pages;
  }
}

size_t buildUtcMidnightSegments(time_t startUtc, time_t endUtc, uint32_t totalSeconds, uint32_t totalPages,
                                const inkcards::SessionDaySegment* dayPages, size_t dayPageCount,
                                inkcards::SessionDaySegment out[inkcards::kMaxSessionSegments]) {
  for (size_t i = 0u; i < inkcards::kMaxSessionSegments; ++i) out[i] = inkcards::SessionDaySegment{};
  if (startUtc < kMinValidUtcEpoch || endUtc < startUtc || totalSeconds == 0u) return 0u;
  const int64_t wallSec = static_cast<int64_t>(endUtc - startUtc);
  const int64_t drift = wallSec - static_cast<int64_t>(totalSeconds);
  if (drift < -kMaxClockDriftSec || drift > kMaxClockDriftSec) return 0u;

  size_t count = 0u;
  time_t cursorUtc = startUtc;
  uint32_t rem = totalSeconds;
  while (rem > 0u) {
    struct tm curTm = {};
    if (localtime_r(&cursorUtc, &curTm) == nullptr || curTm.tm_year < 120) return 0u;
    const uint32_t curDay = inkcards::epochDayFromCivil(curTm.tm_year + 1900, curTm.tm_mon + 1, curTm.tm_mday);
    if (curDay == 0u) return 0u;
    const uint32_t rawSec = static_cast<uint32_t>(std::max(0, curTm.tm_hour * 3600 + curTm.tm_min * 60 + curTm.tm_sec));
    const uint32_t curSecOfDay = rawSec >= inkcards::kSecondsPerDay ? (inkcards::kSecondsPerDay - 1u) : rawSec;

    // Resolve exact next local midnight via mktime so DST transitions & non-hour timezones stay exact.
    struct tm nextTm = curTm;
    nextTm.tm_hour = 0;
    nextTm.tm_min = 0;
    nextTm.tm_sec = 0;
    nextTm.tm_mday += 1;
    nextTm.tm_isdst = -1;
    const time_t nextMid = mktime(&nextTm);
    uint32_t secsToMid = inkcards::kSecondsPerDay - curSecOfDay;
    if (nextMid > cursorUtc) {
      const int64_t span = static_cast<int64_t>(nextMid - cursorUtc);
      if (span > 0 && span <= 172800) {
        secsToMid = static_cast<uint32_t>(span);
      }
    }
    if (secsToMid == 0u) secsToMid = 1u;

    const uint32_t take = std::min(rem, secsToMid);
    if (count < inkcards::kMaxSessionSegments) {
      out[count] = inkcards::SessionDaySegment{curDay, take, 0u};
      ++count;
    } else {
      out[inkcards::kMaxSessionSegments - 2u].seconds += out[inkcards::kMaxSessionSegments - 1u].seconds;
      out[inkcards::kMaxSessionSegments - 1u] = inkcards::SessionDaySegment{curDay, take, 0u};
    }
    rem -= take;
    if (rem > 0u) {
      cursorUtc += static_cast<time_t>(secsToMid);
    }
  }
  inkcards::ReadingStats::assignPagesByDay(out, count, dayPages, dayPageCount, totalPages);
  return count;
}

uint32_t nextNonZeroDeadlineMs(uint32_t durationMs) {
  const uint32_t until = static_cast<uint32_t>(millis()) + durationMs;
  return (until == 0u) ? 1u : until;
}

bool undoLastQuickHighlight() {
  const char* readPath = Storage.exists(kHighlightsPath) ? kHighlightsPath
                         : (Storage.exists(kHighlightsBak) ? kHighlightsBak : nullptr);
  if (s_lastHlEntry.empty() || readPath == nullptr || !x4c::batteryAllowsWrite()) return false;
  HalFile rf;
  if (!Storage.openFileForRead("HL", readPath, rf) || !rf) {
    x4c::safeClose(rf);
    return false;
  }
  const size_t sz = rf.size();
  const size_t tailLen = s_lastHlEntry.size();
  if (sz == 0u || sz > 32768u || sz < tailLen) {
    x4c::safeClose(rf);
    return false;
  }
  // Verify suffix in place (only allocates tailLen bytes, never 32 KB).
  std::string tail(tailLen, '\0');
  const bool seekOk = rf.seek(static_cast<uint32_t>(sz - tailLen));
  const int gotTail = seekOk ? rf.read(tail.data(), tailLen) : -1;
  if (gotTail != static_cast<int>(tailLen) || tail != s_lastHlEntry || !rf.seek(0u)) {
    x4c::safeClose(rf);
    return false;
  }
  const size_t keepSz = sz - tailLen;
  HalFile wf;
  if (!Storage.openFileForWrite("HL", kHighlightsTmp, wf) || !wf) {
    x4c::safeClose(rf);
    x4c::safeClose(wf);
    return false;
  }
  // Stream-copy remaining prefix in 256 B chunks (zero 32 KB heap spike).
  uint8_t chunk[256] = {};
  size_t copied = 0u;
  bool copyOk = true;
  while (copied < keepSz) {
    const size_t want = std::min(sizeof(chunk), keepSz - copied);
    const int got = rf.read(chunk, want);
    if (got <= 0 || wf.write(chunk, static_cast<size_t>(got)) != static_cast<size_t>(got)) {
      copyOk = false;
      break;
    }
    copied += static_cast<size_t>(got);
  }
  x4c::safeClose(rf);
  x4c::safeClose(wf);
  if (!copyOk || copied != keepSz) {
    Storage.remove(kHighlightsTmp);
    return false;
  }
  {
    HalFile vf;
    const bool sizeOk = Storage.openFileForRead("HL", kHighlightsTmp, vf) && vf && (vf.size() == keepSz);
    x4c::safeClose(vf);
    if (!sizeOk) {
      Storage.remove(kHighlightsTmp);
      return false;
    }
  }
  bool rotatedBak = false;
  if (Storage.exists(kHighlightsPath)) {
    rotatedBak = Storage.replaceFile(kHighlightsPath, kHighlightsBak);
    if (!rotatedBak) {
      Storage.remove(kHighlightsTmp);
      return false;
    }
  }
  if (!Storage.replaceFile(kHighlightsTmp, kHighlightsPath)) {
    if (rotatedBak) (void)Storage.replaceFile(kHighlightsBak, kHighlightsPath);
    Storage.remove(kHighlightsTmp);
    return false;
  }
  s_lastHlEntry.clear();
  s_lastHlUndoUntilMs = 0u;
  s_hlPillText = "HL UNDONE";
  s_hlBannerUntilMs = nextNonZeroDeadlineMs(2200u);
  return true;
}

bool appendQuickHighlight(const char* title, int pct, uint32_t sessionMins,
                          const char* chapter, const char* excerpt) {
  if (!x4c::batteryAllowsWrite()) {
    s_hlPillText = "LOW BATT";
    s_hlBannerUntilMs = nextNonZeroDeadlineMs(2200u);
    return false;
  }
  Storage.mkdir("/sync");
  const std::string entry = inkcards::formatQuickHighlightEntry(title, pct, sessionMins, chapter, excerpt);
  const bool hasExcerpt = (excerpt != nullptr && excerpt[0] != '\0');
  const char* existingPath = Storage.exists(kHighlightsPath) ? kHighlightsPath
                             : (Storage.exists(kHighlightsBak) ? kHighlightsBak : nullptr);
  const bool hasExisting = (existingPath != nullptr);
  size_t existingSz = 0u;
  if (hasExisting) {
    HalFile rf;
    if (!Storage.openFileForRead("HL", existingPath, rf) || !rf) {
      x4c::safeClose(rf);
      return false;
    }
    existingSz = rf.size();
    x4c::safeClose(rf);
    if (existingSz > 32768u) {
      LOG_ERR("HL", "highlights.md exceeds 32KB cap (%u B); skipping write", static_cast<unsigned>(existingSz));
      return false;
    }
  }
  if (existingSz + entry.size() > 32768u) {
    s_hlPillText = "HL FULL";
    s_hlBannerUntilMs = nextNonZeroDeadlineMs(2200u);
    LOG_ERR("HL", "highlights.md would exceed 32KB cap; skipping write");
    return false;
  }
  HalFile wf;
  if (!Storage.openFileForWrite("HL", kHighlightsTmp, wf) || !wf) {
    x4c::safeClose(wf);
    return false;
  }
  bool copyOk = true;
  uint8_t lastByte = '\n';
  size_t copied = 0u;
  if (hasExisting && existingSz > 0u) {
    HalFile rf;
    if (!Storage.openFileForRead("HL", existingPath, rf) || !rf) {
      x4c::safeClose(rf);
      x4c::safeClose(wf);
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
    x4c::safeClose(rf);
  }
  if (!copyOk || copied != existingSz) {
    x4c::safeClose(wf);
    Storage.remove(kHighlightsTmp);
    return false;
  }
  const bool needNl = (existingSz > 0u && lastByte != '\n');
  const size_t expectedSz = existingSz + (needNl ? 1u : 0u) + entry.size();
  if (expectedSz > 32768u) {
    x4c::safeClose(wf);
    Storage.remove(kHighlightsTmp);
    s_hlPillText = "HL FULL";
    s_hlBannerUntilMs = nextNonZeroDeadlineMs(2200u);
    return false;
  }
  bool writeOk = true;
  if (needNl) {
    const char nl = '\n';
    writeOk = (wf.write(&nl, 1u) == 1u);
  }
  if (writeOk) writeOk = (wf.write(entry.data(), entry.size()) == entry.size());
  x4c::safeClose(wf);
  if (!writeOk) {
    Storage.remove(kHighlightsTmp);
    return false;
  }
  {
    HalFile vf;
    const bool sizeOk = Storage.openFileForRead("HL", kHighlightsTmp, vf) && vf && (vf.size() == expectedSz);
    x4c::safeClose(vf);
    if (!sizeOk) {
      Storage.remove(kHighlightsTmp);
      return false;
    }
  }
  bool rotatedBak = false;
  if (Storage.exists(kHighlightsPath)) {
    rotatedBak = Storage.replaceFile(kHighlightsPath, kHighlightsBak);
    if (!rotatedBak) {
      Storage.remove(kHighlightsTmp);
      return false;
    }
  }
  if (!Storage.replaceFile(kHighlightsTmp, kHighlightsPath)) {
    if (rotatedBak) (void)Storage.replaceFile(kHighlightsBak, kHighlightsPath);
    Storage.remove(kHighlightsTmp);
    return false;
  }
  s_lastHlEntry = entry;
  s_lastHlUndoUntilMs = nextNonZeroDeadlineMs(4000u);
  s_hlPillText = hasExcerpt ? "PASSAGE SAVED" : "SAVED";
  s_hlBannerUntilMs = nextNonZeroDeadlineMs(2500u);
  return true;
}

void drawSessionSnapshot(const GfxRenderer& renderer, const inkcards::ReadingStats& st, uint32_t sessionMins,
                         const std::string& splitSummary = "") {
  const auto p = x4c::makePalette(s_readerThemeId);
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int cw = std::min(360, w - 40);
  const bool hasSplit = !splitSummary.empty();
  const int ch = hasSplit ? 244 : 224;
  const int yOff = hasSplit ? 20 : 0;
  const int cx = (w - cw) / 2;
  const int cy = (h - ch) / 2;
  display.setInverted(false);
  renderer.clearScreen(p.bgByte);
  x4c::drawCardFrame(renderer, cx, cy, cw, ch, p, true);
  x4c::drawPillTag(renderer, SMALL_FONT_ID, cx + 16, cy + 16, "SESSION COMPLETE", p.ink, p.bg, 7, 2);
  const std::string dur = inkcards::ReadingStats::formatDuration(sessionMins);
  const std::string plus = "+" + (dur.empty() ? std::string("<1m") : dur);
  renderer.drawText(UI_12_FONT_ID, cx + 16, cy + 50, plus.c_str(), p.ink, EpdFontFamily::BOLD);
  const std::string stLbl = std::to_string(st.streakDays) + "D STREAK";
  const int sw = renderer.getTextWidth(SMALL_FONT_ID, stLbl.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, cx + cw - sw - 16, cy + 58, stLbl.c_str(), p.ink, EpdFontFamily::BOLD);
  if (hasSplit) {
    renderer.drawText(SMALL_FONT_ID, cx + 16, cy + 84, splitSummary.c_str(), p.ink);
  }
  const std::string wmy = "W " + std::to_string(st.weeklyMinutes()) + "m   M " +
                          std::to_string(st.monthlyMinutes) + "m   Y " +
                          std::to_string(st.yearlyMinutesSum()) + "m";
  renderer.drawText(SMALL_FONT_ID, cx + 16, cy + 98 + yOff, wmy.c_str(), p.ink, EpdFontFamily::BOLD);
  const uint32_t effGoal = st.dailyGoalMinutes >= inkcards::kMinDailyGoalMinutes ? st.dailyGoalMinutes
                                                                                  : inkcards::kDefaultDailyGoalMinutes;
  const std::string gLbl = "GOAL " + std::to_string(st.todayMinutes) + "/" + std::to_string(effGoal) + "m (" +
                           std::to_string(st.goalProgressPercent()) + "%)";
  renderer.drawText(SMALL_FONT_ID, cx + 16, cy + 132 + yOff, gLbl.c_str(), p.ink);
  x4c::drawSegmentedBar(renderer, cx + 16, cy + 158 + yOff, cw - 32, 14, st.todayMinutes, effGoal, 14, p.ink);
  const std::string foot = "TODAY " + std::to_string(st.todayPages) + "P  |  ALL " + std::to_string(st.totalPages) + "P";
  renderer.drawText(SMALL_FONT_ID, cx + 16, cy + 186 + yOff, foot.c_str(), p.ink);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

uint32_t flushReadingStats(const char* path, const char* title, uint8_t pct, int spineIndex,
                           inkcards::ReadingStats* outStats = nullptr, bool* outValid = nullptr,
                           inkcards::SessionRecordSummary* outSummary = nullptr) {
  if (outValid != nullptr) *outValid = false;
  if (outSummary != nullptr) *outSummary = inkcards::SessionRecordSummary{};
  // Check battery BEFORE zeroing session counters so low-battery deferral never discards pages/time.
  if (!x4c::batteryAllowsWrite()) return 0u;
  const uint32_t pages = s_readSessionPages;
  const uint32_t elapsedMs = s_readSessionActive ? (static_cast<uint32_t>(millis()) - s_readStartMs) : 0u;
  const uint32_t seconds = elapsedMs / 1000u;
  const time_t startUtc = s_readStartUtc;
  inkcards::SessionDaySegment dayPages[kMaxSessionDayPages] = {};
  const size_t dayPageCount = s_readDayPagesCount;
  for (size_t i = 0u; i < dayPageCount; ++i) dayPages[i] = s_readDayPages[i];
  clearReadSessionTimer();
  const uint32_t bookHash = inkcards::BookLedger::computeBookHash(path ? path : "", title ? title : "");
  if (pages == 0u && seconds < 15u) {
    // Even on a brief visit or TOC jump into a new omnibus volume, advance exact spine-based progress.
    if (bookHash != 0u && spineIndex >= 0 && path && path[0] != '\0') {
      std::string unused;
      const uint8_t omniSub = x4c::loadOmnibusMeta(bookHash, 0u, unused);
      if (omniSub >= 2u) {
        inkcards::BookLedger ledger;
        (void)x4c::loadBookLedger(ledger);
        const auto* prevRec = ledger.find(bookHash);
        const uint8_t prevDone = (prevRec != nullptr) ? prevRec->completedSubBookCount() : 0u;
        uint8_t resolvedDone = prevDone;
        (void)x4c::resolveOmnibusActivePart(bookHash, path, spineIndex, pct, prevDone, omniSub, &resolvedDone,
                                            nullptr);
        if (resolvedDone > prevDone) {
          inkcards::ReadingStats st;
          (void)x4c::loadReadingStats(st);
          const uint32_t rtcDay = x4c::rtcTodayEpochDay();
          const uint32_t effDay = st.resolveEffectiveDay(rtcDay);
          if (ledger.syncOmnibusDoneCount(bookHash, title, effDay, resolvedDone, omniSub) > 0u) {
            const size_t credits = ledger.totalFinishedCredits();
            st.booksFinished = static_cast<uint16_t>(credits > 0xFFFFu ? 0xFFFFu : credits);
            st.booksStarted = static_cast<uint16_t>(std::min<size_t>(ledger.recordCount(), 0xFFFFu));
            st.lastFinishedBookHash = bookHash;
            (void)x4c::saveBookLedger(ledger);
            (void)x4c::saveReadingStats(st);
          }
        }
      }
    }
    return 0u;
  }

  time_t endUtc = 0;
  (void)getValidUtc(endUtc);

  inkcards::ReadingStats st;
  (void)x4c::loadReadingStats(st);
  const uint32_t rtcDay = x4c::rtcTodayEpochDay();
  const uint32_t effDay = st.resolveEffectiveDay(rtcDay);
  if (rtcDay >= 10000u && rtcDay > st.lastKnownEpochDay) st.lastKnownEpochDay = rtcDay;

  inkcards::BookLedger ledger;
  (void)x4c::loadBookLedger(ledger);

  const bool finished = pct >= 99u;
  std::string unusedSub;
  const uint8_t omniSubCount = (bookHash != 0u) ? x4c::loadOmnibusMeta(bookHash, 0u, unusedSub) : 0u;
  uint8_t newlySubFinished = 0u;
  if (omniSubCount >= 2u) {
    const auto* prevRec = ledger.find(bookHash);
    const uint8_t prevDone = (prevRec != nullptr) ? prevRec->completedSubBookCount() : 0u;
    const uint16_t prevMask = (prevRec != nullptr) ? prevRec->omnibusDoneMask : 0u;
    const uint32_t prevSeconds = (prevRec != nullptr) ? prevRec->totalSeconds : 0u;
    const uint8_t prevPct = (prevRec != nullptr) ? prevRec->progressPercent : 0u;
    uint8_t resolvedDone = prevDone;
    std::string resolvedTitle;
    const uint8_t resolvedPart = x4c::resolveOmnibusActivePart(
        bookHash, path ? path : "", spineIndex, pct, prevDone, omniSubCount, &resolvedDone, &resolvedTitle);
    newlySubFinished = ledger.syncOmnibusDoneCount(bookHash, title, effDay, resolvedDone, omniSubCount);
    // Credit the session to ONE volume: the first volume finished during it, else the volume being read.
    const uint8_t part = (newlySubFinished > 0u)
                             ? static_cast<uint8_t>(std::min<unsigned>(prevDone + 1u, omniSubCount))
                             : (resolvedPart >= 1u ? resolvedPart
                                                   : inkcards::computeActiveOmnibusPart(resolvedDone, omniSubCount, pct));
    // One-time migration: before per-volume tracking only the whole-book total existed. Freeze a
    // proportional estimate into the volume records so later sessions add exact time on top of it.
    bool anyPartTracked = false;
    for (uint8_t i = 1u; i <= omniSubCount && !anyPartTracked; ++i) {
      anyPartTracked = ledger.find(x4c::computeOmnibusPartHash(bookHash, i)) != nullptr &&
                       ledger.find(x4c::computeOmnibusPartHash(bookHash, i))->totalSeconds > 0u;
    }
    if (!anyPartTracked && prevSeconds > 0u) {
      uint32_t legacy[16] = {};
      inkcards::splitLegacyOmnibusSeconds(prevSeconds, omniSubCount, prevMask, prevPct, legacy);
      for (uint8_t i = 0u; i < omniSubCount; ++i) {
        if (legacy[i] == 0u) continue;
        std::string legacyTitle;
        (void)x4c::loadOmnibusMeta(bookHash, static_cast<uint8_t>(i + 1u), legacyTitle);
        ledger.addOmnibusPartTime(x4c::computeOmnibusPartHash(bookHash, static_cast<uint8_t>(i + 1u)),
                                  legacyTitle.empty() ? title : legacyTitle.c_str(), 0u, legacy[i]);
      }
    }
    if (part >= 1u) {
      std::string partTitle = (part == resolvedPart) ? resolvedTitle : std::string();
      if (partTitle.empty()) (void)x4c::loadOmnibusMeta(bookHash, part, partTitle);
      ledger.addOmnibusPartTime(x4c::computeOmnibusPartHash(bookHash, part),
                                partTitle.empty() ? title : partTitle.c_str(), pages, seconds);
    }
    (void)ledger.recordSession(bookHash, title, pages, seconds, effDay, pct, false);
  }
  const bool newlyFinished =
      (bookHash != 0u && omniSubCount < 2u) &&
      ledger.recordSession(bookHash, title, pages, seconds, effDay, pct, finished);

  inkcards::SessionDaySegment segs[inkcards::kMaxSessionSegments] = {};
  size_t segCount = buildUtcMidnightSegments(startUtc, endUtc, seconds, pages, dayPages, dayPageCount, segs);
  if (segCount == 0u) {
    segs[0] = inkcards::SessionDaySegment{effDay, seconds, pages};
    segCount = 1u;
  }
  const inkcards::SessionRecordSummary summary =
      st.recordSessionSegments(segs, segCount, title, pct, bookHash == 0u ? finished : false);
  if (effDay > st.lastReadDay) {
    st.rolloverToDay(effDay);
  }
  if (outSummary != nullptr) *outSummary = summary;
  if (bookHash != 0u) {
    const size_t credits = ledger.totalFinishedCredits();
    st.booksFinished = static_cast<uint16_t>(credits > 0xFFFFu ? 0xFFFFu : credits);
    // Sync booksStarted directly to BookLedger record count so reboots never drift upward.
    st.booksStarted = static_cast<uint16_t>(std::min<size_t>(ledger.recordCount(), 0xFFFFu));
    if (newlySubFinished > 0u || newlyFinished) st.lastFinishedBookHash = bookHash;
    (void)x4c::saveBookLedger(ledger);
  }
  if (outStats != nullptr) *outStats = st;
  if (outValid != nullptr) *outValid = true;
  (void)x4c::saveReadingStats(st);
  return st.streakDays;
}
}  // namespace

bool x4cIsReaderNightInk() { return s_readerThemeId == 1u; }

void x4cSyncReaderThemeId(uint8_t themeId) {
  const uint8_t norm = (themeId == 0u) ? 0u : 1u;
  s_readerThemeId = norm;
  s_readerLastThemeId = norm;
}

int x4cReaderHeaderReservedPx(const GfxRenderer& renderer) {
  if (s_focusMode) return 0;
  return renderer.getLineHeight(SMALL_FONT_ID) + 10;
}

// Drawn inside EpubReaderActivity::renderBook() before its single displayBuffer() present
// so page turns never double-flash on e-ink. The body viewport reserves
// max(SETTINGS.screenMargin, x4cReaderHeaderReservedPx()) so glyphs keep a tight 4px gap
// below the pill without double-stacking screenMargin.
void x4cDrawReaderHudPill(const GfxRenderer& renderer, int curBpRaw) {
  const uint32_t nowMs = static_cast<uint32_t>(millis());
  // Backward jumps only re-anchor the remaining-time ETA baseline; never wipe session totals.
  if (curBpRaw >= 0 && (s_etaStartBp < 0 || curBpRaw < s_etaStartBp)) {
    s_etaStartBp = curBpRaw;
    s_etaStartMs = nowMs;
    s_etaStartPages = s_readSessionPages;
  }
  const bool showFocusAck = s_focusBannerUntilMs != 0u && static_cast<int32_t>(s_focusBannerUntilMs - nowMs) > 0;
  const bool showHlAck = s_hlBannerUntilMs != 0u && static_cast<int32_t>(s_hlBannerUntilMs - nowMs) > 0;
  if (showFocusAck || showHlAck || (!s_focusMode && s_readSessionActive)) {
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
    // Append remaining-book estimate only after meaningful progress (>=3 turns, >=120s, >=1.0% moved)
    // using a clean middot + `left` label (no stray `+` or `~` that looks like `-` on 1-bit e-ink).
    const uint32_t etaPages = (s_readSessionPages >= s_etaStartPages) ? (s_readSessionPages - s_etaStartPages) : 0u;
    const uint32_t etaElapsedSec = (nowMs - s_etaStartMs) / 1000u;
    if (!showFocusAck && !showHlAck && s_readSessionActive && etaPages >= 3u && etaElapsedSec >= 120u &&
        s_etaStartBp >= 0 && curBpRaw > s_etaStartBp + 100) {
      const uint32_t deltaBp = static_cast<uint32_t>(curBpRaw - s_etaStartBp);
      const uint32_t remBp = curBpRaw < 10000 ? static_cast<uint32_t>(10000 - curBpRaw) : 0u;
      const uint32_t estMin = static_cast<uint32_t>(
          (static_cast<uint64_t>(remBp) * static_cast<uint64_t>(etaElapsedSec)) /
          (static_cast<uint64_t>(deltaBp) * 60u));
      const std::string estDur = (estMin > 0u && estMin < 6000u) ? inkcards::ReadingStats::formatDuration(estMin) : "";
      if (!estDur.empty()) pill += " \xC2\xB7 " + estDur + " left";
    }
    const int pw = renderer.getTextWidth(SMALL_FONT_ID, pill.c_str(), EpdFontFamily::BOLD) + 12;
    const int px = renderer.getScreenWidth() - pw - 8;
    if (s_focusMode && (showFocusAck || showHlAck)) {
      renderer.fillRect(std::max(0, px - 2), 2, pw + 4, renderer.getLineHeight(SMALL_FONT_ID) + 6, false);
    }
    x4c::drawPillTag(renderer, SMALL_FONT_ID, px, 4, pill.c_str(), true, false, 6, 1);
  }
  // Theme-coupled dark mode reading: invert the full 1-bit framebuffer in-place for Night Ink
  // (margins, prose, status/progress bar, and HUD/highlight pills all become crisp white-on-black).
  if (s_readerThemeId == 1u && !display.isInverted()) {
    const_cast<GfxRenderer&>(renderer).invertScreen();
  }
}

void ReaderActivity::notePageTurn(const bool forward, const bool succeeded) {
  RenderLock lock(*this);
  if (forward && succeeded) {
    ++s_readSessionPages;
    if (s_readSessionActive) recordPageTurnDay();
  }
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
  armReadSessionTimer();
  s_focusMode = false;
  s_hlBannerUntilMs = 0u;
  s_focusBannerUntilMs = 0u;
  s_lastHlUndoUntilMs = 0u;
  s_lastHlEntry.clear();
  s_readerThemeId = x4c::loadActiveThemeId();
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
    clearReadSessionTimer();
  } else {
    // Flush BEFORE the ReaderExit event: the session's final progress must be
    // durable before a subscriber can act on the exit notification.
    flushReaderSession();
    const ScreenshotInfo rsInfo = getScreenshotInfo();
    const uint32_t rsPages = s_readSessionPages;
    const uint32_t rsMins = s_readSessionActive ? ((static_cast<uint32_t>(millis()) - s_readStartMs) / 60000u) : 0u;
    inkcards::ReadingStats rsSnap;
    inkcards::SessionRecordSummary rsSummary;
    bool rsOk = false;
    const uint32_t rsStreak =
        flushReadingStats(bookPath.c_str(), getBookTitle().c_str(),
                          static_cast<uint8_t>(std::max(0, rsInfo.progressPercent)), rsInfo.spineIndex, &rsSnap,
                          &rsOk, &rsSummary);
    const std::string splitLbl = inkcards::ReadingStats::formatSessionSplit(rsSummary, rsMins);
    if (rsMins >= 2u && rsOk) {
      drawSessionSnapshot(renderer, rsSnap, rsMins, splitLbl);
      delay(2000u);
    }
    if (rsPages > 0u) {
      LOG_INF("RDST", "Session +%up %um%s pct=%d%% streak=%ud", (unsigned)rsPages, (unsigned)rsMins,
              splitLbl.empty() ? "" : (" [" + splitLbl + "]").c_str(), rsInfo.progressPercent, (unsigned)rsStreak);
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

  s_focusMode = false;
  s_focusBannerUntilMs = 0u;
  s_hlBannerUntilMs = 0u;
  s_lastHlUndoUntilMs = 0u;
  s_lastHlEntry.clear();

  endOfBookOptions.reset();
  endOfBookOptionsReady.store(false, std::memory_order_release);
}

void ReaderActivity::prepareForSleep(const bool preserveFrame) {
  if (isSystemDocPath(bookPath)) {
    readerSession.reset();
    clearReadSessionTimer();
    return;
  }
  flushReaderSession();
  const ScreenshotInfo rsInfo = getScreenshotInfo();
  const uint32_t rsMins = s_readSessionActive ? ((static_cast<uint32_t>(millis()) - s_readStartMs) / 60000u) : 0u;
  inkcards::ReadingStats rsSnap;
  inkcards::SessionRecordSummary rsSummary;
  bool rsOk = false;
  (void)flushReadingStats(bookPath.c_str(), getBookTitle().c_str(),
                          static_cast<uint8_t>(std::max(0, rsInfo.progressPercent)), rsInfo.spineIndex, &rsSnap,
                          &rsOk, &rsSummary);
  if (!preserveFrame && rsMins >= 2u && rsOk) {
    drawSessionSnapshot(renderer, rsSnap, rsMins, inkcards::ReadingStats::formatSessionSplit(rsSummary, rsMins));
    delay(1700u);
  }
  // Re-arm only if flushReadingStats consumed the previous session (preserves counters on low-batt deferral).
  if (!s_readSessionActive) {
    armReadSessionTimer();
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

bool ReaderActivity::handleQuickHighlightLongPress() {
  if (!mappedInput.wasLongPressed(MappedInputManager::Button::Left, 650)) return false;
  if (s_lastHlUndoUntilMs != 0u &&
      static_cast<int32_t>(s_lastHlUndoUntilMs - static_cast<uint32_t>(millis())) > 0 && !s_lastHlEntry.empty()) {
    (void)undoLastQuickHighlight();
  } else {
    const ScreenshotInfo hi = getScreenshotInfo();
    const uint32_t sMins = s_readSessionActive ? ((static_cast<uint32_t>(millis()) - s_readStartMs) / 60000u) : 0u;
    std::string chapter;
    std::string excerpt;
    getQuickHighlightContext(chapter, excerpt);
    const std::string hlTitle = getQuickHighlightTitle();
    (void)appendQuickHighlight(hlTitle.c_str(), hi.progressPercent, sMins,
                               chapter.empty() ? nullptr : chapter.c_str(),
                               excerpt.empty() ? nullptr : excerpt.c_str());
  }
  requestUpdate();
  return true;
}

bool ReaderActivity::handleFocusModeLongPress() {
  if (!mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 650)) return false;
  s_focusMode = !s_focusMode;
  s_focusBannerUntilMs = nextNonZeroDeadlineMs(2000u);
  onFocusModeToggled();
  requestUpdate();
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

  // Long-press Left saves a quick highlight; second hold within 4s undoes the last appended line.
  // Checked BEFORE the page-turn early return so long-press always fires even without a turn event.
  if (handleQuickHighlightLongPress()) return;
  // Long-press Confirm toggles Focus Mode with brief pill confirmation.
  if (handleFocusModeLongPress()) return;

  const auto touch = ReaderUtils::detectTouchPageTurn(renderer, mappedInput);
  auto [prevTriggered, nextTriggered, fromTilt] = ReaderUtils::detectPageTurn(mappedInput);
  prevTriggered = prevTriggered || touch.prev;
  nextTriggered = nextTriggered || touch.next;
  if (!prevTriggered && !nextTriggered) return;
  if (handleEndOfBookPageTurn(prevTriggered, nextTriggered)) return;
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
