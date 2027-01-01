#include "YearCache.h"

#include <algorithm>
#include <cstring>

#include "InkCardsSerialization.h"
#include "TimeUtil.h"
#include "Utf8Util.h"

namespace inkcards {

namespace {

bool verifyYearStreamCrc(ByteReader& r, uint32_t& outCrc) {
  if (!r.seek(0u)) return false;
  uint8_t chunk[64] = {};
  uint32_t crc = 0xFFFFFFFFu;
  size_t remaining = kYearCachePayloadSize;
  while (remaining > 0u) {
    const size_t want = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
    if (r.read(chunk, want) != want) return false;
    crc = crc32Update(crc, chunk, want);
    remaining -= want;
  }
  uint32_t stored = 0u;
  if (!readU32(r, stored)) return false;
  outCrc = crc32Finalize(crc);
  return outCrc == stored;
}

}  // namespace

void YearCache::reset() { *this = YearCache{}; }

void YearCache::setTopBookTitle(const char* title) {
  if (title == topBookTitle) return;
  if (title == nullptr) {
    std::memset(topBookTitle, 0, sizeof(topBookTitle));
    return;
  }
  const size_t srcLen = std::strlen(title);
  const size_t copyLen = utf8SafePrefixLen(title, srcLen, kYearCacheTitleCap - 1u);
  std::memmove(topBookTitle, title, copyLen);
  std::memset(topBookTitle + copyLen, 0, sizeof(topBookTitle) - copyLen);
}

void YearCache::recomputeTotals() {
  uint32_t pSum = 0u;
  uint32_t mSum = 0u;
  uint8_t act = 0u;
  for (size_t i = 0u; i < 12u; ++i) {
    pSum += static_cast<uint32_t>(monthlyPages[i]);
    mSum += static_cast<uint32_t>(monthlyMinutes[i]);
    if (monthlyPages[i] > 0u || monthlyMinutes[i] > 0u) ++act;
  }
  totalPages = pSum;
  totalMinutes = mSum;
  activeMonths = act;
}

void YearCache::updateFromStats(uint16_t targetYear, const ReadingStats& stats, uint32_t updatedDay,
                                const char* topTitle, uint32_t topMins, uint32_t topHash) {
  if (year != 0u && year != targetYear) {
    reset();
  }
  year = targetYear;
  for (size_t i = 0u; i < 12u; ++i) {
    monthlyPages[i] = std::max(monthlyPages[i], stats.yearlyPages[i]);
    monthlyMinutes[i] = std::max(monthlyMinutes[i], stats.yearlyMinutes[i]);
  }
  recomputeTotals();
  if (stats.booksFinished > booksFinished) booksFinished = stats.booksFinished;
  if (stats.booksStarted > booksStarted) booksStarted = stats.booksStarted;
  const uint32_t bestCandidate = std::max(stats.bestStreakDays, stats.streakDays);
  const uint16_t bestU16 = static_cast<uint16_t>(std::min<uint32_t>(0xFFFFu, bestCandidate));
  if (bestU16 > bestStreakDays) bestStreakDays = bestU16;
  if (updatedDay > lastUpdatedDay) lastUpdatedDay = updatedDay;
  if (topTitle != nullptr && topTitle[0] != '\0' && (topMins >= topBookMinutes || topBookTitle[0] == '\0')) {
    setTopBookTitle(topTitle);
    topBookMinutes = topMins;
    topBookHash = topHash;
  }
}

int YearCache::peakMonthIndex() const {
  int best = -1;
  uint32_t bestM = 0u;
  uint32_t bestP = 0u;
  for (int i = 0; i < 12; ++i) {
    const uint32_t m = monthlyMinutes[static_cast<size_t>(i)];
    const uint32_t p = monthlyPages[static_cast<size_t>(i)];
    if (m == 0u && p == 0u) continue;
    if (best < 0 || m > bestM || (m == bestM && p > bestP)) {
      best = i;
      bestM = m;
      bestP = p;
    }
  }
  return best;
}

uint32_t YearCache::averageMinutesPerActiveMonth() const {
  if (activeMonths == 0u) return 0u;
  return totalMinutes / static_cast<uint32_t>(activeMonths);
}

const char* YearCache::monthShortName(int idx) {
  static constexpr const char* kNames[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                             "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
  if (idx < 0 || idx >= 12) return "---";
  return kNames[idx];
}

bool YearCache::isDecember(uint32_t epochDay) {
  if (epochDay < 10000u) return false;
  int y = 0;
  int m = 0;
  int d = 0;
  civilFromEpochDay(epochDay, y, m, d);
  return m == 12;
}

uint16_t YearCache::yearFromEpochDay(uint32_t epochDay) {
  if (epochDay < 10000u) return 0u;
  int y = 0;
  int m = 0;
  int d = 0;
  civilFromEpochDay(epochDay, y, m, d);
  if (y < 2020 || y > 9999) return 0u;
  return static_cast<uint16_t>(y);
}

bool YearCache::verifyCrc(ByteReader& r) {
  if (r.size() != kYearCacheTotalSize || !r.seek(0u)) return false;
  uint8_t hdr[5] = {};
  if (r.read(hdr, sizeof(hdr)) != sizeof(hdr)) return false;
  for (size_t i = 0u; i < 4u; ++i) {
    if (hdr[i] != kYearCacheMagic[i]) return false;
  }
  if (hdr[4] != kYearCacheVersion) return false;
  uint32_t computed = 0u;
  return verifyYearStreamCrc(r, computed);
}

bool YearCache::load(ByteReader& r) {
  reset();
  if (r.size() != kYearCacheTotalSize || !r.seek(0u)) return false;
  uint8_t hdr[5] = {};
  if (r.read(hdr, sizeof(hdr)) != sizeof(hdr)) return false;
  for (size_t i = 0u; i < 4u; ++i) {
    if (hdr[i] != kYearCacheMagic[i]) return false;
  }
  if (hdr[4] != kYearCacheVersion) return false;
  uint32_t computed = 0u;
  if (!verifyYearStreamCrc(r, computed)) return false;
  if (!r.seek(5u)) return false;

  if (!readU8(r, activeMonths) || !readU16(r, year) || !readU32(r, totalPages) || !readU32(r, totalMinutes) ||
      !readU16(r, booksFinished) || !readU16(r, bestStreakDays) || !readU32(r, lastUpdatedDay)) {
    reset();
    return false;
  }
  for (size_t i = 0u; i < 12u; ++i) {
    if (!readU16(r, monthlyPages[i])) {
      reset();
      return false;
    }
  }
  for (size_t i = 0u; i < 12u; ++i) {
    if (!readU16(r, monthlyMinutes[i])) {
      reset();
      return false;
    }
  }
  if (!readU32(r, topBookHash) || r.read(topBookTitle, kYearCacheTitleCap) != kYearCacheTitleCap) {
    reset();
    return false;
  }
  topBookTitle[kYearCacheTitleCap - 1u] = '\0';
  if (!readU32(r, topBookMinutes) || !readU16(r, booksStarted)) {
    reset();
    return false;
  }
  if (year < 2020u || year > 9999u) {
    reset();
    return false;
  }
  recomputeTotals();
  return true;
}

bool YearCache::loadWithBackup(ByteReader& primary, ByteReader* backup, YearCache& out, bool& usedBackup) {
  usedBackup = false;
  if (out.load(primary)) return true;
  if (backup != nullptr && out.load(*backup)) {
    usedBackup = true;
    return true;
  }
  out.reset();
  return false;
}

bool YearCache::save(ByteWriter& w) const {
  uint8_t buf[kYearCacheTotalSize] = {};
  for (size_t i = 0u; i < 4u; ++i) buf[i] = kYearCacheMagic[i];
  buf[4] = kYearCacheVersion;
  uint8_t act = 0u;
  uint32_t pSum = 0u;
  uint32_t mSum = 0u;
  for (size_t i = 0u; i < 12u; ++i) {
    pSum += static_cast<uint32_t>(monthlyPages[i]);
    mSum += static_cast<uint32_t>(monthlyMinutes[i]);
    if (monthlyPages[i] > 0u || monthlyMinutes[i] > 0u) ++act;
  }
  buf[5] = act;
  writeU16Le(&buf[6], year);
  writeU32Le(&buf[8], pSum);
  writeU32Le(&buf[12], mSum);
  writeU16Le(&buf[16], booksFinished);
  writeU16Le(&buf[18], bestStreakDays);
  writeU32Le(&buf[20], lastUpdatedDay);
  for (size_t i = 0u; i < 12u; ++i) {
    writeU16Le(&buf[24u + i * 2u], monthlyPages[i]);
    writeU16Le(&buf[48u + i * 2u], monthlyMinutes[i]);
  }
  writeU32Le(&buf[72], topBookHash);
  const size_t copyLen = utf8SafePrefixLen(topBookTitle, std::strlen(topBookTitle), kYearCacheTitleCap - 1u);
  if (copyLen > 0u) std::memcpy(&buf[76], topBookTitle, copyLen);
  writeU32Le(&buf[118], topBookMinutes);
  writeU16Le(&buf[122], booksStarted);
  const uint32_t crc = crc32Bytes(buf, kYearCachePayloadSize);
  writeU32Le(&buf[kYearCachePayloadSize], crc);
  return w.write(buf, sizeof(buf)) == sizeof(buf);
}

}  // namespace inkcards
