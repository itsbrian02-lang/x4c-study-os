// Pure C++17 article-stripped ASCII monogram generator shared by X4cTheme and host tests.
#pragma once

#include <cstddef>
#include <string>

namespace inkcards {

inline bool isAsciiAlphaNumByte(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

inline char toUpperAsciiByte(char c) {
  return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

inline char toLowerAsciiByte(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline void formatArticleStrippedMonogram(const std::string& title, char out[3]) {
  auto isSmartApostrophe = [](const std::string& str, size_t idx) -> bool {
    return idx + 2u < str.size() && static_cast<unsigned char>(str[idx]) == 0xE2u &&
           static_cast<unsigned char>(str[idx + 1u]) == 0x80u &&
           static_cast<unsigned char>(str[idx + 2u]) == 0x99u;
  };
  auto isWordChar = [&](const std::string& str, size_t idx) -> bool {
    const unsigned char c = static_cast<unsigned char>(str[idx]);
    return isAsciiAlphaNumByte(c) || c == '\'' || isSmartApostrophe(str, idx);
  };
  auto lowerWord = [](const std::string& w) -> std::string {
    std::string lw;
    lw.reserve(w.size());
    for (char c : w) lw.push_back(toLowerAsciiByte(c));
    return lw;
  };
  auto isStopWord = [&](const std::string& w) -> bool {
    const std::string lw = lowerWord(w);
    return lw == "of" || lw == "the" || lw == "and" || lw == "to" || lw == "in" || lw == "a" || lw == "an" ||
           lw == "for" || lw == "on";
  };
  auto firstAsciiAlphaNum = [](const std::string& w) -> char {
    for (char ch : w) {
      if (isAsciiAlphaNumByte(static_cast<unsigned char>(ch))) return toUpperAsciiByte(ch);
    }
    return '\0';
  };

  size_t trimStart = 0u;
  while (trimStart < title.size() && (title[trimStart] == ' ' || title[trimStart] == '\t')) ++trimStart;
  std::string s = title.substr(trimStart);
  const std::string prefix = lowerWord(s.substr(0u, 4u));
  if (prefix.rfind("the ", 0u) == 0u) s.erase(0u, 4u);
  else if (prefix.rfind("an ", 0u) == 0u) s.erase(0u, 3u);
  else if (prefix.rfind("a ", 0u) == 0u) s.erase(0u, 2u);

  std::string words[8];
  size_t wordCount = 0u;
  size_t pos = 0u;
  while (pos < s.size() && wordCount < 8u) {
    while (pos < s.size() && !isWordChar(s, pos)) ++pos;
    if (pos >= s.size()) break;
    const size_t wStart = pos;
    while (pos < s.size() && isWordChar(s, pos)) {
      pos += isSmartApostrophe(s, pos) ? 3u : 1u;
    }
    words[wordCount++] = s.substr(wStart, pos - wStart);
  }

  const char first = (wordCount > 0u) ? firstAsciiAlphaNum(words[0]) : '\0';
  if (first == '\0') {
    out[0] = 'B';
    out[1] = 'K';
    out[2] = '\0';
    return;
  }
  out[0] = first;
  out[1] = ' ';
  bool foundSecond = false;
  for (size_t k = 1u; k < wordCount; ++k) {
    if (!isStopWord(words[k])) {
      const char ch = firstAsciiAlphaNum(words[k]);
      if (ch != '\0') {
        out[1] = ch;
        foundSecond = true;
        break;
      }
    }
  }
  if (!foundSecond) {
    bool pickedInner = false;
    bool skippedFirst = false;
    for (char ch : words[0]) {
      if (isAsciiAlphaNumByte(static_cast<unsigned char>(ch))) {
        if (!skippedFirst) {
          skippedFirst = true;
        } else {
          out[1] = toUpperAsciiByte(ch);
          pickedInner = true;
          break;
        }
      }
    }
    if (!pickedInner && wordCount > 1u) {
      const char ch = firstAsciiAlphaNum(words[1]);
      if (ch != '\0') out[1] = ch;
    }
  }
  out[2] = '\0';
}

}  // namespace inkcards
