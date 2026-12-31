#pragma once

#include <SystemPrefs.h>

#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"

// Focused X4C OS v14.1 screen host (filename retained to avoid churn across
// upstream build/audit manifests):
//   ReadShelf (01 BOOKS 3D shelf), MorningEdition (02 NEWS), HighlightsView,
//   FieldNotesView, RatingsLog, SleepManager/SleepGallery, Diagnostics.
class GamesActivity final : public Activity {
 public:
  enum class LaunchMode : uint8_t {
    ReadShelf,
    MorningEdition,
    HighlightsView,
    FieldNotesView,
    RatingsLog,
    SleepManager,
    Diagnostics,
  };

 private:
  enum class Screen : uint8_t {
    ReadShelf,
    MorningEdition,
    HighlightsView,
    FieldNotesView,
    RatingsLog,
    SleepGallery,
    SleepManager,
    Diagnostics,
    BookInspector,
  };

  LaunchMode launchMode = LaunchMode::ReadShelf;
  bool directSubScreen = true;
  Screen screen = Screen::ReadShelf;
  int sleepMgrSel = 0;
  int sleepPreviewIdx = 0;
  int movesSinceFullRefresh = 0;
  bool forceFullRefreshNext = false;
  uint32_t partialRefreshes = 0u;
  uint32_t fullRefreshes = 0u;

  inkcards::SystemPrefs prefs;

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
    uint32_t parentHash = 0u;
    std::string title;
    std::string path;
    uint32_t minutes = 0u;
    bool minutesEstimated = false;  // legacy per-volume estimate (shown with a leading ~)
    uint8_t rating = 0u;
    uint8_t progress = 0u;
    bool finished = false;
    uint8_t omniPart = 0u;
    uint8_t omniDone = 0u;
    uint8_t omniTotal = 0u;
  };
  std::vector<LogEntry> ratingsLog;
  int ratingsSel = 0;
  bool ratingPickerOpen = false;
  int ratingPickerSel = 0;
  void applySelectedRating(uint8_t stars);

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
    std::string coverTitle;
    std::string author;
    int progress = 0;
    int partProgress = -1;
    uint32_t minutes = 0u;
    uint32_t partMinutes = 0u;
    uint32_t bookHash = 0u;
    uint8_t omniDone = 0u;
    uint8_t omniTotal = 0u;
    uint8_t activeOmniPart = 0u;
    uint8_t rating = 0u;
    bool upNext = false;
  };
  std::vector<ShelfItem> shelfItems;
  std::vector<ShelfItem> shelfVisible;
  int shelfSel = 0;
  uint8_t shelfFilterMode = 0u;  // 0=ALL, 1=READING (<99%), 2=READ (>=99%)
  bool shelfSuppressSelectRelease = false;

  // Book Inspector state (loaded once outside render)
  ShelfItem inspectorItem;
  Screen inspectorReturnScreen = Screen::ReadShelf;
  std::vector<std::string> inspectorOmniTitles;
  uint8_t inspectorOmniRatings[inkcards::kMaxOmnibusSubBooks] = {};
  std::vector<std::string> inspectorQuotes;
  size_t inspectorQuoteTop = 0u;
  void openBookInspector(const ShelfItem& item, Screen returnTo);
  void applyInspectorRating(uint8_t stars);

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
  std::string cachedEdDateline;
  std::string cachedEdWeather;
  std::string cachedEdKicker;
  std::string cachedEdLeadDeck;
  std::string cachedEdStoic;
  std::string cachedEdStoicQuote;
  std::string cachedEdStoicAttr;
  std::vector<std::string> cachedEdSections;
  std::vector<std::string> cachedEdSectionCounts;
  int cachedEdStoryCount = 0;
  std::vector<std::string> cachedHeadlines;

  void savePrefs();
  void rebuildShelfView();
  void loadReadShelf();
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
                         LaunchMode mode = LaunchMode::ReadShelf)
      : Activity("Games", renderer, mappedInput), launchMode(mode) {}
  PolarityMode polarityMode() const override { return PolarityMode::NativePalette; }
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
};
