// InkCards on-card format constants, shared by the firmware and mirrored by
// tools/csv2deck.py (INKD v1 / INKR v2 with legacy v1 read support).
//
// Deliberately free of Arduino / FreeInk SDK dependencies so it compiles
// unchanged on the ESP32-S3 target (Xteink X4 Classic) and on a desktop host.
#pragma once

#include <cstdint>

namespace inkcards {

// ".deck" magic: 'I','N','K','D'.
constexpr uint8_t kDeckMagic[4] = {0x49, 0x4E, 0x4B, 0x44};
constexpr uint8_t kDeckVersion = 1;

// ".rev" magic: 'I','N','K','R'.
constexpr uint8_t kRevMagic[4] = {0x49, 0x4E, 0x4B, 0x52};
constexpr uint8_t kRevVersionLegacy = 1;  // no CRC32 trailer, no record flags
constexpr uint8_t kRevVersion = 2;        // IEEE CRC32 trailer + per-record flags

// Per-record .rev flags (byte 15 of each 16-byte record in INKR v2).
constexpr uint8_t kRevFlagFlagged = 1u << 0;
constexpr uint8_t kRevFlagSuspended = 1u << 1;
constexpr uint8_t kLeechLapseThreshold = 8u;

// Deck header flag bits.
enum DeckFlag : uint8_t {
  DECK_FLAG_HAS_PINYIN = 1u << 0,
};

// Card field types. Values are stable on-disk identifiers.
enum FieldType : uint8_t {
  FIELD_FRONT = 0,
  FIELD_BACK = 1,
  FIELD_PINYIN = 2,
  FIELD_EXAMPLE = 3,
  FIELD_NOTES = 4,
  FIELD_HINT = 5,
  FIELD_TAGS = 6,
};

constexpr uint16_t fieldMaskBit(FieldType t) {
  return static_cast<unsigned>(t) < 16u ? static_cast<uint16_t>(1u << static_cast<unsigned>(t)) : uint16_t{0u};
}

// Review grades, ordered from worst to best.
enum Grade : uint8_t {
  GRADE_AGAIN = 0,
  GRADE_HARD = 1,
  GRADE_GOOD = 2,
  GRADE_EASY = 3,
};

constexpr uint32_t kSecondsPerDay = 86400u;

}  // namespace inkcards
