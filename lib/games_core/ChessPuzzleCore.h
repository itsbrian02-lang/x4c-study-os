// Pure C++17 button-friendly Chess tactical puzzle engine (mate-in-1 / mate-in-2).
// Zero Arduino/display/SD dependencies, zero heap allocation, zero recursion.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace games {

class ChessPuzzleCore {
 public:
  static constexpr size_t kPuzzleCount = 6u;

  void loadPuzzle(size_t index);
  void nextPuzzle();
  void moveCursor(int dr, int dc);
  // Returns 0 = unselected/moved, 1 = wrong move, 2 = solved!
  uint8_t selectOrMove();

  size_t puzzleIndex() const { return idx_; }
  size_t puzzleCount() const { return kPuzzleCount; }
  char pieceAt(size_t row, size_t col) const { return board_[row * 8u + col]; }
  size_t cursorRow() const { return curRow_; }
  size_t cursorCol() const { return curCol_; }
  bool hasSelection() const { return hasSel_; }
  size_t selRow() const { return selRow_; }
  size_t selCol() const { return selCol_; }
  bool isSolved() const { return solved_; }
  bool lastWrong() const { return wrong_; }
  const char* title() const;
  const char* hint() const;

 private:
  std::array<char, 64> board_{};
  size_t idx_ = 0u;
  size_t curRow_ = 0u;
  size_t curCol_ = 0u;
  size_t selRow_ = 0u;
  size_t selCol_ = 0u;
  bool hasSel_ = false;
  bool solved_ = false;
  bool wrong_ = false;
};

}  // namespace games
