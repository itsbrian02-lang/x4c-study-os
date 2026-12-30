// Pure C++17 9x9 Sudoku engine (zero Arduino/display/storage dependencies).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace games {

class SudokuCore {
 public:
  void newGame(uint8_t difficulty, uint32_t seed);  // 0=Easy, 1=Medium
  void moveCursor(int dr, int dc);
  void setCursor(size_t row, size_t col);
  void cycleDigit();
  void setDigit(uint8_t digit);  // 0 clears cell (non-fixed only)

  uint8_t cell(size_t idx) const { return idx < 81u ? board_[idx] : 0u; }
  uint8_t cell(size_t row, size_t col) const { return cell(row * 9u + col); }
  bool isFixed(size_t idx) const { return idx < 81u && fixed_[idx] != 0u; }
  size_t cursorRow() const { return curRow_; }
  size_t cursorCol() const { return curCol_; }
  uint8_t difficulty() const { return difficulty_; }
  uint32_t moveCount() const { return moves_; }
  uint32_t givenCount() const;

  bool hasConflict(size_t idx) const;
  bool isSolved() const;

  void serialize(std::vector<uint8_t>& out) const;
  bool deserialize(const uint8_t* data, size_t len);

  void loadRawForTest(const uint8_t values[81]);

 private:
  std::array<uint8_t, 81> board_{};
  std::array<uint8_t, 81> fixed_{};
  size_t curRow_ = 0;
  size_t curCol_ = 0;
  uint8_t difficulty_ = 0;
  uint32_t moves_ = 0;
};

}  // namespace games
