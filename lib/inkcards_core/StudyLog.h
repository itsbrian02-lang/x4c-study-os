// Pure C++17 CRC32-guarded 30-day flashcard study telemetry store (STLG v1).
// Zero Arduino/display/SD dependencies; fixed 176-byte little-endian binary record.
// Binary layout:
//   [0..3]     magic "STLG"
//   [4]        version = 1
//   [5..7]     reserved (0)
//   [8..11]    lastStudyDay (u32, epoch day)
//   [12..15]   totalReviews (u32)
//   [16..19]   totalStudySeconds (u32)
//   [20..23]   streakDays (u32)
//   [24..27]   bestStreakDays (u32)
//   [28..43]   gradeCounts[4] (u32[4]: Again, Hard, Good, Easy)
//   [44..103]  reviewsPerDay30[30] (u16[30], [29] = lastStudyDay)
//   [104..163] studyMinsPerDay30[30] (u16[30], [29] = lastStudyDay)
//   [164..167] todayStudySeconds (u32)
//   [168..171] reserved2 (u32 = 0)
//   [172..175] IEEE 802.3 CRC32 over bytes [0..171]
#pragma once

#include <cstddef>
#include <cstdint>

#include "ByteStream.h"
#include "InkCardsFormat.h"

namespace inkcards {

constexpr uint8_t kStudyLogMagic[4] = {'S', 'T', 'L', 'G'};
constexpr uint8_t kStudyLogVersion = 1u;
constexpr size_t kStudyLogPayloadSize = 172u;
constexpr size_t kStudyLogTotalSize = 176u;
constexpr uint32_t kStudyLogMaxCardSeconds = 300u;

struct StudyLog {
  uint32_t lastStudyDay = 0u;
  uint32_t totalReviews = 0u;
  uint32_t totalStudySeconds = 0u;
  uint32_t streakDays = 0u;
  uint32_t bestStreakDays = 0u;
  uint32_t gradeCounts[4] = {};
  uint16_t reviewsPerDay30[30] = {};
  uint16_t studyMinsPerDay30[30] = {};
  uint32_t todayStudySeconds = 0u;

  void reset();
  void rolloverToDay(uint32_t todayDay);
  void recordReview(uint32_t todayDay, Grade grade, uint32_t elapsedSeconds);

  uint32_t reviewsLast7Days() const;
  uint32_t reviewsLast30Days() const;
  uint32_t studyMinutesLast30Days() const;
  uint8_t retentionPercent() const;

  static constexpr size_t expectedSerializedSize() { return kStudyLogTotalSize; }
  static bool verifyCrc(ByteReader& r);

  bool load(ByteReader& r);
  static bool loadWithBackup(ByteReader& primary, ByteReader* backup, StudyLog& out, bool& usedBackup);
  bool save(ByteWriter& w) const;
};

}  // namespace inkcards
