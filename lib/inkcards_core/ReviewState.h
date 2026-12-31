// In-memory model of a deck's review state (.rev file), INKR v2 with CRC32 trailer + legacy v1 read.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "ByteStream.h"
#include "Sm2.h"

namespace inkcards {

struct ReviewRecord {
  uint32_t cardId = 0;
  CardSchedule sched;
  uint8_t flags = 0;
};

class ReviewStore {
 public:
  uint16_t newIntroduced = 0;
  uint32_t lastReviewDay = 0;
  uint32_t streakDays = 0;

  void reset();

  static constexpr size_t expectedSerializedSize(size_t count) { return 20u + count * 16u + 4u; }
  static bool verifyCrc(ByteReader& r);

  bool load(ByteReader& r);
  static bool loadWithBackup(ByteReader& primary, ByteReader* backup, ReviewStore& out, bool& usedBackup);
  bool save(ByteWriter& w) const;

  const CardSchedule* find(uint32_t cardId) const;
  void upsert(uint32_t cardId, const CardSchedule& sched);
  void eraseRecord(uint32_t cardId);

  bool isFlagged(uint32_t cardId) const;
  void setFlagged(uint32_t cardId, bool flagged);
  uint32_t flaggedCount() const;

  bool isSuspended(uint32_t cardId) const;
  void setSuspended(uint32_t cardId, bool suspended);
  uint32_t suspendedCount() const;
  uint32_t unsuspendAll();
  static constexpr bool isLeech(const CardSchedule& s) { return s.lapses >= kLeechLapseThreshold; }

  size_t recordCount() const { return records_.size(); }
  const std::vector<ReviewRecord>& records() const { return records_; }

  uint32_t dueCount(uint32_t todayDay) const;

 private:
  std::vector<ReviewRecord> records_;  // sorted ascending by cardId
  size_t lowerBound(uint32_t cardId) const;
};

}  // namespace inkcards
