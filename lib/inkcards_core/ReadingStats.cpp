#include "ReadingStats.h"

#include <algorithm>
#include <cstring>

#include "Fnv.h"
#include "InkCardsSerialization.h"
#include "TimeUtil.h"
#include "Utf8Util.h"

namespace inkcards {

namespace {

uint16_t satAddU16(uint16_t cur, uint32_t add) {
  const uint32_t sum = static_cast<uint32_t>(cur) + add;
  return static_cast<uint16_t>(std::min<uint32_t>(0xFFFFu, sum));
}

uint32_t satAddU32(uint32_t cur, uint32_t add) {
  constexpr uint32_t kMaxU32 = 0xFFFFFFFFu;
  return (add > kMaxU32 - cur) ? kMaxU32 : (cur + add);
}

// Day-of-week index for a Unix epoch day (1970-01-01 = Thursday = 4):
// 0 = Sunday, 1 = Monday, ..., 6 = Saturday.
size_t weekBucket(uint32_t epochDay) { return static_cast<size_t>(((epochDay % 7u) + 4u) % 7u); }

// Distinct Gregorian calendar month bucket: Jan=0, Feb=1, ..., Dec=11.
size_t yearBucket(uint32_t day) {
  int y = 0;
  int m = 0;
  int d = 0;
  civilFromEpochDay(day, y, m, d);
  return (m >= 1 && m <= 12) ? static_cast<size_t>(m - 1) : 0u;
}

int yearFromEpochDay(uint32_t day) {
  int y = 0;
  int m = 0;
  int d = 0;
  civilFromEpochDay(day, y, m, d);
  return y;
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
  const size_t n = std::min(std::strlen(s), kReadingStatsTitleCap - 1u);
  const uint32_t h = fnv1a32(s, n);
  return h == 0u ? 1u : h;
}

}  // namespace

void ReadingStats::reset() { *this = ReadingStats{}; }

void ReadingStats::setLastBookTitle(const char* title) {
  if (title == lastBookTitle) return;
  if (title == nullptr) {
    std::memset(lastBookTitle, 0, sizeof(lastBookTitle));
    return;
  }
  const size_t srcLen = std::strlen(title);
  const size_t copyLen = utf8SafePrefixLen(title, srcLen, kReadingStatsTitleCap - 1u);
  std::memmove(lastBookTitle, title, copyLen);
  std::memset(lastBookTitle + copyLen, 0, sizeof(lastBookTitle) - copyLen);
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
  const int curYear = yearFromEpochDay(anchor);
  const size_t curMonth = yearBucket(anchor);

  auto trimExcess = [curMonth](uint16_t buckets[12], uint32_t curSum, uint32_t total) {
    uint32_t excess = curSum - total;
    // Pass 1: trim strictly outside the active 30-day window (dist > 1).
    for (size_t m = 0u; m < 12u && excess > 0u; ++m) {
      const size_t dist = (curMonth >= m) ? (curMonth - m) : (m - curMonth);
      if (dist <= 1u) continue;
      const uint32_t drop = std::min<uint32_t>(buckets[m], excess);
      buckets[m] = static_cast<uint16_t>(buckets[m] - drop);
      excess -= drop;
    }
    // Pass 2: trim current month.
    if (excess > 0u) {
      const uint32_t drop = std::min<uint32_t>(buckets[curMonth], excess);
      buckets[curMonth] = static_cast<uint16_t>(buckets[curMonth] - drop);
      excess -= drop;
    }
    // Pass 3: finish trimming any remaining excess from adjacent (dist == 1) months.
    for (size_t m = 0u; m < 12u && excess > 0u; ++m) {
      if (m == curMonth) continue;
      const size_t dist = (curMonth >= m) ? (curMonth - m) : (m - curMonth);
      if (dist != 1u) continue;
      const uint32_t drop = std::min<uint32_t>(buckets[m], excess);
      buckets[m] = static_cast<uint16_t>(buckets[m] - drop);
      excess -= drop;
    }
  };

  // Minutes
  if (totalMinutes == 0u) {
    for (size_t i = 0u; i < 12u; ++i) yearlyMinutes[i] = 0u;
  } else {
    const uint32_t rollMins = rollingMonthlyMinutes();
    if (rollMins == totalMinutes) {
      uint16_t rebuiltMins[12] = {};
      for (uint32_t d = 0u; d < 30u; ++d) {
        if (anchor < d) break;
        const uint32_t day = anchor - d;
        if (yearFromEpochDay(day) != curYear) continue;
        const uint32_t mv = minsPerDay30[day % 30u];
        if (mv > 0u) {
          const size_t mb = yearBucket(day);
          rebuiltMins[mb] = satAddU16(rebuiltMins[mb], mv);
        }
      }
      for (size_t i = 0u; i < 12u; ++i) yearlyMinutes[i] = rebuiltMins[i];
    } else if (yearlyMinutesSum() > totalMinutes) {
      // Heal legacy pre-v12.11 ghost buckets (e.g., spurious October) even for >30d users
      // while keeping totalMinutes authoritative.
      trimExcess(yearlyMinutes, yearlyMinutesSum(), totalMinutes);
    }
  }

  // Pages
  if (totalPages == 0u) {
    for (size_t i = 0u; i < 12u; ++i) yearlyPages[i] = 0u;
  } else {
    const uint32_t rollPages = monthlyPages();
    if (rollPages == totalPages) {
      uint16_t rebuiltPages[12] = {};
      for (uint32_t d = 0u; d < 30u; ++d) {
        if (anchor < d) break;
        const uint32_t day = anchor - d;
        if (yearFromEpochDay(day) != curYear) continue;
        const uint32_t pv = pagesPerDay30[static_cast<size_t>(29u - d)];
        if (pv > 0u) {
          const size_t mb = yearBucket(day);
          rebuiltPages[mb] = satAddU16(rebuiltPages[mb], pv);
        }
      }
      for (size_t i = 0u; i < 12u; ++i) yearlyPages[i] = rebuiltPages[i];
    } else if (yearlyPagesSum() > totalPages) {
      trimExcess(yearlyPages, yearlyPagesSum(), totalPages);
    }
  }
}

uint32_t ReadingStats::effectiveDailyGoalMinutes() const {
  return std::max<uint32_t>(kMinDailyGoalMinutes, static_cast<uint32_t>(dailyGoalMinutes));
}

bool ReadingStats::goalMetToday() const { return todayMinutes >= effectiveDailyGoalMinutes(); }

uint8_t ReadingStats::goalProgressPercent() const {
  const uint32_t effGoal = effectiveDailyGoalMinutes();
  const uint64_t pct = (static_cast<uint64_t>(todayMinutes) * 100ULL) / static_cast<uint64_t>(effGoal);
  return static_cast<uint8_t>(std::min<uint64_t>(100ULL, pct));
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
      const bool metGoalOnUnsetDay = goalMetToday();
      // Clear all unset-RTC buckets while preserving active streakDays!
      for (size_t i = 0u; i < 7u; ++i) {
        pagesPerDay[i] = 0u;
        minsPerDay[i] = 0u;
      }
      for (size_t i = 0u; i < 30u; ++i) {
        pagesPerDay30[i] = 0u;
        minsPerDay30[i] = 0u;
      }
      for (size_t i = 0u; i < 12u; ++i) {
        yearlyPages[i] = 0u;
        yearlyMinutes[i] = 0u;
      }
      todayPages = 0u;
      todayMinutes = 0u;
      // Suppress streak bump for the rest of this RTC day only if today's goal was already credited.
      skipNextSameDayStreakBump_ = metGoalOnUnsetDay;
    }
    monthlyMinutes = rollingMonthlyMinutes();
    return;
  }
  if (todayDay <= lastReadDay) return;

  const uint32_t delta = todayDay - lastReadDay;

  // Underflow-safe Sunday-Saturday calendar week rollover (avoids epochDay < 3 uint32_t wrap).
  const size_t prevDow = weekBucket(lastReadDay);
  if (delta >= (7u - static_cast<uint32_t>(prevDow))) {
    for (size_t i = 0u; i < 7u; ++i) {
      pagesPerDay[i] = 0u;
      minsPerDay[i] = 0u;
    }
  } else {
    const size_t curDow = weekBucket(todayDay);
    for (size_t i = prevDow + 1u; i <= curDow; ++i) {
      pagesPerDay[i] = 0u;
      minsPerDay[i] = 0u;
    }
  }

  // Shift 30-day rolling pages array and clear elapsed minsPerDay30 ring slots.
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
      minsPerDay30[((lastReadDay % 30u) + (k % 30u)) % 30u] = 0u;
    }
  }
  monthlyMinutes = rollingMonthlyMinutes();

  int prevY = 0, prevM = 0, prevD = 0;
  int curY = 0, curM = 0, curD = 0;
  civilFromEpochDay(lastReadDay, prevY, prevM, prevD);
  civilFromEpochDay(todayDay, curY, curM, curD);
  if (curY > prevY) {
    for (size_t i = 0u; i < 12u; ++i) {
      yearlyPages[i] = 0u;
      yearlyMinutes[i] = 0u;
    }
  } else if (curM > prevM) {
    for (int m = prevM + 1; m <= curM; ++m) {
      const size_t b = static_cast<size_t>(m - 1);
      yearlyPages[b] = 0u;
      yearlyMinutes[b] = 0u;
    }
  }

  // Streak only survives into the next day if yesterday met the daily reading goal.
  if (delta > 1u || !goalMetToday()) {
    streakDays = 0u;
  }
  skipNextSameDayStreakBump_ = false;
  lastReadDay = todayDay;
  todayPages = 0u;
  todayMinutes = 0u;
}

