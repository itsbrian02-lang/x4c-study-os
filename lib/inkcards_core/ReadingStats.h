// Pure C++17 CRC32-guarded reading telemetry store (zero Arduino/display/SD deps).
// Supports reading legacy v1 (128 B) & v2 (256 B) and writing v3 (320 B) seamlessly.
// v3 binary layout (little-endian, fixed size = 320 bytes):
//   [0..3]     magic "RDST"
//   [4]        version = 3
//   [5]        lastBookPercent (bits 0..6, 0..100) | skipSameDayStreakBump flag (bit 7, v3)
//   [6..7]     booksStarted (u16)
//   [8..9]     booksFinished (u16)
//   [10..11]   lastFinishedBookHash low16 (u16)
//   [12..15]   totalPages (u32)
//   [16..19]   totalMinutes (u32)
//   [20..23]   lastReadDay (u32)
//   [24..27]   streakDays low16 | bestStreakDays high16 (u32)
//   [28..31]   todayPages (u32)
//   [32..45]   pagesPerDay[7] (7 * u16, weekday-indexed: 0 = Sunday .. 6 = Saturday)
//   [46..109]  lastBookTitle[64] (NUL-terminated UTF-8)
//   [110..113] lastBookMinutes (u32)
//   [114..117] lastBookSeconds (u32)
//   [118..119] dailyGoalMinutes (u16, default 60, minimum 15)
//   [120..123] todayMinutes (u32)
//   [124..137] minsPerDay[7] (7 * u16, weekday-indexed: 0 = Sunday .. 6 = Saturday)
//   [138..197] pagesPerDay30[30] (30 * u16, [29] = today)
//   [198..221] yearlyPages[12] (12 * u16, Gregorian month 0..11 = Jan..Dec)
//   [222..245] yearlyMinutes[12] (12 * u16, Gregorian month 0..11 = Jan..Dec)
//   [246..249] monthlyMinutes (u32, cached sum of minsPerDay30)
//   [250..251] lastFinishedBookHash high16 (u16)
//   [252..311] minsPerDay30[30] (30 * u16 ring buffer indexed by day % 30)
//   [312..315] lastKnownEpochDay (u32, persisted valid RTC day for offline reboots)
//   [316..319] IEEE 802.3 CRC32 over bytes [0..315]
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "ByteStream.h"

namespace inkcards {

constexpr uint8_t kReadingStatsMagic[4] = {'R', 'D', 'S', 'T'};
constexpr uint8_t kReadingStatsVersionV1 = 1u;
constexpr uint8_t kReadingStatsVersionV2 = 2u;
constexpr uint8_t kReadingStatsVersion = 3u;
constexpr uint8_t kReadingStatsPctMask = 0x7Fu;
constexpr uint8_t kReadingStatsFlagSkipStreakBump = 0x80u;
constexpr size_t kReadingStatsTitleCap = 64u;
constexpr size_t kReadingStatsV1PayloadSize = 124u;
constexpr size_t kReadingStatsV1TotalSize = 128u;
constexpr size_t kReadingStatsV2PayloadSize = 252u;
constexpr size_t kReadingStatsV2TotalSize = 256u;
constexpr size_t kReadingStatsPayloadSize = 316u;
constexpr size_t kReadingStatsTotalSize = 320u;
constexpr uint16_t kDefaultDailyGoalMinutes = 60u;
constexpr uint16_t kMinDailyGoalMinutes = 15u;
constexpr size_t kMaxSessionSegments = 8u;

struct SessionDaySegment {
  uint32_t epochDay = 0u;
  uint32_t seconds = 0u;
  uint32_t pages = 0u;
};

struct SessionRecordSummary {
  uint32_t totalSeconds = 0u;
  uint32_t totalPages = 0u;
  uint32_t totalCreditedMinutes = 0u;
  uint32_t firstDay = 0u;
  uint32_t lastDay = 0u;
  uint32_t priorDaysSeconds = 0u;
  uint32_t lastDaySeconds = 0u;
  uint32_t priorDaysCreditedMinutes = 0u;
  uint32_t lastDayCreditedMinutes = 0u;
  uint8_t dayCount = 0u;
  bool crossedMidnight = false;
};

struct ReadingStats {
  uint16_t booksStarted = 0u;
  uint16_t booksFinished = 0u;
  uint32_t totalPages = 0u;
  uint32_t totalMinutes = 0u;
  uint32_t lastReadDay = 0u;
  uint32_t streakDays = 0u;
  uint32_t bestStreakDays = 0u;
  uint32_t todayPages = 0u;
  uint32_t todayMinutes = 0u;
  uint16_t dailyGoalMinutes = kDefaultDailyGoalMinutes;
  uint16_t pagesPerDay[7] = {};
  uint16_t minsPerDay[7] = {};
  uint16_t pagesPerDay30[30] = {};
  uint16_t minsPerDay30[30] = {};
  uint16_t yearlyPages[12] = {};
  uint16_t yearlyMinutes[12] = {};
  uint32_t monthlyMinutes = 0u;
  uint32_t lastKnownEpochDay = 0u;
  uint8_t lastBookPercent = 0u;
  char lastBookTitle[kReadingStatsTitleCap] = {};
  uint32_t lastBookMinutes = 0u;
  uint32_t lastBookSeconds = 0u;
  uint32_t lastFinishedBookHash = 0u;

