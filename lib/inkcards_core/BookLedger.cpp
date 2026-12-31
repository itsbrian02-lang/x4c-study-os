#include "BookLedger.h"

#include <algorithm>
#include <cstring>

#include "Fnv.h"
#include "InkCardsSerialization.h"
#include "Utf8Util.h"

namespace inkcards {

namespace {

std::string normalizeKey(const std::string& raw) {
  size_t a = 0u;
  size_t b = raw.size();
  while (a < b && (raw[a] == ' ' || raw[a] == '\t' || raw[a] == '\r' || raw[a] == '\n')) ++a;
  while (b > a && (raw[b - 1u] == ' ' || raw[b - 1u] == '\t' || raw[b - 1u] == '\r' || raw[b - 1u] == '\n')) --b;
  std::string out;
  out.reserve(b - a);
  for (size_t i = a; i < b; ++i) {
    char c = raw[i];
    if (c == '\\') c = '/';
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc - 'A' + 'a');
    out.push_back(c);
  }
  return out;
}

bool hasWordBoundedMatch(const std::string& haystack, const std::string& needle) {
  if (needle.empty() || needle.size() > haystack.size()) return false;
  size_t pos = 0u;
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    const bool leftOk = (pos == 0u) || (haystack[pos - 1u] == ' ');
    const size_t endPos = pos + needle.size();
    const bool rightOk = (endPos == haystack.size()) || (haystack[endPos] == ' ');
    if (leftOk && rightOk) return true;
    ++pos;
  }
  return false;
}

}  // namespace

std::string normalizeOmnibusMatchKey(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  bool needSpace = false;
  for (size_t i = 0u; i < raw.size();) {
    const unsigned char b = static_cast<unsigned char>(raw[i]);
    if (b == '\'') {
      ++i;
      continue;
    }
    if (b == 0xE2u && i + 2u < raw.size() && static_cast<unsigned char>(raw[i + 1u]) == 0x80u) {
      const unsigned char b2 = static_cast<unsigned char>(raw[i + 2u]);
      if (b2 == 0x98u || b2 == 0x99u) {
        i += 3u;
        continue;
      }
      i += 3u;
      if (!out.empty()) needSpace = true;
      continue;
    }
    if ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || (b >= '0' && b <= '9')) {
      if (needSpace && !out.empty()) {
        out.push_back(' ');
        needSpace = false;
      }
      const char lc = (b >= 'A' && b <= 'Z') ? static_cast<char>(b - 'A' + 'a') : static_cast<char>(b);
      out.push_back(lc);
      ++i;
    } else {
      if (!out.empty()) needSpace = true;
      ++i;
    }
  }
  return out;
}

