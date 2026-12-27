// Host unit tests for lib/games_core (compiled with -Wall -Wextra -Werror
// -Wshadow -Wconversion -Wpedantic -fsanitize=address,undefined in CI).
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

#include "ChessPuzzleCore.h"
#include "Game2048Core.h"
#include "HighScoreStore.h"
#include "MinesweeperCore.h"
#include "SudokuCore.h"

namespace {

void testSudoku() {
  games::SudokuCore easy;
  easy.newGame(0, 12345u);
  assert(easy.givenCount() >= 38 && easy.givenCount() <= 45);
  assert(!easy.isSolved());

  // Given cell must be immutable.
  size_t givenIdx = 81;
  size_t emptyIdx = 81;
  for (size_t i = 0; i < 81; ++i) {
    if (easy.isFixed(i) && givenIdx == 81) givenIdx = i;
    if (!easy.isFixed(i) && emptyIdx == 81) emptyIdx = i;
  }
  assert(givenIdx < 81 && emptyIdx < 81);
  const uint8_t origVal = easy.cell(givenIdx);
  easy.setCursor(givenIdx / 9, givenIdx % 9);
  easy.cycleDigit();
  assert(easy.cell(givenIdx) == origVal);

  // Conflict detection: place a digit equal to another value in the same row.
  const size_t er = emptyIdx / 9;
  const size_t ec = emptyIdx % 9;
  uint8_t rowDigit = 0;
  for (size_t c = 0; c < 9; ++c) {
    if (easy.cell(er * 9 + c) != 0) {
      rowDigit = easy.cell(er * 9 + c);
      break;
    }
  }
  assert(rowDigit >= 1 && rowDigit <= 9);
  easy.setCursor(er, ec);
  easy.setDigit(rowDigit);
  assert(easy.hasConflict(emptyIdx));

  // Serialization round-trip + corruption check.
  std::vector<uint8_t> bytes;
  easy.serialize(bytes);
  games::SudokuCore loaded;
  assert(loaded.deserialize(bytes.data(), bytes.size()));
  assert(loaded.cell(emptyIdx) == rowDigit);
  assert(loaded.cursorRow() == er && loaded.cursorCol() == ec);

  bytes[bytes.size() / 2] ^= 0xFFu;
  assert(!loaded.deserialize(bytes.data(), bytes.size()));

  // Solved canonical board passes isSolved() with zero conflicts.
  games::SudokuCore solved;
  static const uint8_t kSolved[81] = {
      5, 3, 4, 6, 7, 8, 9, 1, 2, 6, 7, 2, 1, 9, 5, 3, 4, 8, 1, 9, 8, 3, 4, 2, 5, 6, 7,
      8, 5, 9, 7, 6, 1, 4, 2, 3, 4, 2, 6, 8, 5, 3, 7, 9, 1, 7, 1, 3, 9, 2, 4, 8, 5, 6,
      9, 6, 1, 5, 3, 7, 2, 8, 4, 2, 8, 7, 4, 1, 9, 6, 3, 5, 3, 4, 5, 2, 8, 6, 1, 7, 9};
  solved.loadRawForTest(kSolved);
  assert(solved.isSolved());

  // Medium difficulty has fewer clues than Easy.
  games::SudokuCore med;
  med.newGame(1, 12345u);
  assert(med.givenCount() < easy.givenCount());
}

void testGame2048() {
  games::Game2048Core g;

  // [2,2,2,2] -> [4,4,0,0] (no double-merge per move)
  std::array<uint16_t, 16> b1 = {2, 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  g.loadBoardForTest(b1, 0, 0);
  assert(g.move(games::Dir2048::Left, false));
  assert(g.tile(0, 0) == 4 && g.tile(0, 1) == 4 && g.tile(0, 2) == 0 && g.tile(0, 3) == 0);
  assert(g.score() == 8 && g.bestScore() == 8);

  // [2,2,4,0] -> [4,4,0,0] (merged 4 must NOT merge again with trailing 4)
  std::array<uint16_t, 16> b2 = {2, 2, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  g.loadBoardForTest(b2, 0, 0);
  assert(g.move(games::Dir2048::Left, false));
  assert(g.tile(0, 0) == 4 && g.tile(0, 1) == 4 && g.tile(0, 2) == 0 && g.tile(0, 3) == 0);

  // [2,0,2,2] -> [4,2,0,0]
  std::array<uint16_t, 16> b3 = {2, 0, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  g.loadBoardForTest(b3, 0, 0);
  assert(g.move(games::Dir2048::Left, false));
  assert(g.tile(0, 0) == 4 && g.tile(0, 1) == 2 && g.tile(0, 2) == 0 && g.tile(0, 3) == 0);

  // Right slide of [2,0,2,2] -> [0,0,2,4]
  g.loadBoardForTest(b3, 0, 0);
  assert(g.move(games::Dir2048::Right, false));
  assert(g.tile(0, 0) == 0 && g.tile(0, 1) == 0 && g.tile(0, 2) == 2 && g.tile(0, 3) == 4);

  // Deadlock board detects game over.
  std::array<uint16_t, 16> dead = {2, 4, 2, 4, 4, 2, 4, 2, 2, 4, 2, 4, 4, 2, 4, 2};
  g.loadBoardForTest(dead, 100, 200);
  assert(g.isGameOver());
  assert(!g.canMove());
  assert(!g.move(games::Dir2048::Left, true));

  // Save/load round-trip + CRC rejection.
  std::vector<uint8_t> bytes;
  g.serialize(bytes);
  games::Game2048Core loaded;
  assert(loaded.deserialize(bytes.data(), bytes.size()));
  assert(loaded.score() == 100 && loaded.bestScore() == 200 && loaded.tile(0, 1) == 4);
  bytes[bytes.size() - 1] ^= 0x01u;
  assert(!loaded.deserialize(bytes.data(), bytes.size()));
}

void testMinesweeper() {
  // First-click safety across 100 seeds: clicked cell + all 8 neighbors are mine-free.
  for (uint32_t seed = 1; seed <= 100; ++seed) {
    games::MinesweeperCore m;
    m.newGame(seed);
    const size_t cr = seed % 9;
    const size_t cc = (seed * 3) % 9;
    m.setCursor(cr, cc);
    assert(m.reveal());
    assert(!m.isLost());
    for (int dr = -1; dr <= 1; ++dr) {
      for (int dc = -1; dc <= 1; ++dc) {
        const int nr = static_cast<int>(cr) + dr;
        const int nc = static_cast<int>(cc) + dc;
        if (nr >= 0 && nr < 9 && nc >= 0 && nc < 9) {
          assert(!m.hasMine(static_cast<size_t>(nr), static_cast<size_t>(nc)));
        }
      }
    }
    assert(m.revealedCount() >= 1);
    assert(m.moveCount() == 1);
  }

  // Flag toggle blocks reveal.
  games::MinesweeperCore m;
  m.newGame(42u);
  m.setCursor(4, 4);
  m.toggleFlag();
  assert(m.isFlagged(4, 4));
  assert(!m.reveal());  // flagged cell cannot be revealed
  assert(!m.isLost());
  m.toggleFlag();
  assert(!m.isFlagged(4, 4));
  assert(m.reveal());
  assert(m.revealedCount() > 0 && !m.isLost());
  assert(m.moveCount() == 3);
}

void testChessAndHighScores() {
  games::ChessPuzzleCore cp;
  cp.loadPuzzle(0u);
  assert(cp.pieceAt(7u, 3u) == 'R');
  assert(cp.selectOrMove() == 0u);  // pick Rd1
  assert(cp.hasSelection());
  cp.moveCursor(-7, 0);             // move cursor to d8
  assert(cp.selectOrMove() == 2u);  // solved!
  assert(cp.isSolved());

  cp.nextPuzzle();
  assert(cp.puzzleIndex() == 1u && !cp.isSolved());

  games::HighScoreData hs;
  hs.sudokuSolved = 5u;
  hs.best2048 = 4096u;
  hs.minesWon = 3u;
  hs.chessSolved = 6u;
  hs.maxInkStreak = 12u;
  hs.themeId = 0u;  // 0=Paper Classic, 1=Night Ink (Retro Terminal removed in v10.5)
  hs.sleepMask = 0x0A3Du;  // slot 9 disabled, slot 10 enabled, slot 11 disabled, slot 12 enabled (12-bit mask)
  hs.pinnedSleep = 11u;    // valid slot 12 index
  for (uint8_t mode = 0u; mode <= 3u; ++mode) {
    hs.sleepPolarityMode = mode;
    std::vector<uint8_t> mb;
    hs.serialize(mb);
    games::HighScoreData mbBack;
    assert(mbBack.deserialize(mb.data(), mb.size()));
    assert(mbBack.sleepPolarityMode == mode);
    assert(mbBack.sleepMask == 0x0A3Du);
    assert(mbBack.pinnedSleep == 11u);
  }
  // Legacy 8-slot .sav (byte[27] bits 5..6 == 00, byte[24] bits 3..4 == 00) auto-enables slots 9..12.
  {
    std::vector<uint8_t> leg(games::HighScoreData::kTotalSize, 0u);
    leg[0] = 'G'; leg[1] = 'H'; leg[2] = 'S'; leg[3] = 'C';
    leg[24] = 1u; leg[25] = 0xFFu; leg[26] = 0xFFu; leg[27] = 0u;
    games::appendU32Le(&leg[games::HighScoreData::kPayloadSize],
                       games::crc32Bytes(leg.data(), games::HighScoreData::kPayloadSize));
    games::HighScoreData legBack;
    assert(legBack.deserialize(leg.data(), leg.size()));
    assert(legBack.sleepMask == 0x0FFFu);
  }
  // Out-of-range sleepPolarityMode (> 3) clamps cleanly to 0 (AUTO).
  hs.sleepPolarityMode = 9u;
  hs.sleepMask = 0x033Du;
  hs.pinnedSleep = 0xFFu;
  std::vector<uint8_t> clampBuf;
  hs.serialize(clampBuf);
  games::HighScoreData clampBack;
  assert(clampBack.deserialize(clampBuf.data(), clampBuf.size()));
  assert(clampBack.sleepPolarityMode == 0u);

  // Round-trip refreshCadenceIdx (0..3 -> 10/20/30/OFF) and deckShuffle in byte [27].
  for (uint8_t c = 0u; c <= 3u; ++c) {
    hs.sleepPolarityMode = c;
    hs.refreshCadenceIdx = static_cast<uint8_t>(3u - c);
    hs.deckShuffle = (c & 1u) != 0u;
    std::vector<uint8_t> cb;
    hs.serialize(cb);
    games::HighScoreData cBack;
    assert(cBack.deserialize(cb.data(), cb.size()));
    assert(cBack.sleepPolarityMode == c);
    assert(cBack.refreshCadenceIdx == static_cast<uint8_t>(3u - c));
    assert(cBack.deckShuffle == ((c & 1u) != 0u));
  }
  assert(games::HighScoreData::cadenceTurns(0u) == 10u && games::HighScoreData::cadenceTurns(1u) == 20u &&
         games::HighScoreData::cadenceTurns(2u) == 30u && games::HighScoreData::cadenceTurns(3u) == 0u);

  hs.sleepPolarityMode = 2u;
  hs.refreshCadenceIdx = 1u;
  hs.deckShuffle = false;
  hs.sleepMask = 0x0A3Du;
  std::vector<uint8_t> buf;
  hs.serialize(buf);
  games::HighScoreData back;
  assert(back.deserialize(buf.data(), buf.size()));
  assert(back.best2048 == 4096u && back.chessSolved == 6u && back.themeId == 0u && back.sleepMask == 0x0A3Du &&
         back.sleepPolarityMode == 2u);
  buf[10] ^= 0x55u;
  assert(!back.deserialize(buf.data(), buf.size()));

  // v9.9 adversarial fault-recovery drill: single-byte flips, truncations, oversize, and out-of-bounds payloads.
  std::vector<uint8_t> good;
  hs.serialize(good);
  const size_t flipOffsets[5] = {0u, 4u, 24u, 27u, games::HighScoreData::kTotalSize - 1u};
  for (size_t off : flipOffsets) {
    std::vector<uint8_t> bad = good;
    bad[off] ^= 0x01u;
    games::HighScoreData fresh;
    assert(!fresh.deserialize(bad.data(), bad.size()));
    assert(fresh.sleepMask == 0x0FFFu && fresh.refreshCadenceIdx == 0u && fresh.pinnedSleep == 0xFFu &&
           fresh.themeId == 1u && fresh.sleepPolarityMode == 0u);
  }
  const size_t badSizes[4] = {0u, 4u, 28u, games::HighScoreData::kTotalSize - 1u};
  for (size_t sz : badSizes) {
    games::HighScoreData fresh;
    assert(!fresh.deserialize(sz == 0u ? nullptr : good.data(), sz));
    assert(fresh.sleepMask == 0x0FFFu && fresh.refreshCadenceIdx == 0u && fresh.pinnedSleep == 0xFFu);
  }
  std::vector<uint8_t> over = good;
  over.push_back(0xAAu);
  games::HighScoreData freshOver;
  assert(!freshOver.deserialize(over.data(), over.size()));
  assert(freshOver.sleepMask == 0x0FFFu && freshOver.pinnedSleep == 0xFFu);

  // Valid CRC with invalid pinnedSleep (>11 and != 0xFF), zero sleepMask, and legacy/out-of-range themeId (>= 2).
  {
    std::vector<uint8_t> adv = good;
    adv[24] = static_cast<uint8_t>((adv[24] & 0x07u) | (0x03u << 3));  // top bits inverted => slots 11 & 12 disabled
    adv[25] = 0x00u;
    adv[26] = 12u;
    adv[27] = static_cast<uint8_t>(adv[27] | (0x03u << 5));  // hi bits inverted => slots 9 & 10 disabled -> mask=0
    games::appendU32Le(&adv[games::HighScoreData::kPayloadSize],
                       games::crc32Bytes(adv.data(), games::HighScoreData::kPayloadSize));
    games::HighScoreData advBack;
    assert(advBack.deserialize(adv.data(), adv.size()));
    assert(advBack.sleepMask == 0x0FFFu && advBack.pinnedSleep == 0xFFu);

    // Legacy Retro Terminal (2) and out-of-range themeId (3) both clamp safely to Paper Classic (0).
    for (uint8_t legacyTheme : {uint8_t{2u}, uint8_t{3u}}) {
      adv[24] = static_cast<uint8_t>(legacyTheme | (0x03u << 3));
      games::appendU32Le(&adv[games::HighScoreData::kPayloadSize],
                         games::crc32Bytes(adv.data(), games::HighScoreData::kPayloadSize));
      games::HighScoreData clampedTheme;
      assert(clampedTheme.deserialize(adv.data(), adv.size()));
      assert(clampedTheme.themeId == 0u && clampedTheme.sleepMask == 0x0FFFu && clampedTheme.pinnedSleep == 0xFFu);
    }
  }
}

}  // namespace

int main() {
  testSudoku();
  testGame2048();
  testMinesweeper();
  testChessAndHighScores();
  std::cout << "ALL GAMES CORE HOST TESTS PASSED\n";
  return 0;
}
