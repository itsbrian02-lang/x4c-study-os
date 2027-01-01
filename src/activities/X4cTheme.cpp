#include "X4cTheme.h"

#include <Bitmap.h>
#include <BookLedger.h>
#include <Epub.h>
#include <Epub/BookMetadataCache.h>
#include <HalStorage.h>
#include <Memory.h>
#include <MonogramUtil.h>
#include <ReadingUxUtil.h>
#include <Utf8Util.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
#include <esp_heap_caps.h>
#endif

#include "util/X4cStorage.h"

namespace x4c {

namespace {

std::atomic<uint32_t> g_partialRefreshes{0u};
std::atomic<uint32_t> g_fullRefreshes{0u};

std::string truncateToWidthUtf8(const GfxRenderer& r, int fontId, const char* src, int maxW,
                                 EpdFontFamily::Style style) {
  std::string s = src ? src : "";
  if (r.getTextWidth(fontId, s.c_str(), style) <= maxW) return s;
  while (!s.empty() && r.getTextWidth(fontId, (s + "...").c_str(), style) > maxW) {
    const size_t prev = s.size();
    inkcards::utf8PopBack(s);
    if (s.size() >= prev) break;
  }
  return s.empty() ? "..." : (s + "...");
}

}  // namespace

const char kVersionStr[] = "v2.6.3";
const char kVersionUpper[] = "v2.6.3";

void noteDisplayRefresh(bool full) {
  if (full) {
    g_fullRefreshes.fetch_add(1u, std::memory_order_relaxed);
  } else {
    g_partialRefreshes.fetch_add(1u, std::memory_order_relaxed);
  }
}

uint32_t partialRefreshCount() { return g_partialRefreshes.load(std::memory_order_relaxed); }
uint32_t fullRefreshCount() { return g_fullRefreshes.load(std::memory_order_relaxed); }

void drawBracketFrame(const GfxRenderer& r, int x, int y, int w, int h, int arm, int thick, bool ink) {
  if (w <= 0 || h <= 0 || arm <= 0 || thick <= 0) return;
  const int a = std::min(arm, std::min(w / 2, h / 2));
  const int t = std::min(thick, a);
  r.fillRect(x, y, a, t, ink);
  r.fillRect(x, y, t, a, ink);
  r.fillRect(x + w - a, y, a, t, ink);
  r.fillRect(x + w - t, y, t, a, ink);
  r.fillRect(x, y + h - t, a, t, ink);
  r.fillRect(x, y + h - a, t, a, ink);
  r.fillRect(x + w - a, y + h - t, a, t, ink);
  r.fillRect(x + w - t, y + h - a, t, a, ink);
}

void drawCardFrame(const GfxRenderer& r, int x, int y, int w, int h, const Palette& p, bool selected) {
  if (w <= 0 || h <= 0) return;
  r.fillRect(x, y, w, h, p.bg);
  r.drawRect(x, y, w, h, 1, p.ink);
  if (selected) {
    drawBracketFrame(r, x - 2, y - 2, w + 4, h + 4, 12, 3, p.ink);
  } else {
    drawBracketFrame(r, x, y, w, h, 10, 2, p.ink);
  }
}

void drawSegmentedBar(const GfxRenderer& r, int x, int y, int w, int h, uint32_t current, uint32_t total,
                      int segments, bool ink) {
  if (w <= 0 || h <= 0 || segments <= 0) return;
  const int gap = 3;
  const int totalGap = gap * (segments - 1);
  const int segW = (w - totalGap) / segments;
  if (segW < 3) {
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
    if (filled == 0) filled = 1;
    if (filled > segments) filled = segments;
  }
  for (int i = 0; i < segments; ++i) {
    const int sx = x + i * (segW + gap);
    if (i < filled) {
      r.fillRect(sx, y, segW, h, ink);
    } else {
      r.drawRect(sx, y + 2, segW, h - 4, 1, ink);
    }
  }
}

int drawPillTag(const GfxRenderer& r, int fontId, int x, int y, const char* text, bool ink, bool bg,
                int padX, int padY) {
  if (!text || text[0] == '\0') return 0;
  const int tw = r.getTextWidth(fontId, text, EpdFontFamily::BOLD);
  const int lh = r.getLineHeight(fontId);
  const int bw = tw + padX * 2;
  const int bh = lh + padY * 2;
  r.fillRect(x, y, bw, bh, ink);
  r.drawText(fontId, x + padX, y + padY, text, bg, EpdFontFamily::BOLD);
  return bw;
}

void drawBatteryGlyph(const GfxRenderer& r, int x, int y, uint16_t pct, bool ink) {
  // Compact 36x12 X4C shrinking-joint battery glyph (filter, shrinking body, roll stripes, lit ember, smoke curl).
  const bool bg = !ink;
  const int cy = y + 6;
  const uint16_t clamped = pct > 100u ? 100u : pct;
  r.fillRect(x, cy - 2, 7, 5, ink);
  r.fillRect(x + 2, cy - 1, 1, 3, bg);
  r.fillRect(x + 4, cy - 1, 1, 3, bg);
  r.fillRect(x + 7, cy - 3, 1, 7, bg);
  const int bodyLen = (clamped == 0u)
                          ? 2
                          : (clamped <= 10u ? 3 : (3 + ((static_cast<int>(clamped) - 10) * 21 + 45) / 90));
  const int bx = x + 8;
  for (int i = 0; i < bodyLen; ++i) {
    const int halfH = (i < 9) ? 2 : 3;
    r.fillRect(bx + i, cy - halfH, 1, halfH * 2 + 1, ink);
  }
  for (int i = 3; i < bodyLen - 1; i += 6) {
    r.fillRect(bx + i, cy - 1, 1, 1, bg);
    if (i + 1 < bodyLen) r.fillRect(bx + i + 1, cy, 1, 1, bg);
  }
  if (clamped > 0u) {
    const int tipX = bx + bodyLen;
    const int tipHalfH = (bodyLen > 9) ? 3 : 2;
    r.fillRect(tipX, cy - tipHalfH, 1, tipHalfH * 2 + 1, bg);
    r.fillRect(tipX + 1, cy - tipHalfH, 2, tipHalfH * 2 + 1, ink);
    r.fillRect(tipX + 3, cy - 1, 1, 3, ink);
    r.fillRect(tipX + 2, cy - tipHalfH - 2, 1, 1, ink);
    r.fillRect(tipX + 3, cy - tipHalfH - 3, 1, 1, ink);
    r.fillRect(tipX + 2, cy - tipHalfH - 5, 1, 1, ink);
  }
}

void drawHeroBatteryGlyph(const GfxRenderer& r, int cx, int cy, uint16_t pct, bool ink) {
  const bool bg = !ink;
  const uint16_t clamped = pct > 100u ? 100u : pct;
  constexpr int kTotalMaxW = 176;
  constexpr int kFilterW = 28;
  constexpr int kCollarW = 3;
  constexpr int kEmberReserve = 21;
  constexpr int kMaxBodyW = kTotalMaxW - kFilterW - kCollarW - kEmberReserve;

  const int rightEdge = cx + (kTotalMaxW / 2);
  const int filterX = rightEdge - kFilterW;
  const int bodyRight = filterX - kCollarW;

  r.fillRect(filterX, cy - 10, kFilterW, 20, ink);
  for (int i = 5; i < kFilterW - 4; i += 6) {
    r.fillRect(filterX + i, cy - 7, 2, 14, bg);
  }
  r.fillRect(bodyRight, cy - 12, kCollarW, 24, bg);

  const int bodyLen =
      (clamped == 0u) ? 10 : (clamped <= 10u ? 14 : (14 + ((static_cast<int>(clamped) - 10) * (kMaxBodyW - 14) + 45) / 90));
  const int bodyLeft = bodyRight - bodyLen;
  for (int i = 0; i < bodyLen; ++i) {
    const int halfH = 10 + ((bodyLen - 1 - i) * 3) / std::max(1, bodyLen);
    r.fillRect(bodyLeft + i, cy - halfH, 1, halfH * 2, ink);
  }
  for (int sx = bodyRight - 14; sx > bodyLeft + 4; sx -= 22) {
    for (int k = 0; k < 14; ++k) {
      const int px = sx - k / 2;
      const int py = (cy - 7) + k;
      if (px > bodyLeft + 1 && px < bodyRight - 1) r.fillRect(px, py, 2, 1, bg);
    }
  }
  for (int hx = bodyLeft + 4; hx < bodyRight - 2; hx += 6) {
    r.fillRect(hx, cy - 5, 2, 1, bg);
    r.fillRect(hx + 2, cy + 4, 2, 1, bg);
  }

  if (clamped > 0u) {
    const int tipHalfH = 13;
    const int ashGapX = bodyLeft - 3;
    const int emberX = ashGapX - 10;
    r.fillRect(ashGapX, cy - tipHalfH, 3, tipHalfH * 2, bg);
    r.fillRect(emberX, cy - (tipHalfH - 1), 10, (tipHalfH - 1) * 2, ink);
    r.fillRect(emberX + 1, cy - tipHalfH, 8, tipHalfH * 2, ink);
    r.fillRect(emberX - 3, cy - (tipHalfH - 4), 3, (tipHalfH - 4) * 2, ink);
    r.fillRect(emberX - 5, cy - (tipHalfH - 7), 2, (tipHalfH - 7) * 2, ink);
    r.fillRect(emberX + 2, cy - 5, 2, 2, bg);
    r.fillRect(emberX + 5, cy + 1, 2, 2, bg);
    r.fillRect(emberX + 1, cy + 5, 1, 2, bg);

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

bool formatHeaderClock(char* buf, size_t bufSize, bool use12Hour) {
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

void drawStatusBar(const GfxRenderer& r, int width, const char* leftBold, const char* leftMuted,
                   const char* centerBadge, const char* rightText, bool showBattery, uint16_t battPct,
                   const Palette& p, int fontBold, int fontSmall) {
  const int barMidY = (kHeaderH + 1) / 2;
  const int boldAsc = r.getFontAscenderSize(fontBold);
  const int smallAsc = r.getFontAscenderSize(fontSmall);
  const int boldY = std::max(2, barMidY - (boldAsc * 3) / 5);
  const int smallY = std::max(2, barMidY - (smallAsc * 3) / 5);
  int lx = kEdgeMargin;
  if (leftBold && leftBold[0] != '\0') {
    r.drawText(fontBold, lx, boldY, leftBold, p.ink, EpdFontFamily::BOLD);
    lx += r.getTextWidth(fontBold, leftBold, EpdFontFamily::BOLD) + 6;
  }
  if (leftMuted && leftMuted[0] != '\0') {
    r.drawText(fontSmall, lx, smallY, leftMuted, p.ink, EpdFontFamily::REGULAR);
    lx += r.getTextWidth(fontSmall, leftMuted, EpdFontFamily::REGULAR);
  }
  // Draw right cluster first so centerBadge and clock always respect both edges without overlap.
  int rx = width - kEdgeMargin;
  if (rightText && rightText[0] != '\0') {
    const int rw = r.getTextWidth(fontSmall, rightText, EpdFontFamily::REGULAR);
    rx -= rw;
    r.drawText(fontSmall, rx, smallY, rightText, p.ink, EpdFontFamily::REGULAR);
    rx -= 8;
  }
  if (showBattery) {
    rx -= 36;
    drawBatteryGlyph(r, rx, std::max(2, barMidY - 6), battPct, p.ink);
    rx -= 8;
  }
  const int minLeftX = lx + 10;
  const int maxRightX = rx - 10;
  int minClockX = minLeftX;
  if (centerBadge && centerBadge[0] != '\0') {
    const int tw = r.getTextWidth(fontSmall, centerBadge, EpdFontFamily::BOLD);
    const int pillW = tw + 14;
    const int pillH = r.getLineHeight(fontSmall) + 4;
    const int pillY = std::max(2, barMidY - pillH / 2);
    int bx = (width - pillW) / 2;
    if (bx < minLeftX) bx = minLeftX;
    if (bx + pillW > maxRightX) bx = maxRightX - pillW;
    if (bx >= minLeftX && bx + pillW <= maxRightX) {
      drawPillTag(r, fontSmall, bx, pillY, centerBadge, p.ink, p.bg, 7, 2);
      minClockX = bx + pillW + 10;
    }
  }
  char clkBuf[10];
  if (formatHeaderClock(clkBuf, sizeof(clkBuf), false)) {
    const int cw = r.getTextWidth(fontSmall, clkBuf, EpdFontFamily::REGULAR);
    const bool hasRight = (rightText && rightText[0] != '\0') || showBattery;
    const int reserve = cw + (hasRight ? 9 : 0);
    if (rx - reserve >= minClockX) {
      if (hasRight) {
        const int sepX = rx + 2;
        const int sepY = std::max(2, barMidY - 5);
        r.fillRect(sepX, sepY, 1, 10, p.ink);
        rx -= 8;
      }
      rx -= cw;
      r.drawText(fontSmall, rx, smallY, clkBuf, p.ink, EpdFontFamily::REGULAR);
    }
  }
  r.fillRect(0, kHeaderH - 1, width, 1, p.ink);
}

void drawIndexRow(const GfxRenderer& r, int x, int y, int w, int h, int indexNum, const char* label,
                  const char* rightBadge, bool selected, const Palette& p, int fontMain, int fontSmall) {
  const bool fg = selected ? p.bg : p.ink;
  const bool fill = selected ? p.ink : p.bg;
  r.fillRect(x, y, w, h, fill);
  if (!selected) r.fillRect(x, y + h - 1, w, 1, p.ink);

  char idxBuf[8];
  const int shown = indexNum < 0 ? 0 : (indexNum > 99 ? 99 : indexNum);
  std::snprintf(idxBuf, sizeof(idxBuf), "%02d", shown);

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
    const std::string shownLabel = truncateToWidthUtf8(r, fontMain, label, maxLabelW, style);
    r.drawText(fontMain, x + 40, y + (h - mainLh) / 2, shownLabel.c_str(), fg, style);
  }
}

void drawFooterBar(const GfxRenderer& r, int width, int height, int barH, const char* const labels[4],
                   const Palette& p, int fontId) {
  const int fy = height - barH;
  r.fillRect(0, fy, width, barH, p.bg);
  r.fillRect(0, fy, width, 1, p.ink);
  const int cellW = width / 4;
  const int lh = r.getLineHeight(fontId);
  for (int i = 0; i < 4; ++i) {
    if (i > 0) r.fillRect(i * cellW, fy + 10, 1, std::max(4, barH - 20), p.ink);
    const char* lbl = labels[i];
    if (!lbl || lbl[0] == '\0') continue;
    const int lw = r.getTextWidth(fontId, lbl, EpdFontFamily::BOLD);
    r.drawText(fontId, i * cellW + (cellW - lw) / 2, fy + (barH - lh) / 2, lbl, p.ink, EpdFontFamily::BOLD);
  }
}

void drawCircularGoalRing(const GfxRenderer& r, int cx, int cy, int outerR, int strokeW, uint32_t currentMin,
                          uint32_t goalMin, const Palette& p, int fontId) {
  if (outerR < 20 || strokeW < 2) return;
  const int innerR = std::max(6, outerR - strokeW);
  const int outerR2 = outerR * outerR;
  const int innerR2 = innerR * innerR;
  const int trackOuterR = outerR - (strokeW / 2);
  const int trackInnerR = std::max(1, trackOuterR - 1);
  const int trackOuterR2 = trackOuterR * trackOuterR;
  const int trackInnerR2 = trackInnerR * trackInnerR;

  const bool met = (goalMin > 0u && currentMin >= goalMin);
  const float frac =
      (goalMin == 0u) ? 0.0f : (met ? 1.0f : static_cast<float>(currentMin) / static_cast<float>(goalMin));
  constexpr float kTwoPi = 6.2831853f;
  constexpr float kHalfPi = 1.5707963f;
  const float sweep = kTwoPi * frac;

  // Pixel-accurate uniform-stroke annular fill (zero stepped/moiré radial line artifacts).
  for (int dy = -outerR; dy <= outerR; ++dy) {
    for (int dx = -outerR; dx <= outerR; ++dx) {
      const int d2 = dx * dx + dy * dy;
      if (d2 > outerR2) continue;
      if (d2 >= innerR2 && frac > 0.0f) {
        if (met) {
          r.drawPixel(cx + dx, cy + dy, p.ink);
          continue;
        }
        float ang = std::atan2(static_cast<float>(dy), static_cast<float>(dx)) + kHalfPi;
        if (ang < 0.0f) ang += kTwoPi;
        if (ang <= sweep) {
          r.drawPixel(cx + dx, cy + dy, p.ink);
          continue;
        }
      }
      // Thin uniform 1px track across the remaining unfilled arc.
      if (d2 <= trackOuterR2 && d2 >= trackInnerR2) {
        r.drawPixel(cx + dx, cy + dy, p.ink);
      }
    }
  }

  const std::string txt = met ? std::string("DONE") : (std::to_string(currentMin) + "/" + std::to_string(goalMin) + "m");
  const int tw = r.getTextWidth(fontId, txt.c_str(), EpdFontFamily::BOLD);
  const int lh = r.getLineHeight(fontId);
  if (met) {
    r.drawLine(cx - 5, cy - 22, cx - 1, cy - 18, 2, p.ink);
    r.drawLine(cx - 1, cy - 18, cx + 6, cy - 26, 2, p.ink);
    r.drawText(fontId, cx - tw / 2, cy - 15, txt.c_str(), p.ink, EpdFontFamily::BOLD);
    const std::string sub = std::to_string(currentMin) + "/" + std::to_string(goalMin) + "m";
    const int sw = r.getTextWidth(fontId, sub.c_str(), EpdFontFamily::REGULAR);
    r.drawText(fontId, cx - sw / 2, cy + 2, sub.c_str(), p.ink, EpdFontFamily::REGULAR);
  } else {
    r.drawText(fontId, cx - tw / 2, cy - lh / 2, txt.c_str(), p.ink, EpdFontFamily::BOLD);
  }
}

void drawPulsePair(const GfxRenderer& r, int x, int y, int w, int h, const char* leftLbl, uint32_t leftStreak,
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
    const int colW = (boxW - 16) / 7;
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

void drawSleepModalStrip(const GfxRenderer& r, int fontTitle, int fontSub, const char* message, const Palette& p) {
  const int sw = r.getScreenWidth();
  const int sh = r.getScreenHeight();
  const int stripH = 112;
  const int sy = (sh - stripH) / 2;
  r.fillRect(0, sy, sw, stripH, p.bg);
  r.fillRect(0, sy, sw, 2, p.ink);
  r.fillRect(0, sy + 5, sw, 1, p.ink);
  r.fillRect(0, sy + stripH - 6, sw, 1, p.ink);
  r.fillRect(0, sy + stripH - 2, sw, 2, p.ink);
  drawBracketFrame(r, kEdgeMargin, sy + 14, sw - 2 * kEdgeMargin, stripH - 28, 8, 2, p.ink);
  r.drawCenteredText(fontSub, sy + 24, "X4C // STANDBY", p.ink, EpdFontFamily::REGULAR);
  r.drawCenteredText(fontTitle, sy + 48, (message && message[0] != '\0') ? message : "ENTERING SLEEP", p.ink,
                     EpdFontFamily::BOLD);
  const int dotW = 6;
  const int startX = (sw - 3 * dotW - 2 * 10) / 2;
  for (int i = 0; i < 3; ++i) r.fillRect(startX + i * (dotW + 10), sy + stripH - 24, dotW, 3, p.ink);
  r.displayBuffer();
}

void drawDiamond(const GfxRenderer& r, int cx, int cy, int halfSize, bool ink) {
  if (halfSize <= 0) return;
  for (int dy = -halfSize; dy <= halfSize; ++dy) {
    const int span = halfSize - std::abs(dy);
    r.fillRect(cx - span, cy + dy, span * 2 + 1, 1, ink);
  }
}

void drawHomeFooterBar(const GfxRenderer& r, int width, int height, int barH, const char* const labels[4],
                       const Palette& p, int fontId, bool boldFirst) {
  const int fy = height - barH;
  r.fillRect(0, fy, width, barH, p.bg);
  r.fillRect(0, fy, width, 2, p.ink);
  const int lh = r.getLineHeight(fontId);
  const int ty = fy + 2 + (barH - 2 - lh) / 2;
  const int dotY = fy + 2 + (barH - 2) / 2;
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

void formatArticleStrippedMonogram(const std::string& title, char out[3]) {
  inkcards::formatArticleStrippedMonogram(title, out);
}

void drawHomeIcon(const GfxRenderer& r, int iconId, int x, int y, bool fg, bool bg) {
  switch (iconId) {
    case 0:  // 01 BOOKS (row of upright books)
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
    case 1:  // 02 NEWS (folded broadsheet newspaper)
      r.drawRect(x + 2, y + 2, 20, 20, 2, fg);
      r.fillRect(x + 4, y + 4, 16, 4, fg);
      r.fillRect(x + 4, y + 10, 7, 2, fg);
      r.fillRect(x + 4, y + 14, 7, 1, fg);
      r.fillRect(x + 4, y + 17, 5, 1, fg);
      r.fillRect(x + 13, y + 10, 7, 5, fg);
      r.fillRect(x + 13, y + 17, 7, 1, fg);
      break;
    case 2:  // 03 STUDY (stacked flashcards)
      r.drawRect(x + 6, y + 2, 15, 15, 1, fg);
      r.fillRect(x + 3, y + 6, 15, 15, bg);
      r.drawRect(x + 3, y + 6, 15, 15, 2, fg);
      r.drawLine(x + 6, y + 14, x + 9, y + 17, 2, fg);
      r.drawLine(x + 9, y + 17, x + 15, y + 10, 2, fg);
      break;
    case 3:  // 04 STATS (bar chart)
      r.fillRect(x + 2, y + 20, 20, 2, fg);
      r.fillRect(x + 2, y + 2, 2, 18, fg);
      r.fillRect(x + 6, y + 12, 3, 8, fg);
      r.fillRect(x + 11, y + 7, 3, 13, fg);
      r.fillRect(x + 16, y + 3, 3, 17, fg);
      break;
    default: {  // 05 SYSTEM (gear)
      const int cx = x + 12;
      const int cy = y + 12;
      r.fillRect(cx - 2, y + 1, 4, 4, fg);
      r.fillRect(cx - 2, y + 19, 4, 4, fg);
      r.fillRect(x + 1, cy - 2, 4, 4, fg);
      r.fillRect(x + 19, cy - 2, 4, 4, fg);
      r.fillRect(x + 4, y + 4, 4, 4, fg);
      r.fillRect(x + 16, y + 4, 4, 4, fg);
      r.fillRect(x + 4, y + 16, 4, 4, fg);
      r.fillRect(x + 16, y + 16, 4, 4, fg);
      r.fillRect(cx - 7, cy - 5, 14, 10, fg);
      r.fillRect(cx - 5, cy - 7, 10, 14, fg);
      r.fillRect(cx - 3, cy - 3, 6, 6, bg);
      break;
    }
  }
}

void drawHardcoverChrome(const GfxRenderer& r, int fx, int fy, int fw, int fh, int spineW, int edgeW, int shOff,
                         bool drawRibbon, const Palette& p) {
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
  // 5. Optional hanging V-notched bookmark ribbon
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

void drawHardcoverBook(const GfxRenderer& r, int x, int y, int w, int h, const char* title, const char* author,
                       const char* badge, uint32_t bookHash, const Palette& p, int fontTitle, int fontSmall,
                       bool compact, int progressPct) {
  if (w < 40 || h < 56) return;
  const int shOff = compact ? 4 : 5;
  const int spineW = compact ? std::max(8, w / 11) : 12;
  const int pageEdgeW = 4;
  const int edgeX = x + w - pageEdgeW;
  const int covX = x + spineW + 2;
  const int covY = y + 2;
  const int covW = std::max(12, edgeX - covX);
  const int covH = std::max(16, h - 4);

  r.fillRect(x, y, w, h, p.bg);

  // Full-bleed 1-bit geometric cover pattern (bookHash % 4)
  const uint32_t pat = bookHash % 4u;
  if (pat == 0u) {
    const int cellSz = compact ? 9 : 14;
    for (int py = 0; py < covH; py += cellSz) {
      for (int px = 0; px < covW; px += cellSz) {
        if (((px / cellSz) + (py / cellSz)) % 2 == 0) {
          r.fillRect(covX + px, covY + py, std::min(cellSz, covW - px), std::min(cellSz, covH - py), p.ink);
        }
      }
    }
  } else if (pat == 1u) {
    const int stripe = compact ? 7 : 10;
    for (int py = 0; py < covH; ++py) {
      for (int px = 0; px < covW; ++px) {
        if (((px + py) / stripe) % 2 == 0) r.drawPixel(covX + px, covY + py, p.ink);
      }
    }
  } else if (pat == 2u) {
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

  // Centered inset title plate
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
      const std::string aStr = truncateToWidthUtf8(r, fontSmall, author, twAvail, EpdFontFamily::REGULAR);
      const int aw = r.getTextWidth(fontSmall, aStr.c_str(), EpdFontFamily::REGULAR);
      r.drawText(fontSmall, plX + std::max(4, (plW - aw) / 2), curY, aStr.c_str(), p.ink, EpdFontFamily::REGULAR);
      curY += sLh + 6;
    }
    if (h >= 120 && curY + 34 <= plY + plH - 8) {
      const uint8_t iconIdx = selectBookIconIndex(safeTitle, author, bookHash);
      drawBookCoverEmblem(r, bookHash, 0u, iconIdx, plX + plW / 2, curY + 16, plW >= 96, 0.0f, p.ink, false);
    }
  }

  const bool showRibbon = (!compact && progressPct > 0 && progressPct < 100);
  drawHardcoverChrome(r, x, y, w, h, spineW, pageEdgeW, shOff, showRibbon, p);

  if (!compact && !showRibbon && badge && badge[0] != '\0') {
    const int bw = r.getTextWidth(fontSmall, badge, EpdFontFamily::BOLD);
    drawPillTag(r, fontSmall, edgeX - bw - 20, y + 6, badge, p.ink, p.bg, 6, 2);
  }
}

namespace chrome {

void drawHeader(const GfxRenderer& r, int width, const char* leftTag, const char* centerPillOrNull,
                const char* rightText, bool showBattery, uint16_t battPct, const Palette& p, int fontBold,
                int fontSmall) {
  drawStatusBar(r, width, leftTag, nullptr, centerPillOrNull, rightText, showBattery, battPct, p, fontBold,
                fontSmall);
}

void drawFooter(const GfxRenderer& r, int width, int height, int barH, const char* k0, const char* k1,
                const char* k2, const char* k3, const Palette& p, int fontId) {
  const char* labels[4] = {k0, k1, k2, k3};
  drawFooterBar(r, width, height, barH, labels, p, fontId);
}

void drawMenuRow(const GfxRenderer& r, int x, int y, int w, int h, const char* idxStr, const char* title,
                 const char* subtitleOrNull, const char* rightBadgeOrNull, bool selected, const Palette& p,
                 int fontMain, int fontSmall) {
  const bool fg = selected ? p.bg : p.ink;
  const bool fill = selected ? p.ink : p.bg;
  r.fillRect(x, y, w, h, fill);
  if (!selected) r.fillRect(x, y + h - 1, w, 1, p.ink);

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
  const bool hasSub = (subtitleOrNull && subtitleOrNull[0] != '\0');
  const auto mStyle = selected ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  if (hasSub) {
    const int topY = y + std::max(3, (h - mainLh - smallLh - 2) / 2);
    const std::string tStr = truncateToWidthUtf8(r, fontMain, title, maxLabelW, mStyle);
    const std::string sStr = truncateToWidthUtf8(r, fontSmall, subtitleOrNull, maxLabelW, EpdFontFamily::REGULAR);
    r.drawText(fontMain, textX, topY, tStr.c_str(), fg, mStyle);
    r.drawText(fontSmall, textX, topY + mainLh + 2, sStr.c_str(), fg, EpdFontFamily::REGULAR);
  } else {
    const std::string tStr = truncateToWidthUtf8(r, fontMain, title, maxLabelW, mStyle);
    r.drawText(fontMain, textX, y + (h - mainLh) / 2, tStr.c_str(), fg, mStyle);
  }
}

}  // namespace chrome

uint8_t computeActiveOmnibusPart(uint8_t finishedParts, uint8_t subCount, uint8_t progressPct) {
  return inkcards::computeActiveOmnibusPart(finishedParts, subCount, progressPct);
}

namespace {

void splitBreaksLine(const std::string& rawLine, std::string& outTitle, int16_t& outSpine) {
  outSpine = -1;
  size_t s = 0u;
  while (s < rawLine.size() && (rawLine[s] == ' ' || rawLine[s] == '\t' || rawLine[s] == '\r')) ++s;
  size_t e = rawLine.size();
  while (e > s && (rawLine[e - 1u] == ' ' || rawLine[e - 1u] == '\t' || rawLine[e - 1u] == '\r')) --e;
  const std::string trimmed = rawLine.substr(s, e - s);
  const size_t pipe = trimmed.rfind('|');
  if (pipe != std::string::npos && pipe + 1u < trimmed.size()) {
    bool allDigits = true;
    for (size_t i = pipe + 1u; i < trimmed.size(); ++i) {
      if (trimmed[i] < '0' || trimmed[i] > '9') {
        allDigits = false;
        break;
      }
    }
    if (allDigits) {
      char* endPtr = nullptr;
      const long val = std::strtol(trimmed.c_str() + pipe + 1u, &endPtr, 10);
      if (endPtr != trimmed.c_str() + pipe + 1u && val >= 0 && val <= 32767) {
        outSpine = static_cast<int16_t>(val);
        size_t te = pipe;
        while (te > 0u && (trimmed[te - 1u] == ' ' || trimmed[te - 1u] == '\t')) --te;
        outTitle = trimmed.substr(0u, te);
        return;
      }
    }
  }
  outTitle = trimmed;
}

struct CachedOmnibusBreaks {
  uint32_t bookHash = 0u;
  uint8_t subCount = 0u;
  bool tocResolved = false;
  bool byteBoundsResolved = false;
  uint32_t totalBookBytes = 0u;
  std::vector<std::string> titles;
  int16_t spines[inkcards::kMaxOmnibusSubBooks] = {};
  uint32_t partStartBytes[inkcards::kMaxOmnibusSubBooks] = {};
  uint32_t partEndBytes[inkcards::kMaxOmnibusSubBooks] = {};
};

std::vector<CachedOmnibusBreaks>& omnibusBreaksCache() {
  static std::vector<CachedOmnibusBreaks> cache;
  return cache;
}

bool hasAnyPositiveBreakSpine(const int16_t spines[inkcards::kMaxOmnibusSubBooks], uint8_t subCount) {
  const uint8_t limit =
      subCount > inkcards::kMaxOmnibusSubBooks ? inkcards::kMaxOmnibusSubBooks : subCount;
  for (uint8_t k = 1u; k < limit; ++k) {
    if (spines[k] > 0) return true;
  }
  return false;
}

}  // namespace

uint8_t loadOmnibusBreaks(uint32_t bookHash, std::vector<std::string>& outTitles,
                          int16_t outSpines[inkcards::kMaxOmnibusSubBooks]) {
  outTitles.clear();
  for (uint8_t i = 0u; i < inkcards::kMaxOmnibusSubBooks; ++i) outSpines[i] = -1;
  if (bookHash == 0u) return 0u;
  char path[64] = {};
  const int pn = std::snprintf(path, sizeof(path), "/inkcards/omnibus/%08lx.breaks",
                               static_cast<unsigned long>(bookHash));
  if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(path) || !Storage.exists(path)) return 0u;

  HalFile f;
  if (!Storage.openFileForRead("OMNI", path, f) || !f) {
    x4c::safeClose(f);
    return 0u;
  }

  std::string lineBuf;
  int lineIdx = 0;
  uint8_t subCount = 0u;
  char chunk[128] = {};
  int got = 0;

  auto flushLine = [&]() -> bool {
    if (lineIdx == 0) {
      char* end = nullptr;
      const long val = std::strtol(lineBuf.c_str(), &end, 10);
      if (end == lineBuf.c_str() || val < 2) return false;
      subCount = static_cast<uint8_t>(val > static_cast<long>(inkcards::kMaxOmnibusSubBooks)
                                          ? inkcards::kMaxOmnibusSubBooks
                                          : val);
      outTitles.resize(static_cast<size_t>(subCount));
    } else if (lineIdx <= static_cast<int>(subCount)) {
      std::string title;
      int16_t sp = -1;
      splitBreaksLine(lineBuf, title, sp);
      outTitles[static_cast<size_t>(lineIdx - 1)] = std::move(title);
      outSpines[lineIdx - 1] = sp;
    }
    lineBuf.clear();
    ++lineIdx;
    return true;
  };

  while ((got = f.read(chunk, sizeof(chunk))) > 0) {
    for (int i = 0; i < got; ++i) {
      const char ch = chunk[i];
      if (ch == '\r') continue;
      if (ch == '\n') {
        if (!flushLine()) {
          x4c::safeClose(f);
          outTitles.clear();
          return 0u;
        }
        if (lineIdx > static_cast<int>(subCount)) {
          x4c::safeClose(f);
          return subCount;
        }
        continue;
      }
      if (lineBuf.size() < 120u) lineBuf.push_back(ch);
    }
  }
  x4c::safeClose(f);
  if (!lineBuf.empty() && (subCount == 0u || lineIdx <= static_cast<int>(subCount))) {
    if (!flushLine()) {
      outTitles.clear();
      return 0u;
    }
  }
  return subCount;
}

uint8_t loadOmnibusMeta(uint32_t bookHash, uint8_t activePart, std::string& outTitle) {
  if (bookHash == 0u) return 0u;
  char path[64] = {};
  const int pn = std::snprintf(path, sizeof(path), "/inkcards/omnibus/%08lx.breaks",
                               static_cast<unsigned long>(bookHash));
  if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(path) || !Storage.exists(path)) return 0u;

  HalFile f;
  if (!Storage.openFileForRead("OMNI", path, f) || !f) {
    x4c::safeClose(f);
    return 0u;
  }

  std::string line0;
  std::string partBuf;
  int lineIdx = 0;
  uint8_t subCount = 0u;
  uint8_t targetPart = 0u;
  bool done = false;
  char chunk[128] = {};
  int got = 0;

  auto finishLine0 = [&]() -> bool {
    char* end = nullptr;
    const long val = std::strtol(line0.c_str(), &end, 10);
    if (end == line0.c_str() || val < 2) return false;
    subCount = static_cast<uint8_t>(val > static_cast<long>(inkcards::kMaxOmnibusSubBooks)
                                        ? inkcards::kMaxOmnibusSubBooks
                                        : val);
    targetPart = (activePart > subCount) ? subCount : activePart;
    return true;
  };

  while (!done && (got = f.read(chunk, sizeof(chunk))) > 0) {
    for (int i = 0; i < got; ++i) {
      const char ch = chunk[i];
      if (ch == '\r') continue;
      if (ch == '\n') {
        if (lineIdx == 0) {
          if (!finishLine0()) {
            x4c::safeClose(f);
            return 0u;
          }
          if (activePart == 0u) {
            done = true;
            break;
          }
        } else if (lineIdx == static_cast<int>(targetPart)) {
          done = true;
          break;
        }
        ++lineIdx;
        continue;
      }
      if (lineIdx == 0) {
        if (line0.size() < 16u) line0.push_back(ch);
      } else if (activePart != 0u && lineIdx == static_cast<int>(targetPart)) {
        if (partBuf.size() < 120u) partBuf.push_back(ch);
      }
    }
  }
  x4c::safeClose(f);

  if (lineIdx == 0 && subCount == 0u && !finishLine0()) return 0u;

  if (!partBuf.empty()) {
    std::string cleanTitle;
    int16_t unusedSpine = -1;
    splitBreaksLine(partBuf, cleanTitle, unusedSpine);
    if (!cleanTitle.empty()) outTitle = std::move(cleanTitle);
  }
  return subCount;
}

uint8_t resolveOmnibusActivePart(uint32_t bookHash, const std::string& bookPath, int currentSpine,
                                 uint8_t progressPct, uint8_t finishedParts, uint8_t subCount,
                                 uint8_t* outResolvedDone, std::string* outPartTitle) {
  auto& cache = omnibusBreaksCache();
  CachedOmnibusBreaks* entry = nullptr;
  for (auto& c : cache) {
    if (c.bookHash == bookHash) {
      entry = &c;
      break;
    }
  }
  if (entry == nullptr) {
    CachedOmnibusBreaks fresh;
    fresh.bookHash = bookHash;
    fresh.subCount = loadOmnibusBreaks(bookHash, fresh.titles, fresh.spines);
    if (hasAnyPositiveBreakSpine(fresh.spines, fresh.subCount)) {
      fresh.tocResolved = true;
    }
    if (cache.size() >= 16u) cache.erase(cache.begin());
    cache.push_back(std::move(fresh));
    entry = &cache.back();
  }

  const uint8_t effSub = entry->subCount >= 2u ? entry->subCount : subCount;
  if (effSub < 2u) {
    if (outResolvedDone != nullptr) *outResolvedDone = finishedParts;
    return 0u;
  }

  if (!entry->tocResolved && entry->subCount >= 2u && !bookPath.empty()) {
    if (!hasAnyPositiveBreakSpine(entry->spines, entry->subCount)) {
      BookMetadataCache meta(Epub::findCachePath(bookPath, "/.crosspoint"));
      if (meta.load()) {
        const int tocN = meta.getTocCount();
        if (tocN > 0) {
          std::vector<inkcards::OmnibusTocItem> tocItems;
          tocItems.reserve(static_cast<size_t>(std::min(tocN, 512)));
          for (int ti = 0; ti < tocN && ti < 512; ++ti) {
            const auto te = meta.getTocEntry(ti);
            tocItems.push_back(inkcards::OmnibusTocItem{te.title, te.spineIndex});
          }
          (void)inkcards::matchOmnibusTocSpines(entry->titles, entry->subCount, tocItems, entry->spines);
        }
        entry->tocResolved = true;
      }
    } else {
      entry->tocResolved = true;
    }
  }

  uint8_t resolvedDone = finishedParts;
  uint8_t activePart = 0u;
  if (!inkcards::resolveOmnibusPositionFromSpines(currentSpine, entry->spines, effSub, progressPct,
                                                  resolvedDone, activePart)) {
    activePart = inkcards::computeActiveOmnibusPart(finishedParts, effSub, progressPct);
    resolvedDone = progressPct >= 99u
                       ? effSub
                       : static_cast<uint8_t>((static_cast<uint32_t>(progressPct) * effSub) / 100u);
  }
  if (outResolvedDone != nullptr) *outResolvedDone = resolvedDone;
  if (outPartTitle != nullptr && activePart >= 1u &&
      static_cast<size_t>(activePart - 1u) < entry->titles.size() &&
      !entry->titles[static_cast<size_t>(activePart - 1u)].empty()) {
    *outPartTitle = entry->titles[static_cast<size_t>(activePart - 1u)];
  }
  return activePart;
}

bool resolveOmnibusVolumeInfo(uint32_t bookHash, const std::string& bookPath, int currentSpine,
                              float spineFraction, uint8_t progressPct, uint8_t finishedParts,
                              uint8_t subCount, OmnibusVolumeInfo& outInfo) {
  outInfo = OmnibusVolumeInfo{};
  outInfo.activePart = resolveOmnibusActivePart(bookHash, bookPath, currentSpine, progressPct, finishedParts,
                                                subCount, &outInfo.resolvedDone, &outInfo.partTitle);
  auto& cache = omnibusBreaksCache();
  CachedOmnibusBreaks* entry = nullptr;
  for (auto& c : cache) {
    if (c.bookHash == bookHash) {
      entry = &c;
      break;
    }
  }
  const uint8_t effSub = (entry != nullptr && entry->subCount >= 2u) ? entry->subCount : subCount;
  outInfo.subCount = effSub;
  if (effSub < 2u || outInfo.activePart == 0u) return false;

  if (entry != nullptr && !entry->byteBoundsResolved && hasAnyPositiveBreakSpine(entry->spines, effSub) &&
      !bookPath.empty()) {
    BookMetadataCache meta(Epub::findCachePath(bookPath, "/.crosspoint"));
    if (meta.load()) {
      const int spCount = meta.getSpineCount();
      if (spCount > 0) {
        const uint32_t totalBytes = meta.getCumulativeSize(spCount - 1);
        entry->totalBookBytes = totalBytes;
        for (uint8_t i = 0u; i < effSub && i < inkcards::kMaxOmnibusSubBooks; ++i) {
          const int16_t sIdx = entry->spines[i];
          const uint32_t st = (sIdx > 0 && sIdx < spCount) ? meta.getCumulativeSize(sIdx - 1) : 0u;
          uint32_t en = totalBytes;
          if (static_cast<uint8_t>(i + 1u) < effSub &&
              static_cast<uint8_t>(i + 1u) < inkcards::kMaxOmnibusSubBooks) {
            const int16_t nextSp = entry->spines[i + 1u];
            if (nextSp > 0 && nextSp < spCount) {
              en = meta.getCumulativeSize(nextSp - 1);
            }
          }
          entry->partStartBytes[i] = st;
          entry->partEndBytes[i] = (en > st) ? en : st;
        }
        entry->byteBoundsResolved = true;
      }
    }
  }

  const uint8_t partIdx = static_cast<uint8_t>(outInfo.activePart - 1u);
  bool computed = false;
  if (entry != nullptr && entry->byteBoundsResolved && currentSpine >= 0 &&
      partIdx < inkcards::kMaxOmnibusSubBooks &&
      entry->partEndBytes[partIdx] > entry->partStartBytes[partIdx] && !bookPath.empty()) {
    BookMetadataCache meta(Epub::findCachePath(bookPath, "/.crosspoint"));
    if (meta.load() && currentSpine < meta.getSpineCount()) {
      const uint32_t spStart = (currentSpine > 0) ? meta.getCumulativeSize(currentSpine - 1) : 0u;
      const uint32_t spEnd = meta.getCumulativeSize(currentSpine);
      outInfo.partStartBytes = entry->partStartBytes[partIdx];
      outInfo.partEndBytes = entry->partEndBytes[partIdx];
      computed = inkcards::computeOmnibusPartProgress(spStart, spEnd, spineFraction,
                                                      outInfo.partStartBytes, outInfo.partEndBytes,
                                                      outInfo.partBp, outInfo.partPct);
    }
  }

  if (!computed) {
    const int slice = static_cast<int>(progressPct) * static_cast<int>(effSub) -
                      static_cast<int>(partIdx) * 100;
    const int clamped = std::max(0, std::min(100, slice));
    outInfo.partPct = static_cast<uint8_t>(clamped);
    outInfo.partBp = static_cast<uint16_t>(clamped * 100);
    if (entry != nullptr && entry->byteBoundsResolved && partIdx < inkcards::kMaxOmnibusSubBooks) {
      outInfo.partStartBytes = entry->partStartBytes[partIdx];
      outInfo.partEndBytes = entry->partEndBytes[partIdx];
    }
  }
  return true;
}

uint32_t computeOmnibusPartHash(uint32_t parentHash, uint8_t part) {
  if (parentHash == 0u || part == 0u) return 0u;
  char key[32] = {};
  std::snprintf(key, sizeof(key), "#omni:%08lx:p%u",
                static_cast<unsigned long>(parentHash), static_cast<unsigned>(part));
  return inkcards::BookLedger::computeBookHash(key, "");
}

namespace {

#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
struct CachedPlate {
  std::string path;
  uint8_t* data = nullptr;
  uint32_t size = 0u;
};

constexpr size_t kMaxCachedPlates = 42u;
std::vector<CachedPlate>& plateCache() {
  static std::vector<CachedPlate> cache;
  return cache;
}

constexpr uint32_t kBookIconsAtlasBytes = 5248u;  // 16 * (200 B 40x40 + 128 B 32x32)
uint8_t* g_bookIconsAtlas = nullptr;
bool g_bookIconsAtlasTried = false;

void warmBookIconsAtlas() {
  if (g_bookIconsAtlasTried) return;
  g_bookIconsAtlasTried = true;
  HalFile f;
  if (Storage.openFileForRead("X4C", "/screensavers/book_icons.bin", f) && f &&
      f.size() == kBookIconsAtlasBytes) {
    auto* buf = static_cast<uint8_t*>(
        heap_caps_malloc(kBookIconsAtlasBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (buf != nullptr) {
      if (f.read(buf, kBookIconsAtlasBytes) == static_cast<int>(kBookIconsAtlasBytes)) {
        g_bookIconsAtlas = buf;
      } else {
        heap_caps_free(buf);
      }
    }
  }
  x4c::safeClose(f);
}

constexpr uint32_t kBookIconBlobBytes = 328u;  // 200 B (40x40) + 128 B (32x32)
constexpr size_t kMaxCachedBookIcons = 128u;

struct CachedBookIcon {
  uint32_t bookHash = 0u;
  uint8_t omniPart = 0u;
  uint8_t* data = nullptr;  // nullptr => negative-cached (absent on SD)
};

std::vector<CachedBookIcon>& bookIconCache() {
  static std::vector<CachedBookIcon> cache;
  return cache;
}

const CachedBookIcon* findCachedBookIcon(uint32_t bookHash, uint8_t omniPart) {
  const auto& cache = bookIconCache();
  for (const auto& entry : cache) {
    if (entry.bookHash == bookHash && entry.omniPart == omniPart) return &entry;
  }
  return nullptr;
}

bool isLightPlatePath(const char* path) {
  return path != nullptr && std::strstr(path, "/light/") != nullptr;
}

const uint8_t* fetchCachedPlate(const char* path, uint32_t expectedBytes) {
  if (!path || expectedBytes == 0u) return nullptr;
  auto& cache = plateCache();
  for (const auto& entry : cache) {
    if (entry.size == expectedBytes && entry.path == path) {
      return entry.data;
    }
  }
  HalFile f;
  if (!Storage.openFileForRead("X4C", path, f) || !f) {
    x4c::safeClose(f);
    return nullptr;
  }
  if (f.size() != expectedBytes) {
    x4c::safeClose(f);
    return nullptr;
  }
  auto* buf = static_cast<uint8_t*>(heap_caps_malloc(expectedBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!buf) {
    x4c::safeClose(f);
    return nullptr;
  }
  const int got = f.read(buf, expectedBytes);
  x4c::safeClose(f);
  if (got != static_cast<int>(expectedBytes)) {
    heap_caps_free(buf);
    return nullptr;
  }
  if (cache.size() >= kMaxCachedPlates) {
    const bool wantLight = isLightPlatePath(path);
    size_t evictIdx = 0u;
    for (size_t i = 0u; i < cache.size(); ++i) {
      if (isLightPlatePath(cache[i].path.c_str()) != wantLight) {
        evictIdx = i;
        break;
      }
    }
    if (cache[evictIdx].data) heap_caps_free(cache[evictIdx].data);
    cache.erase(cache.begin() + static_cast<std::ptrdiff_t>(evictIdx));
  }
  cache.push_back(CachedPlate{std::string(path), buf, expectedBytes});
  return buf;
}
#else
const uint8_t* fetchCachedPlate(const char*, uint32_t) { return nullptr; }
#endif

void blit1bppRow(const GfxRenderer& r, const uint8_t* rowBuf, int width, int destX, int dy, bool ink, bool drawBit) {
  int runStart = -1;
  for (int col = 0; col < width; ++col) {
    const bool bitOn = ((rowBuf[col >> 3] >> (7 - (col & 7))) & 1u) != 0u;
    if (bitOn == drawBit) {
      if (runStart < 0) runStart = col;
    } else if (runStart >= 0) {
      r.fillRect(destX + runStart, dy, col - runStart, 1, ink);
      runStart = -1;
    }
  }
  if (runStart >= 0) {
    r.fillRect(destX + runStart, dy, width - runStart, 1, ink);
  }
}

}  // namespace

bool streamPlateBin(const GfxRenderer& r, const char* path, int destX, int destY, int width, int height,
                    bool ink, bool drawBit) {
  if (!path || width <= 0 || height <= 0 || (width & 7) != 0 || width > 480) return false;
  const uint32_t rowBytes = static_cast<uint32_t>(width / 8);
  const uint32_t expectedBytes = rowBytes * static_cast<uint32_t>(height);
  if (const uint8_t* cached = fetchCachedPlate(path, expectedBytes)) {
    for (int row = 0; row < height; ++row) {
      blit1bppRow(r, cached + static_cast<size_t>(row) * rowBytes, width, destX, destY + row, ink, drawBit);
    }
    return true;
  }
  HalFile f;
  if (!Storage.openFileForRead("X4C", path, f) || !f) {
    x4c::safeClose(f);
    return false;
  }
  if (f.size() != expectedBytes) {
    x4c::safeClose(f);
    return false;
  }
  uint8_t rowBuf[60] = {};  // max 480px / 8
  for (int row = 0; row < height; ++row) {
    if (f.read(rowBuf, rowBytes) != static_cast<int>(rowBytes)) {
      x4c::safeClose(f);
      return false;
    }
    blit1bppRow(r, rowBuf, width, destX, destY + row, ink, drawBit);
  }
  x4c::safeClose(f);
  return true;
}

bool streamPlateScaledBin(const GfxRenderer& r, const char* path, int srcW, int srcH, int winY, int winH,
                          int boxLeft, int boxW, int bandY, int bandH, bool ink, bool drawBit) {
  if (!path || srcW <= 0 || srcH <= 0 || (srcW & 7) != 0 || srcW > 480 || bandH <= 0 || boxW <= 0 || winH <= 0) {
    return false;
  }
  const uint32_t rowBytes = static_cast<uint32_t>(srcW / 8);
  const uint32_t expectedBytes = rowBytes * static_cast<uint32_t>(srcH);
  const int padY = (bandH >= 180) ? 10 : 4;
  const int availW = std::max(16, boxW);
  const int availH = std::max(16, bandH - 2 * padY);
  int drawW = 0;
  int drawH = 0;
  if (availW * winH <= availH * srcW) {
    drawW = availW;
    drawH = std::max(1, (availW * winH + (srcW / 2)) / srcW);
  } else {
    drawH = availH;
    drawW = std::max(1, (availH * srcW + (winH / 2)) / winH);
  }
  const int destX = boxLeft + (boxW - drawW) / 2;
  const int destY = bandY + (bandH - drawH) / 2;

  if (const uint8_t* cached = fetchCachedPlate(path, expectedBytes)) {
    for (int dy = 0; dy < drawH; ++dy) {
      const int sy0 = winY + (dy * winH) / drawH;
      const int sy1 = std::min(srcH, std::max(sy0 + 1, winY + ((dy + 1) * winH) / drawH));
      const int outY = destY + dy;
      int runStart = -1;
      for (int dx = 0; dx < drawW; ++dx) {
        const int sx0 = (dx * srcW) / drawW;
        const int sx1 = std::min(srcW, std::max(sx0 + 1, ((dx + 1) * srcW) / drawW));
        int hits = 0;
        int cnt = 0;
        for (int sy = sy0; sy < sy1; ++sy) {
          const uint8_t* srow = cached + static_cast<size_t>(sy) * rowBytes;
          for (int sx = sx0; sx < sx1; ++sx) {
            const bool b = ((srow[sx >> 3] >> (7 - (sx & 7))) & 1u) != 0u;
            hits += (b == drawBit) ? 1 : 0;
            ++cnt;
          }
        }
        const bool on = (hits * 100) >= (cnt * 45);
        if (on) {
          if (runStart < 0) runStart = dx;
        } else if (runStart >= 0) {
          r.fillRect(destX + runStart, outY, dx - runStart, 1, ink);
          runStart = -1;
        }
      }
      if (runStart >= 0) {
        r.fillRect(destX + runStart, outY, drawW - runStart, 1, ink);
      }
    }
    return true;
  }

  // Uncached fallback: single-pass 2-row streaming cache (<= 120 B on stack, zero heap).
  HalFile f;
  if (!Storage.openFileForRead("X4C", path, f) || !f || f.size() != expectedBytes) {
    x4c::safeClose(f);
    return false;
  }
  uint8_t rowBuf[2][60] = {};
  int cachedSy[2] = {-1, -1};
  int nextReadSy = 0;
  auto loadRow = [&](int targetSy) -> const uint8_t* {
    if (targetSy < 0 || targetSy >= srcH) return nullptr;
    if (cachedSy[0] == targetSy) return rowBuf[0];
    if (cachedSy[1] == targetSy) return rowBuf[1];
    if (targetSy < nextReadSy) return nullptr;
    const int slot = (cachedSy[0] <= cachedSy[1]) ? 0 : 1;
    while (nextReadSy <= targetSy) {
      if (f.read(rowBuf[slot], rowBytes) != static_cast<int>(rowBytes)) {
        x4c::safeClose(f);
        return nullptr;
      }
      cachedSy[slot] = nextReadSy;
      ++nextReadSy;
    }
    return rowBuf[slot];
  };
  for (int dy = 0; dy < drawH; ++dy) {
    const int sy0 = winY + (dy * winH) / drawH;
    const int syEnd = std::min(srcH, std::max(sy0 + 1, winY + ((dy + 1) * winH) / drawH));
    const uint8_t* src0 = loadRow(sy0);
    if (!src0) break;
    const uint8_t* src1 = (syEnd - sy0 >= 2) ? loadRow(sy0 + 1) : nullptr;
    const int outY = destY + dy;
    int runStart = -1;
    for (int dx = 0; dx < drawW; ++dx) {
      const int sx0 = (dx * srcW) / drawW;
      const int sxEnd = std::min(srcW, std::max(sx0 + 1, ((dx + 1) * srcW) / drawW));
      int hits = 0;
      int cnt = 0;
      for (int sx = sx0; sx < sxEnd; ++sx) {
        const bool b0 = ((src0[sx >> 3] >> (7 - (sx & 7))) & 1u) != 0u;
        hits += (b0 == drawBit) ? 1 : 0;
        ++cnt;
        if (src1) {
          const bool b1 = ((src1[sx >> 3] >> (7 - (sx & 7))) & 1u) != 0u;
          hits += (b1 == drawBit) ? 1 : 0;
          ++cnt;
        }
      }
      const bool on = (hits * 100) >= (cnt * 45);
      if (on) {
        if (runStart < 0) runStart = dx;
      } else if (runStart >= 0) {
        r.fillRect(destX + runStart, outY, dx - runStart, 1, ink);
        runStart = -1;
      }
    }
    if (runStart >= 0) r.fillRect(destX + runStart, outY, drawW - runStart, 1, ink);
  }
  x4c::safeClose(f);
  return true;
}

void warmUiPlates(bool isNight) {
#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
  const char* leafPath = isNight ? "/screensavers/home_leaf.bin" : "/screensavers/light/home_leaf.bin";
  const char* woodPath = isNight ? "/screensavers/shelf_wood.bin" : "/screensavers/light/shelf_wood.bin";
  const char* paperPath = isNight ? "/screensavers/morning_paper.bin" : "/screensavers/light/morning_paper.bin";
  const char* studyVigPath = isNight ? "/screensavers/study_vignette.bin" : "/screensavers/light/study_vignette.bin";
  const char* sysVigPath = isNight ? "/screensavers/system_vignette.bin" : "/screensavers/light/system_vignette.bin";
  (void)fetchCachedPlate(leafPath, 28u * 284u);
  (void)fetchCachedPlate(woodPath, 60u * 80u);
  (void)fetchCachedPlate(paperPath, 56u * 608u);
  (void)fetchCachedPlate(studyVigPath, 20u * 120u);
  (void)fetchCachedPlate(sysVigPath, 20u * 120u);
  warmBookIconsAtlas();
  for (uint32_t i = 0u; i < kBookEditionCount; ++i) {
    (void)fetchCachedPlate(bookPlatePath(isNight, false, i), 19u * 224u);
    (void)fetchCachedPlate(bookPlatePath(isNight, true, i), 26u * 304u);
    (void)fetchCachedPlate(spinePlatePath(isNight, i), 6u * 152u);
  }
#else
  (void)isNight;
#endif
}

namespace {

// Compact 5x6 antique condensed uppercase bitmasks (36 glyphs * 4 B = 144 B, zero heap).
// Bit (29 - (ry * 5 + rx)) is pixel (rx, ry), top-to-bottom, left-to-right.
uint32_t plateGlyphBits(char ch, int& outW) {
  static constexpr uint32_t kUpper5x6[36] = {
      0x1D18FE31u, 0x3D1F463Eu, 0x1F08420Fu, 0x3D18C63Eu, 0x3F0F421Fu, 0x3F0F4210u,
      0x1F0BC62Eu, 0x231FC631u, 0x3884211Cu, 0x0E214A4Cu, 0x232E4A31u, 0x2108421Fu,
      0x23BAC631u, 0x239ACE31u, 0x1D18C62Eu, 0x3D18FA10u, 0x1D18D64Du, 0x3D18FA51u,
      0x1F07043Eu, 0x3E421084u, 0x2318C62Eu, 0x2318C544u, 0x2318D771u, 0x22A21151u,
      0x22A21084u, 0x3E22221Fu, 0x1D3AE62Eu, 0x1184211Cu, 0x1D11111Fu, 0x3C17043Eu,
      0x252F8842u, 0x3F0F043Eu, 0x1D0F462Eu, 0x3E111108u, 0x1D17462Eu, 0x1D17842Eu,
  };
  if (ch >= 'A' && ch <= 'Z') {
    outW = (ch == 'I') ? 3 : 5;
    return kUpper5x6[static_cast<size_t>(ch - 'A')];
  }
  if (ch >= '0' && ch <= '9') {
    outW = (ch == '1') ? 3 : 5;
    return kUpper5x6[static_cast<size_t>(26 + (ch - '0'))];
  }
  switch (ch) {
    case '-':
      outW = 3;
      return 0x000E0000u;  // row 2: 111
    case '&':
      outW = 5;
      return 0x1926564Du;
    case '\'':
      outW = 1;
      return 0x21000000u;
    case '.':
      outW = 1;
      return 0x00000010u;
    case ':':
      outW = 1;
      return 0x01000200u;
    case '/':
      outW = 5;
      return 0x02221110u;
    default:
      outW = 0;
      return 0u;
  }
}

// Miniature 3x5 (max 4px wide for N/M/W) uppercase bitmasks (36 glyphs * 4 B = 144 B, zero heap).
// Bit (19 - (ry * 4 + rx)) is pixel (rx, ry), top-to-bottom, left-to-right.
uint32_t plateMiniGlyphBits(char ch, int& outW) {
  static constexpr uint32_t kMini3x5[36] = {
      0x4AEAAu, 0xCACACu, 0x68886u, 0xCAAACu, 0xE8C8Eu, 0xE8C88u,  // A-F
      0x68AA6u, 0xAAEAAu, 0x88888u, 0x222A4u, 0xAACAAu, 0x8888Eu,  // G-L
      0x9F999u, 0x9DB99u, 0x4AAA4u, 0xCAC88u, 0x4AA62u, 0xCACAAu,  // M-R
      0x6842Cu, 0xE4444u, 0xAAAAEu, 0xAAAA4u, 0x999F9u, 0xAA4AAu,  // S-X
      0xAA444u, 0xE248Eu,                                          // Y-Z
      0xEAAAEu, 0x4C444u, 0xE2E8Eu, 0xE262Eu, 0xAAE22u,            // 0-4
      0xE8E2Eu, 0xE8EAEu, 0xE2222u, 0xEAEAEu, 0xEAE2Eu,            // 5-9
  };
  if (ch >= 'A' && ch <= 'Z') {
    if (ch == 'I') outW = 1;
    else if (ch == 'M' || ch == 'N' || ch == 'W') outW = 4;
    else outW = 3;
    return kMini3x5[static_cast<size_t>(ch - 'A')];
  }
  if (ch >= '0' && ch <= '9') {
    outW = (ch == '1') ? 2 : 3;
    return kMini3x5[static_cast<size_t>(26 + (ch - '0'))];
  }
  switch (ch) {
    case '-':
      outW = 3;
      return 0x00E00u;
    case '&':
      outW = 3;
      return 0x4A4A6u;
    case '\'':
      outW = 1;
      return 0x88000u;
    case '.':
      outW = 1;
      return 0x00008u;
    case ':':
      outW = 1;
      return 0x08080u;
    case '/':
      outW = 3;
      return 0x22488u;
    default:
      outW = 0;
      return 0u;
  }
}

int plateGlyphAdvance(char ch, int scale, int boldX, bool mini = false) {
  if (ch == ' ') return mini ? 2 : (3 * scale);
  int gw = 0;
  if (mini) {
    (void)plateMiniGlyphBits(ch, gw);
    return gw > 0 ? gw : 0;
  }
  (void)plateGlyphBits(ch, gw);
  return gw > 0 ? (gw * scale + boldX) : 0;
}

int plateLineWidth(const char* text, int scale, int track, int boldX, bool mini = false) {
  if (!text || text[0] == '\0') return 0;
  int total = 0;
  for (size_t i = 0u; text[i] != '\0'; ++i) {
    total += plateGlyphAdvance(text[i], scale, boldX, mini);
    if (text[i + 1u] != '\0') total += track;
  }
  return total;
}

bool plateCharAllowed(char u) {
  if ((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9')) return true;
  return u == '-' || u == '&' || u == '\'' || u == '.' || u == ':';
}

void plateCleanUpper(const char* src, char* out, size_t outCap) {
  if (!out || outCap == 0u) return;
  size_t w = 0u;
  bool prevSpace = true;
  const char* s = (src && src[0] != '\0') ? src : "UNTITLED";
  for (size_t i = 0u; s[i] != '\0' && w + 1u < outCap; ++i) {
    const unsigned char raw = static_cast<unsigned char>(s[i]);
    if (raw >= 0x80u) continue;
    char u = static_cast<char>(raw);
    if (u >= 'a' && u <= 'z') u = static_cast<char>(u - 'a' + 'A');
    if (plateCharAllowed(u)) {
      out[w++] = u;
      prevSpace = false;
    } else if (!prevSpace) {
      out[w++] = ' ';
      prevSpace = true;
    }
  }
  while (w > 0u && out[w - 1u] == ' ') --w;
  if (w == 0u) {
    const char* fb = "UNTITLED";
    for (size_t i = 0u; fb[i] != '\0' && w + 1u < outCap; ++i) out[w++] = fb[i];
  }
  out[w] = '\0';
}

// Wraps space-separated words (and hyphenated words like MOBY-DICK) into up to maxLines.
// Returns true if every character of cleaned fit untruncated.
bool plateWrapWords(const char* cleaned, int maxW, int scale, int track, int maxLines, int boldX, bool mini,
                    char lines[5][32], int& outCount) {
  outCount = 0;
  if (maxLines < 1) return false;
  if (maxLines > 5) maxLines = 5;
  for (int i = 0; i < 5; ++i) lines[i][0] = '\0';

  bool allFit = true;
  size_t pos = 0u;
  char tok[32] = {};
  auto emitToken = [&](const char* t) -> bool {
    if (!t || t[0] == '\0') return true;
    if (outCount > 0) {
      const size_t curLen = std::strlen(lines[outCount - 1]);
      const size_t tokLen = std::strlen(t);
      if (curLen + 1u + tokLen < 32u) {
        char cand[32] = {};
        std::memcpy(cand, lines[outCount - 1], curLen);
        cand[curLen] = ' ';
        std::memcpy(cand + curLen + 1u, t, tokLen + 1u);
        if (plateLineWidth(cand, scale, track, boldX, mini) <= maxW) {
          std::memcpy(lines[outCount - 1], cand, curLen + tokLen + 2u);
          return true;
        }
      }
    }
    if (outCount >= maxLines) {
      allFit = false;
      return false;
    }
    if (plateLineWidth(t, scale, track, boldX, mini) <= maxW) {
      const size_t tokLen = std::min<size_t>(31u, std::strlen(t));
      std::memcpy(lines[outCount], t, tokLen);
      lines[outCount][tokLen] = '\0';
      ++outCount;
      return true;
    }
    // Single oversized word: clip cleanly and mark truncated.
    allFit = false;
    size_t keep = 0u;
    char tmp[32] = {};
    for (size_t k = 0u; t[k] != '\0' && keep + 1u < 32u; ++k) {
      tmp[keep] = t[k];
      tmp[keep + 1u] = '\0';
      if (plateLineWidth(tmp, scale, track, boldX, mini) <= maxW) {
        ++keep;
      } else {
        break;
      }
    }
    if (keep == 0u) {
      lines[outCount][0] = t[0];
      lines[outCount][1] = '\0';
    } else {
      std::memcpy(lines[outCount], t, keep);
      lines[outCount][keep] = '\0';
    }
    ++outCount;
    return true;
  };

  while (cleaned[pos] != '\0') {
    while (cleaned[pos] == ' ') ++pos;
    if (cleaned[pos] == '\0') break;
    size_t tLen = 0u;
    while (cleaned[pos] != '\0' && cleaned[pos] != ' ' && tLen + 1u < sizeof(tok)) {
      tok[tLen++] = cleaned[pos++];
      if (tok[tLen - 1u] == '-' && cleaned[pos] != '\0' && cleaned[pos] != ' ') {
        // Allow breaking right after hyphen when full hyphenated word won't fit on one line.
        size_t fullLen = tLen;
        size_t scan = pos;
        while (cleaned[scan] != '\0' && cleaned[scan] != ' ' && fullLen + 1u < sizeof(tok)) {
          tok[fullLen++] = cleaned[scan++];
        }
        tok[fullLen] = '\0';
        if (plateLineWidth(tok, scale, track, boldX, mini) <= maxW) {
          pos = scan;
          tLen = fullLen;
        } else {
          tok[tLen] = '\0';
          break;
        }
      }
    }
    tok[tLen] = '\0';
    while (cleaned[pos] != '\0' && cleaned[pos] != ' ') ++pos;
    if (!emitToken(tok)) break;
  }
  return allFit && outCount > 0;
}

}  // namespace

void drawTitleOnBookPlate(const GfxRenderer& r, const char* title, int centerX, int centerY, int bedW, int bedH,
                          float slope, bool allowScale2, bool titleInk) {
  char cleaned[96] = {};
  plateCleanUpper(title, cleaned, sizeof(cleaned));

  const int usableW = std::max(20, bedW - 8);
  const int usableH = std::max(14, bedH - 8);

  struct FitCfg {
    int scale;
    int track;
    int gapY;
    int boldX;
    bool mini;
  };
  static constexpr FitCfg kCfgs2[7] = {
      {2, 2, 4, 0, false},
      {1, 2, 4, 1, false},
      {1, 1, 3, 1, false},
      {1, 1, 3, 0, false},
      {1, 1, 2, 0, false},
      {1, 1, 2, 0, true},
      {1, 1, 1, 0, true},
  };
  static constexpr FitCfg kCfgs1[5] = {
      {1, 2, 4, 1, false},
      {1, 1, 3, 0, false},
      {1, 1, 2, 0, false},
      {1, 1, 2, 0, true},
      {1, 1, 1, 0, true},
  };
  const FitCfg* cfgs = allowScale2 ? kCfgs2 : kCfgs1;
  const int cfgCount = allowScale2 ? 7 : 5;

  char lines[5][32] = {};
  int lineCount = 0;
  FitCfg chosen{1, 1, 1, 0, true};
  bool foundFit = false;
  for (int ci = 0; ci < cfgCount; ++ci) {
    const FitCfg& c = cfgs[ci];
    const int gH = c.mini ? 5 : (6 * c.scale);
    const int maxCap = c.mini ? 5 : 4;
    const int maxLines = std::max(1, std::min(maxCap, (usableH + c.gapY) / (gH + c.gapY)));
    if (plateWrapWords(cleaned, usableW, c.scale, c.track, maxLines, c.boldX, c.mini, lines, lineCount)) {
      chosen = c;
      foundFit = true;
      break;
    }
  }
  if (!foundFit) {
    const int gH = chosen.mini ? 5 : (6 * chosen.scale);
    const int maxLines = std::max(1, std::min(5, (usableH + chosen.gapY) / (gH + chosen.gapY)));
    (void)plateWrapWords(cleaned, usableW, chosen.scale, chosen.track, maxLines, chosen.boldX, chosen.mini, lines,
                         lineCount);
    if (lineCount > 0) {
      char* last = lines[lineCount - 1];
      size_t len = std::strlen(last);
      while (len > 0u) {
        char probe[32] = {};
        std::memcpy(probe, last, len);
        if (len + 2u < sizeof(probe)) {
          probe[len] = '.';
          probe[len + 1u] = '.';
          probe[len + 2u] = '\0';
        } else {
          probe[len] = '\0';
        }
        if (plateLineWidth(probe, chosen.scale, chosen.track, chosen.boldX, chosen.mini) <= usableW) {
          std::memcpy(last, probe, std::strlen(probe) + 1u);
          break;
        }
        --len;
      }
    }
  }
  if (lineCount <= 0) return;

  const int charH = chosen.mini ? 5 : (6 * chosen.scale);
  const int totalH = lineCount * charH + (lineCount - 1) * chosen.gapY;
  const int topY = centerY - (totalH / 2);

  // Physical polarity in GfxRenderer: false = white ink (dark editions 0/2/3/4), true = black ink (ivory/botanical 1/5).
  const bool glyphInk = titleInk;
  for (int li = 0; li < lineCount; ++li) {
    const char* text = lines[li];
    const int lw = plateLineWidth(text, chosen.scale, chosen.track, chosen.boldX, chosen.mini);
    int cursorX = centerX - (lw / 2);
    const int lyBase = topY + li * (charH + chosen.gapY);
    for (size_t i = 0u; text[i] != '\0'; ++i) {
      const char ch = text[i];
      if (ch == ' ') {
        cursorX += (chosen.mini ? 2 : (3 * chosen.scale)) + chosen.track;
        continue;
      }
      int gw = 0;
      const uint32_t bits = chosen.mini ? plateMiniGlyphBits(ch, gw) : plateGlyphBits(ch, gw);
      if (gw <= 0) continue;
      if (chosen.mini) {
        for (int ry = 0; ry < 5; ++ry) {
          for (int rx = 0; rx < gw; ++rx) {
            const int bitIdx = 19 - (ry * 4 + rx);
            if (((bits >> bitIdx) & 1u) == 0u) continue;
            const int px = cursorX + rx;
            const int tiltDy = static_cast<int>(std::lroundf(static_cast<float>(px - centerX) * slope));
            r.drawPixel(px, lyBase + ry + tiltDy, glyphInk);
          }
        }
        cursorX += gw + chosen.track;
      } else {
        for (int ry = 0; ry < 6; ++ry) {
          for (int rx = 0; rx < gw; ++rx) {
            const int bitIdx = 29 - (ry * 5 + rx);
            if (((bits >> bitIdx) & 1u) == 0u) continue;
            for (int sy = 0; sy < chosen.scale; ++sy) {
              for (int sx = 0; sx < chosen.scale + chosen.boldX; ++sx) {
                const int px = cursorX + rx * chosen.scale + sx;
                const int tiltDy = static_cast<int>(std::lroundf(static_cast<float>(px - centerX) * slope));
                const int py = lyBase + ry * chosen.scale + sy + tiltDy;
                r.drawPixel(px, py, glyphInk);
              }
            }
          }
        }
        cursorX += gw * chosen.scale + chosen.boldX + chosen.track;
      }
    }
  }
}

const char* bookPlatePath(bool isNight, bool isShelf, uint32_t bookHash) {
  const uint32_t v = bookHash % kBookEditionCount;
  if (isShelf) {
    if (isNight) {
      switch (v) {
        case 1u:
          return "/screensavers/shelf_book_1.bin";
        case 2u:
          return "/screensavers/shelf_book_2.bin";
        case 3u:
          return "/screensavers/shelf_book_3.bin";
        case 4u:
          return "/screensavers/shelf_book_4.bin";
        case 5u:
          return "/screensavers/shelf_book_5.bin";
        default:
          return "/screensavers/shelf_book.bin";
      }
    }
    switch (v) {
      case 1u:
        return "/screensavers/light/shelf_book_1.bin";
      case 2u:
        return "/screensavers/light/shelf_book_2.bin";
      case 3u:
        return "/screensavers/light/shelf_book_3.bin";
      case 4u:
        return "/screensavers/light/shelf_book_4.bin";
      case 5u:
        return "/screensavers/light/shelf_book_5.bin";
      default:
        return "/screensavers/light/shelf_book.bin";
    }
  }
  if (isNight) {
    switch (v) {
      case 1u:
        return "/screensavers/home_book_1.bin";
      case 2u:
        return "/screensavers/home_book_2.bin";
      case 3u:
        return "/screensavers/home_book_3.bin";
      case 4u:
        return "/screensavers/home_book_4.bin";
      case 5u:
        return "/screensavers/home_book_5.bin";
      default:
        return "/screensavers/home_book.bin";
    }
  }
  switch (v) {
    case 1u:
      return "/screensavers/light/home_book_1.bin";
    case 2u:
      return "/screensavers/light/home_book_2.bin";
    case 3u:
      return "/screensavers/light/home_book_3.bin";
    case 4u:
      return "/screensavers/light/home_book_4.bin";
    case 5u:
      return "/screensavers/light/home_book_5.bin";
    default:
      return "/screensavers/light/home_book.bin";
  }
}

const char* spinePlatePath(bool isNight, uint32_t bookHash) {
  const uint32_t v = bookHash % kBookEditionCount;
  if (isNight) {
    switch (v) {
      case 1u:
        return "/screensavers/spine_1.bin";
      case 2u:
        return "/screensavers/spine_2.bin";
      case 3u:
        return "/screensavers/spine_3.bin";
      case 4u:
        return "/screensavers/spine_4.bin";
      case 5u:
        return "/screensavers/spine_5.bin";
      default:
        return "/screensavers/spine_0.bin";
    }
  }
  switch (v) {
    case 1u:
      return "/screensavers/light/spine_1.bin";
    case 2u:
      return "/screensavers/light/spine_2.bin";
    case 3u:
      return "/screensavers/light/spine_3.bin";
    case 4u:
      return "/screensavers/light/spine_4.bin";
    case 5u:
      return "/screensavers/light/spine_5.bin";
    default:
      return "/screensavers/light/spine_0.bin";
  }
}

bool bookPlateUsesBlackTitle(uint32_t bookHash) {
  const uint32_t v = bookHash % kBookEditionCount;
  return v == 1u || v == 5u;
}

int growStageForProgress(int progressPct) {
  if (progressPct <= 0) return 0;
  if (progressPct < 25) return 1;
  if (progressPct < 50) return 2;
  if (progressPct < 75) return 3;
  return 4;
}

const char* growPlatePath(bool isNight, int stage) {
  const int s = std::max(0, std::min(4, stage));
  if (isNight) {
    switch (s) {
      case 0: return "/screensavers/grow_0.bin";
      case 1: return "/screensavers/grow_1.bin";
      case 2: return "/screensavers/grow_2.bin";
      case 3: return "/screensavers/grow_3.bin";
      default: return "/screensavers/grow_4.bin";
    }
  }
  switch (s) {
    case 0: return "/screensavers/light/grow_0.bin";
    case 1: return "/screensavers/light/grow_1.bin";
    case 2: return "/screensavers/light/grow_2.bin";
    case 3: return "/screensavers/light/grow_3.bin";
    default: return "/screensavers/light/grow_4.bin";
  }
}

void warmGrowPlate(bool isNight, int stage) {
#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
  (void)fetchCachedPlate(growPlatePath(isNight, stage), 28u * 284u);
#else
  (void)isNight;
  (void)stage;
#endif
}

BookPlateTitleBed homeBookTitleBed(uint32_t coverHash) {
  switch (coverHash % kBookEditionCount) {
    case 1u:
      return BookPlateTitleBed{85, 103, 60, 40, -0.167f};
    case 2u:
      return BookPlateTitleBed{92, 95, 56, 32, -0.161f};
    case 3u:
      return BookPlateTitleBed{85, 103, 58, 38, -0.138f};
    case 4u:
      return BookPlateTitleBed{86, 105, 53, 34, -0.151f};
    case 5u:
      return BookPlateTitleBed{84, 100, 60, 38, -0.167f};
    default:
      return BookPlateTitleBed{84, 97, 66, 44, -0.195f};
  }
}

BookPlateTitleBed shelfBookTitleBed(uint32_t coverHash) {
  switch (coverHash % kBookEditionCount) {
    case 1u:
      return BookPlateTitleBed{116, 139, 82, 56, -0.171f};
    case 2u:
      return BookPlateTitleBed{125, 128, 76, 42, -0.156f};
    case 3u:
      return BookPlateTitleBed{116, 140, 80, 52, -0.138f};
    case 4u:
      return BookPlateTitleBed{118, 142, 72, 46, -0.151f};
    case 5u:
      return BookPlateTitleBed{115, 135, 82, 52, -0.159f};
    default:
      return BookPlateTitleBed{115, 132, 90, 60, -0.189f};
  }
}

bool streamSpinePlateBin(const GfxRenderer& r, const char* path, int destX, int destY, int targetH, bool ink,
                         bool drawBit) {
  constexpr int kWidth = 48;
  constexpr int kSrcH = 152;
  constexpr uint32_t kRowBytes = 6u;  // 48 / 8
  constexpr uint32_t kExpectedBytes = kRowBytes * static_cast<uint32_t>(kSrcH);
  if (!path || targetH < 104) return false;
  if (targetH > kSrcH) targetH = kSrcH;

  constexpr int kTopKeep = 48;
  constexpr int kBotStart = 104;
  constexpr int kBotKeep = kSrcH - kBotStart;  // 52
  const int midKeep = targetH - kTopKeep - kBotKeep;
  const int midSkip = (kBotStart - kTopKeep) - midKeep;
  const int skipStart = kTopKeep + (midKeep / 2);
  const int skipEnd = skipStart + midSkip;

  if (const uint8_t* cached = fetchCachedPlate(path, kExpectedBytes)) {
    int outRow = 0;
    for (int srcRow = 0; srcRow < kSrcH; ++srcRow) {
      if (srcRow >= skipStart && srcRow < skipEnd) continue;
      blit1bppRow(r, cached + static_cast<size_t>(srcRow) * kRowBytes, kWidth, destX, destY + outRow, ink, drawBit);
      ++outRow;
    }
    return true;
  }

  HalFile f;
  if (!Storage.openFileForRead("X4C", path, f) || !f) {
    x4c::safeClose(f);
    return false;
  }
  if (f.size() != kExpectedBytes) {
    x4c::safeClose(f);
    return false;
  }

  uint8_t rowBuf[kRowBytes] = {};
  int outRow = 0;
  for (int srcRow = 0; srcRow < kSrcH; ++srcRow) {
    if (f.read(rowBuf, kRowBytes) != static_cast<int>(kRowBytes)) {
      x4c::safeClose(f);
      return false;
    }
    if (srcRow >= skipStart && srcRow < skipEnd) continue;
    blit1bppRow(r, rowBuf, kWidth, destX, destY + outRow, ink, drawBit);
    ++outRow;
  }
  x4c::safeClose(f);
  return true;
}

void drawVerticalTitleOnSpine(const GfxRenderer& r, const char* title, int centerX, int topY, int botY,
                              bool titleInk) {
  const int availH = botY - topY;
  if (availH < 12) return;

  char cleaned[64] = {};
  plateCleanUpper(title, cleaned, sizeof(cleaned));
  if (cleaned[0] == '\0') return;

  auto miniLineLen = [](const char* s, int track) -> int {
    int total = 0;
    bool first = true;
    for (size_t i = 0u; s[i] != '\0'; ++i) {
      int step = 0;
      if (s[i] == ' ') {
        step = 2;
      } else {
        int gw = 0;
        (void)plateMiniGlyphBits(s[i], gw);
        if (gw <= 0) continue;
        step = gw;
      }
      if (!first) total += track;
      total += step;
      first = false;
    }
    return total;
  };

  auto drawVerticalLarge = [&](const char* text, int track) {
    const int totalLen = plateLineWidth(text, 1, track, 0);
    const int startY = botY - std::max(0, (availH - totalLen) / 2);
    const int leftX = centerX - 3;
    int cursorY = startY;
    for (size_t i = 0u; text[i] != '\0'; ++i) {
      const char ch = text[i];
      if (ch == ' ') {
        cursorY -= 3 + track;
        continue;
      }
      int gw = 0;
      const uint32_t bits = plateGlyphBits(ch, gw);
      if (gw <= 0) continue;
      for (int ry = 0; ry < 6; ++ry) {
        for (int rx = 0; rx < gw; ++rx) {
          const int bitIdx = 29 - (ry * 5 + rx);
          if (((bits >> bitIdx) & 1u) == 0u) continue;
          const int px = leftX + ry;
          const int py = cursorY - rx;
          if (py >= topY && py <= botY) r.drawPixel(px, py, titleInk);
        }
      }
      cursorY -= gw + track;
    }
  };

  auto drawVerticalMini = [&](const char* text, int track) {
    const int totalLen = miniLineLen(text, track);
    const int startY = botY - std::max(0, (availH - totalLen) / 2);
    const int leftX = centerX - 2;
    int cursorY = startY;
    for (size_t i = 0u; text[i] != '\0'; ++i) {
      const char ch = text[i];
      if (ch == ' ') {
        cursorY -= 2 + track;
        continue;
      }
      int gw = 0;
      const uint32_t bits = plateMiniGlyphBits(ch, gw);
      if (gw <= 0) continue;
      for (int ry = 0; ry < 5; ++ry) {
        for (int rx = 0; rx < gw; ++rx) {
          const int bitIdx = 19 - (ry * 4 + rx);
          if (((bits >> bitIdx) & 1u) == 0u) continue;
          const int px = leftX + ry;
          const int py = cursorY - rx;
          if (py >= topY && py <= botY) r.drawPixel(px, py, titleInk);
        }
      }
      cursorY -= gw + track;
    }
  };

  // Tier 1: Full title in crisp bold 5x6.
  if (plateLineWidth(cleaned, 1, 2, 0) <= availH) {
    drawVerticalLarge(cleaned, 2);
    return;
  }
  if (plateLineWidth(cleaned, 1, 1, 0) <= availH) {
    drawVerticalLarge(cleaned, 1);
    return;
  }

  // Tier 2: Full title in compact 3x5 script.
  if (miniLineLen(cleaned, 1) <= availH) {
    drawVerticalMini(cleaned, 1);
    return;
  }

  // Tier 3: Smart dotted monogram (skipping stop words) or clean single-word prefix.
  auto isStopWord = [](const char* w, size_t n) -> bool {
    static const char* const kStops[] = {"THE", "OF", "AND", "IN", "AT", "TO", "FOR", "A",
                                         "AN", "ON", "FROM", "WITH", "BY", "INTO", "AS"};
    for (const char* sw : kStops) {
      if (std::strlen(sw) == n && std::strncmp(w, sw, n) == 0) return true;
    }
    return false;
  };

  char initialsAll[8] = {};
  size_t cntAll = 0u;
  char initialsSig[8] = {};
  size_t cntSig = 0u;
  size_t wordCount = 0u;
  for (size_t i = 0u; cleaned[i] != '\0';) {
    while (cleaned[i] == ' ' || cleaned[i] == '-') ++i;
    if (cleaned[i] == '\0') break;
    const size_t start = i;
    while (cleaned[i] != '\0' && cleaned[i] != ' ' && cleaned[i] != '-') ++i;
    const size_t wlen = i - start;
    if (wlen == 0u) continue;
    ++wordCount;
    const char c0 = cleaned[start];
    if ((c0 >= 'A' && c0 <= 'Z') || (c0 >= '0' && c0 <= '9')) {
      if (cntAll < 5u) initialsAll[cntAll++] = c0;
      if (!isStopWord(&cleaned[start], wlen) && cntSig < 5u) initialsSig[cntSig++] = c0;
    }
  }

  char abbr[32] = {};
  if (wordCount >= 2u) {
    const char* src = (cntSig >= 2u) ? initialsSig : initialsAll;
    size_t srcN = (cntSig >= 2u) ? cntSig : cntAll;
    size_t out = 0u;
    for (size_t k = 0u; k < srcN && out + 2u < sizeof(abbr); ++k) {
      if (k > 0u) abbr[out++] = '.';
      abbr[out++] = src[k];
    }
    abbr[out] = '\0';
    if (abbr[0] != '\0') {
      if (plateLineWidth(abbr, 1, 1, 0) <= availH) {
        drawVerticalLarge(abbr, 1);
        return;
      }
      if (miniLineLen(abbr, 1) <= availH) {
        drawVerticalMini(abbr, 1);
        return;
      }
    }
  }

  // Fallback for single long words (e.g. "OVERTHINKING") or ultra-short spines: longest prefix + "." in 3x5.
  size_t len = std::strlen(cleaned);
  while (len > 1u) {
    std::memcpy(abbr, cleaned, std::min(len, sizeof(abbr) - 2u));
    const size_t copyN = std::min(len, sizeof(abbr) - 2u);
    abbr[copyN] = '.';
    abbr[copyN + 1u] = '\0';
    if (miniLineLen(abbr, 1) <= availH) {
      drawVerticalMini(abbr, 1);
      return;
    }
    --len;
  }
  abbr[0] = cleaned[0];
  abbr[1] = '\0';
  drawVerticalMini(abbr, 1);
}

void drawOmnibusTagOnBookPlate(const GfxRenderer& r, uint8_t activePart, uint8_t totalParts, int centerX,
                               int centerY, float slope, bool titleInk) {
  if (totalParts < 2u || activePart == 0u) return;
  char tag[24] = {};
  const unsigned shownPart = activePart > totalParts ? totalParts : activePart;
  std::snprintf(tag, sizeof(tag), "BOOK %u/%u", shownPart, static_cast<unsigned>(totalParts));

  const int track = 1;
  const int tw = plateLineWidth(tag, 1, track, 0);
  const int padX = 5;
  const int padY = 3;
  const int halfW = (tw / 2) + padX;
  const int halfH = 3 + padY;
  const bool bgFill = !titleInk;  // Dark plate for white text (0/2/3), ivory plate for black text (1).

  // Tilted clean cartouche strip + 1px border so stippled leather never interferes with lettering.
  for (int dx = -halfW; dx <= halfW; ++dx) {
    const int px = centerX + dx;
    const int tiltDy = static_cast<int>(std::lroundf(static_cast<float>(dx) * slope));
    const int y0 = centerY - halfH + tiltDy;
    const int y1 = centerY + halfH + tiltDy;
    for (int py = y0; py <= y1; ++py) {
      const bool onEdge = (dx == -halfW || dx == halfW || py == y0 || py == y1);
      r.drawPixel(px, py, onEdge ? titleInk : bgFill);
    }
  }

  int cursorX = centerX - (tw / 2);
  const int lyBase = centerY - 3;
  for (size_t i = 0u; tag[i] != '\0'; ++i) {
    const char ch = tag[i];
    if (ch == ' ') {
      cursorX += 3 + track;
      continue;
    }
    int gw = 0;
    const uint32_t bits = plateGlyphBits(ch, gw);
    if (gw <= 0) continue;
    for (int ry = 0; ry < 6; ++ry) {
      for (int rx = 0; rx < gw; ++rx) {
        const int bitIdx = 29 - (ry * 5 + rx);
        if (((bits >> bitIdx) & 1u) == 0u) continue;
        const int px = cursorX + rx;
        const int tiltDy = static_cast<int>(std::lroundf(static_cast<float>(px - centerX) * slope));
        r.drawPixel(px, lyBase + ry + tiltDy, titleInk);
      }
    }
    cursorX += gw + track;
  }
}

BookPlateIconSpot homeBookIconSpot(uint32_t coverHash) {
  switch (coverHash % kBookEditionCount) {
    case 1u:
      return BookPlateIconSpot{85, 156, -0.167f, false};
    case 2u:
      return BookPlateIconSpot{92, 150, -0.161f, true};
    case 3u:
      return BookPlateIconSpot{85, 159, -0.138f, false};
    case 4u:
      return BookPlateIconSpot{86, 159, -0.151f, false};
    case 5u:
      return BookPlateIconSpot{84, 153, -0.167f, false};
    default:
      return BookPlateIconSpot{84, 158, -0.195f, true};
  }
}

BookPlateIconSpot shelfBookIconSpot(uint32_t coverHash) {
  switch (coverHash % kBookEditionCount) {
    case 1u:
      return BookPlateIconSpot{116, 212, -0.171f, false};
    case 2u:
      return BookPlateIconSpot{125, 204, -0.156f, true};
    case 3u:
      return BookPlateIconSpot{116, 216, -0.138f, false};
    case 4u:
      return BookPlateIconSpot{118, 216, -0.151f, false};
    case 5u:
      return BookPlateIconSpot{115, 208, -0.159f, false};
    default:
      return BookPlateIconSpot{115, 214, -0.189f, true};
  }
}

uint8_t selectBookIconIndex(const char* title, const char* author, uint32_t bookHash) {
  char low[192] = {};
  size_t w = 0u;
  auto appendLower = [&](const char* s) {
    if (!s) return;
    for (size_t i = 0u; s[i] != '\0' && w + 1u < sizeof(low); ++i) {
      unsigned char c = static_cast<unsigned char>(s[i]);
      if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
      low[w++] = static_cast<char>(c);
    }
  };
  appendLower(title);
  if (w > 0u && w + 1u < sizeof(low)) low[w++] = ' ';
  appendLower(author);
  low[w] = '\0';

  auto has = [&](const char* kw) -> bool { return std::strstr(low, kw) != nullptr; };

  // Check specific iconic phrases first so subtitles like "Restaurant at the End of the Universe" match well.
  if (has("restaurant") || has("cafe") || has("tea") || has("coffee") || has("cook") || has("kitchen") ||
      has("recipe") || has("bake") || has("bread") || has("food")) {
    return 13u;  // teacup
  }
  if (has("fish") || has("whale") || has("moby") || has("sea") || has("ocean") || has("pirate") ||
      has("island") || has("odyssey") || has("sail") || has("ship") || has("compass") || has("voyage") ||
      has("map") || has("atlas") || has("travel") || has("adventure") || has("journey") || has("treasure")) {
    return 2u;  // compass
  }
  if (has("galaxy") || has("hitchhiker") || has("universe") || has("space") || has("dune") || has("mars") ||
      has("star") || has("planet") || has("cosmic") || has("rocket") || has("orbit") || has("astro") ||
      has("alien") || has("expanse") || has("foundation") || has("hyperion") || has("ender") ||
      has("solaris") || has("asimov") || has("herbert") || has("adams") || has("sci-fi") || has("scifi") ||
      has("martian") || has("hail mary")) {
    return 0u;  // rocket
  }
  if (has("dragon") || has("hobbit") || has("ring") || has("wizard") || has("tolkien") || has("sanderson") ||
      has("sword") || has("throne") || has("magic") || has("witch") || has("witcher") || has("kingdom") ||
      has("empire") || has("mistborn") || has("stormlight") || has("narnia") || has("earthsea") ||
      has("elf") || has("knight") || has("quest") || has("war")) {
    return 1u;  // sword & shield
  }
  if (has("sherlock") || has("holmes") || has("poirot") || has("christie") || has("detective") ||
      has("murder") || has("mystery") || has("crime") || has("clue") || has("thriller") || has("noir") ||
      has("killer") || has("investigation") || has("spy") || has("secret") || has("missing")) {
    return 3u;  // magnifier
  }
  if (has("raven") || has("poe") || has("ghost") || has("dracula") || has("frankenstein") || has("horror") ||
      has("shadow") || has("gothic") || has("haunt") || has("vampire") || has("king") || has("lovecraft") ||
      has("crow") || has("blood") || has("dark")) {
    return 7u;  // raven
  }
  if (has("atom") || has("quantum") || has("physics") || has("chemistry") || has("biology") ||
      has("science") || has("math") || has("calculus") || has("algebra") || has("logic") ||
      has("evolution") || has("darwin") || has("einstein") || has("feynman") || has("gene") ||
      has("cosmos") || has("scientific") || has("economics") || has("econ")) {
    return 5u;  // atom
  }
  if (has("clock") || has("time") || has("history") || has("century") || has("ancient") || has("rome") ||
      has("greek") || has("chronicle") || has("past") || has("era") || has("memoir") || has("biography") ||
      has("age of") || has("sapiens") || has("dynasty") || has("fall of")) {
    return 10u;  // hourglass
  }
  if (has("moon") || has("night") || has("dream") || has("sleep") || has("myth") || has("legend") ||
      has("folklore") || has("fairy") || has("midnight") || has("twilight") || has("eclipse") ||
      has("astronom") || has("dusk")) {
    return 11u;  // moon & star
  }
  if (has("chess") || has("game") || has("strategy") || has("art of war") || has("machiavelli") ||
      has("prince") || has("sun tzu") || has("poker") || has("gambit") || has("play") || has("tactic") ||
      has("compete") || has("negotiation")) {
    return 12u;  // chess knight
  }
  if (has("robot") || has("machine") || has("electric") || has("code") || has("design") ||
      has("software") || has("engineer") || has("system") || has("algorithm") || has("cyber") ||
      has("neuromancer") || has("tesla") || has("power") || has("work") || has("build") || has("craft") ||
      has("atomic habits") || has("habit")) {
    return 14u;  // gear & bolt
  }
  if (has("tree") || has("forest") || has("mountain") || has("wild") || has("nature") || has("walden") ||
      has("thoreau") || has("river") || has("wood") || has("camp") || has("trail") || has("outdoor") ||
      has("earth") || has("peak") || has("desert") || has("garden") || has("botan")) {
    return 9u;  // pine & mountain
  }
  if (has("rose") || has("love") || has("pride") || has("austen") || has("bronte") || has("sonnet") ||
      has("poem") || has("poetry") || has("romance") || has("heart") || has("jane") || has("emma") ||
      has("flower") || has("beauty") || has("bloom") || has("letter")) {
    return 8u;  // rose
  }
  if (has("fox") || has("prince") || has("fable") || has("tale") || has("story") || has("stories") ||
      has("animal") || has("wolf") || has("dog") || has("cat") || has("bird") || has("pet") ||
      has("clever") || has("trick") || has("rabbit") || has("bear")) {
    return 15u;  // fox
  }
  if (has("philosophy") || has("stoic") || has("seneca") || has("marcus") || has("plato") ||
      has("aristotle") || has("meditation") || has("wisdom") || has("ethics") || has("mind") ||
      has("psych") || has("brain") || has("think") || has("reason") || has("essay") || has("truth")) {
    return 6u;  // owl
  }
  if (has("manual") || has("guide") || has("book") || has("novel") || has("write") || has("writing") ||
      has("words") || has("grammar") || has("english") || has("literature") || has("classic") ||
      has("journal") || has("diary") || has("notes")) {
    return 4u;  // quill & book
  }

  return static_cast<uint8_t>((bookHash ^ (bookHash >> 8)) % kBookIconCount);
}

void warmBookIcon(uint32_t bookHash, uint8_t omniPart) {
#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
  if (bookHash == 0u) return;
  if (findCachedBookIcon(bookHash, omniPart) != nullptr) return;
  char path[64] = {};
  const int pn = (omniPart >= 1u)
                     ? std::snprintf(path, sizeof(path), "/inkcards/book_icons/%08lx_p%u.bin",
                                     static_cast<unsigned long>(bookHash), static_cast<unsigned>(omniPart))
                     : std::snprintf(path, sizeof(path), "/inkcards/book_icons/%08lx.bin",
                                     static_cast<unsigned long>(bookHash));
  if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(path)) return;

  uint8_t* buf = nullptr;
  HalFile f;
  if (Storage.openFileForRead("X4C", path, f) && f && f.size() == kBookIconBlobBytes) {
    buf = static_cast<uint8_t*>(heap_caps_malloc(kBookIconBlobBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (buf != nullptr) {
      const int got = f.read(buf, kBookIconBlobBytes);
      if (got != static_cast<int>(kBookIconBlobBytes)) {
        heap_caps_free(buf);
        buf = nullptr;
      }
    }
  }
  x4c::safeClose(f);

  auto& cache = bookIconCache();
  if (cache.size() >= kMaxCachedBookIcons) {
    if (cache.front().data != nullptr) heap_caps_free(cache.front().data);
    cache.erase(cache.begin());
  }
  cache.push_back(CachedBookIcon{bookHash, omniPart, buf});
#else
  (void)bookHash;
  (void)omniPart;
#endif
}

namespace {

const uint8_t* lookupCachedBookIcon(uint32_t bookHash, uint8_t omniPart) {
#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
  if (bookHash == 0u) return nullptr;
  const CachedBookIcon* entry = findCachedBookIcon(bookHash, omniPart);
  return (entry != nullptr) ? entry->data : nullptr;
#else
  (void)bookHash;
  (void)omniPart;
  return nullptr;
#endif
}

void blitTiltedBookIcon(const GfxRenderer& r, const uint8_t* bits, int size, int centerX, int centerY, float slope,
                        bool titleInk, bool useMedallion) {
  if (!bits) return;
  const uint32_t rowBytes = static_cast<uint32_t>(size / 8);
  const bool bgFill = !titleInk;
  const int halfSize = size / 2;
  if (useMedallion) {
    const int half = halfSize + (size >= 40 ? 4 : 3);
    const int bevel = 2 * half - 3;
    for (int dx = -half; dx <= half; ++dx) {
      const int px = centerX + dx;
      const int tiltDy = static_cast<int>(std::lroundf(static_cast<float>(dx) * slope));
      for (int dy = -half; dy <= half; ++dy) {
        const int adx = (dx < 0) ? -dx : dx;
        const int ady = (dy < 0) ? -dy : dy;
        if (adx + ady > bevel) continue;
        const bool onEdge = (adx == half || ady == half || (adx + ady) == bevel);
        r.drawPixel(px, centerY + dy + tiltDy, onEdge ? titleInk : bgFill);
      }
    }
  } else {
    // 1px 4-neighbor halo clears stray stipple/ornament pixels behind unboxed woodcuts.
    for (int gy = 0; gy < size; ++gy) {
      const uint8_t* rowPtr = bits + static_cast<size_t>(gy) * rowBytes;
      for (int gx = 0; gx < size; ++gx) {
        if (((rowPtr[gx >> 3] >> (7 - (gx & 7))) & 1u) == 0u) continue;
        const int dx = gx - halfSize;
        const int dy = gy - halfSize;
        const int tiltDy = static_cast<int>(std::lroundf(static_cast<float>(dx) * slope));
        const int px = centerX + dx;
        const int py = centerY + dy + tiltDy;
        r.drawPixel(px - 1, py, bgFill);
        r.drawPixel(px + 1, py, bgFill);
        r.drawPixel(px, py - 1, bgFill);
        r.drawPixel(px, py + 1, bgFill);
      }
    }
  }

  for (int gy = 0; gy < size; ++gy) {
    const uint8_t* rowPtr = bits + static_cast<size_t>(gy) * rowBytes;
    for (int gx = 0; gx < size; ++gx) {
      if (((rowPtr[gx >> 3] >> (7 - (gx & 7))) & 1u) == 0u) continue;
      const int dx = gx - halfSize;
      const int dy = gy - halfSize;
      const int tiltDy = static_cast<int>(std::lroundf(static_cast<float>(dx) * slope));
      r.drawPixel(centerX + dx, centerY + dy + tiltDy, titleInk);
    }
  }
}

}  // namespace

void drawIconOnBookPlate(const GfxRenderer& r, uint8_t iconIdx, int centerX, int centerY, bool isShelf, float slope,
                         bool titleInk, bool useMedallion) {
  constexpr uint32_t kShelfOffset = 0u;
  constexpr uint32_t kHomeOffset = 3200u;
  constexpr uint32_t kShelfBytes = 200u;  // 40x40 / 8
  constexpr uint32_t kHomeBytes = 128u;   // 32x32 / 8

  const uint8_t idx = static_cast<uint8_t>(iconIdx % kBookIconCount);
  const int size = isShelf ? 40 : 32;
  const uint32_t iconBytes = isShelf ? kShelfBytes : kHomeBytes;
  const uint32_t offset = (isShelf ? kShelfOffset : kHomeOffset) + static_cast<uint32_t>(idx) * iconBytes;

#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
  if (g_bookIconsAtlas == nullptr) return;
  const uint8_t* bits = g_bookIconsAtlas + offset;
  (void)iconBytes;
#else
  constexpr uint32_t kAtlasBytes = 5248u;
  uint8_t iconBuf[200] = {};
  HalFile f;
  if (!Storage.openFileForRead("X4C", "/screensavers/book_icons.bin", f) || !f || f.size() != kAtlasBytes ||
      !f.seek(offset) || f.read(iconBuf, iconBytes) != static_cast<int>(iconBytes)) {
    x4c::safeClose(f);
    return;
  }
  x4c::safeClose(f);
  const uint8_t* bits = iconBuf;
#endif

  blitTiltedBookIcon(r, bits, size, centerX, centerY, slope, titleInk, useMedallion);
}

void drawBookCoverEmblem(const GfxRenderer& r, uint32_t bookHash, uint8_t omniPart, uint8_t fallbackIconIdx,
                         int centerX, int centerY, bool isShelf, float slope, bool titleInk, bool useMedallion) {
  if (const uint8_t* cached = lookupCachedBookIcon(bookHash, omniPart)) {
    const int size = isShelf ? 40 : 32;
    const uint32_t offset = isShelf ? 0u : 200u;
    blitTiltedBookIcon(r, cached + offset, size, centerX, centerY, slope, titleInk, useMedallion);
    return;
  }
  drawIconOnBookPlate(r, fallbackIconIdx, centerX, centerY, isShelf, slope, titleInk, useMedallion);
}

}  // namespace x4c