uint8_t matchOmnibusTocSpines(const std::vector<std::string>& subTitles, uint8_t subCount,
                              const std::vector<OmnibusTocItem>& tocItems,
                              int16_t outSpines[kMaxOmnibusSubBooks]) {
  for (uint8_t i = 0u; i < kMaxOmnibusSubBooks; ++i) outSpines[i] = -1;
  if (subCount < 2u || tocItems.empty()) return 0u;
  const uint8_t clampedCount = subCount > kMaxOmnibusSubBooks ? kMaxOmnibusSubBooks : subCount;

  std::vector<std::string> normToc;
  normToc.reserve(tocItems.size());
  for (const auto& item : tocItems) normToc.push_back(normalizeOmnibusMatchKey(item.title));

  uint8_t matchedBreaks = 0u;
  int prevTocIdx = -1;
  int16_t prevSpine = -1;

  for (uint8_t k = 0u; k < clampedCount; ++k) {
    if (static_cast<size_t>(k) >= subTitles.size()) break;
    const std::string nkSub = normalizeOmnibusMatchKey(subTitles[static_cast<size_t>(k)]);
    if (nkSub.empty()) {
      if (k == 0u && prevSpine < 0) prevSpine = 0;
      continue;
    }

    int foundIdx = -1;
    for (int pass = 0; pass < 3 && foundIdx < 0; ++pass) {
      for (size_t j = static_cast<size_t>(prevTocIdx + 1); j < tocItems.size(); ++j) {
        const int16_t sp = tocItems[j].spineIndex;
        if (sp < 0) continue;
        if (k > 0u && sp <= prevSpine) continue;
        const std::string& nt = normToc[j];
        if (nt.empty()) continue;
        if (pass == 0) {
          if (nt == nkSub) {
            foundIdx = static_cast<int>(j);
            break;
          }
        } else if (pass == 1) {
          if (nkSub.size() >= 4u && hasWordBoundedMatch(nt, nkSub)) {
            foundIdx = static_cast<int>(j);
            break;
          }
        } else {
          if (nt.size() >= 8u && hasWordBoundedMatch(nkSub, nt)) {
            foundIdx = static_cast<int>(j);
            break;
          }
        }
      }
    }

    if (foundIdx >= 0) {
      const int16_t sp = tocItems[static_cast<size_t>(foundIdx)].spineIndex;
      outSpines[k] = sp;
      prevTocIdx = foundIdx;
      prevSpine = sp;
      if (k >= 1u) ++matchedBreaks;
    } else if (k == 0u && prevSpine < 0) {
      prevSpine = 0;
    }
  }
  return matchedBreaks;
}

bool resolveOmnibusPositionFromSpines(int currentSpine, const int16_t* startSpines, uint8_t subCount,
                                      uint8_t progressPct, uint8_t& outDoneCount, uint8_t& outActivePart) {
  if (subCount < 2u || startSpines == nullptr || currentSpine < 0) return false;
  const uint8_t count = subCount > kMaxOmnibusSubBooks ? kMaxOmnibusSubBooks : subCount;
  bool hasValidBreak = false;
  for (uint8_t k = 1u; k < count; ++k) {
    if (startSpines[k] > 0) {
      hasValidBreak = true;
      break;
    }
  }
  if (!hasValidBreak) return false;

  if (progressPct >= 99u) {
    outDoneCount = count;
    outActivePart = count;
    return true;
  }
  for (int k = static_cast<int>(count) - 1; k >= 1; --k) {
    if (startSpines[k] > 0 && currentSpine >= static_cast<int>(startSpines[k])) {
      outDoneCount = static_cast<uint8_t>(k);
      outActivePart = static_cast<uint8_t>(k + 1);
      return true;
    }
  }
  outDoneCount = 0u;
  outActivePart = 1u;
  return true;
}

uint8_t BookLedgerRecord::completedSubBookCount() const {
  uint8_t cnt = 0u;
  const uint8_t limit = omnibusSubCount > kMaxOmnibusSubBooks ? kMaxOmnibusSubBooks : omnibusSubCount;
  for (uint8_t i = 0u; i < limit; ++i) {
    if ((omnibusDoneMask & static_cast<uint16_t>(1u << i)) != 0u) ++cnt;
  }
  return cnt;
}

