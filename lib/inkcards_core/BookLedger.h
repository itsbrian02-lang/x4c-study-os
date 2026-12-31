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
//               [0..3]   bookHash (u32, non-zero)
//               [4..7]   totalSeconds (u32)
//               [8..11]  pagesRead (u32)
//               [12..15] lastReadDay (u32)
//               [16]     flags (bit 0 = finished, bit 1 = countedFinished)
//               [17]     progressPercent (0..100)
//               [18]     rating (0 = unrated, 1..5 stars)
//               [19]     omnibusSubCount (0 = single book, 2..16 = sub-books in omnibus)
//               [20..21] omnibusDoneMask (u16 bitmask of completed sub-books, up to 16)
//               [22..63] title[42] (NUL-terminated UTF-8)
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
constexpr size_t kBookLedgerTitleCap = 42u;
constexpr uint8_t kBookFlagFinished = 1u << 0;
constexpr uint8_t kBookFlagCountedFinished = 1u << 1;
// Synthetic per-volume record of an omnibus (rating + reading time of ONE volume). Lives in the existing
// flags byte [16]; excluded from library-wide aggregates so parent totals are never double-counted.
constexpr uint8_t kBookFlagOmniPart = 1u << 2;
constexpr uint8_t kMaxOmnibusSubBooks = 16u;

inline uint16_t fullOmnibusMask(uint8_t subCount) {
  if (subCount == 0u) return 0u;
  if (subCount >= 16u) return static_cast<uint16_t>(0xFFFFu);
  return static_cast<uint16_t>((1u << static_cast<unsigned>(subCount)) - 1u);
}

// 1-indexed active sub-book part number for dynamic omnibus covers:
//   subCount < 2 -> 0 (not an omnibus)
//   progressPct >= 99 or finishedParts >= subCount -> subCount
//   else clamp(finishedParts + 1, 1, subCount)
inline uint8_t computeActiveOmnibusPart(uint8_t finishedParts, uint8_t subCount, uint8_t progressPct) {
  if (subCount < 2u) return 0u;
  if (progressPct >= 99u || finishedParts >= subCount) return subCount;
  const uint16_t next = static_cast<uint16_t>(finishedParts) + 1u;
  if (next > static_cast<uint16_t>(subCount)) return subCount;
  return static_cast<uint8_t>(next);
}

struct OmnibusTocItem {
  std::string title;
  int16_t spineIndex = -1;
};

// Normalizes a title for fuzzy omnibus TOC matching: lowercase ASCII, drops apostrophes
// (ASCII ' and UTF-8 curly ’/‘), collapses all other punctuation/separators to single spaces.
std::string normalizeOmnibusMatchKey(const std::string& raw);

// Matches 1..subCount omnibus sub-book titles against an ordered list of EPUB TOC entries,
// writing each volume's 0-based start spine index into outSpines[0..subCount-1] (-1 if unmatched).
// Returns the number of matched boundaries at indices 1..subCount-1 (partitions after Book 1).
uint8_t matchOmnibusTocSpines(const std::vector<std::string>& subTitles, uint8_t subCount,
                              const std::vector<OmnibusTocItem>& tocItems,
                              int16_t outSpines[kMaxOmnibusSubBooks]);

// Resolves 1-indexed active volume (1..subCount) and completed volume count (0..subCount)
// from exact spine boundaries startSpines[0..subCount-1] and current position (currentSpine, progressPct).
// Returns true if valid spine boundaries were used; false if caller should fall back to equal-pct slicing.
bool resolveOmnibusPositionFromSpines(int currentSpine, const int16_t* startSpines, uint8_t subCount,
                                      uint8_t progressPct, uint8_t& outDoneCount, uint8_t& outActivePart);

// Splits an omnibus's legacy whole-book reading seconds across its volumes: every completed volume weighs
// 1000, the in-progress volume weighs its progress in thousandths (0..1000). Output has 16 slots (volume i at
// out[i]); slots past subCount are 0. Sum of out[] equals parentSeconds whenever any volume has weight.
void splitLegacyOmnibusSeconds(uint32_t parentSeconds, uint8_t subCount, uint16_t doneMask, uint8_t progressPct,
                               uint32_t out[16]);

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
  bool isOmniPart() const { return (flags & kBookFlagOmniPart) != 0u; }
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
  // Real books only (per-volume omnibus records are excluded).
  size_t recordCount() const;

  bool recordSession(uint32_t bookHash, const char* title, uint32_t pagesRead, uint32_t secondsRead,
                     uint32_t day, uint8_t progressPercent, bool finished);
  bool markFinished(uint32_t bookHash, const char* title, uint32_t day);
  // Clears finished/countedFinished flags, progressPercent, and omnibusDoneMask;
  // returns true if any of those fields changed.
  bool markUnread(uint32_t bookHash);
  bool setRating(uint32_t bookHash, const char* title, uint8_t stars, uint32_t day);
  uint8_t rating(uint32_t bookHash) const;
  // Per-volume omnibus records (flag kBookFlagOmniPart). Never touch lastReadDay / finished state.
  void addOmnibusPartTime(uint32_t partHash, const char* title, uint32_t pages, uint32_t seconds);
  bool setOmnibusPartRating(uint32_t partHash, const char* title, uint8_t stars);

  uint8_t completeOmnibusSubBook(uint32_t bookHash, const char* title, uint32_t day,
                                 uint8_t subIndex, uint8_t subCount);
  uint8_t syncOmnibusDoneCount(uint32_t bookHash, const char* title, uint32_t day,
                               uint8_t doneCount, uint8_t subCount);
  uint8_t syncOmnibusProgress(uint32_t bookHash, const char* title, uint32_t day,
                              uint8_t progressPct, uint8_t subCount);

  bool isFinished(uint32_t bookHash) const;
  size_t finishedCount() const;
  size_t totalFinishedCredits() const;

  std::vector<BookLedgerRecord> topBooks(size_t maxCount) const;

 private:
  std::vector<BookLedgerRecord> records_;  // sorted ascending by bookHash
  size_t lowerBound(uint32_t bookHash) const;
  BookLedgerRecord& upsertMutable(uint32_t bookHash, const char* title);
};

}  // namespace inkcards
