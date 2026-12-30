// Day-number helper. The scheduler works in whole local days rather than
// timestamps so "due today" is an integer comparison and roughly-set device
// clocks do not cause intraday churn.
#pragma once

#include <cstdint>

#include "InkCardsFormat.h"

namespace inkcards {

inline uint32_t dayNumber(uint64_t unixSeconds, int32_t tzOffsetSeconds) {
  int64_t local = static_cast<int64_t>(unixSeconds) + static_cast<int64_t>(tzOffsetSeconds);
  if (local < 0) local = 0;
  return static_cast<uint32_t>(static_cast<uint64_t>(local) / static_cast<uint64_t>(kSecondsPerDay));
}

}  // namespace inkcards