void splitLegacyOmnibusSeconds(uint32_t parentSeconds, uint8_t subCount, uint16_t doneMask, uint8_t progressPct,
                               uint32_t out[16]) {
  for (uint8_t i = 0u; i < 16u; ++i) out[i] = 0u;
  if (subCount < 2u) return;
  const uint8_t count = subCount > kMaxOmnibusSubBooks ? kMaxOmnibusSubBooks : subCount;
  const uint8_t pct = progressPct > 100u ? 100u : progressPct;
  uint32_t weight[16] = {};
  uint8_t done = 0u;
  for (uint8_t i = 0u; i < count; ++i) {
    if ((doneMask & static_cast<uint16_t>(1u << i)) != 0u) {
      weight[i] = 1000u;
      ++done;
    }
  }
  // Progress in thousandths of one volume beyond the completed ones: pct*count*10 - done*1000.
  const int32_t progMilli = static_cast<int32_t>(pct) * static_cast<int32_t>(count) * 10 -
                            static_cast<int32_t>(done) * 1000;
  uint8_t active = 0xFFu;
  if (pct < 99u && done < count && progMilli > 0) {
    for (uint8_t i = 0u; i < count; ++i) {
      if (weight[i] == 0u) {
        active = i;  // first unfinished volume is the one being read
        break;
      }
    }
    if (active != 0xFFu) weight[active] = static_cast<uint32_t>(progMilli > 1000 ? 1000 : progMilli);
  }
  uint64_t total = 0u;
  for (uint8_t i = 0u; i < count; ++i) total += weight[i];
  if (total == 0u) {
    if (parentSeconds == 0u) return;
    if (pct >= 99u) {
      for (uint8_t i = 0u; i < count; ++i) weight[i] = 1000u;
      total = static_cast<uint64_t>(count) * 1000u;
    } else {
      weight[0] = 1000u;
      total = 1000u;
    }
  }
  uint32_t assigned = 0u;
  uint8_t lastWeighted = 0u;
  for (uint8_t i = 0u; i < count; ++i) {
    if (weight[i] == 0u) continue;
    out[i] = static_cast<uint32_t>((static_cast<uint64_t>(parentSeconds) * weight[i]) / total);
    assigned += out[i];
    lastWeighted = i;
  }
  // Rounding remainder goes to the last weighted volume so the parts always add up to the parent.
  out[lastWeighted] += parentSeconds - assigned;
}

void BookLedgerRecord::setTitle(const char* src) {
  if (src == title) return;
  if (src == nullptr) {
    std::memset(title, 0, sizeof(title));
    return;
  }
  const size_t srcLen = std::strlen(src);
  const size_t copyLen = utf8SafePrefixLen(src, srcLen, kBookLedgerTitleCap - 1u);
  std::memmove(title, src, copyLen);
  std::memset(title + copyLen, 0, sizeof(title) - copyLen);
}

void BookLedger::reset() { records_.clear(); }

uint32_t BookLedger::computeBookHash(const std::string& path, const std::string& title) {
  const std::string key = !path.empty() ? normalizeKey(path) : normalizeKey(title);
  if (key.empty()) return 0u;
  const uint32_t h = fnv1a32(key);
  return h == 0u ? 1u : h;
}

size_t BookLedger::lowerBound(uint32_t bookHash) const {
  size_t lo = 0u;
  size_t hi = records_.size();
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2u;
    if (records_[mid].bookHash < bookHash) {
      lo = mid + 1u;
    } else {
      hi = mid;
    }
  }
  return lo;
}

BookLedgerRecord& BookLedger::upsertMutable(uint32_t bookHash, const char* title) {
  const size_t i = lowerBound(bookHash);
  if (i >= records_.size() || records_[i].bookHash != bookHash) {
    BookLedgerRecord rec;
    rec.bookHash = bookHash;
    rec.setTitle(title);
    records_.insert(records_.begin() + static_cast<std::ptrdiff_t>(i), rec);
  }
  BookLedgerRecord& r = records_[i];
  if (title != nullptr && title[0] != '\0') {
    r.setTitle(title);
  }
  return r;
}

const BookLedgerRecord* BookLedger::find(uint32_t bookHash) const {
  if (bookHash == 0u) return nullptr;
  const size_t i = lowerBound(bookHash);
  if (i < records_.size() && records_[i].bookHash == bookHash) return &records_[i];
  return nullptr;
}

