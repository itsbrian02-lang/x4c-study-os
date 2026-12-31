#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ReadingStats.h"
#include "Utf8Util.h"

namespace inkcards {

constexpr size_t kMaxUpNextEntries = 12u;

// Computes byte-accurate progress (0..10000 bp, 0..100%) inside a single omnibus volume.
// Returns false when the volume byte range is invalid or empty.
inline bool computeOmnibusPartProgress(uint32_t spineStartBytes, uint32_t spineEndBytes, float spineFraction,
                                       uint32_t partStartBytes, uint32_t partEndBytes,
                                       uint16_t& outPartBp, uint8_t& outPartPct) {
  if (partEndBytes <= partStartBytes) return false;
  const double clampedFrac = std::clamp(static_cast<double>(spineFraction), 0.0, 1.0);
  const double spineSpan = (spineEndBytes > spineStartBytes)
                               ? static_cast<double>(spineEndBytes - spineStartBytes)
                               : 0.0;
  const double curBytes = static_cast<double>(spineStartBytes) + spineSpan * clampedFrac;
  const double partSpan = static_cast<double>(partEndBytes - partStartBytes);
  const double rel = std::clamp((curBytes - static_cast<double>(partStartBytes)) / partSpan, 0.0, 1.0);
  const uint32_t bp = static_cast<uint32_t>(std::lround(rel * 10000.0));
  const uint32_t pct = static_cast<uint32_t>(std::lround(rel * 100.0));
  outPartBp = static_cast<uint16_t>(std::min<uint32_t>(bp, 10000u));
  outPartPct = static_cast<uint8_t>(std::min<uint32_t>(pct, 100u));
  return true;
}

// Estimates remaining reading minutes from elapsed volume/book minutes and percentage.
// Requires >= 5 minutes elapsed and 5% <= progressPct < 99% to avoid noisy early spikes.
inline uint32_t estimateRemainingMinutes(uint32_t elapsedMins, uint8_t progressPct) {
  if (elapsedMins < 5u || progressPct < 5u || progressPct >= 99u) return 0u;
  const uint64_t rem = (static_cast<uint64_t>(elapsedMins) * static_cast<uint64_t>(100u - progressPct) +
                        static_cast<uint64_t>(progressPct / 2u)) /
                       static_cast<uint64_t>(progressPct);
  if (rem == 0u || rem > 6000u) return 0u;
  return static_cast<uint32_t>(rem);
}

inline std::string toLowerAscii(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    out.push_back(static_cast<char>((u >= 'A' && u <= 'Z') ? (u - 'A' + 'a') : u));
  }
  return out;
}

inline std::string trimReadingUxText(const std::string& s) {
  size_t a = 0u;
  size_t b = s.size();
  while (a < b && static_cast<unsigned char>(s[a]) <= ' ') ++a;
  while (b > a && static_cast<unsigned char>(s[b - 1u]) <= ' ') --b;
  return s.substr(a, b - a);
}

// Collapses whitespace/newlines, strips stray quotes/bullets, and truncates UTF-8 safely
// at a word boundary with trailing "..." when needed.
inline std::string sanitizeHighlightSnippet(const std::string& raw, size_t maxBytes = 150u) {
  std::string collapsed;
  collapsed.reserve(std::min(raw.size(), maxBytes + 32u));
  bool prevSpace = true;
  for (size_t i = 0u; i < raw.size(); ++i) {
    const unsigned char u = static_cast<unsigned char>(raw[i]);
    if (u == '\r' || u == '\n' || u == '\t' || u == ' ') {
      if (!prevSpace) {
        collapsed.push_back(' ');
        prevSpace = true;
      }
      continue;
    }
    if (u == '"') continue;
    collapsed.push_back(raw[i]);
    prevSpace = false;
  }
  while (!collapsed.empty() &&
         (collapsed.front() == ' ' || collapsed.front() == '-' || collapsed.front() == '*')) {
    collapsed.erase(collapsed.begin());
  }
  while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
  if (collapsed.size() <= maxBytes) return collapsed;
  if (maxBytes <= 3u) return utf8Truncate(collapsed, maxBytes);
  std::string cut = utf8Truncate(collapsed, maxBytes - 3u);
  const size_t sp = cut.rfind(' ');
  if (sp != std::string::npos && sp + 20u >= cut.size()) {
    cut.resize(sp);
  }
  while (!cut.empty() && (cut.back() == ' ' || cut.back() == ',' || cut.back() == ';' || cut.back() == ':')) {
    cut.pop_back();
  }
  return cut + "...";
}

