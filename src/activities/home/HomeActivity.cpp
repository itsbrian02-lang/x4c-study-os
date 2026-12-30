#include "HomeActivity.h"

#include <Bitmap.h>
#include <CoverToBmpConverter.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <BookLedger.h>
#include <ReadingStats.h>
#include <ReviewState.h>
#include <SystemPrefs.h>
#include <TimeUtil.h>
#include <Utf8Util.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Memory.h>
#include <Txt.h>
#include <Utf8.h>
#include <Xtc.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "RecentBooksStore.h"
#include "activities/X4cTheme.h"
#include "activities/boot_sleep/SleepActivity.h"
#include "activities/games/GamesActivity.h"
#include "activities/games/MorningEditionUtil.h"
#include "activities/inkcards/InkCardsActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/BookProgress.h"
#include "util/X4cStorage.h"

namespace {
const char* homeThemeName(uint8_t id) { return (id == 1u) ? "NIGHT" : "PAPER"; }

void saveHomeOsSettings(uint8_t newThemeId, uint8_t newSleepMode) {
  inkcards::SystemPrefs prefs;
  (void)x4c::loadSystemPrefs(prefs);
  prefs.themeId = (newThemeId == 0u) ? 0u : 1u;
  prefs.sleepPolarityMode = (newSleepMode == inkcards::kSleepModePin) ? inkcards::kSleepModePin : inkcards::kSleepModeCycle;
  prefs.sanitize();
  (void)x4c::saveSystemPrefs(prefs);
}

bool scanMorningEditionReady() {
  HalFile md = Storage.open("/MorningEdition");
  if (!md || !md.isDirectory()) {
    x4c::safeClose(md);
    return false;
  }
  bool ready = false;
  for (HalFile entry = md.openNextFile(); entry; entry = md.openNextFile()) {
    char eName[128] = {};
    entry.getName(eName, sizeof(eName));
    const bool isDir = entry.isDirectory();
    x4c::safeClose(entry);
    if (isDir || eName[0] == '\0' || eName[0] == '.') continue;
    std::string iso;
    std::string lbl;
    if (x4c::parseMorningEditionDate(eName, iso, lbl)) {
      ready = true;
      break;
    }
  }
  x4c::safeClose(md);
  return ready;
}

// Resolve highest-resolution existing cover BMP path (prefers full-res cover.bmp, then homeCoverHeight=400, then 226).
std::string findExistingCoverPath(const RecentBook& bk, int targetHeight) {
  if (bk.coverBmpPath.empty()) return "";
  if (Storage.exists(bk.coverBmpPath.c_str())) return bk.coverBmpPath;
  const std::string pHi = UITheme::getCoverThumbPath(bk.coverBmpPath, UITheme::getInstance().getMetrics().homeCoverHeight);
  if (!pHi.empty() && Storage.exists(pHi.c_str())) return pHi;
  const std::string p1 = UITheme::getCoverThumbPath(bk.coverBmpPath, targetHeight);
  if (!p1.empty() && Storage.exists(p1.c_str())) return p1;
  const std::string p2 = UITheme::getCoverThumbPath(bk.coverBmpPath, 226);
  if (!p2.empty() && Storage.exists(p2.c_str())) return p2;
  return "";
}

// Streams raw 224x284 1bpp strip (28 B/row, MSB-first, 1=white, 0=black) directly from SD
// using a 28-byte stack buffer (zero heap/Flash bitmap arrays, safeClose() only).
// Fails gracefully (leaves right band blank) if SD is unmounted or the file is missing/malformed.
std::string formatWithCommas(uint32_t v) {
  std::string raw = std::to_string(v);
  std::string out;
  const size_t n = raw.size();
  for (size_t i = 0; i < n; ++i) {
    if (i > 0 && ((n - i) % 3u) == 0u) out.push_back(',');
    out.push_back(raw[i]);
  }
  return out;
}

void streamHomeLeafBin(const GfxRenderer& r, const char* path, int boxLeft, int boxW, int bandY, int bandH, bool ink,
                       bool drawBit) {
  if (bandH <= 0 || boxW <= 0) return;
  constexpr uint32_t kRowBytes = 28u;    // 224 px / 8 (exact byte-aligned)
  constexpr uint32_t kWidth = 224u;
  constexpr uint32_t kHeight = 284u;
  constexpr uint32_t kExpectedBytes = kRowBytes * kHeight;  // 7,952 B
  HalFile f;
  if (!Storage.openFileForRead("HOME", path, f) || !f) {
    x4c::safeClose(f);
    return;
  }
  if (f.size() != kExpectedBytes) {
    x4c::safeClose(f);
    return;
  }
  // Fit full botanical silhouette (active ink bbox y=9..274 inside 224x284) without cropping.
  constexpr int kWinY = 6;
  constexpr int kWinW = static_cast<int>(kWidth);
  constexpr int kWinH = 272;
  const int padY = (bandH >= 180) ? 10 : 4;
  const int availW = std::max(16, boxW);
  const int availH = std::max(16, bandH - 2 * padY);
  int drawW = 0;
  int drawH = 0;
  if (availW * kWinH <= availH * kWinW) {
    drawW = availW;
    drawH = std::max(1, (availW * kWinH + (kWinW / 2)) / kWinW);
  } else {
    drawH = availH;
    drawW = std::max(1, (availH * kWinW + (kWinH / 2)) / kWinH);
  }
  const int destX = boxLeft + (boxW - drawW) / 2;
  const int destY = bandY + (bandH - drawH) / 2;

  // Single-pass 2-row streaming cache (56 B on stack, zero heap, zero backward seeks).
  uint8_t rowBuf[2][kRowBytes] = {};
  int cachedSy[2] = {-1, -1};
  int nextReadSy = 0;
  auto loadRow = [&](int targetSy) -> const uint8_t* {
    if (targetSy < 0 || targetSy >= static_cast<int>(kHeight)) return nullptr;
    if (cachedSy[0] == targetSy) return rowBuf[0];
    if (cachedSy[1] == targetSy) return rowBuf[1];
    if (targetSy < nextReadSy) return nullptr;
    const int slot = (cachedSy[0] <= cachedSy[1]) ? 0 : 1;
    while (nextReadSy <= targetSy) {
      if (f.read(rowBuf[slot], kRowBytes) != static_cast<int>(kRowBytes)) {
        x4c::safeClose(f);
        return nullptr;
      }
      cachedSy[slot] = nextReadSy;
      ++nextReadSy;
    }
    return rowBuf[slot];
  };

  for (int dy = 0; dy < drawH; ++dy) {
    const int sy0 = kWinY + (dy * kWinH) / drawH;
    const int sy1Raw = kWinY + ((dy + 1) * kWinH) / drawH;
    const int syEnd = std::min(static_cast<int>(kHeight), std::max(sy0 + 1, sy1Raw));
    const int rowSpan = std::min(2, syEnd - sy0);
    const uint8_t* src0 = loadRow(sy0);
    if (!src0) break;
    const uint8_t* src1 = (rowSpan >= 2) ? loadRow(sy0 + 1) : nullptr;
    if (rowSpan >= 2 && !src1) break;

    const int outY = destY + dy;
    int runStart = -1;
    for (int dx = 0; dx < drawW; ++dx) {
      const int sx0 = (dx * kWinW) / drawW;
      const int sx1Raw = ((dx + 1) * kWinW) / drawW;
      const int sxEnd = std::min(static_cast<int>(kWidth), std::max(sx0 + 1, sx1Raw));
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
      // 45% threshold preserves fine woodcut tips/stem without thickening diagonal hatching.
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
  x4c::safeClose(f);
}

std::string truncateToWidth(const GfxRenderer& r, int fontId, const std::string& text, int maxW) {
  if (maxW <= 12 || r.getTextWidth(fontId, text.c_str()) <= maxW) return text;
  std::string out = text;
  while (!out.empty() && r.getTextWidth(fontId, (out + "...").c_str()) > maxW) {
    const size_t prev = out.size();
    inkcards::utf8PopBack(out);
    if (out.size() >= prev) break;
  }
  return out.empty() ? "..." : (out + "...");
}

bool homeTitlesMatch(const std::string& a, const std::string& b) {
  auto norm = [](const std::string& s) {
    size_t i = 0u;
    size_t j = s.size();
    while (i < j && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    while (j > i && (s[j - 1u] == ' ' || s[j - 1u] == '\t' || s[j - 1u] == '\r' || s[j - 1u] == '\n')) --j;
    std::string out;
    out.reserve(j - i);
    for (size_t k = i; k < j; ++k) {
      const unsigned char c = static_cast<unsigned char>(s[k]);
      out.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c));
    }
    return out;
  };
  const std::string na = norm(a);
  const std::string nb = norm(b);
  if (na.empty() || nb.empty()) return false;
  if (na == nb) return true;
  const std::string& sh = na.size() < nb.size() ? na : nb;
  const std::string& lg = na.size() < nb.size() ? nb : na;
  const char sep = lg[sh.size()];
  return sh.size() >= 4u && lg.compare(0u, sh.size(), sh) == 0 &&
         (sep == ' ' || sep == '-' || sep == ':' || sep == '_');
}
// --- Home-scoped v2 Swiss-monograph drawing helpers (pure 1-bit, zero Flash bitmaps, zero heap) ---

void drawHomeFlameGlyph(const GfxRenderer& r, int x, int y, bool ink) {
  // 11x14 1-bit flame bitmask (28 bytes).
  static constexpr uint16_t kRows[14] = {
      0x020u, 0x060u, 0x070u, 0x0F0u, 0x1F0u, 0x3FAu, 0x5FEu,
      0x7FEu, 0x7BEu, 0xF1Eu, 0xE4Eu, 0x71Cu, 0x3F8u, 0x1F0u,
  };
  for (int row = 0; row < 14; ++row) {
    const uint16_t mask = kRows[row];
    int run = -1;
    for (int col = 0; col < 11; ++col) {
      const bool bitOn = ((mask >> (10 - col)) & 1u) != 0u;
      if (bitOn) {
        if (run < 0) run = col;
      } else if (run >= 0) {
        r.fillRect(x + run, y + row, col - run, 1, ink);
        run = -1;
      }
    }
    if (run >= 0) r.fillRect(x + run, y + row, 11 - run, 1, ink);
  }
}

void drawHomeHeaderV2(const GfxRenderer& r, int width, int barBottom, int sidePad, uint32_t streakDays, bool goalMet,
                      const char* clockStr, const char* battPctStr, bool showBattPct, uint16_t battPct,
                      const x4c::Palette& p) {
  const int boldLh = r.getLineHeight(UI_10_FONT_ID);
  const int smallLh = r.getLineHeight(SMALL_FONT_ID);
  const int boldY = std::max(2, (barBottom - boldLh) / 2);
  const int smallY = std::max(2, (barBottom - smallLh) / 2);

  int lx = sidePad;
  r.drawText(UI_10_FONT_ID, lx, boldY, "BOOKWORM", p.ink, EpdFontFamily::BOLD);
  lx += r.getTextWidth(UI_10_FONT_ID, "BOOKWORM", EpdFontFamily::BOLD) + 6;
  r.drawText(SMALL_FONT_ID, lx, smallY, x4c::kVersionStr, p.ink, EpdFontFamily::REGULAR);
  const int minCenterX = lx + r.getTextWidth(SMALL_FONT_ID, x4c::kVersionStr, EpdFontFamily::REGULAR) + 12;

  // Right cluster: Clock | Shrinking-joint battery | Pct
  int rx = width - sidePad;
  if (showBattPct && battPctStr && battPctStr[0] != '\0') {
    const int pw = r.getTextWidth(SMALL_FONT_ID, battPctStr, EpdFontFamily::REGULAR);
    rx -= pw;
    r.drawText(SMALL_FONT_ID, rx, smallY, battPctStr, p.ink, EpdFontFamily::REGULAR);
    rx -= 6;
  }
  rx -= 36;
  x4c::drawBatteryGlyph(r, rx, std::max(2, (barBottom - 12) / 2) + 1, battPct, p.ink);
  rx -= 8;
  if (clockStr && clockStr[0] != '\0') {
    const int cw = r.getTextWidth(SMALL_FONT_ID, clockStr, EpdFontFamily::REGULAR);
    rx -= cw;
    r.drawText(SMALL_FONT_ID, rx, smallY, clockStr, p.ink, EpdFontFamily::REGULAR);
    rx -= 10;
  }

  // Center goal-gated flame + streak (hidden until daily goal is met, never crowds right/left clusters).
  if (goalMet && streakDays > 0u) {
    const std::string stTxt = std::to_string(streakDays) + "D STREAK";
    const int sw = r.getTextWidth(SMALL_FONT_ID, stTxt.c_str(), EpdFontFamily::BOLD);
    const int totalCw = 15 + sw;
    const int cx = std::max(minCenterX, (width - totalCw) / 2);
    if (cx + totalCw <= rx) {
      drawHomeFlameGlyph(r, cx, std::max(2, (barBottom - 14) / 2), p.ink);
      r.drawText(SMALL_FONT_ID, cx + 15, smallY, stTxt.c_str(), p.ink, EpdFontFamily::BOLD);
    }
  }

  r.fillRect(0, barBottom, width, 2, p.ink);
}

int drawHomeBracketPill(const GfxRenderer& r, int x, int y, const char* text, bool filled, bool fg, bool bg) {
  const int sLh = r.getLineHeight(SMALL_FONT_ID);
  const std::string label = std::string("[ ") + text + " ]";
  const int tw = r.getTextWidth(SMALL_FONT_ID, label.c_str(), EpdFontFamily::BOLD);
  const int pw = tw + 12;
  const int ph = sLh + 2;
  if (filled) {
    r.fillRect(x, y, pw, ph, fg);
    r.drawText(SMALL_FONT_ID, x + 6, y + 1, label.c_str(), bg, EpdFontFamily::BOLD);
  } else {
    r.fillRect(x, y, pw, ph, bg);
    r.drawRect(x, y, pw, ph, 1, fg);
    r.drawText(SMALL_FONT_ID, x + 6, y + 1, label.c_str(), fg, EpdFontFamily::BOLD);
  }
  return pw;
}

void drawHomeSegmentedProgress(const GfxRenderer& r, int x, int y, int w, int h, int pct, const x4c::Palette& p) {
  const int clamped = std::max(0, std::min(100, pct));
  r.drawRect(x, y, w, h, 1, p.ink);
  const int innerX = x + 3;
  const int innerY = y + 3;
  const int innerW = std::max(0, w - 6);
  const int innerH = std::max(2, h - 6);
  constexpr int kSegPitch = 6;
  constexpr int kSegW = 4;
  const int totalSegs = std::max(1, (innerW + (kSegPitch - kSegW)) / kSegPitch);
  int filled = (totalSegs * clamped + 50) / 100;
  if (clamped > 0 && filled == 0) filled = 1;
  for (int i = 0; i < totalSegs; ++i) {
    const int sx = innerX + i * kSegPitch;
    if (sx + kSegW > x + w - 2) break;
    if (i < filled) {
      r.fillRect(sx, innerY, kSegW, innerH, p.ink);
    } else {
      for (int dy = 0; dy < innerH; dy += 2) {
        for (int dx = 0; dx < kSegW; dx += 2) {
          r.drawPixel(sx + dx + ((dy / 2) & 1), innerY + dy, p.ink);
        }
      }
    }
  }
}

void drawHomeGoalRingV2(const GfxRenderer& r, int cx, int cy, int outerR, int strokeW, uint32_t curMin,
                        uint32_t goalMin, const x4c::Palette& p) {
  const int innerR = std::max(8, outerR - strokeW);
  const int o2 = outerR * outerR;
  const int i2 = innerR * innerR;
  const bool met = (goalMin > 0u && curMin >= goalMin);
  const float frac = (goalMin == 0u) ? 0.0f : (met ? 1.0f : static_cast<float>(curMin) / static_cast<float>(goalMin));
  constexpr float kTwoPi = 6.2831853f;
  constexpr float kHalfPi = 1.5707963f;
  const float sweep = kTwoPi * frac;

  for (int dy = -outerR; dy <= outerR; ++dy) {
    for (int dx = -outerR; dx <= outerR; ++dx) {
      const int d2 = dx * dx + dy * dy;
      if (d2 > o2 || d2 < i2) continue;
      float ang = std::atan2(static_cast<float>(dy), static_cast<float>(dx)) + kHalfPi;
      if (ang < 0.0f) ang += kTwoPi;
      if (met || (frac > 0.0f && ang <= sweep)) {
        r.drawPixel(cx + dx, cy + dy, p.ink);
      } else if (((cx + dx + cy + dy) & 1) == 0) {
        // 50% checkerboard dither gives a crisp muted gray unfilled arc on 1-bit e-ink.
        r.drawPixel(cx + dx, cy + dy, p.ink);
      }
    }
  }

  if (met) {
    r.drawLine(cx - 7, cy - 11, cx - 2, cy - 6, 2, p.ink);
    r.drawLine(cx - 2, cy - 6, cx + 8, cy - 16, 2, p.ink);
    const int tw = r.getTextWidth(SMALL_FONT_ID, "DONE", EpdFontFamily::BOLD);
    r.drawText(SMALL_FONT_ID, cx - tw / 2, cy - 1, "DONE", p.ink, EpdFontFamily::BOLD);
  } else {
    const std::string txt = std::to_string(curMin) + "/" + std::to_string(goalMin) + "m";
    const int tw = r.getTextWidth(SMALL_FONT_ID, txt.c_str(), EpdFontFamily::BOLD);
    r.drawText(SMALL_FONT_ID, cx - tw / 2, cy - 17, txt.c_str(), p.ink, EpdFontFamily::BOLD);
    const int sw = r.getTextWidth(SMALL_FONT_ID, "GOAL", EpdFontFamily::REGULAR);
    r.drawText(SMALL_FONT_ID, cx - sw / 2, cy - 1, "GOAL", p.ink, EpdFontFamily::REGULAR);
  }
}

void drawHomeIconV2(const GfxRenderer& r, int iconKind, int x, int y, bool fg, bool bg) {
  switch (iconKind) {
    case 0:  // BOOKS (three upright spines)
      r.drawRect(x + 2, y + 3, 6, 18, 2, fg);
      r.fillRect(x + 4, y + 6, 2, 1, fg);
      r.drawRect(x + 9, y + 1, 6, 20, 2, fg);
      r.fillRect(x + 11, y + 4, 2, 1, fg);
      r.drawRect(x + 16, y + 5, 6, 16, 2, fg);
      r.fillRect(x + 18, y + 8, 2, 1, fg);
      break;
    case 1:  // NEWS (broadsheet newspaper)
      r.drawRect(x + 2, y + 3, 20, 18, 2, fg);
      r.fillRect(x + 5, y + 6, 14, 3, fg);
      r.fillRect(x + 5, y + 11, 6, 5, fg);
      r.fillRect(x + 13, y + 11, 6, 2, fg);
      r.fillRect(x + 13, y + 15, 6, 1, fg);
      r.fillRect(x + 5, y + 18, 14, 1, fg);
      break;
    case 2:  // STUDY (fanned flashcards)
      r.drawRect(x + 8, y + 2, 13, 16, 2, fg);
      r.fillRect(x + 3, y + 6, 14, 16, bg);
      r.drawRect(x + 3, y + 6, 14, 16, 2, fg);
      r.fillRect(x + 6, y + 10, 8, 2, fg);
      r.fillRect(x + 6, y + 14, 6, 1, fg);
      break;
    case 3:  // STATS (ascending trend line)
      r.fillRect(x + 3, y + 3, 2, 18, fg);
      r.fillRect(x + 3, y + 19, 18, 2, fg);
      r.drawLine(x + 6, y + 15, x + 11, y + 11, 2, fg);
      r.drawLine(x + 11, y + 11, x + 14, y + 13, 2, fg);
      r.drawLine(x + 14, y + 13, x + 19, y + 6, 2, fg);
      r.fillRect(x + 17, y + 6, 3, 1, fg);
      r.fillRect(x + 19, y + 6, 1, 3, fg);
      break;
    default:  // SYSTEM (gear)
      x4c::drawHomeIcon(r, 4, x, y, fg, bg);
      break;
  }
}

struct QuadPt {
  int x;
  int y;
};

struct Home3dBookGeo {
  QuadPt hl;
  QuadPt fr;
  QuadPt frBotR;
  QuadPt spBotH;
  bool coverFill;
  bool tooling;

  QuadPt frontPt(float u, float v) const {
    const float tx = static_cast<float>(hl.x) + static_cast<float>(fr.x - hl.x) * u;
    const float ty = static_cast<float>(hl.y) + static_cast<float>(fr.y - hl.y) * u;
    const float bxf = static_cast<float>(spBotH.x) + static_cast<float>(frBotR.x - spBotH.x) * u;
    const float byf = static_cast<float>(spBotH.y) + static_cast<float>(frBotR.y - spBotH.y) * u;
    return QuadPt{static_cast<int>(std::lroundf(tx + (bxf - tx) * v)),
                  static_cast<int>(std::lroundf(ty + (byf - ty) * v))};
  }
};

void fillHomeQuad(const GfxRenderer& r, const QuadPt pts[4], bool ink) {
  int yMin = pts[0].y;
  int yMax = pts[0].y;
  for (int i = 1; i < 4; ++i) {
    if (pts[i].y < yMin) yMin = pts[i].y;
    if (pts[i].y > yMax) yMax = pts[i].y;
  }
  for (int py = yMin; py <= yMax; ++py) {
    bool hasHit = false;
    float xMin = 0.0f;
    float xMax = 0.0f;
    for (int i = 0; i < 4; ++i) {
      const QuadPt& a = pts[i];
      const QuadPt& b = pts[(i + 1) & 3];
      if (a.y == b.y) continue;
      if ((a.y <= py && py < b.y) || (b.y <= py && py < a.y)) {
        const float ix = static_cast<float>(a.x) +
                         (static_cast<float>(py - a.y) * static_cast<float>(b.x - a.x)) /
                             static_cast<float>(b.y - a.y);
        if (!hasHit) {
          xMin = ix;
          xMax = ix;
          hasHit = true;
        } else {
          if (ix < xMin) xMin = ix;
          if (ix > xMax) xMax = ix;
        }
      }
    }
    if (hasHit) {
      const int xa = static_cast<int>(std::lroundf(xMin));
      const int xb = static_cast<int>(std::lroundf(xMax));
      if (xb >= xa) r.fillRect(xa, py, xb - xa + 1, 1, ink);
    }
  }
}

// Unified physical 3D 3/4-perspective clothbound book chassis shared by BOTH real projected EPUB covers
// and sculpted fallback covers (zero Flash bitmaps, zero heap).
Home3dBookGeo drawHome3dBookChassis(const GfxRenderer& r, int x, int y, int w, int h, const x4c::Palette& p,
                                   bool drawRibbon) {
  const bool coverFill = p.night ? p.bg : p.ink;
  const bool tooling = p.night ? p.ink : p.bg;
  const bool pageBg = p.bg;
  const bool pageLine = p.ink;

  const int topPad = y + 4;
  const int blX = x + 6;
  const int blY = topPad + 18;
  const int hlX = x + 31;
  const int hlY = topPad + 34;
  const int frX = x + w - 7;
  const int frY = topPad + 18;
  const int brX = frX - 24;
  const int brY = topPad + 3;

  const int frontH = std::max(84, h - 62);
  const QuadPt spBotL = {blX, blY + frontH - 6};
  const QuadPt spBotH = {hlX, hlY + frontH};
  const QuadPt frBotR = {frX, frY + frontH - 10};

  // 1. Grounded contact + cast stippled shadow receding back-right beneath the standing book.
  const QuadPt shPts[4] = {
      {spBotL.x + 2, spBotL.y + 5},
      {spBotH.x + 2, spBotH.y + 7},
      {frBotR.x + 10, frBotR.y + 4},
      {frBotR.x - 10, frBotR.y - 5},
  };
  int shYMin = shPts[0].y;
  int shYMax = shPts[0].y;
  for (int i = 1; i < 4; ++i) {
    if (shPts[i].y < shYMin) shYMin = shPts[i].y;
    if (shPts[i].y > shYMax) shYMax = shPts[i].y;
  }
  for (int sy = shYMin; sy <= shYMax; sy += 2) {
    bool hasHit = false;
    float xMin = 0.0f;
    float xMax = 0.0f;
    for (int i = 0; i < 4; ++i) {
      const QuadPt& a = shPts[i];
      const QuadPt& b = shPts[(i + 1) & 3];
      if (a.y != b.y && ((a.y <= sy && sy < b.y) || (b.y <= sy && sy < a.y))) {
        const float ix = static_cast<float>(a.x) +
                         (static_cast<float>(sy - a.y) * static_cast<float>(b.x - a.x)) /
                             static_cast<float>(b.y - a.y);
        if (!hasHit) {
          xMin = ix;
          xMax = ix;
          hasHit = true;
        } else {
          if (ix < xMin) xMin = ix;
          if (ix > xMax) xMax = ix;
        }
      }
    }
    if (hasHit) {
      const int xa = static_cast<int>(xMin);
      const int xb = static_cast<int>(xMax);
      for (int sx = xa + (((sy / 2) & 1) * 2); sx <= xb; sx += 2) {
        r.drawPixel(sx, sy, p.ink);
      }
    }
  }
  r.drawLine(spBotL.x, spBotL.y + 1, spBotH.x, spBotH.y + 1, 2, p.ink);
  r.drawLine(spBotH.x, spBotH.y + 1, frBotR.x, frBotR.y + 1, 2, p.ink);

  // 2. Top recessed fanned paper page block framed by dark outer board overhang lip + cloth headband.
  const QuadPt pageTopPts[4] = {{blX + 3, blY + 1}, {brX + 1, brY + 3}, {frX - 3, frY + 1}, {hlX, hlY - 1}};
  fillHomeQuad(r, pageTopPts, pageBg);
  for (int k = 1; k < 6; ++k) {
    const float t = static_cast<float>(k) / 6.0f;
    const int lx0 = static_cast<int>(std::lroundf(static_cast<float>(hlX) + static_cast<float>(blX + 3 - hlX) * t));
    const int ly0 = static_cast<int>(std::lroundf(static_cast<float>(hlY - 1) + static_cast<float>(blY + 1 - (hlY - 1)) * t));
    const int lx1 = static_cast<int>(std::lroundf(static_cast<float>(frX - 3) + static_cast<float>(brX + 1 - (frX - 3)) * t));
    const int ly1 = static_cast<int>(std::lroundf(static_cast<float>(frY + 1) + static_cast<float>(brY + 3 - (frY + 1)) * t));
    r.drawLine(lx0, ly0, lx1, ly1, 1, pageLine);
  }
  r.drawLine(blX + 1, blY - 1, brX, brY, 2, p.ink);
  r.drawLine(brX, brY, frX, frY - 1, 2, p.ink);
  r.fillRect(blX + 10, blY + 2, 10, 3, p.ink);

  // 3. Curved rounded left spine with cylindrical halftone shading, raised cords, and diamonds.
  const QuadPt spinePts[4] = {{blX, blY}, {hlX, hlY}, spBotH, spBotL};
  fillHomeQuad(r, spinePts, coverFill);
  for (int rowFrac = 6; rowFrac < 95; rowFrac += 3) {
    const float t = static_cast<float>(rowFrac) / 100.0f;
    const float syL = static_cast<float>(blY) + static_cast<float>(spBotL.y - blY) * t;
    const float syR = static_cast<float>(hlY) + static_cast<float>(spBotH.y - hlY) * t;
    for (int uI : {14, 24, 34}) {
      if (uI == 14 || ((rowFrac / 3) & 1) == 0) {
        const float u = static_cast<float>(uI) / 100.0f;
        const int sx = static_cast<int>(std::lroundf(static_cast<float>(blX) + static_cast<float>(hlX - blX) * u));
        const int sy = static_cast<int>(std::lroundf(syL + (syR - syL) * u));
        r.drawPixel(sx, sy, tooling);
      }
    }
  }
  for (int k = 1; k < 5; ++k) {
    const float t = static_cast<float>(k) / 5.0f;
    const int cy0 = static_cast<int>(std::lroundf(static_cast<float>(blY) + static_cast<float>(spBotL.y - blY) * t));
    const int cy1 = static_cast<int>(std::lroundf(static_cast<float>(hlY) + static_cast<float>(spBotH.y - hlY) * t));
    r.drawLine(blX + 2, cy0 - 2, hlX - 2, cy1 - 2, 1, tooling);
    r.drawLine(blX + 2, cy0, hlX - 2, cy1, 1, coverFill);
    r.drawLine(blX + 2, cy0 + 2, hlX - 2, cy1 + 2, 1, tooling);
    if (k < 4) {
      const float dt = (static_cast<float>(k) + 0.5f) / 5.0f;
      const int dx = (blX + hlX) / 2;
      const float topMidY = static_cast<float>(blY + hlY) * 0.5f;
      const float botMidY = static_cast<float>(spBotL.y + spBotH.y) * 0.5f;
      const int dy = static_cast<int>(std::lroundf(topMidY + (botMidY - topMidY) * dt));
      for (int d = -2; d <= 2; ++d) {
        const int sp = 2 - std::abs(d);
        r.drawPixel(dx - sp, dy + d, tooling);
        r.drawPixel(dx + sp, dy + d, tooling);
      }
    }
  }
  r.drawLine(blX, blY, spBotL.x, spBotL.y, 2, p.ink);
  r.drawLine(blX, blY, hlX, hlY, 2, p.ink);
  r.drawLine(spBotL.x, spBotL.y, spBotH.x, spBotH.y, 2, p.ink);

  // 4. Angled front board + hinge groove + crisp outer rim.
  const QuadPt frontPts[4] = {{hlX, hlY}, {frX, frY}, frBotR, spBotH};
  fillHomeQuad(r, frontPts, coverFill);
  r.drawLine(hlX + 2, hlY + 2, spBotH.x + 2, spBotH.y - 2, 1, tooling);
  r.drawLine(hlX, hlY, frX, frY, 2, p.ink);
  r.drawLine(frX, frY, frBotR.x, frBotR.y, 2, p.ink);
  r.drawLine(spBotH.x, spBotH.y, frBotR.x, frBotR.y, 2, p.ink);
  r.drawLine(hlX, hlY, spBotH.x, spBotH.y, 2, p.ink);

  const Home3dBookGeo geo = {{hlX, hlY}, {frX, frY}, frBotR, spBotH, coverFill, tooling};

  // 5. Hanging V-notched bookmark ribbon emerging from inside bottom board lip.
  if (drawRibbon && h >= 120) {
    const QuadPt rb = geo.frontPt(0.28f, 1.0f);
    constexpr int kRibW = 10;
    constexpr int kRibH = 16;
    for (int ry = 0; ry < kRibH; ++ry) {
      const int notch = (ry >= kRibH - 5) ? (ry - (kRibH - 5)) : 0;
      if (notch == 0) {
        r.fillRect(rb.x, rb.y + ry, kRibW, 1, p.ink);
        if (!p.night) {
          r.drawPixel(rb.x + 1, rb.y + ry, tooling);
          r.drawPixel(rb.x + kRibW - 2, rb.y + ry, tooling);
        }
      } else {
        const int sw = std::max(1, (kRibW / 2) - notch);
        r.fillRect(rb.x, rb.y + ry, sw, 1, p.ink);
        r.fillRect(rb.x + kRibW - sw, rb.y + ry, sw, 1, p.ink);
      }
    }
  }
  return geo;
}

// Projects a real EPUB cover Bitmap flush onto the angled 3D front board (single sequential pass via
// Bitmap::readNextRow + RowWindow, exact half-open [ceil(y0), ceil(y1)) vertical partitioning for zero holes
// at any scale, 2x2 Bayer ordered dither, physical positive polarity in both themes).
bool projectRealCoverOnto3dBoard(const GfxRenderer& r, const Bitmap& bmp, const Home3dBookGeo& geo,
                                 const x4c::Palette& p) {
  const int bw = bmp.getWidth();
  const int bh = bmp.getHeight();
  const int rowBytes = bmp.getRowBytes();
  if (bw <= 0 || bh <= 0 || rowBytes <= 0) return false;

  const size_t dataBytes = static_cast<size_t>((bw + 3) / 4);
  auto rowBuf = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(rowBytes));
  auto rowData = makeUniqueNoThrow<uint8_t[]>(dataBytes);
  if (!rowBuf || !rowData) return false;

  const QuadPt q[4] = {geo.frontPt(0.065f, 0.032f), geo.frontPt(0.960f, 0.032f), geo.frontPt(0.960f, 0.968f),
                       geo.frontPt(0.065f, 0.968f)};
  const int xl = q[0].x;
  const int xr = q[1].x;
  const int spanX = std::max(1, xr - xl);
  const float ytL = static_cast<float>(q[0].y);
  const float ytR = static_cast<float>(q[1].y);
  const float ybL = static_cast<float>(q[3].y);
  const float ybR = static_cast<float>(q[2].y);

  // Aspect-fill center crop matching the projected jacket face.
  const float targetAspect = static_cast<float>(spanX) / std::max(1.0f, static_cast<float>(q[3].y - q[0].y));
  const float srcAspect = static_cast<float>(bw) / static_cast<float>(bh);
  float cropX0 = 0.0f;
  float cropY0 = 0.0f;
  float cropW = static_cast<float>(bw);
  float cropH = static_cast<float>(bh);
  if (!bmp.is1Bit()) {
    if (srcAspect > targetAspect) {
      cropW = static_cast<float>(bh) * targetAspect;
      cropX0 = (static_cast<float>(bw) - cropW) * 0.5f;
    } else if (srcAspect < targetAspect) {
      cropH = static_cast<float>(bw) / targetAspect;
      cropY0 = (static_cast<float>(bh) - cropH) * 0.5f;
    }
  }

  // Clear jacket face to physical white paper (so covers stay natural positive artwork in Night Ink).
  fillHomeQuad(r, q, false);

  static constexpr uint8_t kBayer[2][2] = {{0u, 2u}, {3u, 1u}};
  const bool topDown = bmp.isTopDown();
  const int cropYMin = static_cast<int>(cropY0);
  const int cropYMax = std::min(bh - 1, static_cast<int>(std::ceil(cropY0 + cropH)) - 1);

  for (int bmpRow = 0; bmpRow < bh; ++bmpRow) {
    std::memset(rowData.get(), 0, dataBytes);
    if (bmp.readNextRow(rowData.get(), rowBuf.get()) != BmpReaderError::Ok) {
      return false;
    }
    const int sy = topDown ? bmpRow : (bh - 1 - bmpRow);
    if (sy < cropYMin || sy > cropYMax) continue;

    const float v0 = std::max(0.0f, (static_cast<float>(sy) - cropY0) / cropH);
    const float v1 = std::min(1.0f, (static_cast<float>(sy + 1) - cropY0) / cropH);
    if (v1 <= v0) continue;

    for (int dx = xl; dx <= xr; ++dx) {
      const float u = static_cast<float>(dx - xl) / static_cast<float>(spanX);
      const float yt = ytL + (ytR - ytL) * u;
      const float yb = ybL + (ybR - ybL) * u;
      const float spanY = std::max(1.0f, yb - yt);
      const int dy0 = static_cast<int>(std::ceil(yt + spanY * v0));
      const int dy1 = static_cast<int>(std::ceil(yt + spanY * v1));
      if (dy1 <= dy0) continue;

      int sx = static_cast<int>(cropX0 + u * cropW);
      if (sx < 0) sx = 0;
      if (sx >= bw) sx = bw - 1;
      const uint8_t lvl = static_cast<uint8_t>((rowData[static_cast<size_t>(sx >> 2)] >> (6 - ((sx & 3) * 2))) & 3u);
      for (int dy = dy0; dy < dy1; ++dy) {
        bool isBlack = false;
        if (lvl == 0u) {
          isBlack = true;
        } else if (lvl == 1u) {
          isBlack = (kBayer[dy & 1][dx & 1] < 3u);
        } else if (lvl == 2u) {
          isBlack = (kBayer[dy & 1][dx & 1] == 0u);
        }
        r.drawPixel(dx, dy, isBlack);
      }
    }
  }

  // Crisp physical hinge crease shadow & jacket hairline frame inside the board lip.
  r.drawLine(q[0].x, q[0].y, q[3].x, q[3].y, 1, true);
  const bool frameInk = p.night ? p.ink : true;
  for (int i = 0; i < 4; ++i) {
    const QuadPt& a = q[i];
    const QuadPt& b = q[(i + 1) & 3];
    r.drawLine(a.x, a.y, b.x, b.y, 1, frameInk);
  }
  return true;
}

// Sculpted clothbound cover tooling + centered title medallion when no real cover BMP exists.
void drawHomeLeatherFallbackCover(const GfxRenderer& r, int x, int y, int w, int h, const char* title,
                                  const x4c::Palette& p, bool drawRibbon) {
  const Home3dBookGeo geo = drawHome3dBookChassis(r, x, y, w, h, p, drawRibbon);
  const bool coverFill = geo.coverFill;
  const bool tooling = geo.tooling;

  static constexpr float kInsets[2][2] = {{0.08f, 0.05f}, {0.13f, 0.085f}};
  for (int i = 0; i < 2; ++i) {
    const float iu = kInsets[i][0];
    const float iv = kInsets[i][1];
    const QuadPt c0 = geo.frontPt(iu, iv);
    const QuadPt c1 = geo.frontPt(1.0f - iu, iv);
    const QuadPt c2 = geo.frontPt(1.0f - iu, 1.0f - iv);
    const QuadPt c3 = geo.frontPt(iu, 1.0f - iv);
    r.drawLine(c0.x, c0.y, c1.x, c1.y, 1, tooling);
    r.drawLine(c1.x, c1.y, c2.x, c2.y, 1, tooling);
    r.drawLine(c2.x, c2.y, c3.x, c3.y, 1, tooling);
    r.drawLine(c3.x, c3.y, c0.x, c0.y, 1, tooling);
  }

  for (int iv = 12; iv <= 88; iv += 5) {
    const float v = static_cast<float>(iv) / 100.0f;
    const float uShift = (((iv / 5) & 1) != 0) ? 0.025f : 0.0f;
    for (int iu = 17; iu <= 83; iu += 6) {
      const float u = static_cast<float>(iu) / 100.0f + uShift;
      const QuadPt pt = geo.frontPt(u, v);
      r.drawPixel(pt.x, pt.y, tooling);
    }
  }

  const QuadPt mc = geo.frontPt(0.5f, 0.46f);
  const int pw = std::max(28, static_cast<int>(static_cast<float>(geo.fr.x - geo.hl.x) * 0.78f));
  const int textAvail = std::max(12, pw - 8);
  const int sLh = r.getLineHeight(SMALL_FONT_ID);
  const char* safeTitle = (title && title[0] != '\0') ? title : "Untitled";
  const auto lines = r.wrappedText(SMALL_FONT_ID, safeTitle, textAvail, 3);
  const int lineCount = std::max(1, static_cast<int>(lines.size()));
  const int ph = std::max(56, lineCount * sLh + 22);
  const int px0 = mc.x - pw / 2;
  const int py0 = mc.y - ph / 2;
  r.fillRect(px0, py0, pw, ph, coverFill);
  r.drawRect(px0, py0, pw, ph, 1, tooling);
  r.fillRect(mc.x - 14, py0 + 6, 28, 1, tooling);
  r.fillRect(mc.x - 14, py0 + ph - 7, 28, 1, tooling);
  int ty = py0 + (ph - static_cast<int>(lines.size()) * sLh) / 2;
  for (const auto& rawLn : lines) {
    const std::string ln = truncateToWidth(r, SMALL_FONT_ID, rawLn, textAvail);
    const int lw = r.getTextWidth(SMALL_FONT_ID, ln.c_str(), EpdFontFamily::BOLD);
    r.drawText(SMALL_FONT_ID, px0 + std::max(3, (pw - lw) / 2), ty, ln.c_str(), tooling, EpdFontFamily::BOLD);
    ty += sLh;
  }
}

// Draws the real EPUB cover bitmap projected directly onto the unified 3D hardcover book chassis.
bool drawRealCoverOn3dBook(const GfxRenderer& r, const RecentBook& bk, int x, int y, int maxW, int maxH,
                           bool drawRibbon, const x4c::Palette& pal, uint8_t activeOmniPart = 0u) {
  std::string path;
  if (activeOmniPart > 0u) {
    char omniBuf[64] = {};
    if (x4c::resolveOmnibusCoverPath(bk.path.c_str(), activeOmniPart, omniBuf, sizeof(omniBuf))) {
      path = omniBuf;
    }
  }
  if (path.empty()) {
    path = findExistingCoverPath(bk, maxH);
  }
  if (path.empty()) return false;

  HalFile cf;
  bool drawn = false;
  if (Storage.openFileForRead("HOME", path, cf) && cf) {
    Bitmap bmp(cf);
    if (bmp.parseHeaders() == BmpReaderError::Ok && bmp.getWidth() > 0 && bmp.getHeight() > 0) {
      const Home3dBookGeo geo = drawHome3dBookChassis(r, x, y, maxW, maxH, pal, drawRibbon);
      drawn = projectRealCoverOnto3dBoard(r, bmp, geo, pal);
    }
  }
  x4c::safeClose(cf);
  return drawn;
}

}  // namespace