uint32_t ReadingStats::advanceManualDay() {
  const uint32_t base = std::max(lastKnownEpochDay, lastReadDay);
  if (base == 0xFFFFFFFFu) return base;
  const uint32_t nextDay = base + 1u;
  const bool metGoalOnCurrentDay = goalMetToday();
  rolloverToDay(nextDay);
  if (!metGoalOnCurrentDay) {
    streakDays = 0u;
  }
  if (nextDay >= 10000u) lastKnownEpochDay = nextDay;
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
  const bool hasTitle = (bookTitle != nullptr && bookTitle[0] != '\0');
  const bool switchedTitle = hasTitle && !truncatedTitleEquals(lastBookTitle, bookTitle);
  if (switchedTitle) {
    const uint32_t th = fnv1aTitleHash(bookTitle);
    const bool alreadySeen = (th != 0u) &&
                             (std::find(seenBookHashes_.begin(), seenBookHashes_.end(), th) != seenBookHashes_.end());
    if (!alreadySeen) {
      if (th != 0u) seenBookHashes_.push_back(th);
      if (booksStarted < 0xFFFFu) ++booksStarted;
    }
    lastBookMinutes = 0u;
    lastBookSeconds = 0u;
  } else if (hasTitle) {
    const uint32_t th = fnv1aTitleHash(bookTitle);
    if (th != 0u &&
        std::find(seenBookHashes_.begin(), seenBookHashes_.end(), th) == seenBookHashes_.end()) {
      seenBookHashes_.push_back(th);
    }
  }
  if (hasTitle) {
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
  lastBookSeconds = satAddU32(lastBookSeconds, secondsRead);
  const uint32_t newMins = lastBookSeconds / 60u;
  lastBookMinutes = newMins;
  const uint32_t deltaMins = newMins > prevMins ? (newMins - prevMins) : 0u;
  totalMinutes = satAddU32(totalMinutes, deltaMins);

  const bool backwardClock = (todayDay != 0u && lastReadDay != 0u && todayDay < lastReadDay);
  if (todayDay != 0u) {
    rolloverToDay(todayDay);
  }

  if (pagesRead == 0u && deltaMins == 0u) return;

  // On backward clock jumps, keep lifetime totals accurate without corrupting recent ring/week/year buckets.
  if (backwardClock) {
    if (pagesRead > 0u) totalPages = satAddU32(totalPages, pagesRead);
    return;
  }

  const uint32_t effDay = todayDay != 0u ? todayDay : lastReadDay;
  const size_t wb = weekBucket(effDay);
  const size_t yb = effDay != 0u ? yearBucket(effDay) : 0u;
  const bool wasGoalMet = goalMetToday();
  if (deltaMins > 0u) {
    todayMinutes = satAddU32(todayMinutes, deltaMins);
    minsPerDay[wb] = satAddU16(minsPerDay[wb], deltaMins);
    minsPerDay30[static_cast<size_t>(effDay % 30u)] = satAddU16(minsPerDay30[static_cast<size_t>(effDay % 30u)], deltaMins);
    monthlyMinutes = rollingMonthlyMinutes();
    yearlyMinutes[yb] = satAddU16(yearlyMinutes[yb], deltaMins);
    if (!skipNextSameDayStreakBump_ && !wasGoalMet && goalMetToday()) {
      if (streakDays < 0xFFFFFFFFu) streakDays += 1u;
      if (streakDays > bestStreakDays) bestStreakDays = streakDays;
    }
  }
  if (pagesRead > 0u) {
    totalPages = satAddU32(totalPages, pagesRead);
    todayPages = satAddU32(todayPages, pagesRead);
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

size_t ReadingStats::splitSessionByLocalMidnight(uint32_t startDay, uint32_t startSecOfDay,
                                                 uint32_t totalSeconds, uint32_t totalPages,
                                                 SessionDaySegment out[kMaxSessionSegments]) {
  if (out == nullptr) return 0u;
  for (size_t i = 0u; i < kMaxSessionSegments; ++i) out[i] = SessionDaySegment{};
  if (totalSeconds == 0u && totalPages == 0u) return 0u;
  if (startDay == 0u || startSecOfDay >= kSecondsPerDay || totalSeconds == 0u) {
    out[0] = SessionDaySegment{startDay, totalSeconds, totalPages};
    return 1u;
  }

  size_t count = 0u;
  uint32_t curDay = startDay;
  uint32_t secOfDay = startSecOfDay;
  uint32_t rem = totalSeconds;
  while (rem > 0u) {
    const uint32_t avail = kSecondsPerDay - secOfDay;
    const uint32_t take = rem < avail ? rem : avail;
    if (count < kMaxSessionSegments) {
      out[count] = SessionDaySegment{curDay, take, 0u};
      ++count;
    } else {
      // Fold overflow middle days into slot [kMaxSessionSegments - 2] so startDay & final day stay intact.
      out[kMaxSessionSegments - 2u].seconds = satAddU32(out[kMaxSessionSegments - 2u].seconds,
                                                        out[kMaxSessionSegments - 1u].seconds);
      out[kMaxSessionSegments - 1u] = SessionDaySegment{curDay, take, 0u};
    }
    rem -= take;
    if (rem > 0u) {
      if (curDay == 0xFFFFFFFFu) {
        out[count - 1u].seconds = satAddU32(out[count - 1u].seconds, rem);
        break;
      }
      ++curDay;
      secOfDay = 0u;
    }
  }

  assignPagesByDay(out, count, nullptr, 0u, totalPages);
  return count;
}

void ReadingStats::assignPagesByDay(SessionDaySegment* segs, size_t segCount,
                                    const SessionDaySegment* dayPages, size_t dayPageCount,
                                    uint32_t totalPages) {
  if (segs == nullptr || segCount == 0u) return;
  for (size_t i = 0u; i < segCount; ++i) segs[i].pages = 0u;
  if (totalPages == 0u) return;
  if (segCount == 1u) {
    segs[0].pages = totalPages;
    return;
  }

  if (dayPages != nullptr && dayPageCount > 0u) {
    uint32_t assigned = 0u;
    for (size_t p = 0u; p < dayPageCount; ++p) {
      const uint32_t dp = dayPages[p].epochDay;
      const uint32_t cnt = dayPages[p].pages;
      if (cnt == 0u) continue;
      size_t target = segCount - 1u;
      if (dp <= segs[0].epochDay) {
        target = 0u;
      } else if (dp >= segs[segCount - 1u].epochDay) {
        target = segCount - 1u;
      } else {
        target = 0u;
        for (size_t s = 0u; s < segCount; ++s) {
          if (segs[s].epochDay <= dp) target = s;
          else break;
        }
      }
      segs[target].pages = satAddU32(segs[target].pages, cnt);
      assigned = satAddU32(assigned, cnt);
    }
    if (assigned < totalPages) {
      segs[segCount - 1u].pages = satAddU32(segs[segCount - 1u].pages, totalPages - assigned);
    } else if (assigned > totalPages) {
      uint32_t excess = assigned - totalPages;
      for (size_t s = segCount; s > 0u && excess > 0u; --s) {
        const uint32_t drop = std::min(segs[s - 1u].pages, excess);
        segs[s - 1u].pages -= drop;
        excess -= drop;
      }
    }
    return;
  }

  uint64_t totalSecs = 0u;
  for (size_t i = 0u; i < segCount; ++i) totalSecs += segs[i].seconds;
  if (totalSecs == 0u) {
    segs[segCount - 1u].pages = totalPages;
    return;
  }
  uint32_t assigned = 0u;
  for (size_t i = 0u; i < segCount; ++i) {
    if (i + 1u == segCount) {
      segs[i].pages = totalPages - assigned;
    } else {
      const uint32_t share = static_cast<uint32_t>((static_cast<uint64_t>(totalPages) * segs[i].seconds) / totalSecs);
      segs[i].pages = share;
      assigned += share;
    }
  }
}

SessionRecordSummary ReadingStats::recordSessionSegments(const SessionDaySegment* segs, size_t segCount,
                                                         const char* bookTitle, uint8_t progressPercent,
                                                         bool bookFinished) {
  SessionRecordSummary sum;
  if (segs == nullptr || segCount == 0u) return sum;

  const size_t lastIdx = segCount - 1u;
  const uint32_t finalDay = segs[lastIdx].epochDay;
  for (size_t i = 0u; i < segCount; ++i) {
    const SessionDaySegment& seg = segs[i];
    const bool isLast = (i == lastIdx);
    const uint8_t segPct = isLast ? progressPercent : lastBookPercent;
    const bool segFin = isLast ? bookFinished : false;
    const uint32_t minsBefore = totalMinutes;
    recordSessionSeconds(seg.epochDay, seg.pages, seg.seconds, bookTitle, segPct, segFin);
    const uint32_t credited = totalMinutes >= minsBefore ? (totalMinutes - minsBefore) : 0u;

    sum.totalSeconds = satAddU32(sum.totalSeconds, seg.seconds);
    sum.totalPages = satAddU32(sum.totalPages, seg.pages);
    sum.totalCreditedMinutes = satAddU32(sum.totalCreditedMinutes, credited);
    if (seg.seconds > 0u || seg.pages > 0u) {
      if (sum.dayCount == 0u) sum.firstDay = seg.epochDay;
      if (sum.dayCount < 0xFFu && (sum.dayCount == 0u || seg.epochDay != sum.lastDay)) {
        ++sum.dayCount;
      }
      sum.lastDay = seg.epochDay;
    }
    if (isLast || seg.epochDay == finalDay) {
      sum.lastDaySeconds = satAddU32(sum.lastDaySeconds, seg.seconds);
      sum.lastDayCreditedMinutes = satAddU32(sum.lastDayCreditedMinutes, credited);
    } else {
      sum.priorDaysSeconds = satAddU32(sum.priorDaysSeconds, seg.seconds);
      sum.priorDaysCreditedMinutes = satAddU32(sum.priorDaysCreditedMinutes, credited);
    }
  }
  sum.crossedMidnight = (sum.dayCount >= 2u && sum.priorDaysSeconds > 0u && sum.lastDaySeconds > 0u);
  return sum;
}

std::string ReadingStats::formatSessionSplit(const SessionRecordSummary& summary, uint32_t totalSessionMinutes) {
  if (!summary.crossedMidnight) return "";
  auto fmtMmDd = [](uint32_t epochDay) -> std::string {
    int y = 0, m = 0, d = 0;
    civilFromEpochDay(epochDay, y, m, d);
    char buf[6] = {
        static_cast<char>('0' + ((m / 10) % 10)),
        static_cast<char>('0' + (m % 10)),
        '/',
        static_cast<char>('0' + ((d / 10) % 10)),
        static_cast<char>('0' + (d % 10)),
        '\0',
    };
    return std::string(buf);
  };

  uint32_t priorMins = summary.priorDaysSeconds / 60u;
  uint32_t lastMins = summary.lastDaySeconds / 60u;
  if (priorMins + lastMins < totalSessionMinutes) {
    const uint32_t priorRem = summary.priorDaysSeconds % 60u;
    const uint32_t lastRem = summary.lastDaySeconds % 60u;
    if (priorRem >= lastRem) ++priorMins;
    else ++lastMins;
  }
  const std::string priorDur = priorMins == 0u ? std::string("<1m") : formatDuration(priorMins);
  const std::string lastDur = lastMins == 0u ? std::string("<1m") : formatDuration(lastMins);
  const std::string leftDate = fmtMmDd(summary.firstDay) + (summary.dayCount > 2u ? "+" : "");
  return leftDate + " " + priorDur + " \xC2\xB7 " + fmtMmDd(summary.lastDay) + " " + lastDur;
}

namespace {

bool verifyStreamCrc(ByteReader& r, size_t payloadLen, uint32_t& outCrc) {
  if (!r.seek(0u)) return false;
  uint8_t chunk[64] = {};
  uint32_t crc = 0xFFFFFFFFu;
  size_t remaining = payloadLen;
  while (remaining > 0u) {
    const size_t want = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
    if (r.read(chunk, want) != want) return false;
    crc = crc32Update(crc, chunk, want);
    remaining -= want;
  }
  uint32_t stored = 0u;
  if (!readU32(r, stored)) return false;
  outCrc = crc32Finalize(crc);
  return outCrc == stored;
}

}  // namespace

bool ReadingStats::verifyCrc(ByteReader& r) {
  const uint32_t sz = r.size();
  if ((sz != kReadingStatsV1TotalSize && sz != kReadingStatsV2TotalSize && sz != kReadingStatsTotalSize) ||
      !r.seek(0u)) {
    return false;
  }
  uint8_t hdr[5] = {};
  if (r.read(hdr, sizeof(hdr)) != sizeof(hdr)) return false;
  for (size_t i = 0u; i < 4u; ++i) {
    if (hdr[i] != kReadingStatsMagic[i]) return false;
  }
  size_t payloadLen = 0u;
  if (sz == kReadingStatsV1TotalSize) {
    if (hdr[4] != kReadingStatsVersionV1) return false;
    payloadLen = kReadingStatsV1PayloadSize;
  } else if (sz == kReadingStatsV2TotalSize) {
    if (hdr[4] != kReadingStatsVersionV2) return false;
    payloadLen = kReadingStatsV2PayloadSize;
  } else {
    if (hdr[4] != kReadingStatsVersion) return false;
    payloadLen = kReadingStatsPayloadSize;
  }
  uint32_t computed = 0u;
  return verifyStreamCrc(r, payloadLen, computed);
}

bool ReadingStats::load(ByteReader& r) {
  reset();
  const uint32_t sz = r.size();
  if ((sz != kReadingStatsV1TotalSize && sz != kReadingStatsV2TotalSize && sz != kReadingStatsTotalSize) ||
      !r.seek(0u)) {
    return false;
  }
  uint8_t hdr[5] = {};
  if (r.read(hdr, sizeof(hdr)) != sizeof(hdr)) return false;
  for (size_t i = 0u; i < 4u; ++i) {
    if (hdr[i] != kReadingStatsMagic[i]) return false;
  }

  const bool isV1 = (sz == kReadingStatsV1TotalSize && hdr[4] == kReadingStatsVersionV1);
  const bool isV2 = (sz == kReadingStatsV2TotalSize && hdr[4] == kReadingStatsVersionV2);
  const bool isV3 = (sz == kReadingStatsTotalSize && hdr[4] == kReadingStatsVersion);
  if (!isV1 && !isV2 && !isV3) return false;

  const size_t payloadLen =
      isV1 ? kReadingStatsV1PayloadSize : (isV2 ? kReadingStatsV2PayloadSize : kReadingStatsPayloadSize);
  uint32_t computed = 0u;
  if (!verifyStreamCrc(r, payloadLen, computed)) return false;
  if (!r.seek(5u)) return false;

  uint8_t pctByte = 0u;
  if (!readU8(r, pctByte)) return false;
  const uint8_t rawPct = isV3 ? static_cast<uint8_t>(pctByte & kReadingStatsPctMask) : pctByte;
  lastBookPercent = rawPct > 100u ? 100u : rawPct;
  skipNextSameDayStreakBump_ = isV3 && ((pctByte & kReadingStatsFlagSkipStreakBump) != 0u);

  uint16_t hashLo = 0u;
  uint32_t rawStreak = 0u;
  if (!readU16(r, booksStarted) || !readU16(r, booksFinished) || !readU16(r, hashLo) || !readU32(r, totalPages) ||
      !readU32(r, totalMinutes) || !readU32(r, lastReadDay) || !readU32(r, rawStreak) || !readU32(r, todayPages)) {
    reset();
    return false;
  }
  streakDays = rawStreak & 0xFFFFu;
  bestStreakDays = (rawStreak >> 16) & 0xFFFFu;
  if (bestStreakDays < streakDays) bestStreakDays = streakDays;
  for (size_t i = 0u; i < 7u; ++i) {
    if (!readU16(r, pagesPerDay[i])) {
      reset();
      return false;
    }
  }
  if (r.read(lastBookTitle, kReadingStatsTitleCap) != kReadingStatsTitleCap) {
    reset();
    return false;
  }
  lastBookTitle[kReadingStatsTitleCap - 1u] = '\0';
  if (!readU32(r, lastBookMinutes) || !readU32(r, lastBookSeconds)) {
    reset();
    return false;
  }
  if (lastBookSeconds == 0u && lastBookMinutes > 0u) {
    const uint32_t capped = lastBookMinutes > (0xFFFFFFFFu / 60u) ? (0xFFFFFFFFu / 60u) : lastBookMinutes;
    lastBookSeconds = capped * 60u;
  }
  const uint32_t initialHash = fnv1aTitleHash(lastBookTitle);
  if (initialHash != 0u) seenBookHashes_.push_back(initialHash);

  if (isV1) {
    dailyGoalMinutes = kDefaultDailyGoalMinutes;
    const size_t dow = weekBucket(lastReadDay);
    for (size_t i = 0u; i < 7u; ++i) {
      const uint32_t back = (i <= dow) ? static_cast<uint32_t>(dow - i) : static_cast<uint32_t>(dow + 7u - i);
      if (back < 30u) pagesPerDay30[29u - back] = pagesPerDay[i];
    }
    const size_t yb = lastReadDay != 0u ? yearBucket(lastReadDay) : 0u;
    yearlyPages[yb] = static_cast<uint16_t>(std::min<uint32_t>(0xFFFFu, totalPages));
    yearlyMinutes[yb] = static_cast<uint16_t>(std::min<uint32_t>(0xFFFFu, totalMinutes));
    monthlyMinutes = rollingMonthlyMinutes();
    if (lastReadDay >= 10000u) lastKnownEpochDay = lastReadDay;
    sanitizeYearlyBuckets();
    return true;
  }

  uint16_t goal = 0u;
  if (!readU16(r, goal) || !readU32(r, todayMinutes)) {
    reset();
    return false;
  }
  dailyGoalMinutes = goal < kMinDailyGoalMinutes ? kDefaultDailyGoalMinutes : goal;
  for (size_t i = 0u; i < 7u; ++i) {
    if (!readU16(r, minsPerDay[i])) {
      reset();
      return false;
    }
  }
  for (size_t i = 0u; i < 30u; ++i) {
    if (!readU16(r, pagesPerDay30[i])) {
      reset();
      return false;
    }
  }
  for (size_t i = 0u; i < 12u; ++i) {
    if (!readU16(r, yearlyPages[i])) {
      reset();
      return false;
    }
  }
  for (size_t i = 0u; i < 12u; ++i) {
    if (!readU16(r, yearlyMinutes[i])) {
      reset();
      return false;
    }
  }
  uint32_t ignoredMonthly = 0u;
  uint16_t hashHi = 0u;
  if (!readU32(r, ignoredMonthly) || !readU16(r, hashHi)) {
    reset();
    return false;
  }
  lastFinishedBookHash = static_cast<uint32_t>(hashLo) | (static_cast<uint32_t>(hashHi) << 16);

  if (isV2) {
    // Weekday-aligned v2 -> v3 migration (Sun=0..Sat=6).
    const size_t dow = weekBucket(lastReadDay);
    for (size_t i = 0u; i < 7u; ++i) {
      const uint32_t back = (i <= dow) ? static_cast<uint32_t>(dow - i) : static_cast<uint32_t>(dow + 7u - i);
      if (lastReadDay >= back) {
        minsPerDay30[(lastReadDay - back) % 30u] = minsPerDay[i];
      }
    }
    if (todayMinutes > 0u && minsPerDay30[lastReadDay % 30u] == 0u) {
      minsPerDay30[lastReadDay % 30u] = static_cast<uint16_t>(std::min<uint32_t>(0xFFFFu, todayMinutes));
    }
    monthlyMinutes = rollingMonthlyMinutes();
    if (lastReadDay >= 10000u) lastKnownEpochDay = lastReadDay;
    sanitizeYearlyBuckets();
    return true;
  }

  for (size_t i = 0u; i < 30u; ++i) {
    if (!readU16(r, minsPerDay30[i])) {
      reset();
      return false;
    }
  }
  if (!readU32(r, lastKnownEpochDay)) {
    reset();
    return false;
  }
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
  uint32_t crc = 0xFFFFFFFFu;
  auto emit = [&](const uint8_t* data, size_t len) -> bool {
    if (w.write(data, len) != len) return false;
    crc = crc32Update(crc, data, len);
    return true;
  };
  auto emitU16 = [&](uint16_t v) -> bool {
    uint8_t b[2];
    writeU16Le(b, v);
    return emit(b, sizeof(b));
  };
  auto emitU32 = [&](uint32_t v) -> bool {
    uint8_t b[4];
    writeU32Le(b, v);
    return emit(b, sizeof(b));
  };

  uint8_t hdr[46] = {};
  for (size_t i = 0u; i < 4u; ++i) hdr[i] = kReadingStatsMagic[i];
  hdr[4] = kReadingStatsVersion;
  const uint8_t pct = lastBookPercent > 100u ? 100u : lastBookPercent;
  hdr[5] = static_cast<uint8_t>(pct | (skipNextSameDayStreakBump_ ? kReadingStatsFlagSkipStreakBump : 0u));
  writeU16Le(&hdr[6], booksStarted);
  writeU16Le(&hdr[8], booksFinished);
  writeU16Le(&hdr[10], static_cast<uint16_t>(lastFinishedBookHash & 0xFFFFu));
  writeU32Le(&hdr[12], totalPages);
  writeU32Le(&hdr[16], totalMinutes);
  writeU32Le(&hdr[20], lastReadDay);
  const uint32_t packedStreak = (std::min<uint32_t>(streakDays, 0xFFFFu)) |
                                (std::min<uint32_t>(bestStreakDays, 0xFFFFu) << 16);
  writeU32Le(&hdr[24], packedStreak);
  writeU32Le(&hdr[28], todayPages);
  for (size_t i = 0u; i < 7u; ++i) {
    writeU16Le(&hdr[32u + i * 2u], pagesPerDay[i]);
  }
  if (!emit(hdr, sizeof(hdr))) return false;

  uint8_t titleBuf[kReadingStatsTitleCap] = {};
  std::memcpy(titleBuf, lastBookTitle, kReadingStatsTitleCap);
  titleBuf[kReadingStatsTitleCap - 1u] = '\0';
  if (!emit(titleBuf, sizeof(titleBuf))) return false;

  const uint16_t goal = dailyGoalMinutes < kMinDailyGoalMinutes ? kDefaultDailyGoalMinutes : dailyGoalMinutes;
  if (!emitU32(lastBookMinutes) || !emitU32(lastBookSeconds) || !emitU16(goal) || !emitU32(todayMinutes)) {
    return false;
  }
  for (size_t i = 0u; i < 7u; ++i) {
    if (!emitU16(minsPerDay[i])) return false;
  }
  for (size_t i = 0u; i < 30u; ++i) {
    if (!emitU16(pagesPerDay30[i])) return false;
  }
  for (size_t i = 0u; i < 12u; ++i) {
    if (!emitU16(yearlyPages[i])) return false;
  }
  for (size_t i = 0u; i < 12u; ++i) {
    if (!emitU16(yearlyMinutes[i])) return false;
  }
  if (!emitU32(rollingMonthlyMinutes()) || !emitU16(static_cast<uint16_t>((lastFinishedBookHash >> 16) & 0xFFFFu))) {
    return false;
  }
  for (size_t i = 0u; i < 30u; ++i) {
    if (!emitU16(minsPerDay30[i])) return false;
  }
  if (!emitU32(lastKnownEpochDay)) return false;

  uint8_t crcBuf[4];
  writeU32Le(crcBuf, crc32Finalize(crc));
  return w.write(crcBuf, sizeof(crcBuf)) == sizeof(crcBuf);
}

}  // namespace inkcards
