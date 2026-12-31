// A study session: turns a deck plus its review state into an ordered queue of
// cards to review today (or flagged-only cram / practice mode), and applies grades back.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "DeckReader.h"
#include "InkCardsFormat.h"
#include "ReviewState.h"

namespace inkcards {

struct SessionConfig {
  uint16_t newCardsPerDay = 20;
  uint16_t maxReviews = 0;
  bool flaggedOnly = false;
  bool weakOnly = false;
  bool includeAll = false;
  uint32_t shuffleSeed = 0u;
};

struct SessionStats {
  uint32_t dueReviews = 0;
  uint32_t newCards = 0;
  uint32_t reviewedToday = 0;
  uint32_t remaining = 0;
  uint32_t streakDays = 0;
};

class Session {
 public:
  static constexpr uint8_t kMaxRequeuesPerCard = 2u;

  Session(DeckReader& deck, ReviewStore& store, const SessionConfig& config)
      : deck_(deck), store_(store), config_(config) {}

  bool build(uint32_t todayDay);

  bool hasCurrent() const { return pos_ < queue_.size(); }
  uint32_t currentIndex() const { return hasCurrent() ? queue_[pos_].deckIndex : 0u; }
  uint32_t currentCardId() const { return hasCurrent() ? queue_[pos_].cardId : 0u; }
  bool currentIsNew() const { return hasCurrent() && queue_[pos_].isNew; }
  bool isFlaggedOnly() const { return config_.flaggedOnly; }
  bool isWeakOnly() const { return config_.weakOnly; }

  void grade(Grade g, uint32_t todayDay);
  void practiceNext() {
    if (hasCurrent()) ++pos_;
  }
  void suspendCurrent() {
    if (hasCurrent()) ++pos_;
  }

  uint32_t queueSize() const { return static_cast<uint32_t>(queue_.size()); }

  // Compact single-grade undo delta (<= 64 B, zero heap allocation).
  struct Snapshot {
    uint32_t pos = 0u;
    uint32_t length = 0u;
    uint32_t reviewed = 0u;
    uint32_t day = 0u;
    uint32_t streak = 0u;
    uint32_t id = 0u;
    uint16_t introduced = 0u;
    uint8_t existed = 0u;
    uint8_t pad = 0u;
    CardSchedule previous{};
  };

  Snapshot snapshot() const;
  void restore(const Snapshot& s);

  SessionStats stats() const;

 private:
  struct QueueItem {
    uint32_t deckIndex;
    uint32_t cardId;
    uint8_t isNew;
    uint8_t requeueCount;
  };

  DeckReader& deck_;
  ReviewStore& store_;
  SessionConfig config_;

  std::vector<QueueItem> queue_;
  size_t pos_ = 0u;
  uint32_t reviewedToday_ = 0u;
  uint32_t dueReviews_ = 0u;
  uint32_t newCards_ = 0u;

  void recordReviewDay(uint32_t todayDay);
  void shuffleQueue();
};

static_assert(sizeof(Session::Snapshot) <= 64u, "Session::Snapshot must stay <= 64 bytes");

}  // namespace inkcards
