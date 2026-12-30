#pragma once

#include <SystemPrefs.h>

#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"

// Focused X4C OS v14.0 screen host (filename retained to avoid churn across
// upstream build/audit manifests):
//   ReadShelf (01 BOOKS 3D shelf), MorningEdition (02 NEWS), Journal (04 JOURNAL:
//   Highlights, Field Notes, Ratings & Finished Log), SleepManager/SleepGallery, Diagnostics.
class GamesActivity final : public Activity {
 public:
  enum class LaunchMode : uint8_t {
    Journal,
    ReadShelf,
    MorningEdition,
    SleepManager,
    Diagnostics,
  };

 private:
  enum class Screen : uint8_t {
    Journal,
    ReadShelf,
    MorningEdition,
    HighlightsView,
    FieldNotesView,
    RatingsLog,
    SleepGallery,
    SleepManager,
    Diagnostics,
  };

  LaunchMode launchMode = LaunchMode::Journal;
  bool directSubScreen = false;
  Screen screen = Screen::Journal;
  int journalSel = 0;
  int sleepMgrSel = 0;
  int sleepPreviewIdx = 0;
  int movesSinceFullRefresh = 0;
  bool forceFullRefreshNext = false;
  uint32_t partialRefreshes = 0u;
  uint32_t fullRefreshes = 0u;

  inkcards::SystemPrefs prefs;

  // Journal cached summary (loaded outside render)
  uint32_t snapHighlightCount = 0u;
  uint32_t snapNoteCount = 0u;
  uint32_t snapRatedCount = 0u;
  uint16_t snapBooksFin = 0u;

  // Highlights viewer (/sync/highlights.md)
  std::string highlightsContent;
  size_t highlightsOffset = 0u;

  // Field Notes viewer (/notes)
  struct FieldNoteItem {
    std::string name;
    std::string fullPath;
  };
  std::vector<FieldNoteItem> fieldNotes;
  int fieldNoteSel = 0;
  bool fieldNoteOpen = false;
  std::string fieldNoteContent;
  size_t fieldNoteOffset = 0u;

  // Ratings & Finished Log (cached from BookLedger in onEnter; paths resolved once)
  struct LogEntry {
    uint32_t bookHash = 0u;
    std::string title;
    std::string path;
    uint32_t minutes = 0u;
    uint8_t rating = 0u;
    uint8_t progress = 0u;
    bool finished = false;
    uint8_t omniDone = 0u;
    uint8_t omniTotal = 0u;
  };
  std::vector<LogEntry> ratingsLog;
  int ratingsSel = 0;

  // Diagnostics self-test & asset health
  std::string selfTestResult = "Press Test SD to verify CRC32";
  int diagSlotsOk = 0;
  int diagLightSlotsOk = 0;
  int diagRefsOk = 0;
  int diagFontsCount = 0;
  uint64_t diagSdFreeMB = 0u;
  bool diagSdFreeValid = false;
  bool diagAssetsLoaded = false;

  // 3D Bookshelf
  struct ShelfItem {
    std::string path;
    std::string title;
    std::string author;
    std::string coverBmpPath;
    std::string resolvedCoverPath;
    int progress = 0;
    uint32_t minutes = 0u;
    uint32_t bookHash = 0u;
    uint8_t omniDone = 0u;
    uint8_t omniTotal = 0u;
  };
  std::vector<ShelfItem> shelfItems;
  std::vector<ShelfItem> shelfVisible;
  int shelfSel = 0;
  bool shelfListView = false;    // false=Carousel (default), true=List
  uint8_t shelfFilterMode = 0u;  // 0=ALL, 1=READING (<99%), 2=READ (>=99%)

  // Morning Edition browser + cached EPUB headlines (heap-backed, refreshed outside render)
  struct MorningEditionItem {
    std::string dateIso;
    std::string label;
    std::string fullPath;
    bool archived = false;
  };
  std::vector<MorningEditionItem> morningEditions;
  int morningSel = 0;
  std::string cachedEdPath;
  uint32_t cachedEdSize = 0u;
  std::vector<std::string> cachedHeadlines;

  void savePrefs();
  void refreshJournalSnapshot();
  void rebuildShelfView();
  void loadReadShelf();
  void resolveShelfCovers();
  void loadMorningEditions();
  void refreshMorningHeadlines();
  void loadHighlights();
  void loadFieldNotes();
  void openSelectedFieldNote();
  void loadRatingsLog();
  void refreshDiagnosticsAssets(bool scanFreeSpace = false);
  void runSelfTest();
  void show(Screen s);
  void returnFromSubScreen();

 public:
  explicit GamesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                         LaunchMode mode = LaunchMode::Journal)
      : Activity("Games", renderer, mappedInput), launchMode(mode) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
};
