// Pure C++17 CRC32-guarded persistent Arcade High Scores & OS Settings store.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "GamesPrng.h"

namespace games {

struct HighScoreData {
  uint32_t sudokuSolved = 0u;
  uint32_t best2048 = 0u;
  uint32_t minesWon = 0u;
  uint32_t chessSolved = 0u;
  uint32_t maxInkStreak = 0u;
  uint8_t themeId = 1u;         // 0=Paper Classic, 1=Night Ink (default)
  uint16_t sleepMask = 0x0FFFu;  // 12-bit enable mask for sleep slots 1..12 ([25]=0..7, ~[27]b5..6=8..9, ~[24]b3..4=10..11)
  uint8_t pinnedSleep = 0xFFu;   // 0xFF = rotate enabled slots, 0..11 = pinned
  uint8_t sleepPolarityMode = 0u;  // bits 0..1 of [27]: 0=AUTO, 1=DARK, 2=LIGHT, 3=PIN
  uint8_t refreshCadenceIdx = 0u;  // bits 2..3 of [27]: 0=10, 1=20, 2=30, 3=OFF
  bool deckShuffle = false;        // bit 4 of [27]: shuffle InkCards queue

  static uint16_t cadenceTurns(uint8_t idx) {
    if (idx == 0u) return 10u;
    if (idx == 1u) return 20u;
    if (idx == 2u) return 30u;
    return 0u;
  }

  static constexpr size_t kPayloadSize = 4u + 20u + 4u;  // magic + 5*u32 + 4*u8
  static constexpr size_t kTotalSize = kPayloadSize + 4u;  // + CRC32

  void serialize(std::vector<uint8_t>& out) const {
    out.assign(kTotalSize, 0u);
    out[0] = 'G';
    out[1] = 'H';
    out[2] = 'S';
    out[3] = 'C';
    appendU32Le(&out[4], sudokuSolved);
    appendU32Le(&out[8], best2048);
    appendU32Le(&out[12], minesWon);
    appendU32Le(&out[16], chessSolved);
    appendU32Le(&out[20], maxInkStreak);
    const uint16_t sm = sleepMask == 0u ? 0x0FFFu : static_cast<uint16_t>(sleepMask & 0x0FFFu);
    // Store inverted bits [10..11] in [24] bits 3..4 so legacy .sav files (bits 3..4 == 00) keep slots 11 & 12 enabled.
    const uint8_t topDisabled = static_cast<uint8_t>((~(sm >> 10)) & 0x03u);
    out[24] = static_cast<uint8_t>(((themeId == 1u) ? 1u : 0u) | (topDisabled << 3));
    out[25] = static_cast<uint8_t>(sm & 0xFFu);
    out[26] = pinnedSleep;
    const uint8_t pol = sleepPolarityMode <= 3u ? sleepPolarityMode : 0u;
    const uint8_t cad = static_cast<uint8_t>((refreshCadenceIdx & 0x03u) << 2);
    const uint8_t shf = deckShuffle ? 0x10u : 0x00u;
    // Store inverted bits [8..9] so legacy 8-slot .sav files (bits 5..6 == 00) keep slots 9 & 10 enabled.
    const uint8_t hiDisabled = static_cast<uint8_t>((~(sm >> 8)) & 0x03u);
    out[27] = static_cast<uint8_t>(pol | cad | shf | (hiDisabled << 5));
    appendU32Le(&out[kPayloadSize], crc32Bytes(out.data(), kPayloadSize));
  }

  bool deserialize(const uint8_t* data, size_t len) {
    if (data == nullptr || len != kTotalSize) return false;
    if (data[0] != 'G' || data[1] != 'H' || data[2] != 'S' || data[3] != 'C') return false;
    if (crc32Bytes(data, kPayloadSize) != readU32Le(&data[kPayloadSize])) return false;
    // Clamp any legacy or out-of-range themeId (>= 2) safely to Paper Classic (0).
    sudokuSolved = readU32Le(&data[4]);
    best2048 = readU32Le(&data[8]);
    minesWon = readU32Le(&data[12]);
    chessSolved = readU32Le(&data[16]);
    maxInkStreak = readU32Le(&data[20]);
    const uint8_t rawTheme = static_cast<uint8_t>(data[24] & 0x07u);
    themeId = (rawTheme == 1u) ? 1u : 0u;
    const uint8_t hiDisabled = static_cast<uint8_t>((data[27] >> 5) & 0x03u);
    const uint8_t topDisabled = static_cast<uint8_t>((data[24] >> 3) & 0x03u);
    const uint16_t hiMask = static_cast<uint16_t>(((~hiDisabled) & 0x03u) << 8);
    const uint16_t topMask = static_cast<uint16_t>(((~topDisabled) & 0x03u) << 10);
    const uint16_t loadedMask = static_cast<uint16_t>(data[25]) | hiMask | topMask;
    sleepMask = loadedMask == 0u ? 0x0FFFu : loadedMask;
    pinnedSleep = (data[26] < 12u || data[26] == 0xFFu) ? data[26] : 0xFFu;
    sleepPolarityMode = static_cast<uint8_t>(data[27] & 0x03u);
    refreshCadenceIdx = static_cast<uint8_t>((data[27] >> 2) & 0x03u);
    deckShuffle = (data[27] & 0x10u) != 0u;
    return true;
  }
};

}  // namespace games