bool BookLedger::recordSession(uint32_t bookHash, const char* title, uint32_t pagesRead, uint32_t secondsRead,
                               uint32_t day, uint8_t progressPercent, bool finished) {
  if (bookHash == 0u) return false;
  BookLedgerRecord& r = upsertMutable(bookHash, title);
  constexpr uint32_t kMaxU32 = 0xFFFFFFFFu;
  r.totalSeconds = (secondsRead > kMaxU32 - r.totalSeconds) ? kMaxU32 : (r.totalSeconds + secondsRead);
  r.pagesRead = (pagesRead > kMaxU32 - r.pagesRead) ? kMaxU32 : (r.pagesRead + pagesRead);
  if (day > r.lastReadDay) r.lastReadDay = day;
  const uint8_t clampedPct = progressPercent > 100u ? 100u : progressPercent;
  if (clampedPct > r.progressPercent) r.progressPercent = clampedPct;
  if (finished) {
    r.flags = static_cast<uint8_t>(r.flags | kBookFlagFinished);
    if (r.omnibusSubCount >= 2u) {
      r.omnibusDoneMask = fullOmnibusMask(r.omnibusSubCount);
    }
    if ((r.flags & kBookFlagCountedFinished) == 0u) {
      r.flags = static_cast<uint8_t>(r.flags | kBookFlagCountedFinished);
      return true;
    }
  }
  return false;
}

bool BookLedger::markFinished(uint32_t bookHash, const char* title, uint32_t day) {
  if (bookHash == 0u) return false;
  BookLedgerRecord& r = upsertMutable(bookHash, title);
  if (day > r.lastReadDay) r.lastReadDay = day;
  r.progressPercent = 100u;
  r.flags = static_cast<uint8_t>(r.flags | kBookFlagFinished);
  if (r.omnibusSubCount >= 2u) {
    r.omnibusDoneMask = fullOmnibusMask(r.omnibusSubCount);
  }
  if ((r.flags & kBookFlagCountedFinished) == 0u) {
    r.flags = static_cast<uint8_t>(r.flags | kBookFlagCountedFinished);
    return true;
  }
  return false;
}

bool BookLedger::markUnread(uint32_t bookHash) {
  if (bookHash == 0u) return false;
  const size_t i = lowerBound(bookHash);
  if (i >= records_.size() || records_[i].bookHash != bookHash) return false;
  BookLedgerRecord& r = records_[i];
  const bool wasFinished = r.isFinished();
  const bool hadMask = (r.omnibusSubCount >= 2u && r.omnibusDoneMask != 0u);
  const bool hadProgress = r.progressPercent > 0u;
  if (!wasFinished && !hadMask && !hadProgress) return false;
  r.flags = static_cast<uint8_t>(r.flags & static_cast<uint8_t>(~(kBookFlagFinished | kBookFlagCountedFinished)));
  r.progressPercent = 0u;
  r.omnibusDoneMask = 0u;
  return wasFinished || hadMask || hadProgress;
}

bool BookLedger::setRating(uint32_t bookHash, const char* title, uint8_t stars, uint32_t day) {
  if (bookHash == 0u) return false;
  BookLedgerRecord& r = upsertMutable(bookHash, title);
  r.rating = stars > 5u ? 5u : stars;
  if (day > r.lastReadDay) r.lastReadDay = day;
  return true;
}

uint8_t BookLedger::rating(uint32_t bookHash) const {
  const BookLedgerRecord* r = find(bookHash);
  return r != nullptr ? r->rating : 0u;
}

void BookLedger::addOmnibusPartTime(uint32_t partHash, const char* title, uint32_t pages, uint32_t seconds) {
  if (partHash == 0u) return;
  BookLedgerRecord& r = upsertMutable(partHash, title);
  constexpr uint32_t kMaxU32 = 0xFFFFFFFFu;
  r.flags = static_cast<uint8_t>(r.flags | kBookFlagOmniPart);
  r.totalSeconds = (seconds > kMaxU32 - r.totalSeconds) ? kMaxU32 : (r.totalSeconds + seconds);
  r.pagesRead = (pages > kMaxU32 - r.pagesRead) ? kMaxU32 : (r.pagesRead + pages);
}

bool BookLedger::setOmnibusPartRating(uint32_t partHash, const char* title, uint8_t stars) {
  if (partHash == 0u) return false;
  BookLedgerRecord& r = upsertMutable(partHash, title);
  r.flags = static_cast<uint8_t>(r.flags | kBookFlagOmniPart);
  r.rating = stars > 5u ? 5u : stars;
  return true;
}

