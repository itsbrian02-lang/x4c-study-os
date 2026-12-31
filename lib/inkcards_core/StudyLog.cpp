#include "StudyLog.h"

#include <algorithm>
#include <cstring>

#include "InkCardsSerialization.h"

namespace inkcards {

namespace {

uint32_t satAddU32(uint32_t a, uint32_t b) {
  return (a > 0xFFFFFFFFu - b) ? 0xFFFFFFFFu : (a + b);
}

uint16_t satIncU16(uint16_t v) {
  return (v < 0xFFFFu) ? static_cast<uint16_t>(v + 1u) : uint16_t{0xFFFFu};
}

void shiftWindowLeft(uint16_t arr[30], uint32_t delta) {
  if (delta == 0u) return;
  if (delta >= 30u) {
    for (size_t i = 0u; i < 30u; ++i) arr[i] = 0u;
    return;
  }
  const size_t shift = static_cast<size_t>(delta);
  for (size_t i = 0u; i + shift < 30u; ++i) {
    arr[i] = arr[i + shift];
  }
  for (size_t i = 30u - shift; i < 30u; ++i) {
    arr[i] = 0u;
  }
}

bool readAndVerify(ByteReader& r, uint8_t buf[kStudyLogTotalSize]) {
  if (r.size() != static_cast<uint32_t>(kStudyLogTotalSize) || !r.seek(0u)) return false;
  if (r.read(buf, kStudyLogTotalSize) != kStudyLogTotalSize) return false;
  if (std::memcmp(buf, kStudyLogMagic, 4u) != 0) return false;
  if (buf[4] != kStudyLogVersion) return false;
  const uint32_t actualCrc = crc32Bytes(buf, kStudyLogPayloadSize);
  const uint32_t storedCrc = readU32Le(&buf[kStudyLogPayloadSize]);
  return actualCrc == storedCrc;
}

}  // namespace

void StudyLog::reset() {
  lastStudyDay = 0u;
  totalReviews = 0u;
  totalStudySeconds = 0u;
  streakDays = 0u;
  bestStreakDays = 0u;
  for (size_t i = 0u; i < 4u; ++i) gradeCounts[i] = 0u;
  for (size_t i = 0u; i < 30u; ++i) {
    reviewsPerDay30[i] = 0u;
    studyMinsPerDay30[i] = 0u;
  }
  todayStudySeconds = 0u;
}

void StudyLog::rolloverToDay(uint32_t todayDay) {
  if (todayDay == 0u || lastStudyDay == 0u || todayDay <= lastStudyDay) return;
  const bool jumpedFromUnsetRtc = (lastStudyDay < 10000u && todayDay >= 10000u);
  const uint32_t delta = todayDay - lastStudyDay;
  shiftWindowLeft(reviewsPerDay30, delta);
  shiftWindowLeft(studyMinsPerDay30, delta);
  todayStudySeconds = 0u;
  if (!jumpedFromUnsetRtc && delta > 1u) {
    streakDays = 0u;
  }
  lastStudyDay = todayDay;
}

void StudyLog::recordReview(uint32_t todayDay, Grade grade, uint32_t elapsedSeconds) {
  const uint32_t clampedSec = std::min<uint32_t>(elapsedSeconds, kStudyLogMaxCardSeconds);

  if (todayDay > 0u) {
    if (lastStudyDay == 0u) {
      lastStudyDay = todayDay;
      streakDays = 1u;
      if (bestStreakDays < 1u) bestStreakDays = 1u;
    } else if (todayDay > lastStudyDay) {
      const bool jumpedFromUnsetRtc = (lastStudyDay < 10000u && todayDay >= 10000u);
      const uint32_t delta = todayDay - lastStudyDay;
      shiftWindowLeft(reviewsPerDay30, delta);
      shiftWindowLeft(studyMinsPerDay30, delta);
      todayStudySeconds = 0u;
      if (jumpedFromUnsetRtc) {
        if (streakDays == 0u) streakDays = 1u;
      } else if (delta == 1u) {
        streakDays = satAddU32(streakDays, 1u);
      } else {
        streakDays = 1u;
      }
      if (streakDays > bestStreakDays) bestStreakDays = streakDays;
      lastStudyDay = todayDay;
    } else if (todayDay == lastStudyDay && streakDays == 0u) {
      streakDays = 1u;
      if (bestStreakDays < 1u) bestStreakDays = 1u;
    }
  }

  totalReviews = satAddU32(totalReviews, 1u);
  const unsigned gRaw = static_cast<unsigned>(grade);
  const size_t gIdx = (gRaw < 4u) ? static_cast<size_t>(gRaw) : 2u;
  gradeCounts[gIdx] = satAddU32(gradeCounts[gIdx], 1u);
  reviewsPerDay30[29] = satIncU16(reviewsPerDay30[29]);

  totalStudySeconds = satAddU32(totalStudySeconds, clampedSec);
  todayStudySeconds = satAddU32(todayStudySeconds, clampedSec);
  const uint32_t todayMins = todayStudySeconds / 60u;
  studyMinsPerDay30[29] = static_cast<uint16_t>(std::min<uint32_t>(todayMins, 0xFFFFu));
}

uint32_t StudyLog::reviewsLast7Days() const {
  uint32_t sum = 0u;
  for (size_t i = 23u; i < 30u; ++i) sum = satAddU32(sum, reviewsPerDay30[i]);
  return sum;
}

uint32_t StudyLog::reviewsLast30Days() const {
  uint32_t sum = 0u;
  for (size_t i = 0u; i < 30u; ++i) sum = satAddU32(sum, reviewsPerDay30[i]);
  return sum;
}

uint32_t StudyLog::studyMinutesLast30Days() const {
  uint32_t sum = 0u;
  for (size_t i = 0u; i < 30u; ++i) sum = satAddU32(sum, studyMinsPerDay30[i]);
  return sum;
}

uint8_t StudyLog::retentionPercent() const {
  if (totalReviews == 0u) return 0u;
  const uint64_t passed = static_cast<uint64_t>(gradeCounts[1]) +
                          static_cast<uint64_t>(gradeCounts[2]) +
                          static_cast<uint64_t>(gradeCounts[3]);
  const uint64_t pct = (passed * 100ULL) / static_cast<uint64_t>(totalReviews);
  return static_cast<uint8_t>(std::min<uint64_t>(pct, 100ULL));
}

bool StudyLog::verifyCrc(ByteReader& r) {
  uint8_t buf[kStudyLogTotalSize] = {};
  return readAndVerify(r, buf);
}

bool StudyLog::load(ByteReader& r) {
  reset();
  uint8_t buf[kStudyLogTotalSize] = {};
  if (!readAndVerify(r, buf)) return false;

  lastStudyDay = readU32Le(&buf[8]);
  totalReviews = readU32Le(&buf[12]);
  totalStudySeconds = readU32Le(&buf[16]);
  streakDays = readU32Le(&buf[20]);
  bestStreakDays = readU32Le(&buf[24]);
  for (size_t i = 0u; i < 4u; ++i) {
    gradeCounts[i] = readU32Le(&buf[28u + i * 4u]);
  }
  for (size_t i = 0u; i < 30u; ++i) {
    reviewsPerDay30[i] = readU16Le(&buf[44u + i * 2u]);
  }
  for (size_t i = 0u; i < 30u; ++i) {
    studyMinsPerDay30[i] = readU16Le(&buf[104u + i * 2u]);
  }
  todayStudySeconds = readU32Le(&buf[164]);
  if (bestStreakDays < streakDays) bestStreakDays = streakDays;
  return true;
}

bool StudyLog::loadWithBackup(ByteReader& primary, ByteReader* backup, StudyLog& out, bool& usedBackup) {
  usedBackup = false;
  if (out.load(primary)) return true;
  if (backup != nullptr && out.load(*backup)) {
    usedBackup = true;
    return true;
  }
  out.reset();
  return false;
}

bool StudyLog::save(ByteWriter& w) const {
  uint8_t buf[kStudyLogTotalSize] = {};
  std::memcpy(&buf[0], kStudyLogMagic, 4u);
  buf[4] = kStudyLogVersion;
  writeU32Le(&buf[8], lastStudyDay);
  writeU32Le(&buf[12], totalReviews);
  writeU32Le(&buf[16], totalStudySeconds);
  writeU32Le(&buf[20], streakDays);
  writeU32Le(&buf[24], bestStreakDays);
  for (size_t i = 0u; i < 4u; ++i) {
    writeU32Le(&buf[28u + i * 4u], gradeCounts[i]);
  }
  for (size_t i = 0u; i < 30u; ++i) {
    writeU16Le(&buf[44u + i * 2u], reviewsPerDay30[i]);
  }
  for (size_t i = 0u; i < 30u; ++i) {
    writeU16Le(&buf[104u + i * 2u], studyMinsPerDay30[i]);
  }
  writeU32Le(&buf[164], todayStudySeconds);
  writeU32Le(&buf[168], 0u);
  const uint32_t crc = crc32Bytes(buf, kStudyLogPayloadSize);
  writeU32Le(&buf[kStudyLogPayloadSize], crc);
  return w.write(buf, sizeof(buf)) == sizeof(buf);
}

}  // namespace inkcards
