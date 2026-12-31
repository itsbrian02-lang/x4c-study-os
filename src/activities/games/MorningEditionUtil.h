// Pure C++17 Morning Edition filename & boilerplate headline helpers.
// Shared across HomeActivity, GamesActivity (MorningEdition), and host unit tests.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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

inline bool isValidIsoDate(const std::string& s) {
  if (s.size() != 10u || s[4] != '-' || s[7] != '-') return false;
  for (size_t i : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u}) {
    if (s[i] < '0' || s[i] > '9') return false;
  }
  auto parseInt = [&](size_t off, size_t len) -> int {
    int v = 0;
    for (size_t i = 0u; i < len; ++i) v = v * 10 + (s[off + i] - '0');
    return v;
  };
  const int yr = parseInt(0u, 4u);
  const int mo = parseInt(5u, 2u);
  const int dy = parseInt(8u, 2u);
  return yr >= 2000 && yr <= 2099 && mo >= 1 && mo <= 12 && dy >= 1 && dy <= inkcards::daysInMonth(yr, mo);
}

inline bool isMorningEditionUnseen(const std::string& latestIso, const std::string& seenIso) {
  if (!isValidIsoDate(latestIso)) return false;
  if (!isValidIsoDate(seenIso)) return true;
  return latestIso > seenIso;
}

inline uint16_t morningEditionDayOfYear(const std::string& iso) {
  if (!isValidIsoDate(iso)) return 0u;
  auto parseInt = [&](size_t off, size_t len) -> int {
    int v = 0;
    for (size_t i = 0u; i < len; ++i) v = v * 10 + (iso[off + i] - '0');
    return v;
  };
  const int yr = parseInt(0u, 4u);
  const int mo = parseInt(5u, 2u);
  const int dy = parseInt(8u, 2u);
  int doy = dy;
  for (int m = 1; m < mo; ++m) doy += inkcards::daysInMonth(yr, m);
  return static_cast<uint16_t>(doy);
}

struct MorningSectionInfo {
  std::string name;
  std::string count;
};

struct MorningFrontMeta {
  std::string dateline;
  std::string weather;
  std::string leadKicker;
  std::string leadHeadline;
  std::string leadDeck;
  std::vector<std::string> briefings;
  std::vector<MorningSectionInfo> sections;
};

inline std::string decodeMorningHtmlText(const std::string& rawHtml) {
  std::string out;
  out.reserve(std::min<size_t>(rawHtml.size(), 512u));
  bool inTag = false;
  bool prevSpace = true;
  auto appendClean = [&](char c) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      if (!prevSpace && !out.empty()) out.push_back(' ');
      prevSpace = true;
    } else {
      out.push_back(c);
      prevSpace = false;
    }
  };
  for (size_t i = 0u; i < rawHtml.size() && out.size() < 512u; ++i) {
    const char c = rawHtml[i];
    if (c == '<') {
      inTag = true;
      continue;
    }
    if (c == '>') {
      inTag = false;
      appendClean(' ');
      continue;
    }
    if (inTag) continue;
    if (c == '&') {
      const size_t semi = rawHtml.find(';', i + 1u);
      if (semi != std::string::npos && semi - i <= 8u) {
        const std::string ent = rawHtml.substr(i, semi - i + 1u);
        if (ent == "&#183;" || ent == "&middot;") {
          out.append("\xC2\xB7");
          prevSpace = false;
        } else if (ent == "&#160;" || ent == "&nbsp;") {
          appendClean(' ');
        } else if (ent == "&amp;") {
          appendClean('&');
        } else if (ent == "&#8212;" || ent == "&mdash;") {
          out.append("\xE2\x80\x94");
          prevSpace = false;
        } else if (ent == "&#8211;" || ent == "&ndash;") {
          out.append("\xE2\x80\x93");
          prevSpace = false;
        } else if (ent == "&#8217;" || ent == "&rsquo;") {
          out.append("\xE2\x80\x99");
          prevSpace = false;
        } else if (ent == "&#8216;" || ent == "&lsquo;") {
          out.append("\xE2\x80\x98");
          prevSpace = false;
        } else if (ent == "&#8220;" || ent == "&ldquo;") {
          out.append("\xE2\x80\x9C");
          prevSpace = false;
        } else if (ent == "&#8221;" || ent == "&rdquo;") {
          out.append("\xE2\x80\x9D");
          prevSpace = false;
        } else if (ent == "&quot;") {
          appendClean('"');
        } else if (ent == "&#39;" || ent == "&apos;") {
          appendClean('\'');
        } else if (ent == "&deg;" || ent == "&#176;") {
          out.append("\xC2\xB0");
          prevSpace = false;
        } else if (ent == "&lt;") {
          appendClean('<');
        } else if (ent == "&gt;") {
          appendClean('>');
        }
        i = semi;
        continue;
      }
    }
    appendClean(c);
  }
  trimMorningText(out);
  return out;
}

