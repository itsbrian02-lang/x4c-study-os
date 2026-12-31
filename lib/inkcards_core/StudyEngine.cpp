#include "StudyEngine.h"

#include <algorithm>

namespace inkcards {

ClozeResult parseCloze(const std::string& input) {
  ClozeResult res;
  res.maskedPrompt = input;
  std::string masked;
  size_t cursor = 0u;
  size_t searchPos = 0u;
  while (searchPos < input.size()) {
    const size_t openPos = input.find("{{c", searchPos);
    if (openPos == std::string::npos) break;
    const size_t sep1 = input.find("::", openPos + 3u);
    if (sep1 == std::string::npos) break;
    bool digitsOk = (sep1 > openPos + 3u);
    for (size_t i = openPos + 3u; i < sep1 && digitsOk; ++i) {
      if (input[i] < '0' || input[i] > '9') digitsOk = false;
    }
    if (!digitsOk) {
      searchPos = openPos + 3u;
      continue;
    }
    const size_t closePos = input.find("}}", sep1 + 2u);
    if (closePos == std::string::npos) break;

    const std::string inner = input.substr(sep1 + 2u, closePos - (sep1 + 2u));
    if (inner.empty()) {
      searchPos = closePos + 2u;
      continue;
    }
    std::string ans;
    std::string hint;
    const size_t hintSep = inner.find("::");
    if (hintSep != std::string::npos) {
      ans = inner.substr(0u, hintSep);
      hint = inner.substr(hintSep + 2u);
    } else {
      ans = inner;
    }
    if (ans.empty()) {
      searchPos = closePos + 2u;
      continue;
    }
    if (!res.hasCloze) {
      res.answerText = ans;
      res.clozeHint = hint;
    } else {
      res.answerText += " / ";
      res.answerText += ans;
      if (res.clozeHint.empty() && !hint.empty()) res.clozeHint = hint;
    }
    masked.append(input, cursor, openPos - cursor);
    if (hint.empty()) {
      masked += "[...]";
    } else {
      masked += '[';
      masked += hint;
      masked += ']';
    }
    cursor = closePos + 2u;
    searchPos = cursor;
    res.hasCloze = true;
    if (res.clozeCount < 255u) res.clozeCount = static_cast<uint8_t>(res.clozeCount + 1u);
  }
  if (res.hasCloze) {
    masked.append(input, cursor, input.size() - cursor);
    res.maskedPrompt = std::move(masked);
  }
  return res;
}

uint8_t computeReadinessScore(const ReadinessInputs& in) {
  if (in.totalCards == 0u) return 0u;
  const uint64_t reviews = static_cast<uint64_t>(in.totalReps) + static_cast<uint64_t>(in.totalLapses);
  const uint64_t maturity =
      std::min<uint64_t>(50ULL, (static_cast<uint64_t>(in.masteredCards) * 50ULL) / static_cast<uint64_t>(in.totalCards));
  const uint64_t accuracy =
      reviews > 0ULL ? std::min<uint64_t>(35ULL, (static_cast<uint64_t>(in.totalReps) * 35ULL) / reviews) : 0ULL;
  const uint64_t streakPts =
      std::min<uint64_t>(15ULL, static_cast<uint64_t>(in.streakDays) * 2ULL + (reviews > 0ULL ? 1ULL : 0ULL));
  return static_cast<uint8_t>(std::min<uint64_t>(100ULL, maturity + accuracy + streakPts));
}

void filterWeakCardIndices(const std::vector<uint32_t>& cardIds, const ReviewStore& store,
                           std::vector<uint32_t>& outIndices) {
  outIndices.clear();
  for (size_t i = 0; i < cardIds.size(); ++i) {
    const CardSchedule* sched = store.find(cardIds[i]);
    if (sched == nullptr || !isStudied(*sched)) continue;
    if (sched->lapses > 0u || sched->lastGrade <= GRADE_HARD) {
      outIndices.push_back(static_cast<uint32_t>(i));
    }
  }
}

void ExamSession::start(uint32_t qCount, uint32_t limitSec, uint32_t startSec) {
  totalQuestions_ = qCount;
  answered_ = 0u;
  correct_ = 0u;
  limitSec_ = limitSec;
  startSec_ = startSec;
  endSec_ = startSec;
  finished_ = false;
  missed_.clear();
}

void ExamSession::recordAnswer(uint32_t cardIndex, bool isCorrect) {
  if (finished_ || (totalQuestions_ > 0u && answered_ >= totalQuestions_)) return;
  ++answered_;
  if (isCorrect) {
    ++correct_;
  } else {
    if (std::find(missed_.begin(), missed_.end(), cardIndex) == missed_.end()) {
      missed_.push_back(cardIndex);
    }
  }
}

void ExamSession::finish(uint32_t endSec) {
  finished_ = true;
  endSec_ = endSec >= startSec_ ? endSec : startSec_;
}

uint32_t ExamSession::elapsedSeconds(uint32_t nowSec) const {
  const uint32_t ref = finished_ ? endSec_ : nowSec;
  return ref >= startSec_ ? (ref - startSec_) : 0u;
}

uint32_t ExamSession::remainingSeconds(uint32_t nowSec) const {
  const uint32_t el = elapsedSeconds(nowSec);
  return el < limitSec_ ? (limitSec_ - el) : 0u;
}

bool ExamSession::isExpired(uint32_t nowSec) const { return limitSec_ > 0u && elapsedSeconds(nowSec) >= limitSec_; }

uint32_t ExamSession::avgSecPerQuestion(uint32_t nowSec) const {
  if (answered_ == 0u) return 0u;
  return elapsedSeconds(nowSec) / answered_;
}

uint8_t ExamSession::scorePercent() const {
  const uint32_t denom = totalQuestions_ > 0u ? totalQuestions_ : answered_;
  if (denom == 0u) return 0u;
  return static_cast<uint8_t>(
      std::min<uint64_t>(100ULL, (static_cast<uint64_t>(correct_) * 100ULL) / static_cast<uint64_t>(denom)));
}

}  // namespace inkcards