int HomeActivity::getMenuItemCount() const {
  if (coverGridUi) {
    int count = 4;  // File Browser, Library, File transfer, Settings
    if (!recentBooks.empty()) count += static_cast<int>(recentBooks.size());
    if (slotItem() != HomeMenuItem::NONE) count++;
    return count;
  }
  // X4C OS v14.2 deliberate 5-item editorial Home index (01 BOOKS..05 SYSTEM).
  return static_cast<int>(recentBooks.size()) + 5;
}

void HomeActivity::loadRecentBooks(int maxBooks) {
  recentBooks.clear();
  const auto& books = RECENT_BOOKS.getBooks();
  recentBooks.reserve(coverGridUi ? maxBooks : std::min(static_cast<int>(books.size()), maxBooks));

  for (const RecentBook& book : books) {
    // Limit to maximum number of recent books
    if (recentBooks.size() >= maxBooks) {
      break;
    }

    // Skip if file no longer exists
    if (RecentBooksStore::isMissing(book)) {
      continue;
    }

    // Keep the current file on its card; other recents follow Library eligibility.
    if (!recentBooks.empty() && !library::isLibraryBookFile(book.path)) continue;

    recentBooks.push_back(book);
  }
}

void HomeActivity::fillCoverGridFromLibrary() {
  if (recentBooks.size() >= CoverGridHomeUi::MAX_BOOKS) return;
  // Keep the index and record together off the task stack; reuse for every row.
  struct LibraryReader {
    library::LibraryIndexFile index;
    library::ClixRecord record;
  };
  auto reader = makeUniqueNoThrow<LibraryReader>();
  if (!reader) {
    LOG_ERR("HOME", "OOM: library index");
    return;
  }
  auto& index = reader->index;
  auto& record = reader->record;
  if (!index.open(library::libraryIndexPath())) {
    index.close();
    GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
    library::BuildStats stats;
    if (!library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0) ||
        !index.open(library::libraryIndexPath())) {
      LOG_ERR("HOME", "Cannot populate cover grid from library");
      return;
    }
  }
  for (uint16_t row = 0; row < index.bookCount() && recentBooks.size() < CoverGridHomeUi::MAX_BOOKS; ++row) {
    RecentBook book;
    if (!index.readRecord(index.ordinalForRow(library::SortOrder::RecentDesc, row), record) ||
        !index.readPath(record, book.path))
      continue;
    if (std::any_of(recentBooks.begin(), recentBooks.end(),
                    [&](const RecentBook& existing) { return existing.path == book.path; }) ||
        RecentBooksStore::isMissing(book))
      continue;
    if (!index.readTitle(record, book.title) && !index.readName(record, book.title)) continue;
    index.readAuthor(record, book.author);
    if (index.ioFailed()) break;
    recentBooks.push_back(std::move(book));
  }
}

