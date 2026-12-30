#include "ReadingStats.h"

#include <algorithm>

#include "InkCardsSerialization.h"

namespace inkcards {

namespace {

uint32_t readU32Le(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t readU16Le(const uint8_t* p) {
  return static_cast<uint16_t>(static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8));
}

void writeU32Le(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void writeU16Le(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

uint16_t satAddU16(uint16_t cur, uint32_t add) {
  const uint32_t sum = static_cast<uint32_t>(cur) + add;
  return static_cast<uint16_t>(std::min<uint32_t>(0xFFFFu, sum));
}

struct CivilDate {
  int year;
  unsigned month;  // 1..12 (Jan=1 .. Dec=12)
  unsigned day;    // 1..31
};

// Howard Hinnant's exact civil-from-days algorithm (pure C++17, handles all leap years).
CivilDate civilFromEpochDay(uint32_t epochDay) {
  const int64_t z = static_cast<int64_t>(epochDay) + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
  int y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
  const unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
  const unsigned mp = (5u * doy + 2u) / 153u;
  const unsigned d = doy - (153u * mp + 2u) / 5u + 1u;
  const unsigned m = mp + (mp < 10u ? 3u : -9u);
  y += (m <= 2u);
  return CivilDate{y, m, d};
}

// Day-of-week index for a Unix epoch day (1970-01-01 = Thursday = 4):
// 0 = Sunday, 1 = Monday, ..., 6 = Saturday.
size_t weekBucket(uint32_t epochDay) { return static_cast<size_t>((epochDay + 4u) % 7u); }

uint32_t weekStartDay(uint32_t epochDay) { return epochDay - ((epochDay + 4u) % 7u); }

// Distinct Gregorian calendar month bucket: Jan=0, Feb=1, ..., Dec=11.
size_t yearBucket(uint32_t day) {
  const CivilDate cd = civilFromEpochDay(day);
  return (cd.month >= 1u && cd.month <= 12u) ? static_cast<size_t>(cd.month - 1u) : 0u;
}

bool truncatedTitleEquals(const char* stored, const char* incoming) {
  for (size_t i = 0u; i + 1u < kReadingStatsTitleCap; ++i) {
    const char a = stored[i];
    const char b = incoming[i];
    if (a != b) return false;
    if (a == '\0') return true;
  }
  return stored[kReadingStatsTitleCap - 1u] == '\0';
}

uint32_t fnv1aTitleHash(const char* s) {
  if (s == nullptr || s[0] == '\0') return 0u;
  uint32_t h = 2166136261u;
  for (size_t i = 0u; i < kReadingStatsTitleCap && s[i] != '\0'; ++i) {
    h ^= static_cast<uint8_t>(s[i]);
    h *= 16777619u;
  }
  return h == 0u ? 1u : h;
}

}  // namespace

void ReadingStats::reset() { *this = ReadingStats{}; }

void ReadingStats::setLastBookTitle(const char* title) {
  std::memset(lastBookTitle, 0, sizeof(lastBookTitle));
  if (title == nullptr) return;
  size_t i = 0u;
  while (i + 1u < kReadingStatsTitleCap && title[i] != '\0') {
    lastBookTitle[i] = title[i];
    ++i;
  }
  lastBookTitle[i] = '\0';
}

std::string ReadingStats::formatDuration(uint32_t totalMinutes) {
  if (totalMinutes == 0u) return "";
  if (totalMinutes < 60u) return std::to_string(totalMinutes) + "m";
  const uint32_t hrs = totalMinutes / 60u;
  const uint32_t rem = totalMinutes % 60u;
  if (rem == 0u) return std::to_string(hrs) + "h";
  return std::to_string(hrs) + "h " + std::to_string(rem) + "m";
}

uint32_t ReadingStats::weeklyPages() const {
  uint32_t sum = 0u;
  for (size_t i = 0u; i < 7u; ++i) sum += pagesPerDay[i];
  return sum;
}

uint32_t ReadingStats::weeklyMinutes() const {
  uint32_t sum = 0u;
  for (size_t i = 0u; i < 7u; ++i) sum += minsPerDay[i];
  return sum;
}

uint32_t ReadingStats::monthlyPages() const {
  uint32_t sum = 0u;
  for (size_t i = 0u; i < 30u; ++i) sum += pagesPerDay30[i];
  return sum;
}

uint32_t ReadingStats::rollingMonthlyMinutes() const {
  uint32_t sum = 0u;
  for (size_t i = 0u; i < 30u; ++i) sum += minsPerDay30[i];
  return sum;
}

uint32_t ReadingStats::averagePagesPerHour30d() const {
  const uint32_t m = rollingMonthlyMinutes();
  if (m == 0u) return 0u;
  return static_cast<uint32_t>((static_cast<uint64_t>(monthlyPages()) * 60u) / static_cast<uint64_t>(m));
}

uint32_t ReadingStats::minsForDaysAgo(uint32_t daysAgo) const {
  if (daysAgo >= 30u) return 0u;
  const uint32_t anchor = lastReadDay != 0u ? lastReadDay : lastKnownEpochDay;
  if (anchor < daysAgo) return 0u;
  return minsPerDay30[(anchor - daysAgo) % 30u];
}

uint32_t ReadingStats::yearlyPagesSum() const {
  uint32_t sum = 0u;
  for (size_t i = 0u; i < 12u; ++i) sum += yearlyPages[i];
  return sum;
}

uint32_t ReadingStats::yearlyMinutesSum() const {
  uint32_t sum = 0u;
  for (size_t i = 0u; i < 12u; ++i) sum += yearlyMinutes[i];
  return sum;
}

void ReadingStats::sanitizeYearlyBuckets() {
  const uint32_t anchor = lastReadDay != 0u ? lastReadDay : lastKnownEpochDay;
  if (anchor < 10000u) return;
  const int curYear = civilFromEpochDay(anchor).year;

  const uint32_t rollMins = rollingMonthlyMinutes();
  const bool allMinsIn30d = (totalMinutes > 0u && rollMins >= totalMinutes);
  if (allMinsIn30d) {
    uint16_t rebuiltMins[12] = {};
    for (uint32_t d = 0u; d < 30u; ++d) {
      if (anchor < d) break;
      const uint32_t day = anchor - d;
      if (civilFromEpochDay(day).year != curYear) continue;
      const uint32_t mv = minsPerDay30[day % 30u];
      if (mv > 0u) {
        const size_t mb = yearBucket(day);
        rebuiltMins[mb] = satAddU16(rebuiltMins[mb], mv);
      }
    }
    for (size_t i = 0u; i < 12u; ++i) yearlyMinutes[i] = rebuiltMins[i];
  }

  const uint32_t rollPages = monthlyPages();
  const bool allPagesIn30d = (totalPages > 0u && rollPages >= totalPages);
  if (allPagesIn30d) {
    uint16_t rebuiltPages[12] = {};
    for (uint32_t d = 0u; d < 30u; ++d) {
      if (anchor < d) break;
      const uint32_t day = anchor - d;
      if (civilFromEpochDay(day).year != curYear) continue;
      const uint32_t pv = pagesPerDay30[static_cast<size_t>(29u - d)];
      if (pv > 0u) {
        const size_t mb = yearBucket(day);
        rebuiltPages[mb] = satAddU16(rebuiltPages[mb], pv);
      }
    }
    for (size_t i = 0u; i < 12u; ++i) yearlyPages[i] = rebuiltPages[i];
  }
}

uint8_t ReadingStats::goalProgressPercent() const {
  const uint32_t effGoal = std::max<uint32_t>(60u, static_cast<uint32_t>(dailyGoalMinutes));
  const uint32_t pct = (todayMinutes * 100u) / effGoal;
  return static_cast<uint8_t>(std::min<uint32_t>(100u, pct));
}

void ReadingStats::rolloverToDay(uint32_t todayDay) {
  if (todayDay == 0u) return;
  if (todayDay >= 10000u && todayDay > lastKnownEpochDay) {
    lastKnownEpochDay = todayDay;
  }
  if (lastReadDay == 0u || (lastReadDay < 10000u && todayDay >= 10000u)) {
    const bool wasZero = (lastReadDay == 0u);
    const bool jumpedFromUnsetRtc = (!wasZero && lastReadDay < 10000u && todayDay >= 10000u);
    lastReadDay = todayDay;
    if (wasZero) {
      todayPages = 0u;
      todayMinutes = 0u;
    } else if (jumpedFromUnsetRtc) {
      for (size_t i = 0u; i < 12u; ++i) {
        yearlyPages[i] = 0u;
        yearlyMinutes[i] = 0u;
      }
    }
    monthlyMinutes = rollingMonthlyMinutes();
    return;
  }
  if (todayDay <= lastReadDay) return;

  const uint32_t delta = todayDay - lastReadDay;

  // True Sunday-Saturday calendar week rollover:
  // Crossing Sunday (new weekStartDay) clears all 7 slots while preserving streakDays if delta == 1.
  if (weekStartDay(todayDay) > weekStartDay(lastReadDay)) {
    for (size_t i = 0u; i < 7u; ++i) {
      pagesPerDay[i] = 0u;
      minsPerDay[i] = 0u;
    }
  } else {
    const size_t prevDow = weekBucket(lastReadDay);
    const size_t curDow = weekBucket(todayDay);
    for (size_t i = prevDow + 1u; i <= curDow; ++i) {
      pagesPerDay[i] = 0u;
      minsPerDay[i] = 0u;
    }
  }

  // Shift 30-day rolling pages array and clear elapsed minsPerDay30 ring slots
  if (delta >= 30u) {
    for (size_t i = 0u; i < 30u; ++i) {
      pagesPerDay30[i] = 0u;
      minsPerDay30[i] = 0u;
    }
  } else {
    const size_t d = static_cast<size_t>(delta);
    for (size_t i = 0u; i + d < 30u; ++i) {
      pagesPerDay30[i] = pagesPerDay30[i + d];
    }
    for (size_t i = 30u - d; i < 30u; ++i) {
      pagesPerDay30[i] = 0u;
    }
    for (uint32_t k = 1u; k <= delta; ++k) {
      minsPerDay30[(lastReadDay + k) % 30u] = 0u;
    }
  }
  monthlyMinutes = rollingMonthlyMinutes();

  // Calendar-year & calendar-month rollover:
  // - Crossing Jan 1 (e.g., 2026-12-31 -> 2027-01-01) resets all 12 yearly buckets
  //   so prior-year stats never impact the new year, while preserving streakDays if delta == 1.
  // - Within the same year, Jan..Dec are distinct buckets (0..11) and skipped/new months zero cleanly.
  const CivilDate prevDate = civilFromEpochDay(lastReadDay);
  const CivilDate curDate = civilFromEpochDay(todayDay);
  if (curDate.year > prevDate.year) {
    for (size_t i = 0u; i < 12u; ++i) {
      yearlyPages[i] = 0u;
      yearlyMinutes[i] = 0u;
    }
  } else if (curDate.month > prevDate.month) {
    for (unsigned m = prevDate.month + 1u; m <= curDate.month; ++m) {
      const size_t b = static_cast<size_t>(m - 1u);
      yearlyPages[b] = 0u;
      yearlyMinutes[b] = 0u;
    }
  }

  if (delta > 1u) {
    streakDays = 0u;
  }
  lastReadDay = todayDay;
  todayPages = 0u;
  todayMinutes = 0u;
}

uint32_t ReadingStats::advanceManualDay() {
  const uint32_t base = std::max(lastKnownEpochDay, lastReadDay);
  const uint32_t nextDay = base + 1u;
  rolloverToDay(nextDay);
  lastKnownEpochDay = nextDay;
  return nextDay;
}

uint32_t ReadingStats::resolveEffectiveDay(uint32_t rtcDay) const {
  if (rtcDay >= 10000u) {
    return rtcDay > lastKnownEpochDay ? rtcDay : lastKnownEpochDay;
  }
  if (lastKnownEpochDay != 0u) return lastKnownEpochDay;
  return lastReadDay;
}

void ReadingStats::recordSessionSeconds(uint32_t todayDay, uint32_t pagesRead, uint32_t secondsRead,
                                        const char* bookTitle, uint8_t progressPercent,
                                        bool bookFinished) {
  const bool newBook = (bookTitle != nullptr && bookTitle[0] != '\0' &&
                        !truncatedTitleEquals(lastBookTitle, bookTitle));
  if (newBook) {
    if (booksStarted < 0xFFFFu) ++booksStarted;
    lastBookMinutes = 0u;
    lastBookSeconds = 0u;
  }
  if (bookTitle != nullptr && bookTitle[0] != '\0') {
    setLastBookTitle(bookTitle);
  }
  lastBookPercent = progressPercent > 100u ? 100u : progressPercent;
  if (bookFinished) {
    const uint32_t th = fnv1aTitleHash(lastBookTitle);
    if (th != 0u && th != lastFinishedBookHash) {
      if (booksFinished < 0xFFFFu) ++booksFinished;
      lastFinishedBookHash = th;
    }
  }

  const uint32_t prevMins = lastBookSeconds / 60u;
  const uint32_t maxU32 = 0xFFFFFFFFu;
  lastBookSeconds = (secondsRead > maxU32 - lastBookSeconds) ? maxU32 : (lastBookSeconds + secondsRead);
  const uint32_t newMins = lastBookSeconds / 60u;
  lastBookMinutes = newMins;
  const uint32_t deltaMins = newMins > prevMins ? (newMins - prevMins) : 0u;
  totalMinutes += deltaMins;

  if (pagesRead == 0u && deltaMins == 0u) return;

  if (todayDay != 0u) {
    const uint32_t prevDay = lastReadDay;
    const uint32_t prevTodayPages = todayPages;
    rolloverToDay(todayDay);
    if (pagesRead > 0u || deltaMins > 0u) {
      if (prevDay == 0u || (todayDay > prevDay && (todayDay - prevDay) > 1u)) {
        streakDays = 1u;
      } else if (todayDay > prevDay && (todayDay - prevDay) == 1u) {
        if (streakDays < 0xFFFFFFFFu) streakDays += 1u;
      } else if (prevTodayPages == 0u && streakDays == 0u) {
        streakDays = 1u;
      }
      if (streakDays > bestStreakDays) bestStreakDays = streakDays;
    }
  }

  const size_t wb = weekBucket(todayDay != 0u ? todayDay : lastReadDay);
  const size_t yb = todayDay != 0u ? yearBucket(todayDay) : 0u;
  if (deltaMins > 0u) {
    todayMinutes += deltaMins;
    minsPerDay[wb] = satAddU16(minsPerDay[wb], deltaMins);
    const size_t mb = static_cast<size_t>((todayDay != 0u ? todayDay : lastReadDay) % 30u);
    minsPerDay30[mb] = satAddU16(minsPerDay30[mb], deltaMins);
    monthlyMinutes = rollingMonthlyMinutes();
    yearlyMinutes[yb] = satAddU16(yearlyMinutes[yb], deltaMins);
  }
  if (pagesRead > 0u) {
    totalPages += pagesRead;
    todayPages += pagesRead;
    pagesPerDay[wb] = satAddU16(pagesPerDay[wb], pagesRead);
    pagesPerDay30[29] = satAddU16(pagesPerDay30[29], pagesRead);
    yearlyPages[yb] = satAddU16(yearlyPages[yb], pagesRead);
  }
}

void ReadingStats::recordSession(uint32_t todayDay, uint32_t pagesRead, uint32_t minutesRead,
                                 const char* bookTitle, uint8_t progressPercent,
                                 bool bookFinished) {
  const uint32_t cappedMins = minutesRead > (0xFFFFFFFFu / 60u) ? (0xFFFFFFFFu / 60u) : minutesRead;
  recordSessionSeconds(todayDay, pagesRead, cappedMins * 60u, bookTitle, progressPercent, bookFinished);
}

bool ReadingStats::verifyCrc(ByteReader& r) {
  const uint32_t sz = r.size();
  if ((sz != kReadingStatsV1TotalSize && sz != kReadingStatsV2TotalSize && sz != kReadingStatsTotalSize) ||
      !r.seek(0u)) {
    return false;
  }
  uint8_t buf[kReadingStatsTotalSize] = {};
  if (r.read(buf, sz) != sz) return false;
  for (size_t i = 0u; i < 4u; ++i) {
    if (buf[i] != kReadingStatsMagic[i]) return false;
  }
  if (sz == kReadingStatsV1TotalSize) {
    if (buf[4] != kReadingStatsVersionV1) return false;
    const uint32_t actual = crc32Finalize(crc32Update(0xFFFFFFFFu, buf, kReadingStatsV1PayloadSize));
    return actual == readU32Le(&buf[kReadingStatsV1PayloadSize]);
  }
  if (sz == kReadingStatsV2TotalSize) {
    if (buf[4] != kReadingStatsVersionV2) return false;
    const uint32_t actual = crc32Finalize(crc32Update(0xFFFFFFFFu, buf, kReadingStatsV2PayloadSize));
    return actual == readU32Le(&buf[kReadingStatsV2PayloadSize]);
  }
  if (buf[4] != kReadingStatsVersion) return false;
  const uint32_t actual = crc32Finalize(crc32Update(0xFFFFFFFFu, buf, kReadingStatsPayloadSize));
  return actual == readU32Le(&buf[kReadingStatsPayloadSize]);
}

bool ReadingStats::load(ByteReader& r) {
  reset();
  const uint32_t sz = r.size();
  if ((sz != kReadingStatsV1TotalSize && sz != kReadingStatsV2TotalSize && sz != kReadingStatsTotalSize) ||
      !r.seek(0u)) {
    return false;
  }
  uint8_t buf[kReadingStatsTotalSize] = {};
  if (r.read(buf, sz) != sz) return false;
  for (size_t i = 0u; i < 4u; ++i) {
    if (buf[i] != kReadingStatsMagic[i]) return false;
  }

  const bool isV1 = (sz == kReadingStatsV1TotalSize && buf[4] == kReadingStatsVersionV1);
  const bool isV2 = (sz == kReadingStatsV2TotalSize && buf[4] == kReadingStatsVersionV2);
  const bool isV3 = (sz == kReadingStatsTotalSize && buf[4] == kReadingStatsVersion);
  if (!isV1 && !isV2 && !isV3) return false;

  const size_t payloadLen =
      isV1 ? kReadingStatsV1PayloadSize : (isV2 ? kReadingStatsV2PayloadSize : kReadingStatsPayloadSize);
  const uint32_t actual = crc32Finalize(crc32Update(0xFFFFFFFFu, buf, payloadLen));
  if (actual != readU32Le(&buf[payloadLen])) return false;

  lastBookPercent = buf[5] > 100u ? 100u : buf[5];
  booksStarted = readU16Le(&buf[6]);
  booksFinished = readU16Le(&buf[8]);
  totalPages = readU32Le(&buf[12]);
  totalMinutes = readU32Le(&buf[16]);
  lastReadDay = readU32Le(&buf[20]);
  const uint32_t rawStreak = readU32Le(&buf[24]);
  streakDays = rawStreak & 0xFFFFu;
  bestStreakDays = (rawStreak >> 16) & 0xFFFFu;
  if (bestStreakDays < streakDays) bestStreakDays = streakDays;
  todayPages = readU32Le(&buf[28]);
  for (size_t i = 0u; i < 7u; ++i) {
    pagesPerDay[i] = readU16Le(&buf[32u + i * 2u]);
  }
  std::memcpy(lastBookTitle, &buf[46], kReadingStatsTitleCap);
  lastBookTitle[kReadingStatsTitleCap - 1u] = '\0';
  lastBookMinutes = readU32Le(&buf[110]);
  lastBookSeconds = readU32Le(&buf[114]);
  if (lastBookSeconds == 0u && lastBookMinutes > 0u) {
    const uint32_t capped = lastBookMinutes > (0xFFFFFFFFu / 60u) ? (0xFFFFFFFFu / 60u) : lastBookMinutes;
    lastBookSeconds = capped * 60u;
  }

  if (isV1) {
    // Seamless v1 -> v3 migration in RAM
    dailyGoalMinutes = kDefaultDailyGoalMinutes;
    for (size_t i = 0u; i < 7u; ++i) {
      pagesPerDay30[23u + i] = pagesPerDay[i];
    }
    const size_t yb = lastReadDay != 0u ? yearBucket(lastReadDay) : 0u;
    yearlyPages[yb] = static_cast<uint16_t>(std::min<uint32_t>(0xFFFFu, totalPages));
    yearlyMinutes[yb] = static_cast<uint16_t>(std::min<uint32_t>(0xFFFFu, totalMinutes));
    monthlyMinutes = totalMinutes;
    if (lastReadDay >= 10000u) lastKnownEpochDay = lastReadDay;
    return true;
  }

  const uint16_t goal = readU16Le(&buf[118]);
  dailyGoalMinutes = goal == 0u ? kDefaultDailyGoalMinutes : goal;
  todayMinutes = readU32Le(&buf[120]);
  for (size_t i = 0u; i < 7u; ++i) {
    minsPerDay[i] = readU16Le(&buf[124u + i * 2u]);
  }
  for (size_t i = 0u; i < 30u; ++i) {
    pagesPerDay30[i] = readU16Le(&buf[138u + i * 2u]);
  }
  for (size_t i = 0u; i < 12u; ++i) {
    yearlyPages[i] = readU16Le(&buf[198u + i * 2u]);
    yearlyMinutes[i] = readU16Le(&buf[222u + i * 2u]);
  }
  const uint32_t lo = static_cast<uint32_t>(readU16Le(&buf[10]));
  const uint32_t hi = static_cast<uint32_t>(readU16Le(&buf[250]));
  lastFinishedBookHash = lo | (hi << 16);

  if (isV2) {
    // Seamless v2 -> v3 migration: seed minsPerDay30 ring buffer from 7-day history.
    for (size_t i = 0u; i < 7u; ++i) {
      const uint32_t back = static_cast<uint32_t>(6u - i);
      if (lastReadDay >= back) {
        minsPerDay30[(lastReadDay - back) % 30u] = minsPerDay[i];
      }
    }
    if (todayMinutes > 0u && minsPerDay30[lastReadDay % 30u] == 0u) {
      minsPerDay30[lastReadDay % 30u] = static_cast<uint16_t>(std::min<uint32_t>(0xFFFFu, todayMinutes));
    }
    monthlyMinutes = rollingMonthlyMinutes();
    if (lastReadDay >= 10000u) lastKnownEpochDay = lastReadDay;
    return true;
  }

  for (size_t i = 0u; i < 30u; ++i) {
    minsPerDay30[i] = readU16Le(&buf[252u + i * 2u]);
  }
  lastKnownEpochDay = readU32Le(&buf[312]);
  if (lastKnownEpochDay == 0u && lastReadDay >= 10000u) lastKnownEpochDay = lastReadDay;
  monthlyMinutes = rollingMonthlyMinutes();
  sanitizeYearlyBuckets();
  return true;
}

bool ReadingStats::loadWithBackup(ByteReader& primary, ByteReader* backup, ReadingStats& out, bool& usedBackup) {
  usedBackup = false;
  if (out.load(primary)) return true;
  if (backup != nullptr && out.load(*backup)) {
    usedBackup = true;
    return true;
  }
  out.reset();
  return false;
}

bool ReadingStats::save(ByteWriter& w) const {
  uint8_t buf[kReadingStatsTotalSize] = {};
  for (size_t i = 0u; i < 4u; ++i) buf[i] = kReadingStatsMagic[i];
  buf[4] = kReadingStatsVersion;
  buf[5] = lastBookPercent > 100u ? 100u : lastBookPercent;
  writeU16Le(&buf[6], booksStarted);
  writeU16Le(&buf[8], booksFinished);
  writeU32Le(&buf[12], totalPages);
  writeU32Le(&buf[16], totalMinutes);
  writeU32Le(&buf[20], lastReadDay);
  const uint32_t packedStreak = (std::min<uint32_t>(streakDays, 0xFFFFu)) |
                                (std::min<uint32_t>(bestStreakDays, 0xFFFFu) << 16);
  writeU32Le(&buf[24], packedStreak);
  writeU32Le(&buf[28], todayPages);
  for (size_t i = 0u; i < 7u; ++i) {
    writeU16Le(&buf[32u + i * 2u], pagesPerDay[i]);
  }
  std::memcpy(&buf[46], lastBookTitle, kReadingStatsTitleCap);
  buf[46u + kReadingStatsTitleCap - 1u] = '\0';
  writeU32Le(&buf[110], lastBookMinutes);
  writeU32Le(&buf[114], lastBookSeconds);
  writeU16Le(&buf[118], dailyGoalMinutes);
  writeU32Le(&buf[120], todayMinutes);
  for (size_t i = 0u; i < 7u; ++i) {
    writeU16Le(&buf[124u + i * 2u], minsPerDay[i]);
  }
  for (size_t i = 0u; i < 30u; ++i) {
    writeU16Le(&buf[138u + i * 2u], pagesPerDay30[i]);
  }
  for (size_t i = 0u; i < 12u; ++i) {
    writeU16Le(&buf[198u + i * 2u], yearlyPages[i]);
    writeU16Le(&buf[222u + i * 2u], yearlyMinutes[i]);
  }
  writeU16Le(&buf[10], static_cast<uint16_t>(lastFinishedBookHash & 0xFFFFu));
  writeU32Le(&buf[246], rollingMonthlyMinutes());
  writeU16Le(&buf[250], static_cast<uint16_t>((lastFinishedBookHash >> 16) & 0xFFFFu));
  for (size_t i = 0u; i < 30u; ++i) {
    writeU16Le(&buf[252u + i * 2u], minsPerDay30[i]);
  }
  writeU32Le(&buf[312], lastKnownEpochDay);
  const uint32_t crc = crc32Finalize(crc32Update(0xFFFFFFFFu, buf, kReadingStatsPayloadSize));
  writeU32Le(&buf[kReadingStatsPayloadSize], crc);
  return w.write(buf, kReadingStatsTotalSize) == kReadingStatsTotalSize;
}

bool isMorningEditionBoilerplate(const std::string& rawTitle) {
  size_t a = 0u;
  size_t b = rawTitle.size();
  while (a < b && (rawTitle[a] == ' ' || rawTitle[a] == '\t' || rawTitle[a] == '\r' || rawTitle[a] == '\n')) ++a;
  while (b > a && (rawTitle[b - 1u] == ' ' || rawTitle[b - 1u] == '\t' || rawTitle[b - 1u] == '\r' || rawTitle[b - 1u] == '\n')) --b;
  if (b - a == 0u) return true;
  const std::string trimmed = rawTitle.substr(a, b - a);
  static const char* const kRomanPrefixes[10] = {
      "I. ", "II. ", "III. ", "IV. ", "V. ", "VI. ", "VII. ", "VIII. ", "IX. ", "X. ",
  };
  for (const char* rp : kRomanPrefixes) {
    const size_t rLen = std::strlen(rp);
    if (trimmed.size() >= rLen && trimmed.compare(0u, rLen, rp) == 0) return true;
  }
  std::string low = trimmed;
  for (char& ch : low) {
    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
  }
  static const char* const kBoilerplate[13] = {
      "cover", "table of contents", "front page", "corroborated wire",
      "the morning edition", "daily briefing", "weather", "local",
      "sports", "markets", "editorial", "masthead", "index",
  };
  for (const char* bp : kBoilerplate) {
    if (low == bp) return true;
  }
  return trimmed.size() < 18u;
}

}  // namespace inkcards
