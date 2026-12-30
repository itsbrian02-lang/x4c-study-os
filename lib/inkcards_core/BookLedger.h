// Pure C++17 CRC32-guarded per-book reading ledger (zero Arduino/HAL/SD/ESP deps).
// Supports reading legacy v1 (BKLD v1) and writing v2 (BKLD v2) seamlessly.
// Binary layout ("BKLD" v2, little-endian):
//   [0..3]    magic "BKLD"
//   [4]       version = 2 (reads v1 = 1 seamlessly on load)
//   [5]       reserved = 0
//   [6..7]    recordCount (u16)
//   [8..11]   reserved2 = 0 (u32)
//   [12..]    recordCount * 64-byte BookLedgerRecord entries (sorted ascending by bookHash)
//             v2 record layout:
//               [0..3]   bookHash (u32)
//               [4..7]   totalSeconds (u32)
//               [8..11]  pagesRead (u32)
//               [12..15] lastReadDay (u32)
//               [16]     flags (bit 0 = finished, bit 1 = countedFinished)
//               [17]     progressPercent (0..100)
//               [18]     rating (0 = unrated, 1..5 stars)
//               [19]     omnibusSubCount (0 = single book, 2..16 = sub-books in omnibus)
//               [20..21] omnibusDoneMask (u16 bitmask of completed sub-books, up to 16)
//               [22..63] title[42] (NUL-terminated UTF-8)
//             (v1 had title[44] at [20..63] with bytes [18..19] reserved)
//   [end-4..] IEEE 802.3 CRC32 over bytes [0 .. end-4)
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "ByteStream.h"

namespace inkcards {

constexpr uint8_t kBookLedgerMagic[4] = {'B', 'K', 'L', 'D'};
constexpr uint8_t kBookLedgerVersionV1 = 1u;
constexpr uint8_t kBookLedgerVersion = 2u;
constexpr size_t kBookLedgerHeaderSize = 12u;
constexpr size_t kBookLedgerRecordSize = 64u;
constexpr size_t kBookLedgerTitleCapV1 = 44u;
constexpr size_t kBookLedgerTitleCap = 42u;
constexpr uint8_t kBookFlagFinished = 1u << 0;
constexpr uint8_t kBookFlagCountedFinished = 1u << 1;  // sticky: prevents double-counting booksFinished
constexpr uint8_t kMaxOmnibusSubBooks = 16u;

// 1-indexed active sub-book part number for dynamic omnibus covers:
//   subCount < 2 -> 0 (not an omnibus)
//   progressPct >= 99 or finishedParts >= subCount -> subCount
//   else clamp(finishedParts + 1, 1, subCount)
inline uint8_t computeActiveOmnibusPart(uint8_t finishedParts, uint8_t subCount, uint8_t progressPct) {
  if (subCount < 2u) return 0u;
  if (progressPct >= 99u || finishedParts >= subCount) return subCount;
  const uint16_t next = static_cast<uint16_t>(finishedParts) + 1u;
  if (next < 1u) return 1u;
  if (next > static_cast<uint16_t>(subCount)) return subCount;
  return static_cast<uint8_t>(next);
}

struct BookLedgerRecord {
  uint32_t bookHash = 0u;
  uint32_t totalSeconds = 0u;
  uint32_t pagesRead = 0u;
  uint32_t lastReadDay = 0u;
  uint8_t flags = 0u;
  uint8_t progressPercent = 0u;
  uint8_t rating = 0u;            // 0 = unrated, 1..5 = stars
  uint8_t omnibusSubCount = 0u;   // 0 = normal book, 2..16 = omnibus sub-books
  uint16_t omnibusDoneMask = 0u;  // bit i = sub-book i completed
  char title[kBookLedgerTitleCap] = {};

  bool isFinished() const { return (flags & kBookFlagFinished) != 0u; }
  uint32_t totalMinutes() const { return totalSeconds / 60u; }
  uint8_t completedSubBookCount() const;
  void setTitle(const char* src);
};

class BookLedger {
 public:
  void reset();

  static uint32_t computeBookHash(const std::string& path, const std::string& title);
  static size_t expectedSerializedSize(size_t count) {
    return kBookLedgerHeaderSize + count * kBookLedgerRecordSize + 4u;
  }
  static bool verifyCrc(ByteReader& r);

  bool load(ByteReader& r);
  static bool loadWithBackup(ByteReader& primary, ByteReader* backup, BookLedger& out, bool& usedBackup);
  bool save(ByteWriter& w) const;

  const BookLedgerRecord* find(uint32_t bookHash) const;
  const std::vector<BookLedgerRecord>& records() const { return records_; }
  size_t recordCount() const { return records_.size(); }

  // Records a completed reading session in RAM. Returns true ONLY on the first
  // transition of `finished` from false -> true for this bookHash.
  bool recordSession(uint32_t bookHash, const char* title, uint32_t pagesRead, uint32_t secondsRead,
                     uint32_t day, uint8_t progressPercent, bool finished);

  // Manually marks a book finished (upserts if missing). Returns true ONLY on
  // the transition false -> true so ReadingStats::booksFinished never double-counts.
  bool markFinished(uint32_t bookHash, const char* title, uint32_t day);

  // Manually clears the finished flag (returns book to active Library).
  // Returns true if the flag transitioned true -> false.
  bool markUnread(uint32_t bookHash);

  // Sets 1-5 star rating (0 clears rating). Upserts if missing.
  bool setRating(uint32_t bookHash, const char* title, uint8_t stars, uint32_t day);
  uint8_t rating(uint32_t bookHash) const;

  // Idempotent omnibus sub-book completion tracking.
  // Marks sub-book `subIndex` (0-based < subCount) complete; returns 1 ONLY on
  // the first 0 -> 1 transition for that bit (never double-counts).
  uint8_t completeOmnibusSubBook(uint32_t bookHash, const char* title, uint32_t day,
                                 uint8_t subIndex, uint8_t subCount);

  // Credits all omnibus sub-books whose end boundary <= progressPct (e.g. 25% of 4 books = Book 1).
  // Returns the number of NEWLY completed sub-books (0 if already counted).
  uint8_t syncOmnibusProgress(uint32_t bookHash, const char* title, uint32_t day,
                              uint8_t progressPct, uint8_t subCount);

  bool isFinished(uint32_t bookHash) const;
  size_t finishedCount() const;
  size_t totalFinishedCredits() const;

  // Returns up to `maxCount` books ordered by finished first, then lastReadDay desc, then totalSeconds desc.
  std::vector<BookLedgerRecord> topBooks(size_t maxCount) const;

 private:
  std::vector<BookLedgerRecord> records_;  // sorted ascending by bookHash
  size_t lowerBound(uint32_t bookHash) const;
  BookLedgerRecord& upsertMutable(uint32_t bookHash, const char* title);
};

}  // namespace inkcards