inline bool extractClassInnerHtml(const std::string& html, const char* classToken, size_t startPos,
                                  std::string& outInner, size_t& outEndPos) {
  outInner.clear();
  outEndPos = startPos;
  if (!classToken || classToken[0] == '\0') return false;
  const std::string needle = std::string("class=\"") + classToken + "\"";
  const size_t clsPos = html.find(needle, startPos);
  if (clsPos == std::string::npos) return false;
  const size_t tagStart = html.rfind('<', clsPos);
  if (tagStart == std::string::npos) return false;
  size_t nameEnd = tagStart + 1u;
  while (nameEnd < html.size() && html[nameEnd] != ' ' && html[nameEnd] != '\t' && html[nameEnd] != '\n' &&
         html[nameEnd] != '\r' && html[nameEnd] != '>' && html[nameEnd] != '/') {
    ++nameEnd;
  }
  if (nameEnd <= tagStart + 1u) return false;
  const std::string tagName = html.substr(tagStart + 1u, nameEnd - (tagStart + 1u));
  const size_t openEnd = html.find('>', clsPos + needle.size());
  if (openEnd == std::string::npos) return false;

  const std::string openTok = "<" + tagName;
  const std::string closeTok = "</" + tagName + ">";
  int depth = 1;
  size_t scan = openEnd + 1u;
  while (scan < html.size() && depth > 0) {
    const size_t nextOpen = html.find(openTok, scan);
    const size_t nextClose = html.find(closeTok, scan);
    if (nextClose == std::string::npos) return false;
    if (nextOpen != std::string::npos && nextOpen < nextClose) {
      const size_t after = nextOpen + openTok.size();
      if (after < html.size() &&
          (html[after] == ' ' || html[after] == '>' || html[after] == '\t' || html[after] == '\n' ||
           html[after] == '\r')) {
        ++depth;
      }
      scan = after;
    } else {
      --depth;
      if (depth == 0) {
        outInner = html.substr(openEnd + 1u, nextClose - (openEnd + 1u));
        outEndPos = nextClose + closeTok.size();
        return true;
      }
      scan = nextClose + closeTok.size();
    }
  }
  return false;
}

inline void extractMorningFrontMeta(const std::string& html, MorningFrontMeta& out) {
  out = MorningFrontMeta{};
  std::string inner;
  size_t endPos = 0u;

  if (extractClassInnerHtml(html, "dateline", 0u, inner, endPos)) {
    out.dateline = decodeMorningHtmlText(inner);
  }
  if (extractClassInnerHtml(html, "weather-line", 0u, inner, endPos)) {
    out.weather = decodeMorningHtmlText(inner);
  }
  if (out.dateline.empty() || out.weather.empty()) {
    std::string fbDl;
    std::string fbWx;
    extractFrontXhtmlMeta(html, fbDl, fbWx);
    if (out.dateline.empty()) out.dateline = fbDl;
    if (out.weather.empty()) out.weather = fbWx;
  }

  if (extractClassInnerHtml(html, "kicker", 0u, inner, endPos)) {
    std::string k = decodeMorningHtmlText(inner);
    std::string up;
    up.reserve(k.size());
    for (char c : k) {
      const unsigned char u = static_cast<unsigned char>(c);
      up.push_back(static_cast<char>((u >= 'a' && u <= 'z') ? (u - 'a' + 'A') : u));
    }
    if (up.size() >= 10u && up.compare(0u, 10u, "LEAD STORY") == 0) {
      size_t off = 10u;
      while (off < k.size()) {
        if (k[off] == ' ' || k[off] == '-' || k[off] == '|') {
          ++off;
        } else if (off + 1u < k.size() && static_cast<unsigned char>(k[off]) == 0xC2u &&
                   static_cast<unsigned char>(k[off + 1u]) == 0xB7u) {
          off += 2u;
        } else {
          break;
        }
      }
      k = k.substr(off);
      trimMorningText(k);
    }
    out.leadKicker = k;
  }

  if (extractClassInnerHtml(html, "lead-head", 0u, inner, endPos)) {
    out.leadHeadline = decodeMorningHtmlText(inner);
  }
  if (extractClassInnerHtml(html, "lead-deck", 0u, inner, endPos)) {
    out.leadDeck = decodeMorningHtmlText(inner);
  }

  if (extractClassInnerHtml(html, "brief-list", 0u, inner, endPos)) {
    size_t pos = 0u;
    while (out.briefings.size() < 4u) {
      const size_t liOpen = inner.find("<li", pos);
      if (liOpen == std::string::npos) break;
      const size_t liGt = inner.find('>', liOpen + 3u);
      if (liGt == std::string::npos) break;
      const size_t liClose = inner.find("</li>", liGt + 1u);
      if (liClose == std::string::npos) break;
      const std::string item = decodeMorningHtmlText(inner.substr(liGt + 1u, liClose - (liGt + 1u)));
      if (!item.empty()) out.briefings.push_back(item);
      pos = liClose + 5u;
    }
  }

  size_t rowPos = 0u;
  while (out.sections.size() < 6u) {
    if (!extractClassInnerHtml(html, "index-row", rowPos, inner, endPos)) break;
    rowPos = endPos;
    std::string cnt;
    std::string cntInner;
    size_t cntEnd = 0u;
    if (extractClassInnerHtml(inner, "count-note", 0u, cntInner, cntEnd)) {
      std::string rawCnt = decodeMorningHtmlText(cntInner);
      for (char c : rawCnt) {
        if (c >= '0' && c <= '9') cnt.push_back(c);
      }
    }
    std::string nm;
    const size_t aOpen = inner.find("<a", 0u);
    if (aOpen != std::string::npos) {
      const size_t aGt = inner.find('>', aOpen + 2u);
      const size_t aClose = (aGt != std::string::npos) ? inner.find("</a>", aGt + 1u) : std::string::npos;
      if (aGt != std::string::npos && aClose != std::string::npos) {
        nm = decodeMorningHtmlText(inner.substr(aGt + 1u, aClose - (aGt + 1u)));
      }
    }
    if (nm.empty()) nm = decodeMorningHtmlText(inner);
    std::string stripped;
    if (extractRomanSectionTitle(nm, stripped)) nm = stripped;
    if (!nm.empty()) out.sections.push_back(MorningSectionInfo{nm, cnt});
  }
}

