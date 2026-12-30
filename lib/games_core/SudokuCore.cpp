#include "SudokuCore.h"

#include <algorithm>

#include "GamesPrng.h"

namespace games {

namespace {

constexpr uint8_t kMagic[4] = {'G', 'S', 'D', '1'};
constexpr size_t kPayloadSize = 4u + 81u + 81u + 4u;  // magic + board + fixed + meta
constexpr size_t kTotalSize = kPayloadSize + 4u;      // + CRC32

constexpr uint8_t kBaseSolved[81] = {
    5, 3, 4, 6, 7, 8, 9, 1, 2, 6, 7, 2, 1, 9, 5, 3, 4, 8, 1, 9, 8, 3, 4, 2, 5, 6, 7,
    8, 5, 9, 7, 6, 1, 4, 2, 3, 4, 2, 6, 8, 5, 3, 7, 9, 1, 7, 1, 3, 9, 2, 4, 8, 5, 6,
    9, 6, 1, 5, 3, 7, 2, 8, 4, 2, 8, 7, 4, 1, 9, 6, 3, 5, 3, 4, 5, 2, 8, 6, 1, 7, 9};

}  // namespace

void SudokuCore::newGame(uint8_t diff, uint32_t seed) {
  difficulty_ = diff > 1u ? 1u : diff;
  moves_ = 0;
  curRow_ = 0;
  curCol_ = 0;
  Prng rng(seed);

  // Build seeded digit, row, and column permutations preserving Sudoku validity.
  std::array<uint8_t, 10> digits = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  for (size_t i = 9; i > 1; --i) std::swap(digits[i], digits[1u + (rng.next() % i)]);

  std::array<size_t, 9> rowMap = {0, 1, 2, 3, 4, 5, 6, 7, 8};
  std::array<size_t, 9> colMap = {0, 1, 2, 3, 4, 5, 6, 7, 8};
  for (size_t band = 0; band < 3; ++band) {
    for (size_t i = 2; i > 0; --i) {
      std::swap(rowMap[band * 3u + i], rowMap[band * 3u + (rng.next() % (i + 1u))]);
      std::swap(colMap[band * 3u + i], colMap[band * 3u + (rng.next() % (i + 1u))]);
    }
  }

  for (size_t r = 0; r < 9; ++r) {
    for (size_t c = 0; c < 9; ++c) {
      board_[r * 9u + c] = digits[kBaseSolved[rowMap[r] * 9u + colMap[c]]];
      fixed_[r * 9u + c] = 1u;
    }
  }

  // Remove cells deterministically (Easy: 41 clues / 40 removed; Medium: 31 clues / 50 removed).
  const size_t targetRemove = (difficulty_ == 0u) ? 40u : 50u;
  std::array<size_t, 81> order{};
  for (size_t i = 0; i < 81u; ++i) order[i] = i;
  for (size_t i = 80; i > 0; --i) std::swap(order[i], order[rng.next() % (i + 1u)]);
  for (size_t i = 0; i < targetRemove; ++i) {
    board_[order[i]] = 0u;
    fixed_[order[i]] = 0u;
  }
}

void SudokuCore::moveCursor(int dr, int dc) {
  int r = (static_cast<int>(curRow_) + dr) % 9;
  int c = (static_cast<int>(curCol_) + dc) % 9;
  if (r < 0) r += 9;
  if (c < 0) c += 9;
  curRow_ = static_cast<size_t>(r);
  curCol_ = static_cast<size_t>(c);
  ++moves_;
}

void SudokuCore::setCursor(size_t row, size_t col) {
  curRow_ = row % 9u;
  curCol_ = col % 9u;
}

void SudokuCore::cycleDigit() {
  const size_t idx = curRow_ * 9u + curCol_;
  if (fixed_[idx] != 0u) return;
  board_[idx] = static_cast<uint8_t>((board_[idx] + 1u) % 10u);
  ++moves_;
}

void SudokuCore::setDigit(uint8_t digit) {
  const size_t idx = curRow_ * 9u + curCol_;
  if (fixed_[idx] != 0u || digit > 9u) return;
  board_[idx] = digit;
  ++moves_;
}

uint32_t SudokuCore::givenCount() const {
  uint32_t n = 0;
  for (uint8_t f : fixed_) {
    if (f != 0u) ++n;
  }
  return n;
}

bool SudokuCore::hasConflict(size_t idx) const {
  if (idx >= 81u || board_[idx] == 0u) return false;
  const uint8_t val = board_[idx];
  const size_t row = idx / 9u;
  const size_t col = idx % 9u;
  const size_t br = (row / 3u) * 3u;
  const size_t bc = (col / 3u) * 3u;
  for (size_t i = 0; i < 9u; ++i) {
    const size_t ri = row * 9u + i;
    if (ri != idx && board_[ri] == val) return true;
    const size_t ci = i * 9u + col;
    if (ci != idx && board_[ci] == val) return true;
    const size_t bi = (br + i / 3u) * 9u + (bc + i % 3u);
    if (bi != idx && board_[bi] == val) return true;
  }
  return false;
}

bool SudokuCore::isSolved() const {
  for (size_t i = 0; i < 81u; ++i) {
    if (board_[i] == 0u || hasConflict(i)) return false;
  }
  return true;
}

void SudokuCore::serialize(std::vector<uint8_t>& out) const {
  out.assign(kTotalSize, 0u);
  for (size_t i = 0; i < 4u; ++i) out[i] = kMagic[i];
  for (size_t i = 0; i < 81u; ++i) out[4u + i] = board_[i];
  for (size_t i = 0; i < 81u; ++i) out[85u + i] = fixed_[i];
  out[166] = static_cast<uint8_t>(curRow_);
  out[167] = static_cast<uint8_t>(curCol_);
  out[168] = difficulty_;
  out[169] = 0u;
  appendU32Le(&out[kPayloadSize], crc32Bytes(out.data(), kPayloadSize));
}

bool SudokuCore::deserialize(const uint8_t* data, size_t len) {
  if (data == nullptr || len != kTotalSize) return false;
  for (size_t i = 0; i < 4u; ++i) {
    if (data[i] != kMagic[i]) return false;
  }
  if (crc32Bytes(data, kPayloadSize) != readU32Le(&data[kPayloadSize])) return false;
  for (size_t i = 0; i < 81u; ++i) {
    if (data[4u + i] > 9u) return false;
  }
  if (data[166] >= 9u || data[167] >= 9u || data[168] > 1u) return false;
  for (size_t i = 0; i < 81u; ++i) {
    board_[i] = data[4u + i];
    fixed_[i] = data[85u + i] != 0u ? 1u : 0u;
  }
  curRow_ = data[166];
  curCol_ = data[167];
  difficulty_ = data[168];
  moves_ = 0;
  return true;
}

void SudokuCore::loadRawForTest(const uint8_t values[81]) {
  for (size_t i = 0; i < 81u; ++i) {
    board_[i] = values[i];
    fixed_[i] = 0u;
  }
}

}  // namespace games