// Books whose cover could not be made this boot; not tried again on every
// return to Home.
static std::vector<std::string> gridCoverFailures;

static bool gridCoverFailed(const std::string& path) {
  return std::find(gridCoverFailures.begin(), gridCoverFailures.end(), path) != gridCoverFailures.end();
}

void HomeActivity::resolveGridCoverPaths() {
  for (auto& book : recentBooks) {
    if (gridCoverFailed(book.path)) {
      book.coverBmpPath.clear();
      continue;
    }
    if (!book.coverBmpPath.empty()) continue;
    // Constructors only derive cache paths; no metadata parsing or image generation.
    // Keep these large objects off the task stack and release each before the next book.
    if (FsHelpers::hasReflowableBookExtension(book.path)) {
      auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint");
      if (!epub) {
        LOG_ERR("HOME", "OOM: EPUB thumbnail path");
        continue;
      }
      book.coverBmpPath = epub->getThumbBmpPath();
    } else if (FsHelpers::hasXtcExtension(book.path)) {
      auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint");
      if (!xtc) {
        LOG_ERR("HOME", "OOM: XTC thumbnail path");
        continue;
      }
      book.coverBmpPath = xtc->getThumbBmpPath();
    }
  }
}

void HomeActivity::loadGridCover(RecentBook& book, int height, bool& showingLoading, Rect& popupRect) {
  if (gridCoverFailed(book.path)) {
    book.coverBmpPath.clear();
    return;
  }
  if (!book.coverBmpPath.empty() && Storage.exists(UITheme::getCoverThumbPath(book.coverBmpPath, height).c_str()))
    return;

  const auto showLoadingOnce = [&] {
    if (showingLoading) return;
    showingLoading = true;
    popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
    GUI.fillPopupProgress(renderer, popupRect, 0);
  };

  // Only one parser lives at a time; EPUB/XTC objects exceed the stack budget.
  if (FsHelpers::hasReflowableBookExtension(book.path)) {
    auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint");
    if (!epub) {
      LOG_ERR("HOME", "OOM: cover EPUB");
      return;
    }
    book.coverBmpPath = epub->getThumbBmpPath();
    const auto thumbPath = epub->getThumbBmpPath(height);
    if (Storage.exists(thumbPath.c_str())) return;

    const bool isTextBook = Txt::isTxtOrMd(book.path);
    const auto companionCover = isTextBook ? Txt::findCompanionCoverImage(book.path) : std::string();
    if (isTextBook && companionCover.empty()) {
      gridCoverFailures.push_back(book.path);
      book.coverBmpPath.clear();
      return;
    }

    showLoadingOnce();
    if (isTextBook) {
      epub->setupCacheDir();
      if (CoverToBmpConverter::coverFileToBmpFile(companionCover, thumbPath, height)) return;
    } else if (epub->generateThumbBmpFromSource(height)) {
      return;
    }
  } else if (FsHelpers::hasXtcExtension(book.path)) {
    auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint");
    if (!xtc) {
      LOG_ERR("HOME", "OOM: cover XTC");
      return;
    }
    book.coverBmpPath = xtc->getThumbBmpPath();
    if (Storage.exists(xtc->getThumbBmpPath(height).c_str())) return;
    if (xtc->load()) {
      showLoadingOnce();
      if (xtc->generateThumbBmp(height)) return;
    }
  }
  gridCoverFailures.push_back(book.path);
  book.coverBmpPath.clear();
}

