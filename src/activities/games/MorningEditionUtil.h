// Pure C++17 Morning Edition filename & boilerplate headline helpers.
// Shared across HomeActivity, GamesActivity (MorningEdition), and host unit tests.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "TimeUtil.h"

namespace x4c {

constexpr uint32_t kMorningEditionArchiveAfterDays = 7u;

inline bool isMorningEditionBoilerplate(const std::string& rawTitle) {
  size_t a = 0u;
  size_t b = rawTitle.size();
  while (a < b && (rawTitle[a] == ' ' || rawTitle[a] == '\t' || rawTitle[a] == '\r' || rawTitle[a] == '\n')) ++a;
  while (b > a && (rawTitle[b - 1u] == ' ' || rawTitle[b - 1u] == '\t' || rawTitle[b - 1u] == '\r' ||
                   rawTitle[b - 1u] == '\n')) {
    --b;
  }
  const size_t n = b - a;
  if (n < 18u) return true;  // Too short to be a substantive news headline.

  std::string low;
  low.reserve(n);
  for (size_t i = a; i < b; ++i) {
    const unsigned char c = static_cast<unsigned char>(rawTitle[i]);
    low.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c));
  }

  static constexpr const char* kExactSections[] = {
      "cover",
      "front page",
      "corroborated wire",
      "table of contents",
      "the morning edition",
      "daily briefing",
      "masthead",
      "local",
      "markets",
      "weather",
      "sports",
      "index",
      "editorial",
      "world",
      "science",
      "tech",
      "technology",
      "politics",
      "business",
      "culture",
  };
  for (const char* ex : kExactSections) {
    if (low == ex) return true;
  }

  static constexpr const char* kRomanPrefixes[] = {
      "i. ", "ii. ", "iii. ", "iv. ", "v. ", "vi. ", "vii. ", "viii. ", "ix. ", "x. ",
  };
  for (const char* rp : kRomanPrefixes) {
    const size_t rpLen = std::strlen(rp);
    if (low.size() >= rpLen && low.compare(0u, rpLen, rp) == 0) return true;
  }
  return false;
}

// Strict match for Morning_Edition_YYYY-MM-DD.epub (case-insensitive .epub, real calendar date).
inline bool parseMorningEditionDateParts(const std::string& name, int& outYear, int& outMonth, int& outDay) {
  constexpr size_t kLen = 31u;
  if (name.size() != kLen) return false;
  if (name.compare(0u, 16u, "Morning_Edition_") != 0) return false;
  auto eqCi = [](char c, char lowerTarget) {
    const char lc = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    return lc == lowerTarget;
  };
  if (!(name[26] == '.' && eqCi(name[27], 'e') && eqCi(name[28], 'p') && eqCi(name[29], 'u') &&
        eqCi(name[30], 'b'))) {
    return false;
  }
  if (name[20] != '-' || name[23] != '-') return false;
  auto isDig = [](char c) { return c >= '0' && c <= '9'; };
  for (size_t idx : {16u, 17u, 18u, 19u, 21u, 22u, 24u, 25u}) {
    if (!isDig(name[idx])) return false;
  }
  auto parseInt = [&](size_t off, size_t len) -> int {
    int v = 0;
    for (size_t i = 0u; i < len; ++i) v = v * 10 + (name[off + i] - '0');
    return v;
  };
  const int yr = parseInt(16u, 4u);
  const int mo = parseInt(21u, 2u);
  const int dy = parseInt(24u, 2u);
  if (yr < 2000 || yr > 2099 || mo < 1 || mo > 12 || dy < 1 || dy > inkcards::daysInMonth(yr, mo)) {
    return false;
  }
  outYear = yr;
  outMonth = mo;
  outDay = dy;
  return true;
}

inline bool parseMorningEditionDate(const std::string& name, std::string& outIso, std::string& outLabel) {
  int yr = 0;
  int mo = 0;
  int dy = 0;
  if (!parseMorningEditionDateParts(name, yr, mo, dy)) return false;
  outIso = name.substr(16u, 10u);
  static constexpr const char* kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                              "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char buf[40] = {};
  std::snprintf(buf, sizeof(buf), "%s %d, %04d", kMonths[mo - 1], dy, yr);
  outLabel = buf;
  return true;
}

inline bool shouldArchiveMorningEdition(const std::string& name, uint32_t todayEpochDay,
                                        uint32_t maxAgeDays = kMorningEditionArchiveAfterDays) {
  if (todayEpochDay == 0u) return false;
  int yr = 0;
  int mo = 0;
  int dy = 0;
  if (!parseMorningEditionDateParts(name, yr, mo, dy)) return false;
  const uint32_t issueDay = inkcards::epochDayFromCivil(yr, mo, dy);
  if (issueDay == 0u || todayEpochDay <= issueDay) return false;
  return (todayEpochDay - issueDay) >= maxAgeDays;
}

}  // namespace x4c
