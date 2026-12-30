// Pure C++17 2048 engine (zero Arduino/display/storage dependencies).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace games {

enum class Dir2048 : uint8_t { Left, Right, Up, Down };

class Game2048Core {
 public:
  void newGame(uint32_t seed);
  bool move(Dir2048 dir, bool spawnTile = true);

  uint16_t tile(size_t row, size_t col) const { return board_[row * 4u + col]; }
  uint32_t score() const { return score_; }
  uint32_t bestScore() const { return bestScore_; }
  uint32_t moveCount() const { return moves_; }

  bool canMove() const;
  bool isGameOver() const { return !canMove(); }
  bool hasWon() const;

  void serialize(std::vector<uint8_t>& out) const;
  bool deserialize(const uint8_t* data, size_t len);

  void loadBoardForTest(const std::array<uint16_t, 16>& tiles, uint32_t scoreVal, uint32_t bestVal);

 private:
  std::array<uint16_t, 16> board_{};
  uint32_t score_ = 0;
  uint32_t bestScore_ = 0;
  uint32_t rngState_ = 0x9E3779B9u;
  uint32_t moves_ = 0;

  void spawnRandom();
};

}  // namespace games
