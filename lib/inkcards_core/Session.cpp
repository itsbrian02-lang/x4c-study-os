#include "Session.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace inkcards {

namespace {

uint32_t xorshift32Next(uint32_t& state) {
  uint32_t x = state;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  state = x;
  return x;
}

}  // namespace

void Session::shuffleQueue() {
  if (config_.shuffleSeed == 0u || queue_.size() <= 1u) return;
  uint32_t st = config_.shuffleSeed;
  for (size_t i = queue_.size() - 1u; i > 0u; --i) {
    const uint32_t r = xorshift32Next(st);
    const size_t j = static_cast<size_t>(r) % (i + 1u);
    std::swap(queue_[i], queue_[j]);
  }
}

bool Session::build(uint32_t todayDay) {
  queue_.clear();
  pos_ = 0;
  reviewedToday_ = 0;
  dueReviews_ = 0;
  newCards_ = 0;
  if (!deck_.isOpen()) return false;

  const uint32_t total = deck_.cardCount();
  if (config_.flaggedOnly) {
    // Cram mode: queue all flagged cards regardless of dueDay or new-card budget.
    for (uint32_t i = 0; i < total; ++i) {
      uint32_t cardId = 0;
      if (!deck_.readCardId(i, cardId)) continue;
      if (store_.isFlagged(cardId)) {
        queue_.push_back(QueueItem{i, cardId, false});
        ++dueReviews_;
      }
    }
    return true;
  }

  if (config_.includeAll) {
    // Queue every card in the deck without due-date or daily-new lockouts.
    for (uint32_t i = 0; i < total; ++i) {
      uint32_t cardId = 0;
      if (!deck_.readCardId(i, cardId)) continue;
      const bool isNew = (store_.find(cardId) == nullptr);
      queue_.push_back(QueueItem{i, cardId, isNew});
      if (isNew) ++newCards_;
      else ++dueReviews_;
    }
    shuffleQueue();
    return true;
  }

  const bool keepIntroduced = (store_.lastReviewDay != 0u && todayDay <= store_.lastReviewDay);
  const uint16_t introducedToday = keepIntroduced ? store_.newIntroduced : 0u;
  uint16_t newBudget = 0;
  if (config_.newCardsPerDay > introducedToday) {
    newBudget = static_cast<uint16_t>(config_.newCardsPerDay - introducedToday);
  }

  std::vector<QueueItem> newItems;
  for (uint32_t i = 0; i < total; ++i) {
    uint32_t cardId = 0;
    if (!deck_.readCardId(i, cardId)) continue;

    const CardSchedule* sched = store_.find(cardId);
    if (sched != nullptr) {
      if (isDue(*sched, todayDay)) {
        if (config_.maxReviews == 0u || dueReviews_ < config_.maxReviews) {
          queue_.push_back(QueueItem{i, cardId, false});
          ++dueReviews_;
        }
      }
    } else if (newCards_ < newBudget) {
      newItems.push_back(QueueItem{i, cardId, true});
      ++newCards_;
    }
  }

  for (const auto& it : newItems) queue_.push_back(it);
  shuffleQueue();
  return true;
}

void Session::recordReviewDay(uint32_t todayDay) {
  if (store_.lastReviewDay == 0u) {
    store_.streakDays = 1;
    store_.lastReviewDay = todayDay;
    store_.newIntroduced = 0;
    return;
  }
  if (todayDay <= store_.lastReviewDay) return;

  if (store_.lastReviewDay + 1u == todayDay) {
    store_.streakDays += 1u;
  } else {
    store_.streakDays = 1u;
  }
  store_.lastReviewDay = todayDay;
  store_.newIntroduced = 0;
}

void Session::grade(Grade g, uint32_t todayDay) {
  if (!hasCurrent()) return;

  recordReviewDay(todayDay);

  const QueueItem item = queue_[pos_];
  const CardSchedule* prev = store_.find(item.cardId);
  const CardSchedule base = prev != nullptr ? *prev : CardSchedule{};
  const CardSchedule updated = sm2Apply(base, g, todayDay);
  store_.upsert(item.cardId, updated);

  if (item.isNew && store_.newIntroduced < 0xFFFFu) {
    store_.newIntroduced = static_cast<uint16_t>(store_.newIntroduced + 1u);
  }

  if (g == GRADE_AGAIN) {
    const size_t insertPos = std::min(pos_ + 3u, queue_.size());
    queue_.insert(queue_.begin() + static_cast<std::ptrdiff_t>(insertPos),
                  QueueItem{item.deckIndex, item.cardId, false});
  }

  ++reviewedToday_;
  ++pos_;
}

SessionStats Session::stats() const {
  SessionStats s;
  s.dueReviews = dueReviews_;
  s.newCards = newCards_;
  s.reviewedToday = reviewedToday_;
  s.remaining = (pos_ < queue_.size()) ? static_cast<uint32_t>(queue_.size() - pos_) : 0u;
  s.streakDays = store_.streakDays;
  return s;
}

}  // namespace inkcards
