#include "ReviewState.h"

#include <cstddef>

#include "InkCardsFormat.h"
#include "InkCardsSerialization.h"

namespace inkcards {

namespace {

class CrcWriter final : public ByteWriter {
 public:
  explicit CrcWriter(ByteWriter& inner) : inner_(inner) {}
  size_t write(const void* src, size_t n) override {
    const size_t done = inner_.write(src, n);
    if (done > 0) crc_ = crc32Update(crc_, src, done);
    return done;
  }
  uint32_t finalizedCrc() const { return crc32Finalize(crc_); }

 private:
  ByteWriter& inner_;
  uint32_t crc_ = 0xFFFFFFFFu;
};

bool computeStreamCrc(ByteReader& r, uint32_t payloadLen, uint32_t& outCrc) {
  if (!r.seek(0)) return false;
  uint8_t buf[64];
  uint32_t remaining = payloadLen;
  uint32_t crc = 0xFFFFFFFFu;
  while (remaining > 0) {
    const size_t want = remaining < sizeof(buf) ? static_cast<size_t>(remaining) : sizeof(buf);
    const size_t got = r.read(buf, want);
    if (got == 0) return false;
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
  if (sz < 24u) return false;
  if (!r.seek(0)) return false;

  uint8_t magic[4];
  if (r.read(magic, 4) != 4) return false;
  for (int i = 0; i < 4; ++i) {
    if (magic[i] != kRevMagic[i]) return false;
  }
  uint8_t version = 0;
  if (!readU8(r, version) || version != kRevVersion) return false;

  const uint32_t payloadLen = sz - 4u;
  uint32_t actualCrc = 0;
  if (!computeStreamCrc(r, payloadLen, actualCrc)) return false;

  if (!r.seek(payloadLen)) return false;
  uint32_t storedCrc = 0;
  if (!readU32(r, storedCrc)) return false;
  return actualCrc == storedCrc;
}

bool ReviewStore::load(ByteReader& r) {
  reset();
  const uint32_t sz = r.size();
  if (sz < 20u || !r.seek(0)) return false;

  uint8_t magic[4];
  if (r.read(magic, 4) != 4) return false;
  for (int i = 0; i < 4; ++i) {
    if (magic[i] != kRevMagic[i]) return false;
  }

  uint8_t version = 0;
  uint8_t reserved = 0;
  if (!readU8(r, version)) return false;
  if (version != kRevVersion && version != kRevVersionLegacy) return false;
  const bool hasCrc = (version == kRevVersion);
  if (hasCrc && sz < 24u) return false;

  const uint32_t payloadEnd = hasCrc ? (sz - 4u) : sz;
  if (hasCrc) {
    uint32_t actualCrc = 0;
    if (!computeStreamCrc(r, payloadEnd, actualCrc)) return false;
    if (!r.seek(payloadEnd)) return false;
    uint32_t storedCrc = 0;
    if (!readU32(r, storedCrc) || actualCrc != storedCrc) return false;
    if (!r.seek(5)) return false;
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
  if (pos > payloadEnd || count > (payloadEnd - pos) / 16u) return false;
  if (pos + count * 16u != payloadEnd) return false;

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
    rec.sched.reps = reps;
    rec.sched.lapses = lapses;
    rec.sched.lastGrade = lastGrade;
    rec.flags = hasCrc ? flags : 0u;
    if (i > 0 && rec.cardId <= prevId) return false;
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
  CrcWriter cw(w);
  if (cw.write(kRevMagic, 4) != 4) return false;
  if (!writeU8(cw, kRevVersion)) return false;
  if (!writeU8(cw, 0)) return false;
  if (!writeU16(cw, newIntroduced)) return false;
  if (!writeU32(cw, lastReviewDay)) return false;
  if (!writeU32(cw, streakDays)) return false;
  if (!writeU32(cw, static_cast<uint32_t>(records_.size()))) return false;

  for (const auto& rec : records_) {
    if (!writeU32(cw, rec.cardId)) return false;
    if (!writeU32(cw, rec.sched.dueDay)) return false;
    if (!writeU16(cw, rec.sched.intervalDays)) return false;
    if (!writeU16(cw, rec.sched.easinessMilli)) return false;
    if (!writeU8(cw, rec.sched.reps)) return false;
    if (!writeU8(cw, rec.sched.lapses)) return false;
    if (!writeU8(cw, rec.sched.lastGrade)) return false;
    if (!writeU8(cw, rec.flags)) return false;
  }
  return writeU32(w, cw.finalizedCrc());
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

uint32_t ReviewStore::dueCount(uint32_t todayDay) const {
  uint32_t n = 0;
  for (const auto& rec : records_) {
    if (isDue(rec.sched, todayDay)) ++n;
  }
  return n;
}

}  // namespace inkcards