size_t BookLedger::recordCount() const {
  size_t n = 0u;
  for (const auto& r : records_) {
    if (!r.isOmniPart()) ++n;
  }
  return n;
}

uint8_t BookLedger::completeOmnibusSubBook(uint32_t bookHash, const char* title, uint32_t day,
                                           uint8_t subIndex, uint8_t subCount) {
  if (bookHash == 0u || subCount < 2u) return 0u;
  const uint8_t clampedCount = subCount > kMaxOmnibusSubBooks ? kMaxOmnibusSubBooks : subCount;
  if (subIndex >= clampedCount) return 0u;
  BookLedgerRecord& r = upsertMutable(bookHash, title);
  if (day > r.lastReadDay) r.lastReadDay = day;
  const uint8_t prevCount = r.omnibusSubCount;
  if (prevCount != clampedCount) {
    r.omnibusSubCount = clampedCount;
    r.omnibusDoneMask = static_cast<uint16_t>(r.omnibusDoneMask & fullOmnibusMask(clampedCount));
  }
  const uint16_t bit = static_cast<uint16_t>(1u << static_cast<unsigned>(subIndex));
  if ((r.omnibusDoneMask & bit) != 0u) return 0u;
  r.omnibusDoneMask = static_cast<uint16_t>(r.omnibusDoneMask | bit);
  const uint16_t allMask = fullOmnibusMask(r.omnibusSubCount);
  if ((r.omnibusDoneMask & allMask) == allMask) {
    r.flags = static_cast<uint8_t>(r.flags | kBookFlagFinished | kBookFlagCountedFinished);
    r.progressPercent = 100u;
  }
  return 1u;
}

uint8_t BookLedger::syncOmnibusDoneCount(uint32_t bookHash, const char* title, uint32_t day,
                                          uint8_t doneCount, uint8_t subCount) {
  if (bookHash == 0u || subCount < 2u) return 0u;
  const uint8_t clampedCount = subCount > kMaxOmnibusSubBooks ? kMaxOmnibusSubBooks : subCount;
  const uint8_t clampedDone = doneCount > clampedCount ? clampedCount : doneCount;
  uint8_t newlyCompleted = 0u;
  for (uint8_t i = 0u; i < clampedDone; ++i) {
    newlyCompleted = static_cast<uint8_t>(
        newlyCompleted + completeOmnibusSubBook(bookHash, title, day, i, clampedCount));
  }
  if (clampedDone < clampedCount) {
    BookLedgerRecord* rec = nullptr;
    const size_t idx = lowerBound(bookHash);
    if (idx < records_.size() && records_[idx].bookHash == bookHash) rec = &records_[idx];
    if (rec != nullptr && rec->omnibusSubCount != clampedCount) {
      rec->omnibusSubCount = clampedCount;
      rec->omnibusDoneMask = static_cast<uint16_t>(rec->omnibusDoneMask & fullOmnibusMask(clampedCount));
    }
  }
  return newlyCompleted;
}

uint8_t BookLedger::syncOmnibusProgress(uint32_t bookHash, const char* title, uint32_t day,
                                        uint8_t progressPct, uint8_t subCount) {
  if (bookHash == 0u || subCount < 2u) return 0u;
  const uint8_t clampedCount = subCount > kMaxOmnibusSubBooks ? kMaxOmnibusSubBooks : subCount;
  const uint8_t clampedPct = progressPct > 100u ? 100u : progressPct;
  // Align >=99% completion threshold with computeActiveOmnibusPart().
  const uint8_t doneCount = clampedPct >= 99u
                                ? clampedCount
                                : static_cast<uint8_t>((static_cast<uint32_t>(clampedPct) * clampedCount) / 100u);
  return syncOmnibusDoneCount(bookHash, title, day, doneCount, clampedCount);
}