bool HomeActivity::loadRecentCovers(int coverHeight) {
  recentsLoading = true;
  bool gridChanged = false;
  bool showingLoading = false;
  Rect popupRect;

  int progress = 0;
  for (RecentBook& book : recentBooks) {
    // The cover grid shares one slot size; generating at any other height
    // would rescale the dithered thumb at draw time and alias badly.
    const int thumbHeight = coverGridUi ? coverGridUi->thumbHeightFor() : coverHeight;
    if (coverGridUi) {
      const bool hadPath = !book.coverBmpPath.empty();
      loadGridCover(book, thumbHeight, showingLoading, popupRect);
      gridChanged = gridChanged || showingLoading || hadPath != !book.coverBmpPath.empty();
      ++progress;
      if (showingLoading) GUI.fillPopupProgress(renderer, popupRect, progress * 100 / recentBooks.size());
      continue;
    }
    if (!book.coverBmpPath.empty()) {
      std::string coverPath = UITheme::getCoverThumbPath(book.coverBmpPath, thumbHeight);
      if (!Storage.exists(coverPath.c_str())) {
        // If epub/txt/md, try to load the metadata for title/author and cover
        if (FsHelpers::hasReflowableBookExtension(book.path)) {
          Epub epub(book.path, "/.crosspoint");
          // Skip loading css since we only need metadata here
          const bool cacheLoaded = epub.load(false, true);

          // Try to generate thumbnail image for Continue Reading card
          if (!showingLoading) {
            showingLoading = true;
            popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
          }
          GUI.fillPopupProgress(renderer, popupRect, 10 + progress * (90 / recentBooks.size()));
          // Without a book cache (e.g. after "Delete Book Cache") there is no cached metadata,
          // so read the cover location straight from the EPUB.
          bool success =
              cacheLoaded ? epub.generateThumbBmp(thumbHeight) : epub.generateThumbBmpFromSource(thumbHeight);
          // A cache moved from older firmware leaves the stored path stale.
          book.coverBmpPath = success ? epub.getThumbBmpPath() : "";
          RECENT_BOOKS.updateBook(book.path, book.title, book.author, book.coverBmpPath);
          coverRendered = false;
          requestUpdate();
        } else if (FsHelpers::hasXtcExtension(book.path)) {
          // Handle XTC file
          Xtc xtc(book.path, "/.crosspoint");
          if (xtc.load()) {
            // Try to generate thumbnail image for Continue Reading card
            if (!showingLoading) {
              showingLoading = true;
              popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
            }
            GUI.fillPopupProgress(renderer, popupRect, 10 + progress * (90 / recentBooks.size()));
            bool success = xtc.generateThumbBmp(thumbHeight);
            if (!success) {
              RECENT_BOOKS.updateBook(book.path, book.title, book.author, "");
              book.coverBmpPath = "";
            }
            coverRendered = false;
            requestUpdate();
          }
        }
      }
    }
    progress++;
  }

  recentsLoaded = true;
  recentsLoading = false;
  return gridChanged;
}

