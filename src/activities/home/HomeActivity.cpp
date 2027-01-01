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
#include <ReadingUxUtil.h>
#include <ReviewState.h>
#include <SystemPrefs.h>
#include <TimeUtil.h>
#include <Utf8Util.h>
#include <YearCache.h>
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
  SETTINGS.screenInverted = (prefs.themeId == 1u) ? 1 : 0;
  (void)x4c::saveSystemPrefs(prefs);
}

bool scanMorningEditionReady(uint32_t todayEpochDay, const std::vector<RecentBook>& recentBooks) {
  HalFile md = Storage.open("/MorningEdition");
  if (!md || !md.isDirectory()) {
    x4c::safeClose(md);
    return false;
  }
  std::string bestIso;
  std::string bestName;
  for (HalFile entry = md.openNextFile(); entry; entry = md.openNextFile()) {
    char eName[128] = {};
    entry.getName(eName, sizeof(eName));
    const bool isDir = entry.isDirectory();
    x4c::safeClose(entry);
    if (isDir || eName[0] == '\0' || eName[0] == '.') continue;
    if (todayEpochDay != 0u && x4c::shouldArchiveMorningEdition(eName, todayEpochDay)) continue;
    std::string iso;
    std::string lbl;
    if (x4c::parseMorningEditionDate(eName, iso, lbl)) {
      if (bestIso.empty() || iso > bestIso) {
        bestIso = iso;
        bestName = eName;
      }
    }
  }
  x4c::safeClose(md);
  if (bestIso.empty()) return false;

  std::vector<uint8_t> raw;
  std::string seenIso;
  if (x4c::readFileAll("HOM", x4c::kNewsSeenPath, raw, 32u) ||
      x4c::readFileAll("HOM", x4c::kNewsSeenBak, raw, 32u)) {
    seenIso.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
    x4c::trimMorningText(seenIso);
  }
  if (!x4c::isMorningEditionUnseen(bestIso, seenIso)) return false;

  const std::string latestPath = std::string("/MorningEdition/") + bestName;
  if (loadBookProgress(latestPath) > 0) return false;
  for (const auto& bk : recentBooks) {
    if (bk.path == latestPath) return false;
  }
  return true;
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
                      bool demoMode, const char* clockStr, const char* battPctStr, bool showBattPct, uint16_t battPct,
                      const x4c::Palette& p) {
  const int barMidY = (barBottom + 2) / 2;
  const int smallAsc = r.getFontAscenderSize(SMALL_FONT_ID);
  // Center optically on cap height rather than full lineHeight (which includes descender/leading).
  const int smallY = std::max(2, barMidY - (smallAsc * 3) / 5);

  int lx = sidePad;
  r.drawText(SMALL_FONT_ID, lx, smallY, "BOOKWORM", p.ink, EpdFontFamily::BOLD);
  lx += r.getTextWidth(SMALL_FONT_ID, "BOOKWORM", EpdFontFamily::BOLD) + 6;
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
  x4c::drawBatteryGlyph(r, rx, std::max(2, barMidY - 6), battPct, p.ink);
  rx -= 8;
  if (clockStr && clockStr[0] != '\0') {
    const int cw = r.getTextWidth(SMALL_FONT_ID, clockStr, EpdFontFamily::REGULAR);
    rx -= cw;
    r.drawText(SMALL_FONT_ID, rx, smallY, clockStr, p.ink, EpdFontFamily::REGULAR);
    rx -= 10;
  }

  // Center pill: [ DEMO ] when Demo Mode is active, else goal-gated flame + day count.
  if (demoMode) {
    const char* dTxt = "DEMO";
    const int tw = r.getTextWidth(SMALL_FONT_ID, dTxt, EpdFontFamily::BOLD);
    const int pillW = tw + 14;
    const int pillH = r.getLineHeight(SMALL_FONT_ID) + 4;
    const int pillY = std::max(2, barMidY - pillH / 2);
    int cx = (width - pillW) / 2;
    if (cx < minCenterX) cx = minCenterX;
    if (cx + pillW > rx) cx = rx - pillW;
    if (cx >= minCenterX && cx + pillW <= rx) {
      x4c::drawPillTag(r, SMALL_FONT_ID, cx, pillY, dTxt, p.ink, p.bg, 7, 2);
    }
  } else if (goalMet && streakDays > 0u) {
    const std::string stTxt = std::to_string(streakDays) + "D";
    const int sw = r.getTextWidth(SMALL_FONT_ID, stTxt.c_str(), EpdFontFamily::BOLD);
    const int totalCw = 14 + sw;
    int cx = (width - totalCw) / 2;
    if (cx < minCenterX) cx = minCenterX;
    if (cx + totalCw > rx) cx = rx - totalCw;
    if (cx >= minCenterX && cx + totalCw <= rx) {
      drawHomeFlameGlyph(r, cx, std::max(2, barMidY - 7), p.ink);
      r.drawText(SMALL_FONT_ID, cx + 14, smallY, stTxt.c_str(), p.ink, EpdFontFamily::BOLD);
    }
  }

  r.fillRect(0, barBottom, width, 2, p.ink);
}

