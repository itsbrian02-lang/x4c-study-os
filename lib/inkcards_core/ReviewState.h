// In-memory model of a deck's review state (.rev file), with load/save over the
// ByteReader/ByteWriter interfaces (INKR v2 with CRC32 trailer + legacy v1 read).
//
// Records are fixed 16-byte entries sorted ascending by cardId; byte 15 stores
// per-card flags (bit 0 = flagged/starred for cram mode).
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
  uint8_t flags = 0;  // kRevFlagFlagged etc.
};

class ReviewStore {
 public:
  uint16_t newIntroduced = 0;
  uint32_t lastReviewDay = 0;
  uint32_t streakDays = 0;

  void reset();

  // Exact serialized size in bytes for INKR v2 (header + 16*count + CRC32).
  static size_t expectedSerializedSize(size_t count) { return 20u + count * 16u + 4u; }

  // Verify magic, version, bounds, and IEEE CRC32 trailer of an INKR v2 stream.
  static bool verifyCrc(ByteReader& r);

  // Load INKR v2 (CRC32-checked) or legacy INKR v1. Leaves store empty on error.
  bool load(ByteReader& r);

  // Load primary; on failure, try backup (if non-null) and set usedBackup=true.
  static bool loadWithBackup(ByteReader& primary, ByteReader* backup, ReviewStore& out, bool& usedBackup);

  // Serialize INKR v2 payload followed by 4-byte little-endian IEEE CRC32.
  bool save(ByteWriter& w) const;

  const CardSchedule* find(uint32_t cardId) const;
  void upsert(uint32_t cardId, const CardSchedule& sched);

  bool isFlagged(uint32_t cardId) const;
  void setFlagged(uint32_t cardId, bool flagged);
  uint32_t flaggedCount() const;

  size_t recordCount() const { return records_.size(); }
  const std::vector<ReviewRecord>& records() const { return records_; }

  uint32_t dueCount(uint32_t todayDay) const;

 private:
  std::vector<ReviewRecord> records_;  // sorted ascending by cardId

  size_t lowerBound(uint32_t cardId) const;
};

}  // namespace inkcards
