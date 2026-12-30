// A study session: turns a deck plus its review state into an ordered queue of
// cards to review today (or flagged-only cram mode), and applies grades back.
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
  bool flaggedOnly = false;   // Cram mode: queue only flagged cards regardless of dueDay.
  bool includeAll = false;    // Study all cards in deck without due-date lockouts.
  uint32_t shuffleSeed = 0u;  // 0 = natural deck order; != 0 = deterministic xorshift32 Fisher-Yates.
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
  Session(DeckReader& deck, ReviewStore& store, const SessionConfig& config)
      : deck_(deck), store_(store), config_(config) {}

  bool build(uint32_t todayDay);

  bool hasCurrent() const { return pos_ < queue_.size(); }
  uint32_t currentIndex() const { return queue_[pos_].deckIndex; }
  uint32_t currentCardId() const { return queue_[pos_].cardId; }
  bool currentIsNew() const { return queue_[pos_].isNew; }
  bool isFlaggedOnly() const { return config_.flaggedOnly; }

  void grade(Grade g, uint32_t todayDay);

  uint32_t queueSize() const { return static_cast<uint32_t>(queue_.size()); }

  struct Snapshot {
    size_t pos = 0;
    uint32_t reviewedToday = 0;
    ReviewStore store;
    std::vector<uint32_t> deckIndices;
    std::vector<uint32_t> cardIds;
    std::vector<uint8_t> isNewFlags;
  };
  Snapshot snapshot() const {
    Snapshot s;
    s.pos = pos_;
    s.reviewedToday = reviewedToday_;
    s.store = store_;
    s.deckIndices.reserve(queue_.size());
    s.cardIds.reserve(queue_.size());
    s.isNewFlags.reserve(queue_.size());
    for (const auto& it : queue_) {
      s.deckIndices.push_back(it.deckIndex);
      s.cardIds.push_back(it.cardId);
      s.isNewFlags.push_back(it.isNew ? 1u : 0u);
    }
    return s;
  }
  void restore(const Snapshot& s) {
    pos_ = s.pos;
    reviewedToday_ = s.reviewedToday;
    store_ = s.store;
    queue_.clear();
    queue_.reserve(s.cardIds.size());
    for (size_t i = 0; i < s.cardIds.size(); ++i) {
      queue_.push_back(QueueItem{s.deckIndices[i], s.cardIds[i], s.isNewFlags[i] != 0u});
    }
  }

  SessionStats stats() const;

 private:
  struct QueueItem {
    uint32_t deckIndex;
    uint32_t cardId;
    bool isNew;
  };

  DeckReader& deck_;
  ReviewStore& store_;
  SessionConfig config_;

  std::vector<QueueItem> queue_;
  size_t pos_ = 0;
  uint32_t reviewedToday_ = 0;
  uint32_t dueReviews_ = 0;
  uint32_t newCards_ = 0;

  void recordReviewDay(uint32_t todayDay);
  void shuffleQueue();
};

}  // namespace inkcards
