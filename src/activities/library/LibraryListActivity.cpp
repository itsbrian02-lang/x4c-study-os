#include "LibraryListActivity.h"

#include <BoardConfig.h>
#include <BookLedger.h>
#include <FreeInkUIIcon.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryText.h>
#include <Logging.h>
#include <Memory.h>
#include <ReadingStats.h>
#include <TimeUtil.h>
#include <Utf8.h>
#include <Utf8Util.h>

#include <algorithm>
#include <cstdio>

#include <Epub.h>
#include <FsHelpers.h>
#include <cctype>
#include <cstring>
#include <ctime>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/X4cTheme.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/CatalogScreens.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "components/icons/listIcons.h"
#include "components/icons/search32.h"
#include "fontIds.h"
#include "util/BookCacheUtils.h"
#include "util/X4cStorage.h"

namespace fui = freeink::ui;

namespace {
constexpr int SIDE_PADDING = 12;

// Side clearance for the footer text in the panel's bottom corners.
int bottomCornerClearance() {
  const auto& board = BoardConfig::ACTIVE;
  return board.bottomCornerRadius != 0 ? board.bottomCornerRadius : board.cornerRadius;
}

constexpr unsigned long LONG_PRESS_MS = 1000;

constexpr int RECENT_TAB = 0;
constexpr int TITLE_TAB = 1;
constexpr int AUTHOR_TAB = 2;
constexpr int GENRE_TAB = 3;
constexpr int READ_TAB = 4;
constexpr int TAB_SLOTS = READ_TAB + 1;

constexpr char GENRE_CACHE_PATH[] = "/.crosspoint/library_genres.bin";
constexpr char GENRE_CACHE_BAK[] = "/.crosspoint/library_genres.bak";
constexpr char GENRE_CACHE_TMP[] = "/.crosspoint/library_genres.tmp";
constexpr char SORT_CFG_PATH[] = "/.crosspoint/library_sort.cfg";
constexpr char SORT_CFG_BAK[] = "/.crosspoint/library_sort.bak";
constexpr char SORT_CFG_TMP[] = "/.crosspoint/library_sort.tmp";
constexpr char GENRE_MAGIC[4] = {'G', 'R', 'N', '1'};
constexpr uint16_t GENRE_VERSION = 1;
constexpr char UNCATEGORIZED_GENRE[] = "Uncategorized";

inline void safeClose(HalFile& f) { x4c::safeClose(f); }

uint32_t libTodayEpochDay() { return x4c::rtcTodayEpochDay(); }

uint32_t genreCrc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) {
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

std::string normalizeGenre(const std::string& raw) {
  size_t s = 0;
  while (s < raw.size() && std::isspace(static_cast<unsigned char>(raw[s]))) ++s;
  size_t e = raw.size();
  while (e > s && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
  if (s >= e) return UNCATEGORIZED_GENRE;
  std::string out;
  out.reserve(23);
  bool prevSpace = false;
  for (size_t i = s; i < e && out.size() < 23; ++i) {
    const char c = raw[i];
    if (c == ',' || c == ';' || c == '/' || c == '|') break;
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!prevSpace && !out.empty()) out.push_back(' ');
      prevSpace = true;
    } else {
      out.push_back(c);
      prevSpace = false;
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out.empty() ? std::string(UNCATEGORIZED_GENRE) : out;
}

std::string lowerGenre(const std::string& s) {
  std::string out = s;
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

constexpr bool isDescendingTab(const int tab, const uint8_t descendingTabs) {
  return (descendingTabs & (1u << tab)) != 0;
}

constexpr bool isDescending(const library::SortOrder order) {
  return order == library::SortOrder::RecentDesc || order == library::SortOrder::TitleDesc ||
         order == library::SortOrder::AuthorDesc;
}

constexpr bool isRecentSort(const library::SortOrder order) {
  return order == library::SortOrder::RecentAsc || order == library::SortOrder::RecentDesc;
}

constexpr bool isAuthorSort(const library::SortOrder order) {
  return order == library::SortOrder::AuthorAsc || order == library::SortOrder::AuthorDesc;
}

constexpr library::SortOrder orderForTab(const int tab, const uint8_t descendingTabs) {
  const bool descending = (descendingTabs & (1u << tab)) != 0;
  if (tab == TITLE_TAB) return descending ? library::SortOrder::TitleDesc : library::SortOrder::TitleAsc;
  if (tab == AUTHOR_TAB) return descending ? library::SortOrder::AuthorDesc : library::SortOrder::AuthorAsc;
  if (tab == GENRE_TAB || tab == READ_TAB) return library::SortOrder::TitleAsc;
  return descending ? library::SortOrder::RecentDesc : library::SortOrder::RecentAsc;
}

const char* tabLabelFor(const int tab) {
  (void)tab;
  // Icon-only 5-tab bar (Recent / Title / Author / Genre / Read): labels are
  // painted as 16x16 pure-vector 1-bit icons by drawLibraryTabIcons().
  return "";
}

const char* headerSectionName(const int tab) {
  if (tab == TITLE_TAB) return "TITLE";
  if (tab == AUTHOR_TAB) return "AUTHOR";
  if (tab == GENRE_TAB) return "GENRE";
  if (tab == READ_TAB) return "READ";
  return "RECENT";
}

// Pure 1-bit vector 16x16 icons for the 5 Library tabs (zero embedded Flash arrays).
void drawMidpointCircle(const GfxRenderer& r, int cx, int cy, int rad, bool ink) {
  int dx = rad;
  int dy = 0;
  int err = 1 - rad;
  while (dx >= dy) {
    r.drawPixel(cx + dx, cy + dy, ink);
    r.drawPixel(cx + dy, cy + dx, ink);
    r.drawPixel(cx - dy, cy + dx, ink);
    r.drawPixel(cx - dx, cy + dy, ink);
    r.drawPixel(cx - dx, cy - dy, ink);
    r.drawPixel(cx - dy, cy - dx, ink);
    r.drawPixel(cx + dy, cy - dx, ink);
    r.drawPixel(cx + dx, cy - dy, ink);
    ++dy;
    if (err < 0) {
      err += 2 * dy + 1;
    } else {
      --dx;
      err += 2 * (dy - dx) + 1;
    }
  }
}

void drawTabVectorIcon(const GfxRenderer& r, int tab, int x, int y, bool ink) {
  const bool bg = !ink;
  switch (tab) {
    case RECENT_TAB: {
      // Clock: crisp outer circle (midpoint integer algorithm) + hour & minute hands
      drawMidpointCircle(r, x + 8, y + 8, 7, ink);
      drawMidpointCircle(r, x + 8, y + 8, 6, ink);
      r.fillRect(x + 7, y + 4, 2, 5, ink);
      r.fillRect(x + 8, y + 7, 4, 2, ink);
      r.fillRect(x + 7, y + 7, 2, 2, ink);
      break;
    }
    case TITLE_TAB: {
      // Book / lined page: outer frame + bold left spine + 3 horizontal lines
      r.drawRect(x + 2, y + 1, 12, 14, 1, ink);
      r.fillRect(x + 2, y + 1, 3, 14, ink);
      r.fillRect(x + 7, y + 4, 5, 2, ink);
      r.fillRect(x + 7, y + 7, 5, 1, ink);
      r.fillRect(x + 7, y + 10, 4, 1, ink);
      break;
    }
    case AUTHOR_TAB: {
      // Person / bust silhouette: head + rounded shoulders
      r.fillRect(x + 6, y + 2, 4, 5, ink);
      r.fillRect(x + 5, y + 3, 6, 3, ink);
      r.fillRect(x + 4, y + 9, 8, 2, ink);
      r.fillRect(x + 3, y + 10, 10, 5, ink);
      r.fillRect(x + 2, y + 12, 12, 3, ink);
      r.drawPixel(x + 3, y + 10, bg);
      r.drawPixel(x + 12, y + 10, bg);
      break;
    }
    case GENRE_TAB: {
      // Tag / label: angled left nose + rectangular body + string hole
      r.drawLine(x + 2, y + 8, x + 6, y + 4, ink);
      r.drawLine(x + 2, y + 8, x + 6, y + 12, ink);
      r.drawLine(x + 6, y + 4, x + 14, y + 4, ink);
      r.drawLine(x + 6, y + 12, x + 14, y + 12, ink);
      r.drawLine(x + 14, y + 4, x + 14, y + 12, ink);
      r.drawLine(x + 3, y + 8, x + 6, y + 5, ink);
      r.drawLine(x + 3, y + 8, x + 6, y + 11, ink);
      r.fillRect(x + 6, y + 7, 2, 2, ink);
      break;
    }
    case READ_TAB: {
      // Checkmark-in-box: crisp square frame + bold 2px checkmark
      r.drawRect(x + 1, y + 1, 14, 14, 1, ink);
      r.drawLine(x + 4, y + 8, x + 7, y + 11, 2, ink);
      r.drawLine(x + 7, y + 11, x + 12, y + 5, 2, ink);
      break;
    }
    default:
      break;
  }
}

void drawSortTriangle(const GfxRenderer& r, int x, int y, bool descending, bool ink) {
  // Small crisp 7x4 sort-direction indicator beside the active sortable tab icon.
  if (descending) {
    r.fillRect(x, y, 7, 1, ink);
    r.fillRect(x + 1, y + 1, 5, 1, ink);
    r.fillRect(x + 2, y + 2, 3, 1, ink);
    r.drawPixel(x + 3, y + 3, ink);
  } else {
    r.drawPixel(x + 3, y, ink);
    r.fillRect(x + 2, y + 1, 3, 1, ink);
    r.fillRect(x + 1, y + 2, 5, 1, ink);
    r.fillRect(x, y + 3, 7, 1, ink);
  }
}

}  // namespace

LibraryListActivity::LibraryListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiTabListActivity("Library", renderer, mappedInput, true) {
  // Equal-width full-slot pills for the 5 icon-only tabs (generous touch targets).
  tabPillMaxPad = 0;
}

void LibraryListActivity::onEnter() {
  // One lock across the base lifecycle AND the data phase: the base onEnter
  // schedules a paint, and the render task must not read the index or the
  // filter before they are in place. The rebuild also needs the lock: the
  // render task's SD-loaded fonts read glyph data at draw time, and the walk
  // needs the card to itself.
  RenderLock lock(*this);
  UiTabListActivity::onEnter();
  app.on(ACTION_SEARCH, &LibraryListActivity::searchActionTrampoline, this);
  app.on(ACTION_REBUILD, &LibraryListActivity::rebuildActionTrampoline, this);
  app.on(ACTION_BACK, &LibraryListActivity::backActionTrampoline, this);

  // Recent is backed by the resident store. Prune before opening the index so
  // its persistence write never overlaps the long-lived index reader.
  if (RECENT_BOOKS.pruneMissing()) RECENT_BOOKS.saveToFile();

  // Rebuild when the index is missing, invalid, or was built with the other
  // metadata mode. Otherwise entering the screen stays instant.
  const bool readMetadata = SETTINGS.libraryUseMetadata != 0;
  bool rebuildNeeded = library::isLibraryIndexDirty();
  bool metaMismatch = false;
  if (!rebuildNeeded) {
    library::LibraryIndexFile probe;
    if (!probe.open(library::libraryIndexPath())) {
      rebuildNeeded = true;
    } else if (probe.header().metadataEnabled != readMetadata) {
      rebuildNeeded = true;
      metaMismatch = true;
    }
    (void)metaMismatch;
  }
  if (rebuildNeeded) {
    GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
    rebuildIndex();
    rebuildGenreCache();
  } else {
    (void)loadGenreCache();
    library::LibraryIndexFile probe;
    if (probe.open(library::libraryIndexPath()) && !probe.ranksDegraded()) {
      const uint16_t n = probe.bookCount();
      std::vector<std::pair<uint64_t, std::string>> liveBooks;
      liveBooks.reserve(n);
      for (uint16_t i = 0; i < n; ++i) {
        library::ClixRecord r{};
        uint64_t ph = 0;
        if (!probe.readRecord(i, r) || !probe.readPathHash(r, ph)) continue;
        std::string p;
        if (!probe.readPath(r, p)) continue;
        liveBooks.emplace_back(ph, std::move(p));
      }
      // Binary-search cached genres (O(N log N)); prune deleted books and cap synchronous EPUB parses per open.
      bool dirty = false;
      size_t parsedCount = 0u;
      constexpr size_t kMaxSyncGenreParses = 8u;
      std::vector<GenreRecord> nextCache;
      nextCache.reserve(liveBooks.size());
      for (const auto& lb : liveBooks) {
        auto it = std::lower_bound(genreCache.begin(), genreCache.end(), lb.first,
                                   [](const GenreRecord& a, uint64_t h) { return a.pathHash < h; });
        if (it != genreCache.end() && it->pathHash == lb.first) {
          nextCache.push_back(*it);
        } else if (parsedCount < kMaxSyncGenreParses) {
          ++parsedCount;
          dirty = true;
          std::string g = UNCATEGORIZED_GENRE;
          if (FsHelpers::hasEpubExtension(lb.second)) {
            std::string subj;
            Epub epub(lb.second, "/.crosspoint");
            if (epub.loadSubject(subj)) g = normalizeGenre(subj);
          }
          GenreRecord gr{};
          gr.pathHash = lb.first;
          const std::string gTrunc = inkcards::utf8Truncate(g, sizeof(gr.genre) - 1u);
          std::memcpy(gr.genre, gTrunc.data(), gTrunc.size());
          gr.genre[gTrunc.size()] = '\0';
          nextCache.push_back(gr);
        }
      }
      if (nextCache.size() != genreCache.size()) dirty = true;
      if (dirty) {
        std::sort(nextCache.begin(), nextCache.end(),
                  [](const GenreRecord& a, const GenreRecord& b) { return a.pathHash < b.pathHash; });
        genreCache = std::move(nextCache);
        if (powerManager.getBatteryPercentage() >= 10u) {
          const uint16_t count = static_cast<uint16_t>(genreCache.size());
          std::vector<uint8_t> payload(8u + static_cast<size_t>(count) * sizeof(GenreRecord));
          memcpy(payload.data(), GENRE_MAGIC, 4);
          payload[4] = static_cast<uint8_t>(count & 0xFFu);
          payload[5] = static_cast<uint8_t>((count >> 8) & 0xFFu);
          payload[6] = static_cast<uint8_t>(GENRE_VERSION & 0xFFu);
          payload[7] = static_cast<uint8_t>((GENRE_VERSION >> 8) & 0xFFu);
          if (count > 0) memcpy(payload.data() + 8u, genreCache.data(), static_cast<size_t>(count) * sizeof(GenreRecord));
          const uint32_t crc = genreCrc32(payload.data(), payload.size());
          const uint8_t crcBytes[4] = {
              static_cast<uint8_t>(crc & 0xFFu),
              static_cast<uint8_t>((crc >> 8) & 0xFFu),
              static_cast<uint8_t>((crc >> 16) & 0xFFu),
              static_cast<uint8_t>((crc >> 24) & 0xFFu),
          };
          HalFile out;
          if (Storage.openFileForWrite("LIB", GENRE_CACHE_TMP, out) && out) {
            const bool ok = out.write(payload.data(), payload.size()) == payload.size() && out.write(crcBytes, 4) == 4;
            safeClose(out);
            bool verified = false;
            if (ok) {
              HalFile vf;
              if (Storage.openFileForRead("LIB", GENRE_CACHE_TMP, vf) && vf &&
                  static_cast<size_t>(vf.fileSize()) == payload.size() + 4u) {
                std::vector<uint8_t> vbuf(payload.size());
                uint8_t vcrc[4] = {};
                if (vf.read(vbuf.data(), vbuf.size()) == static_cast<int>(vbuf.size()) && vf.read(vcrc, 4) == 4) {
                  const uint32_t stored = static_cast<uint32_t>(vcrc[0]) | (static_cast<uint32_t>(vcrc[1]) << 8) |
                                          (static_cast<uint32_t>(vcrc[2]) << 16) | (static_cast<uint32_t>(vcrc[3]) << 24);
                  verified = (genreCrc32(vbuf.data(), vbuf.size()) == stored);
                }
              }
              safeClose(vf);
            }
            if (verified) {
              bool rot = false;
              if (Storage.exists(GENRE_CACHE_PATH)) rot = Storage.replaceFile(GENRE_CACHE_PATH, GENRE_CACHE_BAK);
              if (!Storage.replaceFile(GENRE_CACHE_TMP, GENRE_CACHE_PATH)) {
                if (rot) (void)Storage.replaceFile(GENRE_CACHE_BAK, GENRE_CACHE_PATH);
                Storage.remove(GENRE_CACHE_TMP);
              }
            } else {
              Storage.remove(GENRE_CACHE_TMP);
            }
          } else {
            safeClose(out);
          }
        }
      }
    }
  }
  if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot open library index");
  degraded = index.isOpen() && index.ranksDegraded();
  if (index.isOpen() && index.dedupDegraded()) {
    LOG_ERR("LIB", "index was built without duplicate detection");
  }
  loadSortPreference();
  if (!degraded && activeTabIndex >= 0 && activeTabIndex < TAB_SLOTS) {
    sortOrder = orderForTab(activeTabIndex, descendingTabs);
  }
  if (index.isOpen() && !degraded) rebuildGenreOrder();
  loadBookLedger();
  resolvePinned();
  rebuildShelfLists();
  {
    auto& nav = activeNav();
    nav.selected = (listCount() > 0) ? 1 : 0;
    nav.top = 0;
  }

  // Entered while Confirm was still held (typical when launched from the home
  // menu): ignore its release, or we would open whatever sits at row 0.
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  requestUpdate(true);
}

void LibraryListActivity::onExit() {
  index.close();
  Activity::onExit();
}

bool LibraryListActivity::rebuildIndex() {
  library::BuildStats stats;
  const bool ok = library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0);
  if (!ok) {
    LOG_ERR("LIB", "index build failed");
    return false;
  }
  LOG_INF("LIB", "reconciled: %u unchanged, %u added, %u renamed, %u removed, %u enriched (%u dup, %u unreadable)",
          static_cast<unsigned>(stats.unchanged), static_cast<unsigned>(stats.added),
          static_cast<unsigned>(stats.renamed), static_cast<unsigned>(stats.removed),
          static_cast<unsigned>(stats.enriched), static_cast<unsigned>(stats.duplicatesDropped),
          static_cast<unsigned>(stats.unreadableSkipped));
  if (stats.dedupDegraded) LOG_ERR("LIB", "rebuild completed without duplicate detection");
  return true;
}

void LibraryListActivity::swallowHeldReleases() {
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  lockNextBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
}

int LibraryListActivity::selectedEntry() const {
  const int entry = ringPos() - 1;
  return entry < 0 ? 0 : entry;
}

// The pinned overlay applies only to the shelf that reads as "what am I up
// to": the unfiltered Recent sort, newest first. A search result is a flat
// list the reader narrowed down on purpose, and the ascending toggle asks for
// oldest-first, which pinned fresh reads would contradict.
int LibraryListActivity::pinnedCount() const {
  if (isReadTab()) return 0;
  if (openedOnly()) return pinnedTotal;
  if (activeTabIndex != RECENT_TAB || !query.empty() || !isDescendingTab(RECENT_TAB, descendingTabs)) return 0;
  return pinnedTotal;
}

// On X4C the unfiltered Recent tab lists opened (unfinished) books only, even if
// an older settings.bin on SD still holds 0. Search still covers the whole index.
bool LibraryListActivity::openedOnly() const {
  return activeTabIndex == RECENT_TAB && query.empty();
}

// Store book behind a visible pin; ascending reads the filtered pins backwards.
const RecentBook* LibraryListActivity::storeBook(const int entry) const {
  if (entry < 0 || entry >= pinnedTotal) return nullptr;
  const auto& books = RECENT_BOOKS.getBooks();
  const size_t pinIndex = static_cast<size_t>(isDescending(sortOrder) ? entry : pinnedTotal - 1 - entry);
  const size_t storeIndex = pinnedStoreIndices[pinIndex];
  return storeIndex < books.size() ? &books[storeIndex] : nullptr;
}

void LibraryListActivity::resolvePinned() {
  const auto& books = RECENT_BOOKS.getBooks();
  pinnedTotal = 0;
  const size_t count = std::min<size_t>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS);
  for (size_t i = 0; i < count; i++) {
    if (!library::isLibraryBookFile(books[i].path)) continue;
    const uint32_t bh = inkcards::BookLedger::computeBookHash(books[i].path, books[i].title);
    if (bookLedger.isFinished(bh)) continue;
    pinnedStoreIndices[pinnedTotal] = static_cast<uint8_t>(i);
    pinnedAscRows[pinnedTotal++] = 0xFFFF;
  }
  if (pinnedTotal > 0 && index.isOpen()) {
    library::BookIdentity identities[RecentBooksStore::MAX_RECENT_BOOKS];
    for (int i = 0; i < pinnedTotal; i++) {
      const std::string& path = books[pinnedStoreIndices[i]].path;
      identities[i].pathHash = library::clixPathHash(path.data(), path.size());
      // Size is only a lookup prefilter; 0 (stat failed, e.g. the index handle
      // is the card's one open reader) falls back to hash-only matching.
      identities[i].fileSize = 0;
      HalFile file;
      if (Storage.openFileForRead("LIB", path.c_str(), file)) {
        identities[i].fileSize = static_cast<uint32_t>(file.fileSize());
      }
    }
    if (!index.recentRowsFor(identities, pinnedTotal, pinnedAscRows)) {
      // Without the match the overlay would duplicate every pinned book that is
      // also in the index; better to drop the pins than to show doubles.
      LOG_ERR("LIB", "recent-book lookup failed; overlay disabled");
      pinnedTotal = 0;
    }
  }
  refreshOverlap();
}