inline void extractStoicAttribution(const std::string& html, std::string& outAttr) {
  outAttr.clear();
  std::string inner;
  size_t endPos = 0u;
  if (!extractClassInnerHtml(html, "stoic-attr", 0u, inner, endPos)) return;
  std::string s = decodeMorningHtmlText(inner);
  // Strip leading dash/em-dash/en-dash/whitespace
  size_t off = 0u;
  while (off < s.size()) {
    if (s[off] == ' ' || s[off] == '\t' || s[off] == '-') {
      ++off;
    } else if (off + 2u < s.size() && static_cast<unsigned char>(s[off]) == 0xE2u &&
               static_cast<unsigned char>(s[off + 1u]) == 0x80u &&
               (static_cast<unsigned char>(s[off + 2u]) == 0x94u ||
                static_cast<unsigned char>(s[off + 2u]) == 0x93u)) {
      off += 3u;
    } else {
      break;
    }
  }
  s = s.substr(off);
  const size_t comma = s.find(',');
  if (comma != std::string::npos) s.resize(comma);
  trimMorningText(s);
  if (!s.empty()) outAttr = std::string("\xE2\x80\x94 ") + s;
}

inline std::string stripMorningWeatherCity(const std::string& wx) {
  std::string out = wx;
  trimMorningText(out);
  std::string up;
  up.reserve(std::min<size_t>(out.size(), 8u));
  for (size_t i = 0u; i < out.size() && i < 8u; ++i) {
    const unsigned char u = static_cast<unsigned char>(out[i]);
    up.push_back(static_cast<char>((u >= 'a' && u <= 'z') ? (u - 'a' + 'A') : u));
  }
  if (up.size() >= 6u && up.compare(0u, 6u, "TUCSON") == 0) {
    size_t off = 6u;
    while (off < out.size()) {
      const char ch = out[off];
      if (ch == ' ' || ch == '\t' || ch == '-' || ch == ',' || ch == ':') {
        ++off;
      } else if (off + 1u < out.size() && static_cast<unsigned char>(out[off]) == 0xC2u &&
                 static_cast<unsigned char>(out[off + 1u]) == 0xB7u) {
        off += 2u;
      } else {
        break;
      }
    }
    out = out.substr(off);
    trimMorningText(out);
  }
  return out;
}

inline std::string morningHeadlineDedupKey(const std::string& s) {
  std::string key;
  key.reserve(24u);
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u >= 'A' && u <= 'Z') {
      key.push_back(static_cast<char>(u - 'A' + 'a'));
    } else if ((u >= 'a' && u <= 'z') || (u >= '0' && u <= '9')) {
      key.push_back(c);
    }
    if (key.size() >= 24u) break;
  }
  return key;
}

inline void extractStoicQuote(const std::string& html, std::string& outQuote) {
  outQuote.clear();
  std::string inner;
  size_t endPos = 0u;
  if (!extractClassInnerHtml(html, "stoic-quote", 0u, inner, endPos)) return;
  std::string s = decodeMorningHtmlText(inner);
  trimMorningText(s);
  outQuote = std::move(s);
}

}  // namespace x4c
