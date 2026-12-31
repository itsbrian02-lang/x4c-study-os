// Pure C++17 Morning Edition filename & boilerplate headline helpers.
// Shared across HomeActivity, GamesActivity (MorningEdition), and host unit tests.
#pragma once

#include <algorithm>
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
  if (low.size() >= 12u && low.compare(0u, 12u, "daily stoic:") == 0) return true;
  if (low.size() >= 14u && low.compare(0u, 14u, "daily stoic - ") == 0) return true;
  return false;
}

inline void trimMorningText(std::string& s) {
  size_t a = 0u;
  size_t b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  while (b > a && (s[b - 1u] == ' ' || s[b - 1u] == '\t' || s[b - 1u] == '\r' || s[b - 1u] == '\n')) --b;
  if (a > 0u || b < s.size()) s = s.substr(a, b - a);
}

// Extracts the meditation title from a TOC line like "Daily Stoic: Taking the Bite Out of It".
inline bool extractDailyStoicTitle(const std::string& rawTitle, std::string& outTitle) {
  std::string s = rawTitle;
  trimMorningText(s);
  std::string low;
  low.reserve(s.size());
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    low.push_back(static_cast<char>((u >= 'A' && u <= 'Z') ? (u - 'A' + 'a') : u));
  }
  size_t off = 0u;
  if (low.size() > 12u && low.compare(0u, 12u, "daily stoic:") == 0) {
    off = 12u;
  } else if (low.size() > 13u && low.compare(0u, 13u, "daily stoic -") == 0) {
    off = 13u;
  } else {
    return false;
  }
  outTitle = s.substr(off);
  trimMorningText(outTitle);
  return !outTitle.empty();
}

// Extracts the section label from Roman-numeral TOC headers like "II. Tucson & AZ".
inline bool extractRomanSectionTitle(const std::string& rawTitle, std::string& outTitle) {
  std::string s = rawTitle;
  trimMorningText(s);
  std::string low;
  low.reserve(s.size());
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    low.push_back(static_cast<char>((u >= 'A' && u <= 'Z') ? (u - 'A' + 'a') : u));
  }
  static constexpr const char* kRomanPrefixes[] = {
      "i. ", "ii. ", "iii. ", "iv. ", "v. ", "vi. ", "vii. ", "viii. ", "ix. ", "x. ",
  };
  for (const char* rp : kRomanPrefixes) {
    const size_t rpLen = std::strlen(rp);
    if (low.size() > rpLen && low.compare(0u, rpLen, rp) == 0) {
      outTitle = s.substr(rpLen);
      trimMorningText(outTitle);
      return !outTitle.empty();
    }
  }
  return false;
}

// Lightweight single-pass HTML tag-stripper + entity decoder for OEBPS/front.xhtml metadata.
inline void extractFrontXhtmlMeta(const std::string& html, std::string& outDateline, std::string& outWeather) {
  outDateline.clear();
  outWeather.clear();
  std::string flat;
  flat.reserve(std::min<size_t>(html.size(), 1536u));
  bool inTag = false;
  bool inSkip = false;
  bool prevSpace = true;
  auto appendClean = [&](char c) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      if (!prevSpace && !flat.empty()) flat.push_back(' ');
      prevSpace = true;
    } else {
      flat.push_back(c);
      prevSpace = false;
    }
  };
  for (size_t i = 0u; i < html.size() && flat.size() < 1200u; ++i) {
    const char c = html[i];
    if (c == '<') {
      inTag = true;
      if (i + 6u < html.size() && (html.compare(i, 6u, "<style") == 0 || html.compare(i, 6u, "<title") == 0 ||
                                   html.compare(i, 7u, "<script") == 0)) {
        inSkip = true;
      } else if (i + 7u < html.size() &&
                 (html.compare(i, 8u, "</style>") == 0 || html.compare(i, 8u, "</title>") == 0 ||
                  html.compare(i, 9u, "</script>") == 0)) {
        inSkip = false;
      }
      continue;
    }
    if (c == '>') {
      inTag = false;
      appendClean(' ');
      continue;
    }
    if (inTag || inSkip) continue;
    if (c == '&') {
      const size_t semi = html.find(';', i + 1u);
      if (semi != std::string::npos && semi - i <= 8u) {
        const std::string ent = html.substr(i, semi - i + 1u);
        if (ent == "&#183;" || ent == "&middot;") {
          flat.append("\xC2\xB7");
          prevSpace = false;
        } else if (ent == "&#160;" || ent == "&nbsp;") {
          appendClean(' ');
        } else if (ent == "&amp;") {
          appendClean('&');
        } else if (ent == "&#8212;" || ent == "&mdash;") {
          appendClean('-');
        } else if (ent == "&deg;" || ent == "&#176;") {
          flat.append("\xC2\xB0");
          prevSpace = false;
        }
        i = semi;
        continue;
      }
    }
    appendClean(c);
  }
  trimMorningText(flat);

  // Locate dateline right after "THE MORNING EDITION".
  std::string upper;
  upper.reserve(flat.size());
  for (char c : flat) {
    const unsigned char u = static_cast<unsigned char>(c);
    upper.push_back(static_cast<char>((u >= 'a' && u <= 'z') ? (u - 'a' + 'A') : u));
  }
  const size_t mePos = upper.find("THE MORNING EDITION");
  if (mePos != std::string::npos) {
    size_t start = mePos + 19u;
    while (start < flat.size() && flat[start] == ' ') ++start;
    const size_t minPos = upper.find("MIN", start);
    if (minPos != std::string::npos && minPos - start <= 72u) {
      outDateline = flat.substr(start, (minPos + 3u) - start);
      trimMorningText(outDateline);
      start = minPos + 3u;
      while (start < flat.size() && flat[start] == ' ') ++start;
    }
    const size_t tucPos = upper.find("TUCSON", start);
    if (tucPos != std::string::npos && tucPos - start <= 32u) {
      size_t end = upper.find("LEAD STORY", tucPos);
      if (end == std::string::npos || end - tucPos > 64u) end = std::min(flat.size(), tucPos + 48u);
      outWeather = flat.substr(tucPos, end - tucPos);
      trimMorningText(outWeather);
    }
  }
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
