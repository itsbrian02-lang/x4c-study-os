// Zero-dependency Native Host UI Simulator for X4C Study OS v2.0.0 (480x800 portrait e-ink).
//
// Snapshot mode (default): writes 4 BMP files into tools/sim/out/ (or --out):
//   01_home.bmp, 02_inkcards_front.bmp, 03_inkcards_back.bmp, 04_stats_cards.bmp
//
// Interactive mode (--interactive): reads keyboard actions from stdin and
// rewrites <out>/live.bmp after every step.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "ByteStream.h"
#include "DeckReader.h"
#include "ReadingStats.h"
#include "ReviewState.h"
#include "Session.h"
#include "SimDisplay.h"
#include "Sm2.h"
#include "StudyLog.h"

namespace {

constexpr int kPad = 20;
constexpr int kInnerW = sim::SimDisplay::kWidth - 2 * kPad;

std::vector<uint8_t> readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void drawPill(sim::SimDisplay& d, int x, int y, const std::string& label, int scale) {
  const int tw = d.textWidth(label, scale);
  const int h = 7 * scale + 6;
  const int w = tw + 12;
  d.fillRect(x, y, w, h, true);
  d.drawText(x + 6, y + 3, label, scale, false);
}

void drawSegmentedBar(sim::SimDisplay& d, int x, int y, int w, int h, uint32_t value, uint32_t total, int segs) {
  if (segs <= 0 || w <= 0 || h <= 0) return;
  const uint32_t clamped = (total > 0u && value > total) ? total : value;
  const int filled = (total > 0u) ? static_cast<int>((static_cast<uint64_t>(clamped) * static_cast<uint64_t>(segs)) / total)
                                  : 0;
  const int gap = 3;
  const int segW = std::max(3, (w - gap * (segs - 1)) / segs);
  for (int i = 0; i < segs; ++i) {
    const int sx = x + i * (segW + gap);
    if (i < filled) {
      d.fillRect(sx, y, segW, h, true);
    } else {
      d.drawRect(sx, y, segW, h, 1, true);
    }
  }
}

void renderHome(sim::SimDisplay& d, int selected) {
  d.clear(true);
  d.drawStatusBar("X4C // v2.0.0", "92% 12:34");

  // Hero card (book cover + title/author/progress + circular goal ring).
  const int heroY = 52;
  const int heroH = 220;
  d.drawRect(kPad, heroY, kInnerW, heroH, 2, true);

  // Left: book cover frame with spine crease.
  const int covX = kPad + 14;
  const int covY = heroY + 14;
  const int covW = 128;
  const int covH = heroH - 28;
  d.drawRect(covX, covY, covW, covH, 2, true);
  d.fillRect(covX + 12, covY, 2, covH, true);
  d.drawTextCentered(covX + covW / 2 + 4, covY + 58, "DUNE", 2, true);
  d.drawLine(covX + 26, covY + 86, covX + covW - 14, covY + 86, true);
  d.drawTextCentered(covX + covW / 2 + 4, covY + 102, "HERBERT", 1, true);

  // Right: telemetry + goal ring.
  const int tx = covX + covW + 18;
  d.drawText(tx, heroY + 18, "NOW READING", 1, true);
  d.drawText(tx, heroY + 38, "DUNE", 3, true);
  d.drawText(tx, heroY + 70, "Frank Herbert", 1, true);
  d.drawText(tx, heroY + 94, "68%  |  4h 12m", 1, true);
  drawSegmentedBar(d, tx, heroY + 114, 150, 12, 68u, 100u, 10);
  d.drawText(tx, heroY + 140, "STREAK: 14D", 2, true);

  // Daily goal ring in lower-right space.
  const int ringCx = kPad + kInnerW - 58;
  const int ringCy = heroY + 158;
  d.drawCircle(ringCx, ringCy, 36, 4, true);
  d.drawTextCentered(ringCx, ringCy - 10, "45/60", 1, true);
  d.drawTextCentered(ringCx, ringCy + 4, "MIN", 1, true);

  // 5 Top-level Home rows (01..05).
  const char* items[5] = {"01  BOOKS", "02  NEWS", "03  STUDY", "04  STATS", "05  SYSTEM"};
  const char* badges[5] = {"", "READY", "12 DUE", "", ""};
  int y = heroY + heroH + 28;
  const int rowH = 62;
  for (int i = 0; i < 5; ++i) {
    if (i == selected) {
      d.fillRect(kPad, y, kInnerW, rowH, true);
      d.drawText(kPad + 18, y + 23, items[i], 2, false);
      if (badges[i][0] != '\0') {
        const int bw = d.textWidth(badges[i], 1) + 12;
        d.fillRect(kPad + kInnerW - bw - 14, y + 21, bw, 20, false);
        d.drawText(kPad + kInnerW - bw - 8, y + 27, badges[i], 1, true);
      }
    } else {
      d.drawRect(kPad, y, kInnerW, rowH, 1, true);
      d.drawText(kPad + 18, y + 23, items[i], 2, true);
      if (badges[i][0] != '\0') {
        const int bw = d.textWidth(badges[i], 1) + 12;
        drawPill(d, kPad + kInnerW - bw - 14, y + 22, badges[i], 1);
      }
    }
    y += rowH + 12;
  }

  d.drawText(kPad, y + 14, "ALL-TIME: 1,248p  |  42h 15m  |  7 BOOKS", 1, true);
  d.drawFooterHints("Resume", "Open", "Up", "Down");
}

void renderStudyCard(sim::SimDisplay& d, const inkcards::DeckCard& card, bool showBack, bool flagged, bool leech,
                     uint32_t remaining, uint32_t done) {
  d.clear(true);
  const std::string right = "LEFT " + std::to_string(remaining) + "  DONE " + std::to_string(done);
  d.drawStatusBar("STUDY // CARD", right);

  int y = 52;
  const int cardH = showBack ? 260 : 440;
  d.drawRect(kPad, y, kInnerW, cardH, 2, true);

  int py = y + 18;
  if (flagged || leech) {
    int bx = kPad + 16;
    if (flagged) {
      drawPill(d, bx, py, "FLAGGED", 1);
      bx += d.textWidth("FLAGGED", 1) + 20;
    }
    if (leech) {
      drawPill(d, bx, py, "LEECH", 1);
    }
    py += 26;
  }

  d.drawWrappedText(kPad + 16, py, kInnerW - 32, card.front, 2, showBack ? 6 : 12, true);

  if (showBack) {
    y += cardH + 20;
    const int ansH = 340;
    d.drawRect(kPad, y, kInnerW, ansH, 2, true);
    drawPill(d, kPad + 16, y + 16, "ANSWER", 1);
    int ay = y + 48;
    ay = d.drawWrappedText(kPad + 16, ay, kInnerW - 32, card.back, 2, 6, true);
    if (!card.notes.empty()) {
      d.drawWrappedText(kPad + 16, ay + 12, kInnerW - 32, "Notes: " + card.notes, 1, 5, true);
    }

    // Real SM-2 v1.5 interval previews for footer buttons.
    inkcards::CardSchedule base;
    base.reps = 1u;
    base.intervalDays = 2u;
    uint16_t iv[4] = {};
    inkcards::sm2PreviewIntervals(base, iv);
    const std::string g0 = "Ag " + inkcards::formatIntervalCompact(iv[0]);
    const std::string g1 = "Hd " + inkcards::formatIntervalCompact(iv[1]);
    const std::string g2 = "Gd " + inkcards::formatIntervalCompact(iv[2]);
    const std::string g3 = "Es " + inkcards::formatIntervalCompact(iv[3]);
    d.drawFooterHints(g0.c_str(), g1.c_str(), g2.c_str(), g3.c_str());
  } else {
    d.drawText(kPad, y + cardH + 24, "Hold Side Next: Suspend   |   Tap: Flag", 1, true);
    d.drawFooterHints("Hint", "Show", "Show", "Show");
  }
}

void drawMiniPulse(sim::SimDisplay& d, int x, int y, int w, int h, const std::string& label, uint32_t streak,
                   const uint32_t vals[7]) {
  d.drawRect(x, y, w, h, 1, true);
  d.drawText(x + 8, y + 8, label + " " + std::to_string(streak) + "D", 1, true);
  uint32_t peak = 1u;
  for (int i = 0; i < 7; ++i) {
    if (vals[i] > peak) peak = vals[i];
  }
  const int chartY = y + 26;
  const int chartH = h - 34;
  const int colW = (w - 16) / 7;
  for (int i = 0; i < 7; ++i) {
    const int bx = x + 8 + i * colW + 2;
    const int bw = std::max(4, colW - 4);
    const int bh = static_cast<int>((static_cast<uint64_t>(chartH) * vals[i]) / peak);
    if (bh > 0) {
      d.fillRect(bx, chartY + chartH - bh, bw, bh, true);
    } else {
      d.fillRect(bx, chartY + chartH - 1, bw, 1, true);
    }
  }
}

void renderStatsCards(sim::SimDisplay& d, const inkcards::StudyLog& slog, const inkcards::ReadingStats& rstats) {
  d.clear(true);
  d.drawStatusBar("STATS // CARDS", "5/5");

  int y = 52;
  uint32_t studyPulse[7] = {};
  uint32_t readPulse[7] = {};
  for (int i = 0; i < 7; ++i) {
    studyPulse[i] = slog.reviewsPerDay30[static_cast<size_t>(23 + i)];
    readPulse[i] = rstats.pagesPerDay30[static_cast<size_t>(23 + i)];
  }
  const int halfW = (kInnerW - 12) / 2;
  drawMiniPulse(d, kPad, y, halfW, 74, "STUDY", slog.streakDays, studyPulse);
  drawMiniPulse(d, kPad + halfW + 12, y, halfW, 74, "READ", rstats.streakDays, readPulse);
  y += 90;

  d.drawRect(kPad, y, kInnerW, 92, 2, true);
  d.drawText(kPad + 14, y + 18, "8 decks  |  412 cards", 2, true);
  const std::string line2 = "Streak: " + std::to_string(slog.streakDays) + "d   Ret: " +
                            std::to_string(slog.retentionPercent()) + "%   Rev: " +
                            std::to_string(slog.totalReviews) + "   " +
                            inkcards::ReadingStats::formatDuration(slog.totalStudySeconds / 60u);
  d.drawText(kPad + 14, y + 58, line2, 1, true);
  y += 110;

  const uint32_t totB = slog.gradeCounts[0] + slog.gradeCounts[1] + slog.gradeCounts[2] + slog.gradeCounts[3];
  const std::string rLbl = "RET  A" + std::to_string(slog.gradeCounts[0]) + " H" + std::to_string(slog.gradeCounts[1]) +
                           " G" + std::to_string(slog.gradeCounts[2]) + " E" + std::to_string(slog.gradeCounts[3]);
  d.drawText(kPad, y, rLbl, 1, true);
  y += 16;
  d.drawRect(kPad, y, kInnerW, 14, 1, true);
  if (totB > 0u) {
    int cx = kPad + 2;
    const int usable = kInnerW - 4;
    const int wA = static_cast<int>((static_cast<uint64_t>(usable) * slog.gradeCounts[0]) / totB);
    const int wH = static_cast<int>((static_cast<uint64_t>(usable) * slog.gradeCounts[1]) / totB);
    const int wG = static_cast<int>((static_cast<uint64_t>(usable) * slog.gradeCounts[2]) / totB);
    const int wE = std::max(0, usable - wA - wH - wG);
    if (wA > 0) {
      d.fillRect(cx, y + 2, wA, 10, true);
      cx += wA;
    }
    if (wH > 0) {
      for (int dx = 0; dx < wH; dx += 4) d.fillRect(cx + dx, y + 2, 2, 10, true);
      cx += wH;
    }
    if (wG > 0) {
      d.fillRect(cx, y + 5, wG, 4, true);
      cx += wG;
    }
    if (wE > 0) {
      d.fillRect(cx, y + 2, wE, 2, true);
      d.fillRect(cx, y + 10, wE, 2, true);
    }
  }
  y += 38;

  // 7-day study activity bar chart (backed by StudyLog STLG v1).
  d.drawText(kPad, y, "7-DAY STUDY ACTIVITY (STLG v1)", 1, true);
  y += 22;
  uint32_t peak = 1u;
  for (int i = 0; i < 7; ++i) {
    if (studyPulse[i] > peak) peak = studyPulse[i];
  }
  const int chartH = 220;
  const int colW = kInnerW / 7;
  static const char* const kDow[7] = {"S", "M", "T", "W", "T", "F", "S"};
  for (int i = 0; i < 7; ++i) {
    const int bx = kPad + i * colW + 8;
    const int bw = std::max(14, colW - 16);
    const int bh = static_cast<int>((static_cast<uint64_t>(chartH) * studyPulse[i]) / peak);
    d.drawRect(bx, y, bw, chartH, 1, true);
    if (bh > 0) d.fillRect(bx + 2, y + chartH - bh, bw - 4, bh, true);
    d.drawTextCentered(bx + bw / 2, y + chartH + 10, kDow[i], 2, true);
  }

  d.drawFooterHints("Back", "Next", "Prev", "Week");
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
  int homeSel = 2;  // Highlight 03 STUDY by default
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
          const auto* cs = store.find(sess.currentCardId());
          const bool leech = (cs != nullptr) && inkcards::ReviewStore::isLeech(*cs);
          renderStudyCard(disp, card, showBack, store.isFlagged(sess.currentCardId()), leech, st.remaining,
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
      if (ch == 'w' || ch == 'u') homeSel = (homeSel + 4) % 5;
      else if (ch == 's' || ch == 'd') homeSel = (homeSel + 1) % 5;
      else if ((ch == ' ' || ch == '\n') && homeSel == 2) view = View::Study;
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

  // 01: Portrait Home screen (v2.0.0)
  renderHome(disp, 2);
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
  renderStudyCard(disp, c1, false, true, true, 5u, 0u);
  if (!mustSave(disp, outDir / "02_inkcards_front.bmp")) return 1;
  renderStudyCard(disp, c2, true, true, false, 4u, 1u);
  if (!mustSave(disp, outDir / "03_inkcards_back.bmp")) return 1;

  // 04: STATS // CARDS backed by real StudyLog + ReadingStats
  inkcards::StudyLog slog;
  const uint32_t sampleDays[7] = {20800u, 20801u, 20802u, 20803u, 20804u, 20805u, 20806u};
  const uint32_t sampleCounts[7] = {12u, 18u, 9u, 24u, 15u, 21u, 14u};
  for (int i = 0; i < 7; ++i) {
    for (uint32_t k = 0u; k < sampleCounts[i]; ++k) {
      const inkcards::Grade g =
          (k % 9u == 0u) ? inkcards::GRADE_AGAIN
                         : ((k % 4u == 0u) ? inkcards::GRADE_HARD
                                           : ((k % 3u == 0u) ? inkcards::GRADE_EASY : inkcards::GRADE_GOOD));
      slog.recordReview(sampleDays[i], g, 18u);
    }
  }
  inkcards::ReadingStats rstats;
  rstats.recordSession(20800u, 18u, 32u, "Dune", 20u, false);
  rstats.recordSession(20801u, 24u, 45u, "Dune", 30u, false);
  rstats.recordSession(20802u, 12u, 22u, "Dune", 38u, false);
  rstats.recordSession(20803u, 30u, 62u, "Dune", 50u, false);
  rstats.recordSession(20804u, 20u, 36u, "Dune", 60u, false);
  rstats.recordSession(20805u, 28u, 64u, "Dune", 72u, false);
  rstats.recordSession(20806u, 16u, 30u, "Dune", 80u, false);
  renderStatsCards(disp, slog, rstats);
  if (!mustSave(disp, outDir / "04_stats_cards.bmp")) return 1;

  return 0;
}
