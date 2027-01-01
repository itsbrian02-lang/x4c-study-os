#pragma once

#include <BookLedger.h>
#include <GfxRenderer.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace x4c {

extern const char kVersionStr[];
extern const char kVersionUpper[];
constexpr int kEdgeMargin = 20;
constexpr int kHeaderH = 44;

// Process-wide panel refresh telemetry for Diagnostics (lock-free, zero heap).
void noteDisplayRefresh(bool full);
uint32_t partialRefreshCount();
uint32_t fullRefreshCount();

// Unified 2-theme palette derived from persisted SystemPrefs::themeId:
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

void drawBracketFrame(const GfxRenderer& r, int x, int y, int w, int h, int arm, int thick, bool ink);
void drawCardFrame(const GfxRenderer& r, int x, int y, int w, int h, const Palette& p, bool selected);
void drawSegmentedBar(const GfxRenderer& r, int x, int y, int w, int h, uint32_t current, uint32_t total,
                      int segments, bool ink);
int drawPillTag(const GfxRenderer& r, int fontId, int x, int y, const char* text, bool ink, bool bg,
                int padX = 7, int padY = 2);
void drawBatteryGlyph(const GfxRenderer& r, int x, int y, uint16_t pct, bool ink);
void drawHeroBatteryGlyph(const GfxRenderer& r, int cx, int cy, uint16_t pct, bool ink);
bool formatHeaderClock(char* buf, size_t bufSize, bool use12Hour = false);
void drawStatusBar(const GfxRenderer& r, int width, const char* leftBold, const char* leftMuted,
                   const char* centerBadge, const char* rightText, bool showBattery, uint16_t battPct,
                   const Palette& p, int fontBold, int fontSmall);
void drawIndexRow(const GfxRenderer& r, int x, int y, int w, int h, int indexNum, const char* label,
                  const char* rightBadge, bool selected, const Palette& p, int fontMain, int fontSmall);
void drawFooterBar(const GfxRenderer& r, int width, int height, int barH, const char* const labels[4],
                   const Palette& p, int fontId);
void drawCircularGoalRing(const GfxRenderer& r, int cx, int cy, int outerR, int strokeW, uint32_t currentMin,
                          uint32_t goalMin, const Palette& p, int fontId);
void drawPulsePair(const GfxRenderer& r, int x, int y, int w, int h, const char* leftLbl, uint32_t leftStreak,
                   const uint32_t leftVals[7], const char* rightLbl, uint32_t rightStreak,
                   const uint32_t rightVals[7], const Palette& p, int fontSmall);
void drawSleepModalStrip(const GfxRenderer& r, int fontTitle, int fontSub, const char* message, const Palette& p);
void drawDiamond(const GfxRenderer& r, int cx, int cy, int halfSize, bool ink);
void drawHomeFooterBar(const GfxRenderer& r, int width, int height, int barH, const char* const labels[4],
                       const Palette& p, int fontId, bool boldFirst);
void formatArticleStrippedMonogram(const std::string& title, char out[3]);
void drawHomeIcon(const GfxRenderer& r, int iconId, int x, int y, bool fg, bool bg);
void drawHardcoverChrome(const GfxRenderer& r, int fx, int fy, int fw, int fh, int spineW, int edgeW, int shOff,
                         bool drawRibbon, const Palette& p);
void drawHardcoverBook(const GfxRenderer& r, int x, int y, int w, int h, const char* title, const char* author,
                       const char* badge, uint32_t bookHash, const Palette& p, int fontTitle, int fontSmall,
                       bool compact = false, int progressPct = -1);

// Unified X4C Chrome design system shared across menus & stock screens.
namespace chrome {

void drawHeader(const GfxRenderer& r, int width, const char* leftTag, const char* centerPillOrNull,
                const char* rightText, bool showBattery, uint16_t battPct, const Palette& p, int fontBold,
                int fontSmall);
void drawFooter(const GfxRenderer& r, int width, int height, int barH, const char* k0, const char* k1,
                const char* k2, const char* k3, const Palette& p, int fontId);
void drawMenuRow(const GfxRenderer& r, int x, int y, int w, int h, const char* idxStr, const char* title,
                 const char* subtitleOrNull, const char* rightBadgeOrNull, bool selected, const Palette& p,
                 int fontMain, int fontSmall);

}  // namespace chrome

