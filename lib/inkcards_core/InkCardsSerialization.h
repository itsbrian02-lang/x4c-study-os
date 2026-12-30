// Little-endian integer, varint (unsigned LEB128), length-prefixed string, and
// IEEE CRC32 helpers over ByteReader / ByteWriter and raw byte buffers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "ByteStream.h"

namespace inkcards {

// --- IEEE 802.3 CRC32 (poly 0xEDB88320, bitwise for zero RAM overhead) -----

inline uint32_t crc32Update(uint32_t crc, const void* data, size_t len) {
  if (!data || len == 0u) return crc;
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

inline uint32_t crc32Bytes(const uint8_t* data, size_t len) {
  return crc32Finalize(crc32Update(0xFFFFFFFFu, data, len));
}

// --- raw buffer little-endian helpers --------------------------------------

inline uint16_t readU16Le(const uint8_t* src) {
  return static_cast<uint16_t>(static_cast<uint32_t>(src[0]) | (static_cast<uint32_t>(src[1]) << 8));
}

inline uint32_t readU32Le(const uint8_t* src) {
  return static_cast<uint32_t>(src[0]) | (static_cast<uint32_t>(src[1]) << 8) | (static_cast<uint32_t>(src[2]) << 16) |
         (static_cast<uint32_t>(src[3]) << 24);
}

inline void writeU16Le(uint8_t* dst, uint16_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void writeU32Le(uint8_t* dst, uint32_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

// --- stream reading --------------------------------------------------------

inline bool readU8(ByteReader& r, uint8_t& out) { return r.read(&out, 1) == 1; }

inline bool readU16(ByteReader& r, uint16_t& out) {
  uint8_t b[2];
  if (r.read(b, 2) != 2) return false;
  out = readU16Le(b);
  return true;
}

inline bool readU32(ByteReader& r, uint32_t& out) {
  uint8_t b[4];
  if (r.read(b, 4) != 4) return false;
  out = readU32Le(b);
  return true;
}

// Unsigned LEB128. Reads at most 5 bytes (enough for a 32-bit value).
inline bool readVarint(ByteReader& r, uint32_t& out) {
  uint32_t result = 0;
  int shift = 0;
  for (int i = 0; i < 5; ++i) {
    uint8_t byte = 0;
    if (r.read(&byte, 1) != 1) return false;
    if (i == 4 && (byte & 0xF0u) != 0u) return false;
    result |= static_cast<uint32_t>(byte & 0x7Fu) << shift;
    if ((byte & 0x80u) == 0u) {
      out = result;
      return true;
    }
    shift += 7;
  }
  return false;
}

// varint length prefix followed by that many UTF-8 bytes (optional maxLen cap).
inline bool readString(ByteReader& r, std::string& out, uint32_t maxLen = 0xFFFFFFFFu) {
  uint32_t len = 0;
  if (!readVarint(r, len)) return false;
  if (len > maxLen) return false;
  const uint32_t pos = r.position();
  const uint32_t sz = r.size();
  if (pos > sz || len > sz - pos) return false;
  out.resize(len);
  if (len == 0u) return true;
  if (r.read(&out[0], len) != len) {
    out.clear();
    return false;
  }
  return true;
}

inline bool skipString(ByteReader& r) {
  uint32_t len = 0;
  if (!readVarint(r, len)) return false;
  const uint32_t pos = r.position();
  const uint32_t sz = r.size();
  if (pos > sz || len > sz - pos) return false;
  return r.seek(pos + len);
}

// --- stream writing --------------------------------------------------------

inline bool writeU8(ByteWriter& w, uint8_t v) { return w.write(&v, 1) == 1; }

inline bool writeU16(ByteWriter& w, uint16_t v) {
  uint8_t b[2];
  writeU16Le(b, v);
  return w.write(b, 2) == 2;
}

inline bool writeU32(ByteWriter& w, uint32_t v) {
  uint8_t b[4];
  writeU32Le(b, v);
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
  if (s.size() > 0xFFFFFFFFULL) return false;
  if (!writeVarint(w, static_cast<uint32_t>(s.size()))) return false;
  if (!s.empty() && w.write(s.data(), s.size()) != s.size()) return false;
  return true;
}

}  // namespace inkcards