void LibraryListActivity::refreshOverlap() {
  overlapCount = 0;
  const int total = static_cast<int>(index.bookCount());
  for (int i = 0; i < pinnedTotal; i++) {
    if (pinnedAscRows[i] == 0xFFFF || pinnedAscRows[i] >= total) continue;
    const uint16_t row =
        isDescending(sortOrder) ? static_cast<uint16_t>(total - 1 - pinnedAscRows[i]) : pinnedAscRows[i];
    overlapRows[overlapCount++] = row;
  }
  std::sort(overlapRows, overlapRows + overlapCount);
}

void LibraryListActivity::openSelectedBook() {
  const int bookEntry = visibleToBookEntry(selectedEntry());
  std::string path;
  if (isReadTab()) {
    if (!index.isOpen() || bookEntry < 0 || static_cast<size_t>(bookEntry) >= readEntries.size()) return;
    library::ClixRecord record{};
    if (!index.readRecord(readEntries[static_cast<size_t>(bookEntry)].ordinal, record) ||
        !index.readPath(record, path)) {
      return;
    }
    openBookByPath(path);
    return;
  }
  if (bookEntry < pinnedCount()) {
    const RecentBook* book = storeBook(bookEntry);
    if (!book) return;
    path = book->path;
  } else {
    if (!index.isOpen()) return;
    const uint16_t ordinal = ordinalForEntry(bookEntry);
    if (ordinal == 0xFFFF) return;

    library::ClixRecord record{};
    if (!index.readRecord(ordinal, record) || !index.readPath(record, path)) {
      LOG_ERR("LIB", "cannot resolve path for row %d", bookEntry);
      return;
    }
  }
  openBookByPath(path);
}

