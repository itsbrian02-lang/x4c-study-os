// FNV-1a 32-bit hash, used for stable deck IDs and normalized book hashes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace inkcards {

inline uint32_t fnv1a32(const char* data, size_t len) {
  uint32_t hash = 0x811c9dc5u;
  if (!data) return hash;
  for (size_t i = 0u; i < len; ++i) {
    hash ^= static_cast<unsigned char>(data[i]);
    hash *= 0x01000193u;
  }
  return hash;
}

inline uint32_t fnv1a32(const std::string& s) { return fnv1a32(s.data(), s.size()); }

// Eight lowercase hex digits, as used for the .rev filename.
inline std::string deckIdHex(const std::string& name) {
  uint32_t h = fnv1a32(name);
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out(8, '0');
  for (size_t i = 8; i-- > 0;) {
    out[i] = kDigits[h & 0xFu];
    h >>= 4;
  }
  return out;
}

}  // namespace inkcards
