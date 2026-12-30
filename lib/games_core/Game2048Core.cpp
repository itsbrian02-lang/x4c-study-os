#include "Game2048Core.h"

#include "GamesPrng.h"

namespace games {

namespace {

constexpr uint8_t kMagic[4] = {'G', '2', '0', '4'};
constexpr size_t kPayloadSize = 4u + 32u + 12u;  // magic + 16*u16 + score + best + rng
constexpr size_t kTotalSize = kPayloadSize + 4u;  // + CRC32

bool slideLineLeft(uint16_t line[4], uint32_t& scoreAdd) {
  uint16_t compact[4] = {0, 0, 0, 0};
  size_t w = 0;
  for (size_t i = 0; i < 4u; ++i) {
    if (line[i] != 0u) compact[w++] = line[i];
  }
  uint16_t out[4] = {0, 0, 0, 0};
  size_t ow = 0;
  size_t i = 0;
  while (i < w) {
    if (i + 1u < w && compact[i] == compact[i + 1u]) {
      const uint16_t merged = static_cast<uint16_t>(compact[i] * 2u);
      out[ow++] = merged;
      scoreAdd += merged;
      i += 2u;  // Prevent double-merge in a single move.
    } else {
      out[ow++] = compact[i];
      i += 1u;
    }
  }
  bool changed = false;
  for (size_t j = 0; j < 4u; ++j) {
    if (line[j] != out[j]) changed = true;
    line[j] = out[j];
  }
  return changed;
}

}  // namespace

void Game2048Core::newGame(uint32_t seed) {
  board_.fill(0u);
  score_ = 0;
  moves_ = 0;
  rngState_ = seed != 0u ? seed : 0x9E3779B9u;
  spawnRandom();
  spawnRandom();
}

void Game2048Core::spawnRandom() {
  size_t empty[16];
  size_t count = 0;
  for (size_t i = 0; i < 16u; ++i) {
    if (board_[i] == 0u) empty[count++] = i;
  }
  if (count == 0u) return;
  Prng rng(rngState_);
  const size_t pick = empty[rng.next() % count];
  const uint16_t val = (rng.next() % 10u == 0u) ? 4u : 2u;
  rngState_ = rng.state();
  board_[pick] = val;
}

bool Game2048Core::move(Dir2048 dir, bool spawnTile) {
  bool anyChanged = false;
  uint32_t scoreAdd = 0;
  for (size_t i = 0; i < 4u; ++i) {
    uint16_t line[4];
    for (size_t j = 0; j < 4u; ++j) {
      switch (dir) {
        case Dir2048::Left: line[j] = board_[i * 4u + j]; break;
        case Dir2048::Right: line[j] = board_[i * 4u + (3u - j)]; break;
        case Dir2048::Up: line[j] = board_[j * 4u + i]; break;
        case Dir2048::Down: line[j] = board_[(3u - j) * 4u + i]; break;
      }
    }
    if (slideLineLeft(line, scoreAdd)) anyChanged = true;
    for (size_t j = 0; j < 4u; ++j) {
      switch (dir) {
        case Dir2048::Left: board_[i * 4u + j] = line[j]; break;
        case Dir2048::Right: board_[i * 4u + (3u - j)] = line[j]; break;
        case Dir2048::Up: board_[j * 4u + i] = line[j]; break;
        case Dir2048::Down: board_[(3u - j) * 4u + i] = line[j]; break;
      }
    }
  }
  if (!anyChanged) return false;
  score_ += scoreAdd;
  if (score_ > bestScore_) bestScore_ = score_;
  ++moves_;
  if (spawnTile) spawnRandom();
  return true;
}

bool Game2048Core::canMove() const {
  for (size_t r = 0; r < 4u; ++r) {
    for (size_t c = 0; c < 4u; ++c) {
      const uint16_t v = board_[r * 4u + c];
      if (v == 0u) return true;
      if (c + 1u < 4u && board_[r * 4u + c + 1u] == v) return true;
      if (r + 1u < 4u && board_[(r + 1u) * 4u + c] == v) return true;
    }
  }
  return false;
}

bool Game2048Core::hasWon() const {
  for (uint16_t v : board_) {
    if (v >= 2048u) return true;
  }
  return false;
}

void Game2048Core::serialize(std::vector<uint8_t>& out) const {
  out.assign(kTotalSize, 0u);
  for (size_t i = 0; i < 4u; ++i) out[i] = kMagic[i];
  for (size_t i = 0; i < 16u; ++i) {
    out[4u + i * 2u] = static_cast<uint8_t>(board_[i] & 0xFFu);
    out[5u + i * 2u] = static_cast<uint8_t>((board_[i] >> 8) & 0xFFu);
  }
  appendU32Le(&out[36], score_);
  appendU32Le(&out[40], bestScore_);
  appendU32Le(&out[44], rngState_);
  appendU32Le(&out[kPayloadSize], crc32Bytes(out.data(), kPayloadSize));
}

bool Game2048Core::deserialize(const uint8_t* data, size_t len) {
  if (data == nullptr || len != kTotalSize) return false;
  for (size_t i = 0; i < 4u; ++i) {
    if (data[i] != kMagic[i]) return false;
  }
  if (crc32Bytes(data, kPayloadSize) != readU32Le(&data[kPayloadSize])) return false;
  for (size_t i = 0; i < 16u; ++i) {
    board_[i] = static_cast<uint16_t>(static_cast<uint32_t>(data[4u + i * 2u]) |
                                      (static_cast<uint32_t>(data[5u + i * 2u]) << 8));
  }
  score_ = readU32Le(&data[36]);
  bestScore_ = readU32Le(&data[40]);
  rngState_ = readU32Le(&data[44]);
  moves_ = 0;
  return true;
}

void Game2048Core::loadBoardForTest(const std::array<uint16_t, 16>& tiles, uint32_t scoreVal, uint32_t bestVal) {
  board_ = tiles;
  score_ = scoreVal;
  bestScore_ = bestVal;
  moves_ = 0;
}

}  // namespace games