bool BookLedger::isFinished(uint32_t bookHash) const {
  const BookLedgerRecord* r = find(bookHash);
  return r != nullptr && r->isFinished();
}

size_t BookLedger::finishedCount() const {
  size_t cnt = 0u;
  for (const auto& r : records_) {
    if (r.isFinished() && !r.isOmniPart()) ++cnt;
  }
  return cnt;
}

size_t BookLedger::totalFinishedCredits() const {
  size_t total = 0u;
  for (const auto& r : records_) {
    if (r.isOmniPart()) continue;
    if (r.omnibusSubCount >= 2u) {
      total += static_cast<size_t>(r.completedSubBookCount());
    } else if (r.isFinished()) {
      ++total;
    }
  }
  return total;
}

std::vector<BookLedgerRecord> BookLedger::topBooks(size_t maxCount) const {
  std::vector<BookLedgerRecord> real;
  real.reserve(records_.size());
  for (const auto& r : records_) {
    if (!r.isOmniPart()) real.push_back(r);
  }
  const size_t keep = std::min(maxCount, real.size());
  std::vector<BookLedgerRecord> out(keep);
  if (keep == 0u) return out;
  std::partial_sort_copy(real.begin(), real.end(), out.begin(), out.end(),
                         [](const BookLedgerRecord& a, const BookLedgerRecord& b) {
                           if (a.isFinished() != b.isFinished()) return a.isFinished();
                           if (a.lastReadDay != b.lastReadDay) return a.lastReadDay > b.lastReadDay;
                           if (a.totalSeconds != b.totalSeconds) return a.totalSeconds > b.totalSeconds;
                           return a.bookHash < b.bookHash;
                         });
  return out;
}

bool BookLedger::verifyCrc(ByteReader& r) {
  const uint32_t sz = r.size();
  if (sz < kBookLedgerHeaderSize + 4u || !r.seek(0u)) return false;
  uint8_t hdr[kBookLedgerHeaderSize] = {};
  if (r.read(hdr, sizeof(hdr)) != sizeof(hdr)) return false;
  for (size_t i = 0u; i < 4u; ++i) {
    if (hdr[i] != kBookLedgerMagic[i]) return false;
  }
  if (hdr[4] != kBookLedgerVersionV1 && hdr[4] != kBookLedgerVersion) return false;
  const uint16_t count = readU16Le(&hdr[6]);
  if (sz != expectedSerializedSize(count)) return false;

  const uint32_t payloadLen = sz - 4u;
  if (!r.seek(0u)) return false;
  uint8_t chunk[64] = {};
  uint32_t rem = payloadLen;
  uint32_t crc = 0xFFFFFFFFu;
  while (rem > 0u) {
    const size_t want = rem < sizeof(chunk) ? static_cast<size_t>(rem) : sizeof(chunk);
    const size_t got = r.read(chunk, want);
    if (got == 0u) return false;
    crc = crc32Update(crc, chunk, got);
    rem -= static_cast<uint32_t>(got);
  }
  uint8_t crcBuf[4] = {};
  if (r.read(crcBuf, 4u) != 4u) return false;
  return crc32Finalize(crc) == readU32Le(crcBuf);
}

