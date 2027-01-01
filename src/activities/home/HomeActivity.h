#pragma once
#include <functional>
#include <vector>

#include "./FileBrowserActivity.h"
#include "RecentBooksStore.h"
#include "activities/Activity.h"
#include "components/CoverGridHomeUi.h"
#include "util/ButtonNavigator.h"

struct Rect;

class HomeActivity final : public Activity {
  std::unique_ptr<CoverGridHomeUi> coverGridUi;
  ButtonNavigator buttonNavigator;
  int selectorIndex = 0;
  bool recentsLoading = false;
  bool recentsLoaded = false;
  bool firstRenderDone = false;
  bool hasOpdsServers = false;
  bool hasPlugins = false;
  // The home "library" slot (index 2) shows Plugins while the plugin system is
  // enabled, otherwise OPDS when a server is configured. NONE hides the slot.
  // NetworkModeSelectionActivity lists OPDS in exactly the other cases.
  HomeMenuItem slotItem() const {
    if (hasPlugins) return HomeMenuItem::PLUGINS;
    return hasOpdsServers ? HomeMenuItem::OPDS_BROWSER : HomeMenuItem::NONE;
  }
  bool hasContinueReading = false;
  int continueReadingProgress = -1;
  int continueReadingSpine = -1;
  uint8_t homeThemeId = 1u;  // 0=Paper Classic, 1=Night Ink (default)
  uint8_t lastRenderedThemeId = 0xFFu;
  uint32_t homeStreakDays = 0u;
  uint32_t homeBestStreakDays = 0u;
  uint16_t homeBooksFinished = 0u;
  uint32_t homeTotalMinutes = 0u;
  uint32_t homeLastBookMinutes = 0u;
  bool homeLastBookMatched = false;
  uint8_t homeLastBookOmniDone = 0u;
  uint8_t homeLastBookOmniTotal = 0u;
  uint8_t homeLastBookActivePart = 0u;
  uint8_t homeLastBookPartPct = 0u;
  uint32_t homeLastBookPartMins = 0u;
  bool homeMorningEdReady = false;
  std::string homeLastBookTitle;
  std::string homeLastBookPartTitle;
  uint32_t homeTodayPages = 0u;
  uint32_t homeTotalPages = 0u;
  uint32_t homeTodayMinutes = 0u;
  uint16_t homeDailyGoalMinutes = 60u;
  uint8_t homeSleepPolarityMode = 0u;  // 0=CYCLE, 1=PIN
  bool homeDemoMode = false;
  bool quickCmdOpen = false;
  int quickCmdSel = 0;
  bool quickCmdSuppressRelease = false;
  bool forceFullRefreshOnce = false;
  bool coverRendered = false;      // Track if cover has been rendered once
  bool coverBufferStored = false;  // Track if cover buffer is stored
  uint8_t* coverBuffer = nullptr;  // HomeActivity's own buffer for cover image
  size_t coverBufferSize = 0;      // Bytes allocated to coverBuffer
  // Output polarity the snapshot was taken in (night mode stores images pre-inverted).
  bool coverBufferInverted = false;
  // Logical rect last passed to drawRecentBookCover. The cover snapshot only
  // needs to cover this region, not the entire framebuffer, so we cache the
  // tile instead of all 48 KB. Set in render() before the call.
  int coverRectX = 0;
  int coverRectY = 0;
  int coverRectW = 0;
  int coverRectH = 0;
  int lastRenderedClockMinute = -1;
  uint32_t lastLoadedEpochDay = 0u;
  std::vector<RecentBook> recentBooks;
  const HomeMenuItem initialMenuItem;
  const bool cleanInitialRefresh;

  // Convert HomeMenuItem to menu index (used in onEnter)
  static int menuItemToIndex(HomeMenuItem item, HomeMenuItem slot) {
    (void)slot;
    switch (item) {
      case HomeMenuItem::FILE_BROWSER:
      case HomeMenuItem::LIBRARY:
        return 0;  // 01 BOOKS
      case HomeMenuItem::FILE_TRANSFER:
      case HomeMenuItem::OPDS_BROWSER:
      case HomeMenuItem::PLUGINS:
        return 1;  // 02 NEWS
      case HomeMenuItem::INKCARDS:
        return 2;  // 03 STUDY
      case HomeMenuItem::STATS:
        return 3;  // 04 STATS
      case HomeMenuItem::SETTINGS_MENU:
        return 4;  // 05 SYSTEM
      default:
        return 0;
    }
  }

  // Convert menu index to HomeMenuItem (used in loop)
  static HomeMenuItem indexToMenuItem(int idx, HomeMenuItem slot) {
    (void)slot;
    switch (idx) {
      case 0:
        return HomeMenuItem::FILE_BROWSER;   // 01 BOOKS
      case 1:
        return HomeMenuItem::FILE_TRANSFER;  // 02 NEWS
      case 2:
        return HomeMenuItem::INKCARDS;       // 03 STUDY
      case 3:
        return HomeMenuItem::STATS;          // 04 STATS
      case 4:
        return HomeMenuItem::SETTINGS_MENU;  // 05 SYSTEM
      default:
        return HomeMenuItem::NONE;
    }
  }
  void onRecentBookSelected(const std::string& path);
  void onFileBrowserOpen();
  void onLibraryOpen();
  void onSettingsOpen();
  void onFileTransferOpen();
  void onOpdsBrowserOpen();
  void onPluginsOpen();

  int getMenuItemCount() const;
  bool storeCoverBuffer();    // Store frame buffer for cover image
  bool restoreCoverBuffer();  // Restore frame buffer from stored cover
  void freeCoverBuffer();     // Free the stored cover buffer
  void loadRecentBooks(int maxBooks);
  // Returns whether a cover-grid book's cover changed (made, or found missing).
  bool loadRecentCovers(int coverHeight);
  void fillCoverGridFromLibrary();
  void resolveGridCoverPaths();
  void loadGridCover(RecentBook& book, int height, bool& showingLoading, Rect& popupRect);

 public:
  explicit HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                        HomeMenuItem initialMenuItemValue = HomeMenuItem::NONE, bool cleanInitialRefresh = false)
      : Activity("Home", renderer, mappedInput),
        initialMenuItem(initialMenuItemValue),
        cleanInitialRefresh(cleanInitialRefresh) {}
  PolarityMode polarityMode() const override { return PolarityMode::NativePalette; }
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }
};
