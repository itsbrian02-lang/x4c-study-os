#include "Sm2.h"

namespace inkcards {

CardSchedule sm2Apply(const CardSchedule& prev, Grade grade, uint32_t todayDay) {
  CardSchedule next = prev;

  // Exact integer SM-2 easiness delta (in thousandths):
  //   q = 5 (Easy):  +0.100  (+100)
  //   q = 4 (Good):   0.000  (   0)
  //   q = 3 (Hard):  -0.140  (-140)
  //   q = 1 (Again): -0.540  (-540)
  int32_t efDelta = 0;
  bool lapsed = false;
  switch (grade) {
    case GRADE_AGAIN:
      efDelta = -540;
      lapsed = true;
      break;
    case GRADE_HARD:
      efDelta = -140;
      break;
    case GRADE_GOOD:
      efDelta = 0;
      break;
    case GRADE_EASY:
      efDelta = 100;
      break;
  }

  int32_t efMilli = static_cast<int32_t>(prev.easinessMilli) + efDelta;
  if (efMilli < static_cast<int32_t>(kMinEasinessMilli)) efMilli = static_cast<int32_t>(kMinEasinessMilli);
  if (efMilli > static_cast<int32_t>(kMaxEasinessMilli)) efMilli = static_cast<int32_t>(kMaxEasinessMilli);
  next.easinessMilli = static_cast<uint16_t>(efMilli);

  if (lapsed) {
    next.reps = 0u;
    next.intervalDays = 1u;
    if (next.lapses < 255u) next.lapses = static_cast<uint8_t>(next.lapses + 1u);
  } else {
    uint16_t interval = 1u;
    if (prev.reps == 0u) {
      switch (grade) {
        case GRADE_HARD: interval = 1u; break;
        case GRADE_GOOD: interval = 2u; break;
        case GRADE_EASY: interval = 4u; break;
        default: interval = 1u; break;
      }
    } else if (prev.reps == 1u) {
      switch (grade) {
        case GRADE_HARD: interval = 3u; break;
        case GRADE_GOOD: interval = 6u; break;
        case GRADE_EASY: interval = 8u; break;
        default: interval = 6u; break;
      }
    } else {
      uint64_t good =
          (static_cast<uint64_t>(prev.intervalDays) * static_cast<uint64_t>(next.easinessMilli) + 500ULL) / 1000ULL;
      if (good < 1ULL) good = 1ULL;
      if (good > 0xFFFFULL) good = 0xFFFFULL;
      if (grade == GRADE_HARD) {
        uint64_t hard = (static_cast<uint64_t>(prev.intervalDays) * 1200ULL + 500ULL) / 1000ULL;
        const uint64_t minHard = static_cast<uint64_t>(prev.intervalDays) + 1ULL;
        if (hard < minHard) hard = minHard;
        if (hard > good) hard = good;
        interval = static_cast<uint16_t>(hard);
      } else if (grade == GRADE_EASY) {
        uint64_t easy = (good * 1300ULL + 500ULL) / 1000ULL;
        if (easy < good + 1ULL && good < 0xFFFFULL) easy = good + 1ULL;
        if (easy > 0xFFFFULL) easy = 0xFFFFULL;
        interval = static_cast<uint16_t>(easy);
      } else {
        interval = static_cast<uint16_t>(good);
      }
    }
    next.intervalDays = interval;
    if (next.reps < 255u) next.reps = static_cast<uint8_t>(next.reps + 1u);
  }

  constexpr uint32_t kMaxU32 = 0xFFFFFFFFu;
  next.dueDay = (next.intervalDays > kMaxU32 - todayDay) ? kMaxU32 : (todayDay + next.intervalDays);
  next.lastGrade = static_cast<uint8_t>(grade);
  return next;
}

void sm2PreviewIntervals(const CardSchedule& prev, uint16_t outDays[4]) {
  outDays[0] = sm2Apply(prev, GRADE_AGAIN, 1u).intervalDays;
  outDays[1] = sm2Apply(prev, GRADE_HARD, 1u).intervalDays;
  outDays[2] = sm2Apply(prev, GRADE_GOOD, 1u).intervalDays;
  outDays[3] = sm2Apply(prev, GRADE_EASY, 1u).intervalDays;
}

std::string formatIntervalCompact(uint16_t days) {
  if (days < 14u) return std::to_string(static_cast<unsigned>(days)) + "d";
  if (days < 60u) return std::to_string(static_cast<unsigned>((days + 3u) / 7u)) + "w";
  if (days < 365u) return std::to_string(static_cast<unsigned>((days + 15u) / 30u)) + "mo";
  return std::to_string(static_cast<unsigned>((days + 182u) / 365u)) + "y";
}

}  // namespace inkcards
