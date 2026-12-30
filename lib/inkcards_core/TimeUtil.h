// Day-number and civil calendar helpers (Howard Hinnant algorithm).
// Single source of truth shared across inkcards_core, Home, Reader, and SetDateTime.
#pragma once

#include <cstdint>

#include "InkCardsFormat.h"

namespace inkcards {

inline uint32_t dayNumber(uint64_t unixSeconds, int32_t tzOffsetSeconds) {
  int64_t local = (unixSeconds > 0x7FFFFFFFFFFFFFFFULL)
                      ? static_cast<int64_t>(0x7FFFFFFFFFFFFFFFULL)
                      : static_cast<int64_t>(unixSeconds);
  local += static_cast<int64_t>(tzOffsetSeconds);
  if (local < 0) local = 0;
  const uint64_t days = static_cast<uint64_t>(local) / static_cast<uint64_t>(kSecondsPerDay);
  return days > 0xFFFFFFFFULL ? 0xFFFFFFFFu : static_cast<uint32_t>(days);
}

inline bool isLeapYear(int year) { return (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)); }

inline int daysInMonth(int year, int month) {
  static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 31;
  if (month == 2) return isLeapYear(year) ? 29 : 28;
  return kDays[month - 1];
}

inline void civilFromEpochDay(uint32_t epochDay, int& outYear, int& outMonth, int& outDay) {
  const int64_t z = static_cast<int64_t>(epochDay) + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
  int y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
  const unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
  const unsigned mp = (5u * doy + 2u) / 153u;
  const unsigned d = doy - (153u * mp + 2u) / 5u + 1u;
  const unsigned m = mp + (mp < 10u ? 3u : -9u);
  y += (m <= 2u) ? 1 : 0;
  outYear = y;
  outMonth = static_cast<int>(m);
  outDay = static_cast<int>(d);
}

inline uint32_t epochDayFromCivil(int year, int month, int day) {
  if (month < 1 || month > 12 || day < 1 || day > daysInMonth(year, month)) return 0u;
  int64_t y = year;
  const unsigned m = static_cast<unsigned>(month);
  const unsigned d = static_cast<unsigned>(day);
  y -= (m <= 2u) ? 1 : 0;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153u * (m + (m > 2u ? static_cast<unsigned>(-3) : 9u)) + 2u) / 5u + d - 1u;
  const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  const int64_t days = era * 146097 + static_cast<int64_t>(doe) - 719468;
  return days > 0 ? static_cast<uint32_t>(days) : 0u;
}

}  // namespace inkcards
