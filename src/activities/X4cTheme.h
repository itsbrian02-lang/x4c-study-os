#pragma once

#include <BookLedger.h>
#include <GfxRenderer.h>
#include <HalStorage.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

namespace x4c {

constexpr int kEdgeMargin = 20;
constexpr int kHeaderH = 44;

// Unified 2-theme palette derived from persisted themeId:
//   0 = Paper Classic (black ink on white paper)
//   1 = Night Ink     (white ink on true #000000 black bezel — default)
struct Palette {
  bool night;
  bool ink;        // GfxRenderer state for foreground ink
  bool bg;         // GfxRenderer state for canvas background
  uint8_t bgByte;  // clearScreen() fill byte (0x00 = black, 0xFF = white)
};

inline Palette makePalette(uint8_t themeId) {
  const bool night = (themeId == 1u);
  return Palette{night, !night, night, night ? static_cast<uint8_t>(0x00u) : static_cast<uint8_t>(0xFFu)};
}

// Precision corner brackets (top-left, top-right, bottom-left, bottom-right).
inline void drawBracketFrame(const GfxRenderer& r, int x, int y, int w, int h, int arm, int thick, bool ink) {
  if (w <= 0 || h <= 0 || arm <= 0 || thick <= 0) return;
  const int a = std::min(arm, std::min(w / 2, h / 2));
  const int t = std::min(thick, a);
  // Top-left
  r.fillRect(x, y, a, t, ink);
  r.fillRect(x, y, t, a, ink);
  // Top-right
  r.fillRect(x + w - a, y, a, t, ink);
  r.fillRect(x + w - t, y, t, a, ink);
  // Bottom-left
  r.fillRect(x, y + h - t, a, t, ink);
  r.fillRect(x, y + h - a, t, a, ink);
  // Bottom-right
  r.fillRect(x + w - a, y + h - t, a, t, ink);
  r.fillRect(x + w - t, y + h - a, t, a, ink);
}

// Clean hairline container card with optional corner brackets or selection weight.
inline void drawCardFrame(const GfxRenderer& r, int x, int y, int w, int h, const Palette& p, bool selected) {
  if (w <= 0 || h <= 0) return;
  r.fillRect(x, y, w, h, p.bg);
  r.drawRect(x, y, w, h, 1, p.ink);
  if (selected) {
    drawBracketFrame(r, x - 2, y - 2, w + 4, h + 4, 12, 3, p.ink);
  } else {
    drawBracketFrame(r, x, y, w, h, 10, 2, p.ink);
  }
}

// Hardware-style 1-bit segmented / ticked progress meter.
inline void drawSegmentedBar(const GfxRenderer& r, int x, int y, int w, int h, uint32_t current, uint32_t total,
                             int segments, bool ink) {
  if (w <= 0 || h <= 0 || segments <= 0) return;
  const int gap = 3;
  const int totalGap = gap * (segments - 1);
  const int segW = (w - totalGap) / segments;
  if (segW < 3) {
    // Fallback to clean crisp bar if slot is very narrow.
    r.drawRect(x, y, w, h, 1, ink);
    const uint32_t clamped = (total > 0u && current > total) ? total : current;
    const int fillW = total > 0u ? static_cast<int>((static_cast<uint64_t>(w - 4) * clamped) / total) : 0;
    if (fillW > 0) r.fillRect(x + 2, y + 2, fillW, h - 4, ink);
    return;
  }
  const uint32_t clamped = (total > 0u && current > total) ? total : current;
  int filled = 0;
  if (total > 0u && clamped > 0u) {
    filled = static_cast<int>((static_cast<uint64_t>(clamped) * static_cast<uint32_t>(segments) + (total / 2u)) / total);
    if (filled == 0) filled = 1;  // show 1 tick whenever progress > 0%
    if (filled > segments) filled = segments;
  }
  for (int i = 0; i < segments; ++i) {
    const int sx = x + i * (segW + gap);
    if (i < filled) {
      r.fillRect(sx, y, segW, h, ink);
    } else {
      // Unfilled segment: subtle crisp bottom tick + thin outline
      r.drawRect(sx, y + 2, segW, h - 4, 1, ink);
    }
  }
}

// Compact solid inverted micro-badge; returns total badge width.
inline int drawPillTag(const GfxRenderer& r, int fontId, int x, int y, const char* text, bool ink, bool bg,
                       int padX = 7, int padY = 2) {
  if (!text || text[0] == '\0') return 0;
  const int tw = r.getTextWidth(fontId, text, EpdFontFamily::BOLD);
  const int lh = r.getLineHeight(fontId);
  const int bw = tw + padX * 2;
  const int bh = lh + padY * 2;
  r.fillRect(x, y, bw, bh, ink);
  r.drawText(fontId, x + padX, y + padY, text, bg, EpdFontFamily::BOLD);
  return bw;
}

// Procedural shrinking-joint battery meter (~36px max width x 10px height, zero Flash arrays).
// Fixed 7px hatched crutch left -> cone body scales linearly with % -> ember + wisp right (omitted at 0%).
inline void drawBatteryGlyph(const GfxRenderer& r, int x, int y, uint16_t pct, bool ink) {
  const bool bg = !ink;
  const int cy = y + 6;
  const uint16_t clamped = pct > 100u ? 100u : pct;
  // Fixed 7px hatched/banded filter/crutch tip (never shrinks)
  r.fillRect(x, cy - 2, 7, 5, ink);
  r.fillRect(x + 2, cy - 1, 1, 3, bg);
  r.fillRect(x + 4, cy - 1, 1, 3, bg);
  // 1px collar gap separating filter from rolled paper
  r.fillRect(x + 7, cy - 3, 1, 7, bg);
  // Burning cone body: 2px stub at 0%, 3px roach at <=10%, scales linearly to 24px at 100%
  const int bodyLen = (clamped == 0u)
                          ? 2
                          : (clamped <= 10u ? 3 : (3 + ((static_cast<int>(clamped) - 10) * 21 + 45) / 90));
  const int bx = x + 8;
  for (int i = 0; i < bodyLen; ++i) {
    const int halfH = (i < 9) ? 2 : 3;
    r.fillRect(bx + i, cy - halfH, 1, halfH * 2 + 1, ink);
  }
  // Diagonal paper seam ticks (bg) along remaining cone
  for (int i = 3; i < bodyLen - 1; i += 6) {
    r.fillRect(bx + i, cy - 1, 1, 1, bg);
    if (i + 1 < bodyLen) r.fillRect(bx + i + 1, cy, 1, 1, bg);
  }
  // Lit ember cap + ash edge + tiny stippled smoke curl (omitted at 0%)
  if (clamped > 0u) {
    const int tipX = bx + bodyLen;
    const int tipHalfH = (bodyLen > 9) ? 3 : 2;
    r.fillRect(tipX, cy - tipHalfH, 1, tipHalfH * 2 + 1, bg);
    r.fillRect(tipX + 1, cy - tipHalfH, 2, tipHalfH * 2 + 1, ink);
    r.fillRect(tipX + 3, cy - 1, 1, 3, ink);
    // Tiny 3-dot stippled smoke curl rising above burning tip
    r.fillRect(tipX + 2, cy - tipHalfH - 2, 1, 1, ink);
    r.fillRect(tipX + 3, cy - tipHalfH - 3, 1, 1, ink);
    r.fillRect(tipX + 2, cy - tipHalfH - 5, 1, 1, ink);
  }
}

// Boot-scaled hero shrinking-joint battery meter (pure 1-bit vector, zero Flash arrays).
// Centered horizontally at cx, vertically at cy (~176px wide at 100% charge):
//   Right: fixed 28px hatched filter/crutch tip -> 3px collar gap ->
//   Center: tapered rolled body scaling linearly leftward with charge % ->
//   Left: ash gap + lit ember tip + rising 1-bit stippled smoke wisps (omitted at 0%).
inline void drawHeroBatteryGlyph(const GfxRenderer& r, int cx, int cy, uint16_t pct, bool ink) {
  const bool bg = !ink;
  const uint16_t clamped = pct > 100u ? 100u : pct;
  constexpr int kTotalMaxW = 176;
  constexpr int kFilterW = 28;
  constexpr int kCollarW = 3;
  constexpr int kEmberReserve = 21;  // 3px ash gap + 12px ember cap + 6px outer ash tip
  constexpr int kMaxBodyW = kTotalMaxW - kFilterW - kCollarW - kEmberReserve;  // 124px

  const int rightEdge = cx + (kTotalMaxW / 2);
  const int filterX = rightEdge - kFilterW;
  const int bodyRight = filterX - kCollarW;  // exclusive right edge of body

  // Fixed 28px x 20px hatched filter/crutch tip on the right
  r.fillRect(filterX, cy - 10, kFilterW, 20, ink);
  for (int i = 5; i < kFilterW - 4; i += 6) {
    r.fillRect(filterX + i, cy - 7, 2, 14, bg);
  }
  // 3px crisp collar band gap
  r.fillRect(bodyRight, cy - 12, kCollarW, 24, bg);

  // Charge-proportional tapered cone body growing leftward from the collar
  const int bodyLen = (clamped == 0u)
                          ? 10
                          : (clamped <= 10u ? 14 : (14 + ((static_cast<int>(clamped) - 10) * (kMaxBodyW - 14) + 45) / 90));
  const int bodyLeft = bodyRight - bodyLen;
  for (int i = 0; i < bodyLen; ++i) {
    // Taper gently: 10px half-height at filter side (i = bodyLen-1) -> 13px at ember side (i = 0)
    const int halfH = 10 + ((bodyLen - 1 - i) * 3) / std::max(1, bodyLen);
    r.fillRect(bodyLeft + i, cy - halfH, 1, halfH * 2, ink);
  }
  // Diagonal woodcut paper seam slashes (bg) along remaining cone
  for (int sx = bodyRight - 14; sx > bodyLeft + 4; sx -= 22) {
    for (int k = 0; k < 14; ++k) {
      const int px = sx - k / 2;
      const int py = (cy - 7) + k;
      if (px > bodyLeft + 1 && px < bodyRight - 1) {
        r.fillRect(px, py, 2, 1, bg);
      }
    }
  }
  // Slight 1px top/bottom highlight hatching inside body for woodcut texture
  for (int hx = bodyLeft + 4; hx < bodyRight - 2; hx += 6) {
    r.fillRect(hx, cy - 5, 2, 1, bg);
    r.fillRect(hx + 2, cy + 4, 2, 1, bg);
  }

  // Left burning ember cap + ash ring + rising 1-bit stippled smoke wisps (omitted at 0%)
  if (clamped > 0u) {
    const int tipHalfH = 13;
    const int ashGapX = bodyLeft - 3;
    const int emberX = ashGapX - 10;
    // 3px ash seam separating rolled paper from burning ember
    r.fillRect(ashGapX, cy - tipHalfH, 3, tipHalfH * 2, bg);
    // Solid ember cap with rounded tapered left tip
    r.fillRect(emberX, cy - (tipHalfH - 1), 10, (tipHalfH - 1) * 2, ink);
    r.fillRect(emberX + 1, cy - tipHalfH, 8, tipHalfH * 2, ink);
    r.fillRect(emberX - 3, cy - (tipHalfH - 4), 3, (tipHalfH - 4) * 2, ink);
    r.fillRect(emberX - 5, cy - (tipHalfH - 7), 2, (tipHalfH - 7) * 2, ink);
    // Subtle stippled ember glow dots
    r.fillRect(emberX + 2, cy - 5, 2, 2, bg);
    r.fillRect(emberX + 5, cy + 1, 2, 2, bg);
    r.fillRect(emberX + 1, cy + 5, 1, 2, bg);
    // Two rising 1-bit S-curve stippled smoke wisps curling upward from the ember
    const int wBaseX = emberX + 2;
    const int wBaseY = cy - tipHalfH - 4;
    static constexpr int8_t kWisp1[10][2] = {
        {0, 0}, {3, -3}, {5, -7}, {4, -11}, {1, -15}, {-2, -19}, {-1, -23}, {3, -27}, {5, -31}, {3, -35},
    };
    static constexpr int8_t kWisp2[7][2] = {
        {-6, -2}, {-8, -6}, {-7, -11}, {-4, -16}, {-1, -20}, {-3, -25}, {-1, -29},
    };
    for (int i = 0; i < 10; ++i) {
      const int sz = (i < 5) ? 2 : 1;
      r.fillRect(wBaseX + kWisp1[i][0], wBaseY + kWisp1[i][1], sz, sz, ink);
    }
    for (int i = 0; i < 7; ++i) {
      r.fillRect(wBaseX + kWisp2[i][0], wBaseY + kWisp2[i][1], 1, 2, ink);
    }
  }
}

// Lightweight wall-clock helper for X4C status bars (reads system time() set by NTP or manual Set Date & Time).
inline bool formatHeaderClock(char* buf, size_t bufSize, bool use12Hour = false) {
  if (!buf || bufSize < (use12Hour ? 9u : 6u)) return false;
  const time_t raw = time(nullptr);
  if (raw < 1577836800) return false;
  struct tm local = {};
  if (localtime_r(&raw, &local) == nullptr || local.tm_year < 120) return false;
  if (use12Hour) {
    const bool pm = local.tm_hour >= 12;
    int h12 = local.tm_hour % 12;
    if (h12 == 0) h12 = 12;
    std::snprintf(buf, bufSize, "%d:%02d %s", h12, local.tm_min, pm ? "PM" : "AM");
  } else {
    std::snprintf(buf, bufSize, "%02d:%02d", local.tm_hour, local.tm_min);
  }
  return true;
}

// Top instrument status bar (44px high) with crisp 1px edge-to-edge rule.
inline void drawStatusBar(const GfxRenderer& r, int width, const char* leftBold, const char* leftMuted,
                          const char* centerBadge, const char* rightText, bool showBattery, uint16_t battPct,
                          const Palette& p, int fontBold, int fontSmall) {
  const int midY = 12;
  int lx = kEdgeMargin;
  if (leftBold && leftBold[0] != '\0') {
    r.drawText(fontBold, lx, midY, leftBold, p.ink, EpdFontFamily::BOLD);
    lx += r.getTextWidth(fontBold, leftBold, EpdFontFamily::BOLD) + 6;
  }
  if (leftMuted && leftMuted[0] != '\0') {
    r.drawText(fontSmall, lx, midY + 2, leftMuted, p.ink, EpdFontFamily::REGULAR);
    lx += r.getTextWidth(fontSmall, leftMuted, EpdFontFamily::REGULAR);
  }
  int minClockX = lx + 12;
  if (centerBadge && centerBadge[0] != '\0') {
    const int tw = r.getTextWidth(fontSmall, centerBadge, EpdFontFamily::BOLD);
    const int pillH = r.getLineHeight(fontSmall) + 4;
    const int pillY = std::max(2, (kHeaderH - 1 - pillH) / 2);
    const int bx = (width - (tw + 14)) / 2;
    drawPillTag(r, fontSmall, bx, pillY, centerBadge, p.ink, p.bg, 7, 2);
    minClockX = std::max(minClockX, bx + tw + 14 + 10);
  }
  int rx = width - kEdgeMargin;
  if (rightText && rightText[0] != '\0') {
    const int rw = r.getTextWidth(fontSmall, rightText, EpdFontFamily::REGULAR);
    rx -= rw;
    r.drawText(fontSmall, rx, midY + 2, rightText, p.ink, EpdFontFamily::REGULAR);
    rx -= 8;
  }
  if (showBattery) {
    rx -= 36;
    drawBatteryGlyph(r, rx, midY + 5, battPct, p.ink);
    rx -= 8;
  }
  char clkBuf[10];
  if (formatHeaderClock(clkBuf, sizeof(clkBuf), false)) {
    const int cw = r.getTextWidth(fontSmall, clkBuf, EpdFontFamily::REGULAR);
    const bool hasRight = (rightText && rightText[0] != '\0') || showBattery;
    const int reserve = cw + (hasRight ? 9 : 0);
    if (rx - reserve >= minClockX) {
      if (hasRight) {
        const int sepX = rx + 2;
        const int sepY = midY + std::max(2, (r.getLineHeight(fontSmall) - 10) / 2) + 2;
        r.fillRect(sepX, sepY, 1, 10, p.ink);
        rx -= 8;
      }
      rx -= cw;
      r.drawText(fontSmall, rx, midY + 2, clkBuf, p.ink, EpdFontFamily::REGULAR);
    }
  }
  r.fillRect(0, kHeaderH - 1, width, 1, p.ink);
}

// Precision index row (used by InkCards Decks, Games Hub, Menus).
// Active row gets a full crisp inverted slab; inactive rows stay airy with hairline separators.
inline void drawIndexRow(const GfxRenderer& r, int x, int y, int w, int h, int indexNum, const char* label,
                         const char* rightBadge, bool selected, const Palette& p, int fontMain, int fontSmall) {
  const bool fg = selected ? p.bg : p.ink;
  const bool fill = selected ? p.ink : p.bg;
  r.fillRect(x, y, w, h, fill);
  if (!selected) {
    r.fillRect(x, y + h - 1, w, 1, p.ink);
  }
  char idxBuf[8];
  const int shown = indexNum < 0 ? 0 : (indexNum > 99 ? 99 : indexNum);
  idxBuf[0] = static_cast<char>('0' + (shown / 10));
  idxBuf[1] = static_cast<char>('0' + (shown % 10));
  idxBuf[2] = '\0';

  const int smallLh = r.getLineHeight(fontSmall);
  const int mainLh = r.getLineHeight(fontMain);
  r.drawText(fontSmall, x + 10, y + (h - smallLh) / 2, idxBuf, fg, EpdFontFamily::REGULAR);
  int badgeReserve = 12;
  if (rightBadge && rightBadge[0] != '\0') {
    const int rw = r.getTextWidth(fontSmall, rightBadge, EpdFontFamily::BOLD);
    badgeReserve = rw + 32;
    if (selected) {
      r.drawText(fontSmall, x + w - rw - 12, y + (h - smallLh) / 2, rightBadge, fg, EpdFontFamily::BOLD);
    } else {
      drawPillTag(r, fontSmall, x + w - rw - 24, y + (h - smallLh - 4) / 2, rightBadge, p.ink, p.bg, 6, 2);
    }
  }
  if (label && label[0] != '\0') {
    const auto style = selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int maxLabelW = std::max(24, w - 40 - badgeReserve);
    std::string shownLabel = label;
    if (r.getTextWidth(fontMain, shownLabel.c_str(), style) > maxLabelW) {
      while (shownLabel.size() > 3u && r.getTextWidth(fontMain, (shownLabel + "...").c_str(), style) > maxLabelW) {
        shownLabel.pop_back();
      }
      shownLabel += "...";
    }
    r.drawText(fontMain, x + 40, y + (h - mainLh) / 2, shownLabel.c_str(), fg, style);
  }
}

// Full-width clean footer bar with 1px top rule and subtle vertical tick separators.
inline void drawFooterBar(const GfxRenderer& r, int width, int height, int barH, const char* const labels[4],
                          const Palette& p, int fontId) {
  const int fy = height - barH;
  r.fillRect(0, fy, width, barH, p.bg);
  r.fillRect(0, fy, width, 1, p.ink);
  const int cellW = width / 4;
  const int lh = r.getLineHeight(fontId);
  for (int i = 0; i < 4; ++i) {
    if (i > 0) {
      r.fillRect(i * cellW, fy + 10, 1, std::max(4, barH - 20), p.ink);
    }
    const char* lbl = labels[i];
    if (!lbl || lbl[0] == '\0') continue;
    const int lw = r.getTextWidth(fontId, lbl, EpdFontFamily::BOLD);
    const int tx = i * cellW + (cellW - lw) / 2;
    const int ty = fy + (barH - lh) / 2;
    r.drawText(fontId, tx, ty, lbl, p.ink, EpdFontFamily::BOLD);
  }
}

// Crisp 1-bit circular daily reading goal ring (pure trig vector math — zero Flash arrays).
// Subtle 1px dotted background track, bold solid arc sweeping clockwise from 12 o'clock,
// centered minutes readout + vector checkmark when goal is met.
inline void drawCircularGoalRing(const GfxRenderer& r, int cx, int cy, int outerR, int strokeW,
                                 uint32_t currentMin, uint32_t goalMin, const Palette& p, int fontId) {
  if (outerR < 20 || strokeW < 2) return;
  const int innerR = std::max(6, outerR - strokeW);
  const float midR = static_cast<float>(innerR + outerR) * 0.5f;
  constexpr float kTwoPi = 6.2831853f;
  constexpr float kStart = -1.5707963f;  // 12 o'clock

  // 1. Subtle 1px dotted circular background track along mid-radius.
  const int dotCount = std::max(24, static_cast<int>(kTwoPi * midR / 5.5f));
  for (int i = 0; i < dotCount; ++i) {
    const float ang = kStart + kTwoPi * (static_cast<float>(i) / static_cast<float>(dotCount));
    const int px = cx + static_cast<int>(std::round(std::cos(ang) * midR));
    const int py = cy + static_cast<int>(std::round(std::sin(ang) * midR));
    r.fillRect(px, py, 1, 1, p.ink);
  }

  // 2. Bold solid clockwise arc proportional to min(current, goal) / goal.
  const bool met = (goalMin > 0u && currentMin >= goalMin);
  const float frac = (goalMin == 0u) ? 0.0f : (met ? 1.0f : static_cast<float>(currentMin) / static_cast<float>(goalMin));
  if (frac > 0.0f) {
    const float sweep = kTwoPi * frac;
    const int steps = std::max(12, static_cast<int>(sweep * static_cast<float>(outerR) * 2.0f));
    for (int i = 0; i <= steps; ++i) {
      const float ang = kStart + sweep * (static_cast<float>(i) / static_cast<float>(steps));
      const float ca = std::cos(ang);
      const float sa = std::sin(ang);
      const int x0 = cx + static_cast<int>(std::round(ca * static_cast<float>(innerR)));
      const int y0 = cy + static_cast<int>(std::round(sa * static_cast<float>(innerR)));
      const int x1 = cx + static_cast<int>(std::round(ca * static_cast<float>(outerR)));
      const int y1 = cy + static_cast<int>(std::round(sa * static_cast<float>(outerR)));
      r.drawLine(x0, y0, x1, y1, 2, p.ink);
    }
  }

  // 3. Centered `XX/60m` ratio readout (+ crisp 1-bit checkmark when daily goal is met).
  const std::string txt = std::to_string(currentMin) + "/" + std::to_string(goalMin) + "m";
  const int tw = r.getTextWidth(fontId, txt.c_str(), EpdFontFamily::BOLD);
  const int lh = r.getLineHeight(fontId);
  if (met) {
    // Vector checkmark above ratio (zero missing-glyph tofu).
    r.drawLine(cx - 7, cy - 10, cx - 2, cy - 5, 2, p.ink);
    r.drawLine(cx - 2, cy - 5, cx + 8, cy - 15, 2, p.ink);
    r.drawText(fontId, cx - tw / 2, cy + 1, txt.c_str(), p.ink, EpdFontFamily::BOLD);
  } else {
    r.drawText(fontId, cx - tw / 2, cy - lh / 2, txt.c_str(), p.ink, EpdFontFamily::BOLD);
  }
}

// Compact side-by-side 7-day sparkline pulse box for Study + Reading stats.
inline void drawPulsePair(const GfxRenderer& r, int x, int y, int w, int h, const char* leftLbl, uint32_t leftStreak,
                          const uint32_t leftVals[7], const char* rightLbl, uint32_t rightStreak,
                          const uint32_t rightVals[7], const Palette& p, int fontSmall) {
  const int gap = 12;
  const int boxW = (w - gap) / 2;
  auto drawOne = [&](int bx, const char* lbl, uint32_t streak, const uint32_t vals[7]) {
    r.drawRect(bx, y, boxW, h, 1, p.ink);
    drawBracketFrame(r, bx, y, boxW, h, 6, 2, p.ink);
    r.drawText(fontSmall, bx + 8, y + 6, lbl, p.ink, EpdFontFamily::BOLD);
    uint32_t peak = 0u;
    for (int d = 0; d < 7; ++d) {
      if (vals[d] > peak) peak = vals[d];
    }
    const std::string tag = streak > 0u ? (std::to_string(streak) + "D") : ("PK " + std::to_string(peak));
    const int tw = r.getTextWidth(fontSmall, tag.c_str(), EpdFontFamily::BOLD);
    drawPillTag(r, fontSmall, bx + boxW - tw - 18, y + 5, tag.c_str(), p.ink, p.bg, 5, 1);

    const uint32_t scale = peak > 0u ? peak : 1u;
    const int chartTop = y + r.getLineHeight(fontSmall) + 12;
    const int chartH = std::max(14, h - (chartTop - y) - 8);
    const int innerChartW = boxW - 16;
    const int colW = innerChartW / 7;
    for (int d = 0; d < 7; ++d) {
      const int cx = bx + 8 + d * colW + 2;
      const int cw = std::max(4, colW - 4);
      const int bh = static_cast<int>((static_cast<uint64_t>(chartH) * vals[d]) / scale);
      if (bh > 0) {
        r.fillRect(cx, chartTop + chartH - bh, cw, bh, p.ink);
      } else {
        r.fillRect(cx, chartTop + chartH - 2, cw, 2, p.ink);
      }
    }
  };
  drawOne(x, leftLbl, leftStreak, leftVals);
  drawOne(x + boxW + gap, rightLbl, rightStreak, rightVals);
}

// Full-width clean modal strip for sleep transitions (never bleeds into underlying cards).
inline void drawSleepModalStrip(const GfxRenderer& r, int fontTitle, int fontSub, const char* message,
                                const Palette& p) {
  const int sw = r.getScreenWidth();
  const int sh = r.getScreenHeight();
  const int stripH = 112;
  const int sy = (sh - stripH) / 2;
  // Solid full-width wipe with double hairline rules top & bottom
  r.fillRect(0, sy, sw, stripH, p.bg);
  r.fillRect(0, sy, sw, 2, p.ink);
  r.fillRect(0, sy + 5, sw, 1, p.ink);
  r.fillRect(0, sy + stripH - 6, sw, 1, p.ink);
  r.fillRect(0, sy + stripH - 2, sw, 2, p.ink);
  // Subtle left/right bracket ticks inside the strip
  drawBracketFrame(r, kEdgeMargin, sy + 14, sw - 2 * kEdgeMargin, stripH - 28, 8, 2, p.ink);
  const char* sub = "X4C // STANDBY";
  r.drawCenteredText(fontSub, sy + 24, sub, p.ink, EpdFontFamily::REGULAR);
  r.drawCenteredText(fontTitle, sy + 48, message && message[0] != '\0' ? message : "ENTERING SLEEP", p.ink,
                     EpdFontFamily::BOLD);
  // Subtle centered rule dots
  const int dotW = 6;
  const int startX = (sw - 3 * dotW - 2 * 10) / 2;
  for (int i = 0; i < 3; ++i) {
    r.fillRect(startX + i * (dotW + 10), sy + stripH - 24, dotW, 3, p.ink);
  }
  r.displayBuffer();
}

// Small crisp filled 1-bit diamond primitive centered at (cx, cy).
inline void drawDiamond(const GfxRenderer& r, int cx, int cy, int halfSize, bool ink) {
  if (halfSize <= 0) return;
  for (int dy = -halfSize; dy <= halfSize; ++dy) {
    const int span = halfSize - std::abs(dy);
    r.fillRect(cx - span, cy + dy, span * 2 + 1, 1, ink);
  }
}

// Full-screen double-hairline Bookplate frame with subtle corner diamonds & inward ticks.
inline void drawBookplateFrame(const GfxRenderer& r, int width, int height, int margin, int gap, bool ink) {
  if (width <= 2 * (margin + gap + 8) || height <= 2 * (margin + gap + 8)) return;
  const int inM = margin + gap + 1;
  r.drawRect(margin, margin, width - 2 * margin, height - 2 * margin, 1, ink);
  r.drawRect(inM, inM, width - 2 * inM, height - 2 * inM, 1, ink);
  const int cxL = inM;
  const int cxR = width - 1 - inM;
  const int cyT = inM;
  const int cyB = height - 1 - inM;
  // Subtle corner diamonds anchored to inner frame corners
  drawDiamond(r, cxL, cyT, 3, ink);
  drawDiamond(r, cxR, cyT, 3, ink);
  drawDiamond(r, cxL, cyB, 3, ink);
  drawDiamond(r, cxR, cyB, 3, ink);
  // Delicate corner ticks stepping inward along each edge
  const int tick = 8;
  r.fillRect(cxL + 6, cyT + 4, tick, 1, ink);
  r.fillRect(cxL + 4, cyT + 6, 1, tick, ink);
  r.fillRect(cxR - 6 - tick + 1, cyT + 4, tick, 1, ink);
  r.fillRect(cxR - 4, cyT + 6, 1, tick, ink);
  r.fillRect(cxL + 6, cyB - 4, tick, 1, ink);
  r.fillRect(cxL + 4, cyB - 6 - tick + 1, 1, tick, ink);
  r.fillRect(cxR - 6 - tick + 1, cyB - 4, tick, 1, ink);
  r.fillRect(cxR - 4, cyB - 6 - tick + 1, 1, tick, ink);
}

// Bookplate Hero Card frame: crisp double-hairline inner border + subtle corner ticks (or bold selection brackets).
inline void drawBookplateCardFrame(const GfxRenderer& r, int x, int y, int w, int h, const Palette& p, bool selected) {
  if (w <= 16 || h <= 16) return;
  r.fillRect(x, y, w, h, p.bg);
  r.drawRect(x, y, w, h, 1, p.ink);
  r.drawRect(x + 4, y + 4, w - 8, h - 8, 1, p.ink);
  if (selected) {
    r.drawRect(x, y, w, h, 2, p.ink);
    drawBracketFrame(r, x, y, w, h, 11, 3, p.ink);
  } else {
    drawDiamond(r, x + 4, y + 4, 2, p.ink);
    drawDiamond(r, x + w - 5, y + 4, 2, p.ink);
    drawDiamond(r, x + 4, y + h - 5, 2, p.ink);
    drawDiamond(r, x + w - 5, y + h - 5, 2, p.ink);
  }
}

// Softened tile corner ticks (keeps the botanical watermark breathing naturally behind launcher icons).
inline void drawSoftTileFrame(const GfxRenderer& r, int x, int y, int w, int h, bool ink) {
  if (w <= 16 || h <= 16) return;
  const int a = std::min(10, std::min(w / 4, h / 4));
  // Top-left L-tick
  r.fillRect(x, y, a, 1, ink);
  r.fillRect(x, y, 1, a, ink);
  // Top-right L-tick
  r.fillRect(x + w - a, y, a, 1, ink);
  r.fillRect(x + w - 1, y, 1, a, ink);
  // Bottom-left L-tick
  r.fillRect(x, y + h - 1, a, 1, ink);
  r.fillRect(x, y + h - a, 1, a, ink);
  // Bottom-right L-tick
  r.fillRect(x + w - a, y + h - 1, a, 1, ink);
  r.fillRect(x + w - 1, y + h - a, 1, a, ink);
}

// Ultra-light 1px hairline 2-digit index numeral (5x9 px each, pure drawLine/fillRect — zero bitmap arrays).
inline void drawTinyTwoDigits(const GfxRenderer& r, int x, int y, int num, bool ink) {
  auto drawDigit = [&](int dx, int d) {
    const int w = 5;
    const int h = 8;
    const int m = h / 2;
    const bool seg[10][7] = {
        {1, 1, 1, 0, 1, 1, 1},  // 0
        {0, 0, 1, 0, 0, 1, 0},  // 1
        {1, 0, 1, 1, 1, 0, 1},  // 2
        {1, 0, 1, 1, 0, 1, 1},  // 3
        {0, 1, 1, 1, 0, 1, 0},  // 4
        {1, 1, 0, 1, 0, 1, 1},  // 5
        {1, 1, 0, 1, 1, 1, 1},  // 6
        {1, 0, 1, 0, 0, 1, 0},  // 7
        {1, 1, 1, 1, 1, 1, 1},  // 8
        {1, 1, 1, 1, 0, 1, 1},  // 9
    };
    const int idx = (d < 0) ? 0 : (d > 9 ? 9 : d);
    if (seg[idx][0]) r.fillRect(dx, y, w, 1, ink);          // top
    if (seg[idx][1]) r.fillRect(dx, y, 1, m + 1, ink);      // top-left
    if (seg[idx][2]) r.fillRect(dx + w - 1, y, 1, m + 1, ink);  // top-right
    if (seg[idx][3]) r.fillRect(dx, y + m, w, 1, ink);      // middle
    if (seg[idx][4]) r.fillRect(dx, y + m, 1, m + 1, ink);  // bot-left
    if (seg[idx][5]) r.fillRect(dx + w - 1, y + m, 1, m + 1, ink);  // bot-right
    if (seg[idx][6]) r.fillRect(dx, y + h, w, 1, ink);      // bottom
  };
  const int shown = num < 0 ? 0 : (num > 99 ? 99 : num);
  drawDigit(x, shown / 10);
  drawDigit(x + 8, shown % 10);
}

// Crisp solid segmented progress bar: solid filled ticks + slim baseline ticks for unfilled (no hollow squares).
inline void drawSolidSegmentedBar(const GfxRenderer& r, int x, int y, int w, int h, uint32_t current, uint32_t total,
                                  int segments, bool ink) {
  if (w <= 0 || h <= 0 || segments <= 0) return;
  const int gap = 2;
  const int totalGap = gap * (segments - 1);
  const int segW = (w - totalGap) / segments;
  if (segW < 3) {
    r.fillRect(x, y + h - 2, w, 2, ink);
    const uint32_t clamped = (total > 0u && current > total) ? total : current;
    const int fillW = total > 0u ? static_cast<int>((static_cast<uint64_t>(w) * clamped) / total) : 0;
    if (fillW > 0) r.fillRect(x, y, fillW, h, ink);
    return;
  }
  const uint32_t clamped = (total > 0u && current > total) ? total : current;
  int filled = 0;
  if (total > 0u && clamped > 0u) {
    filled = static_cast<int>((static_cast<uint64_t>(clamped) * static_cast<uint32_t>(segments) + (total / 2u)) / total);
    if (filled == 0) filled = 1;
    if (filled > segments) filled = segments;
  }
  for (int i = 0; i < segments; ++i) {
    const int sx = x + i * (segW + gap);
    if (i < filled) {
      r.fillRect(sx, y, segW, h, ink);
    } else {
      // Unfilled segment: crisp slim bottom rail (no hollow box clutter)
      r.fillRect(sx, y + h - 2, segW, 2, ink);
    }
  }
}

// Bold, organic wavy S-curve smoke ribbon with clustered 2x2 / multi-dot stipple strokes
// (4-6px effective width, denser core, soft taper above the leaf tip, zero Flash arrays).
inline void drawSmokeRibbon(const GfxRenderer& r, int startX, int startY, int centerCx, int leafTopY,
                            int minTopY, bool ink) {
  const int endY = std::max(minTopY, leafTopY - 56);
  const float rise = static_cast<float>(startY - endY);
  if (rise < 24.0f) return;
  const float sx = static_cast<float>(startX);
  const float sy = static_cast<float>(startY);
  const float cx = static_cast<float>(centerCx);
  constexpr float kTwoPi = 6.2831853f;
  constexpr int kSteps = 220;
  auto mixHash = [](uint32_t v) -> uint32_t {
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    v ^= v >> 16;
    return v;
  };
  auto evalCenter = [&](float t, float& outX, float& outY) {
    const float pull = std::min(1.0f, t * 2.2f);
    const float easePull = pull * pull * (3.0f - 2.0f * pull);
    const float amp = 24.0f * std::pow(std::min(1.0f, t * 1.4f), 0.65f) * (1.0f - 0.22f * t);
    outX = sx + (cx - sx) * easePull + std::sin(t * 2.25f * kTwoPi) * amp;
    outY = sy - rise * t;
  };
  for (int i = 0; i <= kSteps; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(kSteps);
    float px = 0.0f, py = 0.0f;
    evalCenter(t, px, py);
    // Local tangent/normal for natural ribbon thickness across bends
    float tx = 0.0f, ty = 0.0f;
    evalCenter(std::min(1.0f, t + 0.01f), tx, ty);
    float dx = tx - px;
    float dy = ty - py;
    const float len = std::sqrt(dx * dx + dy * dy);
    float nx = 1.0f, ny = 0.0f;
    if (len > 0.001f) {
      nx = -dy / len;
      ny = dx / len;
    }
    // Effective ribbon width: tight 4px near ember -> bold ~6.5px mid plume -> soft taper near top
    const float taper = (t < 0.72f) ? 1.0f : std::max(0.25f, 1.0f - (t - 0.72f) * 2.68f);
    const float hw = (2.0f + 1.4f * std::sin(t * 3.14159265f)) * taper;
    const bool fadingTop = (t > 0.84f);
    const uint32_t h0 = mixHash(static_cast<uint32_t>(i) * 31u + 17u);
    // 1. Denser clustered core (2x2 blocks through lower/mid, 1x1 fade at very top)
    const bool drawCore = fadingTop ? ((i % 3 == 0) || ((h0 & 3u) == 0u)) : ((i % 2 == 0) || ((h0 & 3u) != 0u));
    if (drawCore) {
      const int coreSz = (t > 0.78f) ? 1 : 2;
      r.fillRect(static_cast<int>(px) - (coreSz / 2), static_cast<int>(py) - (coreSz / 2), coreSz, coreSz, ink);
    }
    // 2. Feathered ribbon shoulders along local normal (zero solid connected stroke)
    if (!fadingTop || (i % 2 == 0)) {
      for (int side = -1; side <= 1; side += 2) {
        const uint32_t hs = mixHash(static_cast<uint32_t>(i) * 97u + static_cast<uint32_t>(side + 2) * 53u);
        const float frac = (side < 0 ? -1.0f : 1.0f) * (0.55f + 0.45f * static_cast<float>(hs & 7u) / 7.0f);
        const uint32_t thresh = fadingTop ? 2u : ((t > 0.65f) ? 4u : 5u);
        if ((hs >> 4 & 7u) < thresh) {
          const int ex = static_cast<int>(px + nx * hw * frac);
          const int ey = static_cast<int>(py + ny * hw * frac);
          const int sz = (t < 0.60f && ((hs >> 8) & 3u) == 0u) ? 2 : 1;
          r.fillRect(ex - (sz / 2), ey - (sz / 2), sz, sz, ink);
        }
      }
    }
  }
}

// Thick, wavy stippled smoke ribbon drifting diagonally upward & rightward from the joint ember
// across the bottom signature band into the cropped botanical leaf (zero Flash arrays).
inline void drawDiagonalSmokeRibbon(const GfxRenderer& r, int x0, int y0, int x1, int y1, bool ink) {
  const float sx = static_cast<float>(x0);
  const float sy = static_cast<float>(y0);
  const float ex = static_cast<float>(x1);
  const float ey = static_cast<float>(y1);
  const float spanX = ex - sx;
  const float spanY = ey - sy;
  constexpr float kTwoPi = 6.2831853f;
  constexpr int kSteps = 180;
  auto mixHash = [](uint32_t v) -> uint32_t {
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    v ^= v >> 16;
    return v;
  };
  auto evalPt = [&](float t, float& ox, float& oy) {
    // Ease upward early then drift cleanly rightward across the band with a bold S-wave.
    const float curveX = sx + spanX * std::pow(t, 0.85f);
    const float curveY = sy + spanY * std::sin(t * 1.5707963f);
    const float env = std::sin(t * 3.14159265f);
    const float wave = std::sin(t * 1.85f * kTwoPi) * 14.0f * (0.35f + 0.65f * env);
    ox = curveX + wave * 0.35f;
    oy = curveY + wave;
  };
  for (int i = 0; i <= kSteps; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(kSteps);
    float px = 0.0f, py = 0.0f;
    evalPt(t, px, py);
    float tx = 0.0f, ty = 0.0f;
    evalPt(std::min(1.0f, t + 0.01f), tx, ty);
    const float dx = tx - px;
    const float dy = ty - py;
    const float len = std::sqrt(dx * dx + dy * dy);
    const float nx = (len > 0.001f) ? (-dy / len) : 0.0f;
    const float ny = (len > 0.001f) ? (dx / len) : -1.0f;
    const float hw = 2.4f + 3.2f * std::sin(t * 3.14159265f);
    const uint32_t h0 = mixHash(static_cast<uint32_t>(i) * 41u + 23u);
    const bool fading = (t > 0.85f);
    if (fading ? ((i % 3) == 0) : ((i % 2) == 0 || (h0 & 3u) != 0u)) {
      const int coreSz = (t > 0.78f) ? 1 : 2;
      r.fillRect(static_cast<int>(px) - (coreSz / 2), static_cast<int>(py) - (coreSz / 2), coreSz, coreSz, ink);
    }
    for (int side = -1; side <= 1; side += 2) {
      const uint32_t hs = mixHash(static_cast<uint32_t>(i) * 89u + static_cast<uint32_t>(side + 2) * 37u);
      const float frac = static_cast<float>(side) * (0.48f + 0.52f * static_cast<float>(hs & 7u) / 7.0f);
      const uint32_t thresh = fading ? 2u : 5u;
      if (((hs >> 4) & 7u) < thresh) {
        const int fx = static_cast<int>(px + nx * hw * frac);
        const int fy = static_cast<int>(py + ny * hw * frac);
        const int sz = (t < 0.65f && ((hs >> 8) & 3u) == 0u) ? 2 : 1;
        r.fillRect(fx - (sz / 2), fy - (sz / 2), sz, sz, ink);
      }
    }
  }
}

// Scaled-up, high-contrast 1-bit smoking joint colophon silhouette (~1.5x longer, +2px thicker cone).
inline void drawJointAccent(const GfxRenderer& r, int cx, int cy, bool ink, bool bg) {
  // Wider symmetrical flanking colophon hairline rules and crisp 1px stop ticks.
  r.fillRect(cx - 76, cy, 28, 1, ink);
  r.fillRect(cx - 43, cy - 2, 1, 5, ink);
  r.fillRect(cx + 48, cy, 28, 1, ink);
  r.fillRect(cx + 43, cy - 2, 1, 5, ink);

  // Horizontal tapered cone: crutch/filter left -> bold ember tip right
  const int x0 = cx - 32;
  const int bodyLen = 58;
  // Distinct wider crutch filter band (10px wide, 5px tall) with internal fold notch + collar gap
  r.fillRect(x0, cy - 2, 10, 5, ink);
  r.fillRect(x0 + 4, cy - 1, 1, 3, bg);
  r.fillRect(x0 + 10, cy - 3, 1, 7, bg);
  // Tapered rolled-paper cone body (5px -> 7px -> 9px tall)
  for (int i = 11; i < bodyLen; ++i) {
    const int halfH = (i < 22) ? 2 : ((i < 38) ? 3 : 4);
    r.fillRect(x0 + i, cy - halfH, 1, halfH * 2 + 1, ink);
  }
  // Crisp diagonal paper seam stripes (bg) for unmistakable rolled-cone silhouette
  for (int i = 15; i < bodyLen - 5; i += 8) {
    r.fillRect(x0 + i, cy - 2, 1, 1, bg);
    r.fillRect(x0 + i + 1, cy - 1, 1, 1, bg);
    r.fillRect(x0 + i + 2, cy, 1, 1, bg);
    r.fillRect(x0 + i + 3, cy + 1, 1, 1, bg);
  }
  // Bold burning ember gap + 3px ember tip + stippled ash edge
  const int tipX = x0 + bodyLen;
  r.fillRect(tipX, cy - 4, 1, 9, bg);
  r.fillRect(tipX + 1, cy - 4, 3, 9, ink);
  r.fillRect(tipX + 4, cy - 3, 1, 2, ink);
  r.fillRect(tipX + 4, cy, 1, 2, ink);
  r.fillRect(tipX + 4, cy + 3, 1, 1, ink);
  r.fillRect(tipX + 5, cy - 1, 1, 3, ink);
}

// Flat, borderless Swiss-brutalist Home status bar with single edge-to-edge 2px bottom rule.
inline void drawHomeStatusBar(const GfxRenderer& r, int width, int barBottom, const char* leftBold,
                              const char* leftMuted, const char* centerText, const char* rightText,
                              bool showBattery, uint16_t battPct, const Palette& p, int fontBold, int fontSmall,
                              int sidePad = kEdgeMargin, const char* clockOverride = nullptr) {
  const int boldLh = r.getLineHeight(fontBold);
  const int smallLh = r.getLineHeight(fontSmall);
  const int boldY = std::max(2, (barBottom - boldLh) / 2);
  const int smallY = std::max(2, (barBottom - smallLh) / 2);
  int lx = sidePad;
  if (leftBold && leftBold[0] != '\0') {
    r.drawText(fontBold, lx, boldY, leftBold, p.ink, EpdFontFamily::BOLD);
    lx += r.getTextWidth(fontBold, leftBold, EpdFontFamily::BOLD) + 6;
  }
  if (leftMuted && leftMuted[0] != '\0') {
    r.drawText(fontSmall, lx, smallY, leftMuted, p.ink, EpdFontFamily::REGULAR);
  }
  int minClockX = lx + 12;
  // Plain bold centered streak readout (no enclosing rectangle/pill).
  if (centerText && centerText[0] != '\0') {
    const int tw = r.getTextWidth(fontBold, centerText, EpdFontFamily::BOLD);
    const int cx = (width - tw) / 2;
    r.drawText(fontBold, cx, boldY, centerText, p.ink, EpdFontFamily::BOLD);
    minClockX = std::max(minClockX, cx + tw + 10);
  }
  int rx = width - sidePad;
  if (rightText && rightText[0] != '\0') {
    const int rw = r.getTextWidth(fontSmall, rightText, EpdFontFamily::REGULAR);
    rx -= rw;
    r.drawText(fontSmall, rx, smallY, rightText, p.ink, EpdFontFamily::REGULAR);
    rx -= 6;
  }
  if (showBattery) {
    rx -= 36;
    drawBatteryGlyph(r, rx, std::max(2, (barBottom - 13) / 2) + 2, battPct, p.ink);
    rx -= 8;
  }
  char clkBuf[10];
  const char* clkStr = nullptr;
  if (clockOverride && clockOverride[0] != '\0') {
    clkStr = clockOverride;
  } else if (formatHeaderClock(clkBuf, sizeof(clkBuf), false)) {
    clkStr = clkBuf;
  }
  if (clkStr) {
    const int cw = r.getTextWidth(fontSmall, clkStr, EpdFontFamily::REGULAR);
    const bool hasRight = (rightText && rightText[0] != '\0') || showBattery;
    if (rx - (cw + (hasRight ? 9 : 0)) >= minClockX) {
      if (hasRight) {
        const int sepY = std::max(2, (barBottom - 10) / 2);
        r.fillRect(rx, sepY, 1, 10, p.ink);
        rx -= 8;
      }
      rx -= cw;
      r.drawText(fontSmall, rx, smallY, clkStr, p.ink, EpdFontFamily::REGULAR);
    }
  }
  r.fillRect(0, barBottom, width, 2, p.ink);
}

// Flat, borderless Swiss-brutalist Home footer rail: single 2px top rule + dot-separated actions.
inline void drawHomeFooterBar(const GfxRenderer& r, int width, int height, int barH,
                              const char* const labels[4], const Palette& p, int fontId, bool boldFirst) {
  const int fy = height - barH;
  r.fillRect(0, fy, width, barH, p.bg);
  r.fillRect(0, fy, width, 2, p.ink);
  const int lh = r.getLineHeight(fontId);
  const int ty = fy + 2 + (barH - 2 - lh) / 2;
  const int dotY = fy + 2 + (barH - 2) / 2;
  // Measure non-empty items so the whole "Resume . Select . Up . Down" rail centers cleanly.
  int widths[4] = {0, 0, 0, 0};
  int count = 0;
  int totalW = 0;
  const int sepW = 28;
  for (int i = 0; i < 4; ++i) {
    if (!labels[i] || labels[i][0] == '\0') continue;
    const auto style = (i == 0 && boldFirst) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    widths[i] = r.getTextWidth(fontId, labels[i], style);
    totalW += widths[i];
    ++count;
  }
  if (count <= 0) return;
  totalW += sepW * (count - 1);
  int cx = std::max(12, (width - totalW) / 2);
  bool emitted = false;
  for (int i = 0; i < 4; ++i) {
    if (!labels[i] || labels[i][0] == '\0') continue;
    if (emitted) {
      r.fillRect(cx + (sepW / 2) - 1, dotY - 1, 2, 2, p.ink);
      cx += sepW;
    }
    const auto style = (i == 0 && boldFirst) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    r.drawText(fontId, cx, ty, labels[i], p.ink, style);
    cx += widths[i];
    emitted = true;
  }
}

// Smart article-stripped monogram: strips leading "The "/"A "/"An " (case-insensitive),
// keeps apostrophes (' / UTF-8 U+2019) inside words, skips stop-words for the 2nd initial.
inline void formatArticleStrippedMonogram(const std::string& title, char out[3]) {
  auto toUpperAscii = [](char c) -> char {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
  };
  auto toLowerAscii = [](char c) -> char {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  };
  auto isSmartQuote = [](const std::string& str, size_t idx) -> bool {
    return idx + 2u < str.size() && static_cast<unsigned char>(str[idx]) == 0xE2u &&
           static_cast<unsigned char>(str[idx + 1u]) == 0x80u &&
           static_cast<unsigned char>(str[idx + 2u]) == 0x99u;
  };
  auto isWordChar = [&](const std::string& str, size_t idx) -> bool {
    const char c = str[idx];
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '\'' ||
           isSmartQuote(str, idx);
  };
  auto lowerWord = [&](const std::string& w) -> std::string {
    std::string lw;
    lw.reserve(w.size());
    for (char c : w) lw.push_back(toLowerAscii(c));
    return lw;
  };
  auto isStopWord = [&](const std::string& w) -> bool {
    const std::string lw = lowerWord(w);
    return lw == "of" || lw == "the" || lw == "and" || lw == "to" || lw == "in" || lw == "a" || lw == "an" ||
           lw == "for" || lw == "on";
  };

  std::string s = title;
  size_t trimStart = 0u;
  while (trimStart < s.size() && (s[trimStart] == ' ' || s[trimStart] == '\t')) ++trimStart;
  if (trimStart > 0u) s = s.substr(trimStart);
  const std::string prefix = lowerWord(s.substr(0u, 4u));
  if (prefix.rfind("the ", 0u) == 0u) s = s.substr(4u);
  else if (prefix.rfind("an ", 0u) == 0u) s = s.substr(3u);
  else if (prefix.rfind("a ", 0u) == 0u) s = s.substr(2u);

  std::string words[8];
  size_t wordCount = 0u;
  size_t pos = 0u;
  while (pos < s.size() && wordCount < 8u) {
    while (pos < s.size() && !isWordChar(s, pos)) ++pos;
    if (pos >= s.size()) break;
    const size_t wStart = pos;
    while (pos < s.size() && isWordChar(s, pos)) {
      pos += isSmartQuote(s, pos) ? 3u : 1u;
    }
    words[wordCount++] = s.substr(wStart, pos - wStart);
  }
  if (wordCount == 0u) {
    out[0] = 'B';
    out[1] = 'K';
    out[2] = '\0';
    return;
  }
  out[0] = toUpperAscii(words[0][0]);
  out[1] = ' ';
  bool foundSecond = false;
  for (size_t k = 1u; k < wordCount; ++k) {
    if (!isStopWord(words[k])) {
      out[1] = toUpperAscii(words[k][0]);
      foundSecond = true;
      break;
    }
  }
  if (!foundSecond) {
    if (words[0].size() > 1u) out[1] = toUpperAscii(words[0][1]);
    else if (wordCount > 1u) out[1] = toUpperAscii(words[1][0]);
  }
  out[2] = '\0';
}

// 6 custom 24x24 procedural 1-bit Home command icons (Night Ink & selection-inversion safe).
// iconId: 0=SHELF, 1=LIBRARY, 2=NEWS, 3=INKCARDS, 4=READ HUB, 5=SYSTEM
inline void drawHomeIcon(const GfxRenderer& r, int iconId, int x, int y, bool fg, bool bg) {
  switch (iconId) {
    case 0: {  // SHELF: 3 upright book spines (18, 22, 16px) on a 2px shelf line
      r.fillRect(x + 2, y + 20, 20, 2, fg);
      r.fillRect(x + 3, y + 2, 5, 18, fg);
      r.fillRect(x + 4, y + 5, 3, 1, bg);
      r.fillRect(x + 4, y + 16, 3, 1, bg);
      r.fillRect(x + 9, y + 0, 6, 20, fg);
      r.fillRect(x + 10, y + 3, 4, 1, bg);
      r.fillRect(x + 10, y + 16, 4, 1, bg);
      r.fillRect(x + 16, y + 4, 5, 16, fg);
      r.fillRect(x + 17, y + 7, 3, 1, bg);
      break;
    }
    case 1: {  // LIBRARY: classical pediment triangle, 3 pillars, solid base
      for (int row = 0; row < 7; ++row) {
        const int halfW = (row * 10) / 6;
        r.fillRect(x + 12 - halfW, y + 2 + row, halfW * 2, 1, fg);
      }
      r.fillRect(x + 2, y + 8, 20, 2, fg);
      r.fillRect(x + 4, y + 10, 3, 10, fg);
      r.fillRect(x + 10, y + 10, 4, 10, fg);
      r.fillRect(x + 17, y + 10, 3, 10, fg);
      r.fillRect(x + 2, y + 20, 20, 2, fg);
      break;
    }
    case 2: {  // NEWS: folded broadsheet (20x20 frame), 4px masthead, 2-col lines
      r.drawRect(x + 2, y + 2, 20, 20, 2, fg);
      r.fillRect(x + 4, y + 4, 16, 4, fg);
      r.fillRect(x + 4, y + 10, 7, 2, fg);
      r.fillRect(x + 4, y + 14, 7, 1, fg);
      r.fillRect(x + 4, y + 17, 5, 1, fg);
      r.fillRect(x + 13, y + 10, 7, 5, fg);
      r.fillRect(x + 13, y + 17, 7, 1, fg);
      break;
    }
    case 3: {  // INKCARDS: two offset stacked flashcards + checkmark on front card
      r.drawRect(x + 6, y + 2, 15, 15, 1, fg);
      r.fillRect(x + 3, y + 6, 15, 15, bg);
      r.drawRect(x + 3, y + 6, 15, 15, 2, fg);
      r.drawLine(x + 6, y + 14, x + 9, y + 17, 2, fg);
      r.drawLine(x + 9, y + 17, x + 15, y + 10, 2, fg);
      break;
    }
    case 4: {  // READ HUB: open book outline with 3 ascending stat bars on right page
      r.drawRect(x + 2, y + 4, 20, 16, 2, fg);
      r.fillRect(x + 11, y + 4, 2, 16, fg);
      r.fillRect(x + 5, y + 8, 4, 1, fg);
      r.fillRect(x + 5, y + 11, 4, 1, fg);
      r.fillRect(x + 5, y + 14, 4, 1, fg);
      r.fillRect(x + 14, y + 14, 2, 4, fg);
      r.fillRect(x + 17, y + 11, 2, 7, fg);
      r.fillRect(x + 20, y + 8, 1, 10, fg);
      break;
    }
    default: {  // 5 SYSTEM: crisp 8-tooth gear
      const int cx = x + 12;
      const int cy = y + 12;
      // Cardinal teeth
      r.fillRect(cx - 2, y + 1, 4, 4, fg);
      r.fillRect(cx - 2, y + 19, 4, 4, fg);
      r.fillRect(x + 1, cy - 2, 4, 4, fg);
      r.fillRect(x + 19, cy - 2, 4, 4, fg);
      // Diagonal teeth
      r.fillRect(x + 4, y + 4, 4, 4, fg);
      r.fillRect(x + 16, y + 4, 4, 4, fg);
      r.fillRect(x + 4, y + 16, 4, 4, fg);
      r.fillRect(x + 16, y + 16, 4, 4, fg);
      // Outer body ring + center hole
      r.fillRect(cx - 7, cy - 5, 14, 10, fg);
      r.fillRect(cx - 5, cy - 7, 10, 14, fg);
      r.fillRect(cx - 3, cy - 3, 6, 6, bg);
      break;
    }
  }
}

// True Bookworm 3D Hardcover Book Engine (Night Ink safe).
// Shared by SHELF carousel (compact=false) and Home RESUME thumbnail (compact=true).
inline void drawHardcoverBook(const GfxRenderer& r, int x, int y, int w, int h, const char* title,
                              const char* author, const char* badge, uint32_t bookHash, const Palette& p,
                              int fontTitle, int fontSmall, bool compact = false, int progressPct = -1) {
  if (w < 40 || h < 56) return;
  // 1. Offset bottom-right drop shadow (+5px full, +4px compact).
  const int shOff = compact ? 4 : 5;
  for (int sy = y + shOff; sy < y + h + shOff; sy += 2) {
    for (int sx = x + w; sx < x + w + shOff; sx += 2) {
      r.drawPixel(sx, sy, p.ink);
    }
  }
  for (int sy = y + h; sy < y + h + shOff; ++sy) {
    for (int sx = x + shOff; sx < x + w + shOff; sx += 2) {
      r.drawPixel(sx + (sy & 1), sy, p.ink);
    }
  }

  // 2. Outer cover fill, 12px left spine (crease + highlight groove), and 4px right page-edge stack.
  r.fillRect(x, y, w, h, p.bg);
  const int spineW = compact ? std::max(8, w / 11) : 12;
  const int pageEdgeW = compact ? 4 : 4;
  r.fillRect(x + 2, y + 2, spineW - 2, h - 4, p.ink);
  const int topBand = y + (compact ? 14 : 24);
  const int botBand = y + h - (compact ? 16 : 26);
  r.fillRect(x + 3, topBand, std::max(2, spineW - 4), 2, p.bg);
  r.fillRect(x + 3, botBand, std::max(2, spineW - 4), 2, p.bg);
  // Highlight groove + 1px crease
  r.fillRect(x + spineW, y + 2, 1, h - 4, p.bg);
  r.fillRect(x + spineW + 1, y + 2, 1, h - 4, p.ink);
  // Right 4px page-edge stack (2 crisp vertical hairline rules)
  const int edgeX = x + w - pageEdgeW;
  r.fillRect(edgeX, y + 2, pageEdgeW, h - 4, p.bg);
  r.fillRect(edgeX, y + 2, 1, h - 4, p.ink);
  r.fillRect(edgeX + 2, y + 3, 1, h - 6, p.ink);
  r.drawRect(x, y, w, h, 2, p.ink);

  // 3. Full-bleed 1-bit Bookworm geometric cover pattern (bookHash % 4)
  const int covX = x + spineW + 2;
  const int covY = y + 2;
  const int covW = std::max(12, edgeX - covX);
  const int covH = std::max(16, h - 4);
  const uint32_t pat = bookHash % 4u;
  if (pat == 0u) {
    // 0: Chunky Checkerboard (14x14 full, 9x9 compact)
    const int cellSz = compact ? 9 : 14;
    for (int py = 0; py < covH; py += cellSz) {
      for (int px = 0; px < covW; px += cellSz) {
        if (((px / cellSz) + (py / cellSz)) % 2 == 0) {
          r.fillRect(covX + px, covY + py, std::min(cellSz, covW - px), std::min(cellSz, covH - py), p.ink);
        }
      }
    }
  } else if (pat == 1u) {
    // 1: Thick 45-degree diagonal stripes (10px black / 10px white)
    const int stripe = compact ? 7 : 10;
    for (int py = 0; py < covH; ++py) {
      for (int px = 0; px < covW; ++px) {
        if (((px + py) / stripe) % 2 == 0) {
          r.drawPixel(covX + px, covY + py, p.ink);
        }
      }
    }
  } else if (pat == 2u) {
    // 2: Crisp Diamond Lattice (16px grid of intersecting 45deg lines + 5x5 diamond nodes)
    const int grid = compact ? 12 : 16;
    for (int py = 0; py < covH; ++py) {
      for (int px = 0; px < covW; ++px) {
        if (((px + py) % grid == 0) || ((px - py + covH * grid) % grid == 0)) {
          r.drawPixel(covX + px, covY + py, p.ink);
        }
      }
    }
    for (int ny = grid / 2; ny < covH; ny += grid) {
      for (int nx = grid / 2; nx < covW; nx += grid) {
        drawDiamond(r, covX + nx, covY + ny, compact ? 1 : 2, p.ink);
      }
    }
  } else {
    // 3: Editorial Bold Vertical Bars (8px black / 6px white) + solid header/footer bands
    const int barOn = compact ? 5 : 8;
    const int barOff = compact ? 4 : 6;
    const int period = barOn + barOff;
    for (int px = 0; px < covW; px += period) {
      r.fillRect(covX + px, covY, std::min(barOn, covW - px), covH, p.ink);
    }
    const int capH = compact ? 12 : 20;
    r.fillRect(covX, covY, covW, capH, p.ink);
    r.fillRect(covX, covY + covH - capH, covW, capH, p.ink);
  }

  // 4. Centered white inset title plate (margin=22px full, 10px compact; 2px outer + 1px inner border 3px inset).
  const int plateM = compact ? 10 : 22;
  const int plX = covX + plateM;
  const int plY = covY + (compact ? 16 : 36);
  const int plW = std::max(16, covW - 2 * plateM);
  const int plH = std::max(28, covH - (compact ? 32 : 72));
  r.fillRect(plX, plY, plW, plH, p.bg);
  r.drawRect(plX, plY, plW, plH, 2, p.ink);
  r.drawRect(plX + 3, plY + 3, std::max(4, plW - 6), std::max(4, plH - 6), 1, p.ink);

  const int innerPad = compact ? 6 : 10;
  const int twAvail = std::max(12, plW - 2 * innerPad);
  const int tLh = r.getLineHeight(fontTitle);
  const int sLh = r.getLineHeight(fontSmall);
  const char* safeTitle = (title && title[0] != '\0') ? title : "Untitled";
  int curY = plY + (compact ? 8 : 18);
  const auto tLines = r.wrappedText(fontTitle, safeTitle, twAvail, compact ? 2 : 3);
  for (const auto& ln : tLines) {
    if (curY + tLh > plY + plH - (compact ? 6 : 40)) break;
    const int lw = r.getTextWidth(fontTitle, ln.c_str(), EpdFontFamily::BOLD);
    r.drawText(fontTitle, plX + std::max(4, (plW - lw) / 2), curY, ln.c_str(), p.ink, EpdFontFamily::BOLD);
    curY += tLh;
  }

  if (!compact) {
    curY += 6;
    const int ruleW = std::max(24, plW / 2);
    r.fillRect(plX + (plW - ruleW) / 2, curY, ruleW, 1, p.ink);
    curY += 10;
    if (author && author[0] != '\0' && curY + sLh <= plY + plH - 12) {
      std::string aStr = author;
      if (r.getTextWidth(fontSmall, aStr.c_str(), EpdFontFamily::REGULAR) > twAvail) {
        while (aStr.size() > 3u &&
               r.getTextWidth(fontSmall, (aStr + "...").c_str(), EpdFontFamily::REGULAR) > twAvail) {
          aStr.pop_back();
        }
        aStr += "...";
      }
      const int aw = r.getTextWidth(fontSmall, aStr.c_str(), EpdFontFamily::REGULAR);
      r.drawText(fontSmall, plX + std::max(4, (plW - aw) / 2), curY, aStr.c_str(), p.ink, EpdFontFamily::REGULAR);
    }

    // 5. Status Ribbon / Badge (notched hanging bookmark ribbon for 0 < pct < 100, else NEW/DONE pill)
    if (progressPct > 0 && progressPct < 100) {
      const int ribX = edgeX - 24;
      const int ribY = y;
      const int ribW = 18;
      const int ribH = 34;
      for (int ry = 0; ry < ribH; ++ry) {
        const int notch = (ry >= ribH - 9) ? (ry - (ribH - 9)) : 0;
        if (notch == 0) {
          r.fillRect(ribX, ribY + ry, ribW, 1, p.ink);
        } else {
          const int sideW = std::max(1, (ribW / 2) - notch);
          r.fillRect(ribX, ribY + ry, sideW, 1, p.ink);
          r.fillRect(ribX + ribW - sideW, ribY + ry, sideW, 1, p.ink);
        }
      }
      r.drawRect(ribX, ribY, ribW, ribH - 9, 1, p.bg);
    } else if (badge && badge[0] != '\0') {
      const int bw = r.getTextWidth(fontSmall, badge, EpdFontFamily::BOLD);
      drawPillTag(r, fontSmall, edgeX - bw - 20, y + 6, badge, p.ink, p.bg, 6, 2);
    }
  }
}

// Shared 3D hardcover chrome (drop shadow, banded left spine, groove/crease, right page-edge stack,
// outer 2px border, and optional V-notched hanging bookmark ribbon) wrapped tightly around a cover rect.
inline void drawHardcoverChrome(const GfxRenderer& r, int fx, int fy, int fw, int fh, int spineW, int edgeW,
                                int shOff, bool drawRibbon, const Palette& p) {
  // 1. Offset bottom-right stippled drop shadow
  for (int sy = fy + shOff; sy < fy + fh + shOff; sy += 2) {
    for (int sx = fx + fw; sx < fx + fw + shOff; sx += 2) r.drawPixel(sx, sy, p.ink);
  }
  for (int sy = fy + fh; sy < fy + fh + shOff; ++sy) {
    for (int sx = fx + shOff; sx < fx + fw + shOff; sx += 2) r.drawPixel(sx + (sy & 1), sy, p.ink);
  }
  // 2. Dark banded left spine + highlight groove + crease
  r.fillRect(fx + 2, fy + 2, std::max(2, spineW - 2), fh - 4, p.ink);
  const int topBandY = fy + std::max(8, fh / 14);
  const int botBandY = fy + fh - std::max(10, fh / 13);
  r.fillRect(fx + 3, topBandY, std::max(2, spineW - 4), 2, p.bg);
  r.fillRect(fx + 3, botBandY, std::max(2, spineW - 4), 2, p.bg);
  r.fillRect(fx + spineW, fy + 2, 1, fh - 4, p.bg);
  r.fillRect(fx + spineW + 1, fy + 2, 1, fh - 4, p.ink);
  // 3. Right page-edge stack with vertical paper hairlines
  const int edgeX = fx + fw - edgeW;
  r.fillRect(edgeX, fy + 2, edgeW, fh - 4, p.bg);
  r.fillRect(edgeX, fy + 2, 1, fh - 4, p.ink);
  if (edgeW >= 4) r.fillRect(edgeX + 2, fy + 3, 1, fh - 6, p.ink);
  if (edgeW >= 6) r.fillRect(edgeX + 4, fy + 4, 1, fh - 8, p.ink);
  // 4. Crisp 2px outer border
  r.drawRect(fx, fy, fw, fh, 2, p.ink);
  // 5. Optional hanging V-notched bookmark ribbon (when 0 < progress < 100)
  if (drawRibbon && fw >= 90 && fh >= 120) {
    const int ribW = (fw >= 180) ? 18 : 14;
    const int ribH = (fh >= 250) ? 38 : 28;
    const int notchH = (fh >= 250) ? 9 : 7;
    const int ribX = edgeX - ribW - 6;
    const int ribY = fy - 1;
    for (int ry = 0; ry < ribH; ++ry) {
      const int notch = (ry >= ribH - notchH) ? (ry - (ribH - notchH)) : 0;
      if (notch == 0) {
        r.fillRect(ribX, ribY + ry, ribW, 1, p.ink);
      } else {
        const int sideW = std::max(1, (ribW / 2) - notch);
        r.fillRect(ribX, ribY + ry, sideW, 1, p.ink);
        r.fillRect(ribX + ribW - sideW, ribY + ry, sideW, 1, p.ink);
      }
    }
    r.drawRect(ribX + 1, ribY + 1, ribW - 2, ribH - notchH - 1, 1, p.bg);
  }
}

// Unified X4C Chrome design system shared across all menus & stock screens.
namespace chrome {

inline void drawHeader(const GfxRenderer& r, int width, const char* leftTag, const char* centerPillOrNull,
                       const char* rightText, bool showBattery, uint16_t battPct, const Palette& p,
                       int fontBold, int fontSmall) {
  drawStatusBar(r, width, leftTag, nullptr, centerPillOrNull, rightText, showBattery, battPct, p, fontBold,
                fontSmall);
}

inline void drawFooter(const GfxRenderer& r, int width, int height, int barH, const char* k0, const char* k1,
                       const char* k2, const char* k3, const Palette& p, int fontId) {
  const char* labels[4] = {k0, k1, k2, k3};
  drawFooterBar(r, width, height, barH, labels, p, fontId);
}

inline void drawMenuRow(const GfxRenderer& r, int x, int y, int w, int h, const char* idxStr, const char* title,
                        const char* subtitleOrNull, const char* rightBadgeOrNull, bool selected, const Palette& p,
                        int fontMain, int fontSmall) {
  const bool fg = selected ? p.bg : p.ink;
  const bool fill = selected ? p.ink : p.bg;
  r.fillRect(x, y, w, h, fill);
  if (!selected) {
    r.fillRect(x, y + h - 1, w, 1, p.ink);
  }
  const int smallLh = r.getLineHeight(fontSmall);
  const int mainLh = r.getLineHeight(fontMain);
  if (idxStr && idxStr[0] != '\0') {
    r.drawText(fontSmall, x + 10, y + (h - smallLh) / 2, idxStr, fg, EpdFontFamily::REGULAR);
  }
  int badgeReserve = 12;
  if (rightBadgeOrNull && rightBadgeOrNull[0] != '\0') {
    const int rw = r.getTextWidth(fontSmall, rightBadgeOrNull, EpdFontFamily::BOLD);
    badgeReserve = rw + 32;
    if (selected) {
      r.drawText(fontSmall, x + w - rw - 12, y + (h - smallLh) / 2, rightBadgeOrNull, fg, EpdFontFamily::BOLD);
    } else {
      drawPillTag(r, fontSmall, x + w - rw - 24, y + (h - smallLh - 4) / 2, rightBadgeOrNull, p.ink, p.bg, 6, 2);
    }
  }
  const int textX = x + 40;
  const int maxLabelW = std::max(24, w - 40 - badgeReserve);
  auto trunc = [&](const char* src, int fontId, EpdFontFamily::Style st) -> std::string {
    std::string s = src ? src : "";
    if (r.getTextWidth(fontId, s.c_str(), st) > maxLabelW) {
      while (s.size() > 3u && r.getTextWidth(fontId, (s + "...").c_str(), st) > maxLabelW) {
        s.pop_back();
      }
      s += "...";
    }
    return s;
  };
  const bool hasSub = (subtitleOrNull && subtitleOrNull[0] != '\0');
  const auto mStyle = selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  if (hasSub) {
    const int topY = y + std::max(3, (h - mainLh - smallLh - 2) / 2);
    const std::string tStr = trunc(title, fontMain, mStyle);
    const std::string sStr = trunc(subtitleOrNull, fontSmall, EpdFontFamily::REGULAR);
    r.drawText(fontMain, textX, topY, tStr.c_str(), fg, mStyle);
    r.drawText(fontSmall, textX, topY + mainLh + 2, sStr.c_str(), fg, EpdFontFamily::REGULAR);
  } else {
    const std::string tStr = trunc(title, fontMain, mStyle);
    r.drawText(fontMain, textX, y + (h - mainLh) / 2, tStr.c_str(), fg, mStyle);
  }
}

}  // namespace chrome

inline uint8_t computeActiveOmnibusPart(uint8_t finishedParts, uint8_t subCount, uint8_t progressPct) {
  return inkcards::computeActiveOmnibusPart(finishedParts, subCount, progressPct);
}

inline bool resolveOmnibusCoverPath(const char* sdBookPath, uint8_t activePart, char* outBuf, size_t outSize) {
  if (!outBuf || outSize == 0u) return false;
  outBuf[0] = '\0';
  if (!sdBookPath || sdBookPath[0] == '\0' || activePart == 0u || outSize < 48u) return false;
  const uint32_t bh = inkcards::BookLedger::computeBookHash(sdBookPath, "");
  if (bh == 0u) return false;
  const int n = std::snprintf(outBuf, outSize, "/inkcards/omni_covers/%08lx_p%u.bmp",
                              static_cast<unsigned long>(bh), static_cast<unsigned>(activePart));
  if (n <= 0 || static_cast<size_t>(n) >= outSize) {
    outBuf[0] = '\0';
    return false;
  }
  if (!Storage.exists(outBuf)) {
    outBuf[0] = '\0';
    return false;
  }
  return true;
}

}  // namespace x4c