void HomeActivity::onEnter() {
  Activity::onEnter();

  hasOpdsServers = OPDS_STORE.hasServers();
  // Plugin System is the global opt-in. Once enabled, expose the Plugins entry
  // even when no SD plugins are installed yet so Plugin Hub can be installed
  // from inside the Plugins screen (or users can sideload plugins manually).
  hasPlugins = SETTINGS.pluginsEnabled != 0;

  const auto& metrics = UITheme::getInstance().getMetrics();
  if (UITheme::getInstance().hasCoverGridHome()) {
    // Screen-lifetime interaction tables and component properties exceed the stack budget.
    coverGridUi = makeUniqueNoThrow<CoverGridHomeUi>(renderer);
    if (!coverGridUi) LOG_ERR("HOME", "OOM: cover grid UI; using standard home");
  }
  loadRecentBooks(coverGridUi ? CoverGridHomeUi::MAX_BOOKS : metrics.homeRecentBooksCount);
  hasContinueReading = !recentBooks.empty();
  if (coverGridUi) {
    fillCoverGridFromLibrary();
    resolveGridCoverPaths();
    const HomeMenuItem slot = slotItem();
    coverGridUi->begin(recentBooks,
                       slot == HomeMenuItem::PLUGINS        ? CoverGridHomeUi::SlotTab::PLUGINS
                       : slot == HomeMenuItem::OPDS_BROWSER ? CoverGridHomeUi::SlotTab::OPDS
                                                            : CoverGridHomeUi::SlotTab::NONE,
                       hasContinueReading);
  } else if (hasContinueReading &&
             (SETTINGS.uiTheme == CrossPointSettings::LYRA || SETTINGS.uiTheme == CrossPointSettings::COVER_GRID)) {
    continueReadingProgress = loadBookProgress(recentBooks.front().path);
  }

  // Always load real reading progress on Home hero card (not only Lyra/CoverGrid).
  if (hasContinueReading && !recentBooks.empty() && continueReadingProgress < 0) {
    continueReadingProgress = loadBookProgress(recentBooks.front().path);
  }
  // Load persisted themeId (defaults to Night Ink = 1 on fresh boot) + streak badge.
  homeThemeId = 1u;
  homeStreakDays = 0u;
  homeBestStreakDays = 0u;
  homeBooksFinished = 0u;
  homeTotalMinutes = 0u;
  homeLastBookMinutes = 0u;
  homeLastBookMatched = false;
  homeLastBookOmniDone = 0u;
  homeLastBookOmniTotal = 0u;
  homeLastBookTitle.clear();
  homeTodayPages = 0u;
  homeTotalPages = 0u;
  homeTodayMinutes = 0u;
  homeDailyGoalMinutes = inkcards::kDefaultDailyGoalMinutes;
  homeSleepPolarityMode = 0u;
  homeMorningEdReady = false;
  {
    inkcards::SystemPrefs prefs;
    (void)x4c::loadSystemPrefs(prefs);
    homeThemeId = prefs.themeId;
    homeSleepPolarityMode = prefs.sleepPolarityMode;
    SleepActivity::setSleepPolarityMode(prefs.sleepPolarityMode);
    SleepActivity::setSleepMask(prefs.sleepArtMask);
    SleepActivity::setPinnedArt(prefs.pinnedSleepSlot);

    uint32_t today = x4c::rtcTodayEpochDay();
    inkcards::ReadingStats rs;
    if (x4c::loadReadingStats(rs)) {
      today = rs.resolveEffectiveDay(today);
      if (today != 0u && rs.lastReadDay != 0u && today > rs.lastReadDay) {
        rs.rolloverToDay(today);
      }
      homeStreakDays = rs.streakDays;
      homeBestStreakDays = rs.bestStreakDays > rs.streakDays ? rs.bestStreakDays : rs.streakDays;
      homeBooksFinished = rs.booksFinished;
      homeTotalMinutes = rs.totalMinutes;
      homeLastBookMinutes = rs.lastBookMinutes;
      homeLastBookTitle = rs.lastBookTitle;
      homeTodayPages = rs.todayPages;
      homeTotalPages = rs.totalPages;
      homeTodayMinutes = rs.todayMinutes;
      homeDailyGoalMinutes = rs.dailyGoalMinutes >= inkcards::kMinDailyGoalMinutes
                                 ? rs.dailyGoalMinutes
                                 : inkcards::kDefaultDailyGoalMinutes;
    }
    homeMorningEdReady = scanMorningEditionReady();

    // Per-book reading time lookup from books_stats.rev (BKLD v2).
    if (!recentBooks.empty()) {
      inkcards::BookLedger ledger;
      if (x4c::loadBookLedger(ledger)) {
        const uint32_t bh = inkcards::BookLedger::computeBookHash(recentBooks.front().path, recentBooks.front().title);
        const auto* rec = ledger.find(bh);
        if (rec != nullptr) {
          homeLastBookMinutes = rec->totalMinutes();
          homeLastBookMatched = true;
          if (rec->omnibusSubCount >= 2u) {
            homeLastBookOmniDone = rec->completedSubBookCount();
            homeLastBookOmniTotal = rec->omnibusSubCount;
          }
        }
      }
    }
  }

  const auto base = static_cast<int>(recentBooks.size());
  selectorIndex = initialMenuItem == HomeMenuItem::NONE ? 0 : base + menuItemToIndex(initialMenuItem, slotItem());
  lastRenderedClockMinute = -1;

  // Trigger first update
  requestUpdate();
}