bool BookLedger::load(ByteReader& r) {
  reset();
  if (!verifyCrc(r)) return false;
  if (!r.seek(0u)) return false;
  uint8_t hdr[kBookLedgerHeaderSize] = {};
  if (r.read(hdr, sizeof(hdr)) != sizeof(hdr)) return false;
  const uint8_t ver = hdr[4];
  const uint16_t count = readU16Le(&hdr[6]);
  std::vector<BookLedgerRecord> parsed;
  parsed.reserve(count);
  uint32_t prevHash = 0u;
  uint8_t raw[kBookLedgerRecordSize] = {};
  for (uint16_t i = 0u; i < count; ++i) {
    if (r.read(raw, sizeof(raw)) != sizeof(raw)) return false;
    BookLedgerRecord rec;
    rec.bookHash = readU32Le(&raw[0]);
    if (rec.bookHash == 0u) return false;
    if (i > 0u && rec.bookHash <= prevHash) return false;
    prevHash = rec.bookHash;

    rec.totalSeconds = readU32Le(&raw[4]);
    rec.pagesRead = readU32Le(&raw[8]);
    rec.lastReadDay = readU32Le(&raw[12]);
    rec.flags = raw[16];
    rec.progressPercent = raw[17] > 100u ? 100u : raw[17];
    if (ver == kBookLedgerVersionV1) {
      rec.rating = 0u;
      rec.omnibusSubCount = 0u;
      rec.omnibusDoneMask = 0u;
      std::memcpy(rec.title, &raw[20], kBookLedgerTitleCap);
      rec.title[kBookLedgerTitleCap - 1u] = '\0';
    } else {
      rec.rating = raw[18] > 5u ? 5u : raw[18];
      rec.omnibusSubCount = raw[19] > kMaxOmnibusSubBooks ? kMaxOmnibusSubBooks : raw[19];
      rec.omnibusDoneMask = static_cast<uint16_t>(readU16Le(&raw[20]) & fullOmnibusMask(rec.omnibusSubCount));
      std::memcpy(rec.title, &raw[22], kBookLedgerTitleCap);
      rec.title[kBookLedgerTitleCap - 1u] = '\0';
    }
    parsed.push_back(rec);
  }
  records_ = std::move(parsed);
  return true;
}

bool BookLedger::loadWithBackup(ByteReader& primary, ByteReader* backup, BookLedger& out, bool& usedBackup) {
  usedBackup = false;
  if (out.load(primary)) return true;
  if (backup != nullptr && out.load(*backup)) {
    usedBackup = true;
    return true;
  }
  out.reset();
  return false;
}

bool BookLedger::save(ByteWriter& w) const {
  if (records_.size() > 0xFFFFu) return false;
  const uint16_t count = static_cast<uint16_t>(records_.size());
  uint8_t hdr[kBookLedgerHeaderSize] = {};
  for (size_t i = 0u; i < 4u; ++i) hdr[i] = kBookLedgerMagic[i];
  hdr[4] = kBookLedgerVersion;
  hdr[5] = 0u;
  writeU16Le(&hdr[6], count);
  writeU32Le(&hdr[8], 0u);
  uint32_t crc = crc32Update(0xFFFFFFFFu, hdr, sizeof(hdr));
  if (w.write(hdr, sizeof(hdr)) != sizeof(hdr)) return false;

  uint8_t raw[kBookLedgerRecordSize] = {};
  for (const auto& rec : records_) {
    std::memset(raw, 0, sizeof(raw));
    writeU32Le(&raw[0], rec.bookHash);
    writeU32Le(&raw[4], rec.totalSeconds);
    writeU32Le(&raw[8], rec.pagesRead);
    writeU32Le(&raw[12], rec.lastReadDay);
    raw[16] = rec.flags;
    raw[17] = rec.progressPercent > 100u ? 100u : rec.progressPercent;
    raw[18] = rec.rating > 5u ? 5u : rec.rating;
    const uint8_t sub = rec.omnibusSubCount > kMaxOmnibusSubBooks ? kMaxOmnibusSubBooks : rec.omnibusSubCount;
    raw[19] = sub;
    writeU16Le(&raw[20], static_cast<uint16_t>(rec.omnibusDoneMask & fullOmnibusMask(sub)));
    std::memcpy(&raw[22], rec.title, kBookLedgerTitleCap);
    raw[22u + kBookLedgerTitleCap - 1u] = '\0';
    crc = crc32Update(crc, raw, sizeof(raw));
    if (w.write(raw, sizeof(raw)) != sizeof(raw)) return false;
  }
  uint8_t crcBuf[4] = {};
  writeU32Le(crcBuf, crc32Finalize(crc));
  return w.write(crcBuf, 4u) == 4u;
}

}  // namespace inkcards