// Shared by row activation and the options menu: the reader screen this opens
// has its own surfaces; a lingering tap flash would gray an unrelated element
// there. The index handle is released first — on hardware only one reader can
// hold a file open at a time, and the reader is about to open files of its own.
void LibraryListActivity::openBookByPath(const std::string& path) {
  app.clearTapFlash();
  index.close();
  onSelectBook(path);
}

void LibraryListActivity::activateIndex(const int rowIdx) {
  if (groupsCollapsed) {
    enterGroup(rowIdx);
  } else {
    openSelectedBook();
  }
}

// Row long-press prompts delete wherever grouping does not own the gesture:
// an active search is already a flat list the reader narrowed down on purpose
// ("find it, hold it, delete it"). Unfiltered Title/Author lists keep
// collapse-to-groups. The Recent shelf always opens the row options menu.
bool LibraryListActivity::deleteEligible() const {
  return !groupsCollapsed && !isReadTab() && (!query.empty() || !groupable());
}

void LibraryListActivity::onRowLongPress(const int index) {
  if (isReadTab()) {
    showShelfRowOptions(index);
  } else if (isRecentSort(sortOrder)) {
    showRecentBookOptions(index);
  } else if (!groupsCollapsed) {
    showShelfRowOptions(index);
  } else {
    activateIndex(index);
  }
}

void LibraryListActivity::showShelfRowOptions(const int entry) {
  if (entry < 0 || entry >= listCount() || !index.isOpen()) return;
  const int bookEntry = visibleToBookEntry(entry);
  const uint16_t ordinal = ordinalForEntry(bookEntry);
  if (ordinal == 0xFFFF) return;
  library::ClixRecord record{};
  std::string path;
  std::string title;
  std::string author;
  if (!index.readRecord(ordinal, record) || !index.readPath(record, path) || !rowTextFor(bookEntry, title, author)) {
    return;
  }
  const bool inRead = isReadTab();
  // Inside a drilled-in section, Back already returns to Sections, so offer Delete directly.
  const bool canCollapse = !inRead && !groupsCollapsed && activeGroupIndex < 0 && groupable();
  auto promptRateBook = [this, path, title]() {
    const uint32_t bh = inkcards::BookLedger::computeBookHash(path, title);
    const uint8_t cur = bookLedger.rating(bh);
    static const char* RATE_OPTS[6] = {"5 Stars (*****)", "4 Stars (****)", "3 Stars (***)",
                                       "2 Stars (**)",    "1 Star (*)",     "Clear / Skip"};
    const int initSel = (cur >= 1u && cur <= 5u) ? static_cast<int>(5u - cur) : 0;
    optionPopup.show("RATE BOOK", title.c_str(), RATE_OPTS, 6, initSel, [this, bh, title](const int rChoice) {
      swallowHeldReleases();
      if (rChoice < 0 || rChoice > 5) return;
      const uint8_t stars = (rChoice == 5) ? 0u : static_cast<uint8_t>(5 - rChoice);
      if (bookLedger.setRating(bh, title.c_str(), stars, libTodayEpochDay())) {
        saveBookLedgerAndStats(false, bh);
        requestUpdate();
      }
    });
    requestUpdate();
  };
  const char* READ_OPTS[] = {tr(STR_OPEN), "Rate Book (1-5*)", "Move to Library", tr(STR_LIBRARY_REBUILD)};
  const char* LIB_OPTS_GRP[] = {tr(STR_OPEN), "Mark as Read", "Rate Book (1-5*)", "Collapse Groups",
                                tr(STR_LIBRARY_REBUILD)};
  const char* LIB_OPTS_DEL[] = {tr(STR_OPEN), "Mark as Read", "Rate Book (1-5*)", tr(STR_DELETE),
                                tr(STR_LIBRARY_REBUILD)};
  app.clearTapFlash();
  const char* const* opts = inRead ? READ_OPTS : (canCollapse ? LIB_OPTS_GRP : LIB_OPTS_DEL);
  const int optCount = inRead ? 4 : 5;
  optionPopup.show(inRead ? "READ" : tr(STR_LIBRARY), title.c_str(), opts, optCount, 0,
                   [this, entry, path, title, inRead, canCollapse, promptRateBook](const int choice) {
                     swallowHeldReleases();
                     if (choice == 0) {
                       openBookByPath(path);
                     } else if (inRead && choice == 1) {
                       promptRateBook();
                     } else if (inRead && choice == 2) {
                       toggleBookFinished(path, title, false);
                     } else if (inRead && choice == 3) {
                       promptRebuildIndex();
                     } else if (!inRead && choice == 1) {
                       toggleBookFinished(path, title, true);
                     } else if (!inRead && choice == 2) {
                       promptRateBook();
                     } else if (!inRead && choice == 3) {
                       if (canCollapse)
                         collapseGroups(entry);
                       else
                         promptDeleteBookByPath(path, title);
                     } else if (!inRead && choice == 4) {
                       promptRebuildIndex();
                     }
                   });
  requestUpdate();
}

// Recent-shelf long-press menu (button hold and touch long-press). The first
// rows may come from RecentBooksStore; the rest are index rows sorted by
// modification time. Only store rows can be removed from recents.
void LibraryListActivity::showRecentBookOptions(const int entry) {
  if (entry < 0 || entry >= listCount()) return;

  std::string path;
  std::string title;
  const bool isStoreRow = entry < pinnedCount();
  if (isStoreRow) {
    const RecentBook* book = storeBook(entry);
    if (!book) return;
    path = book->path;
    title = book->title;
  } else {
    if (!index.isOpen()) return;
    const uint16_t ordinal = ordinalForEntry(entry);
    library::ClixRecord record{};
    std::string author;
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record) || !index.readPath(record, path) ||
        !rowTextFor(entry, title, author)) {
      LOG_ERR("LIB", "cannot resolve Recent row %d", entry);
      return;
    }
  }

  auto promptRateRecent = [this, path, title]() {
    const uint32_t bh = inkcards::BookLedger::computeBookHash(path, title);
    const uint8_t cur = bookLedger.rating(bh);
    static const char* const RATE_OPTS[6] = {"5 Stars (*****)", "4 Stars (****)", "3 Stars (***)",
                                             "2 Stars (**)",    "1 Star (*)",     "Clear / Skip"};
    const int initSel = (cur >= 1u && cur <= 5u) ? static_cast<int>(5u - cur) : 0;
    optionPopup.show("RATE BOOK", title.c_str(), RATE_OPTS, 6, initSel, [this, bh, title](const int rChoice) {
      swallowHeldReleases();
      if (rChoice < 0 || rChoice > 5) return;
      const uint8_t stars = (rChoice == 5) ? 0u : static_cast<uint8_t>(5 - rChoice);
      if (bookLedger.setRating(bh, title.c_str(), stars, libTodayEpochDay())) {
        saveBookLedgerAndStats(false, bh);
        requestUpdate();
      }
    });
    requestUpdate();
  };
  const char* STORE_OPTIONS[] = {tr(STR_OPEN), "Mark as Read", "Rate Book (1-5*)", tr(STR_REMOVE_FROM_RECENTS),
                                 tr(STR_DELETE), tr(STR_LIBRARY_REBUILD)};
  const char* INDEX_OPTIONS[] = {tr(STR_OPEN), "Mark as Read", "Rate Book (1-5*)", tr(STR_DELETE),
                                 tr(STR_LIBRARY_REBUILD)};
  app.clearTapFlash();
  optionPopup.show(tr(STR_LIBRARY), title.c_str(), isStoreRow ? STORE_OPTIONS : INDEX_OPTIONS, isStoreRow ? 6 : 5, 0,
                   [this, path, title, isStoreRow, promptRateRecent](const int choice) {
                     swallowHeldReleases();
                     switch (choice) {
                       case 0:
                         openBookByPath(path);
                         break;
                       case 1:
                         toggleBookFinished(path, title, true);
                         break;
                       case 2:
                         promptRateRecent();
                         break;
                       case 3:
                         if (isStoreRow) {
                           promptRemoveRecentBook(path, title);
                         } else {
                           promptDeleteBookByPath(path, title);
                         }
                         break;
                       case 4:
                         if (isStoreRow)
                           promptDeleteBookByPath(path, title);
                         else
                           promptRebuildIndex();
                         break;
                       case 5:
                         if (isStoreRow) promptRebuildIndex();
                         break;
                       default:
                         break;
                     }
                   });
  requestUpdate();
}

#if FREEINK_CAP_TOUCH
void LibraryListActivity::swipeDelete(const int entry) {
  activeNav().selected = entry + 1;
  const int bookEntry = visibleToBookEntry(entry);
  if (isRecentSort(sortOrder) && bookEntry < pinnedCount()) {
    const RecentBook* book = storeBook(bookEntry);
    if (book) promptDeleteBookByPath(book->path, book->title);
  } else {
    promptDeleteBook(bookEntry);
  }
}
#endif

// Manual index refresh, same card discipline as the onEnter rebuild: the walk
// wants the card to itself, and the render task must not read the index (or
// the filter) around it.
void LibraryListActivity::promptRebuildIndex() {
  RenderLock lock(*this);
  GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
  index.close();
  rebuildIndex();
  rebuildGenreCache();
  if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot open library index");
  resetAfterRebuild();
  requestUpdate(true);
}

void LibraryListActivity::resetAfterRebuild() {
  const bool wasInSection = (activeGroupIndex >= 0 && !activeGroupLabel.empty());
  const std::string prevLabel = activeGroupLabel;
  const int prevGroupIdx = activeGroupIndex;
  // Sort positions, group starts, and pinned rows all point into the old order.
  rebuildGenreOrder();
  resolvePinned();
  rebuildShelfLists();
  auto& nav = activeNav();
  if (wasInSection && groupsCollapsed && groupCount > 0u) {
    for (int g = 0; g < static_cast<int>(groupCount); ++g) {
      if (groupHeadingFor(g) == prevLabel) {
        activeGroupIndex = g;
        activeGroupLabel = prevLabel;
        groupsCollapsed = false;
        break;
      }
    }
    if (groupsCollapsed) {
      nav.selected = std::min(std::max(1, prevGroupIdx + 1), static_cast<int>(groupCount));
      nav.top = 0;
      nav.followOnBuild = true;
      return;
    }
  }
  const int count = listCount();
  if (count == 0) {
    nav.selected = 0;
    nav.top = 0;
  } else if (nav.selected > count) {
    nav.selected = count;
  }
  nav.followOnBuild = true;
}

