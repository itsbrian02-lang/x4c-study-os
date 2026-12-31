// Pure C++17 Smart Study & Exam Readiness engine (zero Arduino/display/SD deps).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ReviewState.h"

namespace inkcards {

struct ClozeResult {
  std::string maskedPrompt;
  std::string answerText;
  std::string clozeHint;
  bool hasCloze = false;
  uint8_t clozeCount = 0u;
};

// Parse "{{c1::answer}}" or "{{c1::answer::hint}}" inside a prompt string.
ClozeResult parseCloze(const std::string& input);

struct ReadinessInputs {
  uint32_t totalCards = 0;
  uint32_t masteredCards = 0;
  uint32_t totalReps = 0;
  uint32_t totalLapses = 0;
  uint32_t streakDays = 0;
};

uint8_t computeReadinessScore(const ReadinessInputs& in);

void filterWeakCardIndices(const std::vector<uint32_t>& cardIds, const ReviewStore& store,
                           std::vector<uint32_t>& outIndices);

constexpr size_t alternativesNeeded(bool trueFalse) { return trueFalse ? 1u : 3u; }

// Reservoir sampling bounds memory even when the source deck is very large.
template <typename Random>
std::vector<uint32_t> sampleCards(uint32_t total, uint32_t limit, Random randomWord) {
  std::vector<uint32_t> ids;
  if (total == 0u || limit == 0u) return ids;
  ids.reserve(total < limit ? total : limit);
  for (uint32_t i = 0u; i < total; ++i) {
    if (i < limit) {
      ids.push_back(i);
    } else {
      const uint32_t j = randomWord() % (i + 1u);
      if (j < limit) ids[j] = i;
    }
  }
  return ids;
}

class ExamSession {
 public:
  void start(uint32_t qCount, uint32_t limitSec, uint32_t startSec);
  void recordAnswer(uint32_t cardIndex, bool isCorrect);
  void finish(uint32_t endSec);

  uint32_t totalQuestions() const { return totalQuestions_; }
  uint32_t answeredCount() const { return answered_; }
  uint32_t correctCount() const { return correct_; }
  uint32_t limitSeconds() const { return limitSec_; }
  bool isFinished() const { return finished_; }
  uint32_t elapsedSeconds(uint32_t nowSec) const;
  uint32_t remainingSeconds(uint32_t nowSec) const;
  bool isExpired(uint32_t nowSec) const;
  uint32_t avgSecPerQuestion(uint32_t nowSec) const;
  uint8_t scorePercent() const;
  const std::vector<uint32_t>& missedIndices() const { return missed_; }

 private:
  uint32_t totalQuestions_ = 0;
  uint32_t answered_ = 0;
  uint32_t correct_ = 0;
  uint32_t limitSec_ = 0;
  uint32_t startSec_ = 0;
  uint32_t endSec_ = 0;
  bool finished_ = false;
  std::vector<uint32_t> missed_;
};

}  // namespace inkcards
