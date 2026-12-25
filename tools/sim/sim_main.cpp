// Zero-dependency Native Host UI Simulator for X4C Study OS (800x480 e-ink).
//
// Snapshot mode (default): writes 6 BMP files into tools/sim/out/ (or --out):
//   01_home.bmp, 02_inkcards_front.bmp, 03_inkcards_back.bmp,
//   04_sudoku.bmp, 05_2048.bmp, 06_minesweeper.bmp
//
// Interactive mode (--interactive): reads keyboard actions from stdin and
// rewrites <out>/live.bmp after every step.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "ByteStream.h"
#include "DeckReader.h"
#include "Game2048Core.h"
#include "MinesweeperCore.h"
#include "ReviewState.h"
#include "Session.h"
#include "SimDisplay.h"
#include "SudokuCore.h"

namespace {

std::vector<uint8_t> readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void renderHome(sim::SimDisplay& d, int selected) {
  d.clear(true);
  d.drawStatusBar("X4C Study OS  |  CrossPoint", "BAT 92%  12:34");
  d.drawText(36, 54, "Home", 3, true);
  const char* items[6] = {"Library", "File Browser", "File Transfer", "Settings", "InkCards", "Games"};
  int y = 108;
  for (int i = 0; i < 6; ++i) {
    if (i == selected) {
      d.fillRect(32, y - 6, sim::SimDisplay::kWidth - 64, 42, true);
      d.drawText(52, y + 6, std::string("> ") + items[i], 2, false);
    } else {
      d.drawRect(32, y - 6, sim::SimDisplay::kWidth - 64, 42, 1, true);
      d.drawText(52, y + 6, std::string("  ") + items[i], 2, true);
    }
    y += 50;
  }
  d.drawFooterHints("Back", "Open", "Up", "Down");
}

void renderStudyCard(sim::SimDisplay& d, const inkcards::DeckCard& card, bool showBack, bool flagged, bool hasUndo,
                     uint32_t remaining, uint32_t done) {
  d.clear(true);
  const std::string right = std::string(flagged ? "[*] " : "") + (hasUndo ? "Undo:SideBack" : "Star:SideNext");
  d.drawStatusBar("Left:" + std::to_string(remaining) + "  Done:" + std::to_string(done) + "  [NEW]", right);

  int y = d.drawWrappedText(40, 62, sim::SimDisplay::kWidth - 80, card.front, 3, 3, true);
  if (showBack) {
    y += 8;
    d.fillRect(40, y, sim::SimDisplay::kWidth - 80, 3, true);
    y += 22;
    d.drawWrappedText(40, y, sim::SimDisplay::kWidth - 80, card.back, 3, 2, true);
    y += 52;
    if (!card.notes.empty()) {
      d.drawText(40, y, "Notes: " + card.notes, 2, true);
      y += 30;
    }
    d.drawText(40, 390, "Side Next: Flag/Unflag   |   Side Back: Undo last grade", 2, true);
    d.drawFooterHints("Again", "Hard", "Good", "Easy");
  } else {
    d.drawText(40, 390, "Side Next: Flag/Unflag   |   Hint available", 2, true);
    d.drawFooterHints("Hint", "Show", "Show", "Show");
  }
}

void renderSudoku(sim::SimDisplay& d, const games::SudokuCore& s) {
  d.clear(true);
  const std::string title = s.isSolved() ? "Sudoku - SOLVED!" : (s.difficulty() == 0u ? "Sudoku (Easy)" : "Sudoku (Medium)");
  d.drawStatusBar(title, "Moves: " + std::to_string(s.moveCount()));
  const int cellPx = 40;
  const int boardPx = cellPx * 9;
  const int bx = (sim::SimDisplay::kWidth - boardPx) / 2;
  const int by = 54;
  d.drawRect(bx, by, boardPx, boardPx, 3, true);
  for (size_t i = 1; i < 9; ++i) {
    const int t = (i % 3 == 0) ? 3 : 1;
    d.fillRect(bx, by + static_cast<int>(i) * cellPx, boardPx, t, true);
    d.fillRect(bx + static_cast<int>(i) * cellPx, by, t, boardPx, true);
  }
  for (size_t r = 0; r < 9; ++r) {
    for (size_t c = 0; c < 9; ++c) {
      const size_t idx = r * 9 + c;
      const int cx = bx + static_cast<int>(c) * cellPx;
      const int cy = by + static_cast<int>(r) * cellPx;
      const bool cur = (r == s.cursorRow() && c == s.cursorCol());
      if (cur) d.fillRect(cx + 3, cy + 3, cellPx - 6, cellPx - 6, true);
      const uint8_t v = s.cell(idx);
      if (v != 0u) {
        std::string txt = std::to_string(v);
        if (s.hasConflict(idx)) txt += "!";
        d.drawTextCentered(cx + cellPx / 2, cy + 13, txt, 2, !cur);
      } else if (s.isFixed(idx)) {
        d.drawTextCentered(cx + cellPx / 2, cy + 13, ".", 2, !cur);
      }
    }
  }
  d.drawFooterHints("Right", "Down", "Num+", "Clear");
}

void render2048(sim::SimDisplay& d, const games::Game2048Core& g) {
  d.clear(true);
  std::string status = "Score: " + std::to_string(g.score()) + "  Best: " + std::to_string(g.bestScore());
  if (g.isGameOver()) status += "  [OVER]";
  d.drawStatusBar("2048", status);
  const int cellPx = 88;
  const int boardPx = cellPx * 4;
  const int bx = (sim::SimDisplay::kWidth - boardPx) / 2;
  const int by = 58;
  d.drawRect(bx - 4, by - 4, boardPx + 8, boardPx + 8, 3, true);
  for (size_t r = 0; r < 4; ++r) {
    for (size_t c = 0; c < 4; ++c) {
      const int cx = bx + static_cast<int>(c) * cellPx;
      const int cy = by + static_cast<int>(r) * cellPx;
      const uint16_t v = g.tile(r, c);
      const bool dark = v >= 64u;
      if (dark) {
        d.fillRect(cx + 4, cy + 4, cellPx - 8, cellPx - 8, true);
      } else {
        d.drawRect(cx + 4, cy + 4, cellPx - 8, cellPx - 8, v > 0u ? 3 : 1, true);
      }
      if (v != 0u) {
        const int sc = v >= 1024u ? 2 : 3;
        const int ty = cy + (cellPx - 7 * sc) / 2;
        d.drawTextCentered(cx + cellPx / 2, ty, std::to_string(v), sc, !dark);
      }
    }
  }
  d.drawFooterHints("Left", "Up", "Down", "Right");
}

void renderMinesweeper(sim::SimDisplay& d, const games::MinesweeperCore& m) {
  d.clear(true);
  std::string hdr = "Minesweeper";
  if (m.isLost()) hdr += "  [BOOM]";
  else if (m.isWon()) hdr += "  [CLEARED]";
  d.drawStatusBar(hdr, "Revealed: " + std::to_string(m.revealedCount()) + "  Moves: " + std::to_string(m.moveCount()));
  const int cellPx = 40;
  const int boardPx = cellPx * 9;
  const int bx = (sim::SimDisplay::kWidth - boardPx) / 2;
  const int by = 54;
  d.drawRect(bx, by, boardPx, boardPx, 3, true);
  for (size_t r = 0; r < 9; ++r) {
    for (size_t c = 0; c < 9; ++c) {
      const int cx = bx + static_cast<int>(c) * cellPx;
      const int cy = by + static_cast<int>(r) * cellPx;
      const bool cur = (r == m.cursorRow() && c == m.cursorCol());
      const bool rev = m.isRevealed(r, c);
      if (!rev && !cur) {
        d.fillRect(cx + 3, cy + 3, cellPx - 6, cellPx - 6, false);
        d.drawRect(cx + 1, cy + 1, cellPx - 2, cellPx - 2, 1, true);
      } else if (cur) {
        d.fillRect(cx + 2, cy + 2, cellPx - 4, cellPx - 4, true);
      } else {
        d.drawRect(cx, cy, cellPx, cellPx, 1, true);
      }
      std::string glyph;
      if (rev) {
        if (m.hasMine(r, c)) glyph = "*";
        else if (m.adjCount(r, c) > 0u) glyph = std::to_string(m.adjCount(r, c));
      } else if (m.isLost() && m.hasMine(r, c)) {
        glyph = "X";
      } else if (m.isFlagged(r, c)) {
        glyph = "F";
      } else {
        glyph = ".";
      }
      if (!glyph.empty()) d.drawTextCentered(cx + cellPx / 2, cy + 13, glyph, 2, !cur);
    }
  }
  d.drawFooterHints("Right", "Down", "Open", "Flag");
}

bool mustSave(const sim::SimDisplay& d, const std::filesystem::path& path) {
  if (!d.saveBmp(path.string())) {
    std::cerr << "ERROR: failed to write " << path << "\n";
    return false;
  }
  std::cout << "Wrote " << path.string() << "\n";
  return true;
}

int runInteractive(const std::filesystem::path& outDir, const std::string& deckPath) {
  enum class View { Home, Study, Sudoku, Game2048, Mines };
  View view = View::Home;
  int homeSel = 4;  // Highlight InkCards by default
  bool showBack = false;

  auto deckBytes = readFile(deckPath);
  inkcards::MemoryReader drMem(deckBytes);
  inkcards::DeckReader deck(drMem);
  inkcards::ReviewStore store;
  inkcards::SessionConfig cfg;
  inkcards::Session sess(deck, store, cfg);
  inkcards::DeckCard card;
  const bool hasDeck = !deckBytes.empty() && deck.open() && sess.build(100) && sess.hasCurrent();
  if (hasDeck) (void)deck.readCard(sess.currentIndex(), card);

  games::SudokuCore sudoku;
  sudoku.newGame(0, 12345u);
  games::Game2048Core g2048;
  g2048.newGame(42u);
  games::MinesweeperCore mines;
  mines.newGame(42u);

  sim::SimDisplay disp;
  const std::filesystem::path livePath = outDir / "live.bmp";
  auto redraw = [&]() {
    switch (view) {
      case View::Home: renderHome(disp, homeSel); break;
      case View::Study:
        if (hasDeck) {
          const auto st = sess.stats();
          renderStudyCard(disp, card, showBack, store.isFlagged(sess.currentCardId()), false, st.remaining,
                          st.reviewedToday);
        } else {
          renderHome(disp, homeSel);
        }
        break;
      case View::Sudoku: renderSudoku(disp, sudoku); break;
      case View::Game2048: render2048(disp, g2048); break;
      case View::Mines: renderMinesweeper(disp, mines); break;
    }
    (void)disp.saveBmp(livePath.string());
  };

  std::cout << "Interactive mode writing " << livePath.string() << "\n"
            << "Keys: w/u=Up s=Down a/l=Left d/r=Right space/enter=Action f=Flag b=Back 1-5=View q=Quit\n";
  redraw();
  char ch = 0;
  while (std::cin.get(ch)) {
    if (ch == 'q' || ch == 'Q') break;
    if (ch == '\r') continue;
    if (ch == 'b' || ch == 'B') {
      view = View::Home;
    } else if (ch == '1') {
      view = View::Home;
    } else if (ch == '2') {
      view = View::Study;
    } else if (ch == '3') {
      view = View::Sudoku;
    } else if (ch == '4') {
      view = View::Game2048;
    } else if (ch == '5') {
      view = View::Mines;
    } else if (view == View::Home) {
      if (ch == 'w' || ch == 'u') homeSel = (homeSel + 5) % 6;
      else if (ch == 's' || ch == 'd') homeSel = (homeSel + 1) % 6;
      else if (ch == ' ' || ch == '\n') {
        if (homeSel == 4) view = View::Study;
        else if (homeSel == 5) view = View::Sudoku;
      }
    } else if (view == View::Study && hasDeck) {
      if (ch == 'f' || ch == 'F') {
        const uint32_t cid = sess.currentCardId();
        store.setFlagged(cid, !store.isFlagged(cid));
      } else if (ch == ' ' || ch == '\n') {
        if (!showBack) {
          showBack = true;
        } else {
          sess.grade(inkcards::GRADE_GOOD, 100);
          showBack = false;
          if (!sess.hasCurrent()) (void)sess.build(101);
          if (sess.hasCurrent()) (void)deck.readCard(sess.currentIndex(), card);
        }
      }
    } else if (view == View::Sudoku) {
      if (ch == 'w' || ch == 'u') sudoku.moveCursor(-1, 0);
      else if (ch == 's') sudoku.moveCursor(1, 0);
      else if (ch == 'a' || ch == 'l') sudoku.moveCursor(0, -1);
      else if (ch == 'd' || ch == 'r') sudoku.moveCursor(0, 1);
      else if (ch == ' ' || ch == '\n' || ch == 'f') sudoku.cycleDigit();
    } else if (view == View::Game2048) {
      if (ch == 'w' || ch == 'u') g2048.move(games::Dir2048::Up, true);
      else if (ch == 's') g2048.move(games::Dir2048::Down, true);
      else if (ch == 'a' || ch == 'l') g2048.move(games::Dir2048::Left, true);
      else if (ch == 'd' || ch == 'r') g2048.move(games::Dir2048::Right, true);
    } else if (view == View::Mines) {
      if (ch == 'w' || ch == 'u') mines.moveCursor(-1, 0);
      else if (ch == 's') mines.moveCursor(1, 0);
      else if (ch == 'a' || ch == 'l') mines.moveCursor(0, -1);
      else if (ch == 'd' || ch == 'r') mines.moveCursor(0, 1);
      else if (ch == 'f' || ch == 'F') mines.toggleFlag();
      else if (ch == ' ' || ch == '\n') (void)mines.reveal();
    }
    redraw();
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::string deckPath = "decks/trivia.deck";
  std::filesystem::path outDir = "tools/sim/out";
  bool interactive = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--interactive") {
      interactive = true;
    } else if (arg == "--deck" && i + 1 < argc) {
      deckPath = argv[++i];
    } else if (arg == "--out" && i + 1 < argc) {
      outDir = argv[++i];
    }
  }

