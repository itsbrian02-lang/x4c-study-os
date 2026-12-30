#pragma once
#include <ChessPuzzleCore.h>
#include <Game2048Core.h>
#include <HighScoreStore.h>
#include <MinesweeperCore.h>
#include <SudokuCore.h>

#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"

// Button-friendly Games Hub v2 + Chill Tools + Field Almanac + Diagnostics.
class GamesActivity final : public Activity {
  enum class Screen {
    Hub,
    Sudoku,
    Game2048,
    Minesweeper,
    ChessPuzzles,
    HighScores,
    ChillHub,
    Pomodoro,
    DiceLab,
    Breathing,
    Quotes,
    SleepGallery,
    SleepManager,
    RefSheets,
    AlmanacHub,
    NotesList,
    NotesView,
    Checklist,
    WriterPrompt,
    QuickCapture,
    ReadHub,
    ReadShelf,
    HighlightsView,
    MorningEdition,
    Diagnostics,
    SmokeLounge
  };

  Screen screen = Screen::Hub;
  int menuSel = 0;
  int chillSel = 0;
  int almanacSel = 0;
  int sleepMgrSel = 0;
  int refSheetIdx = 0;
  int movesSinceFullRefresh = 0;
  bool forceFullRefreshNext = false;
  bool highScoresDirty = false;
  uint32_t partialRefreshes = 0u;
  uint32_t fullRefreshes = 0u;
  uint32_t seedCounter = 1u;
  uint8_t comboStep = 0;  // Up, Up, Down, Down -> SmokeLounge

  // Pomodoro
  bool pomoDeepMode = false;
  bool pomoRunning = false;
  bool pomoBreak = false;
  uint32_t pomoRemainingSec = 25u * 60u;
  uint32_t pomoLastTickMs = 0u;
  uint32_t pomoLastDrawnMin = 9999u;

  // Dice Lab
  std::string diceLabel = "READY";
  std::string diceResult = "-";
  std::string diceHistory;

  // Breathing
  bool breathBoxMode = true;
  bool breathRunning = true;
  uint32_t breathCycleStartMs = 0u;
  uint32_t breathLastSec = 9999u;

  // Quotes & Gallery
  int quoteIdx = 0;
  int sleepPreviewIdx = 0;

  // Field Almanac (/notes)
  std::vector<std::string> noteFiles;
  int noteSel = 0;
  std::string noteContent;
  size_t noteOffset = 0u;
  bool noteLargeFont = false;

  // Checklist (/inkcards/todo.rev)
  struct TodoItem {
    std::string text;
    bool done = false;
  };
  std::vector<TodoItem> todos;
  int todoSel = 0;

  // Pocket Writer
  int promptIdx = 0;
  uint32_t draftWords = 0u;
  uint32_t draftBeats = 0u;

  // Diagnostics Self-Test
  std::string selfTestResult = "Press Run to verify SD CRC32";
  int diagSlotsOk = 0;
  int diagLightSlotsOk = 0;
  int diagRefsOk = 0;
  int diagFontsCount = 0;
  struct ShelfItem {
    std::string path;
    std::string title;
    std::string author;
    std::string coverBmpPath;
    int progress = 0;
    uint32_t minutes = 0u;
    uint32_t bookHash = 0u;
    uint8_t omniDone = 0u;
    uint8_t omniTotal = 0u;
  };
  std::vector<ShelfItem> shelfItems;
  int shelfSel = 0;
  bool shelfListView = false;    // false=Carousel (default), true=List
  uint8_t shelfSortMode = 0u;    // 0=PROGRESS%, 1=TIME READ
  uint8_t shelfFilterMode = 0u;  // 0=ALL, 1=ACTIVE (<99%), 2=DONE (>=99%)
  std::vector<ShelfItem> shelfVisible;
  void rebuildShelfView();
  void loadReadShelf();
  void sortReadShelf();
  int readHubSel = 0;
  struct MorningEditionItem {
    std::string dateIso;
    std::string label;
    std::string fullPath;
    bool archived = false;
  };
  std::vector<MorningEditionItem> morningEditions;
  int morningSel = 0;
  void loadMorningEditions();
  int captureSel = 0;
  std::string captureStatus = "Select a tag to append to /sync/inbox_notes.txt";
  void appendInboxNote(const char* tag);
  uint64_t diagSdFreeMB = 0u;
  bool diagSdFreeValid = false;
  bool diagAssetsLoaded = false;
  void refreshDiagnosticsAssets(bool scanFreeSpace = false);

  games::HighScoreData highScores;
  games::SudokuCore sudoku;
  games::Game2048Core g2048;
  games::MinesweeperCore mines;
  games::ChessPuzzleCore chess;

  int releasedSlot() const;
  void loadHighScores();
  void saveHighScores();
  void loadSudoku();
  void saveSudoku();
  void load2048();
  void save2048();
  void loadNotesList();
  void openSelectedNote();
  void loadTodos();
  void saveTodos();
  void runSelfTest();
  void openSelected();
  void openChillSelected();
  void openAlmanacSelected();
  void show(Screen s);
  void drawCellBox(int x, int y, int w, int h, int thickness);
  void checkEasterEgg(int slot);
  void resetPomo();
  void rollDice(int kind);

 public:
  static void openReadHubNext();
  static void openReadShelfNext();
  static void openMorningEditionNext();
  GamesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Games", renderer, mappedInput) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
};
