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

// Draws the real EPUB cover bitmap with aspect-fill center crop inside a tightly hugged 3D hardcover frame
// matching SHELF (zero white letterbox voids, dark banded spine, page-edge stack, shadow & ribbon).
bool drawRealCoverInSlot(const GfxRenderer& r, const RecentBook& bk, int x, int y, int maxW, int maxH,
                         bool drawRibbon, const x4c::Palette& pal, int& outW, int& outH,
                         uint8_t activeOmniPart = 0u) {
  outW = maxW;
  outH = maxH;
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
  constexpr int kSpineW = 10;
  constexpr int kEdgeW = 5;
  constexpr int kShOff = 5;
  const int maxCovW = std::max(16, maxW - kSpineW - kEdgeW - 2);
  const int maxCovH = std::max(24, maxH - 4);
  HalFile cf;
  bool drawn = false;
  if (Storage.openFileForRead("HOME", path, cf) && cf) {
    Bitmap bmp(cf);
    if (bmp.parseHeaders() == BmpReaderError::Ok && bmp.getWidth() > 0 && bmp.getHeight() > 0) {
      const float bw = static_cast<float>(bmp.getWidth());
      const float bh = static_cast<float>(bmp.getHeight());
      const float targetAspect = static_cast<float>(maxCovW) / static_cast<float>(maxCovH);
      const float bmpAspect = bw / bh;
      float cropX = 0.0f;
      float cropY = 0.0f;
      if (!bmp.is1Bit()) {
        if (bmpAspect > targetAspect) {
          cropX = std::max(0.0f, std::min(0.45f, 1.0f - (targetAspect / bmpAspect)));
        } else if (bmpAspect < targetAspect) {
          cropY = std::max(0.0f, std::min(0.45f, 1.0f - (bmpAspect / targetAspect)));
        }
      }
      const float effW = bw * (1.0f - cropX);
      const float effH = bh * (1.0f - cropY);
      float fit = std::min(static_cast<float>(maxCovW) / effW, static_cast<float>(maxCovH) / effH);
      if (fit > 1.0f) fit = 1.0f;  // GfxRenderer::drawBitmap never upscales
      const int drawW = std::max(1, static_cast<int>(std::floor(effW * fit)));
      const int drawH = std::max(1, static_cast<int>(std::floor(effH * fit)));
      const int frameW = drawW + kSpineW + kEdgeW + 2;
      const int frameH = drawH + 4;
      const int fx = x;
      const int fy = y + std::max(0, (maxH - frameH) / 2);
      const int covX = fx + kSpineW + 2;
      const int covY = fy + 2;
      r.fillRect(fx, fy, frameW, frameH, pal.bg);
      const auto clip = r.getClipRect();
      const int left = std::max(covX, clip[0]);
      const int top = std::max(covY, clip[1]);
      r.setClipRect(left, top, std::max(0, std::min(covX + drawW, clip[0] + clip[2]) - left),
                    std::max(0, std::min(covY + drawH, clip[1] + clip[3]) - top));
      r.fillRect(covX, covY, drawW, drawH, false);
      drawn = r.drawBitmap(bmp, covX, covY, drawW, drawH, cropX, cropY);
      r.setClipRect(clip[0], clip[1], clip[2], clip[3]);
      if (drawn) {
        x4c::drawHardcoverChrome(r, fx, fy, frameW, frameH, kSpineW, kEdgeW, kShOff, drawRibbon, pal);
        outW = frameW;
        outH = frameH;
      }
    }
  }
  x4c::safeClose(cf);
  return drawn;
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
  const uint32_t sz = f.size();
  if (sz != kExpectedBytes) {
    x4c::safeClose(f);
    return;
  }
  const int srcW = static_cast<int>(kWidth);
  const int srcH = static_cast<int>(kHeight);
  const int availH = std::max(0, bandH - 4);  // keep 2px clear top & bottom of the band rules
  if (availH <= 0) {
    x4c::safeClose(f);
    return;
  }
  const int drawH = std::min(srcH, availH);
  const int skipTop = (srcH > availH) ? ((srcH - availH) / 2) : 0;
  const int startY = bandY + (bandH - drawH) / 2;
  const int skipLeft = (srcW > boxW) ? ((srcW - boxW) / 2) : 0;
  const int drawW = std::min(srcW, boxW);
  const int destX = boxLeft + (boxW - drawW) / 2;
  if (skipTop > 0 && !f.seek(static_cast<uint32_t>(skipTop) * kRowBytes)) {
    x4c::safeClose(f);
    return;
  }
  uint8_t rowBuf[kRowBytes] = {};
  for (int row = 0; row < drawH; ++row) {
    if (f.read(rowBuf, kRowBytes) != static_cast<int>(kRowBytes)) break;
    const int dy = startY + row;
    int runStart = -1;
    for (int col = 0; col < drawW; ++col) {
      const int sx = skipLeft + col;
      const bool bitOn = ((rowBuf[sx >> 3] >> (7 - (sx & 7))) & 1u) != 0u;
      if (bitOn == drawBit) {
        if (runStart < 0) runStart = col;
      } else if (runStart >= 0) {
        r.fillRect(destX + runStart, dy, col - runStart, 1, ink);
        runStart = -1;
      }
    }
    if (runStart >= 0) {
      r.fillRect(destX + runStart, dy, drawW - runStart, 1, ink);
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
}  // namespace

int HomeActivity::getMenuItemCount() const {
  if (coverGridUi) {
    int count = 4;  // File Browser, Library, File transfer, Settings
    if (!recentBooks.empty()) count += static_cast<int>(recentBooks.size());
    if (slotItem() != HomeMenuItem::NONE) count++;
    return count;
  }
  // X4C OS v14.1 deliberate 5-item editorial Home index (01 BOOKS..05 SYSTEM).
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
  // X4C OS v14.1 HomeActivity — Grid-locked 480x800 Swiss-brutalist front page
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
  const int footY = pageHeight - hintH;  // 758 on 800px portrait

  // 1. Header (y=0..42, 2px bottom rule) — X4C // OS left, streak center once daily goal is met, HH:MM + battery right.
  const uint32_t goalMin = homeDailyGoalMinutes >= inkcards::kMinDailyGoalMinutes
                               ? homeDailyGoalMinutes
                               : inkcards::kDefaultDailyGoalMinutes;
  const std::string streakLbl =
      (homeTodayMinutes >= goalMin && homeStreakDays > 0u) ? (std::to_string(homeStreakDays) + "D STREAK") : "";
  char homeClockBuf[10] = {};
  const bool hasHomeClock = halClock.formatTime(homeClockBuf, sizeof(homeClockBuf), false);
  if (hasHomeClock) {
    struct tm clk = {};
    if (halClock.localTime(clk) && clk.tm_year >= 120) {
      lastRenderedClockMinute = clk.tm_hour * 60 + clk.tm_min;
    }
  }
  x4c::drawHomeStatusBar(renderer, pageWidth, headerBottom, "X4C", "// OS",
                         streakLbl.empty() ? nullptr : streakLbl.c_str(), pctStr.c_str(), true, battPct, p,
                         UI_10_FONT_ID, SMALL_FONT_ID, sidePad, hasHomeClock ? homeClockBuf : nullptr);

  // 2. Hero Band (y=44..316): hard vertical split
  //    Left cover lane: x=20..170 (150px wide), y=58..268 (210px tall)
  //    Right copy lane: x=186..460 (274px wide)
  const int thumbX = sidePad;            // 20
  const int thumbY = isPortrait ? 58 : (headerBottom + 10);
  const int maxCoverW = isPortrait ? 150 : 100;
  const int maxCoverH = isPortrait ? 210 : 146;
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
  const bool coverDrawn = !recentBooks.empty() &&
                          drawRealCoverInSlot(renderer, recentBooks.front(), thumbX, thumbY, maxCoverW, maxCoverH,
                                              (heroProg > 0 && heroProg < 100), p, coverW, coverH, heroOmniPart);
  if (!coverDrawn) {
    const char* fTitle = recentBooks.empty() ? "Library" : recentBooks.front().title.c_str();
    const char* fAuth = (recentBooks.empty() || recentBooks.front().author.empty())
                            ? nullptr
                            : recentBooks.front().author.c_str();
    const uint32_t fHash = recentBooks.empty()
                               ? 2166136261u
                               : inkcards::BookLedger::computeBookHash(recentBooks.front().path,
                                                                       recentBooks.front().title);
    x4c::drawHardcoverBook(renderer, thumbX, thumbY, coverW, coverH, fTitle, fAuth, nullptr, fHash, p,
                           SMALL_FONT_ID, SMALL_FONT_ID, true, heroProg);
  }

  constexpr int kHeroRightX = 186;
  constexpr int kHeroRightEdge = 460;
  constexpr int kHeroRightW = kHeroRightEdge - kHeroRightX;  // 274
  const int infoX = isPortrait ? kHeroRightX : (thumbX + coverW + 16);
  const int infoRight = isPortrait ? kHeroRightEdge : (pageWidth - sidePad);
  const int infoW = isPortrait ? kHeroRightW : std::max(80, infoRight - infoX);
  const int smallLh = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10Lh = renderer.getLineHeight(UI_10_FONT_ID);
  const int titleLh = renderer.getLineHeight(UI_12_FONT_ID);

  // Clean unboxed RESUME label + 1px underline (solid inverted bar only when hero card is focused).
  const char* resumeTxt = recentBooks.empty() ? "READING" : "RESUME";
  const int resumeTw = renderer.getTextWidth(SMALL_FONT_ID, resumeTxt, EpdFontFamily::BOLD);
  const int resumeBarH = smallLh + 6;
  if (cardSelected) {
    renderer.fillRect(infoX, thumbY, resumeTw + 16, resumeBarH, p.ink);
    renderer.drawText(SMALL_FONT_ID, infoX + 8, thumbY + 3, resumeTxt, p.bg, EpdFontFamily::BOLD);
  } else {
    renderer.drawText(SMALL_FONT_ID, infoX, thumbY + 2, resumeTxt, p.ink, EpdFontFamily::BOLD);
    renderer.fillRect(infoX, thumbY + resumeBarH - 2, infoW, 1, p.ink);
  }

  const int barY = isPortrait ? 286 : (thumbY + maxCoverH + 10);
  if (!recentBooks.empty()) {
    const auto& bk = recentBooks.front();

    // Bold Title (up to 2 wrapped lines strictly inside x=186..460)
    const auto titleLines = renderer.wrappedText(UI_12_FONT_ID, bk.title.c_str(), infoW, 2);
    int ty = thumbY + resumeBarH + (isPortrait ? 10 : 5);
    for (const auto& ln : titleLines) {
      renderer.drawText(UI_12_FONT_ID, infoX, ty, ln.c_str(), p.ink, EpdFontFamily::BOLD);
      ty += titleLh;
    }

    // Author Line positioned dynamically below Title (strictly above lower hero lane)
    int authorBottom = ty;
    if (!bk.author.empty() && ty + 4 + smallLh <= (barY - 94)) {
      const std::string auth = truncateToWidth(renderer, SMALL_FONT_ID, bk.author, infoW);
      renderer.drawText(SMALL_FONT_ID, infoX, ty + 4, auth.c_str(), p.ink, EpdFontFamily::REGULAR);
      authorBottom = ty + 4 + smallLh;
    }

    // Split Lower Hero Lane (hard boundary — ZERO text/ring collision):
    //   Left sub-lane:  x=186..356 (170px max width, truncated cleanly before x=356)
    //   Clean gutter:   x=356..374 (18px)
    //   Right sub-lane: x=374..460 (86px, uniform-stroke 60m ring cx=417, outerR=38 -> x=379..455)
    constexpr int kTeleLaneRight = 356;
    constexpr int kRingLaneLeft = 374;
    constexpr int kRingOuterR = 38;
    constexpr int kRingCx = (kRingLaneLeft + kHeroRightEdge) / 2;  // 417
    const int zoneTop = std::max(authorBottom + 8, isPortrait ? 190 : (authorBottom + 4));
    const int zoneBot = isPortrait ? 270 : (barY - 6);
    const int zoneMidY = (zoneTop + zoneBot) / 2;
    const int ringCy = std::max(zoneTop + kRingOuterR, std::min(zoneBot - kRingOuterR, zoneMidY));
    const int textMaxW = isPortrait ? (kTeleLaneRight - infoX) : infoW;  // 170px strict cap

    const uint32_t matchedBookMins = (homeLastBookMatched || homeTitlesMatch(bk.title, homeLastBookTitle))
                                         ? homeLastBookMinutes
                                         : 0u;
    const std::string bookDur = (matchedBookMins == 0u)
                                    ? std::string("0m")
                                    : inkcards::ReadingStats::formatDuration(matchedBookMins);
    const std::string teleMain = truncateToWidth(renderer, UI_10_FONT_ID, std::to_string(heroProg) + "% · " + bookDur,
                                                 textMaxW);
    const bool hasOmni = (homeLastBookOmniTotal >= 2u);
    const int teleTotalH = hasOmni ? (ui10Lh + 6 + smallLh) : ui10Lh;
    const int teleY = zoneMidY - teleTotalH / 2;
    renderer.drawText(UI_10_FONT_ID, infoX, teleY, teleMain.c_str(), p.ink, EpdFontFamily::BOLD);
    if (hasOmni) {
      const std::string omniLbl = truncateToWidth(
          renderer, SMALL_FONT_ID,
          std::to_string(homeLastBookOmniDone) + "/" + std::to_string(homeLastBookOmniTotal) + " Omnibus",
          textMaxW);
      renderer.drawText(SMALL_FONT_ID, infoX, teleY + ui10Lh + 6, omniLbl.c_str(), p.ink, EpdFontFamily::REGULAR);
    }

    if (isPortrait) {
      x4c::drawCircularGoalRing(renderer, kRingCx, ringCy, kRingOuterR, 5, homeTodayMinutes, goalMin, p,
                                SMALL_FONT_ID);
    }
  } else {
    const int titleTop = thumbY + resumeBarH + 14;
    renderer.drawText(UI_12_FONT_ID, infoX, titleTop, "Open Books", p.ink, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, infoX, titleTop + titleLh + 6, "No active book yet", p.ink,
                      EpdFontFamily::REGULAR);
  }

  // Full-width Progress Bar (x=20..460, y=286, h=8), then 2px divider rule at y=314.
  renderer.drawRect(sidePad, barY, innerW, 8, 1, p.ink);
  if (heroProg > 0) {
    const int maxFillW = innerW - 4;
    const int fillW = std::max(4, (maxFillW * heroProg) / 100);
    renderer.fillRect(sidePad + 2, barY + 2, std::min(maxFillW, fillW), 4, p.ink);
  }
  const int heroRuleY = isPortrait ? 314 : (barY + 16);
  renderer.fillRect(0, heroRuleY, pageWidth, 2, p.ink);

  // 3. Deliberate 5-Item Editorial Home Index (01..05, y=316..526: 5 rows x 42px = 210px).
  //    Zero vertical crosshairs, zero empty 6th tile, crisp x=20..460 horizontal dividers.
  struct TileSpec {
    const char* label;
    int iconKind;
  };
  static constexpr TileSpec kHomeItems[5] = {
      {"BOOKS", 0}, {"NEWS", 1}, {"STUDY", 2}, {"STATS", 3}, {"SYSTEM", 4},
  };

  const int listTop = heroRuleY + 2;  // 316
  const int rowH = isPortrait ? 42 : 34;
  const int listH = 5 * rowH;         // 210
  const int listRuleY = listTop + listH;  // 526
  const int activeMenuIdx = selectorIndex - static_cast<int>(recentBooks.size());
  const int labelLh = renderer.getLineHeight(UI_10_FONT_ID);

  for (int i = 0; i < 5; ++i) {
    const int ry = listTop + i * rowH;
    const bool sel = (activeMenuIdx == i);
    const bool fg = sel ? p.bg : p.ink;
    if (sel) {
      renderer.fillRect(sidePad, ry, innerW, rowH, p.ink);
      // Clean 4px left-edge notch separated by a 2px slit.
      renderer.fillRect(sidePad + 4, ry, 2, rowH, p.bg);
    } else if (i > 0) {
      renderer.fillRect(sidePad, ry, innerW, 1, p.ink);
    }
    const int icx = sidePad + (sel ? 14 : 10);
    const int icy = ry + (rowH - 24) / 2;
    x4c::drawHomeIcon(renderer, kHomeItems[i].iconKind, icx, icy, fg, sel ? p.ink : p.bg);
    const int lx = sidePad + (sel ? 48 : 44);
    const int ly = ry + (rowH - labelLh) / 2;
    renderer.drawText(UI_10_FONT_ID, lx, ly, kHomeItems[i].label, fg, EpdFontFamily::BOLD);

    // Flush-right instrument index (01..05) aligned to x=450 (10px inside x=460 edge).
    char idxBuf[4] = {'0', static_cast<char>('1' + i), '\0', '\0'};
    const int iw = renderer.getTextWidth(SMALL_FONT_ID, idxBuf, EpdFontFamily::REGULAR);
    const int idxX = (sidePad + innerW) - 10 - iw;
    renderer.drawText(SMALL_FONT_ID, idxX, ry + (rowH - smallLh) / 2, idxBuf, fg, EpdFontFamily::REGULAR);

    // 02 NEWS READY tag flush-right to the left of 02 with explicit 12px gap (never collides).
    if (i == 1 && homeMorningEdReady) {
      const char* readyTxt = "READY";
      const int rw = renderer.getTextWidth(SMALL_FONT_ID, readyTxt, EpdFontFamily::BOLD);
      const int readyX = idxX - 12 - rw;
      renderer.drawText(SMALL_FONT_ID, readyX, ry + (rowH - smallLh) / 2, readyTxt, fg, EpdFontFamily::BOLD);
    }
  }
  // 2px full-width rule at y=526 terminating command index.
  renderer.fillRect(0, listRuleY, pageWidth, 2, p.ink);

  // 4. Split Bottom Band (y=528..758, 230px tall, symmetric 20px outer margins):
  //    Left (x=20..244, 224px): ALL-TIME Ledger | Gutter (x=244..260, 16px) | Right (x=260..460, 200px): leaf plate.
  const int bandY = listRuleY + 2;
  const int bandH = footY - bandY;
  if (isPortrait && bandH >= 160) {
    constexpr int lx = sidePad;      // 20
    constexpr int lw = 224;          // x=20..244
    constexpr int gutterW = 16;      // x=244..260
    constexpr int leafBoxX = lx + lw + gutterW;  // 260
    const int leafBoxW = (sidePad + innerW) - leafBoxX;  // 200 (x=260..460)
    const int rowH2 = bandH >= 220 ? 42 : 36;
    const int ledgerTotalH = smallLh + 8 + 4 * rowH2;
    const int hdrY = bandY + (bandH - ledgerTotalH) / 2;
    renderer.drawText(SMALL_FONT_ID, lx, hdrY, "ALL-TIME", p.ink, EpdFontFamily::BOLD);
    const int hdrRuleY = hdrY + smallLh + 8;
    renderer.fillRect(lx, hdrRuleY, lw, 1, p.ink);

    const std::string timeVal = (homeTotalMinutes == 0u)
                                    ? std::string("0m")
                                    : inkcards::ReadingStats::formatDuration(homeTotalMinutes);
    const std::string booksStr = std::to_string(homeBooksFinished);
    const std::string pagesStr = formatWithCommas(homeTotalPages);
    const std::string bestStr = std::to_string(homeBestStreakDays) + "d";
    const char* rowLabels[4] = {"BOOKS", "PAGES", "TIME", "BEST STREAK"};
    const char* rowValues[4] = {booksStr.c_str(), pagesStr.c_str(), timeVal.c_str(), bestStr.c_str()};
    const int valLh = renderer.getLineHeight(UI_10_FONT_ID);
    for (int rIdx = 0; rIdx < 4; ++rIdx) {
      const int ry = hdrRuleY + rIdx * rowH2;
      renderer.drawText(SMALL_FONT_ID, lx, ry + (rowH2 - smallLh) / 2, rowLabels[rIdx], p.ink, EpdFontFamily::REGULAR);
      const int vw = renderer.getTextWidth(UI_10_FONT_ID, rowValues[rIdx], EpdFontFamily::BOLD);
      // True flush-right tabular alignment to x = lx + lw (244).
      renderer.drawText(UI_10_FONT_ID, lx + lw - vw, ry + (rowH2 - valLh) / 2, rowValues[rIdx], p.ink,
                        EpdFontFamily::BOLD);
      renderer.fillRect(lx, ry + rowH2 - 1, lw, 1, p.ink);
    }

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
