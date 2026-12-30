// Pure C++17 9x9 Minesweeper engine with first-click safety and iterative
// flood-fill (zero recursion, zero heap allocation, zero Arduino dependencies).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace games {

class MinesweeperCore {
 public:
  static constexpr size_t kSize = 9u;
  static constexpr size_t kCells = kSize * kSize;
  static constexpr uint32_t kMines = 10u;

  void newGame(uint32_t seed);
  void moveCursor(int dr, int dc);
  void setCursor(size_t row, size_t col);
  void toggleFlag();
  bool reveal();

  size_t cursorRow() const { return curRow_; }
  size_t cursorCol() const { return curCol_; }
  bool isRevealed(size_t r, size_t c) const { return revealed_[r * kSize + c] != 0u; }
  bool isFlagged(size_t r, size_t c) const { return flagged_[r * kSize + c] != 0u; }
  bool hasMine(size_t r, size_t c) const { return mines_[r * kSize + c] != 0u; }
  uint8_t adjCount(size_t r, size_t c) const { return adj_[r * kSize + c]; }
  bool isLost() const { return lost_; }
  bool isWon() const { return won_; }
  uint32_t revealedCount() const { return revealedCount_; }
  uint32_t moveCount() const { return moves_; }

 private:
  std::array<uint8_t, kCells> mines_{};
  std::array<uint8_t, kCells> adj_{};
  std::array<uint8_t, kCells> revealed_{};
  std::array<uint8_t, kCells> flagged_{};
  bool placed_ = false;
  bool lost_ = false;
  bool won_ = false;
  size_t curRow_ = 4;
  size_t curCol_ = 4;
  uint32_t seed_ = 1u;
  uint32_t revealedCount_ = 0;
  uint32_t moves_ = 0;

  void placeMines(size_t safeRow, size_t safeCol);
};

}  // namespace games