uint8_t computeActiveOmnibusPart(uint8_t finishedParts, uint8_t subCount, uint8_t progressPct);
// Reads /inkcards/omnibus/<hash>.breaks (line 1 = subCount, lines 2..N+1 = sub-book titles, optional |spine).
// Returns subCount (>= 2) when present and valid, else 0. If activePart >= 1 and a non-empty
// title line exists for that 1-indexed part, writes it (stripped of any |spine) to outTitle.
uint8_t loadOmnibusMeta(uint32_t bookHash, uint8_t activePart, std::string& outTitle);
// Loads all sub-book titles and optional explicit start spine indices from /inkcards/omnibus/<hash>.breaks.
uint8_t loadOmnibusBreaks(uint32_t bookHash, std::vector<std::string>& outTitles,
                          int16_t outSpines[inkcards::kMaxOmnibusSubBooks]);
// Resolves the 1-indexed active omnibus volume (and completed count) from exact EPUB spine boundaries
// (explicit |spine in .breaks or auto-matched against /.crosspoint/<hash>/book.bin TOC), falling back
// to equal progress-percentage slicing when spine boundaries are unavailable. Cached in RAM; call outside render().
uint8_t resolveOmnibusActivePart(uint32_t bookHash, const std::string& bookPath, int currentSpine,
                                 uint8_t progressPct, uint8_t finishedParts, uint8_t subCount,
                                 uint8_t* outResolvedDone = nullptr, std::string* outPartTitle = nullptr);
struct OmnibusVolumeInfo {
  uint8_t activePart = 0u;
  uint8_t resolvedDone = 0u;
  uint8_t subCount = 0u;
  uint8_t partPct = 0u;
  uint16_t partBp = 0u;
  uint32_t partStartBytes = 0u;
  uint32_t partEndBytes = 0u;
  std::string partTitle;
};
// Resolves active omnibus part + byte-accurate per-volume progress (0..10000 bp, 0..100%) using
// cached BookMetadataCache cumulative spine sizes. Falls back to proportional progress slice if
// spine byte bounds are unavailable. Cached in RAM; call outside render().
bool resolveOmnibusVolumeInfo(uint32_t bookHash, const std::string& bookPath, int currentSpine,
                              float spineFraction, uint8_t progressPct, uint8_t finishedParts,
                              uint8_t subCount, OmnibusVolumeInfo& outInfo);
// Deterministic non-zero BKLD v2 hash for an individual 1-indexed omnibus sub-book rating record.
uint32_t computeOmnibusPartHash(uint32_t parentHash, uint8_t part);

struct PlateQuadPt {
  int x;
  int y;
};

// Streams a byte-aligned MSB-first 1bpp SD plate (<= 480px wide, 60 B stack buffer, zero heap, safeClose only).
// Returns false cleanly if missing or wrong size so callers can render a procedural fallback.
bool streamPlateBin(const GfxRenderer& r, const char* path, int destX, int destY, int width, int height,
                    bool ink, bool drawBit);
// Streams/blits a byte-aligned MSB-first 1bpp SD plate scaled into (boxLeft, bandY, boxW, bandH).
bool streamPlateScaledBin(const GfxRenderer& r, const char* path, int srcW, int srcH, int winY, int winH,
                          int boxLeft, int boxW, int bandY, int bandH, bool ink, bool drawBit);
