#pragma once
#include <BookLedger.h>
#include <DeckReader.h>
#include <ReadingStats.h>
#include <ReadingUxUtil.h>
#include <ReviewState.h>
#include <Session.h>
#include <StudyEngine.h>
#include <StudyLog.h>
#include <YearCache.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"

// InkCards decks inside CrossPoint: SM-2 study, Cloze, Daily Brief, Timed Exam,
// Analytics Dashboard, and Quiz modes. Quizzes never alter SM-2 intervals.
class InkCardsActivity final : public Activity {
  enum class Screen {
    Decks,
    Stats,
    Modes,
    Tools,
    Settings,
    Practice,
    ConfirmReset,
    Front,
    Back,
    Question,
    Feedback,
    Results,
    Exam,
    ExamSummary,
    SessionSummary,
    RefSheet,
    Message
  };
  enum class Mode { Study, Choice, TrueFalse, Exam };

  struct Config {
    uint16_t dailyNewCap = 20;
    uint16_t fullRefreshEvery = 12;
    int flipDirection = 0;  // 0=Front->Back, 1=Back->Front, 2=Random
    bool autoSuspendLeeches = false;
    uint32_t clocklessDay = 1;
  };

  struct DeckEntry {
    std::string filename;
    std::string path;
    std::string title;
    uint32_t cardCount = 0;
    uint32_t dueCount = 0;
    uint32_t lastReviewDay = 0;
  };

  struct GlobalStats {
    uint32_t totalDecks = 0;
    uint32_t totalCards = 0;
    uint32_t dueToday = 0;
    uint32_t newCards = 0;
    uint32_t learning = 0;
    uint32_t mastered = 0;
    uint32_t maxStreak = 0;
    uint32_t totalReps = 0;
    uint32_t totalLapses = 0;
    uint32_t hardCount = 0;
    uint32_t goodCount = 0;
    uint32_t easyCount = 0;
    uint8_t readiness = 0;
    uint32_t last7Days[7] = {};  // [6] = today, [0] = 6 days ago
  };

  class FileReader final : public inkcards::ByteReader {
   public:
    HalFile file;
    bool seek(uint32_t pos) override { return file && pos <= size() && file.seek(pos); }
    uint32_t position() const override { return file ? file.position() : 0u; }
    uint32_t size() const override { return file ? const_cast<HalFile&>(file).size() : 0u; }
    size_t read(void* dst, size_t n) override {
      if (!file) return 0u;
      const int got = file.read(dst, n);
      return got > 0 ? static_cast<size_t>(got) : 0u;
    }
  };

  Screen screen = Screen::Decks;
  Mode mode = Mode::Study;
  Config config, savedConfig;
  GlobalStats globalStats;
  inkcards::ReadingStats readingStats;
  inkcards::BookLedger bookLedger;
  inkcards::StudyLog studyLog;
  inkcards::StudyLog lastStudyLog;
  uint32_t cardShownMs = 0u;
  bool statsFromHome = false;
  bool globalStatsLoaded = false;
  uint8_t statsTab = 0u;  // 0=WEEK, 1=30D, 2=YEAR, 3=BOOKS, 4=CARDS
  uint8_t statsBookSort = 0u;  // 0=TIME, 1=RATE, 2=RECENT
  int statsBookSel = 0;
  bool suppressStatsConfirmRelease = false;
  bool statsReviewOpen = false;
  std::vector<uint16_t> statsReviewYears;
  int statsReviewYearIdx = 0;
  inkcards::YearCache statsReviewCache;
  void loadYearReviewForCurrent();
  uint8_t deckSortMode = 0u;  // 0=A-Z, 1=LAST
  bool deckShuffle = false;
  bool savedDeckShuffle = false;
  int toolsSel = 0;
  uint8_t refreshCadenceIdx = 0u;
  uint8_t savedRefreshCadenceIdx = 0u;
  void sortDecks();
  uint8_t uiThemeId = 1u;  // 0=Paper Classic, 1=Night Ink (default)
  uint8_t lastRenderedThemeId = 0xFFu;
  uint8_t lastRenderedStatsTab = 0xFFu;
  std::vector<DeckEntry> decks;
  int deckSel = 0;
  std::string deckKey;
  std::string deckTitle;
  std::string statusNotice;
  FileReader source;
  std::unique_ptr<inkcards::DeckReader> deck;
  inkcards::ReviewStore store;
  std::unique_ptr<inkcards::Session> session;
  inkcards::Session::Snapshot lastSnap;
  uint32_t lastGradeDay = 0;
  inkcards::Grade lastGrade = inkcards::GRADE_AGAIN;
  bool hasUndo = false;
  bool lastGradeAutoSuspended = false;
  uint32_t dayOverride = 0;
  inkcards::DeckCard card;
  inkcards::ClozeResult cloze;
  bool cardReversed = false;
  bool practiceMode = false;
  std::vector<uint32_t> queue, missed;
  size_t pos = 0;
  int score = 0;
  uint32_t sessionReviewed = 0;
  uint32_t sessionGoodCount = 0;
  uint32_t lastSessionReviewed = 0;
  uint32_t lastSessionGoodCount = 0;
  uint32_t modeDueCount = 0;
  uint32_t modeNewCount = 0;
  uint32_t modeFlaggedCount = 0;
  uint32_t modeWeakCount = 0;
  uint32_t modeSuspendedCount = 0;
  uint8_t modeReadiness = 0;
  bool suppressPageFwdRelease = false;
  bool suppressPageBackRelease = false;
  bool suppressModesConfirmRelease = false;
  uint8_t refSheetIdx = 1u;
  bool refSheetHudVisible = true;
  Screen refReturnScreen = Screen::Modes;
  bool hintShown = false;
  int flipsSinceFullRefresh = 0;
  std::string options[4];
  int correct = 0, chosen = 0;
  std::string message;

  // Timed Exam state
  inkcards::ExamSession exam;
  uint32_t examStartMs = 0u;
  uint32_t lastTimerTick = 0u;
  uint32_t examSeconds() const;
  bool expireExam();

  uint32_t effectiveDay() const;
  void loadConfig();
  bool saveConfig();
  int releasedSlot() const;
  void show(Screen s);
  void fail(const char* text);
  void scanDecks();
  void computeGlobalStats();
  void refreshModeStats();
  void openDeck();
  void startStudy(bool flaggedOnly, bool practice = false, bool weakOnly = false);
  void startQuiz(Mode m, std::vector<uint32_t> cards);
  void startExam();
  void loadStudyCard();
  void loadQuestion();
  void openRefSheet(uint8_t sheetIdx, Screen returnTo);
  void advanceDay();
  void resetDeckProgress();
  bool saveState();
  int drawBlock(int font, int y, const std::string& text, int maxLines, int maxBottomY);
  void drawProgressBar(int x, int y, int w, int h, uint32_t value, uint32_t total);

 public:
  static void openReadingStatsNext(bool fromHome = true);
  InkCardsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("InkCards", renderer, mappedInput) {}
  PolarityMode polarityMode() const override { return PolarityMode::NativePalette; }
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
};
