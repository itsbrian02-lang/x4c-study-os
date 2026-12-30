// Pure C++17 CRC32-guarded X4C Study OS system preferences (/inkcards/state/system_prefs.rev).
// Stores explicit, non-inverted OS theme, refresh, deck, and sleep-art preferences.
//
// Binary layout ("X4PR" v1, little-endian, 16 bytes total):
//   [0..3]    magic "X4PR"
//   [4]       version = 1
//   [5]       themeId (0 = Paper Classic, 1 = Night Ink)
//   [6]       refreshCadenceIdx (0 = 10, 1 = 20, 2 = 30, 3 = OFF)
//   [7]       deckShuffle (0 = OFF, 1 = ON)
//   [8]       sleepPolarityMode (0 = CYCLE, 1 = PIN)
//   [9]       pinnedSleepSlot (0..11, or 0xFF = none)
//   [10..11]  sleepArtMask (u16 LE, 12 contiguous bits 0..11, default 0x0FFF)
//   [12..15]  IEEE 802.3 CRC32 over [0..11]
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "ByteStream.h"

namespace inkcards {

constexpr uint8_t kSystemPrefsMagic[4] = {'X', '4', 'P', 'R'};
constexpr uint8_t kSystemPrefsVersion = 1u;
constexpr uint16_t kSleepArtFullMask = 0x0FFFu;
constexpr uint8_t kSleepArtSlotCount = 12u;
constexpr uint8_t kSleepSlotUnpinned = 0xFFu;
constexpr uint8_t kSleepModeCycle = 0u;
constexpr uint8_t kSleepModePin = 1u;

struct SystemPrefs {
  uint8_t themeId = 1u;            // 0 = Paper Classic, 1 = Night Ink (default)
  uint8_t refreshCadenceIdx = 0u;  // 0 = 10, 1 = 20, 2 = 30, 3 = OFF
  uint8_t deckShuffle = 0u;        // 0 = OFF, 1 = ON
  uint8_t sleepPolarityMode = 0u;  // 0 = CYCLE, 1 = PIN
  uint8_t pinnedSleepSlot = kSleepSlotUnpinned;
  uint16_t sleepArtMask = kSleepArtFullMask;

  static constexpr size_t kPayloadSize = 12u;
  static constexpr size_t kTotalSize = 16u;

  static constexpr uint16_t cadenceTurns(uint8_t idx) {
    return idx == 0u ? 10u : (idx == 1u ? 20u : (idx == 2u ? 30u : 0u));
  }

  static constexpr size_t expectedSerializedSize() { return kTotalSize; }

  void sanitize();
  void serialize(std::vector<uint8_t>& out) const;
  bool deserialize(const uint8_t* data, size_t len);
  bool save(ByteWriter& w) const;
  bool load(ByteReader& r);

  static bool verifyCrc(ByteReader& r);
  static bool loadWithBackup(ByteReader& primary, ByteReader* backup, SystemPrefs& out, bool& usedBackup);
};

}  // namespace inkcards
