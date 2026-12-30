// Zero-dependency Native Host UI Simulator for X4C Study OS v13.0 (800x480 e-ink).
//
// Snapshot mode (default): writes 3 BMP files into tools/sim/out/ (or --out):
//   01_home.bmp, 02_inkcards_front.bmp, 03_inkcards_back.bmp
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
#include "ReviewState.h"
#include "Session.h"
#include "SimDisplay.h"

namespace {

std::vector<uint8_t> readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void renderHome(sim::SimDisplay& d, int selected) {
  d.clear(true);
  d.drawStatusBar("X4C // OS v13.0", "BAT 92%  12:34");
  d.drawText(36, 54, "Home", 3, true);
  const char* items[6] = {"SHELF", "LIBRARY", "NEWS", "INKCARDS", "READ HUB", "SYSTEM"};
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
  d.drawFooterHints("Resume", "Select", "Up", "Down");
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

bool mustSave(const sim::SimDisplay& d, const std::filesystem::path& path) {
  if (!d.saveBmp(path.string())) {
    std::cerr << "ERROR: failed to write " << path << "\n";
    return false;
  }
  std::cout << "Wrote " << path.string() << "\n";
  return true;
}

int runInteractive(const std::filesystem::path& outDir, const std::string& deckPath) {
  enum class View { Home, Study };
  View view = View::Home;
  int homeSel = 3;  // Highlight INKCARDS by default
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
    }
    (void)disp.saveBmp(livePath.string());
  };

  std::cout << "Interactive mode writing " << livePath.string() << "\n"
            << "Keys: w/u=Up s=Down space/enter=Action f=Flag b=Back 1=Home 2=Study q=Quit\n";
  redraw();
  char ch = 0;
  while (std::cin.get(ch)) {
    if (ch == 'q' || ch == 'Q') break;
    if (ch == '\r') continue;
    if (ch == 'b' || ch == 'B' || ch == '1') {
      view = View::Home;
    } else if (ch == '2') {
      view = View::Study;
    } else if (view == View::Home) {
      if (ch == 'w' || ch == 'u') homeSel = (homeSel + 5) % 6;
      else if (ch == 's' || ch == 'd') homeSel = (homeSel + 1) % 6;
      else if ((ch == ' ' || ch == '\n') && homeSel == 3) view = View::Study;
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
  renderHome(disp, 3);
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

  return 0;
}