  void reset();
  void setLastBookTitle(const char* title);
  void rolloverToDay(uint32_t todayDay);
  uint32_t advanceManualDay();
  uint32_t resolveEffectiveDay(uint32_t rtcDay) const;
  void recordSession(uint32_t todayDay, uint32_t pagesRead, uint32_t minutesRead,
                     const char* bookTitle, uint8_t progressPercent,
                     bool bookFinished);
  void recordSessionSeconds(uint32_t todayDay, uint32_t pagesRead, uint32_t secondsRead,
                            const char* bookTitle, uint8_t progressPercent,
                            bool bookFinished);
  SessionRecordSummary recordSessionSegments(const SessionDaySegment* segs, size_t segCount,
                                             const char* bookTitle, uint8_t progressPercent,
                                             bool bookFinished);

  static size_t splitSessionByLocalMidnight(uint32_t startDay, uint32_t startSecOfDay,
                                            uint32_t totalSeconds, uint32_t totalPages,
                                            SessionDaySegment out[kMaxSessionSegments]);
  static void assignPagesByDay(SessionDaySegment* segs, size_t segCount,
                               const SessionDaySegment* dayPages, size_t dayPageCount,
                               uint32_t totalPages);
  static std::string formatSessionSplit(const SessionRecordSummary& summary, uint32_t totalSessionMinutes);

  uint32_t weeklyPages() const;
  uint32_t weeklyMinutes() const;
  uint32_t monthlyPages() const;
  uint32_t rollingMonthlyMinutes() const;
  uint32_t averagePagesPerHour30d() const;
  uint32_t minsForDaysAgo(uint32_t daysAgo) const;
  uint32_t yearlyPagesSum() const;
  uint32_t yearlyMinutesSum() const;
  void sanitizeYearlyBuckets();
  uint32_t effectiveDailyGoalMinutes() const;
  bool goalMetToday() const;
  uint8_t goalProgressPercent() const;

  static std::string formatDuration(uint32_t totalMinutes);
  static constexpr size_t expectedSerializedSize() { return kReadingStatsTotalSize; }
  static bool verifyCrc(ByteReader& r);

  bool load(ByteReader& r);
  static bool loadWithBackup(ByteReader& primary, ByteReader* backup, ReadingStats& out, bool& usedBackup);
  bool save(ByteWriter& w) const;

 private:
  // Transient per-instance unique-title tracker to prevent A -> B -> A double-counting.
  // On device, ReaderActivity also reconciles booksStarted against BookLedger::recordCount().
  std::vector<uint32_t> seenBookHashes_;
  // Persisted in v3 buf[5] bit 7 so an unset-RTC -> valid-RTC rollover doesn't double-bump streak on the same day.
  bool skipNextSameDayStreakBump_ = false;
};

}  // namespace inkcards
