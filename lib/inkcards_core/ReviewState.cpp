#include "ReviewState.h"

#include <cstddef>
#include <cstring>

#include "InkCardsFormat.h"
#include "InkCardsSerialization.h"

namespace inkcards {

namespace {

constexpr uint32_t kRevHeaderSize = 20u;
constexpr uint32_t kRevRecordSize = 16u;
constexpr uint32_t kRevCrcSize = 4u;

bool computeStreamCrc(ByteReader& r, uint32_t payloadLen, uint32_t& outCrc) {
  if (!r.seek(0u)) return false;
  uint8_t buf[64];
  uint32_t remaining = payloadLen;
  uint32_t crc = 0xFFFFFFFFu;
  while (remaining > 0u) {
    const size_t want = remaining < sizeof(buf) ? static_cast<size_t>(remaining) : sizeof(buf);
    const size_t got = r.read(buf, want);
    if (got == 0u) return false;
    crc = crc32Update(crc, buf, got);
    remaining -= static_cast<uint32_t>(got);
  }
  outCrc = crc32Finalize(crc);
  return true;
}

}  // namespace

void ReviewStore::reset() {
  newIntroduced = 0;
  lastReviewDay = 0;
  streakDays = 0;
  records_.clear();
}

bool ReviewStore::verifyCrc(ByteReader& r) {
  const uint32_t sz = r.size();
  if (sz < kRevHeaderSize + kRevCrcSize || !r.seek(0u)) return false;

  uint8_t magic[4];
  if (r.read(magic, 4u) != 4u) return false;
  for (int i = 0; i < 4; ++i) {
    if (magic[i] != kRevMagic[i]) return false;
  }
  uint8_t version = 0;
  if (!readU8(r, version) || version != kRevVersion) return false;
  if (!r.seek(16u)) return false;
  uint32_t count = 0u;
  if (!readU32(r, count)) return false;

  const uint32_t payloadLen = sz - kRevCrcSize;
  if (count > (payloadLen - kRevHeaderSize) / kRevRecordSize) return false;
  if (kRevHeaderSize + count * kRevRecordSize != payloadLen) return false;

  uint32_t actualCrc = 0u;
  if (!computeStreamCrc(r, payloadLen, actualCrc)) return false;

  if (!r.seek(payloadLen)) return false;
  uint32_t storedCrc = 0u;
  if (!readU32(r, storedCrc)) return false;
  return actualCrc == storedCrc;
}

bool ReviewStore::load(ByteReader& r) {
  reset();
  const uint32_t sz = r.size();
  if (sz < kRevHeaderSize || !r.seek(0u)) return false;

  uint8_t magic[4];
  if (r.read(magic, 4u) != 4u) return false;
  for (int i = 0; i < 4; ++i) {
    if (magic[i] != kRevMagic[i]) return false;
  }

  uint8_t version = 0;
  uint8_t reserved = 0;
  if (!readU8(r, version)) return false;
  if (version != kRevVersion && version != kRevVersionLegacy) return false;
  const bool hasCrc = (version == kRevVersion);
  if (hasCrc && sz < kRevHeaderSize + kRevCrcSize) return false;

  const uint32_t payloadEnd = hasCrc ? (sz - kRevCrcSize) : sz;
  if (hasCrc) {
    uint32_t actualCrc = 0u;
    if (!computeStreamCrc(r, payloadEnd, actualCrc)) return false;
    if (!r.seek(payloadEnd)) return false;
    uint32_t storedCrc = 0u;
    if (!readU32(r, storedCrc) || actualCrc != storedCrc) return false;
    if (!r.seek(5u)) return false;
  }

  uint16_t parsedNew = 0;
  uint32_t parsedLastDay = 0;
  uint32_t parsedStreak = 0;
  uint32_t count = 0;
  if (!readU8(r, reserved)) return false;
  if (!readU16(r, parsedNew)) return false;
  if (!readU32(r, parsedLastDay)) return false;
  if (!readU32(r, parsedStreak)) return false;
  if (!readU32(r, count)) return false;

  const uint32_t pos = r.position();
  if (pos > payloadEnd || count > (payloadEnd - pos) / kRevRecordSize) return false;
  if (pos + count * kRevRecordSize != payloadEnd) return false;

  std::vector<ReviewRecord> parsedRecords;
  parsedRecords.reserve(count);
  uint32_t prevId = 0;
  for (uint32_t i = 0; i < count; ++i) {
    ReviewRecord rec;
    uint8_t reps = 0;
    uint8_t lapses = 0;
    uint8_t lastGrade = 0;
    uint8_t flags = 0;
    if (!readU32(r, rec.cardId)) return false;
    if (!readU32(r, rec.sched.dueDay)) return false;
    if (!readU16(r, rec.sched.intervalDays)) return false;
    if (!readU16(r, rec.sched.easinessMilli)) return false;
    if (!readU8(r, reps)) return false;
    if (!readU8(r, lapses)) return false;
    if (!readU8(r, lastGrade)) return false;
    if (!readU8(r, flags)) return false;
    if (rec.sched.easinessMilli < kMinEasinessMilli) rec.sched.easinessMilli = kMinEasinessMilli;
    if (rec.sched.easinessMilli > kMaxEasinessMilli) rec.sched.easinessMilli = kMaxEasinessMilli;
    rec.sched.reps = reps;
    rec.sched.lapses = lapses;
    rec.sched.lastGrade = lastGrade <= static_cast<uint8_t>(GRADE_EASY) ? lastGrade : static_cast<uint8_t>(GRADE_GOOD);
    rec.flags = hasCrc ? flags : 0u;
    if (i > 0u && rec.cardId <= prevId) return false;
    prevId = rec.cardId;
    parsedRecords.push_back(rec);
  }

  newIntroduced = parsedNew;
  lastReviewDay = parsedLastDay;
  streakDays = parsedStreak;
  records_ = std::move(parsedRecords);
  return true;
}

bool ReviewStore::loadWithBackup(ByteReader& primary, ByteReader* backup, ReviewStore& out, bool& usedBackup) {
  usedBackup = false;
  if (out.load(primary)) return true;
  if (backup != nullptr && out.load(*backup)) {
    usedBackup = true;
    return true;
  }
  out.reset();
  return false;
}

bool ReviewStore::save(ByteWriter& w) const {
  if (records_.size() > 0xFFFFFFFFULL) return false;
  uint8_t chunk[256] = {};
  size_t pos = 0u;
  uint32_t crc = 0xFFFFFFFFu;
  auto flush = [&]() -> bool {
    if (pos == 0u) return true;
    const size_t done = w.write(chunk, pos);
    if (done != pos) return false;
    crc = crc32Update(crc, chunk, pos);
    pos = 0u;
    return true;
  };

  // Header: 20 bytes
  std::memcpy(&chunk[0], kRevMagic, 4u);
  chunk[4] = kRevVersion;
  chunk[5] = 0u;
  writeU16Le(&chunk[6], newIntroduced);
  writeU32Le(&chunk[8], lastReviewDay);
  writeU32Le(&chunk[12], streakDays);
  writeU32Le(&chunk[16], static_cast<uint32_t>(records_.size()));
  pos = kRevHeaderSize;

  for (const auto& rec : records_) {
    if (pos + kRevRecordSize > sizeof(chunk)) {
      if (!flush()) return false;
      pos = 0u;
    }
    writeU32Le(&chunk[pos + 0u], rec.cardId);
    writeU32Le(&chunk[pos + 4u], rec.sched.dueDay);
    writeU16Le(&chunk[pos + 8u], rec.sched.intervalDays);
    writeU16Le(&chunk[pos + 10u], rec.sched.easinessMilli);
    chunk[pos + 12u] = rec.sched.reps;
    chunk[pos + 13u] = rec.sched.lapses;
    chunk[pos + 14u] = rec.sched.lastGrade;
    chunk[pos + 15u] = rec.flags;
    pos += kRevRecordSize;
  }
  if (!flush()) return false;

  uint8_t crcBuf[4];
  writeU32Le(crcBuf, crc32Finalize(crc));
  return w.write(crcBuf, sizeof(crcBuf)) == sizeof(crcBuf);
}

size_t ReviewStore::lowerBound(uint32_t cardId) const {
  size_t lo = 0;
  size_t hi = records_.size();
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (records_[mid].cardId < cardId) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

const CardSchedule* ReviewStore::find(uint32_t cardId) const {
  const size_t i = lowerBound(cardId);
  if (i < records_.size() && records_[i].cardId == cardId) return &records_[i].sched;
  return nullptr;
}

void ReviewStore::upsert(uint32_t cardId, const CardSchedule& sched) {
  const size_t i = lowerBound(cardId);
  if (i < records_.size() && records_[i].cardId == cardId) {
    records_[i].sched = sched;
  } else {
    records_.insert(records_.begin() + static_cast<std::ptrdiff_t>(i), ReviewRecord{cardId, sched, 0});
  }
}

void ReviewStore::eraseRecord(uint32_t cardId) {
  const size_t i = lowerBound(cardId);
  if (i < records_.size() && records_[i].cardId == cardId) {
    records_.erase(records_.begin() + static_cast<std::ptrdiff_t>(i));
  }
}

bool ReviewStore::isFlagged(uint32_t cardId) const {
  const size_t i = lowerBound(cardId);
  if (i < records_.size() && records_[i].cardId == cardId) {
    return (records_[i].flags & kRevFlagFlagged) != 0u;
  }
  return false;
}

void ReviewStore::setFlagged(uint32_t cardId, bool flagged) {
  const size_t i = lowerBound(cardId);
  if (i < records_.size() && records_[i].cardId == cardId) {
    if (flagged) {
      records_[i].flags = static_cast<uint8_t>(records_[i].flags | kRevFlagFlagged);
    } else {
      records_[i].flags = static_cast<uint8_t>(records_[i].flags & static_cast<uint8_t>(~kRevFlagFlagged));
      if (!isStudied(records_[i].sched) && records_[i].flags == 0u) {
        records_.erase(records_.begin() + static_cast<std::ptrdiff_t>(i));
      }
    }
  } else if (flagged) {
    records_.insert(records_.begin() + static_cast<std::ptrdiff_t>(i),
                    ReviewRecord{cardId, CardSchedule{}, kRevFlagFlagged});
  }
}

uint32_t ReviewStore::flaggedCount() const {
  uint32_t n = 0;
  for (const auto& rec : records_) {
    if ((rec.flags & kRevFlagFlagged) != 0u) ++n;
  }
  return n;
}

bool ReviewStore::isSuspended(uint32_t cardId) const {
  const size_t i = lowerBound(cardId);
  if (i < records_.size() && records_[i].cardId == cardId) {
    return (records_[i].flags & kRevFlagSuspended) != 0u;
  }
  return false;
}

void ReviewStore::setSuspended(uint32_t cardId, bool suspended) {
  const size_t i = lowerBound(cardId);
  if (i < records_.size() && records_[i].cardId == cardId) {
    if (suspended) {
      records_[i].flags = static_cast<uint8_t>(records_[i].flags | kRevFlagSuspended);
    } else {
      records_[i].flags = static_cast<uint8_t>(records_[i].flags & static_cast<uint8_t>(~kRevFlagSuspended));
      if (!isStudied(records_[i].sched) && records_[i].flags == 0u) {
        records_.erase(records_.begin() + static_cast<std::ptrdiff_t>(i));
      }
    }
  } else if (suspended) {
    records_.insert(records_.begin() + static_cast<std::ptrdiff_t>(i),
                    ReviewRecord{cardId, CardSchedule{}, kRevFlagSuspended});
  }
}

uint32_t ReviewStore::suspendedCount() const {
  uint32_t n = 0u;
  for (const auto& rec : records_) {
    if ((rec.flags & kRevFlagSuspended) != 0u) ++n;
  }
  return n;
}

uint32_t ReviewStore::unsuspendAll() {
  uint32_t count = 0u;
  auto it = records_.begin();
  while (it != records_.end()) {
    if ((it->flags & kRevFlagSuspended) != 0u) {
      ++count;
      it->flags = static_cast<uint8_t>(it->flags & static_cast<uint8_t>(~kRevFlagSuspended));
      if (!isStudied(it->sched) && it->flags == 0u) {
        it = records_.erase(it);
        continue;
      }
    }
    ++it;
  }
  return count;
}

uint32_t ReviewStore::dueCount(uint32_t todayDay) const {
  uint32_t n = 0;
  for (const auto& rec : records_) {
    if ((rec.flags & kRevFlagSuspended) != 0u) continue;
    if (isDue(rec.sched, todayDay)) ++n;
  }
  return n;
}

}  // namespace inkcards
