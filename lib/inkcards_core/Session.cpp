#include "Session.h"
#include "StudyEngine.h"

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
  pos_ = 0u;
  reviewedToday_ = 0u;
  dueReviews_ = 0u;
  newCards_ = 0u;
  if (!deck_.isOpen()) return false;

  const uint32_t total = deck_.cardCount();
  uint32_t readOk = 0u;
  if (config_.flaggedOnly) {
    for (uint32_t i = 0u; i < total; ++i) {
      uint32_t cardId = 0u;
      if (!deck_.readCardId(i, cardId)) continue;
      ++readOk;
      if (store_.isSuspended(cardId)) continue;
      if (store_.isFlagged(cardId)) {
        queue_.push_back(QueueItem{i, cardId, 0u, 0u});
        ++dueReviews_;
      }
    }
    if (total > 0u && readOk == 0u) return false;
    shuffleQueue();
    return true;
  }

  if (config_.weakOnly) {
    std::vector<uint32_t> allIds;
    allIds.reserve(total);
    for (uint32_t i = 0u; i < total; ++i) {
      uint32_t cardId = 0u;
      if (!deck_.readCardId(i, cardId)) {
        allIds.push_back(0u);
        continue;
      }
      ++readOk;
      allIds.push_back(cardId);
    }
    if (total > 0u && readOk == 0u) return false;
    std::vector<uint32_t> weakIndices;
    filterWeakCardIndices(allIds, store_, weakIndices);
    for (uint32_t idx : weakIndices) {
      const uint32_t cid = (idx < allIds.size()) ? allIds[idx] : 0u;
      if (cid == 0u || store_.isSuspended(cid)) continue;
      queue_.push_back(QueueItem{idx, cid, 0u, 0u});
      ++dueReviews_;
    }
    shuffleQueue();
    return true;
  }

  if (config_.includeAll) {
    for (uint32_t i = 0u; i < total; ++i) {
      uint32_t cardId = 0u;
      if (!deck_.readCardId(i, cardId)) continue;
      ++readOk;
      const CardSchedule* sched = store_.find(cardId);
      const bool isNew = (sched == nullptr || !isStudied(*sched));
      queue_.push_back(QueueItem{i, cardId, isNew ? uint8_t{1u} : uint8_t{0u}, 0u});
      if (isNew) ++newCards_;
      else ++dueReviews_;
    }
    if (total > 0u && readOk == 0u) return false;
    shuffleQueue();
    return true;
  }

  const bool keepIntroduced = (store_.lastReviewDay != 0u && todayDay <= store_.lastReviewDay);
  const uint16_t introducedToday = keepIntroduced ? store_.newIntroduced : 0u;
  uint16_t newBudget = 0u;
  if (config_.newCardsPerDay > introducedToday) {
    newBudget = static_cast<uint16_t>(config_.newCardsPerDay - introducedToday);
  }

  std::vector<QueueItem> newItems;
  for (uint32_t i = 0u; i < total; ++i) {
    uint32_t cardId = 0u;
    if (!deck_.readCardId(i, cardId)) continue;
    ++readOk;
    if (store_.isSuspended(cardId)) continue;

    const CardSchedule* sched = store_.find(cardId);
    // Flagged-but-unstudied cards (reps == 0 && lapses == 0) stay classified as NEW.
    if (sched != nullptr && isStudied(*sched)) {
      if (isDue(*sched, todayDay)) {
        if (config_.maxReviews == 0u || dueReviews_ < config_.maxReviews) {
          queue_.push_back(QueueItem{i, cardId, 0u, 0u});
          ++dueReviews_;
        }
      }
    } else if (newCards_ < newBudget) {
      newItems.push_back(QueueItem{i, cardId, 1u, 0u});
      ++newCards_;
    }
  }

  if (total > 0u && readOk == 0u) return false;
  for (const auto& it : newItems) queue_.push_back(it);
  shuffleQueue();
  return true;
}

void Session::recordReviewDay(uint32_t todayDay) {
  if (store_.lastReviewDay == 0u) {
    store_.streakDays = 1u;
    store_.lastReviewDay = todayDay;
    store_.newIntroduced = 0u;
    return;
  }
  if (todayDay <= store_.lastReviewDay) return;

  if (store_.lastReviewDay < 10000u && todayDay >= 10000u) {
    if (store_.streakDays == 0u) store_.streakDays = 1u;
  } else if (store_.lastReviewDay < 0xFFFFFFFFu && store_.lastReviewDay + 1u == todayDay) {
    if (store_.streakDays < 0xFFFFFFFFu) store_.streakDays += 1u;
  } else {
    store_.streakDays = 1u;
  }
  store_.lastReviewDay = todayDay;
  store_.newIntroduced = 0u;
}

Session::Snapshot Session::snapshot() const {
  Snapshot s;
  s.pos = static_cast<uint32_t>(pos_);
  s.length = static_cast<uint32_t>(queue_.size());
  s.reviewed = reviewedToday_;
  s.day = store_.lastReviewDay;
  s.streak = store_.streakDays;
  s.introduced = store_.newIntroduced;
  if (hasCurrent()) {
    s.id = currentCardId();
    if (const auto* prev = store_.find(s.id)) {
      s.previous = *prev;
      s.existed = 1u;
    }
  }
  return s;
}

void Session::restore(const Snapshot& s) {
  if (pos_ != static_cast<size_t>(s.pos) + 1u || static_cast<size_t>(s.pos) >= queue_.size() ||
      queue_[s.pos].cardId != s.id) {
    return;
  }
  if (queue_.size() == static_cast<size_t>(s.length) + 1u) {
    const size_t insertPos =
        (static_cast<size_t>(s.pos) + 3u < static_cast<size_t>(s.length)) ? (static_cast<size_t>(s.pos) + 3u)
                                                                          : static_cast<size_t>(s.length);
    queue_.erase(queue_.begin() + static_cast<std::ptrdiff_t>(insertPos));
  }
  pos_ = static_cast<size_t>(s.pos);
  reviewedToday_ = s.reviewed;
  store_.lastReviewDay = s.day;
  store_.streakDays = s.streak;
  store_.newIntroduced = s.introduced;
  if (s.existed != 0u || store_.isFlagged(s.id) || store_.isSuspended(s.id)) {
    store_.upsert(s.id, s.previous);
  } else {
    store_.eraseRecord(s.id);
  }
}

void Session::grade(Grade g, uint32_t todayDay) {
  if (!hasCurrent()) return;

  recordReviewDay(todayDay);

  const QueueItem item = queue_[pos_];
  const CardSchedule* prev = store_.find(item.cardId);
  const CardSchedule base = prev != nullptr ? *prev : CardSchedule{};
  const CardSchedule updated = sm2Apply(base, g, todayDay);
  store_.upsert(item.cardId, updated);

  if (item.isNew != 0u && store_.newIntroduced < 0xFFFFu) {
    store_.newIntroduced = static_cast<uint16_t>(store_.newIntroduced + 1u);
  }

  if (g == GRADE_AGAIN && item.requeueCount < kMaxRequeuesPerCard) {
    const size_t insertPos = std::min(pos_ + 3u, queue_.size());
    queue_.insert(queue_.begin() + static_cast<std::ptrdiff_t>(insertPos),
                  QueueItem{item.deckIndex, item.cardId, 0u, static_cast<uint8_t>(item.requeueCount + 1u)});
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
