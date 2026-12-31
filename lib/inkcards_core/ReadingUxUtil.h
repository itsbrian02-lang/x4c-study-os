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

constexpr uint8_t kRefSheetCount = 4u;

// Maps a deck filename or display title to its paired 800x480 landscape reference sheet (1..4).
//   1: /refsheets/ref1.bin  Macroeconomics CLEP
//   2: /refsheets/ref2.bin  College Algebra
//   3: /refsheets/ref3.bin  Logic, Fallacies & Biases
//   4: /refsheets/ref4.bin  Field, Stoic & NATO (default fallback)
inline uint8_t linkedRefSheetForDeck(const std::string& filenameOrTitle) {
  const std::string key = toLowerAscii(filenameOrTitle);
  if (key.find("macro") != std::string::npos || key.find("econ") != std::string::npos) return 1u;
  if (key.find("algebra") != std::string::npos || key.find("math") != std::string::npos ||
      key.find("calc") != std::string::npos) {
    return 2u;
  }
  if (key.find("logic") != std::string::npos || key.find("fallac") != std::string::npos ||
      key.find("vocab") != std::string::npos || key.find("bias") != std::string::npos) {
    return 3u;
  }
  return 4u;
}

inline uint8_t normalizeRefSheetIndex(uint8_t sheetIdx) {
  if (sheetIdx < 1u || sheetIdx > kRefSheetCount) return 4u;
  return sheetIdx;
}

inline const char* refSheetTitle(uint8_t sheetIdx) {
  switch (normalizeRefSheetIndex(sheetIdx)) {
    case 1u:
      return "Macroeconomics CLEP";
    case 2u:
      return "College Algebra";
    case 3u:
      return "Logic, Fallacies & Biases";
    case 4u:
    default:
      return "Field, Stoic & NATO";
  }
}

inline const char* refSheetShortBadge(uint8_t sheetIdx) {
  switch (normalizeRefSheetIndex(sheetIdx)) {
    case 1u:
      return "REF 01";
    case 2u:
      return "REF 02";
    case 3u:
      return "REF 03";
    case 4u:
    default:
      return "REF 04";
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
