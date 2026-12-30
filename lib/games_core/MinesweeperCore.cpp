#include "MinesweeperCore.h"

#include "GamesPrng.h"

namespace games {

void MinesweeperCore::newGame(uint32_t seed) {
  mines_.fill(0u);
  adj_.fill(0u);
  revealed_.fill(0u);
  flagged_.fill(0u);
  placed_ = false;
  lost_ = false;
  won_ = false;
  curRow_ = 4;
  curCol_ = 4;
  seed_ = seed != 0u ? seed : 1u;
  revealedCount_ = 0;
  moves_ = 0;
}

void MinesweeperCore::placeMines(size_t safeRow, size_t safeCol) {
  Prng rng(seed_);
  uint32_t placed = 0;
  while (placed < kMines) {
    const size_t idx = rng.next() % kCells;
    const size_t r = idx / kSize;
    const size_t c = idx % kSize;
    if (mines_[idx] != 0u) continue;
    // Keep the first-clicked cell and all 8 neighbors mine-free.
    const int dr = static_cast<int>(r) - static_cast<int>(safeRow);
    const int dc = static_cast<int>(c) - static_cast<int>(safeCol);
    if (dr >= -1 && dr <= 1 && dc >= -1 && dc <= 1) continue;
    mines_[idx] = 1u;
    ++placed;
  }
  for (size_t r = 0; r < kSize; ++r) {
    for (size_t c = 0; c < kSize; ++c) {
      uint8_t n = 0;
      for (int dr = -1; dr <= 1; ++dr) {
        for (int dc = -1; dc <= 1; ++dc) {
          if (dr == 0 && dc == 0) continue;
          const int nr = static_cast<int>(r) + dr;
          const int nc = static_cast<int>(c) + dc;
          if (nr >= 0 && nr < static_cast<int>(kSize) && nc >= 0 && nc < static_cast<int>(kSize)) {
            if (mines_[static_cast<size_t>(nr) * kSize + static_cast<size_t>(nc)] != 0u) ++n;
          }
        }
      }
      adj_[r * kSize + c] = n;
    }
  }
  placed_ = true;
}

void MinesweeperCore::moveCursor(int dr, int dc) {
  int r = (static_cast<int>(curRow_) + dr) % static_cast<int>(kSize);
  int c = (static_cast<int>(curCol_) + dc) % static_cast<int>(kSize);
  if (r < 0) r += static_cast<int>(kSize);
  if (c < 0) c += static_cast<int>(kSize);
  curRow_ = static_cast<size_t>(r);
  curCol_ = static_cast<size_t>(c);
}

void MinesweeperCore::setCursor(size_t row, size_t col) {
  curRow_ = row % kSize;
  curCol_ = col % kSize;
}

void MinesweeperCore::toggleFlag() {
  if (lost_ || won_) return;
  const size_t idx = curRow_ * kSize + curCol_;
  if (revealed_[idx] != 0u) return;
  flagged_[idx] = flagged_[idx] != 0u ? 0u : 1u;
  ++moves_;
}

bool MinesweeperCore::reveal() {
  if (lost_ || won_) return false;
  const size_t startIdx = curRow_ * kSize + curCol_;
  if (flagged_[startIdx] != 0u || revealed_[startIdx] != 0u) return false;
  if (!placed_) placeMines(curRow_, curCol_);
  ++moves_;
  if (mines_[startIdx] != 0u) {
    revealed_[startIdx] = 1u;
    lost_ = true;
    return true;
  }

  // Iterative flood-fill using fixed 81-byte stack + queued mask (each cell
  // pushed at most once -> zero recursion, zero heap, guaranteed <= kCells).
  std::array<uint8_t, kCells> stack{};
  std::array<uint8_t, kCells> queued{};
  size_t top = 0;
  stack[top++] = static_cast<uint8_t>(startIdx);
  queued[startIdx] = 1u;
  while (top > 0u) {
    const size_t idx = stack[--top];
    if (revealed_[idx] != 0u || flagged_[idx] != 0u) continue;
    revealed_[idx] = 1u;
    ++revealedCount_;
    if (adj_[idx] != 0u) continue;
    const size_t r = idx / kSize;
    const size_t c = idx % kSize;
    for (int dr = -1; dr <= 1; ++dr) {
      for (int dc = -1; dc <= 1; ++dc) {
        if (dr == 0 && dc == 0) continue;
        const int nr = static_cast<int>(r) + dr;
        const int nc = static_cast<int>(c) + dc;
        if (nr < 0 || nr >= static_cast<int>(kSize) || nc < 0 || nc >= static_cast<int>(kSize)) continue;
        const size_t nidx = static_cast<size_t>(nr) * kSize + static_cast<size_t>(nc);
        if (revealed_[nidx] == 0u && flagged_[nidx] == 0u && queued[nidx] == 0u && top < kCells) {
          queued[nidx] = 1u;
          stack[top++] = static_cast<uint8_t>(nidx);
        }
      }
    }
  }
  if (revealedCount_ + kMines == kCells) won_ = true;
  return true;
}

}  // namespace games
