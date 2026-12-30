#include "Sm2.h"

namespace inkcards {

namespace {

int qualityFor(Grade grade) {
  switch (grade) {
    case GRADE_AGAIN: return 1;
    case GRADE_HARD: return 3;
    case GRADE_GOOD: return 4;
    case GRADE_EASY: return 5;
  }
  return 4;
}

uint32_t roundu(double x) { return static_cast<uint32_t>(x + 0.5); }

}  // namespace

CardSchedule sm2Apply(const CardSchedule& prev, Grade grade, uint32_t todayDay) {
  CardSchedule next = prev;
  const int q = qualityFor(grade);

  double ef = static_cast<double>(prev.easinessMilli) / 1000.0;
  const double diff = static_cast<double>(5 - q);
  ef = ef + (0.1 - diff * (0.08 + diff * 0.02));
  if (ef < 1.3) ef = 1.3;
  next.easinessMilli = static_cast<uint16_t>(roundu(ef * 1000.0));

  if (q < 3) {
    next.reps = 0;
    next.intervalDays = 1;
    if (next.lapses < 255u) next.lapses = static_cast<uint8_t>(next.lapses + 1u);
  } else {
    uint16_t interval = 1;
    if (prev.reps == 0u) {
      switch (grade) {
        case GRADE_HARD: interval = 1; break;
        case GRADE_GOOD: interval = 2; break;
        case GRADE_EASY: interval = 4; break;
        default: interval = 1; break;
      }
    } else if (prev.reps == 1u) {
      interval = 6;
    } else {
      uint32_t grown = roundu(static_cast<double>(prev.intervalDays) * ef);
      if (grown < 1u) grown = 1u;
      if (grown > 0xFFFFu) grown = 0xFFFFu;
      interval = static_cast<uint16_t>(grown);
    }
    next.intervalDays = interval;
    if (next.reps < 255u) next.reps = static_cast<uint8_t>(next.reps + 1u);
  }

  next.dueDay = todayDay + next.intervalDays;
  next.lastGrade = static_cast<uint8_t>(grade);
  return next;
}

}  // namespace inkcards