void LibraryListActivity::promptRemoveRecentBook(const std::string& path, const std::string& title) {
  const bool reopenIndex = index.isOpen();
  index.close();
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_REMOVE_FROM_RECENTS), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: recent removal confirmation");
    if (reopenIndex && !index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  startActivityForResult(std::move(confirmation), [this, path, reopenIndex](const ActivityResult& result) {
    swallowHeldReleases();
    if (reopenIndex && !index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    if (!result.isCancelled && RECENT_BOOKS.removeByPath(path)) {
      resolvePinned();
      closeRouting();
      auto& nav = activeNav();
      const int count = listCount();
      if (count == 0) {
        nav.selected = 0;
      } else if (nav.selected > count) {
        nav.selected = count;
      }
      nav.followOnBuild = true;
    }
  });
}

void LibraryListActivity::promptDeleteBook(const int entry) {
  if (!index.isOpen() || entry < 0 || entry >= bookRowCount()) return;
  const uint16_t row = static_cast<uint16_t>(rowFor(entry));
  const uint16_t ordinal = isGenreTab() && row < genreOrder.size()
                               ? genreOrder[row]
                               : index.ordinalForRow(sortOrder, row);
  if (ordinal == 0xFFFF) return;

  std::string path;
  library::ClixRecord record{};
  if (!index.readRecord(ordinal, record) || !index.readPath(record, path)) {
    LOG_ERR("LIB", "cannot resolve path for row %d", entry);
    return;
  }
  std::string title;
  std::string author;
  rowTextFor(entry, title, author);
  promptDeleteBookByPath(path, title);
}

void LibraryListActivity::promptDeleteBookByPath(const std::string& path, const std::string& title) {
  // The dialog and the delete both want the card; reopen when we resume.
  index.close();
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_ITEM_CONFIRM), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: delete confirmation");
    if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  startActivityForResult(std::move(confirmation), [this, path](const ActivityResult& result) {
    swallowHeldReleases();
    {
      // Same lock rationale as onEnter: the walk wants the card to itself, and
      // the render task must not read the index (or the filter) around the
      // rebuild.
      RenderLock lock(*this);
      if (!result.isCancelled) {
        LOG_DBG("LIB", "deleting %s", path.c_str());
        if (!removeBookFile(path)) LOG_ERR("LIB", "cannot delete %s", path.c_str());
        RECENT_BOOKS.removeByPath(path);  // saves on removal
        GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
        rebuildIndex();
      }
      if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
      if (!result.isCancelled) {
        resetAfterRebuild();
      }
    }
    if (!result.isCancelled) {
      closeRouting();
      requestUpdate(true);
    }
  });
}

void LibraryListActivity::openSearch() {
  app.clearTapFlash();
  // No key filtering here on purpose. Greying out the letters that lead nowhere
  // was built, tested on device and removed: a letter you can see but cannot
  // reach reads as a broken keyboard, and the eye keeps returning to it.
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_LIBRARY_SEARCH), query, 48,
                                                           InputType::Text);
  if (!keyboard) {
    LOG_ERR("LIB", "OOM: search keyboard");
    return;
  }
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    swallowHeldReleases();
    if (result.isCancelled) return;
    query = std::get<KeyboardResult>(result.data).text;
    applyFilter();
    auto& nav = activeNav();
    if (!query.empty() && filteredCount == 0 && !degraded) {
      // Up from the tab bar reopens Search even with no results.
      nav.selected = 0;
    } else {
      // A non-empty result belongs to the list: land on
      // its first surviving row, not on the strip.
      nav.selected = 1;
    }
    nav.top = 0;
    requestUpdate();
  });
}

void LibraryListActivity::stepTab(const int direction) {
  const int next = (activeTab() + (direction > 0 ? 1 : TAB_SLOTS - 1)) % TAB_SLOTS;
  selectTab(next, false);
}

void LibraryListActivity::onTabAction(const int index) {
  app.clearTapFlash();
  selectTab(index, true);
}

void LibraryListActivity::selectTab(const int index, const bool toggleIfActive, const bool focusList) {
#if FREEINK_CAP_TOUCH
  closeSwipeDelete();
#endif
  if (index < 0 || index >= TAB_SLOTS) return;
  if (toggleIfActive && index == activeTab() && index != READ_TAB) descendingTabs ^= static_cast<uint8_t>(1u << index);
  activeTabIndex = index;
  sortOrder = orderForTab(index, descendingTabs);
  if (index == GENRE_TAB) rebuildGenreOrder();
  saveSortPreference();
  // The filter and the overlap rows hold positions in the old order, so they
  // must be rebuilt.
  refreshOverlap();
  rebuildShelfLists();
  auto& nav = activeNav();
  nav.selected = (focusList && listCount() > 0) ? 1 : 0;
  nav.top = 0;
  requestUpdate();
}

void LibraryListActivity::showLibraryViewOptions() {
  static const char* const VIEW_OPTS[7] = {
      "Recent (Opened)", "Title (A-Z)", "Author", "Genre", "Read", "Reverse Sort", "3D Bookshelf",
  };
  app.clearTapFlash();
  optionPopup.show("LIBRARY VIEW", headerSectionName(activeTabIndex), VIEW_OPTS, 7, activeTabIndex,
                   [this](const int choice) {
                     swallowHeldReleases();
                     switch (choice) {
                       case 0:
                         selectTab(RECENT_TAB, false, true);
                         break;
                       case 1:
                         selectTab(TITLE_TAB, false, true);
                         break;
                       case 2:
                         selectTab(AUTHOR_TAB, false, true);
                         break;
                       case 3:
                         selectTab(GENRE_TAB, false, true);
                         break;
                       case 4:
                         selectTab(READ_TAB, false, true);
                         break;
                       case 5:
                         if (!degraded && !isReadTab()) toggleSortDirection();
                         break;
                       case 6:
                         activityManager.goToReadShelf();
                         break;
                       default:
                         break;
                     }
                   });
  requestUpdate();
}

void LibraryListActivity::toggleSortDirection() { selectTab(activeTab(), true); }

int LibraryListActivity::tabCount() const { return TAB_SLOTS; }

int LibraryListActivity::activeTab() const { return activeTabIndex; }

const char* LibraryListActivity::tabLabel(const int index) const { return tabLabelFor(index); }

fui::TabIndicator LibraryListActivity::tabIndicator(const int index) const {
  (void)index;
  // Sort triangle is drawn beside the active icon inside drawLibraryTabIcons()
  // so icon + indicator stay centered together as one balanced unit.
  return fui::TabIndicator::None;
}

int LibraryListActivity::bookRowCount() const {
  if (isReadTab()) {
    return (!query.empty() && filtered) ? static_cast<int>(filteredCount) : static_cast<int>(readEntries.size());
  }
  if (openedOnly()) return pinnedTotal;
  if (!query.empty() || !readEntries.empty()) {
    return static_cast<int>(filteredCount) + (query.empty() ? pinnedCount() : 0);
  }
  // Pinned books already in the index are skipped below the pins, not doubled;
  // pinned books the index missed still show, so the difference stays split.
  const int pinned = pinnedCount();
  return static_cast<int>(index.bookCount()) + (pinned > 0 ? pinned - overlapCount : 0);
}

int LibraryListActivity::listCount() const {
  if (groupsCollapsed) return static_cast<int>(groupCount);
  if (activeGroupIndex >= 0 && activeGroupIndex < static_cast<int>(groupCount)) {
    return groupBookCount(activeGroupIndex);
  }
  return bookRowCount();
}

// Entry position on screen to row position in the sort order. Identity while
// unfiltered and unpinned, so the shelf costs nothing when nothing is typed.
// With pins active, entries below pinnedCount() belong to the store and must
// not reach this; the rest walk past the pinned books' own sort rows.
int LibraryListActivity::rowFor(const int entry) const {
  if (isReadTab()) return entry;
  if (openedOnly()) return entry;
  if (!query.empty() || !readEntries.empty()) {
    const int idx = query.empty() ? (entry - pinnedCount()) : entry;
    if (idx < 0 || idx >= static_cast<int>(filteredCount) || !filtered) return 0;
    return filtered[idx];
  }
  const int pinned = pinnedCount();
  if (pinned == 0) return entry;
  int row = entry - pinned;
  for (int i = 0; i < overlapCount; i++) {
    if (overlapRows[i] <= row) row++;
  }
  return row;
}

bool LibraryListActivity::groupable() const {
  return !degraded && !isReadTab() && (isGenreTab() || !isRecentSort(sortOrder)) && bookRowCount() > 0;
}

uint32_t LibraryListActivity::titleInitialFor(const int entry) {
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) return 0;
  return library::foldedGroupInitial(std::string_view(record.fold, record.foldLen));
}

bool LibraryListActivity::buildGroupStarts() {
  const int count = bookRowCount();
  if (count <= 0) return false;
  if (groupCapacity < count) {
    auto starts = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(count));
    if (!starts) {
      LOG_ERR("LIB", "cannot allocate %u-byte group map", static_cast<unsigned>(count * sizeof(uint16_t)));
      return false;
    }
    groupStarts = std::move(starts);
    groupCapacity = static_cast<uint16_t>(count);
  }

  groupCount = 0;
  uint32_t previousInitial = 0;
  std::string previousAuthor;
  std::string previousGenre;
  std::string title;
  std::string author;
  previousAuthor.reserve(128);
  previousGenre.reserve(32);
  title.reserve(128);
  author.reserve(128);
  for (int entry = 0; entry < count; entry++) {
    bool startsGroup = entry == 0;
    if (isGenreTab()) {
      const std::string g = genreForEntry(entry);
      startsGroup = startsGroup || g != previousGenre;
      previousGenre = g;
    } else if (isAuthorSort(sortOrder)) {
      rowTextFor(entry, title, author);
      startsGroup = startsGroup || author != previousAuthor;
      previousAuthor = author;
    } else {
      const uint32_t initial = titleInitialFor(entry);
      startsGroup = startsGroup || initial != previousInitial;
      previousInitial = initial;
    }
    if (startsGroup) groupStarts[groupCount++] = static_cast<uint16_t>(entry);
  }
  LOG_DBG("LIB", "group map: %u groups, %u bytes", static_cast<unsigned>(groupCount),
          static_cast<unsigned>(groupCapacity * sizeof(uint16_t)));
  return groupCount > 0;
}

int LibraryListActivity::groupForBook(const int bookEntry) const {
  int group = 0;
  while (group + 1 < groupCount && groupStarts[group + 1] <= bookEntry) group++;
  return group;
}

int LibraryListActivity::groupStart(const int groupEntry) const {
  if (groupEntry < 0 || groupEntry >= static_cast<int>(groupCount) || !groupStarts) return 0;
  return static_cast<int>(groupStarts[static_cast<size_t>(groupEntry)]);
}

int LibraryListActivity::groupEnd(const int groupEntry) const {
  const int total = bookRowCount();
  if (groupEntry < 0 || groupEntry >= static_cast<int>(groupCount) || !groupStarts) return total;
  if (groupEntry + 1 < static_cast<int>(groupCount)) {
    return static_cast<int>(groupStarts[static_cast<size_t>(groupEntry + 1)]);
  }
  return total;
}

int LibraryListActivity::groupBookCount(const int groupEntry) const {
  return std::max(0, groupEnd(groupEntry) - groupStart(groupEntry));
}

int LibraryListActivity::visibleToBookEntry(const int entry) const {
  if (activeGroupIndex >= 0 && activeGroupIndex < static_cast<int>(groupCount)) {
    return groupStart(activeGroupIndex) + entry;
  }
  return entry;
}

std::string LibraryListActivity::groupHeadingFor(const int groupEntry) {
  const int bookEntry = groupStart(groupEntry);
  std::string out;
  if (isGenreTab()) {
    out = genreForEntry(bookEntry);
  } else if (isAuthorSort(sortOrder)) {
    std::string title;
    std::string author;
    rowTextFor(bookEntry, title, author);
    formatAuthorHeading(author, out);
  } else {
    formatInitialHeading(titleInitialFor(bookEntry), out);
  }
  return out;
}

void LibraryListActivity::autoCondenseSections() {
  activeGroupIndex = -1;
  activeGroupLabel.clear();
  if (query.empty() && groupable() && buildGroupStarts()) {
    groupsCollapsed = true;
  } else {
    groupsCollapsed = false;
    groupCount = 0;
  }
}