// Preloads active-theme UI engraving plates into PSRAM (no-op without BOARD_HAS_PSRAM) for 0 SD reads in render().
void warmUiPlates(bool isNight);
// Renders an antique uppercase title (perspective-tilted to match the engraved 3D leather cover)
// directly inside the title bed of home_book/shelf_book plates.
// titleInk=false is physical white ink (dark editions 0/2/3); titleInk=true is physical black ink (ivory edition 1).
void drawTitleOnBookPlate(const GfxRenderer& r, const char* title, int centerX, int centerY, int bedW, int bedH,
                          float slope = -0.195f, bool allowScale2 = true, bool titleInk = false);
// Deterministic antique book edition helpers (6 distinct woodcut bindings 0..5):
//   0=Victorian Baroque dark, 1=Ivory Vellum (black ink), 2=Half-Leather & Linen,
//   3=Art Deco cloth, 4=Medieval Gothic Clasp Folio, 5=Botanical Field Press (black ink).
constexpr uint32_t kBookEditionCount = 6u;
const char* bookPlatePath(bool isNight, bool isShelf, uint32_t bookHash);
const char* spinePlatePath(bool isNight, uint32_t bookHash);
// Home grow room progression helpers (5 stages 0..4 mapped to active book reading progress %).
int growStageForProgress(int progressPct);
const char* growPlatePath(bool isNight, int stage);
void warmGrowPlate(bool isNight, int stage);
bool bookPlateUsesBlackTitle(uint32_t bookHash);
struct BookPlateTitleBed {
  int cx;
  int cy;
  int w;
  int h;
  float slope;
};
BookPlateTitleBed homeBookTitleBed(uint32_t coverHash);
BookPlateTitleBed shelfBookTitleBed(uint32_t coverHash);
// Streams a 48x152 MSB-first 1bpp antique woodcut standing spine (6 B/row stack buffer, zero heap, safeClose only),
// preserving top arch cap & bottom medallion verbatim while cleanly trimming the flat middle panel to targetH.
bool streamSpinePlateBin(const GfxRenderer& r, const char* path, int destX, int destY, int targetH, bool ink,
                         bool drawBit);
// Draws a crisp bottom-to-top antique uppercase spine title reusing the 144 B 5x6 glyph set (zero extra Flash).
void drawVerticalTitleOnSpine(const GfxRenderer& r, const char* title, int centerX, int topY, int botY,
                              bool titleInk);
// Draws a tilted engraved omnibus partition nameplate (e.g., "BOOK 2/4") directly below the bottom scroll
// on home_book/shelf_book plates using the matching 5x6 uppercase script.
void drawOmnibusTagOnBookPlate(const GfxRenderer& r, uint8_t activePart, uint8_t totalParts, int centerX,
                               int centerY, float slope = -0.195f, bool titleInk = false);

// Woodcut book cover emblems packed in /screensavers/book_icons.bin (5,248 B: 16x40x40 + 16x32x32),
// plus optional per-book bespoke emblems at /inkcards/book_icons/<hash8>[_p<part>].bin (328 B each).
constexpr uint8_t kBookIconCount = 16u;
struct BookPlateIconSpot {
  int cx;
  int cy;
  float slope;
  bool useMedallion;
};
BookPlateIconSpot homeBookIconSpot(uint32_t coverHash);
BookPlateIconSpot shelfBookIconSpot(uint32_t coverHash);
uint8_t selectBookIconIndex(const char* title, const char* author, uint32_t bookHash);
// Preloads a per-book 200 B woodcut icon into PSRAM (negative-cached if absent; 0 SD reads in render()).
void warmBookIcon(uint32_t bookHash, uint8_t omniPart = 0u);
void drawIconOnBookPlate(const GfxRenderer& r, uint8_t iconIdx, int centerX, int centerY, bool isShelf, float slope,
                         bool titleInk, bool useMedallion);
// Draws cached bespoke per-book emblem if warmed, else falls back to the 16-icon atlas.
void drawBookCoverEmblem(const GfxRenderer& r, uint32_t bookHash, uint8_t omniPart, uint8_t fallbackIconIdx,
                         int centerX, int centerY, bool isShelf, float slope, bool titleInk, bool useMedallion);

}  // namespace x4c
