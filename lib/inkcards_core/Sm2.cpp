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
      interval = 6u;
    } else {
      uint64_t grown = (static_cast<uint64_t>(prev.intervalDays) * static_cast<uint64_t>(next.easinessMilli) + 500ULL) / 1000ULL;
      if (grown < 1ULL) grown = 1ULL;
      if (grown > 0xFFFFULL) grown = 0xFFFFULL;
      interval = static_cast<uint16_t>(grown);
    }
    next.intervalDays = interval;
    if (next.reps < 255u) next.reps = static_cast<uint8_t>(next.reps + 1u);
  }

  constexpr uint32_t kMaxU32 = 0xFFFFFFFFu;
  next.dueDay = (next.intervalDays > kMaxU32 - todayDay) ? kMaxU32 : (todayDay + next.intervalDays);
  next.lastGrade = static_cast<uint8_t>(grade);
  return next;
}

}  // namespace inkcards