void LibraryListActivity::enterGroup(const int groupEntry) {
  if (groupEntry < 0 || groupEntry >= static_cast<int>(groupCount)) return;
  activeGroupIndex = groupEntry;
  activeGroupLabel = groupHeadingFor(groupEntry);
  groupsCollapsed = false;
  auto& nav = activeNav();
  nav.selected = (listCount() > 0) ? 1 : 0;
  nav.top = 0;
  nav.followOnBuild = true;
  requestUpdate();
}

void LibraryListActivity::exitGroupToSections() {
  if (activeGroupIndex < 0) return;
  const int targetRow = activeGroupIndex + 1;
  activeGroupIndex = -1;
  activeGroupLabel.clear();
  groupsCollapsed = (groupCount > 0u);
  auto& nav = activeNav();
  nav.selected = (groupCount > 0u) ? std::min(targetRow, static_cast<int>(groupCount)) : 0;
  nav.top = 0;
  nav.followOnBuild = true;
  requestUpdate();
}

void LibraryListActivity::stepGroup(const int direction) {
  if (activeGroupIndex < 0 || groupCount <= 1u) return;
  const int gc = static_cast<int>(groupCount);
  const int next = (activeGroupIndex + (direction > 0 ? 1 : gc - 1)) % gc;
  enterGroup(next);
}

bool LibraryListActivity::collapseGroups(const int bookEntry) {
  if (!groupable() || !buildGroupStarts()) return false;
  expandedNav = activeNav();
  activeGroupIndex = -1;
  activeGroupLabel.clear();
  groupsCollapsed = true;
  auto& nav = activeNav();
  nav.reset(groupForBook(bookEntry) + 1);
  requestUpdate();
  return true;
}

void LibraryListActivity::expandGroup(const int groupEntry) {
  enterGroup(groupEntry);
}

void LibraryListActivity::restoreExpandedList() {
  if (!groupsCollapsed) return;
  activeGroupIndex = -1;
  activeGroupLabel.clear();
  groupsCollapsed = false;
  activeNav() = expandedNav;
  requestUpdate();
}

// One pass over the sort order, keeping what matches. No index, no cache: at the
// 4096-book format cap this is 4096 comparisons of at most 96 bytes. The result
// array is allocated once with the exact upper bound and fails back to an
// explicit message rather than letting vector growth abort the firmware.
void LibraryListActivity::applyFilter() {
  groupsCollapsed = false;
  activeGroupIndex = -1;
  activeGroupLabel.clear();
  groupCount = 0;
  filtered.reset();
  filteredCount = 0;
  filterFailed = false;
  // The header shows the active query in place of the screen title, so the
  // reader can see what narrowed the list without reopening the keyboard.
  headerSearchTitle = query.empty() ? std::string() : "“" + query + "”";
  if (isReadTab()) {
    if (query.empty() || readEntries.empty()) return;
    const std::string needle = library::fold(query);
    auto matches = makeUniqueNoThrow<uint16_t[]>(readEntries.size());
    if (!matches) {
      filterFailed = true;
      return;
    }
    uint16_t matchCount = 0u;
    std::string author;
    for (size_t i = 0u; i < readEntries.size(); ++i) {
      library::ClixRecord record{};
      if (!index.readRecord(readEntries[i].ordinal, record)) continue;
      if (library::matchesQuery(std::string_view(record.fold, record.foldLen), needle)) {
        matches[matchCount++] = static_cast<uint16_t>(i);
        continue;
      }
      author.clear();
      if (index.readAuthor(record, author) && library::matchesQuery(library::fold(author), needle)) {
        matches[matchCount++] = static_cast<uint16_t>(i);
        continue;
      }
      const std::string g = genreForOrdinal(readEntries[i].ordinal);
      if (library::matchesQuery(library::fold(g), needle)) {
        matches[matchCount++] = static_cast<uint16_t>(i);
      }
    }
    filtered = std::move(matches);
    filteredCount = matchCount;
    return;
  }
  if (openedOnly()) return;

  const bool excludeFinished = !readEntries.empty();
  if (!query.empty() || excludeFinished) {
    const std::string needle = query.empty() ? std::string() : library::fold(query);
    const int total = static_cast<int>(index.bookCount());
    if (total > 0) {
      auto matches = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(total));
      if (!matches) {
        LOG_ERR("LIB", "cannot allocate %u-byte search result buffer", static_cast<unsigned>(total * sizeof(uint16_t)));
        filterFailed = true;
        return;
      }

      const int pinned = query.empty() ? pinnedCount() : 0;
      auto isPinnedOverlap = [&](int row) {
        if (pinned <= 0) return false;
        for (int p = 0; p < overlapCount; ++p) {
          if (overlapRows[p] == row) return true;
        }
        return false;
      };

      uint16_t matchCount = 0;
      std::string author;
      for (int row = 0; row < total; row++) {
        const uint16_t ordinal = isGenreTab() && static_cast<size_t>(row) < genreOrder.size()
                                     ? genreOrder[static_cast<size_t>(row)]
                                     : index.ordinalForRow(sortOrder, static_cast<uint16_t>(row));
        if (ordinal == 0xFFFF) continue;
        // Auto-exclude finished books from main Library views (Title, Author, Genre, Recent).
        if (ordinal < finishedFlags.size() && finishedFlags[ordinal] != 0u) continue;
        if (query.empty()) {
          if (isPinnedOverlap(row)) continue;
          matches[matchCount++] = static_cast<uint16_t>(row);
          continue;
        }
        library::ClixRecord record{};
        if (!index.readRecord(ordinal, record)) continue;
        if (library::matchesQuery(std::string_view(record.fold, record.foldLen), needle)) {
          matches[matchCount++] = static_cast<uint16_t>(row);
          continue;
        }
        author.clear();
        if (index.readAuthor(record, author) && library::matchesQuery(library::fold(author), needle)) {
          matches[matchCount++] = static_cast<uint16_t>(row);
          continue;
        }
        const std::string g = genreForOrdinal(ordinal);
        if (library::matchesQuery(library::fold(g), needle)) {
          matches[matchCount++] = static_cast<uint16_t>(row);
        }
      }
      filtered = std::move(matches);
      filteredCount = matchCount;
    }
  }
  autoCondenseSections();
}

// Staged back-out shared by Back and the header back arrow:
// clear active search, return to section index from inside a section, otherwise
// exit straight to Home (never ping-ponging to the 3D Shelf sub-view).
void LibraryListActivity::handleBackAction() {
  auto& nav = activeNav();
  if (!query.empty()) {
    query.clear();
    applyFilter();
    nav.selected = (listCount() > 0) ? 1 : 0;
    nav.top = 0;
    requestUpdate();
  } else if (activeGroupIndex >= 0) {
    exitGroupToSections();
  } else {
    activityManager.goHome(HomeMenuItem::FILE_BROWSER);
  }
}

void LibraryListActivity::searchActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->openSearch();
}

void LibraryListActivity::backActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->handleBackAction();
}

void LibraryListActivity::rebuildActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->promptRebuildIndex();
}

// Title and author for one entry, read straight from the index. Only ever
// called for rows about to be drawn, so at most a screenful of strings exists
// at once.
bool LibraryListActivity::rowTextFor(const int entry, std::string& title, std::string& author, std::string* fileName) {
  title.clear();
  author.clear();
  if (fileName) fileName->clear();
  if (entry < pinnedCount()) {
    const RecentBook* book = storeBook(entry);
    if (!book) return false;
    title = book->title;
    author = book->author;
    if (fileName) *fileName = book->path;
    return true;
  }
  const uint16_t ordinal = ordinalForEntry(entry);
  library::ClixRecord record{};
  if (ordinal != 0xFFFF && index.readRecord(ordinal, record)) {
    // The build already decided both fields — from the book's own metadata when
    // it has any, and with one spelling chosen per author across the library.
    // Re-parsing the name here would throw that away, and only works while the
    // name still looks like "Title - Author".
    if (!index.readAuthor(record, author)) author.clear();
    // The stored title when the book gave one, the filename otherwise.
    if (!index.readTitle(record, title) || title.empty()) index.readName(record, title);
    if (fileName) index.readName(record, *fileName);
  }
  if (title.empty()) title = tr(STR_LIBRARY_UNKNOWN_TITLE);
  return true;
}

bool LibraryListActivity::handleCustomInput() {
  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;

  if (lockNextConfirmRelease && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    lockNextConfirmRelease = false;
    return true;
  }
  if (lockNextBackRelease && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    lockNextBackRelease = false;
    return true;
  }

  return false;
}

bool LibraryListActivity::handleButtons() {
  const int count = listCount();

  // Every hold action fires at the threshold, mid-hold, including the ones
  // that open a dialog (remove-recent, delete). The release that follows is
  // armed as suppressed by wasLongPressed() and consumed globally by
  // ActivityManager::loop() before any activity runs, so it cannot land in
  // the freshly opened confirmation and select its default.
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, LONG_PRESS_MS)) {
    if (tabsFocused()) {
      if (!degraded) toggleSortDirection();
    } else if (count > 0) {
      if (isReadTab()) {
        showShelfRowOptions(selectedEntry());
      } else if (isRecentSort(sortOrder)) {
        showRecentBookOptions(selectedEntry());
      } else if (!groupsCollapsed) {
        showShelfRowOptions(selectedEntry());
      } else {
        activateIndex(selectedEntry());
      }
    }
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    handleBackAction();
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (tabsFocused()) {
      if (!degraded && !isReadTab()) {
        toggleSortDirection();
      } else if (count > 0) {
        moveRingTo(1);
      }
      return true;
    }
    if (count > 0) activateIndex(selectedEntry());
    return true;
  }

  if (!degraded && mappedInput.wasLongPressed(MappedInputManager::Button::Left, 650ul)) {
    if (activeGroupIndex < 0) {
      showLibraryViewOptions();
      return true;
    }
  }

  // Ergonomic buttons-only mapping:
  // - Tab bar focused: Left/Right step tabs directly.
  // - Inside a drilled-in section: Left/Right step Prev/Next section.
  // - Top-level rows: Left cycles Filter view (Hold = Views / Shelf), Right = Search.
  if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    if (tabsFocused()) {
      if (!degraded) stepTab(-1);
    } else if (activeGroupIndex >= 0) {
      stepGroup(-1);
    } else if (!degraded) {
      selectTab((activeTab() + 1) % TAB_SLOTS, false, true);
    } else {
      activityManager.goToReadShelf();
    }
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    if (tabsFocused()) {
      if (!degraded) stepTab(1);
    } else if (activeGroupIndex >= 0) {
      stepGroup(1);
    } else if (!degraded) {
      openSearch();
    }
    return true;
  }

  return false;
}

void LibraryListActivity::navigateButtons() {
  // Bind explicitly to the physical side keys (Up/Down) so front Left/Right
  // stay dedicated to 1-tap Shelf switching and Search without collision.
  const int count = listCount();
  const int ringSize = count + 1;
  if (mappedInput.wasPressed(MappedInputManager::Button::Down) ||
      mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    navigationStartedOnTabs = tabsFocused();
  }
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down}, [this, count, ringSize] {
    if (navigationStartedOnTabs && mappedInput.getHeldTime() >= 450ul) {
      activeNav().selected = 0;
      stepTab(1);
    } else if (count > 0) {
      moveRingTo(ButtonNavigator::nextIndex(ringPos(), ringSize));
    }
  });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up}, [this, count, ringSize] {
    if (navigationStartedOnTabs && mappedInput.getHeldTime() >= 450ul) {
      activeNav().selected = 0;
      stepTab(-1);
    } else if (count > 0) {
      moveRingTo(ButtonNavigator::previousIndex(ringPos(), ringSize));
    }
  });
}