int drawHomeBracketPill(const GfxRenderer& r, int x, int y, const char* text, bool filled, bool fg, bool bg) {
  const int sLh = r.getLineHeight(SMALL_FONT_ID);
  const std::string label = std::string("[ ") + text + " ]";
  const int tw = r.getTextWidth(SMALL_FONT_ID, label.c_str(), EpdFontFamily::BOLD);
  const int pw = tw + 16;
  const int ph = sLh + 6;
  if (filled) {
    r.fillRect(x, y, pw, ph, fg);
    r.drawText(SMALL_FONT_ID, x + 8, y + 4, label.c_str(), bg, EpdFontFamily::BOLD);
  } else {
    r.fillRect(x, y, pw, ph, bg);
    r.drawRect(x, y, pw, ph, 1, fg);
    r.drawText(SMALL_FONT_ID, x + 8, y + 4, label.c_str(), fg, EpdFontFamily::BOLD);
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

  const int innerMaxW = std::max(24, (innerR * 2) - 8);
  auto fitRatio = [&](EpdFontFamily::Style style) -> std::string {
    std::string withUnit = std::to_string(curMin) + "/" + std::to_string(goalMin) + "m";
    if (r.getTextWidth(SMALL_FONT_ID, withUnit.c_str(), style) <= innerMaxW) return withUnit;
    return std::to_string(curMin) + "/" + std::to_string(goalMin);
  };

  if (met) {
    r.drawLine(cx - 5, cy - 21, cx - 1, cy - 17, 2, p.ink);
    r.drawLine(cx - 1, cy - 17, cx + 6, cy - 25, 2, p.ink);
    const int tw = r.getTextWidth(SMALL_FONT_ID, "DONE", EpdFontFamily::BOLD);
    r.drawText(SMALL_FONT_ID, cx - tw / 2, cy - 14, "DONE", p.ink, EpdFontFamily::BOLD);
    const std::string sub = fitRatio(EpdFontFamily::REGULAR);
    const int sw = r.getTextWidth(SMALL_FONT_ID, sub.c_str(), EpdFontFamily::REGULAR);
    r.drawText(SMALL_FONT_ID, cx - sw / 2, cy + 3, sub.c_str(), p.ink, EpdFontFamily::REGULAR);
  } else {
    const std::string txt = fitRatio(EpdFontFamily::BOLD);
    const int tw = r.getTextWidth(SMALL_FONT_ID, txt.c_str(), EpdFontFamily::BOLD);
    r.drawText(SMALL_FONT_ID, cx - tw / 2, cy - 15, txt.c_str(), p.ink, EpdFontFamily::BOLD);
    const int sw = r.getTextWidth(SMALL_FONT_ID, "GOAL", EpdFontFamily::REGULAR);
    r.drawText(SMALL_FONT_ID, cx - sw / 2, cy + 3, "GOAL", p.ink, EpdFontFamily::REGULAR);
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

// Streams SD-authored antique engraved 3D book plate (home_book[_1.._5].bin, 152x224 = 4,256 B)
// chosen deterministically by (bookHash + activeOmniPart - 1) % 6 so each omnibus partition gets its own
// engraved edition and Home matches the Bookshelf volume identically.
void drawHomeBookPlateOrFallback(const GfxRenderer& r, const RecentBook* bkOrNull, int x, int y, int maxW, int maxH,
                                 const char* fallbackTitle, int heroProg, const x4c::Palette& p,
                                 uint8_t activeOmniPart = 0u, uint8_t omniTotal = 0u, bool showOmniTag = true) {
  const uint32_t fHash = (bkOrNull == nullptr)
                             ? 2166136261u
                             : inkcards::BookLedger::computeBookHash(bkOrNull->path, bkOrNull->title);
  const uint32_t coverHash =
      (omniTotal >= 2u && activeOmniPart > 0u) ? (fHash + static_cast<uint32_t>(activeOmniPart - 1u)) : fHash;
  const char* fAuth = (bkOrNull == nullptr || bkOrNull->author.empty()) ? nullptr : bkOrNull->author.c_str();
  const uint8_t iconIdx = x4c::selectBookIconIndex(fallbackTitle, fAuth, coverHash);
  constexpr int kPlateW = 152;
  constexpr int kPlateH = 224;
  if (maxW >= kPlateW && maxH >= kPlateH) {
    const bool isNight = p.night;
    const char* varPath = x4c::bookPlatePath(isNight, false, coverHash);
    const char* basePath = isNight ? "/screensavers/home_book.bin" : "/screensavers/light/home_book.bin";
    const bool ok = x4c::streamPlateBin(r, varPath, x, y, kPlateW, kPlateH, p.ink, isNight);
    if (ok) {
      const bool tInk = x4c::bookPlateUsesBlackTitle(coverHash);
      const x4c::BookPlateTitleBed bed = x4c::homeBookTitleBed(coverHash);
      x4c::drawTitleOnBookPlate(r, fallbackTitle, x + bed.cx, y + bed.cy, bed.w, bed.h, bed.slope, true, tInk);
      if (showOmniTag && omniTotal >= 2u && activeOmniPart > 0u) {
        x4c::drawOmnibusTagOnBookPlate(r, activeOmniPart, omniTotal, x + bed.cx, y + 152, bed.slope, tInk);
      } else {
        const x4c::BookPlateIconSpot spot = x4c::homeBookIconSpot(coverHash);
        const uint8_t iconPart = (omniTotal >= 2u) ? activeOmniPart : 0u;
        x4c::drawBookCoverEmblem(r, fHash, iconPart, iconIdx, x + spot.cx, y + spot.cy, false, spot.slope, tInk,
                                 spot.useMedallion);
      }
      return;
    }
    if ((coverHash % x4c::kBookEditionCount) != 0u && x4c::streamPlateBin(r, basePath, x, y, kPlateW, kPlateH, p.ink, isNight)) {
      const x4c::BookPlateTitleBed bed0 = x4c::homeBookTitleBed(0u);
      x4c::drawTitleOnBookPlate(r, fallbackTitle, x + bed0.cx, y + bed0.cy, bed0.w, bed0.h, bed0.slope, true, false);
      if (showOmniTag && omniTotal >= 2u && activeOmniPart > 0u) {
        x4c::drawOmnibusTagOnBookPlate(r, activeOmniPart, omniTotal, x + bed0.cx, y + 152, bed0.slope, false);
      } else {
        const x4c::BookPlateIconSpot spot0 = x4c::homeBookIconSpot(0u);
        const uint8_t iconPart = (omniTotal >= 2u) ? activeOmniPart : 0u;
        x4c::drawBookCoverEmblem(r, fHash, iconPart, iconIdx, x + spot0.cx, y + spot0.cy, false, spot0.slope, false,
                                 spot0.useMedallion);
      }
      return;
    }
  }
  x4c::drawHardcoverBook(r, x, y, maxW, maxH, fallbackTitle, fAuth, nullptr, coverHash, p, SMALL_FONT_ID,
                         SMALL_FONT_ID, true, heroProg);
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
  loadRecentBooks(coverGridUi ? CoverGridHomeUi::MAX_BOOKS : 1);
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
    continueReadingProgress = loadBookProgress(recentBooks.front().path, &continueReadingSpine);
  }

  // Always load real reading progress on Home hero card (not only Lyra/CoverGrid).
  if (hasContinueReading && !recentBooks.empty() && continueReadingProgress < 0) {
    continueReadingProgress = loadBookProgress(recentBooks.front().path, &continueReadingSpine);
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
  homeLastBookActivePart = 0u;
  homeLastBookTitle.clear();
  homeLastBookPartTitle.clear();
  homeTodayPages = 0u;
  homeTotalPages = 0u;
  homeTodayMinutes = 0u;
  homeDailyGoalMinutes = inkcards::kDefaultDailyGoalMinutes;
  homeSleepPolarityMode = 0u;
  homeMorningEdReady = false;
  {
    x4c::refreshDemoModeFromSd();
    homeDemoMode = x4c::isDemoMode();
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
      const uint16_t rsYear = inkcards::YearCache::yearFromEpochDay(rs.lastReadDay);
      const uint16_t rtcYear = inkcards::YearCache::yearFromEpochDay(today);
      if (!homeDemoMode && x4c::batteryAllowsWrite() && rsYear != 0u &&
          (rs.yearlyPagesSum() > 0u || rs.yearlyMinutesSum() > 0u)) {
        const bool crossingYear = (rtcYear > rsYear);
        const bool missingArchive = !Storage.exists(x4c::yearCachePath(rsYear).c_str());
        if (crossingYear || missingArchive) {
          inkcards::YearCache yc;
          (void)x4c::loadYearCache(rsYear, yc);
          inkcards::BookLedger snapLedger;
          std::string topT;
          uint32_t topM = 0u;
          uint32_t topH = 0u;
          if (x4c::loadBookLedger(snapLedger)) {
            const auto top = snapLedger.topBooks(1u);
            if (!top.empty()) {
              topT = top[0].title;
              topM = top[0].totalMinutes();
              topH = top[0].bookHash;
            }
          }
          yc.updateFromStats(rsYear, rs, rs.lastReadDay, topT.c_str(), topM, topH);
          (void)x4c::saveYearCache(yc);
        }
      }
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
    lastLoadedEpochDay = today;
    homeMorningEdReady = scanMorningEditionReady(today, RECENT_BOOKS.getBooks());

    // Per-book reading time lookup from books_stats.rev (BKLD v2) + omnibus sub-book title.
    if (!recentBooks.empty()) {
      const uint32_t bh = inkcards::BookLedger::computeBookHash(recentBooks.front().path, recentBooks.front().title);
      inkcards::BookLedger ledger;
      if (x4c::loadBookLedger(ledger)) {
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
      if (homeLastBookOmniTotal < 2u) {
        std::string unused;
        const uint8_t sc = x4c::loadOmnibusMeta(bh, 0u, unused);
        if (sc >= 2u) homeLastBookOmniTotal = sc;
      }
      uint8_t actPart = 0u;
      homeLastBookPartPct = 0u;
      homeLastBookPartMins = 0u;
      if (homeLastBookOmniTotal >= 2u) {
        const int prog = (continueReadingProgress >= 0) ? std::min(100, continueReadingProgress) : 0;
        x4c::OmnibusVolumeInfo ovi;
        if (x4c::resolveOmnibusVolumeInfo(bh, recentBooks.front().path, continueReadingSpine, 0.0f,
                                          static_cast<uint8_t>(prog), homeLastBookOmniDone,
                                          homeLastBookOmniTotal, ovi)) {
          actPart = ovi.activePart;
          homeLastBookActivePart = actPart;
          homeLastBookPartPct = ovi.partPct;
          homeLastBookPartTitle = ovi.partTitle;
          if (const auto* subRec = ledger.find(x4c::computeOmnibusPartHash(bh, actPart))) {
            homeLastBookPartMins = subRec->totalMinutes();
          } else if (actPart == 1u) {
            homeLastBookPartMins = homeLastBookMinutes;
          }
          // Self-heal stale BKLD v2 omnibus completion on first boot once exact spine boundaries match.
          if (ovi.resolvedDone > homeLastBookOmniDone) {
            homeLastBookOmniDone = ovi.resolvedDone;
            if (x4c::batteryAllowsWrite()) {
              if (ledger.syncOmnibusDoneCount(bh, recentBooks.front().title.c_str(), today, ovi.resolvedDone,
                                              homeLastBookOmniTotal) > 0u) {
                const size_t credits = ledger.totalFinishedCredits();
                rs.booksFinished = static_cast<uint16_t>(credits > 0xFFFFu ? 0xFFFFu : credits);
                rs.booksStarted = static_cast<uint16_t>(std::min<size_t>(ledger.recordCount(), 0xFFFFu));
                rs.lastFinishedBookHash = bh;
                homeBooksFinished = rs.booksFinished;
                (void)x4c::saveBookLedger(ledger);
                (void)x4c::saveReadingStats(rs);
              }
            }
          }
        }
      }
      x4c::warmBookIcon(bh, homeLastBookOmniTotal >= 2u ? actPart : 0u);
    }
  }

  const auto base = static_cast<int>(recentBooks.size());
  selectorIndex = initialMenuItem == HomeMenuItem::NONE ? 0 : base + menuItemToIndex(initialMenuItem, slotItem());
  lastRenderedClockMinute = -1;
  x4c::warmUiPlates(homeThemeId == 1u);
  {
    const int initProg = recentBooks.empty()
                             ? -1
                             : ((homeLastBookOmniTotal >= 2u)
                                    ? static_cast<int>(homeLastBookPartPct)
                                    : (continueReadingProgress >= 0 ? std::min(100, continueReadingProgress) : 0));
    x4c::warmGrowPlate(homeThemeId == 1u, x4c::growStageForProgress(initProg));
  }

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
      const uint32_t curDay = inkcards::epochDayFromCivil(clk.tm_year + 1900, clk.tm_mon + 1, clk.tm_mday);
      if (lastRenderedClockMinute >= 0 && curMin != lastRenderedClockMinute) {
        lastRenderedClockMinute = curMin;
        if (curDay >= 10000u && lastLoadedEpochDay != 0u && curDay > lastLoadedEpochDay) {
          inkcards::ReadingStats rs;
          if (x4c::loadReadingStats(rs)) {
            const uint32_t effDay = rs.resolveEffectiveDay(curDay);
            if (effDay != 0u && rs.lastReadDay != 0u && effDay > rs.lastReadDay) {
              rs.rolloverToDay(effDay);
            }
            homeStreakDays = rs.streakDays;
            homeBestStreakDays = rs.bestStreakDays > rs.streakDays ? rs.bestStreakDays : rs.streakDays;
            homeBooksFinished = rs.booksFinished;
            homeTotalMinutes = rs.totalMinutes;
            homeTodayPages = rs.todayPages;
            homeTotalPages = rs.totalPages;
            homeTodayMinutes = rs.todayMinutes;
            homeDailyGoalMinutes = rs.dailyGoalMinutes >= inkcards::kMinDailyGoalMinutes
                                       ? rs.dailyGoalMinutes
                                       : inkcards::kDefaultDailyGoalMinutes;
            lastLoadedEpochDay = effDay;
          } else {
            lastLoadedEpochDay = curDay;
          }
        } else if (lastLoadedEpochDay == 0u && curDay >= 10000u) {
          lastLoadedEpochDay = curDay;
        }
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
      quickCmdSel = ButtonNavigator::nextIndex(quickCmdSel, 6);
      requestUpdate();
    });
    buttonNavigator.onPrevious([this] {
      quickCmdSel = ButtonNavigator::previousIndex(quickCmdSel, 6);
      requestUpdate();
    });
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      const int pick = quickCmdSel;
      if (pick == 0) {
        homeThemeId = (homeThemeId == 1u) ? 0u : 1u;
        saveHomeOsSettings(homeThemeId, homeSleepPolarityMode);
        x4c::warmUiPlates(homeThemeId == 1u);
        quickCmdOpen = false;
        requestUpdate();
        return;
      }
      if (pick == 1) {
        // DEMO MODE: sandbox all progress/stats writes while testing on device.
        const bool nextDemo = !homeDemoMode;
        if (x4c::setDemoMode(nextDemo)) {
          homeDemoMode = x4c::isDemoMode();
          if (!homeDemoMode) {
            inkcards::SystemPrefs prefs;
            if (x4c::loadSystemPrefs(prefs)) {
              homeThemeId = prefs.themeId;
              homeSleepPolarityMode = prefs.sleepPolarityMode;
            }
            x4c::warmUiPlates(homeThemeId == 1u);
          }
          forceFullRefreshOnce = true;
        }
        quickCmdOpen = false;
        requestUpdate();
        return;
      }
      if (pick == 2) {
        // NEW DAY: offline-proof +1 logical day rollover (blocked in Demo Mode).
        if (!homeDemoMode && x4c::batteryAllowsWrite()) {
          inkcards::ReadingStats rs;
          (void)x4c::loadReadingStats(rs);
          const uint32_t nextDay = rs.advanceManualDay();
          if (x4c::saveReadingStats(rs)) {
            homeStreakDays = rs.streakDays;
            homeBestStreakDays = rs.bestStreakDays > rs.streakDays ? rs.bestStreakDays : rs.streakDays;
            homeTodayMinutes = rs.todayMinutes;
            homeTodayPages = rs.todayPages;
            lastLoadedEpochDay = nextDay;
          }
        }
        quickCmdOpen = false;
        requestUpdate();
        return;
      }
      if (pick == 3) {
        quickCmdOpen = false;
        activityManager.goToFileTransfer();
        return;
      }
      if (pick == 4) {
        quickCmdOpen = false;
        forceFullRefreshOnce = true;
        requestUpdate();
        return;
      }
      if (pick == 5) {
        quickCmdOpen = false;
        if (SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME ||
            SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::TRANSPARENT_CUSTOM ||
            SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT) {
          requestUpdateAndWait();
        }
        activityManager.requestDeepSleep();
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
  // BOOKWORM v1.0 HomeActivity — SD-streamed antique engraved 3D book + clean titles + single-line index
  const auto p = x4c::makePalette(homeThemeId);
  display.setInverted(false);
  renderer.clearScreen(p.bgByte);

  const bool isPortrait = pageHeight > 600;
  constexpr int sidePad = 20;
  const int innerW = pageWidth - 2 * sidePad;  // 440 (x = 20..460)
  const int headerBottom = isPortrait ? 44 : 38;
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
  drawHomeHeaderV2(renderer, pageWidth, headerBottom, sidePad, homeStreakDays, goalMet, homeDemoMode,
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
          ? (homeLastBookActivePart > 0u
                 ? homeLastBookActivePart
                 : x4c::computeActiveOmnibusPart(homeLastBookOmniDone, homeLastBookOmniTotal,
                                                 static_cast<uint8_t>(heroProg)))
          : 0u;
  const char* fTitle = recentBooks.empty() ? "Library" : recentBooks.front().title.c_str();
  const char* coverTitle = !homeLastBookPartTitle.empty() ? homeLastBookPartTitle.c_str() : fTitle;
  drawHomeBookPlateOrFallback(renderer, recentBooks.empty() ? nullptr : &recentBooks.front(), coverX, coverY,
                              coverW, coverH, coverTitle, heroProg, p, heroOmniPart, homeLastBookOmniTotal,
                              homeLastBookPartTitle.empty());

  constexpr int kHeroRightX = 186;
  constexpr int kHeroRightEdge = 460;
  constexpr int kHeroRightW = kHeroRightEdge - kHeroRightX;  // 274
  const int infoX = isPortrait ? kHeroRightX : (coverX + coverW + 16);
  const int infoRight = isPortrait ? kHeroRightEdge : (pageWidth - sidePad);
  const int infoW = isPortrait ? kHeroRightW : std::max(80, infoRight - infoX);

  // Eyebrow: [ RESUME ] > (solid inverted when hero focused, bracketed outline when idle)
  const int eyY = isPortrait ? 54 : coverY;
  const char* resumeTxt = recentBooks.empty() ? "READING" : "RESUME";
  const int pillW = drawHomeBracketPill(renderer, infoX, eyY, resumeTxt, cardSelected, p.ink, p.bg);
  if (!recentBooks.empty()) {
    const int chx = infoX + pillW + 10;
    const int chy = eyY + (smallLh + 6) / 2;
    renderer.drawLine(chx, chy - 4, chx + 4, chy, 1, p.ink);
    renderer.drawLine(chx + 4, chy, chx, chy + 4, 1, p.ink);
  }

  const int barH = 14;
  const int barY = isPortrait ? 250 : (coverY + maxCoverH - barH + 2);  // level with standing book base

  if (!recentBooks.empty()) {
    const auto& bk = recentBooks.front();

    // Daily goal ring hugs 14px immediately to the right of the left-aligned telemetry/omnibus text
    // (clamped inside infoRight); title spans full right-column width above.
    constexpr int kRingOuterR = 44;
    constexpr int kRingGap = 14;
    const int ringCy = barY - 6 - kRingOuterR;                                               // 200 (spans y=156..244)
    const int ringTop = ringCy - kRingOuterR;                                                // 156
    const int teleX = infoX;                                                                 // 186 (left-aligned)
    const int teleW = isPortrait ? std::max(80, infoW - (2 * kRingOuterR) - kRingGap) : infoW;
    const int textW = infoW;

    const bool hasOmni = (homeLastBookOmniTotal >= 2u);
    const int omniY = isPortrait ? (ringCy + 4) : (barY - smallLh - 6);
    const int teleY = isPortrait ? (hasOmni ? (ringCy - smallLh - 2) : (ringCy - smallLh / 2))
                                 : (hasOmni ? (omniY - smallLh - 3) : (barY - smallLh - 8));

    const uint32_t matchedBookMins = (homeLastBookMatched || homeTitlesMatch(bk.title, homeLastBookTitle))
                                         ? homeLastBookMinutes
                                         : 0u;
    const int displayProg = hasOmni ? static_cast<int>(homeLastBookPartPct) : heroProg;
    const uint32_t displayMins = hasOmni ? homeLastBookPartMins : matchedBookMins;
    const uint32_t etaMins =
        inkcards::estimateRemainingMinutes(displayMins, static_cast<uint8_t>(std::clamp(displayProg, 0, 100)));
    const std::string bookDur = (displayMins == 0u)
                                    ? std::string("0m")
                                    : inkcards::ReadingStats::formatDuration(displayMins);
    const std::string pctLbl = std::to_string(displayProg) + "%";
    const int pctLblW = renderer.getTextWidth(SMALL_FONT_ID, pctLbl.c_str(), EpdFontFamily::BOLD);
    std::string teleStr = pctLbl + " · " + bookDur;
    if (!hasOmni && etaMins > 0u) {
      const std::string etaLbl = " · " + inkcards::ReadingStats::formatDuration(etaMins) + " left";
      if (renderer.getTextWidth(SMALL_FONT_ID, (teleStr + etaLbl).c_str(), EpdFontFamily::BOLD) <= teleW) {
        teleStr += etaLbl;
      }
    }
    const std::string teleMain = truncateToWidth(renderer, SMALL_FONT_ID, teleStr, teleW);
    const int teleMainW = renderer.getTextWidth(SMALL_FONT_ID, teleMain.c_str(), EpdFontFamily::BOLD);
    std::string omniLbl;
    int omniLblW = 0;
    if (hasOmni) {
      std::string oText = "Book " + std::to_string(heroOmniPart > 0u ? heroOmniPart : homeLastBookOmniDone) + "/" +
                          std::to_string(homeLastBookOmniTotal);
      if (etaMins > 0u) {
        oText += " · " + inkcards::ReadingStats::formatDuration(etaMins) + " left";
      } else {
        oText += " (Omnibus)";
      }
      omniLbl = truncateToWidth(renderer, SMALL_FONT_ID, oText, teleW);
      omniLblW = renderer.getTextWidth(SMALL_FONT_ID, omniLbl.c_str(), EpdFontFamily::REGULAR);
    }
    const int actualTeleW = std::max(teleMainW, omniLblW);
    const int ringCx = isPortrait
                           ? std::min(infoRight - kRingOuterR, teleX + actualTeleW + kRingGap + kRingOuterR)
                           : (infoRight - kRingOuterR);

    const std::string& heroTitle = !homeLastBookPartTitle.empty() ? homeLastBookPartTitle : bk.title;
    const auto titleLines = renderer.wrappedText(UI_12_FONT_ID, heroTitle.c_str(), textW, 2);
    int ty = eyY + smallLh + 10;
    for (const auto& ln : titleLines) {
      renderer.drawText(UI_12_FONT_ID, infoX, ty, ln.c_str(), p.ink, EpdFontFamily::BOLD);
      ty += titleLh;
    }
    if (!bk.author.empty()) {
      const int authY = ty + 2;
      const bool clearsRing = (authY + smallLh <= ringTop - 4);
      if (clearsRing || (authY + smallLh <= teleY - 4)) {
        const int authMaxW = clearsRing ? infoW : std::max(80, (ringCx - kRingOuterR) - kRingGap - infoX);
        const std::string auth = truncateToWidth(renderer, SMALL_FONT_ID, bk.author, authMaxW);
        renderer.drawText(SMALL_FONT_ID, infoX, authY, auth.c_str(), p.ink, EpdFontFamily::REGULAR);
      }
    }
    if (isPortrait) {
      drawHomeGoalRingV2(renderer, ringCx, ringCy, kRingOuterR, 4, homeTodayMinutes, goalMin, p);
    }

    // Telemetry + omnibus line left-aligned at infoX, immediately followed by the goal ring.
    renderer.drawText(SMALL_FONT_ID, teleX, teleY, teleMain.c_str(), p.ink, EpdFontFamily::BOLD);
    if (hasOmni) {
      renderer.drawText(SMALL_FONT_ID, teleX, omniY, omniLbl.c_str(), p.ink, EpdFontFamily::REGULAR);
    }

    // Crisp segmented tick progress bar + flush-right percentage.
    const int segBarW = std::max(40, infoW - pctLblW - 10);
    drawHomeSegmentedProgress(renderer, infoX, barY, segBarW, barH, displayProg, p);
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
  const int rowH = isPortrait ? 46 : 34;
  const int listH = 5 * rowH;             // 230
  const int listRuleY = listTop + listH;  // 524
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

    // Parked [ NEW ] pill centered vertically in its own right-hand slot clear of 02.
    if (i == 1 && homeMorningEdReady) {
      const int rw = renderer.getTextWidth(SMALL_FONT_ID, "[ NEW ]", EpdFontFamily::BOLD);
      const int readyPillW = rw + 16;
      const int readyPillX = idxX - 16 - readyPillW;
      const int readyPillY = ry + (rowH - (smallLh + 6)) / 2;
      drawHomeBracketPill(renderer, readyPillX, readyPillY, "NEW", !sel, fg, bg);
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
    const int activeGrowPct = recentBooks.empty()
                                  ? -1
                                  : ((homeLastBookOmniTotal >= 2u)
                                         ? static_cast<int>(homeLastBookPartPct)
                                         : (continueReadingProgress >= 0 ? std::min(100, continueReadingProgress) : 0));
    const int growStage = x4c::growStageForProgress(activeGrowPct);
    const char* growPath = x4c::growPlatePath(isNight, growStage);
    const char* leafPath = isNight ? "/screensavers/home_leaf.bin" : "/screensavers/light/home_leaf.bin";
    if (!x4c::streamPlateScaledBin(renderer, growPath, 224, 284, 6, 272, leafBoxX, leafBoxW, bandY, bandH, p.ink,
                                   isNight)) {
      (void)x4c::streamPlateScaledBin(renderer, leafPath, 224, 284, 6, 272, leafBoxX, leafBoxW, bandY, bandH, p.ink,
                                      isNight);
    }
  }

  // Quick-Command Overlay (hold Select) — 6 instant actions (incl. Demo Mode toggle).
  if (quickCmdOpen) {
    const int ow = std::min(376, innerW - 8);
    const int rowH = 44;
    const int oh = 44 + 6 * rowH + 14;
    const int ox = (pageWidth - ow) / 2;
    const int oy = (pageHeight - hintH - oh) / 2;
    renderer.fillRect(ox - 4, oy - 4, ow + 8, oh + 8, p.bg);
    x4c::drawCardFrame(renderer, ox, oy, ow, oh, p, true);
    x4c::drawPillTag(renderer, SMALL_FONT_ID, ox + 14, oy + 12, "QUICK CMD", p.ink, p.bg, 7, 2);
    const std::string tTag = homeThemeName(homeThemeId);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, tTag.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, ox + ow - tw - 14, oy + 14, tTag.c_str(), p.ink, EpdFontFamily::BOLD);
    const char* demoLabel = homeDemoMode ? "EXIT DEMO MODE" : "DEMO MODE";
    const char* demoTag = homeDemoMode ? "ON" : "OFF";
    const char* kCmds[6] = {"TOGGLE NIGHT INK", demoLabel, "NEW DAY (+1)", "QUICK TRANSFER", "FULL REFRESH", "SLEEP NOW"};
    const char* kTags[6] = {tTag.c_str(), demoTag, "DAY+", "XFER", "REFR", "SLP"};
    const int rowY0 = oy + 44;
    for (int i = 0; i < 6; ++i) {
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
  x4c::noteDisplayRefresh(wantFull || (cleanInitialRefresh && !firstRenderDone));
  renderer.displayBuffer(wantFull ? HalDisplay::FULL_REFRESH
                                  : ((cleanInitialRefresh && !firstRenderDone) ? HalDisplay::HALF_REFRESH
                                                                               : HalDisplay::FAST_REFRESH));
  lastRenderedThemeId = homeThemeId;
  firstRenderDone = true;
  if (coverGridUi && !recentsLoaded && !recentsLoading) {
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