// Formats a single markdown highlight entry for /sync/highlights.md.
// Preserves legacy duration-only format when excerpt is empty.
inline std::string formatQuickHighlightEntry(const char* title, int pct, uint32_t sessionMins,
                                             const char* chapter, const char* excerpt) {
  const std::string safeTitle = (title != nullptr && title[0] != '\0') ? std::string(title) : std::string("Book");
  const int safePct = std::max(0, std::min(100, pct));
  const std::string snippet = (excerpt != nullptr) ? sanitizeHighlightSnippet(excerpt, 150u) : std::string();
  if (!snippet.empty()) {
    const std::string chap = (chapter != nullptr) ? sanitizeHighlightSnippet(chapter, 48u) : std::string();
    std::string line = "- **" + safeTitle + "** (" + std::to_string(safePct) + "%";
    if (!chap.empty()) line += ", " + chap;
    line += "): \"" + snippet + "\"\n";
    return line;
  }
  const std::string dur = ReadingStats::formatDuration(sessionMins);
  return "- **" + safeTitle + "** (" + std::to_string(safePct) + "%" + (dur.empty() ? "" : (", " + dur)) + ")\n";
}

// Parses `- **<Title>** ...` lines from /sync/highlights.md matching primaryTitle or altTitle
// (case-insensitive), returning newest-first display strings up to maxEntries.
inline void extractHighlightsForBook(const std::string& markdown, const std::string& primaryTitle,
                                     const std::string& altTitle, std::vector<std::string>& outEntries,
                                     size_t maxEntries = 24u) {
  outEntries.clear();
  const std::string pKey = toLowerAscii(trimReadingUxText(primaryTitle));
  const std::string aKey = toLowerAscii(trimReadingUxText(altTitle));
  if (pKey.empty() && aKey.empty()) return;

  std::vector<std::string> matched;
  size_t pos = 0u;
  while (pos < markdown.size()) {
    const size_t nl = markdown.find('\n', pos);
    const size_t len = (nl == std::string::npos) ? (markdown.size() - pos) : (nl - pos);
    std::string line = markdown.substr(pos, len);
    pos = (nl == std::string::npos) ? markdown.size() : (nl + 1u);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.size() < 8u || line.compare(0u, 4u, "- **") != 0) continue;
    const size_t closeBold = line.find("**", 4u);
    if (closeBold == std::string::npos) continue;
    const std::string recTitle = toLowerAscii(trimReadingUxText(line.substr(4u, closeBold - 4u)));
    const bool hit = (!pKey.empty() && recTitle == pKey) || (!aKey.empty() && recTitle == aKey);
    if (!hit) continue;
    std::string rest = trimReadingUxText(line.substr(closeBold + 2u));
    if (!rest.empty()) matched.push_back(std::move(rest));
  }
  for (size_t i = matched.size(); i > 0u && outEntries.size() < maxEntries; --i) {
    outEntries.push_back(std::move(matched[i - 1u]));
  }
}

inline void parseUpNextText(const std::string& raw, std::vector<std::string>& outPaths) {
  outPaths.clear();
  size_t pos = 0u;
  while (pos < raw.size() && outPaths.size() < kMaxUpNextEntries) {
    const size_t nl = raw.find('\n', pos);
    const size_t len = (nl == std::string::npos) ? (raw.size() - pos) : (nl - pos);
    std::string line = trimReadingUxText(raw.substr(pos, len));
    pos = (nl == std::string::npos) ? raw.size() : (nl + 1u);
    if (line.empty()) continue;
    if (std::find(outPaths.begin(), outPaths.end(), line) != outPaths.end()) continue;
    outPaths.push_back(std::move(line));
  }
}

inline std::string serializeUpNextText(const std::vector<std::string>& paths) {
  std::string out;
  size_t count = 0u;
  for (const auto& p : paths) {
    const std::string clean = trimReadingUxText(p);
    if (clean.empty()) continue;
    out += clean;
    out.push_back('\n');
    ++count;
    if (count >= kMaxUpNextEntries) break;
  }
  return out;
}

inline bool toggleUpNextEntry(std::vector<std::string>& paths, const std::string& path) {
  const std::string clean = trimReadingUxText(path);
  if (clean.empty()) return false;
  auto it = std::find(paths.begin(), paths.end(), clean);
  if (it != paths.end()) {
    paths.erase(it);
    return false;
  }
  paths.insert(paths.begin(), clean);
  if (paths.size() > kMaxUpNextEntries) paths.resize(kMaxUpNextEntries);
  return true;
}

inline bool removeUpNextEntry(std::vector<std::string>& paths, const std::string& path) {
  const std::string clean = trimReadingUxText(path);
  auto it = std::find(paths.begin(), paths.end(), clean);
  if (it == paths.end()) return false;
  paths.erase(it);
  return true;
}

}  // namespace inkcards
