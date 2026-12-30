// UTF-8 safe byte-bounded truncation helpers (never splits a multi-byte sequence).
#pragma once

#include <cstddef>
#include <cstring>
#include <string>

namespace inkcards {

inline bool isUtf8Continuation(unsigned char c) { return (c & 0xC0u) == 0x80u; }

inline size_t utf8SafePrefixLen(const char* src, size_t srcLen, size_t maxBytes) {
  if (!src || maxBytes == 0u) return 0u;
  if (srcLen <= maxBytes) return srcLen;
  size_t len = maxBytes;
  while (len > 0u && isUtf8Continuation(static_cast<unsigned char>(src[len]))) {
    --len;
  }
  return len;
}

inline std::string utf8Truncate(const char* src, size_t maxBytes) {
  if (!src || maxBytes == 0u) return "";
  const size_t srcLen = std::strlen(src);
  return std::string(src, utf8SafePrefixLen(src, srcLen, maxBytes));
}

inline std::string utf8Truncate(const std::string& src, size_t maxBytes) {
  return std::string(src.data(), utf8SafePrefixLen(src.data(), src.size(), maxBytes));
}

inline void utf8TruncateInPlace(std::string& s, size_t maxBytes) {
  const size_t len = utf8SafePrefixLen(s.data(), s.size(), maxBytes);
  if (len < s.size()) s.resize(len);
}

inline void utf8PopBack(std::string& s) {
  while (!s.empty()) {
    const unsigned char back = static_cast<unsigned char>(s.back());
    s.pop_back();
    if (!isUtf8Continuation(back)) break;
  }
}

}  // namespace inkcards