void LibraryListActivity::buildRows(UiScreen& screen) {
  auto& nav = activeNav();
  const int count = listCount();
  const bool readTab = isReadTab();
  const bool genreGrouped = !readTab && isGenreTab();
  const bool authorGrouped = !readTab && !genreGrouped && isAuthorSort(sortOrder);
  const bool grouped = !readTab && (genreGrouped || !isRecentSort(sortOrder));

  fui::ListProps props = makeListProps();
  props.count = static_cast<uint16_t>(count);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 2;
  // Breathing room between rows; the dense theme default packs the two-line
  // rows edge-to-edge.
  props.rowGap = std::max<int16_t>(screen.theme().listRowGap, 6);
  props.headerUnderline = false;
  syncTabListViewport(screen, props);

  // Keep one extra entry in the reusable window for a clipped trailing row.
  const size_t cap = static_cast<size_t>(nav.visibleRows > 0 ? nav.visibleRows : 1) + 1;
  if (winTitles.size() < cap) winTitles.resize(cap);
  if (winAuthors.size() < cap) winAuthors.resize(cap);
  if (!groupsCollapsed && winHeaders.size() < cap) winHeaders.resize(cap);
  winItems.clear();
  if (winItems.capacity() < cap) winItems.reserve(cap);

  int rows = 0;
  int headers = 0;
  uint32_t previousInitial = 0;
  std::string rowFile;
  rowFile.reserve(128);
  // Capture this after syncTabListViewport(), which may clamp nav.top.
  const int windowStart = static_cast<int>(props.topIndex);
  for (int entry = windowStart; entry < count && rows < static_cast<int>(cap); entry++) {
    std::string& title = winTitles[static_cast<size_t>(rows)];
    std::string& author = winAuthors[static_cast<size_t>(rows)];
    fui::ListItem item;
    if (groupsCollapsed) {
      title = groupHeadingFor(entry);
      author = std::to_string(groupBookCount(entry)) + " >";
      item.value = author.c_str();
    } else {
      const int bookEntry = visibleToBookEntry(entry);
      if (!rowTextFor(bookEntry, title, author, &rowFile)) continue;
      if (activeGroupIndex < 0) {
        uint32_t initial = 0;
        bool startsGroup = false;
        std::string rowGenre;
        if (genreGrouped) {
          rowGenre = genreForEntry(bookEntry);
          startsGroup = rows == 0 || rowGenre != lastGenreHeading;
          lastGenreHeading = rowGenre;
        } else if (authorGrouped) {
          startsGroup = rows == 0 || author != winAuthors[static_cast<size_t>(rows - 1)];
        } else if (grouped) {
          initial = titleInitialFor(bookEntry);
          startsGroup = rows == 0 || initial != previousInitial;
          previousInitial = initial;
        }
        if (startsGroup) {
          std::string& heading = winHeaders[static_cast<size_t>(headers++)];
          if (genreGrouped)
            heading = rowGenre;
          else if (authorGrouped)
            formatAuthorHeading(author, heading);
          else
            formatInitialHeading(initial, heading);
          item.sectionHeading = heading.c_str();
        }
      }
      if (readTab) {
        const size_t ri = (!query.empty() && filtered && bookEntry >= 0 && bookEntry < static_cast<int>(filteredCount))
                              ? static_cast<size_t>(filtered[static_cast<size_t>(bookEntry)])
                              : static_cast<size_t>(std::max(0, bookEntry));
        const uint32_t mins = (ri < readEntries.size()) ? readEntries[ri].totalMinutes : 0u;
        const std::string dur = mins > 0u ? inkcards::ReadingStats::formatDuration(mins) : std::string("READ");
        if (!author.empty()) {
          author.append(" · ");
          author.append(dur);
        } else {
          author = dur;
        }
        item.subtitle = author.c_str();
      } else if (genreGrouped) {
        if (!author.empty()) item.subtitle = author.c_str();
      } else if (authorGrouped) {
        const std::string g = genreForEntry(bookEntry);
        if (!g.empty() && g != UNCATEGORIZED_GENRE) {
          author = g;
          item.subtitle = author.c_str();
        }
      } else {
        const std::string g = genreForEntry(bookEntry);
        if (!author.empty() && !g.empty() && g != UNCATEGORIZED_GENRE) {
          author.append(" · ");
          author.append(g);
        } else if (author.empty() && !g.empty()) {
          author = g;
        }
        if (!author.empty()) item.subtitle = author.c_str();
      }
    }

    item.label = title.c_str();
    // Group headings stay bare; every book row gets its file-type icon.
    if (!groupsCollapsed && !rowFile.empty()) item.icon = listIconFor(UITheme::getFileIcon(rowFile), 32);
    item.actionValue = static_cast<int16_t>(entry);
    winItems.push_back(item);
    rows++;
  }

  props.items = winItems.data();
  props.itemsWindowFirst = static_cast<uint16_t>(windowStart);
  props.itemsWindowCount = static_cast<uint16_t>(winItems.size());
#if FREEINK_CAP_TOUCH
  configureSwipeDelete(screen, props);
#endif
  screen.list(props);
#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 2
  const int next = nav.drawnRows;
  const auto body = screen.body();
  LOG_DBG("LIB", "page tab=%d top=%d full=%d loaded=%d body=%d..%d next=%d title=%s", activeTabIndex, windowStart,
          nav.drawnRows, rows, body.y, body.bottom(),
          next < rows ? winItems[static_cast<size_t>(next)].actionValue : -1,
          next < rows ? winItems[static_cast<size_t>(next)].label : "<none>");
  LOG_DBG("LIB", "page first=%d title=%s", rows > 0 ? winItems[0].actionValue : -1,
          rows > 0 ? winItems[0].label : "<none>");
#endif
}

void LibraryListActivity::formatInitialHeading(uint32_t initial, std::string& out) {
  out.clear();
  if (initial == 0) {
    out.push_back('#');
    return;
  }
  if (initial >= 'a' && initial <= 'z') initial -= 'a' - 'A';
  utf8AppendCodepoint(initial, out);
}

void LibraryListActivity::formatAuthorHeading(const std::string& author, std::string& out) const {
  out = author.empty() ? std::string(tr(STR_LIBRARY_UNKNOWN_AUTHOR)) : author;
  if (author.empty()) return;
  const size_t lastSpace = out.find_last_of(' ');
  if (lastSpace != std::string::npos && lastSpace + 1 < out.size()) {
    out = out.substr(lastSpace + 1) + ", " + out.substr(0, lastSpace);
  }
}

void LibraryListActivity::buildHeader(UiScreen&) {
  // Owned by drawChrome() so BOOKS // <TAB> (N) matches ReadShelf's exact 44px bar.
}

void LibraryListActivity::drawChrome() {
  const x4c::Palette p = x4c::makePalette(0u);  // White canvas; UiListActivity inverts once for Night Ink.
  const uint16_t battPct = powerManager.getBatteryPercentage();
  const bool showPct = SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS;
  char pctBuf[8] = {};
  if (showPct) snprintf(pctBuf, sizeof(pctBuf), "%u%%", static_cast<unsigned>(battPct > 100u ? 100u : battPct));
  const char* sec = headerSearchTitle.empty() ? headerSectionName(activeTabIndex) : headerSearchTitle.c_str();
  std::string leftMuted = std::string("// ") + sec;
  if (headerSearchTitle.empty()) {
    if (activeGroupIndex >= 0 && !activeGroupLabel.empty()) {
      leftMuted += ": " + inkcards::utf8Truncate(activeGroupLabel, 14) + " (" + std::to_string(listCount()) + ")";
    } else {
      const size_t shownCount =
          isReadTab() ? readEntries.size() : (openedOnly() ? static_cast<size_t>(pinnedTotal) : static_cast<size_t>(activeBookTotal));
      leftMuted += " (" + std::to_string(shownCount) + ")";
    }
  }
  x4c::drawStatusBar(renderer, renderer.getScreenWidth(), "BOOKS", leftMuted.c_str(), nullptr,
                     showPct ? pctBuf : nullptr, true, battPct, p, UI_10_FONT_ID, SMALL_FONT_ID);
  // Subtle vector search icon beside the status block when the index supports search.
  if (!degraded) {
    const int sx = renderer.getScreenWidth() - x4c::kEdgeMargin - (showPct ? 128 : 92);
    if (sx > 240) {
      drawMidpointCircle(renderer, sx + 5, 19, 4, p.ink);
      renderer.drawLine(sx + 8, 22, sx + 12, 26, 2, p.ink);
    }
  }
}

void LibraryListActivity::buildScreen(UiScreen& screen) {
  // The position readout owns the line above the exact 52px footer; rows must not overlap it.
  constexpr int READOUT_GAP = 4;
  constexpr int kBooksFooterH = 52;
  const int16_t readoutReserved = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + READOUT_GAP);
  const Rect area = UITheme::getContentArea(renderer);
  const auto bottomInset = static_cast<int16_t>(renderer.getScreenHeight() - area.y - area.height);
  buildHeader(screen);
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>(x4c::kHeaderH), 0,
                  static_cast<int16_t>(bottomInset + kBooksFooterH + readoutReserved), 0});

  if (!degraded) buildTabBar(screen);
  if (bookRowCount() == 0) {
    const char* message = tr(STR_LIBRARY_NO_RESULTS);
    if (isReadTab()) {
      message = "No finished books yet.";
    } else if (filterFailed) {
      message = tr(STR_LIBRARY_SEARCH_UNAVAILABLE);
    } else if (openedOnly() && index.bookCount() > 0) {
      message = tr(STR_LIBRARY_NO_OPENED);
    } else if (query.empty()) {
      message = tr(STR_LIBRARY_EMPTY);
    }
    screen.centeredText(message);
    return;
  }
  buildRows(screen);
}

// "12/69 books" at the bottom right: which book is selected, out of how many.
//
// NOT a page count. How many rows fit varies with the view (author headings
// consume band height), so a page total grows and shrinks as you scroll. The
// book position is stable by construction, and it answers the question the
// reader actually has: how far in am I, and how much is left.
void LibraryListActivity::drawPositionReadout() const {
  const int count = listCount();
  if (count <= 0) return;

  char buf[48];
  if (isReadTab()) {
    snprintf(buf, sizeof(buf), "%d/%d read", selectedEntry() + 1, count);
  } else if (groupsCollapsed) {
    snprintf(buf, sizeof(buf), tr(STR_LIBRARY_GROUP_POSITION), selectedEntry() + 1, count);
  } else if (activeGroupIndex >= 0) {
    snprintf(buf, sizeof(buf), "%d/%d", selectedEntry() + 1, count);
  } else if (openedOnly()) {
    snprintf(buf, sizeof(buf), "%d/%d opened", selectedEntry() + 1, count);
  } else if (!readEntries.empty()) {
    snprintf(buf, sizeof(buf), "%d/%d · R:%u", selectedEntry() + 1, count,
             static_cast<unsigned>(readEntries.size()));
  } else {
    snprintf(buf, sizeof(buf), tr(STR_LIBRARY_POSITION), selectedEntry() + 1, count);
  }
  constexpr int kBooksFooterH = 52;
  const int width = renderer.getTextWidth(SMALL_FONT_ID, buf);
  // Bottom-right of the viewable area, clear of the bezel and rounded corner.
  const Rect area = UITheme::getContentArea(renderer);
  const int right = std::max(renderer.getScreenWidth() - area.x - area.width, bottomCornerClearance());
  const int x = renderer.getScreenWidth() - right - width - SIDE_PADDING;
  const int y = area.y + area.height - kBooksFooterH - renderer.getLineHeight(SMALL_FONT_ID);
  renderer.drawText(SMALL_FONT_ID, x, y, buf, true);
}

