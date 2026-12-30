// SM-2 spaced-repetition scheduling using deterministic fixed-point integer math
// (zero soft-float double bloat on ESP32-S3, strict bounds, saturating dueDay).
#pragma once

#include <cstdint>

#include "InkCardsFormat.h"

namespace inkcards {

struct CardSchedule {
  uint16_t intervalDays = 0;
  uint16_t easinessMilli = 2500;
  uint8_t reps = 0;
  uint8_t lapses = 0;
  uint32_t dueDay = 0;
  uint8_t lastGrade = GRADE_GOOD;
};

constexpr uint16_t kMinEasinessMilli = 1300u;
constexpr uint16_t kDefaultEasinessMilli = 2500u;
constexpr uint16_t kMaxEasinessMilli = 5000u;

CardSchedule sm2Apply(const CardSchedule& prev, Grade grade, uint32_t todayDay);

// True only for a card that has actually been reviewed (reps > 0 or lapses > 0) and is due.
// Prevents flagged-but-unstudied records (reps == 0, lapses == 0, dueDay == 0) from masquerading as due.
inline bool isStudied(const CardSchedule& s) { return s.reps > 0u || s.lapses > 0u; }
inline bool isDue(const CardSchedule& s, uint32_t todayDay) { return isStudied(s) && s.dueDay <= todayDay; }

}  // namespace inkcards
