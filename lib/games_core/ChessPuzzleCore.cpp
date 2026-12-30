#include "ChessPuzzleCore.h"

namespace games {

namespace {

struct PuzzleDef {
  const char* title;
  const char* hint;
  const char* board64;  // row 0 = rank 8, row 7 = rank 1
  uint8_t fromR;
  uint8_t fromC;
  uint8_t toR;
  uint8_t toC;
};

// Classic compact legal mate-in-1 puzzles (uppercase = White to move).
constexpr PuzzleDef kPuzzles[ChessPuzzleCore::kPuzzleCount] = {
    {
        "Mate in 1: Back Rank",
        "White Rook slides to d8",
        "......k."
        ".....ppp"
        "........"
        "........"
        "........"
        "........"
        ".....PPP"
        "...R..K.",
        7u, 3u, 0u, 3u,
    },
    {
        "Mate in 1: Queen Kiss",
        "Queen mates on g7 with Kg6",
        "......k."
        "........"
        "....Q.K."
        "........"
        "........"
        "........"
        "........"
        "........",
        2u, 4u, 1u, 6u,
    },
    {
        "Mate in 1: Smothered",
        "White Knight jumps to f7",
        "......rk"
        "......pp"
        "........"
        "....N..."
        "........"
        "........"
        ".....PPP"
        "......K.",
        3u, 4u, 1u, 5u,
    },
    {
        "Mate in 1: Scholar's",
        "Queen takes f7 defended by Bc4",
        "r.bqkb.r"
        "pppp.ppp"
        "..n..n.."
        "....p..Q"
        "..B.P..."
        "........"
        "PPPP.PPP"
        "RNB.K.NR",
        3u, 7u, 1u, 5u,
    },
    {
        "Mate in 1: Ladder",
        "Rook finishes on g8",
        "...k...."
        "R......."
        "........"
        "........"
        "........"
        "........"
        "......R."
        "......K.",
        6u, 6u, 0u, 6u,
    },
    {
        "Mate in 1: Arabian",
        "Rook mates on h7 with Nf6",
        ".......k"
        "........"
        ".....N.."
        "........"
        "........"
        "........"
        "........"
        "K......R",
        7u, 7u, 1u, 7u,
    },
};

}  // namespace

void ChessPuzzleCore::loadPuzzle(size_t index) {
  idx_ = index % kPuzzleCount;
  const char* src = kPuzzles[idx_].board64;
  for (size_t i = 0; i < 64u; ++i) board_[i] = src[i];
  curRow_ = kPuzzles[idx_].fromR;
  curCol_ = kPuzzles[idx_].fromC;
  hasSel_ = false;
  selRow_ = 0u;
  selCol_ = 0u;
  solved_ = false;
  wrong_ = false;
}

void ChessPuzzleCore::nextPuzzle() { loadPuzzle((idx_ + 1u) % kPuzzleCount); }

void ChessPuzzleCore::moveCursor(int dr, int dc) {
  int r = (static_cast<int>(curRow_) + dr) % 8;
  int c = (static_cast<int>(curCol_) + dc) % 8;
  if (r < 0) r += 8;
  if (c < 0) c += 8;
  curRow_ = static_cast<size_t>(r);
  curCol_ = static_cast<size_t>(c);
}

uint8_t ChessPuzzleCore::selectOrMove() {
  if (solved_) return 2u;
  wrong_ = false;
  if (!hasSel_) {
    const char p = board_[curRow_ * 8u + curCol_];
    if (p >= 'A' && p <= 'Z') {
      selRow_ = curRow_;
      selCol_ = curCol_;
      hasSel_ = true;
    }
    return 0u;
  }
  if (selRow_ == curRow_ && selCol_ == curCol_) {
    hasSel_ = false;
    return 0u;
  }
  const PuzzleDef& def = kPuzzles[idx_];
  const bool match = (selRow_ == def.fromR && selCol_ == def.fromC && curRow_ == def.toR && curCol_ == def.toC);
  hasSel_ = false;
  if (match) {
    board_[curRow_ * 8u + curCol_] = board_[selRow_ * 8u + selCol_];
    board_[selRow_ * 8u + selCol_] = '.';
    solved_ = true;
    return 2u;
  }
  wrong_ = true;
  return 1u;
}

const char* ChessPuzzleCore::title() const { return kPuzzles[idx_].title; }
const char* ChessPuzzleCore::hint() const { return kPuzzles[idx_].hint; }

}  // namespace games