const char* LibraryListActivity::headerTitle() const {
  if (!headerSearchTitle.empty()) return headerSearchTitle.c_str();
  if (!headerShelfTitle.empty()) return headerShelfTitle.c_str();
  return degraded ? "BOOKS // UNSORTED" : "BOOKS // INDEX";
}

void LibraryListActivity::drawHoldHelp() const {
  if (mappedInput.hasTouch()) return;
  const char* help = nullptr;
  if (tabsFocused() && !degraded)
    help = tr(STR_LIBRARY_HOLD_SORT);
  else if (!tabsFocused() && groupsCollapsed && !degraded)
    help = "Hold Filter: Views / Shelf";
  else if (!tabsFocused() && !groupsCollapsed && listCount() > 0)
    help = tr(STR_LIBRARY_HOLD_OPTIONS);  // hold opens Mark as Read / Move to Library menu
  else if (!tabsFocused() && !groupsCollapsed && deleteEligible() && listCount() > 0)
    help = tr(STR_HOLD_OPEN_TO_DELETE);
  else if (!tabsFocused() && !groupsCollapsed && groupable())
    help = tr(STR_LIBRARY_HOLD_GROUPS);
  if (!help) return;

  constexpr int kBooksFooterH = 52;
  const int lineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const Rect area = UITheme::getContentArea(renderer);
  const int left = std::max(area.x, bottomCornerClearance());
  const int y = area.y + area.height - kBooksFooterH - lineHeight;
  GUI.drawHelpText(renderer,
                   Rect{left + SIDE_PADDING, y, renderer.getScreenWidth() / 2 - left - SIDE_PADDING, lineHeight}, help);
}

// OptionPopup is a self-contained modal: it owns the whole frame (hints
// included) whenever it is up, mirroring the FileBrowser pattern.
void LibraryListActivity::render(RenderLock&& lock) {
  if (optionPopup.processRender(renderer, mappedInput, isNightInk())) return;
  UiTabListActivity::render(std::move(lock));
}

void LibraryListActivity::drawLibraryTabIcons() const {
  if (degraded || lastTabSlotsRect.width <= 0 || lastTabSlotsRect.height <= 0) return;
  const int count = tabCount();
  if (count <= 0) return;
  const bool focused = tabsFocused();
  const int slotW = lastTabSlotsRect.width / count;
  const int slotY = lastTabSlotsRect.y;
  const int slotH = lastTabSlotsRect.height;
  for (int i = 0; i < count; ++i) {
    const bool selected = (i == activeTab());
    const bool showArrow = selected && (i != READ_TAB);
    const int contentW = showArrow ? (16 + 5 + 7) : 16;
    const int sx = lastTabSlotsRect.x + i * slotW;
    const int ix = sx + (slotW - contentW) / 2;
    const int iy = slotY + (slotH - 16) / 2;
    // Match crisp 1-bit UiTabListActivity polarity: white icon on solid black focused pill, black otherwise.
    const bool iconInk = !(selected && focused);
    drawTabVectorIcon(renderer, i, ix, iy, iconInk);
    if (showArrow) {
      drawSortTriangle(renderer, ix + 21, iy + 6, isDescendingTab(i, descendingTabs), iconInk);
    }
  }
}

void LibraryListActivity::drawFooter() {
  drawLibraryTabIcons();
  drawPositionReadout();
  drawHoldHelp();

  const x4c::Palette p = x4c::makePalette(0u);  // White canvas; UiListActivity inverts once for Night Ink.
  const int count = listCount();
  const char* backLabel = "Back";
  const char* confirmLabel = "Open";
  const char* leftLabel = degraded ? "Shelf" : "Filter";
  const char* rightLabel = degraded ? "" : "Search";
  if (tabsFocused()) {
    backLabel = (activeGroupIndex >= 0) ? "Sections" : "Back";
    confirmLabel = (!degraded && !isReadTab()) ? "Sort" : (count > 0 ? "Open" : "");
    leftLabel = degraded ? "" : "< Tab";
    rightLabel = degraded ? "" : "Tab >";
  } else if (activeGroupIndex >= 0) {
    backLabel = "Sections";
    confirmLabel = "Open";
    leftLabel = (groupCount > 1u) ? "Prev" : "";
    rightLabel = (groupCount > 1u) ? "Next" : "";
  }
  const auto labels = mappedInput.mapLabels(backLabel, confirmLabel, leftLabel, rightLabel);
  x4c::chrome::drawFooter(renderer, renderer.getScreenWidth(), renderer.getScreenHeight(), 52, labels.btn1,
                          labels.btn2, labels.btn3, labels.btn4, p, SMALL_FONT_ID);
}

// --- X4C Genre sidecar cache (GRN1 + CRC32) & sort persistence -------------
bool LibraryListActivity::loadGenreCache() {
  genreCache.clear();
  genreCacheLoaded = false;
  const char* const kPaths[2] = {GENRE_CACHE_PATH, GENRE_CACHE_BAK};
  for (const char* path : kPaths) {
    HalFile f;
    if (!Storage.openFileForRead("LIB", path, f) || !f) {
      safeClose(f);
      continue;
    }
    const size_t sz = static_cast<size_t>(f.fileSize());
    if (sz < 12u || ((sz - 12u) % sizeof(GenreRecord)) != 0) {
      safeClose(f);
      continue;
    }
    uint8_t hdr[8] = {};
    if (f.read(hdr, sizeof(hdr)) != static_cast<int>(sizeof(hdr)) || memcmp(hdr, GENRE_MAGIC, 4) != 0) {
      safeClose(f);
      continue;
    }
    const uint16_t count = static_cast<uint16_t>(hdr[4] | (hdr[5] << 8));
    const uint16_t ver = static_cast<uint16_t>(hdr[6] | (hdr[7] << 8));
    if (ver != GENRE_VERSION || sz != 12u + static_cast<size_t>(count) * sizeof(GenreRecord)) {
      safeClose(f);
      continue;
    }
    std::vector<uint8_t> buf(sz - 4u);
    memcpy(buf.data(), hdr, sizeof(hdr));
    const size_t bodyBytes = static_cast<size_t>(count) * sizeof(GenreRecord);
    if (bodyBytes > 0 && f.read(buf.data() + sizeof(hdr), bodyBytes) != static_cast<int>(bodyBytes)) {
      safeClose(f);
      continue;
    }
    uint8_t crcBytes[4] = {};
    if (f.read(crcBytes, 4) != 4) {
      safeClose(f);
      continue;
    }
    safeClose(f);
    const uint32_t storedCrc = static_cast<uint32_t>(crcBytes[0]) | (static_cast<uint32_t>(crcBytes[1]) << 8) |
                               (static_cast<uint32_t>(crcBytes[2]) << 16) | (static_cast<uint32_t>(crcBytes[3]) << 24);
    if (genreCrc32(buf.data(), buf.size()) != storedCrc) continue;

    genreCache.resize(count);
    if (bodyBytes > 0) memcpy(genreCache.data(), buf.data() + sizeof(hdr), bodyBytes);
    std::sort(genreCache.begin(), genreCache.end(),
              [](const GenreRecord& a, const GenreRecord& b) { return a.pathHash < b.pathHash; });
    genreCacheLoaded = true;
    return true;
  }
  return false;
}

bool LibraryListActivity::rebuildGenreCache() {
  genreCache.clear();
  struct ScanEntry {
    uint64_t pathHash;
    std::string path;
  };
  std::vector<ScanEntry> entries;
  {
    library::LibraryIndexFile scanIdx;
    if (!scanIdx.open(library::libraryIndexPath())) return false;
    const uint16_t n = scanIdx.bookCount();
    entries.reserve(n);
    for (uint16_t i = 0; i < n; ++i) {
      library::ClixRecord rec{};
      uint64_t ph = 0;
      std::string fullPath;
      if (!scanIdx.readRecord(i, rec) || !scanIdx.readPathHash(rec, ph) || !scanIdx.readPath(rec, fullPath)) continue;
      entries.push_back({ph, std::move(fullPath)});
    }
  }  // scanIdx RAII-closes before opening any EPUB ZIP handle.

  genreCache.reserve(entries.size());
  for (const auto& e : entries) {
    std::string g = UNCATEGORIZED_GENRE;
    if (FsHelpers::hasEpubExtension(e.path)) {
      std::string subj;
      Epub epub(e.path, "/.crosspoint");
      if (epub.loadSubject(subj)) g = normalizeGenre(subj);
    }
    GenreRecord gr{};
    gr.pathHash = e.pathHash;
    const std::string gTrunc = inkcards::utf8Truncate(g, sizeof(gr.genre) - 1u);
    std::memcpy(gr.genre, gTrunc.data(), gTrunc.size());
    gr.genre[gTrunc.size()] = '\0';
    genreCache.push_back(gr);
  }
  std::sort(genreCache.begin(), genreCache.end(),
            [](const GenreRecord& a, const GenreRecord& b) { return a.pathHash < b.pathHash; });

  const uint16_t count = static_cast<uint16_t>(genreCache.size());
  std::vector<uint8_t> payload(8u + static_cast<size_t>(count) * sizeof(GenreRecord));
  memcpy(payload.data(), GENRE_MAGIC, 4);
  payload[4] = static_cast<uint8_t>(count & 0xFFu);
  payload[5] = static_cast<uint8_t>((count >> 8) & 0xFFu);
  payload[6] = static_cast<uint8_t>(GENRE_VERSION & 0xFFu);
  payload[7] = static_cast<uint8_t>((GENRE_VERSION >> 8) & 0xFFu);
  if (count > 0) memcpy(payload.data() + 8u, genreCache.data(), static_cast<size_t>(count) * sizeof(GenreRecord));
  const uint32_t crc = genreCrc32(payload.data(), payload.size());
  const uint8_t crcBytes[4] = {
      static_cast<uint8_t>(crc & 0xFFu),
      static_cast<uint8_t>((crc >> 8) & 0xFFu),
      static_cast<uint8_t>((crc >> 16) & 0xFFu),
      static_cast<uint8_t>((crc >> 24) & 0xFFu),
  };

  if (powerManager.getBatteryPercentage() < 10u) return false;
  HalFile out;
  if (!Storage.openFileForWrite("LIB", GENRE_CACHE_TMP, out) || !out) {
    safeClose(out);
    return false;
  }
  const bool ok = out.write(payload.data(), payload.size()) == payload.size() && out.write(crcBytes, 4) == 4;
  safeClose(out);
  if (!ok) {
    Storage.remove(GENRE_CACHE_TMP);
    return false;
  }
  // Read-back size + CRC32 verification before rotating previous cache to .bak.
  bool verified = false;
  HalFile vf;
  if (Storage.openFileForRead("LIB", GENRE_CACHE_TMP, vf) && vf) {
    const size_t expectedSz = payload.size() + 4u;
    if (static_cast<size_t>(vf.fileSize()) == expectedSz) {
      std::vector<uint8_t> vbuf(payload.size());
      uint8_t vcrc[4] = {};
      if (vf.read(vbuf.data(), vbuf.size()) == static_cast<int>(vbuf.size()) && vf.read(vcrc, 4) == 4) {
        const uint32_t stored = static_cast<uint32_t>(vcrc[0]) | (static_cast<uint32_t>(vcrc[1]) << 8) |
                                (static_cast<uint32_t>(vcrc[2]) << 16) | (static_cast<uint32_t>(vcrc[3]) << 24);
        verified = (genreCrc32(vbuf.data(), vbuf.size()) == stored);
      }
    }
  }
  safeClose(vf);
  if (!verified) {
    Storage.remove(GENRE_CACHE_TMP);
    return false;
  }
  bool rotatedBak = false;
  if (Storage.exists(GENRE_CACHE_PATH)) {
    rotatedBak = Storage.replaceFile(GENRE_CACHE_PATH, GENRE_CACHE_BAK);
  }
  if (!Storage.replaceFile(GENRE_CACHE_TMP, GENRE_CACHE_PATH)) {
    if (rotatedBak) (void)Storage.replaceFile(GENRE_CACHE_BAK, GENRE_CACHE_PATH);
    Storage.remove(GENRE_CACHE_TMP);
    return false;
  }
  genreCacheLoaded = true;
  return true;
}

