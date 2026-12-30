// Little-endian integer, varint (unsigned LEB128), length-prefixed string, and
// IEEE CRC32 helpers over the ByteReader / ByteWriter interfaces.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "ByteStream.h"

namespace inkcards {

// --- IEEE 802.3 CRC32 (poly 0xEDB88320, bitwise for zero RAM overhead) -----

inline uint32_t crc32Update(uint32_t crc, const void* data, size_t len) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < len; ++i) {
    crc ^= static_cast<uint32_t>(bytes[i]);
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1u) != 0u ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
  }
  return crc;
}

inline uint32_t crc32Finalize(uint32_t crc) { return crc ^ 0xFFFFFFFFu; }

// --- reading ---------------------------------------------------------------

inline bool readU8(ByteReader& r, uint8_t& out) { return r.read(&out, 1) == 1; }

inline bool readU16(ByteReader& r, uint16_t& out) {
  uint8_t b[2];
  if (r.read(b, 2) != 2) return false;
  out = static_cast<uint16_t>(static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8));
  return true;
}

inline bool readU32(ByteReader& r, uint32_t& out) {
  uint8_t b[4];
  if (r.read(b, 4) != 4) return false;
  out = static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) | (static_cast<uint32_t>(b[2]) << 16) |
        (static_cast<uint32_t>(b[3]) << 24);
  return true;
}

// Unsigned LEB128. Reads at most 5 bytes (enough for a 32-bit value).
inline bool readVarint(ByteReader& r, uint32_t& out) {
  uint32_t result = 0;
  int shift = 0;
  for (int i = 0; i < 5; ++i) {
    uint8_t byte = 0;
    if (r.read(&byte, 1) != 1) return false;
    // Reject overflow bits in the 5th byte (only the low 4 bits fit in uint32_t).
    if (i == 4 && (byte & 0xF0u) != 0u) return false;
    result |= static_cast<uint32_t>(byte & 0x7Fu) << shift;
    if ((byte & 0x80u) == 0u) {
      out = result;
      return true;
    }
    shift += 7;
  }
  return false;  // overlong / malformed
}

// varint length prefix followed by that many UTF-8 bytes.
inline bool readString(ByteReader& r, std::string& out) {
  uint32_t len = 0;
  if (!readVarint(r, len)) return false;
  const uint32_t pos = r.position();
  const uint32_t sz = r.size();
  if (pos > sz || len > sz - pos) return false;
  out.resize(len);
  if (len == 0) return true;
  return r.read(&out[0], len) == len;
}

// Skip a length-prefixed string without materialising it.
inline bool skipString(ByteReader& r) {
  uint32_t len = 0;
  if (!readVarint(r, len)) return false;
  const uint32_t pos = r.position();
  const uint32_t sz = r.size();
  if (pos > sz || len > sz - pos) return false;
  return r.seek(pos + len);
}

// --- writing ---------------------------------------------------------------

inline bool writeU8(ByteWriter& w, uint8_t v) { return w.write(&v, 1) == 1; }

inline bool writeU16(ByteWriter& w, uint16_t v) {
  uint8_t b[2] = {static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8) & 0xFFu)};
  return w.write(b, 2) == 2;
}

inline bool writeU32(ByteWriter& w, uint32_t v) {
  uint8_t b[4] = {static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8) & 0xFFu),
                  static_cast<uint8_t>((v >> 16) & 0xFFu), static_cast<uint8_t>((v >> 24) & 0xFFu)};
  return w.write(b, 4) == 4;
}

inline bool writeVarint(ByteWriter& w, uint32_t v) {
  uint8_t byte = 0;
  do {
    byte = static_cast<uint8_t>(v & 0x7Fu);
    v >>= 7;
    if (v != 0u) byte = static_cast<uint8_t>(byte | 0x80u);
    if (w.write(&byte, 1) != 1) return false;
  } while (v != 0u);
  return true;
}

inline bool writeString(ByteWriter& w, const std::string& s) {
  if (!writeVarint(w, static_cast<uint32_t>(s.size()))) return false;
  if (!s.empty() && w.write(s.data(), s.size()) != s.size()) return false;
  return true;
}

}  // namespace inkcards
