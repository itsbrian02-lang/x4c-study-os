// Pure C++17 CRC32-guarded annual reading summary cache (zero Arduino/HAL/SD/ESP deps).
// Persisted per calendar year at /inkcards/state/year_<YYYY>.rev (+ .bak) so Jan 1 rollovers
// preserve prior-year stats permanently for "Year in Review" in December (or any time).
//
// Binary layout ("YREV" v1, little-endian, fixed size = 128 bytes):
//   [0..3]     magic "YREV"
//   [4]        version = 1
//   [5]        activeMonths (u8, 0..12)
//   [6..7]     year (u16, e.g. 2026)
//   [8..11]    totalPages (u32)
//   [12..15]   totalMinutes (u32)
//   [16..17]   booksFinished (u16)
//   [18..19]   bestStreakDays (u16)
//   [20..23]   lastUpdatedDay (u32, Unix epoch day)
//   [24..47]   monthlyPages[12] (12 * u16, Jan=0 .. Dec=11)
//   [48..71]   monthlyMinutes[12] (12 * u16, Jan=0 .. Dec=11)
//   [72..75]   topBookHash (u32)
//   [76..117]  topBookTitle[42] (NUL-terminated UTF-8)
//   [118..121] topBookMinutes (u32)
//   [122..123] booksStarted (u16)
//   [124..127] IEEE 802.3 CRC32 over bytes [0..123]
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "ByteStream.h"
#include "ReadingStats.h"

namespace inkcards {

constexpr uint8_t kYearCacheMagic[4] = {'Y', 'R', 'E', 'V'};
constexpr uint8_t kYearCacheVersion = 1u;
constexpr size_t kYearCacheTitleCap = 42u;
constexpr size_t kYearCachePayloadSize = 124u;
constexpr size_t kYearCacheTotalSize = 128u;

struct YearCache {
  uint16_t year = 0u;
  uint8_t activeMonths = 0u;
  uint32_t totalPages = 0u;
  uint32_t totalMinutes = 0u;
  uint16_t booksFinished = 0u;
  uint16_t booksStarted = 0u;
  uint16_t bestStreakDays = 0u;
  uint32_t lastUpdatedDay = 0u;
  uint16_t monthlyPages[12] = {};
  uint16_t monthlyMinutes[12] = {};
  uint32_t topBookHash = 0u;
  char topBookTitle[kYearCacheTitleCap] = {};
  uint32_t topBookMinutes = 0u;

  void reset();
  void setTopBookTitle(const char* title);
  void recomputeTotals();
  void updateFromStats(uint16_t targetYear, const ReadingStats& stats, uint32_t updatedDay,
                       const char* topTitle = nullptr, uint32_t topMins = 0u, uint32_t topHash = 0u);

  // 0-based index (0=Jan..11=Dec) of month with highest minutes (ties broken by pages, then earliest).
  // Returns -1 when all 12 months are zero.
  int peakMonthIndex() const;
  uint32_t averageMinutesPerActiveMonth() const;

  static const char* monthShortName(int idx);
  static bool isDecember(uint32_t epochDay);
  static uint16_t yearFromEpochDay(uint32_t epochDay);
  static constexpr size_t expectedSerializedSize() { return kYearCacheTotalSize; }
  static bool verifyCrc(ByteReader& r);

  bool load(ByteReader& r);
  static bool loadWithBackup(ByteReader& primary, ByteReader* backup, YearCache& out, bool& usedBackup);
  bool save(ByteWriter& w) const;
};

}  // namespace inkcards