void LibraryListActivity::loadSortPreference() {
  const char* const kPaths[2] = {SORT_CFG_PATH, SORT_CFG_BAK};
  for (const char* path : kPaths) {
    HalFile f;
    if (!Storage.openFileForRead("LIB", path, f) || !f) {
      safeClose(f);
      continue;
    }
    uint8_t buf[4] = {};
    const int got = f.read(buf, sizeof(buf));
    safeClose(f);
    if (got == 4 && buf[0] == 'L' && buf[1] == 'S' && buf[2] < TAB_SLOTS) {
      activeTabIndex = static_cast<int>(buf[2]);
      descendingTabs = buf[3];
      return;
    }
  }
}

void LibraryListActivity::saveSortPreference() const {
  if (powerManager.getBatteryPercentage() < 10u) return;
  const uint8_t buf[4] = {'L', 'S', static_cast<uint8_t>(activeTabIndex & 0xFF), descendingTabs};
  HalFile out;
  if (!Storage.openFileForWrite("LIB", SORT_CFG_TMP, out) || !out) {
    safeClose(out);
    return;
  }
  const bool ok = out.write(buf, sizeof(buf)) == sizeof(buf);
  safeClose(out);
  if (!ok) {
    Storage.remove(SORT_CFG_TMP);
    return;
  }
  bool verified = false;
  HalFile vf;
  if (Storage.openFileForRead("LIB", SORT_CFG_TMP, vf) && vf && vf.fileSize() == 4u) {
    uint8_t vbuf[4] = {};
    verified = (vf.read(vbuf, sizeof(vbuf)) == 4 && memcmp(vbuf, buf, sizeof(buf)) == 0);
  }
  safeClose(vf);
  if (!verified) {
    Storage.remove(SORT_CFG_TMP);
    return;
  }
  bool rotatedBak = false;
  if (Storage.exists(SORT_CFG_PATH)) {
    rotatedBak = Storage.replaceFile(SORT_CFG_PATH, SORT_CFG_BAK);
  }
  if (!Storage.replaceFile(SORT_CFG_TMP, SORT_CFG_PATH)) {
    if (rotatedBak) (void)Storage.replaceFile(SORT_CFG_BAK, SORT_CFG_PATH);
    Storage.remove(SORT_CFG_TMP);
  }
}

std::string LibraryListActivity::genreForPathHash(const uint64_t pathHash) const {
  auto it = std::lower_bound(genreCache.begin(), genreCache.end(), pathHash,
                             [](const GenreRecord& a, uint64_t h) { return a.pathHash < h; });
  if (it != genreCache.end() && it->pathHash == pathHash && it->genre[0] != '\0') {
    return std::string(it->genre);
  }
  return UNCATEGORIZED_GENRE;
}

std::string LibraryListActivity::genreForOrdinal(const uint16_t ordinal) {
  if (!index.isOpen() || ordinal == 0xFFFF) return UNCATEGORIZED_GENRE;
  library::ClixRecord rec{};
  uint64_t ph = 0;
  if (!index.readRecord(ordinal, rec) || !index.readPathHash(rec, ph)) return UNCATEGORIZED_GENRE;
  return genreForPathHash(ph);
}

std::string LibraryListActivity::genreForEntry(const int entry) {
  if (entry < pinnedCount()) {
    const RecentBook* book = storeBook(entry);
    if (!book) return UNCATEGORIZED_GENRE;
    return genreForPathHash(library::clixPathHash(book->path.data(), book->path.size()));
  }
  const int r = rowFor(entry);
  if (isGenreTab() && r >= 0 && static_cast<size_t>(r) < genreOrderNames.size()) {
    return genreOrderNames[static_cast<size_t>(r)];
  }
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(r));
  return genreForOrdinal(ordinal);
}

void LibraryListActivity::rebuildGenreOrder() {
  genreOrder.clear();
  genreOrderNames.clear();
  if (!index.isOpen()) return;
  const uint16_t n = index.bookCount();
  struct SortItem {
    uint16_t ordinal;
    bool uncat;
    std::string gLower;
    std::string gDisp;
    std::string tFold;
  };
  std::vector<SortItem> items;
  items.reserve(n);
  for (uint16_t i = 0; i < n; ++i) {
    library::ClixRecord rec{};
    uint64_t ph = 0;
    if (!index.readRecord(i, rec) || !index.readPathHash(rec, ph)) continue;
    std::string g = genreForPathHash(ph);
    std::string gl = lowerGenre(g);
    bool uncat = (g.empty() || gl == "uncategorized");
    if (uncat) {
      g = UNCATEGORIZED_GENRE;
      gl = "uncategorized";
    }
    items.push_back({i, uncat, std::move(gl), std::move(g), std::string(rec.fold, rec.foldLen)});
  }
  const bool desc = isDescendingTab(GENRE_TAB, descendingTabs);
  std::sort(items.begin(), items.end(), [desc](const SortItem& a, const SortItem& b) {
    if (a.uncat != b.uncat) return !a.uncat;  // Uncategorized ALWAYS last
    if (a.gLower != b.gLower) return desc ? (a.gLower > b.gLower) : (a.gLower < b.gLower);
    return a.tFold < b.tFold;
  });
  genreOrder.reserve(items.size());
  genreOrderNames.reserve(items.size());
  for (auto& it : items) {
    genreOrder.push_back(it.ordinal);
    genreOrderNames.push_back(std::move(it.gDisp));
  }
}

// --- X4C Dedicated READ shelf (driven strictly by BookLedger, zero file moves) ---
void LibraryListActivity::loadBookLedger() {
  bookLedger.reset();
  (void)x4c::loadBookLedger(bookLedger);
}

void LibraryListActivity::saveBookLedgerAndStats(const bool bumpedFinished, const uint32_t finishedHash) const {
  if (!x4c::batteryAllowsWrite()) return;
  (void)x4c::saveBookLedger(bookLedger);

  inkcards::ReadingStats rs;
  (void)x4c::loadReadingStats(rs);
  const size_t credits = bookLedger.totalFinishedCredits();
  const uint16_t reconciledFinished = static_cast<uint16_t>(credits > 0xFFFFu ? 0xFFFFu : credits);
  const bool needHashUpdate = bumpedFinished && finishedHash != 0u && rs.lastFinishedBookHash != finishedHash;
  if (rs.booksFinished == reconciledFinished && !needHashUpdate) return;
  rs.booksFinished = reconciledFinished;
  if (needHashUpdate) rs.lastFinishedBookHash = finishedHash;
  (void)x4c::saveReadingStats(rs);
}

uint16_t LibraryListActivity::ordinalForEntry(const int entry) {
  if (isReadTab()) {
    const int ri = (!query.empty() && filtered)
                       ? ((entry >= 0 && entry < static_cast<int>(filteredCount)) ? static_cast<int>(filtered[entry]) : -1)
                       : entry;
    if (ri < 0 || static_cast<size_t>(ri) >= readEntries.size()) return 0xFFFF;
    return readEntries[static_cast<size_t>(ri)].ordinal;
  }
  const int r = rowFor(entry);
  if (isGenreTab() && r >= 0 && static_cast<size_t>(r) < genreOrder.size()) {
    return genreOrder[static_cast<size_t>(r)];
  }
  return index.ordinalForRow(sortOrder, static_cast<uint16_t>(r));
}

void LibraryListActivity::rebuildShelfLists() {
  finishedFlags.clear();
  readEntries.clear();
  activeBookTotal = 0u;
  if (index.isOpen()) {
    const uint16_t n = index.bookCount();
    finishedFlags.assign(n, 0u);
    std::string path;
    std::string title;
    path.reserve(128);
    title.reserve(96);
    for (uint16_t ord = 0u; ord < n; ++ord) {
      library::ClixRecord rec{};
      if (!index.readRecord(ord, rec)) continue;
      path.clear();
      title.clear();
      if (!index.readPath(rec, path)) continue;
      if (path.rfind("/inkcards/", 0) == 0 || path.rfind("/MorningEdition/", 0) == 0) {
        finishedFlags[ord] = 1u;
        continue;
      }
      if (!index.readTitle(rec, title) || title.empty()) index.readName(rec, title);
      const uint32_t bh = inkcards::BookLedger::computeBookHash(path, title);
      const auto* br = bookLedger.find(bh);
      if (br != nullptr && br->isFinished()) {
        finishedFlags[ord] = 1u;
        readEntries.push_back(ReadEntry{ord, br->totalMinutes(), br->lastReadDay});
      } else {
        ++activeBookTotal;
      }
    }
    std::sort(readEntries.begin(), readEntries.end(), [](const ReadEntry& a, const ReadEntry& b) {
      if (a.lastReadDay != b.lastReadDay) return a.lastReadDay > b.lastReadDay;
      if (a.totalMinutes != b.totalMinutes) return a.totalMinutes > b.totalMinutes;
      return a.ordinal < b.ordinal;
    });
  }
  const char* secName = headerSectionName(activeTabIndex);
  if (isReadTab()) {
    headerShelfTitle = std::string("BOOKS // ") + secName + " (" + std::to_string(readEntries.size()) + ")";
  } else if (degraded) {
    headerShelfTitle = std::string("BOOKS // UNSORTED (") + std::to_string(activeBookTotal) + ")";
  } else if (openedOnly()) {
    headerShelfTitle = std::string("BOOKS // ") + secName + " (" + std::to_string(pinnedTotal) + ")";
  } else {
    headerShelfTitle = std::string("BOOKS // ") + secName + " (" + std::to_string(activeBookTotal) + ")";
  }
  applyFilter();
}

void LibraryListActivity::toggleBookFinished(const std::string& path, const std::string& title, const bool markAsRead) {
  const uint32_t bh = inkcards::BookLedger::computeBookHash(path, title);
  if (bh == 0u) return;
  const bool wasInSection = (activeGroupIndex >= 0 && !activeGroupLabel.empty());
  const std::string prevLabel = activeGroupLabel;
  const int prevGroupIdx = activeGroupIndex;
  bool bumpedFinished = false;
  if (markAsRead) {
    bumpedFinished = bookLedger.markFinished(bh, title.c_str(), libTodayEpochDay());
  } else {
    (void)bookLedger.markUnread(bh);
  }
  saveBookLedgerAndStats(bumpedFinished, bh);
  resolvePinned();
  rebuildShelfLists();
  auto& nav = activeNav();
  if (wasInSection && groupsCollapsed && groupCount > 0u) {
    for (int g = 0; g < static_cast<int>(groupCount); ++g) {
      if (groupHeadingFor(g) == prevLabel) {
        activeGroupIndex = g;
        activeGroupLabel = prevLabel;
        groupsCollapsed = false;
        break;
      }
    }
    if (groupsCollapsed) {
      nav.selected = std::min(std::max(1, prevGroupIdx + 1), static_cast<int>(groupCount));
      nav.top = 0;
      nav.followOnBuild = true;
      requestUpdate();
      return;
    }
  }
  const int newCount = listCount();
  if (nav.selected > newCount) nav.selected = newCount;
  if (nav.top > 0 && nav.top >= newCount) nav.top = std::max(0, newCount - 1);
  requestUpdate();
}