  std::filesystem::create_directories(outDir);
  if (interactive) return runInteractive(outDir, deckPath);

  sim::SimDisplay disp;

  // 01: Home screen
  renderHome(disp, 4);
  if (!mustSave(disp, outDir / "01_home.bmp")) return 1;

  // 02 & 03: InkCards front & back from real decks/trivia.deck
  auto deckBytes = readFile(deckPath);
  if (deckBytes.empty()) {
    std::cerr << "ERROR: cannot read deck: " << deckPath << "\n";
    return 1;
  }
  inkcards::MemoryReader mr(deckBytes);
  inkcards::DeckReader deck(mr);
  if (!deck.open() || deck.cardCount() < 2u) {
    std::cerr << "ERROR: invalid deck: " << deckPath << "\n";
    return 1;
  }
  inkcards::DeckCard c1;
  inkcards::DeckCard c2;
  if (!deck.readCard(0, c1) || !deck.readCard(1, c2)) {
    std::cerr << "ERROR: failed to decode cards from " << deckPath << "\n";
    return 1;
  }
  renderStudyCard(disp, c1, false, true, false, 5, 0);
  if (!mustSave(disp, outDir / "02_inkcards_front.bmp")) return 1;
  renderStudyCard(disp, c2, true, true, true, 4, 1);
  if (!mustSave(disp, outDir / "03_inkcards_back.bmp")) return 1;

  // 04: Sudoku
  games::SudokuCore sudoku;
  sudoku.newGame(0, 12345u);
  sudoku.setCursor(2, 4);
  renderSudoku(disp, sudoku);
  if (!mustSave(disp, outDir / "04_sudoku.bmp")) return 1;

  // 05: 2048
  games::Game2048Core g2048;
  std::array<uint16_t, 16> sampleBoard = {2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2, 4, 0, 2, 0, 8};
  g2048.loadBoardForTest(sampleBoard, 1420, 2840);
  render2048(disp, g2048);
  if (!mustSave(disp, outDir / "05_2048.bmp")) return 1;

  // 06: Minesweeper (after one guaranteed-safe reveal + one flag)
  games::MinesweeperCore mines;
  mines.newGame(42u);
  mines.setCursor(4, 4);
  (void)mines.reveal();
  mines.setCursor(0, 0);
  mines.toggleFlag();
  mines.setCursor(4, 3);
  renderMinesweeper(disp, mines);
  if (!mustSave(disp, outDir / "06_minesweeper.bmp")) return 1;

  return 0;
}