void HomeActivity::onExit() {
  Activity::onExit();

  coverGridUi.reset();

  // Free the stored cover buffer if any
  freeCoverBuffer();
}

bool HomeActivity::storeCoverBuffer() {
  // render() must have already set the cover rect; without it we'd be back to
  // cloning the whole framebuffer.
  if (coverRectW <= 0 || coverRectH <= 0) return false;
  freeCoverBuffer();
  const size_t needed = renderer.getRegionByteSize(coverRectX, coverRectY, coverRectW, coverRectH);
  if (needed == 0) return false;
  coverBuffer = static_cast<uint8_t*>(malloc(needed));
  if (!coverBuffer) {
    LOG_ERR("HOME", "OOM: cover buffer (%u bytes)", (unsigned)needed);
    return false;
  }
  coverBufferSize = needed;
  coverBufferInverted = display.isInverted();
  if (!renderer.copyRegionToBuffer(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize)) {
    free(coverBuffer);
    coverBuffer = nullptr;
    coverBufferSize = 0;
    return false;
  }
  return true;
}

bool HomeActivity::restoreCoverBuffer() {
  if (!coverBuffer || coverRectW <= 0 || coverRectH <= 0) return false;
  return renderer.copyBufferToRegion(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize);
}

void HomeActivity::freeCoverBuffer() {
  if (coverBuffer) {
    free(coverBuffer);
    coverBuffer = nullptr;
  }
  coverBufferSize = 0;
  coverBufferStored = false;
}

void HomeActivity::loop() {
  if (!coverGridUi) {
    struct tm clk = {};
    if (halClock.localTime(clk) && clk.tm_year >= 120) {
      const int curMin = clk.tm_hour * 60 + clk.tm_min;
      if (lastRenderedClockMinute >= 0 && curMin != lastRenderedClockMinute) {
        lastRenderedClockMinute = curMin;
        requestUpdate();
      }
    }
  }
  const int menuCount = getMenuItemCount();
  const auto& metrics = UITheme::getInstance().getMetrics();

  auto activateSelection = [this] {
    if (selectorIndex < recentBooks.size()) {
      onRecentBookSelected(recentBooks[selectorIndex].path);
      return;
    }
    const int menuIndex = selectorIndex - static_cast<int>(recentBooks.size());
    switch (indexToMenuItem(menuIndex, slotItem())) {
      case HomeMenuItem::FILE_BROWSER:
      case HomeMenuItem::LIBRARY:
        activityManager.goToBooks();
        break;
      case HomeMenuItem::PLUGINS:
        onPluginsOpen();
        break;
      case HomeMenuItem::OPDS_BROWSER:
        onOpdsBrowserOpen();
        break;
      case HomeMenuItem::FILE_TRANSFER:
        activityManager.goToMorningEdition();
        break;
      case HomeMenuItem::SETTINGS_MENU:
        onSettingsOpen();
        break;
      case HomeMenuItem::INKCARDS:
        activityManager.goToInkCards();
        break;
      case HomeMenuItem::STATS:
        activityManager.goToStatsFromHome();
        break;
      default:
        break;
    }
  };

  // Long-press Select opens/closes Field Instrument Quick-Command overlay (preserves single-press nav).
  if (!coverGridUi && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 650)) {
    quickCmdOpen = !quickCmdOpen;
    quickCmdSel = 0;
    quickCmdSuppressRelease = true;
    requestUpdate();
    return;
  }
  if (quickCmdOpen) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) && quickCmdSuppressRelease) {
      quickCmdSuppressRelease = false;
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      quickCmdOpen = false;
      requestUpdate();
      return;
    }
    buttonNavigator.onNext([this] {
      quickCmdSel = ButtonNavigator::nextIndex(quickCmdSel, 5);
      requestUpdate();
    });
    buttonNavigator.onPrevious([this] {
      quickCmdSel = ButtonNavigator::previousIndex(quickCmdSel, 5);
      requestUpdate();
    });
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      const int pick = quickCmdSel;
      if (pick == 0) {
        homeThemeId = (homeThemeId == 1u) ? 0u : 1u;
        saveHomeOsSettings(homeThemeId, homeSleepPolarityMode);
        quickCmdOpen = false;
        requestUpdate();
        return;
      }
      if (pick == 1) {
        // NEW DAY: offline-proof +1 logical day rollover.
        if (x4c::batteryAllowsWrite()) {
          inkcards::ReadingStats rs;
          (void)x4c::loadReadingStats(rs);
          (void)rs.advanceManualDay();
          if (x4c::saveReadingStats(rs)) {
            homeStreakDays = rs.streakDays;
            homeBestStreakDays = rs.bestStreakDays > rs.streakDays ? rs.bestStreakDays : rs.streakDays;
            homeTodayMinutes = rs.todayMinutes;
            homeTodayPages = rs.todayPages;
          }
        }
        quickCmdOpen = false;
        requestUpdate();
        return;
      }
      if (pick == 2) {
        quickCmdOpen = false;
        activityManager.goToFileTransfer();
        return;
      }
      if (pick == 3) {
        quickCmdOpen = false;
        forceFullRefreshOnce = true;
        requestUpdate();
        return;
      }
      if (pick == 4) {
        quickCmdOpen = false;
        activityManager.goToSleep(false);
        return;
      }
      return;
    }
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) && quickCmdSuppressRelease) {
    quickCmdSuppressRelease = false;
    return;
  }

  // Cover grid home splits navigation by button group (see below); the flat
  // next/previous cycle is for the classic list home only.
  if (!coverGridUi) {
    buttonNavigator.onNext([this, menuCount] {
      selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
      requestUpdate();
    });

    buttonNavigator.onPrevious([this, menuCount] {
      selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
      requestUpdate();
    });
  }

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) {
    selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
    requestUpdate();
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down) {
    selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
    requestUpdate();
    return;
  }

  // Back is otherwise unused on the home menu: open the most recently read
  // book directly (recentBooks is most-recent-first and already pruned of
  // files missing from the SD card).
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) && hasContinueReading && !recentBooks.empty()) {
    onRecentBookSelected(recentBooks[0].path);
    return;
  }

  if (coverGridUi) {
    const int touched = coverGridUi->selectedAction(mappedInput);
    if (touched >= 0 && touched < menuCount) {
      selectorIndex = touched;
      activateSelection();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      activateSelection();
      return;
    }
    // Side page buttons walk the covers, front Left/Right walk the tabs
    // (selectorIndex is flat: books first, then the tab items). A press while
    // selection sits in the other band jumps into this band first.
    const int bookCount = static_cast<int>(recentBooks.size());
    const auto cycleBand = [this](const int base, const int count, const int dir) {
      if (count <= 0) return;
      int idx = selectorIndex - base;
      if (idx < 0 || idx >= count) {
        idx = dir > 0 ? 0 : count - 1;
      } else {
        idx = (idx + count + dir) % count;
      }
      selectorIndex = base + idx;
      requestUpdate();
    };
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up},
                                         [&cycleBand, bookCount] { cycleBand(0, bookCount, -1); });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down},
                                         [&cycleBand, bookCount] { cycleBand(0, bookCount, +1); });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left}, [this, &cycleBand] {
      const int bookCount = static_cast<int>(recentBooks.size());
      cycleBand(bookCount, getMenuItemCount() - bookCount, -1);
    });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right}, [this, &cycleBand] {
      const int bookCount = static_cast<int>(recentBooks.size());
      cycleBand(bookCount, getMenuItemCount() - bookCount, +1);
    });
    return;
  }

  // Match the rendered cover grid, which lays tiles inside getContentArea()
  // (origin content.x + contentSidePadding, span content.width). Using
  // screen-relative getScreenWidth()/contentSidePadding here offset the touch
  // targets from the drawn covers by content.x on bezel-inset panels (EEGO A4).
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int coverColumnCount = std::max(1, metrics.homeRecentBooksCount);
  const int recentCount = std::min(static_cast<int>(recentBooks.size()), coverColumnCount);
  const int coverColumnWidth = (content.width - 2 * metrics.contentSidePadding) / coverColumnCount;
  int touchedBook = -1;
  const auto coverTouch = mappedInput.colTouch(touchedBook, content.x + metrics.contentSidePadding, coverColumnWidth,
                                               recentCount, metrics.homeTopPadding,
                                               metrics.homeTopPadding + metrics.homeCoverTileHeight, coverColumnWidth);
  if (coverTouch != MappedInputManager::RowTouch::None) {
    // No touch-down highlight: repainting it cost a full panel refresh before
    // the tap's own. The tap selects and activates in one refresh.
    if (coverTouch != MappedInputManager::RowTouch::Down) {
      selectorIndex = touchedBook;
      haptic_feedback::touchAction();
      activateSelection();
    }
    return;
  }

  const int menuTop = metrics.homeTopPadding + metrics.homeCoverTileHeight + metrics.homeMenuTopOffset;
  const int renderedMenuCount =
      menuCount - (metrics.homeContinueReadingInMenu ? 0 : static_cast<int>(recentBooks.size()));
  int menuRow = -1;
  // Row height from the theme, not the metrics table: RoundedRaff draws
  // font-derived rows and the touch grid must match the visuals exactly.
  const int menuRowHeight = GUI.getMenuRowHeight(renderer);
  const auto menuTouch = mappedInput.rowTouch(menuRow, menuTop, menuRowHeight + metrics.menuSpacing, renderedMenuCount,
                                              0, INT32_MAX, menuRowHeight);
  if (menuTouch != MappedInputManager::RowTouch::None) {
    const int touchedIndex =
        metrics.homeContinueReadingInMenu ? menuRow : menuRow + static_cast<int>(recentBooks.size());
    if (menuTouch != MappedInputManager::RowTouch::Down) {  // no touch-down highlight, as above
      selectorIndex = touchedIndex;
      haptic_feedback::touchAction();
      activateSelection();
    }
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelection();
  }
}

void HomeActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  // Content columns clear the bezel insets on rounded panels. The header
  // self-insets in drawHeader, so only the cover/menu need it here.
  const Rect content = UITheme::getInstance().getContentArea(renderer);

  renderer.clearScreen();
  if (coverGridUi) {
    const auto drawGrid = [&] {
      renderer.clearScreen();
      coverGridUi->setSelection(selectorIndex);
      UITheme::getInstance().drawCoverGridHome(*coverGridUi);
      // Front Left/Right walk the tabs, so their hints read Left/Right; the
      // side page buttons (unhinted) walk the covers.
      const auto labels = mappedInput.mapLabels(hasContinueReading ? tr(STR_RESUME) : "", tr(STR_SELECT),
                                                tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    };
    drawGrid();
    // Slot heights are recorded during the draw above; a change (first layout
    // pass, orientation switch) means the paths must point at those sizes and
    // any missing thumbs must be generated. Resolve the covers before the
    // panel is touched and redraw into the framebuffer, so Home paints once
    // instead of three e-ink refreshes (placeholder, placeholder, covers).
    const bool heightChanged = coverGridUi->takeThumbHeightChanged();
    if (heightChanged) {
      coverGridUi->refreshCoverPaths();
      recentsLoaded = false;
    }
    // Redraw only when the covers changed: the draw above already used them.
    if (!recentsLoaded && !recentsLoading && (loadRecentCovers(CoverGridHomeUi::THUMB_HEIGHT) || heightChanged)) {
      coverGridUi->refreshCoverPaths();
      drawGrid();
      if (coverGridUi->takeThumbHeightChanged()) {
        coverGridUi->refreshCoverPaths();
        recentsLoaded = false;
        requestUpdate();
      }
    }
    renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH
                                                                   : HalDisplay::FAST_REFRESH);
    firstRenderDone = true;
    return;
  }
  // BOOKWORM v14.4 HomeActivity — Unified 3D hardcover book, single-line index, woodcut leaf spread
  const auto p = x4c::makePalette(homeThemeId);
  display.setInverted(false);
  renderer.clearScreen(p.bgByte);

  const bool isPortrait = pageHeight > 600;
  constexpr int sidePad = 20;
  const int innerW = pageWidth - 2 * sidePad;  // 440 (x = 20..460)
  const int headerBottom = isPortrait ? 42 : 38;
  const uint16_t battPct = powerManager.getBatteryPercentage();
  const bool showBattPct =
      SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS;
  const std::string pctStr = showBattPct ? (std::to_string(battPct > 100u ? 100u : battPct) + "%") : "";

  const int hintH = std::max(42, metrics.buttonHintsHeight);
  const int footY = pageHeight - hintH;  // 748 on 800px portrait with 52px footer

  const int smallLh = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10Lh = renderer.getLineHeight(UI_10_FONT_ID);
  const int titleLh = renderer.getLineHeight(UI_12_FONT_ID);

  // 1. Header (y=0..42, 2px rule) — X4C // OS [ HOME ] | goal-gated flame+streak | HH:MM [bat] %
  const uint32_t goalMin = homeDailyGoalMinutes >= inkcards::kMinDailyGoalMinutes
                               ? homeDailyGoalMinutes
                               : inkcards::kDefaultDailyGoalMinutes;
  const bool goalMet = (homeTodayMinutes >= goalMin);
  char homeClockBuf[10] = {};
  const bool hasHomeClock = halClock.formatTime(homeClockBuf, sizeof(homeClockBuf), false);
  if (hasHomeClock) {
    struct tm clk = {};
    if (halClock.localTime(clk) && clk.tm_year >= 120) {
      lastRenderedClockMinute = clk.tm_hour * 60 + clk.tm_min;
    }
  }
  drawHomeHeaderV2(renderer, pageWidth, headerBottom, sidePad, homeStreakDays, goalMet,
                   hasHomeClock ? homeClockBuf : nullptr, pctStr.c_str(), showBattPct, battPct, p);

  // 2. Hero Spread (y=44..292): 3D angled book left, monograph copy + upper goal ring + segmented bar right
  const int coverX = isPortrait ? (sidePad - 2) : sidePad;
  const int coverY = isPortrait ? 54 : (headerBottom + 10);
  const int maxCoverW = isPortrait ? 152 : 100;
  const int maxCoverH = isPortrait ? 224 : 146;
  const bool cardSelected = (!recentBooks.empty() && selectorIndex == 0);
  const int heroProg = !recentBooks.empty() && continueReadingProgress >= 0
                           ? (continueReadingProgress > 100 ? 100 : continueReadingProgress)
                           : 0;
  int coverW = maxCoverW;
  int coverH = maxCoverH;
  const uint8_t heroOmniPart =
      homeLastBookOmniTotal >= 2u
          ? x4c::computeActiveOmnibusPart(homeLastBookOmniDone, homeLastBookOmniTotal, static_cast<uint8_t>(heroProg))
          : 0u;
  const bool coverDrawn =
      !recentBooks.empty() &&
      drawRealCoverOn3dBook(renderer, recentBooks.front(), coverX, coverY, coverW, coverH,
                            (heroProg > 0 && heroProg < 100), p, heroOmniPart);
  if (!coverDrawn) {
    const char* fTitle = recentBooks.empty() ? "Library" : recentBooks.front().title.c_str();
    drawHomeLeatherFallbackCover(renderer, coverX, coverY, coverW, coverH, fTitle, p,
                                 !recentBooks.empty() && heroProg > 0 && heroProg < 100);
  }

  constexpr int kHeroRightX = 186;
  constexpr int kHeroRightEdge = 460;
  constexpr int kHeroRightW = kHeroRightEdge - kHeroRightX;  // 274
  const int infoX = isPortrait ? kHeroRightX : (coverX + coverW + 16);
  const int infoRight = isPortrait ? kHeroRightEdge : (pageWidth - sidePad);
  const int infoW = isPortrait ? kHeroRightW : std::max(80, infoRight - infoX);

  // Eyebrow: [ RESUME ] > (solid inverted when hero focused, bracketed outline when idle)
  const int eyY = isPortrait ? 58 : coverY;
  const char* resumeTxt = recentBooks.empty() ? "READING" : "RESUME";
  const int pillW = drawHomeBracketPill(renderer, infoX, eyY, resumeTxt, cardSelected, p.ink, p.bg);
  if (!recentBooks.empty()) {
    const int chx = infoX + pillW + 10;
    const int chy = eyY + (smallLh + 2) / 2;
    renderer.drawLine(chx, chy - 4, chx + 4, chy, 1, p.ink);
    renderer.drawLine(chx + 4, chy, chx, chy + 4, 1, p.ink);
  }

  const int barH = 14;
  const int barY = isPortrait ? 250 : (coverY + maxCoverH - barH + 2);  // level with standing book base

  if (!recentBooks.empty()) {
    const auto& bk = recentBooks.front();

    // Daily goal ring sits UP beside title & author on portrait (opens full right lane for progress bar).
    constexpr int kRingOuterR = 40;
    const int ringCx = infoRight - kRingOuterR;  // 420
    const int ringCy = eyY + 70;
    const int textW = isPortrait ? ((ringCx - kRingOuterR - 12) - infoX) : infoW;

    const auto titleLines = renderer.wrappedText(UI_12_FONT_ID, bk.title.c_str(), textW, 2);
    int ty = eyY + smallLh + (isPortrait ? 12 : 6);
    for (const auto& ln : titleLines) {
      renderer.drawText(UI_12_FONT_ID, infoX, ty, ln.c_str(), p.ink, EpdFontFamily::BOLD);
      ty += titleLh;
    }
    if (!bk.author.empty() && ty + 2 + smallLh <= barY - (homeLastBookOmniTotal >= 2u ? (2 * smallLh + 6) : (smallLh + 4))) {
      const std::string auth = truncateToWidth(renderer, SMALL_FONT_ID, bk.author, textW);
      renderer.drawText(SMALL_FONT_ID, infoX, ty + 2, auth.c_str(), p.ink, EpdFontFamily::REGULAR);
    }
    if (isPortrait) {
      drawHomeGoalRingV2(renderer, ringCx, ringCy, kRingOuterR, 5, homeTodayMinutes, goalMin, p);
    }

    // Lower right telemetry tucked directly above segmented progress bar.
    const uint32_t matchedBookMins = (homeLastBookMatched || homeTitlesMatch(bk.title, homeLastBookTitle))
                                         ? homeLastBookMinutes
                                         : 0u;
    const std::string bookDur = (matchedBookMins == 0u)
                                    ? std::string("0m")
                                    : inkcards::ReadingStats::formatDuration(matchedBookMins);
    const std::string pctLbl = std::to_string(heroProg) + "%";
    const int pctLblW = renderer.getTextWidth(SMALL_FONT_ID, pctLbl.c_str(), EpdFontFamily::BOLD);
    const bool hasOmni = (homeLastBookOmniTotal >= 2u);
    const int omniY = barY - smallLh - 4;
    const int teleY = hasOmni ? (omniY - smallLh - 1) : (barY - smallLh - 5);
    const std::string teleMain = truncateToWidth(renderer, SMALL_FONT_ID, pctLbl + " · " + bookDur, infoW);
    renderer.drawText(SMALL_FONT_ID, infoX, teleY, teleMain.c_str(), p.ink, EpdFontFamily::BOLD);
    if (hasOmni) {
      const std::string omniLbl = truncateToWidth(
          renderer, SMALL_FONT_ID,
          "Book " + std::to_string(homeLastBookOmniDone) + "/" + std::to_string(homeLastBookOmniTotal) + " (Omnibus)",
          infoW);
      renderer.drawText(SMALL_FONT_ID, infoX, omniY, omniLbl.c_str(), p.ink, EpdFontFamily::REGULAR);
    }

    // Crisp segmented tick progress bar + flush-right percentage.
    const int segBarW = std::max(40, infoW - pctLblW - 10);
    drawHomeSegmentedProgress(renderer, infoX, barY, segBarW, barH, heroProg, p);
    renderer.drawText(SMALL_FONT_ID, infoRight - pctLblW, barY + (barH - smallLh) / 2 + 1, pctLbl.c_str(), p.ink,
                      EpdFontFamily::BOLD);
  } else {
    const int ty = eyY + smallLh + 18;
    renderer.drawText(UI_12_FONT_ID, infoX, ty, "Open Books", p.ink, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, infoX, ty + titleLh + 6, "No active book yet", p.ink, EpdFontFamily::REGULAR);
    drawHomeSegmentedProgress(renderer, infoX, barY, infoW, barH, 0, p);
  }

  const int heroRuleY = isPortrait ? 292 : (barY + barH + 10);
  renderer.fillRect(0, heroRuleY, pageWidth, 2, p.ink);

  // 3. Clean Single-Line Editorial Index (01..05, y=294..514: 5 rows x 44px = 220px).
  struct TileSpec {
    const char* label;
    int iconKind;
  };
  static constexpr TileSpec kHomeItems[5] = {
      {"BOOKS", 0}, {"NEWS", 1}, {"STUDY", 2}, {"STATS", 3}, {"SYSTEM", 4},
  };

  const int listTop = heroRuleY + 2;      // 294
  const int rowH = isPortrait ? 44 : 34;
  const int listH = 5 * rowH;             // 220
  const int listRuleY = listTop + listH;  // 514
  const int activeMenuIdx = selectorIndex - static_cast<int>(recentBooks.size());

  for (int i = 0; i < 5; ++i) {
    const int ry = listTop + i * rowH;
    const bool sel = (activeMenuIdx == i);
    const bool prevSel = (i > 0) && (activeMenuIdx == i - 1);
    const bool fg = sel ? p.bg : p.ink;
    const bool bg = sel ? p.ink : p.bg;
    if (sel) {
      renderer.fillRect(sidePad - 4, ry + 2, innerW + 8, rowH - 4, p.ink);
      // Signature 2px slit accent inside left edge of active bar.
      renderer.fillRect(sidePad, ry + 2, 2, rowH - 4, p.bg);
    } else if (i > 0 && !prevSel) {
      renderer.fillRect(sidePad, ry, innerW, 1, p.ink);
    }
    drawHomeIconV2(renderer, kHomeItems[i].iconKind, sidePad + 8, ry + (rowH - 24) / 2, fg, bg);
    renderer.drawText(UI_10_FONT_ID, sidePad + 46, ry + (rowH - ui10Lh) / 2, kHomeItems[i].label, fg,
                      EpdFontFamily::BOLD);

    // Symmetrical flush-right index column (01..05).
    char idxBuf[4] = {'0', static_cast<char>('1' + i), '\0', '\0'};
    const int iw = renderer.getTextWidth(UI_10_FONT_ID, idxBuf, EpdFontFamily::REGULAR);
    const int idxX = infoRight - 4 - iw;
    renderer.drawText(UI_10_FONT_ID, idxX, ry + (rowH - ui10Lh) / 2, idxBuf, fg, EpdFontFamily::REGULAR);

    // Parked [ READY ] pill centered vertically in its own right-hand slot clear of 02.
    if (i == 1 && homeMorningEdReady) {
      const int rw = renderer.getTextWidth(SMALL_FONT_ID, "[ READY ]", EpdFontFamily::BOLD);
      const int readyPillW = rw + 12;
      const int readyPillX = idxX - 16 - readyPillW;
      const int readyPillY = ry + (rowH - (smallLh + 2)) / 2;
      drawHomeBracketPill(renderer, readyPillX, readyPillY, "READY", !sel, fg, bg);
    }
  }
  renderer.fillRect(0, listRuleY, pageWidth, 2, p.ink);

  // 4. Printed Bottom Spread (y=516..footY, 232px generous height, symmetric 20px outer margins):
  //    Left (20..236): ALL-TIME STATS | Center divider (x=249) | Right (262..460): full uncropped leaf.
  const int bandY = listRuleY + 2;
  const int bandH = footY - bandY;
  if (isPortrait && bandH >= 160) {
    constexpr int lx = sidePad;  // 20
    constexpr int lw = 216;      // x=20..236
    constexpr int divX = 249;
    constexpr int leafBoxX = 262;
    const int leafBoxW = infoRight - leafBoxX;  // 198 (x=262..460)
    const int rowH2 = bandH >= 220 ? 40 : 34;
    const int hdrH = smallLh + 6;
    const int ledgerTotalH = hdrH + 4 * rowH2;
    const int hdrY = bandY + (bandH - ledgerTotalH) / 2;
    renderer.drawText(SMALL_FONT_ID, lx, hdrY, "ALL-TIME STATS", p.ink, EpdFontFamily::BOLD);
    const int hdrRuleY = hdrY + hdrH;
    renderer.fillRect(lx, hdrRuleY, lw, 2, p.ink);

    const std::string timeVal = (homeTotalMinutes == 0u)
                                    ? std::string("0m")
                                    : inkcards::ReadingStats::formatDuration(homeTotalMinutes);
    const std::string booksStr = std::to_string(homeBooksFinished);
    const std::string pagesStr = formatWithCommas(homeTotalPages);
    const std::string bestStr = std::to_string(homeBestStreakDays) + "d";
    const char* rowLabels[4] = {"BOOKS", "PAGES", "TIME", "BEST STREAK"};
    const char* rowValues[4] = {booksStr.c_str(), pagesStr.c_str(), timeVal.c_str(), bestStr.c_str()};
    for (int rIdx = 0; rIdx < 4; ++rIdx) {
      const int ry = hdrRuleY + 2 + rIdx * rowH2;
      renderer.drawText(SMALL_FONT_ID, lx, ry + (rowH2 - smallLh) / 2, rowLabels[rIdx], p.ink, EpdFontFamily::REGULAR);
      const int vw = renderer.getTextWidth(UI_10_FONT_ID, rowValues[rIdx], EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, lx + lw - vw, ry + (rowH2 - ui10Lh) / 2, rowValues[rIdx], p.ink,
                        EpdFontFamily::BOLD);
      if (rIdx < 3) {
        renderer.fillRect(lx, ry + rowH2 - 1, lw, 1, p.ink);
      }
    }

    // Quiet vertical folio divider spanning the ledger height.
    renderer.fillRect(divX, hdrY + 4, 1, ledgerTotalH - 4, p.ink);

    const bool isNight = (homeThemeId == 1u);
    const char* leafPath = isNight ? "/screensavers/home_leaf.bin" : "/screensavers/light/home_leaf.bin";
    streamHomeLeafBin(renderer, leafPath, leafBoxX, leafBoxW, bandY, bandH, p.ink, isNight);
  }

  // Quick-Command Overlay (hold Select) — 5 instant actions only.
  if (quickCmdOpen) {
    const int ow = std::min(340, innerW - 12);
    const int rowH = 44;
    const int oh = 44 + 5 * rowH + 14;
    const int ox = (pageWidth - ow) / 2;
    const int oy = (pageHeight - hintH - oh) / 2;
    renderer.fillRect(ox - 4, oy - 4, ow + 8, oh + 8, p.bg);
    x4c::drawCardFrame(renderer, ox, oy, ow, oh, p, true);
    x4c::drawPillTag(renderer, SMALL_FONT_ID, ox + 14, oy + 12, "QUICK CMD", p.ink, p.bg, 7, 2);
    const std::string tTag = homeThemeName(homeThemeId);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, tTag.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, ox + ow - tw - 14, oy + 14, tTag.c_str(), p.ink, EpdFontFamily::BOLD);
    static const char* kCmds[5] = {"TOGGLE NIGHT INK", "NEW DAY (+1)", "QUICK TRANSFER", "FULL REFRESH", "SLEEP NOW"};
    const char* kTags[5] = {tTag.c_str(), "DAY+", "XFER", "REFR", "SLP"};
    const int rowY0 = oy + 44;
    for (int i = 0; i < 5; ++i) {
      x4c::drawIndexRow(renderer, ox + 12, rowY0 + i * rowH, ow - 24, rowH, i + 1, kCmds[i], kTags[i],
                        i == quickCmdSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
    }
  }

  // 5. Flat, borderless footer rail above single 2px top rule (Resume . Select . Up . Down).
  const char* footLabels[4] = {
      quickCmdOpen ? "Close" : (recentBooks.empty() ? "" : "Resume"),
      quickCmdOpen ? "Run" : "Select",
      "Up",
      "Down",
  };
  x4c::drawHomeFooterBar(renderer, pageWidth, pageHeight, hintH, footLabels, p, SMALL_FONT_ID,
                         quickCmdOpen || !recentBooks.empty());

  const bool themeChanged = (lastRenderedThemeId != 0xFFu && lastRenderedThemeId != homeThemeId);
  const bool wantFull = themeChanged || forceFullRefreshOnce;
  forceFullRefreshOnce = false;
  renderer.displayBuffer(wantFull ? HalDisplay::FULL_REFRESH
                                  : ((cleanInitialRefresh && !firstRenderDone) ? HalDisplay::HALF_REFRESH
                                                                               : HalDisplay::FAST_REFRESH));
  lastRenderedThemeId = homeThemeId;
  firstRenderDone = true;
  if (!recentsLoaded && !recentsLoading) {
    recentsLoading = true;
    const int themeThumbHeight = GUI.homeCoverThumbHeight(renderer);
    loadRecentCovers(themeThumbHeight > 0 ? themeThumbHeight : metrics.homeCoverHeight);
  }
}

void HomeActivity::onRecentBookSelected(const std::string& path) { activityManager.goToReader(path); }

void HomeActivity::onFileBrowserOpen() { activityManager.goToFileBrowser(); }

void HomeActivity::onLibraryOpen() { activityManager.goToLibrary(); }

void HomeActivity::onSettingsOpen() { activityManager.goToSettings(); }

void HomeActivity::onFileTransferOpen() { activityManager.goToFileTransfer(); }

void HomeActivity::onOpdsBrowserOpen() { activityManager.goToBrowser(); }

void HomeActivity::onPluginsOpen() { activityManager.goToPlugins(); }
