// Host unit tests, SM-2 property tests, and fault-injection/fuzzing for
// lib/inkcards_core (compiled with -Wall -Wextra -Werror -Wshadow -Wconversion
// -Wpedantic -fsanitize=address,undefined in CI).
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "BookLedger.h"
#include "ReadingUxUtil.h"
#include "ByteStream.h"
#include "DeckReader.h"
#include "Fnv.h"
#include "InkCardsFormat.h"
#include "InkCardsSerialization.h"
#include "MonogramUtil.h"
#include "MorningEditionUtil.h"
#include "ReadingStats.h"
#include "ReviewState.h"
#include "Session.h"
#include "Sm2.h"
#include "StudyEngine.h"
#include "StudyLog.h"
#include "SystemPrefs.h"
#include "TimeUtil.h"
#include "Utf8Util.h"
#include "YearCache.h"

#define TEST_CHECK(expr)                                                           \
  do {                                                                             \
    if (!(expr)) {                                                                 \
      std::cerr << "CHECK FAILED at line " << __LINE__ << ": " #expr << std::endl; \
      std::abort();                                                                \
    }                                                                              \
  } while (0)

namespace {

// Deterministic XorShift32 PRNG for reproducible fuzz/property tests.
class TestRng {
 public:
  explicit TestRng(uint32_t seed) : state_(seed ? seed : 0xA341316Cu) {}
  uint32_t next() {
    uint32_t x = state_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state_ = x;
    return x;
  }

 private:
  uint32_t state_;
};

std::vector<uint8_t> readFileBytes(const char* path) {
  std::ifstream in(path, std::ios::binary);
  TEST_CHECK(in && "failed to open test asset");
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::vector<uint8_t> makeDeckBytes(const std::string& name, uint32_t cardCount,
                                   const std::vector<std::pair<std::string, std::string>>& cards) {
  inkcards::MemoryWriter meta;
  TEST_CHECK(inkcards::writeString(meta, name));
  TEST_CHECK(inkcards::writeString(meta, ""));
  TEST_CHECK(inkcards::writeString(meta, ""));

  const uint32_t offsetTablePos = 20u + static_cast<uint32_t>(meta.bytes().size());
  const uint32_t cardDataPos = offsetTablePos + static_cast<uint32_t>(cards.size()) * 4u;

  std::vector<uint32_t> offsets;
  inkcards::MemoryWriter body;
  uint32_t cursor = cardDataPos;
  for (size_t i = 0; i < cards.size(); ++i) {
    offsets.push_back(cursor);
    inkcards::MemoryWriter one;
    TEST_CHECK(inkcards::writeU32(one, static_cast<uint32_t>(i + 1)));
    TEST_CHECK(inkcards::writeU8(one, 2));
    TEST_CHECK(inkcards::writeU8(one, inkcards::FIELD_FRONT));
    TEST_CHECK(inkcards::writeString(one, cards[i].first));
    TEST_CHECK(inkcards::writeU8(one, inkcards::FIELD_BACK));
    TEST_CHECK(inkcards::writeString(one, cards[i].second));
    body.write(one.bytes().data(), one.bytes().size());
    cursor += static_cast<uint32_t>(one.bytes().size());
  }

  inkcards::MemoryWriter out;
  out.write(inkcards::kDeckMagic, 4);
  TEST_CHECK(inkcards::writeU8(out, inkcards::kDeckVersion));
  TEST_CHECK(inkcards::writeU8(out, 0));
  TEST_CHECK(inkcards::writeU16(out, static_cast<uint16_t>(inkcards::fieldMaskBit(inkcards::FIELD_FRONT) |
                                                       inkcards::fieldMaskBit(inkcards::FIELD_BACK))));
  TEST_CHECK(inkcards::writeU32(out, cardCount));
  TEST_CHECK(inkcards::writeU32(out, offsetTablePos));
  TEST_CHECK(inkcards::writeU32(out, cardDataPos));
  out.write(meta.bytes().data(), meta.bytes().size());
  for (uint32_t off : offsets) TEST_CHECK(inkcards::writeU32(out, off));
  out.write(body.bytes().data(), body.bytes().size());
  return out.bytes();
}

bool storesEqual(const inkcards::ReviewStore& a, const inkcards::ReviewStore& b) {
  if (a.newIntroduced != b.newIntroduced || a.lastReviewDay != b.lastReviewDay ||
      a.streakDays != b.streakDays || a.recordCount() != b.recordCount()) {
    return false;
  }
  const auto& ra = a.records();
  const auto& rb = b.records();
  for (size_t i = 0; i < ra.size(); ++i) {
    if (ra[i].cardId != rb[i].cardId || ra[i].flags != rb[i].flags ||
        ra[i].sched.intervalDays != rb[i].sched.intervalDays ||
        ra[i].sched.easinessMilli != rb[i].sched.easinessMilli ||
        ra[i].sched.reps != rb[i].sched.reps || ra[i].sched.lapses != rb[i].sched.lapses ||
        ra[i].sched.dueDay != rb[i].sched.dueDay || ra[i].sched.lastGrade != rb[i].sched.lastGrade) {
      return false;
    }
  }
  return true;
}

void testTriviaDeck(const char* deckPath) {
  auto bytes = readFileBytes(deckPath);
  TEST_CHECK(bytes.size() == 17962u);

  inkcards::MemoryReader mr(bytes);
  inkcards::DeckReader dr(mr);
  TEST_CHECK(dr.open());
  TEST_CHECK(dr.isOpen());
  TEST_CHECK(dr.header().name == "World Trivia");
  TEST_CHECK(dr.header().fieldMask == 0x0073);
  TEST_CHECK(dr.header().offsetTablePos == 100);
  TEST_CHECK(dr.header().cardDataPos == 500);
  TEST_CHECK(dr.cardCount() == 100);

  inkcards::DeckCard c;
  TEST_CHECK(dr.readCard(0, c));
  TEST_CHECK(c.cardId == 1 && c.front == "Capital of Australia?" && c.back == "Canberra" &&
         c.hint == "Sydney|Melbourne|Perth" &&
         c.notes == "Chosen in 1908 as a compromise between Sydney and Melbourne.");
  TEST_CHECK(dr.readCard(1, c));
  TEST_CHECK(c.cardId == 2 &&
         c.front == "Which country has the most time zones, including overseas territories?" &&
         c.back == "France" && c.hint == "Russia|United States|United Kingdom");
  TEST_CHECK(dr.readCard(99, c));
  TEST_CHECK(c.cardId == 100 &&
         c.front == "Which continent has no permanent human population and no native land reptiles?" &&
         c.back == "Antarctica");
  TEST_CHECK(!dr.readCard(100, c));
}

void testMalformedDecksAndVarints() {
  // Byte-5 varint overflow (bits 4..7 set).
  {
    uint8_t badVarint[5] = {0x80, 0x80, 0x80, 0x80, 0x10};
    inkcards::MemoryReader r(badVarint, static_cast<uint32_t>(sizeof(badVarint)));
    uint32_t out = 0;
    TEST_CHECK(!inkcards::readVarint(r, out));
  }
  // Max valid uint32 varint.
  {
    uint8_t maxVarint[5] = {0xFF, 0xFF, 0xFF, 0xFF, 0x0F};
    inkcards::MemoryReader r(maxVarint, static_cast<uint32_t>(sizeof(maxVarint)));
    uint32_t out = 0;
    TEST_CHECK(inkcards::readVarint(r, out));
    TEST_CHECK(out == 0xFFFFFFFFu);
  }
  // Huge string length must fail before allocating.
  {
    uint8_t hugeStr[5] = {0xFF, 0xFF, 0xFF, 0xFF, 0x07};
    inkcards::MemoryReader r(hugeStr, static_cast<uint32_t>(sizeof(hugeStr)));
    std::string s;
    TEST_CHECK(!inkcards::readString(r, s));
    TEST_CHECK(r.seek(0));
    TEST_CHECK(!inkcards::skipString(r));
  }
  // Truncated header.
  {
    uint8_t trunc[8] = {'I', 'N', 'K', 'D', 1, 0, 0, 0};
    inkcards::MemoryReader r(trunc, static_cast<uint32_t>(sizeof(trunc)));
    inkcards::DeckReader dr(r);
    TEST_CHECK(!dr.open());
  }
  // Re-opening a malformed deck immediately after a valid deck must clear header_.
  {
    auto valid = makeDeckBytes("ValidFirst", 1, {{"Q", "A"}});
    inkcards::MemoryReader rv(valid);
    inkcards::DeckReader dr(rv);
    TEST_CHECK(dr.open());
    TEST_CHECK(dr.isOpen());
    TEST_CHECK(dr.header().name == "ValidFirst");
    TEST_CHECK(dr.cardCount() == 1);

    auto overflow = makeDeckBytes("Overflow", 0x40000001u, {});
    inkcards::MemoryReader ro(overflow);
    inkcards::DeckReader dr2(ro);
    TEST_CHECK(!dr2.open());
    TEST_CHECK(!dr2.isOpen());
    TEST_CHECK(dr2.header().name.empty());
    TEST_CHECK(dr2.cardCount() == 0);

    // Mutate the backing buffer of the already-open `dr` and re-open it.
    valid[8] = 0x01;
    valid[9] = 0x00;
    valid[10] = 0x00;
    valid[11] = 0x40;
    TEST_CHECK(!dr.open());
    TEST_CHECK(!dr.isOpen());
    TEST_CHECK(dr.header().name.empty());
    TEST_CHECK(dr.cardCount() == 0);
  }
  // Valid 0-card deck opens with cardCount() == 0.
  {
    auto bytes = makeDeckBytes("Empty", 0, {});
    inkcards::MemoryReader r(bytes);
    inkcards::DeckReader dr(r);
    TEST_CHECK(dr.open());
    TEST_CHECK(dr.cardCount() == 0);
    inkcards::DeckCard c;
    TEST_CHECK(!dr.readCard(0, c));
  }
  // ReviewStore huge record count must fail without OOM reserve.
  {
    inkcards::MemoryWriter w;
    w.write(inkcards::kRevMagic, 4);
    TEST_CHECK(inkcards::writeU8(w, inkcards::kRevVersion));
    TEST_CHECK(inkcards::writeU8(w, 0));
    TEST_CHECK(inkcards::writeU16(w, 0));
    TEST_CHECK(inkcards::writeU32(w, 0));
    TEST_CHECK(inkcards::writeU32(w, 0));
    TEST_CHECK(inkcards::writeU32(w, 0x0FFFFFFFu));
    TEST_CHECK(inkcards::writeU32(w, 0));  // dummy CRC32
    inkcards::MemoryReader r(w.bytes());
    inkcards::ReviewStore st;
    TEST_CHECK(!st.load(r));
  }
}

void testSm2AndReviewState() {
  // Differentiated day-1 intervals: Hard < Good < Easy.
  inkcards::CardSchedule fresh;
  auto hard = inkcards::sm2Apply(fresh, inkcards::GRADE_HARD, 100);
  auto good = inkcards::sm2Apply(fresh, inkcards::GRADE_GOOD, 100);
  auto easy = inkcards::sm2Apply(fresh, inkcards::GRADE_EASY, 100);
  TEST_CHECK(hard.intervalDays == 1 && good.intervalDays == 2 && easy.intervalDays == 4);
  TEST_CHECK(hard.intervalDays < good.intervalDays && good.intervalDays < easy.intervalDays);

  inkcards::CardSchedule s;
  s = inkcards::sm2Apply(s, inkcards::GRADE_GOOD, 100);
  TEST_CHECK(s.reps == 1 && s.intervalDays == 2 && s.dueDay == 102);
  s = inkcards::sm2Apply(s, inkcards::GRADE_GOOD, 102);
  TEST_CHECK(s.reps == 2 && s.intervalDays == 6 && s.dueDay == 108);
  s = inkcards::sm2Apply(s, inkcards::GRADE_AGAIN, 108);
  TEST_CHECK(s.reps == 0 && s.lapses == 1 && s.intervalDays == 1 && s.dueDay == 109);
  TEST_CHECK(s.easinessMilli >= inkcards::kMinEasinessMilli);

  // Round-trip + binary search order + CRC32 trailer size check.
  inkcards::ReviewStore st;
  st.newIntroduced = 3;
  st.lastReviewDay = 107;
  st.streakDays = 5;
  st.upsert(20, s);
  st.upsert(5, s);
  st.upsert(10, s);
  st.setFlagged(10, true);
  TEST_CHECK(st.recordCount() == 3);
  TEST_CHECK(st.find(10) != nullptr);
  TEST_CHECK(st.find(99) == nullptr);
  TEST_CHECK(st.isFlagged(10) && !st.isFlagged(5));

  inkcards::MemoryWriter mw;
  TEST_CHECK(st.save(mw));
  TEST_CHECK(mw.bytes().size() == inkcards::ReviewStore::expectedSerializedSize(3));
  inkcards::MemoryReader mr(mw.bytes());
  TEST_CHECK(inkcards::ReviewStore::verifyCrc(mr));
  inkcards::ReviewStore loaded;
  TEST_CHECK(loaded.load(mr));
  TEST_CHECK(storesEqual(st, loaded));
  TEST_CHECK(loaded.records()[0].cardId == 5);
  TEST_CHECK(loaded.records()[1].cardId == 10);
  TEST_CHECK(loaded.records()[2].cardId == 20);
  TEST_CHECK(loaded.dueCount(109) == 3);
  TEST_CHECK(loaded.dueCount(108) == 0);
}

void testLegacyV1AndFlaggedCram() {
  // Craft a valid legacy INKR v1 buffer (no CRC32 trailer).
  inkcards::MemoryWriter v1;
  v1.write(inkcards::kRevMagic, 4);
  TEST_CHECK(inkcards::writeU8(v1, inkcards::kRevVersionLegacy));
  TEST_CHECK(inkcards::writeU8(v1, 0));
  TEST_CHECK(inkcards::writeU16(v1, 1));
  TEST_CHECK(inkcards::writeU32(v1, 50));
  TEST_CHECK(inkcards::writeU32(v1, 2));
  TEST_CHECK(inkcards::writeU32(v1, 1));
  TEST_CHECK(inkcards::writeU32(v1, 1));     // cardId=1
  TEST_CHECK(inkcards::writeU32(v1, 55));    // dueDay=55
  TEST_CHECK(inkcards::writeU16(v1, 5));     // interval=5
  TEST_CHECK(inkcards::writeU16(v1, 2500));  // easiness
  TEST_CHECK(inkcards::writeU8(v1, 2));      // reps
  TEST_CHECK(inkcards::writeU8(v1, 0));      // lapses
  TEST_CHECK(inkcards::writeU8(v1, 2));      // lastGrade
  TEST_CHECK(inkcards::writeU8(v1, 0));      // reserved

  inkcards::MemoryReader r1(v1.bytes());
  inkcards::ReviewStore st;
  TEST_CHECK(st.load(r1));
  TEST_CHECK(st.recordCount() == 1 && st.lastReviewDay == 50 && st.streakDays == 2);
  TEST_CHECK(!st.isFlagged(1));

  // Flag card 2 and test cram mode (queues only flagged cards regardless of dueDay).
  auto deckBytes = makeDeckBytes("CramTest", 3, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}});
  inkcards::MemoryReader dm(deckBytes);
  inkcards::DeckReader dr(dm);
  TEST_CHECK(dr.open());
  st.setFlagged(2, true);
  st.setFlagged(3, true);
  st.setFlagged(3, false);  // toggle off
  TEST_CHECK(st.flaggedCount() == 1);

  inkcards::SessionConfig cfg;
  cfg.flaggedOnly = true;
  cfg.newCardsPerDay = 0;
  inkcards::Session cram(dr, st, cfg);
  TEST_CHECK(cram.build(50));
  TEST_CHECK(cram.stats().dueReviews == 1 && cram.stats().newCards == 0);
  TEST_CHECK(cram.currentIndex() == 1);  // cardId=2
  cram.grade(inkcards::GRADE_GOOD, 50);
  TEST_CHECK(!cram.hasCurrent());
  TEST_CHECK(st.newIntroduced == 1);  // cram never increments newIntroduced
}

void testRevFaultInjectionAndBackup() {
  inkcards::ReviewStore orig;
  orig.newIntroduced = 2;
  orig.lastReviewDay = 400;
  orig.streakDays = 7;
  inkcards::CardSchedule cs;
  cs.dueDay = 405;
  cs.intervalDays = 5;
  cs.easinessMilli = 2600;
  cs.reps = 2;
  orig.upsert(1, cs);
  orig.upsert(42, cs);
  orig.setFlagged(42, true);

  inkcards::MemoryWriter w;
  TEST_CHECK(orig.save(w));
  const std::vector<uint8_t>& good = w.bytes();

  // Every possible truncation length must fail cleanly and recover from .bak.
  for (size_t len = 0; len < good.size(); ++len) {
    inkcards::MemoryReader truncated(good.data(), static_cast<uint32_t>(len));
    inkcards::MemoryReader backup(good);
    inkcards::ReviewStore out;
    bool usedBackup = false;
    TEST_CHECK(!inkcards::ReviewStore::verifyCrc(truncated));
    TEST_CHECK(inkcards::ReviewStore::loadWithBackup(truncated, &backup, out, usedBackup));
    TEST_CHECK(usedBackup);
    TEST_CHECK(storesEqual(orig, out));
  }

  // Flipping every byte offset must fail CRC validation and recover from .bak.
  for (size_t off = 0; off < good.size(); ++off) {
    std::vector<uint8_t> corrupt = good;
    corrupt[off] ^= 0x5Au;
    inkcards::MemoryReader primary(corrupt);
    inkcards::MemoryReader backup(good);
    inkcards::ReviewStore out;
    bool usedBackup = false;
    TEST_CHECK(!inkcards::ReviewStore::verifyCrc(primary));
    TEST_CHECK(inkcards::ReviewStore::loadWithBackup(primary, &backup, out, usedBackup));
    TEST_CHECK(usedBackup);
    TEST_CHECK(storesEqual(orig, out));
  }
}

void testSm2PropertyInvariants() {
  TestRng rng(0x12345678u);
  auto deckBytes = makeDeckBytes("PropTest", 5, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}, {"Q4", "A4"}, {"Q5", "A5"}});
  inkcards::MemoryReader drMem(deckBytes);
  inkcards::DeckReader dr(drMem);
  TEST_CHECK(dr.open());

  inkcards::CardSchedule s;
  uint32_t day = 1000;
  uint16_t prevGoodInterval = 0;
  bool prevWasGood = false;

  for (int i = 0; i < 10000; ++i) {
    const auto grade = static_cast<inkcards::Grade>(rng.next() % 4u);
    const inkcards::CardSchedule next = inkcards::sm2Apply(s, grade, day);
    // Invariant 1: Ease factor never drops below 1.3 (1300).
    TEST_CHECK(next.easinessMilli >= inkcards::kMinEasinessMilli);
    // Invariant 2: Consecutive Good/Easy grades produce non-decreasing intervals.
    if (prevWasGood && (grade == inkcards::GRADE_GOOD || grade == inkcards::GRADE_EASY)) {
      TEST_CHECK(next.intervalDays >= prevGoodInterval);
    }
    prevWasGood = (grade == inkcards::GRADE_GOOD || grade == inkcards::GRADE_EASY);
    prevGoodInterval = next.intervalDays;
    day += 1u + (rng.next() % 5u);
    s = next;

    // Invariant 3: Periodic serialization round-trip.
    if ((i % 100) == 0) {
      inkcards::ReviewStore st;
      st.lastReviewDay = day;
      st.streakDays = static_cast<uint32_t>(i);
      st.upsert(1, s);
      st.setFlagged(1, (rng.next() & 1u) != 0);
      inkcards::MemoryWriter mw;
      TEST_CHECK(st.save(mw));
      inkcards::MemoryReader mr(mw.bytes());
      inkcards::ReviewStore back;
      TEST_CHECK(back.load(mr));
      TEST_CHECK(storesEqual(st, back));
    }
  }

  // Invariant 4: Undo bijection across randomized grade + restore cycles.
  inkcards::ReviewStore ust;
  inkcards::SessionConfig ucfg;
  ucfg.newCardsPerDay = 5;
  inkcards::Session usess(dr, ust, ucfg);
  TEST_CHECK(usess.build(500));
  for (int i = 0; i < 500; ++i) {
    if (!usess.hasCurrent()) TEST_CHECK(usess.build(500 + static_cast<uint32_t>(i)));
    const auto expectedStore = ust;
    const auto beforeSnap = usess.snapshot();
    const auto beforeStats = usess.stats();
    const uint32_t beforeIdx = usess.currentIndex();
    const uint32_t beforeQ = usess.queueSize();
    const auto grade = static_cast<inkcards::Grade>(rng.next() % 4u);

    usess.grade(grade, 500 + static_cast<uint32_t>(i));
    usess.restore(beforeSnap);

    TEST_CHECK(storesEqual(expectedStore, ust));
    TEST_CHECK(usess.queueSize() == beforeQ);
    TEST_CHECK(usess.currentIndex() == beforeIdx);
    TEST_CHECK(usess.stats().remaining == beforeStats.remaining);
    TEST_CHECK(usess.stats().reviewedToday == beforeStats.reviewedToday);
  }
}

void testDeckReaderFuzz() {
  TestRng rng(0xCAFEBABEu);
  auto seedDeck = makeDeckBytes("Fuzz", 2, {{"Front1", "Back1"}, {"Front2", "Back2"}});
  for (int iter = 0; iter < 10000; ++iter) {
    std::vector<uint8_t> buf;
    if ((iter % 3) == 0) {
      // Mutate a valid deck buffer.
      buf = seedDeck;
      const uint32_t flips = 1u + (rng.next() % 4u);
      for (uint32_t f = 0; f < flips; ++f) {
        buf[rng.next() % buf.size()] ^= static_cast<uint8_t>(1u + (rng.next() % 255u));
      }
    } else if ((iter % 3) == 1) {
      // Truncate a valid deck buffer.
      const size_t cut = rng.next() % (seedDeck.size() + 1u);
      buf.assign(seedDeck.begin(), seedDeck.begin() + static_cast<std::ptrdiff_t>(cut));
    } else {
      // Pure random bytes.
      const size_t len = rng.next() % 128u;
      buf.resize(len);
      for (size_t j = 0; j < len; ++j) buf[j] = static_cast<uint8_t>(rng.next() & 0xFFu);
    }
    inkcards::MemoryReader r(buf);
    inkcards::DeckReader dr(r);
    if (dr.open()) {
      inkcards::DeckCard card;
      const uint32_t probe = (dr.cardCount() > 0) ? (rng.next() % dr.cardCount()) : 0u;
      (void)dr.readCard(probe, card);
    } else {
      TEST_CHECK(!dr.isOpen());
      TEST_CHECK(dr.header().name.empty());
      TEST_CHECK(dr.cardCount() == 0);
    }
  }
}

void testSessionAndBackwardClock() {
  auto bytes = makeDeckBytes("ClockTest", 3, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}});
  inkcards::MemoryReader mr(bytes);
  inkcards::DeckReader dr(mr);
  TEST_CHECK(dr.open());

  inkcards::ReviewStore st;
  inkcards::SessionConfig cfg;
  cfg.newCardsPerDay = 2;
  inkcards::Session sess(dr, st, cfg);

  TEST_CHECK(sess.build(200));
  TEST_CHECK(sess.stats().newCards == 2);
  TEST_CHECK(sess.stats().remaining == 2);

  // Snapshot + rollback check.
  auto snap = sess.snapshot();
  sess.grade(inkcards::GRADE_GOOD, 200);
  TEST_CHECK(st.streakDays == 1 && st.lastReviewDay == 200 && st.newIntroduced == 1);
  sess.restore(snap);
  TEST_CHECK(st.streakDays == 0 && st.lastReviewDay == 0 && st.newIntroduced == 0);

  // Real day 200 (Hard -> dueDay 201 under differentiated day-1 SM-2 intervals) + day 201 streak advance.
  sess.grade(inkcards::GRADE_HARD, 200);
  TEST_CHECK(st.streakDays == 1 && st.lastReviewDay == 200 && st.newIntroduced == 1);
  TEST_CHECK(sess.build(201));
  TEST_CHECK(sess.stats().dueReviews == 1 && sess.stats().newCards == 2);
  sess.grade(inkcards::GRADE_EASY, 201);
  TEST_CHECK(st.streakDays == 2 && st.lastReviewDay == 201 && st.newIntroduced == 0);
  sess.grade(inkcards::GRADE_GOOD, 201);
  TEST_CHECK(st.newIntroduced == 1);

  // Backward clock jump to day 195 must preserve streakDays, lastReviewDay, newIntroduced.
  TEST_CHECK(sess.build(195));
  TEST_CHECK(sess.stats().newCards == 1);
  sess.grade(inkcards::GRADE_GOOD, 195);
  TEST_CHECK(st.streakDays == 2);
  TEST_CHECK(st.lastReviewDay == 201);
  TEST_CHECK(st.newIntroduced == 2);

  // Intraday re-queueing on GRADE_AGAIN + Undo via Snapshot.
  {
    auto qbytes = makeDeckBytes("RequeueTest", 3, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}});
    inkcards::MemoryReader qr(qbytes);
    inkcards::DeckReader qd(qr);
    TEST_CHECK(qd.open());
    inkcards::ReviewStore qs;
    inkcards::SessionConfig qcfg;
    qcfg.newCardsPerDay = 10;
    inkcards::Session qsess(qd, qs, qcfg);
    TEST_CHECK(qsess.build(300));
    TEST_CHECK(qsess.stats().remaining == 3);
    TEST_CHECK(qsess.currentIndex() == 0);

    const auto undoSnap = qsess.snapshot();
    qsess.grade(inkcards::GRADE_AGAIN, 300);
    TEST_CHECK(qsess.queueSize() == 4);
    TEST_CHECK(qsess.stats().remaining == 3);
    TEST_CHECK(qsess.currentIndex() == 1);
    TEST_CHECK(qs.newIntroduced == 1);

    qsess.restore(undoSnap);
    TEST_CHECK(qsess.queueSize() == 3);
    TEST_CHECK(qsess.stats().remaining == 3);
    TEST_CHECK(qsess.currentIndex() == 0);
    TEST_CHECK(qs.recordCount() == 0 && qs.newIntroduced == 0);

    qsess.grade(inkcards::GRADE_AGAIN, 300);
    qsess.grade(inkcards::GRADE_GOOD, 300);
    qsess.grade(inkcards::GRADE_GOOD, 300);
    TEST_CHECK(qsess.hasCurrent());
    TEST_CHECK(qsess.currentIndex() == 0);
    TEST_CHECK(!qsess.currentIsNew());
    qsess.grade(inkcards::GRADE_GOOD, 300);
    TEST_CHECK(!qsess.hasCurrent());
    TEST_CHECK(qs.newIntroduced == 3);
  }

  TEST_CHECK(inkcards::deckIdHex("Trivia").size() == 8);
  TEST_CHECK(inkcards::dayNumber(86400u * 10u, 0) == 10u);
}

void testStudyEngineAndExam() {
  // Cloze deletion parsing
  const auto c1 = inkcards::parseCloze("The capital of France is {{c1::Paris}}.");
  TEST_CHECK(c1.hasCloze);
  TEST_CHECK(c1.maskedPrompt == "The capital of France is [...].");
  TEST_CHECK(c1.answerText == "Paris");

  const auto c2 = inkcards::parseCloze("MV = {{c1::PY::price x output}}");
  TEST_CHECK(c2.hasCloze);
  TEST_CHECK(c2.maskedPrompt == "MV = [price x output]");
  TEST_CHECK(c2.answerText == "PY");
  TEST_CHECK(c2.clozeHint == "price x output");

  const auto plain = inkcards::parseCloze("Plain prompt without cloze");
  TEST_CHECK(!plain.hasCloze && plain.maskedPrompt == "Plain prompt without cloze");

  // Readiness index bounds
  inkcards::ReadinessInputs ri;
  ri.totalCards = 20u;
  ri.masteredCards = 10u;
  ri.totalReps = 18u;
  ri.totalLapses = 2u;
  ri.streakDays = 7u;
  const uint8_t score = inkcards::computeReadinessScore(ri);
  TEST_CHECK(score >= 65u && score <= 100u);

  inkcards::ReadinessInputs empty;
  TEST_CHECK(inkcards::computeReadinessScore(empty) == 0u);

  // Weak-card filter does not mutate store
  inkcards::ReviewStore st;
  inkcards::CardSchedule weak;
  weak.lapses = 2u;
  weak.lastGrade = inkcards::GRADE_AGAIN;
  inkcards::CardSchedule strong;
  strong.reps = 4u;
  strong.lastGrade = inkcards::GRADE_EASY;
  st.upsert(10u, weak);
  st.upsert(20u, strong);
  std::vector<uint32_t> ids = {10u, 20u, 30u};
  std::vector<uint32_t> weakIdx;
  inkcards::filterWeakCardIndices(ids, st, weakIdx);
  TEST_CHECK(weakIdx.size() == 1u && weakIdx[0] == 0u);

  // Timed exam session
  inkcards::ExamSession ex;
  ex.start(4u, 120u, 1000u);
  ex.recordAnswer(0u, true);
  ex.recordAnswer(1u, false);
  ex.recordAnswer(2u, true);
  ex.recordAnswer(3u, true);
  ex.finish(1040u);
  TEST_CHECK(ex.scorePercent() == 75u);
  TEST_CHECK(ex.elapsedSeconds(1200u) == 40u);
  TEST_CHECK(ex.remainingSeconds(1040u) == 80u);
  TEST_CHECK(ex.avgSecPerQuestion(1040u) == 10u);
  TEST_CHECK(ex.missedIndices().size() == 1u && ex.missedIndices()[0] == 1u);
}

void testReadingStats() {
  inkcards::ReadingStats rs;
  rs.recordSession(500u, 12u, 18u, "Dune", 15u, false);
  TEST_CHECK(rs.booksStarted == 1u && rs.booksFinished == 0u);
  TEST_CHECK(rs.totalPages == 12u && rs.todayPages == 12u && rs.totalMinutes == 18u);
  // Day 500: (500 + 4) % 7 = 0 (Sunday bucket). Sub-goal (18m < 60m) must NOT start streak.
  TEST_CHECK(rs.streakDays == 0u && rs.pagesPerDay[0] == 12u && rs.lastBookPercent == 15u);

  // Next consecutive day (501 = Monday, bucket 1) accumulates weekly pages; sub-goal stays 0d.
  rs.recordSession(501u, 20u, 25u, "Dune", 25u, false);
  TEST_CHECK(rs.streakDays == 0u && rs.pagesPerDay[0] == 12u && rs.pagesPerDay[1] == 20u);
  TEST_CHECK(rs.totalPages == 32u && rs.todayPages == 20u && rs.booksStarted == 1u);

  // Skip 2 days (504 = Thursday, bucket 4) -> Tuesday/Wednesday remain 0; sub-goal stays 0d.
  rs.recordSession(504u, 7u, 10u, "Dune", 100u, true);
  TEST_CHECK(rs.streakDays == 0u && rs.booksFinished == 1u);
  TEST_CHECK(rs.pagesPerDay[0] == 12u && rs.pagesPerDay[1] == 20u && rs.pagesPerDay[2] == 0u &&
         rs.pagesPerDay[3] == 0u && rs.pagesPerDay[4] == 7u);

  // Serialization round-trip + exact 256-byte CRC32 check.
  inkcards::MemoryWriter mw;
  TEST_CHECK(rs.save(mw));
  TEST_CHECK(mw.bytes().size() == inkcards::ReadingStats::expectedSerializedSize());
  inkcards::MemoryReader mr(mw.bytes());
  TEST_CHECK(inkcards::ReadingStats::verifyCrc(mr));
  inkcards::ReadingStats loaded;
  TEST_CHECK(loaded.load(mr));
  TEST_CHECK(loaded.totalPages == rs.totalPages && loaded.streakDays == rs.streakDays &&
         loaded.booksFinished == 1u && loaded.lastBookPercent == 100u &&
         loaded.pagesPerDay[0] == 12u && loaded.pagesPerDay[4] == 7u);

  // Corrupt primary falls back cleanly to .rev.bak (header, payload, CRC trailer flips, and truncations).
  const size_t flipPos[3] = {4u, 20u, mw.bytes().size() - 1u};
  for (size_t pos : flipPos) {
    std::vector<uint8_t> corrupt = mw.bytes();
    corrupt[pos] ^= 0xA5u;
    inkcards::MemoryReader pr(corrupt);
    inkcards::MemoryReader bk(mw.bytes());
    inkcards::ReadingStats recFlip;
    bool usedBk = false;
    TEST_CHECK(inkcards::ReadingStats::loadWithBackup(pr, &bk, recFlip, usedBk));
    TEST_CHECK(usedBk && recFlip.totalPages == 39u && recFlip.booksFinished == 1u);
  }
  const size_t truncLens[3] = {0u, 127u, mw.bytes().size() - 1u};
  for (size_t tlen : truncLens) {
    std::vector<uint8_t> trunc(mw.bytes().begin(), mw.bytes().begin() + static_cast<std::ptrdiff_t>(tlen));
    inkcards::MemoryReader pr(trunc);
    inkcards::MemoryReader bk(mw.bytes());
    inkcards::ReadingStats recTrunc;
    bool usedBk = false;
    TEST_CHECK(inkcards::ReadingStats::loadWithBackup(pr, &bk, recTrunc, usedBk));
    TEST_CHECK(usedBk && recTrunc.totalPages == 39u && recTrunc.booksFinished == 1u);
  }
  // Dual corruption (both primary and backup invalid) returns false cleanly without crashing.
  {
    std::vector<uint8_t> badP = mw.bytes();
    badP[20] ^= 0x55u;
    std::vector<uint8_t> badB(16u, 0xFFu);
    inkcards::MemoryReader pr(badP);
    inkcards::MemoryReader bk(badB);
    inkcards::ReadingStats emptyRec;
    bool usedBk = true;
    TEST_CHECK(!inkcards::ReadingStats::loadWithBackup(pr, &bk, emptyRec, usedBk));
  }
  std::vector<uint8_t> corrupt = mw.bytes();
  corrupt[20] ^= 0xA5u;
  inkcards::MemoryReader pr(corrupt);
  inkcards::MemoryReader bk(mw.bytes());
  inkcards::ReadingStats rec;
  bool usedBackup = false;
  TEST_CHECK(inkcards::ReadingStats::loadWithBackup(pr, &bk, rec, usedBackup));
  TEST_CHECK(usedBackup && rec.totalPages == 39u && rec.booksFinished == 1u);

  // Skip >= 7 days zeroes histogram on rollover.
  rec.rolloverToDay(520u);
  TEST_CHECK(rec.streakDays == 0u && rec.todayPages == 0u);
  for (size_t i = 0u; i < 7u; ++i) TEST_CHECK(rec.pagesPerDay[i] == 0u);

  // Per-book time accumulation (sub-minute seconds roll into minutes) + formatDuration.
  inkcards::ReadingStats pb;
  TEST_CHECK(inkcards::ReadingStats::formatDuration(0u).empty());
  TEST_CHECK(inkcards::ReadingStats::formatDuration(42u) == "42m");
  TEST_CHECK(inkcards::ReadingStats::formatDuration(72u) == "1h 12m");
  TEST_CHECK(inkcards::ReadingStats::formatDuration(120u) == "2h");

  pb.recordSessionSeconds(600u, 3u, 45u, "Meditations", 5u, false);
  TEST_CHECK(pb.lastBookSeconds == 45u && pb.lastBookMinutes == 0u && pb.totalMinutes == 0u);
  pb.recordSessionSeconds(600u, 4u, 45u, "Meditations", 8u, false);
  TEST_CHECK(pb.lastBookSeconds == 90u && pb.lastBookMinutes == 1u && pb.totalMinutes == 1u);
  pb.recordSession(600u, 10u, 71u, "Meditations", 22u, false);
  TEST_CHECK(pb.lastBookMinutes == 72u && pb.totalMinutes == 72u);
  TEST_CHECK(inkcards::ReadingStats::formatDuration(pb.lastBookMinutes) == "1h 12m");

  // Round-trip preserves per-book seconds & minutes.
  inkcards::MemoryWriter pbmw;
  TEST_CHECK(pb.save(pbmw));
  inkcards::MemoryReader pbmr(pbmw.bytes());
  inkcards::ReadingStats pbl;
  TEST_CHECK(pbl.load(pbmr));
  TEST_CHECK(pbl.lastBookMinutes == 72u && pbl.lastBookSeconds == 4350u && pbl.totalMinutes == 72u);

  // Switching book resets per-book counter while keeping lifetime totalMinutes.
  pbl.recordSessionSeconds(601u, 5u, 120u, "The Road", 3u, false);
  TEST_CHECK(pbl.booksStarted == 2u && pbl.lastBookMinutes == 2u && pbl.lastBookSeconds == 120u);
  TEST_CHECK(pbl.totalMinutes == 74u);

  // Weekly / Monthly / Yearly rollups + daily goal progress + streak continuation.
  TEST_CHECK(pbl.weeklyPages() == 22u && pbl.monthlyPages() == 22u && pbl.yearlyPagesSum() == 22u);
  TEST_CHECK(pbl.weeklyMinutes() == 74u && pbl.todayMinutes == 2u);
  TEST_CHECK(pbl.dailyGoalMinutes == inkcards::kDefaultDailyGoalMinutes);
  TEST_CHECK(pbl.goalProgressPercent() == 3u);
  pbl.recordSession(601u, 8u, 58u, "The Road", 6u, false);
  TEST_CHECK(pbl.todayMinutes == 60u && pbl.goalProgressPercent() == 100u);

  // Window pruning across 35 days clears 7d & 30d windows, resets streak, preserves yearly bucket sum.
  pbl.rolloverToDay(636u);
  TEST_CHECK(pbl.weeklyPages() == 0u && pbl.monthlyPages() == 0u && pbl.streakDays == 0u && pbl.todayMinutes == 0u);
  TEST_CHECK(pbl.yearlyPagesSum() == 30u);

  // Legacy v1 (128-byte) migration test.
  std::vector<uint8_t> legacy(inkcards::kReadingStatsV1TotalSize, 0u);
  legacy[0] = 'R'; legacy[1] = 'D'; legacy[2] = 'S'; legacy[3] = 'T'; legacy[4] = 1u;
  legacy[12] = 42u;  // totalPages = 42
  legacy[16] = 35u;  // totalMinutes = 35
  const uint32_t lc = inkcards::crc32Finalize(inkcards::crc32Update(0xFFFFFFFFu, legacy.data(), 124u));
  legacy[124] = static_cast<uint8_t>(lc & 0xFFu);
  legacy[125] = static_cast<uint8_t>((lc >> 8) & 0xFFu);
  legacy[126] = static_cast<uint8_t>((lc >> 16) & 0xFFu);
  legacy[127] = static_cast<uint8_t>((lc >> 24) & 0xFFu);
  inkcards::MemoryReader lmr(legacy);
  TEST_CHECK(inkcards::ReadingStats::verifyCrc(lmr));
  inkcards::ReadingStats migrated;
  TEST_CHECK(migrated.load(lmr));
  TEST_CHECK(migrated.totalPages == 42u && migrated.totalMinutes == 35u && migrated.dailyGoalMinutes == 60u);

  // booksFinished dedupe: exiting same finished book repeatedly only counts once.
  inkcards::ReadingStats fin;
  fin.recordSession(700u, 5u, 10u, "The Road", 99u, true);
  TEST_CHECK(fin.booksFinished == 1u);
  fin.recordSession(700u, 1u, 2u, "The Road", 100u, true);
  TEST_CHECK(fin.booksFinished == 1u);
  inkcards::MemoryWriter fmw;
  TEST_CHECK(fin.save(fmw));
  inkcards::MemoryReader fmr(fmw.bytes());
  inkcards::ReadingStats finLoaded;
  TEST_CHECK(finLoaded.load(fmr));
  TEST_CHECK(finLoaded.booksFinished == 1u);
  finLoaded.recordSession(701u, 0u, 5u, "The Road", 100u, true);
  TEST_CHECK(finLoaded.booksFinished == 1u);
  finLoaded.recordSession(701u, 10u, 12u, "Dune", 100u, true);
  TEST_CHECK(finLoaded.booksFinished == 2u);

  // Titles >= 64 bytes must match their stored 63-byte prefix without resetting duration or bumping booksStarted.
  const std::string longTitle =
      "A Very Long Book Title That Deliberately Exceeds Sixty Four Characters In Total Length";
  TEST_CHECK(longTitle.size() > inkcards::kReadingStatsTitleCap);
  inkcards::ReadingStats lt;
  lt.recordSessionSeconds(800u, 5u, 120u, longTitle.c_str(), 10u, false);
  TEST_CHECK(lt.booksStarted == 1u && lt.lastBookMinutes == 2u && lt.lastBookSeconds == 120u);
  lt.recordSessionSeconds(800u, 8u, 180u, longTitle.c_str(), 20u, false);
  TEST_CHECK(lt.booksStarted == 1u && lt.lastBookMinutes == 5u && lt.lastBookSeconds == 300u);

  // RDST v2 -> v3 migration preserves streak, goal, and seeds minsPerDay30 from 7-day history.
  {
    std::vector<uint8_t> v2(inkcards::kReadingStatsV2TotalSize, 0u);
    v2[0] = 'R';
    v2[1] = 'D';
    v2[2] = 'S';
    v2[3] = 'T';
    v2[4] = inkcards::kReadingStatsVersionV2;
    v2[5] = 55u;
    v2[6] = 2u;  // booksStarted
    v2[8] = 1u;  // booksFinished
    // totalPages = 40, totalMinutes = 100, lastReadDay = 20813, streak=3, best=7, todayPages=10
    auto putU16 = [&](size_t off, uint16_t val) {
      v2[off] = static_cast<uint8_t>(val & 0xFFu);
      v2[off + 1u] = static_cast<uint8_t>((val >> 8) & 0xFFu);
    };
    auto putU32 = [&](size_t off, uint32_t val) {
      v2[off] = static_cast<uint8_t>(val & 0xFFu);
      v2[off + 1u] = static_cast<uint8_t>((val >> 8) & 0xFFu);
      v2[off + 2u] = static_cast<uint8_t>((val >> 16) & 0xFFu);
      v2[off + 3u] = static_cast<uint8_t>((val >> 24) & 0xFFu);
    };
    putU32(12u, 40u);
    putU32(16u, 100u);
    putU32(20u, 20813u);
    putU32(24u, 3u | (7u << 16));
    putU32(28u, 10u);
    putU16(118u, 60u);   // dailyGoalMinutes
    putU32(120u, 25u);   // todayMinutes
    putU16(124u + 5u * 2u, 15u);  // yesterday
    putU16(124u + 6u * 2u, 25u);  // today
    const uint32_t crc =
        inkcards::crc32Finalize(inkcards::crc32Update(0xFFFFFFFFu, v2.data(), inkcards::kReadingStatsV2PayloadSize));
    putU32(inkcards::kReadingStatsV2PayloadSize, crc);
    inkcards::MemoryReader mrV2(v2);
    inkcards::ReadingStats migratedV2;
    TEST_CHECK(migratedV2.load(mrV2));
    TEST_CHECK(migratedV2.streakDays == 3u && migratedV2.bestStreakDays == 7u);
    TEST_CHECK(migratedV2.lastKnownEpochDay == 20813u);
    TEST_CHECK(migratedV2.minsForDaysAgo(0u) == 25u);
    TEST_CHECK(migratedV2.minsForDaysAgo(1u) == 15u);
    TEST_CHECK(migratedV2.rollingMonthlyMinutes() == 40u);
    // Goal progress uses unified kMinDailyGoalMinutes (15m) floor: 25*100/20 clamped to 100.
    migratedV2.dailyGoalMinutes = 20u;
    TEST_CHECK(migratedV2.goalProgressPercent() == 100u);
    migratedV2.dailyGoalMinutes = 60u;
    TEST_CHECK(migratedV2.goalProgressPercent() == 41u);
  }

  // minsPerDay30 ring buffer rollover + offline NEW DAY advancement + resolveEffectiveDay().
  {
    inkcards::ReadingStats r3;
    r3.recordSession(20800u, 20u, 30u, "Dune", 10u, false);
    TEST_CHECK(r3.lastKnownEpochDay == 20800u && r3.streakDays == 0u && r3.rollingMonthlyMinutes() == 30u);
    r3.recordSession(20800u, 10u, 30u, "Dune", 15u, false);  // crosses 60m daily goal -> 1d streak
    TEST_CHECK(r3.streakDays == 1u && r3.rollingMonthlyMinutes() == 60u);
    // Manual NEW DAY (+1) preserves earned streak and resets daily ring without wiping 30d history.
    const uint32_t nextDay = r3.advanceManualDay();
    TEST_CHECK(nextDay == 20801u && r3.lastReadDay == 20801u && r3.lastKnownEpochDay == 20801u);
    TEST_CHECK(r3.todayMinutes == 0u && r3.streakDays == 1u && r3.rollingMonthlyMinutes() == 60u);
    TEST_CHECK(r3.minsForDaysAgo(1u) == 60u && r3.minsForDaysAgo(0u) == 0u);
    TEST_CHECK(r3.resolveEffectiveDay(0u) == 20801u);
    TEST_CHECK(r3.resolveEffectiveDay(20810u) == 20810u);
    // Advance +29 days (day 20830): day 20800 wraps out of the 30-day ring buffer.
    r3.recordSession(20829u, 10u, 20u, "Dune", 25u, false);
    TEST_CHECK(r3.rollingMonthlyMinutes() == 80u);
    r3.rolloverToDay(20830u);
    TEST_CHECK(r3.rollingMonthlyMinutes() == 20u);
    TEST_CHECK(r3.averagePagesPerHour30d() == 30u);  // 10 pages * 60 / 20 mins = 30 p/hr
  }

  // Gregorian calendar month & year rollover (2026-12-31 -> 2027-01-01 resets yearly, keeps goal-earned streak).
  {
    inkcards::ReadingStats cal;
    constexpr uint32_t k2026Dec31 = 20818u;
    constexpr uint32_t k2027Jan01 = 20819u;
    constexpr uint32_t k2027Feb01 = 20850u;
    cal.recordSession(k2026Dec31, 40u, 60u, "Dune", 10u, false);
    TEST_CHECK(cal.yearlyPages[11] == 40u && cal.yearlyMinutes[11] == 60u && cal.streakDays == 1u);
    cal.recordSession(k2027Jan01, 15u, 60u, "Dune", 15u, false);
    TEST_CHECK(cal.streakDays == 2u);  // streak survives year rollover when meeting 60m goal!
    TEST_CHECK(cal.yearlyPages[11] == 0u && cal.yearlyMinutes[11] == 0u);  // 2026 cleared!
    TEST_CHECK(cal.yearlyPages[0] == 15u && cal.yearlyMinutes[0] == 60u);   // Jan 2027 bucket
    cal.recordSession(k2027Feb01, 25u, 30u, "Dune", 20u, false);
    TEST_CHECK(cal.yearlyPages[0] == 15u && cal.yearlyPages[1] == 25u);  // Jan & Feb distinct
    TEST_CHECK(cal.yearlyPagesSum() == 40u && cal.yearlyMinutesSum() == 90u);

    // Sunday-Saturday calendar week rollover (2027-01-02 Sat -> 2027-01-03 Sun resets week, keeps goal-earned streak).
    inkcards::ReadingStats wk;
    wk.recordSession(20820u, 18u, 60u, "Dune", 10u, false);  // Sat (bucket 6)
    TEST_CHECK(wk.pagesPerDay[6] == 18u && wk.weeklyPages() == 18u && wk.streakDays == 1u);
    wk.recordSession(20821u, 12u, 60u, "Dune", 15u, false);  // Sun (bucket 0, new week)
    TEST_CHECK(wk.streakDays == 2u);  // streak survives Sunday rollover when meeting 60m goal!
    TEST_CHECK(wk.pagesPerDay[6] == 0u && wk.pagesPerDay[0] == 12u && wk.weeklyPages() == 12u);
  }
}

void testBookLedger() {
  inkcards::BookLedger ledger;
  const uint32_t h1 = inkcards::BookLedger::computeBookHash("/Books/Dune.epub", "Dune");
  const uint32_t h2 = inkcards::BookLedger::computeBookHash("/Books/Hobbit.epub", "The Hobbit");
  TEST_CHECK(h1 != 0u && h2 != 0u && h1 != h2);
  TEST_CHECK(h1 == inkcards::BookLedger::computeBookHash("  /books/Dune.epub  ", "Ignored"));

  // v12.0: 1-5 star ratings round-trip + CRC32 + clamping.
  {
    TEST_CHECK(ledger.setRating(h1, "Dune", 5u, 20820u));
    TEST_CHECK(ledger.rating(h1) == 5u);
    TEST_CHECK(ledger.setRating(h2, "The Hobbit", 99u, 20820u));
    TEST_CHECK(ledger.rating(h2) == 5u);  // clamped to 5
    TEST_CHECK(ledger.setRating(h2, "The Hobbit", 0u, 20820u));
    TEST_CHECK(ledger.rating(h2) == 0u);  // cleared

    inkcards::MemoryWriter mw;
    TEST_CHECK(ledger.save(mw));
    inkcards::MemoryReader mr(mw.bytes());
    inkcards::BookLedger reloaded;
    TEST_CHECK(reloaded.load(mr));
    TEST_CHECK(reloaded.rating(h1) == 5u && reloaded.rating(h2) == 0u);

    // v12.0: Omnibus multi-book counting (4-book omnibus, idempotent across re-crossings).
    const uint32_t hOmni = inkcards::BookLedger::computeBookHash("/Books/Hitchhiker.epub", "Hitchhiker Omnibus");
    uint32_t booksFin = 0u;
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20820u, 25u, 4u);
    TEST_CHECK(booksFin == 1u);  // Book 1 completed at 25%
    // Re-crossing Book 1 boundary must NOT double-count.
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20821u, 20u, 4u);
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20821u, 25u, 4u);
    TEST_CHECK(booksFin == 1u);
    // Finishing Books 2, 3, 4 brings total to 4.
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20822u, 50u, 4u);
    TEST_CHECK(booksFin == 2u);
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20823u, 75u, 4u);
    TEST_CHECK(booksFin == 3u);
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20824u, 100u, 4u);
    TEST_CHECK(booksFin == 4u);
    TEST_CHECK(reloaded.find(hOmni)->isFinished());
    TEST_CHECK(reloaded.find(hOmni)->completedSubBookCount() == 4u);
    // Normal single-book EPUB unaffected (subCount < 2 returns 0).
    TEST_CHECK(reloaded.syncOmnibusProgress(h1, "Dune", 20824u, 100u, 1u) == 0u);

    // Corrupted BKLD v2 CRC32 must fall back to backup cleanly.
    std::vector<uint8_t> badBuf = mw.bytes();
    badBuf[badBuf.size() / 2u] ^= 0x40u;
    inkcards::MemoryReader badR(badBuf);
    inkcards::MemoryReader goodR(mw.bytes());
    inkcards::BookLedger recovered;
    bool usedBackup = false;
    TEST_CHECK(inkcards::BookLedger::loadWithBackup(badR, &goodR, recovered, usedBackup));
    TEST_CHECK(usedBackup && recovered.rating(h1) == 5u);
  }

  TEST_CHECK(!ledger.recordSession(h1, "Dune", 10u, 600u, 20810u, 25u, false));
  TEST_CHECK(!ledger.recordSession(h1, "Dune", 15u, 1200u, 20811u, 60u, false));
  // First finish returns true; second finish MUST return false (no double counting).
  TEST_CHECK(ledger.recordSession(h1, "Dune", 20u, 900u, 20812u, 100u, true));
  TEST_CHECK(!ledger.recordSession(h1, "Dune", 2u, 120u, 20813u, 100u, true));
  TEST_CHECK(!ledger.recordSession(h2, "The Hobbit", 8u, 360u, 20814u, 15u, false));

  const auto* r1 = ledger.find(h1);
  TEST_CHECK(r1 != nullptr && r1->totalSeconds == 2820u && r1->totalMinutes() == 47u);
  TEST_CHECK(r1->pagesRead == 47u && r1->isFinished() && r1->progressPercent == 100u);
  const auto top = ledger.topBooks(2u);
  TEST_CHECK(top.size() == 2u && top[0].bookHash == h1 && top[1].bookHash == h2);

  // CRC32 save/load round-trip and bit-flip rejection.
  inkcards::MemoryWriter mw;
  TEST_CHECK(ledger.save(mw));
  TEST_CHECK(mw.bytes().size() == inkcards::BookLedger::expectedSerializedSize(2u));
  inkcards::MemoryReader mr(mw.bytes());
  inkcards::BookLedger loaded;
  TEST_CHECK(loaded.load(mr));
  TEST_CHECK(loaded.recordCount() == 2u && loaded.find(h2) != nullptr && loaded.find(h2)->totalMinutes() == 6u);

  auto corrupt = mw.bytes();
  corrupt[corrupt.size() / 2u] ^= 0x01u;
  inkcards::MemoryReader cmr(corrupt);
  inkcards::BookLedger bad;
  TEST_CHECK(!bad.load(cmr));

  // Manual markFinished() / markUnread() toggling + no double-counting of booksFinished.
  const uint32_t h3 = inkcards::BookLedger::computeBookHash("/Books/Meditations.epub", "Meditations");
  TEST_CHECK(!ledger.isFinished(h3));
  TEST_CHECK(ledger.finishedCount() == 1u);
  TEST_CHECK(ledger.markFinished(h3, "Meditations", 20815u));
  TEST_CHECK(ledger.isFinished(h3) && ledger.finishedCount() == 2u);
  // Repeated markFinished MUST return false (no double-count).
  TEST_CHECK(!ledger.markFinished(h3, "Meditations", 20816u));
  TEST_CHECK(ledger.finishedCount() == 2u);
  // Move back to main Library via markUnread().
  TEST_CHECK(ledger.markUnread(h3));
  TEST_CHECK(!ledger.isFinished(h3) && ledger.finishedCount() == 1u);
  TEST_CHECK(!ledger.markUnread(h3));
  // v12.5: markFinished() -> markUnread() clears both finished & countedFinished so
  // ReadingStats::booksFinished decrements on unread and increments once on re-finish.
  const uint32_t hA = inkcards::BookLedger::computeBookHash("/Books/BookA.epub", "Book A");
  const uint32_t hB = inkcards::BookLedger::computeBookHash("/Books/BookB.epub", "Book B");
  inkcards::BookLedger reconLedger;
  inkcards::ReadingStats reconStats;
  if (reconLedger.markFinished(hA, "Book A", 20818u)) reconStats.booksFinished = static_cast<uint16_t>(reconLedger.totalFinishedCredits());
  if (reconLedger.markFinished(hB, "Book B", 20819u)) reconStats.booksFinished = static_cast<uint16_t>(reconLedger.totalFinishedCredits());
  TEST_CHECK(reconStats.booksFinished == 2u && reconLedger.isFinished(hA) && reconLedger.isFinished(hB));
  // Repeated markFinished / recordSession while already finished MUST NOT double-count.
  TEST_CHECK(!reconLedger.markFinished(hA, "Book A", 20819u));
  TEST_CHECK(!reconLedger.recordSession(hA, "Book A", 1u, 60u, 20819u, 100u, true));
  TEST_CHECK(reconLedger.totalFinishedCredits() == 2u);
  // Unreading decrements reconciled booksFinished immediately.
  TEST_CHECK(reconLedger.markUnread(hA) && !reconLedger.isFinished(hA));
  reconStats.booksFinished = static_cast<uint16_t>(reconLedger.totalFinishedCredits());
  TEST_CHECK(reconStats.booksFinished == 1u);
  // Re-finishing increments once (returns true because kBookFlagCountedFinished was cleared).
  TEST_CHECK(reconLedger.markFinished(hA, "Book A", 20820u));
  TEST_CHECK(reconLedger.isFinished(hA));
  reconStats.booksFinished = static_cast<uint16_t>(reconLedger.totalFinishedCredits());
  TEST_CHECK(reconStats.booksFinished == 2u);
  TEST_CHECK(!reconLedger.markFinished(hA, "Book A", 20821u));
  TEST_CHECK(reconLedger.totalFinishedCredits() == 2u);

  // v12.5: Omnibus at 25% (1/5 sub-books done, finished == false) preserves totalFinishedCredits() == 1.
  inkcards::BookLedger omniLedger;
  const uint32_t hOmni5 = inkcards::BookLedger::computeBookHash("/Books/FiveBookOmni.epub", "Five Book Omni");
  TEST_CHECK(omniLedger.syncOmnibusProgress(hOmni5, "Five Book Omni", 20820u, 25u, 5u) == 1u);
  TEST_CHECK(omniLedger.find(hOmni5) != nullptr && !omniLedger.find(hOmni5)->isFinished());
  TEST_CHECK(omniLedger.find(hOmni5)->completedSubBookCount() == 1u);
  TEST_CHECK(omniLedger.totalFinishedCredits() == 1u);
  // Marking partial omnibus unread clears omnibusDoneMask and drops credits to 0.
  TEST_CHECK(omniLedger.markUnread(hOmni5));
  TEST_CHECK(omniLedger.totalFinishedCredits() == 0u);
  TEST_CHECK(!omniLedger.markUnread(hOmni5));

  // In-progress non-finished non-omnibus book: markUnread() clears progressPercent and returns true.
  inkcards::BookLedger progLedger;
  const uint32_t hProg = inkcards::BookLedger::computeBookHash("/Books/InProgress.epub", "In Progress");
  TEST_CHECK(!progLedger.recordSession(hProg, "In Progress", 10u, 300u, 20820u, 42u, false));
  TEST_CHECK(progLedger.find(hProg)->progressPercent == 42u && !progLedger.isFinished(hProg));
  TEST_CHECK(progLedger.markUnread(hProg));
  TEST_CHECK(progLedger.find(hProg)->progressPercent == 0u && !progLedger.isFinished(hProg));
  TEST_CHECK(!progLedger.markUnread(hProg));
}

void testSeededDeckShuffle() {
  std::vector<std::pair<std::string, std::string>> cards;
  for (int i = 0; i < 20; ++i) {
    cards.emplace_back("Q" + std::to_string(i), "A" + std::to_string(i));
  }
  const auto bytes = makeDeckBytes("ShuffleTest", static_cast<uint32_t>(cards.size()), cards);
  inkcards::MemoryReader reader(bytes);
  inkcards::DeckReader deck(reader);
  TEST_CHECK(deck.open());
  const uint32_t total = deck.cardCount();
  TEST_CHECK(total == 20u);

  inkcards::ReviewStore store;
  auto collectOrder = [&](uint32_t seed) {
    inkcards::SessionConfig cfg;
    cfg.includeAll = true;
    cfg.shuffleSeed = seed;
    inkcards::Session s(deck, store, cfg);
    TEST_CHECK(s.build(100u));
    std::vector<uint32_t> out;
    while (s.hasCurrent()) {
      out.push_back(s.currentIndex());
      s.grade(inkcards::GRADE_GOOD, 100u);
    }
    return out;
  };

  // Seed 0 = natural deck order (0, 1, 2, ..., total-1).
  const auto nat = collectOrder(0u);
  TEST_CHECK(nat.size() == total);
  for (uint32_t i = 0u; i < total; ++i) TEST_CHECK(nat[i] == i);

  // Seeded permutation covers every card exactly once (no drops, no duplicates).
  const auto s1a = collectOrder(0xA5A55A5Au);
  const auto s1b = collectOrder(0xA5A55A5Au);
  const auto s2 = collectOrder(0x12345678u);
  TEST_CHECK(s1a.size() == total && s1b.size() == total && s2.size() == total);
  TEST_CHECK(s1a == s1b);  // Resume with same seed reproduces exact card sequence.
  TEST_CHECK(s1a != nat);
  TEST_CHECK(s1a != s2);
  std::vector<uint8_t> seen(total, 0u);
  for (uint32_t idx : s1a) {
    TEST_CHECK(idx < total);
    TEST_CHECK(seen[idx] == 0u);
    seen[idx] = 1u;
  }
}

void testNormalStudyRespectsDueAndNewCap() {
  auto bytes = makeDeckBytes("CapTest", 5, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}, {"Q4", "A4"}, {"Q5", "A5"}});
  inkcards::MemoryReader mr(bytes);
  inkcards::DeckReader dr(mr);
  TEST_CHECK(dr.open());

  inkcards::ReviewStore st;
  inkcards::SessionConfig cfg;
  cfg.newCardsPerDay = 2u;
  cfg.flaggedOnly = false;
  cfg.includeAll = false;

  inkcards::Session sess(dr, st, cfg);
  TEST_CHECK(sess.build(1000u));
  // Only 2 new cards queued (respecting dailyNewCap = 2), not all 5 cards.
  TEST_CHECK(sess.stats().newCards == 2u);
  TEST_CHECK(sess.stats().dueReviews == 0u);
  TEST_CHECK(sess.stats().remaining == 2u);

  // Grade both cards Good so they are scheduled in the future (not due today).
  TEST_CHECK(sess.hasCurrent());
  sess.grade(inkcards::GRADE_GOOD, 1000u);
  TEST_CHECK(sess.hasCurrent());
  sess.grade(inkcards::GRADE_GOOD, 1000u);
  TEST_CHECK(!sess.hasCurrent());

  // Rebuilding on the same day with includeAll = false yields 0 due and 0 new.
  inkcards::Session sess2(dr, st, cfg);
  TEST_CHECK(sess2.build(1000u));
  TEST_CHECK(sess2.stats().remaining == 0u);
}

void testWeekStatsSunSatAlignment() {
  // v12.6: Sun-Sat calendar week alignment (1970-01-01 = Thursday (4)).
  // Dec 29, 2026 (epochDay = 20816) is Tuesday -> dow = (20816 + 4) % 7 = 2.
  inkcards::ReadingStats rs;
  const uint32_t tuesday = 20816u;
  rs.recordSessionSeconds(tuesday - 3u, 5u, 10u * 60u, "Prev Sat", 10u, false);   // prior week (excluded)
  rs.recordSessionSeconds(tuesday - 2u, 20u, 120u * 60u, "Sun Book", 20u, false);  // Sun
  rs.recordSessionSeconds(tuesday - 1u, 30u, 150u * 60u, "Mon Book", 30u, false);  // Mon
  rs.recordSessionSeconds(tuesday, 8u, 27u * 60u, "Tue Book", 40u, false);         // Tue (today)
  TEST_CHECK(rs.lastReadDay == tuesday);

  uint32_t weekMins[7] = {0u, 0u, 0u, 0u, 0u, 0u, 0u};
  uint32_t weekTotal = 0u;
  const int dow = static_cast<int>((rs.lastReadDay + 4u) % 7u);
  TEST_CHECK(dow == 2);
  for (int slot = 0; slot <= dow; ++slot) {
    const uint32_t daysAgo = static_cast<uint32_t>(dow - slot);
    const uint32_t wm = rs.minsForDaysAgo(daysAgo);
    weekMins[slot] = wm;
    weekTotal += wm;
  }
  TEST_CHECK(weekMins[0] == 120u);
  TEST_CHECK(weekMins[1] == 150u);
  TEST_CHECK(weekMins[2] == 27u);
  TEST_CHECK(weekMins[3] == 0u && weekMins[4] == 0u && weekMins[5] == 0u && weekMins[6] == 0u);
  TEST_CHECK(weekTotal == 297u);  // strictly excludes -3d (10m)
}

void testYearStatsMonthBucketingAndGhostSanitization() {
  // v12.8: Dec 29, 2026 (epochDay = 20816) with 4 days of December reading +
  // bogus October ghost bucket (monthlyMins[9] = 180) where totalMinutes only equals Dec sum.
  inkcards::ReadingStats rs;
  const uint32_t dec29 = 20816u;
  rs.recordSessionSeconds(dec29 - 3u, 50u, 60u * 60u, "Dec Book", 20u, false);
  rs.recordSessionSeconds(dec29 - 2u, 80u, 120u * 60u, "Dec Book", 40u, false);
  rs.recordSessionSeconds(dec29 - 1u, 90u, 141u * 60u, "Dec Book", 70u, false);
  rs.recordSessionSeconds(dec29, 40u, 27u * 60u, "Dec Book", 85u, false);
  const uint32_t decSum = 60u + 120u + 141u + 27u;
  TEST_CHECK(rs.totalMinutes == decSum);
  TEST_CHECK(rs.yearlyMinutes[11] == decSum);
  TEST_CHECK(rs.yearlyMinutes[9] == 0u);

  // Inject bogus October ghost bucket (e.g., from pre-NTP clock glitch)
  rs.yearlyMinutes[9] = 180u;
  TEST_CHECK(rs.yearlyMinutesSum() > rs.totalMinutes);
  rs.sanitizeYearlyBuckets();
  TEST_CHECK(rs.yearlyMinutes[9] == 0u);
  TEST_CHECK(rs.yearlyMinutes[11] == decSum);

  // v12.11: Legacy (day / 30) % 12 == 9 bug where sum(yearlyMinutes) == totalMinutes
  // (116m mis-bucketed into Oct [9] + 232m in Dec [11] == 348m total, all within 30d).
  inkcards::ReadingStats leg;
  leg.recordSessionSeconds(dec29 - 3u, 50u, 5u * 60u, "Dec Book", 10u, false);
  leg.recordSessionSeconds(dec29 - 2u, 200u, 153u * 60u, "Dec Book", 35u, false);
  leg.recordSessionSeconds(dec29 - 1u, 300u, 163u * 60u, "Dec Book", 75u, false);
  leg.recordSessionSeconds(dec29, 166u, 27u * 60u, "Dec Book", 90u, false);
  TEST_CHECK(leg.totalMinutes == 348u && leg.totalPages == 716u);
  leg.yearlyMinutes[9] = 116u;
  leg.yearlyMinutes[11] = 232u;
  leg.yearlyPages[9] = 291u;
  leg.yearlyPages[11] = 425u;
  TEST_CHECK(leg.yearlyMinutesSum() == leg.totalMinutes);
  TEST_CHECK(leg.yearlyPagesSum() == leg.totalPages);
  leg.sanitizeYearlyBuckets();
  TEST_CHECK(leg.yearlyMinutes[9] == 0u && leg.yearlyMinutes[11] == 348u);
  TEST_CHECK(leg.yearlyPages[9] == 0u && leg.yearlyPages[11] == 716u);
}

void testArticleStrippedMonogramLogic() {
  auto mono = [](const std::string& title) -> std::string {
    char out[3] = {};
    inkcards::formatArticleStrippedMonogram(title, out);
    return std::string(out);
  };
  TEST_CHECK(mono("The Hitchhiker's Guide to the Galaxy") == "HG");
  TEST_CHECK(mono("The Hitchhiker\xE2\x80\x99s Guide to the Galaxy") == "HG");
  TEST_CHECK(mono("Atlas Shrugged") == "AS");
  TEST_CHECK(mono("The Anarchist Cookbook") == "AC");
  TEST_CHECK(mono("The Count of Monte Cristo") == "CM");
  TEST_CHECK(mono("The Forgotten Soldier") == "FS");
  TEST_CHECK(mono("\xE2\x80\x99") == "BK");
  TEST_CHECK(mono("\xE2\x80\x99Test") == "TE");
  TEST_CHECK(mono("Dune") == "DU");
}

void testMorningEditionBoilerplateFilter() {
  TEST_CHECK(!x4c::isMorningEditionBoilerplate("Local council approves transit expansion"));
  TEST_CHECK(!x4c::isMorningEditionBoilerplate("Global markets tumble after central bank guidance"));
  TEST_CHECK(!x4c::isMorningEditionBoilerplate("Severe weather warning issued across valley counties"));
  TEST_CHECK(!x4c::isMorningEditionBoilerplate("Sports betting revenue sets quarterly state record"));
  TEST_CHECK(!x4c::isMorningEditionBoilerplate("Consumer price index ticks higher in latest report"));
  TEST_CHECK(!x4c::isMorningEditionBoilerplate("Editorial board resigns over newsroom policy shift"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Cover"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("  local  "));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Markets"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("WEATHER"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Sports"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Index"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Editorial"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Front Page"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Corroborated Wire"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Table of Contents"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("The Morning Edition"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Daily Briefing"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Masthead"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("I. Front Page Briefing For Readers"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("X. Final Wire Summary Of Today"));
  TEST_CHECK(x4c::isMorningEditionBoilerplate("Too short line"));

  std::string iso;
  std::string lbl;
  TEST_CHECK(x4c::parseMorningEditionDate("Morning_Edition_2024-02-29.epub", iso, lbl));
  TEST_CHECK(iso == "2024-02-29" && lbl == "Feb 29, 2024");
  TEST_CHECK(!x4c::parseMorningEditionDate("Morning_Edition_2025-02-29.epub", iso, lbl));
  TEST_CHECK(!x4c::parseMorningEditionDate("Morning_Edition_2026-13-01.EPUB", iso, lbl));
  TEST_CHECK(!x4c::parseMorningEditionDate("Morning_Edition_2026-12-30.txt", iso, lbl));

  const uint32_t today = inkcards::epochDayFromCivil(2026, 12, 30);
  TEST_CHECK(today != 0u);
  TEST_CHECK(!x4c::shouldArchiveMorningEdition("Morning_Edition_2026-12-23.epub", 0u));
  TEST_CHECK(x4c::shouldArchiveMorningEdition("Morning_Edition_2026-12-23.epub", today));
  TEST_CHECK(x4c::shouldArchiveMorningEdition("Morning_Edition_2026-12-01.EPUB", today));
  TEST_CHECK(!x4c::shouldArchiveMorningEdition("Morning_Edition_2026-12-24.epub", today));
  TEST_CHECK(!x4c::shouldArchiveMorningEdition("Morning_Edition_2026-12-30.epub", today));
  TEST_CHECK(!x4c::shouldArchiveMorningEdition("Morning_Edition_2027-01-02.epub", today));
  TEST_CHECK(!x4c::shouldArchiveMorningEdition("Morning_Edition_2026-12-01.txt", today));

  TEST_CHECK(x4c::stripMorningWeatherCity("TUCSON \xC2\xB7 60\xC2\xB0" "F (73\xC2\xB0 / 40\xC2\xB0) \xC2\xB7 RAIN 0%") ==
             "60\xC2\xB0" "F (73\xC2\xB0 / 40\xC2\xB0) \xC2\xB7 RAIN 0%");
  TEST_CHECK(x4c::stripMorningWeatherCity("tucson - 55F") == "55F");
  TEST_CHECK(x4c::stripMorningWeatherCity("PHOENIX - 80F") == "PHOENIX - 80F");

  TEST_CHECK(x4c::morningHeadlineDedupKey("Blizzard conditions and flooding hit California while...") ==
             x4c::morningHeadlineDedupKey("Blizzard conditions and flooding hit California while southern"));
  TEST_CHECK(x4c::morningHeadlineDedupKey("Russia & Ukraine! 2-day") == "russiaukraine2day");

  std::string stoicQuote;
  x4c::extractStoicQuote("<blockquote class=\"stoic-quote\"><p>\xE2\x80\x9CStop wandering about!\xE2\x80\x9D</p></blockquote>",
                         stoicQuote);
  TEST_CHECK(stoicQuote == "\xE2\x80\x9CStop wandering about!\xE2\x80\x9D");

  x4c::MorningFrontMeta fm6;
  const std::string front6 =
      "<div class=\"index-row\"><a>I. Front Page</a><span class=\"count-note\">(6)</span></div>"
      "<div class=\"index-row\"><a>II. Tucson &amp; AZ</a><span class=\"count-note\">(5)</span></div>"
      "<div class=\"index-row\"><a>III. Tech &amp; AI</a><span class=\"count-note\">(4)</span></div>"
      "<div class=\"index-row\"><a>IV. Science &amp; Ideas</a><span class=\"count-note\">(5)</span></div>"
      "<div class=\"index-row\"><a>V. Economics</a><span class=\"count-note\">(5)</span></div>"
      "<div class=\"index-row\"><a>VI. Sports</a><span class=\"count-note\">(4)</span></div>";
  x4c::extractMorningFrontMeta(front6, fm6);
  TEST_CHECK(fm6.sections.size() == 6u);
  TEST_CHECK(fm6.sections[5].name == "Sports" && fm6.sections[5].count == "4");
}

void testSanitizeYearlyBucketsPreservesHistory() {
  // 1. When !allIn30d and yearlySum <= total, >30-day history stays completely untouched.
  {
    inkcards::ReadingStats rs;
    const uint32_t dec29 = 20816u;
    rs.recordSessionSeconds(dec29, 30u, 60u * 60u, "Recent Book", 20u, false);
    rs.totalMinutes = 700u;
    rs.totalPages = 1300u;
    rs.yearlyMinutes[8] = 300u;
    rs.yearlyMinutes[9] = 280u;
    rs.yearlyMinutes[11] = 120u;
    rs.yearlyPages[8] = 600u;
    rs.yearlyPages[9] = 550u;
    rs.yearlyPages[11] = 150u;
    rs.sanitizeYearlyBuckets();
    TEST_CHECK(rs.yearlyMinutes[8] == 300u && rs.yearlyMinutes[9] == 280u && rs.yearlyMinutes[11] == 120u);
    TEST_CHECK(rs.yearlyPages[8] == 600u && rs.yearlyPages[9] == 550u && rs.yearlyPages[11] == 150u);
  }
  // 2. When !allIn30d and yearlySum > total, trim ONLY excess from out-of-window months (never wipe to 30d ring).
  {
    inkcards::ReadingStats rs;
    const uint32_t dec29 = 20816u;
    rs.recordSessionSeconds(dec29, 30u, 60u * 60u, "Recent Book", 20u, false);
    rs.totalMinutes = 600u;
    rs.totalPages = 1200u;
    rs.yearlyMinutes[8] = 300u;
    rs.yearlyMinutes[9] = 280u;
    rs.yearlyMinutes[11] = 120u;  // sum = 700 > 600 (excess 100 trimmed from Sep)
    rs.yearlyPages[8] = 600u;
    rs.yearlyPages[9] = 550u;
    rs.yearlyPages[11] = 150u;    // sum = 1300 > 1200 (excess 100 trimmed from Sep)
    rs.sanitizeYearlyBuckets();
    TEST_CHECK(rs.yearlyMinutesSum() == 600u && rs.yearlyMinutes[8] == 200u &&
               rs.yearlyMinutes[9] == 280u && rs.yearlyMinutes[11] == 120u);
    TEST_CHECK(rs.yearlyPagesSum() == 1200u && rs.yearlyPages[8] == 500u &&
               rs.yearlyPages[9] == 550u && rs.yearlyPages[11] == 150u);
  }
  // 3. Legitimate >30-day multi-month totals spanning the whole year stay untouched when ring != total.
  {
    inkcards::ReadingStats rs;
    const uint32_t dec29 = 20816u;
    rs.recordSessionSeconds(dec29, 25u, 45u * 60u, "Winter Book", 15u, false);
    rs.totalMinutes = 1045u;
    rs.totalPages = 2025u;
    rs.yearlyMinutes[0] = 200u;
    rs.yearlyMinutes[3] = 300u;
    rs.yearlyMinutes[6] = 250u;
    rs.yearlyMinutes[9] = 250u;
    rs.yearlyMinutes[11] = 45u;
    rs.yearlyPages[0] = 400u;
    rs.yearlyPages[3] = 600u;
    rs.yearlyPages[6] = 500u;
    rs.yearlyPages[9] = 500u;
    rs.yearlyPages[11] = 25u;
    rs.sanitizeYearlyBuckets();
    TEST_CHECK(rs.yearlyMinutes[0] == 200u && rs.yearlyMinutes[3] == 300u &&
               rs.yearlyMinutes[6] == 250u && rs.yearlyMinutes[9] == 250u &&
               rs.yearlyMinutes[11] == 45u);
    TEST_CHECK(rs.yearlyPages[0] == 400u && rs.yearlyPages[3] == 600u &&
               rs.yearlyPages[6] == 500u && rs.yearlyPages[9] == 500u &&
               rs.yearlyPages[11] == 25u);
  }
  // 4. When excess remains after trimming dist > 1 and current month, finish trimming dist == 1
  //    while keeping totalMinutes / totalPages authoritative.
  {
    inkcards::ReadingStats rs;
    const uint32_t dec29 = 20816u;
    rs.recordSessionSeconds(dec29, 20u, 30u * 60u, "Adjacent Book", 10u, false);
    rs.totalMinutes = 100u;
    rs.totalPages = 200u;
    rs.yearlyMinutes[8] = 40u;   // sum=300, total=100, excess=200; dist > 1 dropped first (rem 160)
    rs.yearlyMinutes[10] = 200u; // dist == 1 trimmed last after Dec (160 - 60 = 100 dropped -> 100 left)
    rs.yearlyMinutes[11] = 60u;  // curMonth dropped second (rem 100)
    rs.yearlyPages[8] = 50u;     // sum=450, total=200, excess=250; dist > 1 dropped first (rem 200)
    rs.yearlyPages[10] = 300u;   // dist == 1 trimmed last after Dec (200 - 100 = 100 dropped -> 200 left)
    rs.yearlyPages[11] = 100u;   // curMonth dropped second (rem 100)
    rs.sanitizeYearlyBuckets();
    TEST_CHECK(rs.totalMinutes == 100u && rs.yearlyMinutesSum() == 100u);
    TEST_CHECK(rs.yearlyMinutes[8] == 0u && rs.yearlyMinutes[11] == 0u && rs.yearlyMinutes[10] == 100u);
    TEST_CHECK(rs.totalPages == 200u && rs.yearlyPagesSum() == 200u);
    TEST_CHECK(rs.yearlyPages[8] == 0u && rs.yearlyPages[11] == 0u && rs.yearlyPages[10] == 200u);
  }
}

void testOmnibusActivePartAndHash() {
  TEST_CHECK(inkcards::computeActiveOmnibusPart(0u, 0u, 0u) == 0u);
  TEST_CHECK(inkcards::computeActiveOmnibusPart(0u, 1u, 50u) == 0u);
  TEST_CHECK(inkcards::computeActiveOmnibusPart(0u, 5u, 0u) == 1u);
  TEST_CHECK(inkcards::computeActiveOmnibusPart(1u, 5u, 25u) == 2u);
  TEST_CHECK(inkcards::computeActiveOmnibusPart(4u, 5u, 85u) == 5u);
  TEST_CHECK(inkcards::computeActiveOmnibusPart(5u, 5u, 100u) == 5u);
  TEST_CHECK(inkcards::computeActiveOmnibusPart(2u, 5u, 99u) == 5u);
  // Byte-for-byte FNV-1a 32-bit hash parity with tools/build_omni_covers.py (synthetic paths).
  TEST_CHECK(inkcards::BookLedger::computeBookHash(
                 "/Books/Sci-Fi/Series Omnibus (1-5) - Author One.epub", "") == 0xbfc6b2ebu);
  TEST_CHECK(inkcards::BookLedger::computeBookHash(
                 "/Books/History/Collected Essays - Author Two.epub", "") == 0xc0d8c8d5u);
  TEST_CHECK(inkcards::BookLedger::computeBookHash(
                 "/Books/Fantasy/Trilogy Pack (1-3) - Author Three.epub", "") == 0xd4b3f7f7u);
}

void testV13CoreRegressions() {
  // 1. SystemPrefs round-trip, sanitize, CRC32 & backup recovery.
  {
    inkcards::SystemPrefs sp;
    sp.themeId = 0u;
    sp.refreshCadenceIdx = 2u;
    sp.deckShuffle = 1u;
    sp.sleepPolarityMode = inkcards::kSleepModePin;
    sp.pinnedSleepSlot = 11u;
    sp.sleepArtMask = 0x0AA5u;
    inkcards::MemoryWriter mw;
    TEST_CHECK(sp.save(mw));
    TEST_CHECK(mw.bytes().size() == inkcards::SystemPrefs::kTotalSize);
    inkcards::MemoryReader mr(mw.bytes());
    TEST_CHECK(inkcards::SystemPrefs::verifyCrc(mr));
    inkcards::SystemPrefs back;
    TEST_CHECK(back.load(mr));
    TEST_CHECK(back.themeId == 0u && back.refreshCadenceIdx == 2u && back.deckShuffle == 1u);
    TEST_CHECK(back.sleepPolarityMode == inkcards::kSleepModePin && back.pinnedSleepSlot == 11u);
    TEST_CHECK(back.sleepArtMask == 0x0AA5u);

    auto bad = mw.bytes();
    bad[5] ^= 0xFFu;
    inkcards::MemoryReader pr(bad);
    inkcards::MemoryReader bk(mw.bytes());
    inkcards::SystemPrefs rec;
    bool usedBk = false;
    TEST_CHECK(inkcards::SystemPrefs::loadWithBackup(pr, &bk, rec, usedBk));
    TEST_CHECK(usedBk && rec.themeId == 0u);

    inkcards::SystemPrefs dirty;
    dirty.themeId = 9u;
    dirty.refreshCadenceIdx = 9u;
    dirty.sleepPolarityMode = 9u;
    dirty.pinnedSleepSlot = 12u;
    dirty.sleepArtMask = 0u;
    dirty.sanitize();
    TEST_CHECK(dirty.themeId == 1u && dirty.refreshCadenceIdx == 0u);
    TEST_CHECK(dirty.sleepPolarityMode == inkcards::kSleepModeCycle &&
               dirty.pinnedSleepSlot == inkcards::kSleepSlotUnpinned);
    TEST_CHECK(dirty.sleepArtMask == inkcards::kSleepArtFullMask);
  }

  // 2. Bounded undo Snapshot, alternativesNeeded, sampleCards, ExamSession & Practice mode.
  static_assert(sizeof(inkcards::Session::Snapshot) <= 64u, "Undo must stay bounded");
  static_assert(inkcards::alternativesNeeded(false) == 3u, "MC/Exam needs 3 distractors");
  static_assert(inkcards::alternativesNeeded(true) == 1u, "T/F needs 1 distractor");
  {
    TestRng randomSource(1234u);
    for (uint32_t n : {0u, 1u, 14u, 15u, 16u, 10000u}) {
      const auto ids = inkcards::sampleCards(n, 15u, [&]() { return randomSource.next(); });
      TEST_CHECK(ids.size() == (n < 15u ? n : 15u));
      for (size_t i = 0u; i < ids.size(); ++i) {
        TEST_CHECK(ids[i] < n);
        for (size_t j = 0u; j < i; ++j) TEST_CHECK(ids[i] != ids[j]);
      }
    }
    inkcards::ExamSession timed;
    timed.start(4u, 120u, 0u);
    TEST_CHECK(!timed.isExpired(119u) && timed.isExpired(120u) && timed.isExpired(121u));
    timed.recordAnswer(0u, true);
    timed.finish(120u);
    timed.recordAnswer(1u, true);
    TEST_CHECK(timed.answeredCount() == 1u && timed.scorePercent() == 25u);
    auto data = makeDeckBytes("Practice", 3, {{"A", "a"}, {"B", "b"}, {"C", "c"}});
    inkcards::MemoryReader reader(data);
    inkcards::DeckReader deck(reader);
    TEST_CHECK(deck.open());
    inkcards::ReviewStore history;
    inkcards::SessionConfig config;
    config.newCardsPerDay = 1u;
    inkcards::Session due(deck, history, config);
    TEST_CHECK(due.build(42u) && due.queueSize() == 1u);
    due.grade(inkcards::GRADE_GOOD, 42u);
    TEST_CHECK(due.build(42u) && !due.hasCurrent());
    const auto expected = history;
    config.includeAll = true;
    inkcards::Session practice(deck, history, config);
    TEST_CHECK(practice.build(42u) && practice.queueSize() == 3u);
    for (int i = 0; i < 3; ++i) practice.practiceNext();
    TEST_CHECK(!practice.hasCurrent() && storesEqual(expected, history));
    TEST_CHECK(practice.build(42u));
    const auto checkpoint = practice.snapshot();
    practice.grade(inkcards::GRADE_AGAIN, 43u);
    const auto flaggedId = practice.currentCardId();
    history.setFlagged(flaggedId, true);
    practice.restore(checkpoint);
    TEST_CHECK(history.isFlagged(flaggedId) && history.lastReviewDay == 42u);
    TEST_CHECK(practice.queueSize() == 3u && practice.currentIndex() == 0u);
  }

  // 3. Flagged unstudied card is NOT due and setFlagged(false) erases flag-only record.
  {
    auto data = makeDeckBytes("FlagTest", 2, {{"Q1", "A1"}, {"Q2", "A2"}});
    inkcards::MemoryReader r(data);
    inkcards::DeckReader d(r);
    TEST_CHECK(d.open());
    inkcards::ReviewStore st;
    st.setFlagged(1u, true);
    TEST_CHECK(st.recordCount() == 1u && st.dueCount(100u) == 0u);
    const auto* sc = st.find(1u);
    TEST_CHECK(sc != nullptr && !inkcards::isDue(*sc, 100u));
    inkcards::SessionConfig cfg;
    cfg.newCardsPerDay = 0u;
    inkcards::Session s(d, st, cfg);
    TEST_CHECK(s.build(100u) && s.queueSize() == 0u);
    st.setFlagged(1u, false);
    TEST_CHECK(st.recordCount() == 0u);
  }

  // 4. Fixed-point SM-2 easiness cap <= 5000 & dueDay saturation.
  {
    inkcards::CardSchedule s;
    for (int i = 0; i < 50; ++i) {
      s = inkcards::sm2Apply(s, inkcards::GRADE_EASY, 0xFFFFFFFEu);
      TEST_CHECK(s.easinessMilli <= inkcards::kMaxEasinessMilli);
      TEST_CHECK(s.dueDay >= 0xFFFFFFFEu);
    }
  }

  // 5. BookLedger markFinished sets omnibus bits, 99% parity, shrink, reject bookHash == 0.
  {
    inkcards::BookLedger bl;
    const uint32_t bh = inkcards::BookLedger::computeBookHash("/Books/Omni.epub", "Omni");
    TEST_CHECK(bl.syncOmnibusProgress(bh, "Omni", 20800u, 99u, 5u) == 5u);
    TEST_CHECK(bl.find(bh)->completedSubBookCount() == 5u && bl.find(bh)->isFinished());
    TEST_CHECK(bl.markUnread(bh) && bl.find(bh)->progressPercent == 0u &&
               bl.find(bh)->omnibusDoneMask == 0u);
    TEST_CHECK(bl.syncOmnibusProgress(bh, "Omni", 20801u, 50u, 3u) == 1u);
    TEST_CHECK(bl.find(bh)->omnibusSubCount == 3u);
    TEST_CHECK(bl.markFinished(bh, "Omni", 20802u));
    TEST_CHECK(bl.find(bh)->completedSubBookCount() == 3u);
    // Reject bookHash == 0 in BookLedger::load()
    inkcards::MemoryWriter mw;
    TEST_CHECK(bl.save(mw));
    auto z = mw.bytes();
    z[12] = 0u; z[13] = 0u; z[14] = 0u; z[15] = 0u;
    const uint32_t crc = inkcards::crc32Bytes(z.data(), z.size() - 4u);
    inkcards::writeU32Le(&z[z.size() - 4u], crc);
    inkcards::MemoryReader zr(z);
    inkcards::BookLedger rejected;
    TEST_CHECK(!rejected.load(zr));
  }

  // 6. ReadingStats: epochDay < 3 rollover safety, goal-gated streak, unset RTC jump, backward clock, A->B->A, advanceManualDay.
  {
    inkcards::ReadingStats rs;
    rs.recordSession(1u, 5u, 60u, "A", 10u, false);
    rs.rolloverToDay(2u);
    rs.recordSession(2u, 6u, 30u, "B", 10u, false);
    TEST_CHECK(rs.streakDays == 1u);  // 30m < 60m goal must not extend streak
    rs.recordSession(2u, 7u, 30u, "A", 20u, false);
    TEST_CHECK(rs.booksStarted == 2u);
    TEST_CHECK(rs.streakDays == 2u);  // 30m + 30m == 60m crosses goal once
    rs.rolloverToDay(20820u);
    TEST_CHECK(rs.streakDays == 2u && rs.todayPages == 0u && rs.monthlyPages() == 0u);
    rs.recordSession(20820u, 10u, 60u, "A", 30u, false);
    TEST_CHECK(rs.streakDays == 2u);
    const uint32_t pagesBefore = rs.todayPages;
    rs.recordSession(20810u, 4u, 5u, "A", 30u, false);
    TEST_CHECK(rs.todayPages == pagesBefore && rs.totalPages == 32u);
    (void)rs.advanceManualDay();
    TEST_CHECK(rs.streakDays == 2u);
    (void)rs.advanceManualDay();
    TEST_CHECK(rs.streakDays == 0u);
  }
  // 6b. Exact 5m / 153m / 163m / 63m daily-goal streak sequence (day 1 < 60m => 3d streak, best 3d).
  {
    inkcards::ReadingStats gs;
    gs.recordSession(20813u, 10u, 5u, "Book", 5u, false);
    TEST_CHECK(gs.streakDays == 0u && gs.bestStreakDays == 0u);
    gs.recordSession(20814u, 100u, 153u, "Book", 15u, false);
    TEST_CHECK(gs.streakDays == 1u && gs.bestStreakDays == 1u);
    gs.recordSession(20815u, 120u, 163u, "Book", 25u, false);
    TEST_CHECK(gs.streakDays == 2u && gs.bestStreakDays == 2u);
    gs.recordSession(20816u, 50u, 63u, "Book", 28u, false);
    TEST_CHECK(gs.streakDays == 3u && gs.bestStreakDays == 3u);
    // Partial day (59m) neither extends nor immediately drops today's 3d streak, then resets on next rollover.
    gs.recordSession(20817u, 20u, 59u, "Book", 30u, false);
    TEST_CHECK(gs.streakDays == 3u && gs.bestStreakDays == 3u);
    gs.rolloverToDay(20818u);
    TEST_CHECK(gs.streakDays == 0u && gs.bestStreakDays == 3u);
  }

  // 6c. Save/reload between unset-RTC rollover and first (split) session preserves streak guard & pct.
  {
    inkcards::ReadingStats rs;
    rs.recordSession(1u, 10u, 60u, "Book", 37u, false);
    TEST_CHECK(rs.streakDays == 1u && rs.lastBookPercent == 37u);
    rs.rolloverToDay(20820u);
    TEST_CHECK(rs.streakDays == 1u && rs.todayMinutes == 0u);

    // Zero-minute session on the same day must not lose the guard.
    rs.recordSessionSeconds(20820u, 0u, 20u, "Book", 37u, false);

    inkcards::MemoryWriter mw;
    TEST_CHECK(rs.save(mw));
    TEST_CHECK(mw.bytes().size() == inkcards::kReadingStatsTotalSize);
    inkcards::MemoryReader mr(mw.bytes());
    TEST_CHECK(inkcards::ReadingStats::verifyCrc(mr));
    inkcards::ReadingStats reloaded;
    TEST_CHECK(reloaded.load(mr));
    TEST_CHECK(reloaded.lastBookPercent == 37u && reloaded.streakDays == 1u);

    // Split 30m + 30m on day 20820 must NOT double-bump streakDays (stays 1).
    reloaded.recordSession(20820u, 5u, 30u, "Book", 40u, false);
    TEST_CHECK(reloaded.streakDays == 1u && reloaded.todayMinutes == 30u);
    reloaded.recordSession(20820u, 5u, 30u, "Book", 45u, false);
    TEST_CHECK(reloaded.streakDays == 1u && reloaded.todayMinutes == 60u);

    // Next real calendar day (20821) clears the guard and allows normal bump 1 -> 2.
    reloaded.recordSession(20821u, 10u, 60u, "Book", 55u, false);
    TEST_CHECK(reloaded.streakDays == 2u && reloaded.bestStreakDays == 2u);
  }
  // 6d. Unset-RTC rollover when goal was NOT met yet still lets first valid-RTC day earn streak.
  {
    inkcards::ReadingStats rs;
    rs.recordSession(1u, 5u, 20u, "Book", 10u, false);
    TEST_CHECK(rs.streakDays == 0u);
    rs.rolloverToDay(20820u);
    inkcards::MemoryWriter mw;
    TEST_CHECK(rs.save(mw));
    inkcards::MemoryReader mr(mw.bytes());
    inkcards::ReadingStats reloaded;
    TEST_CHECK(reloaded.load(mr));
    reloaded.recordSession(20820u, 15u, 60u, "Book", 25u, false);
    TEST_CHECK(reloaded.streakDays == 1u);
  }
  // 6e. Same-week multi-day rollover clears only skipped days (+ today); week boundary & delta >= 7 clear all 7.
  {
    inkcards::ReadingStats wk;
    // 20814 = Sun (0), 20815 = Mon (1), 20816 = Tue (2), 20819 = Fri (5), 20820 = Sat (6), 20821 = Sun (0)
    wk.pagesPerDay[3] = 99u;  // stale last-week Wed
    wk.pagesPerDay[4] = 88u;  // stale last-week Thu
    wk.pagesPerDay[5] = 77u;  // stale last-week Fri
    wk.pagesPerDay[6] = 66u;  // stale last-week Sat
    wk.minsPerDay[3] = 99u;
    wk.minsPerDay[4] = 88u;
    wk.minsPerDay[5] = 77u;
    wk.minsPerDay[6] = 66u;
    wk.lastReadDay = 20814u;  // Sun (0)
    wk.pagesPerDay[0] = 10u;
    wk.minsPerDay[0] = 15u;
    // Roll forward Sun -> Tue (delta = 2): clears Mon (1) & Tue (2), leaves Sun (0) intact.
    wk.rolloverToDay(20816u);
    TEST_CHECK(wk.pagesPerDay[0] == 10u && wk.minsPerDay[0] == 15u);
    TEST_CHECK(wk.pagesPerDay[1] == 0u && wk.pagesPerDay[2] == 0u);
    TEST_CHECK(wk.minsPerDay[1] == 0u && wk.minsPerDay[2] == 0u);
    wk.pagesPerDay[2] = 20u;
    wk.minsPerDay[2] = 30u;
    // Roll forward Tue -> Fri (delta = 3): clears Wed (3), Thu (4), Fri (5); keeps Sun (0) & Tue (2).
    wk.rolloverToDay(20819u);
    TEST_CHECK(wk.pagesPerDay[0] == 10u && wk.pagesPerDay[2] == 20u);
    TEST_CHECK(wk.pagesPerDay[3] == 0u && wk.pagesPerDay[4] == 0u && wk.pagesPerDay[5] == 0u);
    TEST_CHECK(wk.minsPerDay[3] == 0u && wk.minsPerDay[4] == 0u && wk.minsPerDay[5] == 0u);
    // Cross into next week Fri -> Sun (delta = 2 >= 7 - 5): clears all 7 slots.
    wk.rolloverToDay(20821u);
    for (size_t i = 0u; i < 7u; ++i) {
      TEST_CHECK(wk.pagesPerDay[i] == 0u && wk.minsPerDay[i] == 0u);
    }
    // Same-day jump with delta >= 7 clears all 7 slots.
    wk.pagesPerDay[0] = 42u;
    wk.minsPerDay[0] = 50u;
    wk.rolloverToDay(20828u);
    for (size_t i = 0u; i < 7u; ++i) {
      TEST_CHECK(wk.pagesPerDay[i] == 0u && wk.minsPerDay[i] == 0u);
    }
  }

  // 7. DeckReader 16 KB field cap & ReviewStore::verifyCrc trailing-byte rejection.
  {
    const std::string big(17000u, 'X');
    auto deckBytes = makeDeckBytes("Big", 1u, {{big, "ok"}});
    inkcards::MemoryReader r(deckBytes);
    inkcards::DeckReader dr(r);
    TEST_CHECK(dr.open());
    inkcards::DeckCard c;
    TEST_CHECK(!dr.readCard(0u, c));
  }
  {
    inkcards::ReviewStore st;
    inkcards::CardSchedule cs;
    cs.reps = 1u;
    st.upsert(1u, cs);
    inkcards::MemoryWriter mw;
    TEST_CHECK(st.save(mw));
    auto trailing = mw.bytes();
    trailing.push_back(0x00u);
    const uint32_t crc = inkcards::crc32Bytes(trailing.data(), trailing.size() - 4u);
    inkcards::writeU32Le(&trailing[trailing.size() - 4u], crc);
    inkcards::MemoryReader tr(trailing);
    TEST_CHECK(!inkcards::ReviewStore::verifyCrc(tr));
  }

  // 8. StudyEngine::parseCloze digit validation & Utf8Util safe truncation.
  {
    const auto badCloze = inkcards::parseCloze("Not {{cX::cloze}} text");
    TEST_CHECK(!badCloze.hasCloze);
    const std::string utf8 = "ab\xC3\xA9" "cd";
    TEST_CHECK(inkcards::utf8Truncate(utf8, 3u) == "ab");
    TEST_CHECK(inkcards::utf8Truncate(utf8, 4u) == "ab\xC3\xA9");
    std::string pop = utf8;
    inkcards::utf8PopBack(pop);
    inkcards::utf8PopBack(pop);
    inkcards::utf8PopBack(pop);
    TEST_CHECK(pop == "ab");
  }

  // 9. splitLegacyOmnibusSeconds() zero-weight safety & omnibus part ledger exclusion.
  {
    uint32_t out[16] = {};
    // Normal partial progress: 1 done + 50% into volume 1 -> weights 1000, 500 -> 2000s, 1000s.
    inkcards::splitLegacyOmnibusSeconds(3000u, 3u, 0x0001u, 50u, out);
    TEST_CHECK(out[0] == 2000u && out[1] == 1000u && out[2] == 0u);
    // done==0, pct==0, parentSeconds>0 must NOT drop time (assigns to volume 0).
    inkcards::splitLegacyOmnibusSeconds(900u, 4u, 0u, 0u, out);
    TEST_CHECK(out[0] == 900u && out[1] == 0u && out[2] == 0u && out[3] == 0u);
    // done==0, pct>=99, parentSeconds>0 splits evenly with remainder on last volume.
    inkcards::splitLegacyOmnibusSeconds(1000u, 3u, 0u, 100u, out);
    TEST_CHECK(out[0] == 333u && out[1] == 333u && out[2] == 334u);

    inkcards::BookLedger bl;
    const uint32_t parentHash = inkcards::BookLedger::computeBookHash("/Books/Omni.epub", "Omni");
    const uint32_t partHash = inkcards::BookLedger::computeBookHash("#omni:00000001:p1", "");
    (void)bl.recordSession(parentHash, "Omni", 20u, 1200u, 20810u, 50u, false);
    bl.addOmnibusPartTime(partHash, "Omni Vol 1", 12u, 600u);
    TEST_CHECK(bl.setOmnibusPartRating(partHash, "Omni Vol 1", 5u));
    TEST_CHECK(bl.recordCount() == 1u);
    TEST_CHECK(bl.finishedCount() == 0u);
    TEST_CHECK(bl.totalFinishedCredits() == 0u);
    const auto top = bl.topBooks(10u);
    TEST_CHECK(top.size() == 1u && top[0].bookHash == parentHash);
    const auto* partRec = bl.find(partHash);
    TEST_CHECK(partRec != nullptr && partRec->isOmniPart() && partRec->totalSeconds == 600u && partRec->rating == 5u);
  }

  // 10. SM-2 v1.5 interval differentiation, previews, compact formatting & weakOnly session.
  {
    inkcards::CardSchedule r1;
    r1.reps = 1u;
    r1.intervalDays = 2u;
    uint16_t iv[4] = {};
    inkcards::sm2PreviewIntervals(r1, iv);
    TEST_CHECK(iv[0] == 1u && iv[1] == 3u && iv[2] == 6u && iv[3] == 8u);
    TEST_CHECK(inkcards::formatIntervalCompact(6u) == "6d");
    TEST_CHECK(inkcards::formatIntervalCompact(14u) == "2w");
    TEST_CHECK(inkcards::formatIntervalCompact(90u) == "3mo");
    TEST_CHECK(inkcards::formatIntervalCompact(400u) == "1y");

    inkcards::CardSchedule r2;
    r2.reps = 2u;
    r2.intervalDays = 10u;
    r2.easinessMilli = 2500u;
    const auto h2 = inkcards::sm2Apply(r2, inkcards::GRADE_HARD, 500u);
    const auto g2 = inkcards::sm2Apply(r2, inkcards::GRADE_GOOD, 500u);
    const auto e2 = inkcards::sm2Apply(r2, inkcards::GRADE_EASY, 500u);
    TEST_CHECK(h2.intervalDays < g2.intervalDays && g2.intervalDays < e2.intervalDays);

    // Chunked ReviewStore::save() round-trip across 120 cards (> 7 flush boundaries).
    inkcards::ReviewStore big;
    for (uint32_t i = 1u; i <= 120u; ++i) {
      inkcards::CardSchedule cs;
      cs.reps = static_cast<uint8_t>((i % 4u) + 1u);
      cs.intervalDays = static_cast<uint16_t>(i * 2u);
      cs.dueDay = 1000u + i;
      big.upsert(i * 17u, cs);
    }
    inkcards::MemoryWriter mw;
    TEST_CHECK(big.save(mw));
    inkcards::MemoryReader mr(mw.bytes());
    TEST_CHECK(inkcards::ReviewStore::verifyCrc(mr));
    inkcards::ReviewStore loaded;
    TEST_CHECK(loaded.load(mr));
    TEST_CHECK(loaded.recordCount() == 120u);
    const auto* last = loaded.find(120u * 17u);
    TEST_CHECK(last != nullptr && last->intervalDays == 240u);
  }
}

void testStudyLog() {
  inkcards::StudyLog log;
  log.recordReview(20800u, inkcards::GRADE_GOOD, 40u);
  log.recordReview(20800u, inkcards::GRADE_AGAIN, 35u);
  log.recordReview(20800u, inkcards::GRADE_EASY, 999u);  // clamped to 300s
  TEST_CHECK(log.lastStudyDay == 20800u);
  TEST_CHECK(log.totalReviews == 3u);
  TEST_CHECK(log.totalStudySeconds == 375u && log.todayStudySeconds == 375u);
  TEST_CHECK(log.streakDays == 1u && log.bestStreakDays == 1u);
  TEST_CHECK(log.gradeCounts[inkcards::GRADE_AGAIN] == 1u);
  TEST_CHECK(log.gradeCounts[inkcards::GRADE_GOOD] == 1u);
  TEST_CHECK(log.gradeCounts[inkcards::GRADE_EASY] == 1u);
  TEST_CHECK(log.reviewsPerDay30[29] == 3u && log.studyMinsPerDay30[29] == 6u);
  TEST_CHECK(log.retentionPercent() == 66u);

  // Consecutive day bumps streak and shifts rolling 30-day window left by 1.
  log.recordReview(20801u, inkcards::GRADE_HARD, 120u);
  TEST_CHECK(log.streakDays == 2u && log.bestStreakDays == 2u);
  TEST_CHECK(log.reviewsPerDay30[28] == 3u && log.reviewsPerDay30[29] == 1u);
  TEST_CHECK(log.studyMinsPerDay30[28] == 6u && log.studyMinsPerDay30[29] == 2u);
  TEST_CHECK(log.reviewsLast7Days() == 4u && log.reviewsLast30Days() == 4u);
  TEST_CHECK(log.studyMinutesLast30Days() == 8u);

  // Exact 176-byte serialization + CRC32 verification + .bak fallback.
  inkcards::MemoryWriter mw;
  TEST_CHECK(log.save(mw));
  TEST_CHECK(mw.bytes().size() == inkcards::StudyLog::expectedSerializedSize());
  TEST_CHECK(mw.bytes().size() == 176u);
  inkcards::MemoryReader mr(mw.bytes());
  TEST_CHECK(inkcards::StudyLog::verifyCrc(mr));
  inkcards::StudyLog loaded;
  TEST_CHECK(loaded.load(mr));
  TEST_CHECK(loaded.totalReviews == 4u && loaded.streakDays == 2u && loaded.bestStreakDays == 2u);
  TEST_CHECK(loaded.totalStudySeconds == 495u && loaded.reviewsPerDay30[28] == 3u);

  std::vector<uint8_t> bad = mw.bytes();
  bad[20] ^= 0xFFu;
  inkcards::MemoryReader badR(bad);
  inkcards::MemoryReader bakR(mw.bytes());
  inkcards::StudyLog rec;
  bool usedBak = false;
  TEST_CHECK(inkcards::StudyLog::loadWithBackup(badR, &bakR, rec, usedBak));
  TEST_CHECK(usedBak && rec.totalReviews == 4u && rec.bestStreakDays == 2u);

  // Dual corruption fails cleanly.
  std::vector<uint8_t> badBak(20u, 0x00u);
  inkcards::MemoryReader badBakR(badBak);
  TEST_CHECK(!inkcards::StudyLog::loadWithBackup(badR, &badBakR, rec, usedBak));

  // Rollover past 2 days resets streakDays while preserving bestStreakDays.
  loaded.rolloverToDay(20805u);
  TEST_CHECK(loaded.streakDays == 0u && loaded.bestStreakDays == 2u && loaded.todayStudySeconds == 0u);
  TEST_CHECK(loaded.reviewsPerDay30[25] == 1u && loaded.reviewsPerDay30[24] == 3u);
  loaded.rolloverToDay(20840u);
  TEST_CHECK(loaded.reviewsLast30Days() == 0u && loaded.studyMinutesLast30Days() == 0u);
}

void testV20StudyFeatures() {
  // Multi-cloze parsing (plus single-cloze compatibility and mixed invalid token).
  {
    const auto multi = inkcards::parseCloze("{{c1::Paris::city}} is in {{c2::France}}");
    TEST_CHECK(multi.hasCloze);
    TEST_CHECK(multi.clozeCount == 2u);
    TEST_CHECK(multi.maskedPrompt == "[city] is in [...]");
    TEST_CHECK(multi.answerText == "Paris / France");
    TEST_CHECK(multi.clozeHint == "city");

    const auto single = inkcards::parseCloze("Water boils at {{c1::100C}}.");
    TEST_CHECK(single.hasCloze && single.clozeCount == 1u);
    TEST_CHECK(single.maskedPrompt == "Water boils at [...].");
    TEST_CHECK(single.answerText == "100C");

    const auto mixed = inkcards::parseCloze("Ignore {{cX::bad}} and mask {{c1::good}}!");
    TEST_CHECK(mixed.hasCloze && mixed.clozeCount == 1u);
    TEST_CHECK(mixed.maskedPrompt == "Ignore {{cX::bad}} and mask [...]!");
    TEST_CHECK(mixed.answerText == "good");
  }

  // Leech detection & INKR v2 suspend flag compatibility.
  {
    inkcards::CardSchedule cs;
    cs.lapses = 7u;
    TEST_CHECK(!inkcards::ReviewStore::isLeech(cs));
    cs.lapses = 8u;
    TEST_CHECK(inkcards::ReviewStore::isLeech(cs));

    inkcards::ReviewStore st;
    st.upsert(10u, cs);
    st.setFlagged(10u, true);
    st.setSuspended(10u, true);
    st.setSuspended(20u, true);
    TEST_CHECK(st.isFlagged(10u) && st.isSuspended(10u) && st.isSuspended(20u));
    TEST_CHECK(st.suspendedCount() == 2u);
    TEST_CHECK(st.dueCount(100u) == 0u);

    // Round-trip through INKR v2 preserves both Flagged (bit 0) and Suspended (bit 1).
    inkcards::MemoryWriter mw;
    TEST_CHECK(st.save(mw));
    inkcards::MemoryReader mr(mw.bytes());
    inkcards::ReviewStore loaded;
    TEST_CHECK(loaded.load(mr));
    TEST_CHECK(loaded.isFlagged(10u) && loaded.isSuspended(10u) && loaded.isSuspended(20u));
    TEST_CHECK(loaded.suspendedCount() == 2u);

    // unsuspendAll clears suspended bit, keeps studied/flagged records, erases bare unstudied record 20u.
    const uint32_t freed = loaded.unsuspendAll();
    TEST_CHECK(freed == 2u && loaded.suspendedCount() == 0u);
    TEST_CHECK(loaded.isFlagged(10u) && loaded.find(10u) != nullptr);
    TEST_CHECK(loaded.find(20u) == nullptr);
  }

  // Session::build() skips suspended cards in standard/flagged/weak modes; suspendCurrent advances queue.
  {
    auto deckBytes = makeDeckBytes("SuspendDeck", 3u, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}});
    inkcards::MemoryReader mr(deckBytes);
    inkcards::DeckReader dr(mr);
    TEST_CHECK(dr.open() && dr.cardCount() == 3u);
    uint32_t cid0 = 0u, cid1 = 0u, cid2 = 0u;
    TEST_CHECK(dr.readCardId(0u, cid0) && dr.readCardId(1u, cid1) && dr.readCardId(2u, cid2));
    inkcards::ReviewStore st;
    st.setFlagged(cid0, true);
    st.setFlagged(cid1, true);
    st.setSuspended(cid1, true);

    inkcards::SessionConfig cfg;
    cfg.newCardsPerDay = 10u;
    inkcards::Session sess(dr, st, cfg);
    TEST_CHECK(sess.build(500u));
    TEST_CHECK(sess.queueSize() == 2u);
    TEST_CHECK(sess.currentCardId() == cid0);
    sess.suspendCurrent();
    TEST_CHECK(sess.hasCurrent() && sess.currentCardId() == cid2);

    inkcards::SessionConfig fcfg;
    fcfg.flaggedOnly = true;
    inkcards::Session fsess(dr, st, fcfg);
    TEST_CHECK(fsess.build(500u) && fsess.queueSize() == 1u && fsess.currentCardId() == cid0);
  }

  // Session::build() fails loudly when a non-empty deck has unreadable card offsets,
  // while a valid 0-card deck still succeeds.
  {
    auto corruptDeck = makeDeckBytes("CorruptOffsets", 2u, {{"Q1", "A1"}, {"Q2", "A2"}});
    inkcards::MemoryReader mr1(corruptDeck);
    inkcards::DeckReader dr1(mr1);
    TEST_CHECK(dr1.open() && dr1.cardCount() == 2u);
    const uint32_t tblPos = dr1.header().offsetTablePos;
    for (size_t i = 0u; i < 8u; ++i) corruptDeck[tblPos + i] = 0xFFu;
    inkcards::MemoryReader mr2(corruptDeck);
    inkcards::DeckReader dr2(mr2);
    TEST_CHECK(dr2.open() && dr2.cardCount() == 2u);
    inkcards::ReviewStore st;
    inkcards::SessionConfig cfg;
    inkcards::Session badSess(dr2, st, cfg);
    TEST_CHECK(!badSess.build(500u));

    auto emptyDeck = makeDeckBytes("EmptyOk", 0u, {});
    inkcards::MemoryReader mr3(emptyDeck);
    inkcards::DeckReader dr3(mr3);
    TEST_CHECK(dr3.open() && dr3.cardCount() == 0u);
    inkcards::Session emptySess(dr3, st, cfg);
    TEST_CHECK(emptySess.build(500u) && emptySess.queueSize() == 0u);
  }
}

void testMidnightAndRolloverHardening() {
  // 1. New Year's Eve midnight crossing (Thu 2026-12-31 23:30 -> Fri 2027-01-01 00:20, 50m total).
  //    With 35m read earlier on Dec 31, the 30m pre-midnight slice hits 65m >= 60m goal and keeps streak!
  {
    const uint32_t dec31 = inkcards::epochDayFromCivil(2026, 12, 31);
    const uint32_t jan01 = inkcards::epochDayFromCivil(2027, 1, 1);
    TEST_CHECK(dec31 == 20818u && jan01 == 20819u);

    inkcards::ReadingStats rs;
    rs.recordSession(dec31, 15u, 35u, "Dune", 20u, false);
    TEST_CHECK(rs.streakDays == 0u && rs.todayMinutes == 35u && rs.yearlyMinutes[11] == 35u);

    inkcards::SessionDaySegment segs[inkcards::kMaxSessionSegments] = {};
    const size_t n = inkcards::ReadingStats::splitSessionByLocalMidnight(dec31, 23u * 3600u + 30u * 60u,
                                                                         50u * 60u, 0u, segs);
    TEST_CHECK(n == 2u);
    TEST_CHECK(segs[0].epochDay == dec31 && segs[0].seconds == 1800u);
    TEST_CHECK(segs[1].epochDay == jan01 && segs[1].seconds == 1200u);

    // Exact per-day page attribution: 10 pages before midnight, 6 pages after midnight.
    const inkcards::SessionDaySegment turns[2] = {{dec31, 0u, 10u}, {jan01, 0u, 6u}};
    inkcards::ReadingStats::assignPagesByDay(segs, n, turns, 2u, 16u);
    TEST_CHECK(segs[0].pages == 10u && segs[1].pages == 6u);

    const auto sum = rs.recordSessionSegments(segs, n, "Dune", 55u, false);
    TEST_CHECK(sum.crossedMidnight && sum.dayCount == 2u);
    TEST_CHECK(sum.totalSeconds == 3000u && sum.totalPages == 16u && sum.totalCreditedMinutes == 50u);
    TEST_CHECK(sum.priorDaysSeconds == 1800u && sum.lastDaySeconds == 1200u);
    TEST_CHECK(inkcards::ReadingStats::formatSessionSplit(sum, 50u) == "12/31 30m \xC2\xB7 01/01 20m");
    TEST_CHECK(rs.streakDays == 1u && rs.bestStreakDays == 1u);
    TEST_CHECK(rs.todayMinutes == 20u && rs.todayPages == 6u);
    TEST_CHECK(rs.totalMinutes == 85u && rs.totalPages == 31u);
    TEST_CHECK(rs.rollingMonthlyMinutes() == 85u && rs.monthlyPages() == 31u);
    TEST_CHECK(rs.weeklyMinutes() == 85u && rs.weeklyPages() == 31u);
    TEST_CHECK(rs.minsForDaysAgo(1u) == 65u && rs.minsForDaysAgo(0u) == 20u);
    TEST_CHECK(rs.yearlyMinutes[11] == 0u && rs.yearlyMinutes[0] == 20u && rs.yearlyMinutesSum() == 20u);
    TEST_CHECK(rs.yearlyPages[11] == 0u && rs.yearlyPages[0] == 6u && rs.yearlyPagesSum() == 6u);

    // Save/reload round-trip + sanitizeYearlyBuckets() preserves 2027-only year bucket & 30d window.
    inkcards::MemoryWriter mw;
    TEST_CHECK(rs.save(mw));
    inkcards::MemoryReader mr(mw.bytes());
    inkcards::ReadingStats back;
    TEST_CHECK(back.load(mr));
    TEST_CHECK(back.streakDays == 1u && back.yearlyMinutes[0] == 20u && back.yearlyMinutes[11] == 0u);
    TEST_CHECK(back.rollingMonthlyMinutes() == 85u && back.totalMinutes == 85u && back.lastBookPercent == 55u);
  }

  // 2. Missed-goal midnight crossing: 30m Dec 31 + 20m Jan 1 with 0m prior must NOT fake a streak or pool into Jan 1.
  {
    const uint32_t dec31 = inkcards::epochDayFromCivil(2026, 12, 31);
    const uint32_t jan01 = inkcards::epochDayFromCivil(2027, 1, 1);
    inkcards::ReadingStats rs;
    rs.recordSession(dec31 - 1u, 30u, 60u, "Dune", 10u, false);
    TEST_CHECK(rs.streakDays == 1u);
    inkcards::SessionDaySegment segs[inkcards::kMaxSessionSegments] = {};
    const size_t n = inkcards::ReadingStats::splitSessionByLocalMidnight(dec31, 23u * 3600u + 30u * 60u,
                                                                         50u * 60u, 20u, segs);
    TEST_CHECK(n == 2u);
    const auto sum = rs.recordSessionSegments(segs, n, "Dune", 25u, false);
    TEST_CHECK(sum.crossedMidnight);
    TEST_CHECK(rs.streakDays == 0u && rs.bestStreakDays == 1u);
    TEST_CHECK(rs.todayMinutes == 20u && rs.minsForDaysAgo(1u) == 30u && rs.yearlyMinutes[0] == 20u);
    TEST_CHECK(segs[0].epochDay == dec31 && segs[0].pages == 12u && segs[1].epochDay == jan01 && segs[1].pages == 8u);
  }

  // 3. Marathon midnight session crossing 60m goal on BOTH days earns +2 streak days.
  {
    const uint32_t dec31 = inkcards::epochDayFromCivil(2026, 12, 31);
    inkcards::ReadingStats rs;
    inkcards::SessionDaySegment segs[inkcards::kMaxSessionSegments] = {};
    const size_t n = inkcards::ReadingStats::splitSessionByLocalMidnight(dec31, 22u * 3600u + 30u * 60u,
                                                                         165u * 60u, 55u, segs);
    TEST_CHECK(n == 2u);
    const auto sum = rs.recordSessionSegments(segs, n, "Epic", 100u, true);
    TEST_CHECK(rs.streakDays == 2u && rs.bestStreakDays == 2u && rs.booksFinished == 1u);
    TEST_CHECK(rs.lastBookPercent == 100u && rs.todayMinutes == 75u && rs.minsForDaysAgo(1u) == 90u);
    TEST_CHECK(inkcards::ReadingStats::formatSessionSplit(sum, 165u) == "12/31 1h 30m \xC2\xB7 01/01 1h 15m");
  }

  // 4. Exact midnight finish (23:30 -> 00:00), month-end (Jan 31 -> Feb 1), leap year (2028-02-28 -> 29 -> Mar 1),
  //    and week-end (Sat -> Sun) rollovers.
  {
    const uint32_t dec31 = inkcards::epochDayFromCivil(2026, 12, 31);
    const uint32_t jan01 = inkcards::epochDayFromCivil(2027, 1, 1);
    inkcards::ReadingStats exact;
    const inkcards::SessionDaySegment segs[2] = {{dec31, 1800u, 10u}, {jan01, 0u, 0u}};
    const auto sum = exact.recordSessionSegments(segs, 2u, "Book", 30u, false);
    TEST_CHECK(!sum.crossedMidnight && inkcards::ReadingStats::formatSessionSplit(sum, 30u).empty());
    TEST_CHECK(exact.lastReadDay == jan01 && exact.todayMinutes == 0u && exact.minsForDaysAgo(1u) == 30u);

    const uint32_t jan31 = inkcards::epochDayFromCivil(2027, 1, 31);
    const uint32_t feb01 = inkcards::epochDayFromCivil(2027, 2, 1);
    inkcards::ReadingStats mo;
    const inkcards::SessionDaySegment mSegs[2] = {{jan31, 3600u, 30u}, {feb01, 1200u, 10u}};
    (void)mo.recordSessionSegments(mSegs, 2u, "Book", 50u, false);
    TEST_CHECK(mo.yearlyMinutes[0] == 60u && mo.yearlyMinutes[1] == 20u && mo.yearlyMinutesSum() == 80u);
    TEST_CHECK(mo.streakDays == 1u);

    const uint32_t leap28 = inkcards::epochDayFromCivil(2028, 2, 28);
    const uint32_t leap29 = inkcards::epochDayFromCivil(2028, 2, 29);
    const uint32_t mar01 = inkcards::epochDayFromCivil(2028, 3, 1);
    TEST_CHECK(leap29 == leap28 + 1u && mar01 == leap29 + 1u);
    inkcards::ReadingStats lp;
    inkcards::SessionDaySegment lSegs[inkcards::kMaxSessionSegments] = {};
    // 2028-02-28 23:00 -> 2028-03-01 01:00 (26h)
    const size_t ln = inkcards::ReadingStats::splitSessionByLocalMidnight(leap28, 23u * 3600u, 26u * 3600u, 0u, lSegs);
    TEST_CHECK(ln == 3u && lSegs[0].epochDay == leap28 && lSegs[1].epochDay == leap29 && lSegs[2].epochDay == mar01);
    const auto lSum = lp.recordSessionSegments(lSegs, ln, "Leap", 80u, false);
    TEST_CHECK(lSum.dayCount == 3u && lSum.crossedMidnight);
    TEST_CHECK(lp.streakDays == 3u && lp.yearlyMinutes[1] == 25u * 60u && lp.yearlyMinutes[2] == 60u);
    TEST_CHECK(inkcards::ReadingStats::formatSessionSplit(lSum, 26u * 60u) == "02/28+ 25h \xC2\xB7 03/01 1h");

    // Sat 2027-01-02 -> Sun 2027-01-03 clears prior week's Sun..Sat slots while preserving streak & 30d.
    const uint32_t sat = inkcards::epochDayFromCivil(2027, 1, 2);
    const uint32_t sun = inkcards::epochDayFromCivil(2027, 1, 3);
    inkcards::ReadingStats wk;
    wk.recordSession(sat - 1u, 10u, 60u, "Book", 10u, false);
    const inkcards::SessionDaySegment wSegs[2] = {{sat, 3600u, 20u}, {sun, 1800u, 10u}};
    (void)wk.recordSessionSegments(wSegs, 2u, "Book", 20u, false);
    TEST_CHECK(wk.streakDays == 2u && wk.weeklyMinutes() == 30u && wk.minsPerDay[0] == 30u && wk.minsPerDay[6] == 0u);
    TEST_CHECK(wk.rollingMonthlyMinutes() == 150u);
  }

  // 5. >kMaxSessionSegments folding preserves startDay, endDay, and exact totalSeconds.
  {
    const uint32_t start = inkcards::epochDayFromCivil(2026, 12, 20);
    const uint32_t totalSec = 10u * 86400u + 3600u;
    inkcards::SessionDaySegment segs[inkcards::kMaxSessionSegments] = {};
    const size_t n = inkcards::ReadingStats::splitSessionByLocalMidnight(start, 23u * 3600u, totalSec, 100u, segs);
    TEST_CHECK(n == inkcards::kMaxSessionSegments);
    TEST_CHECK(segs[0].epochDay == start && segs[n - 1u].epochDay == start + 10u);
    uint32_t secSum = 0u, pageSum = 0u;
    for (size_t i = 0u; i < n; ++i) {
      secSum += segs[i].seconds;
      pageSum += segs[i].pages;
    }
    TEST_CHECK(secSum == totalSec && pageSum == 100u);
  }

  // 6. Sub-minute rounding in formatSessionSplit, 20s cross-midnight session, backward-clock segment 0,
  //    and UINT32_MAX overflow safety.
  {
    inkcards::SessionRecordSummary s;
    s.crossedMidnight = true;
    s.dayCount = 2u;
    s.firstDay = inkcards::epochDayFromCivil(2026, 12, 31);
    s.lastDay = inkcards::epochDayFromCivil(2027, 1, 1);
    s.priorDaysSeconds = 50u;
    s.lastDaySeconds = 100u;
    TEST_CHECK(inkcards::ReadingStats::formatSessionSplit(s, 2u) == "12/31 1m \xC2\xB7 01/01 1m");

    inkcards::ReadingStats rs;
    const inkcards::SessionDaySegment shortSegs[2] = {{s.firstDay, 10u, 0u}, {s.lastDay, 10u, 1u}};
    const auto ss = rs.recordSessionSegments(shortSegs, 2u, "Short", 5u, false);
    TEST_CHECK(ss.crossedMidnight && rs.lastBookSeconds == 20u && rs.todayPages == 1u);

    // Backward clock on segment 0 (lastReadDay already jan01) keeps lifetime totals accurate without corrupting jan01.
    const inkcards::SessionDaySegment backSegs[2] = {{s.firstDay, 600u, 5u}, {s.lastDay, 1200u, 8u}};
    (void)rs.recordSessionSegments(backSegs, 2u, "Short", 15u, false);
    TEST_CHECK(rs.totalMinutes == 30u && rs.todayMinutes == 20u && rs.totalPages == 14u && rs.todayPages == 9u);

    // UINT32_MAX boundary safety (no wrap in weekBucket, minsPerDay30 clear, or advanceManualDay).
    inkcards::ReadingStats hi;
    hi.recordSession(0xFFFFFFFDu, 5u, 60u, "Edge", 10u, false);
    hi.rolloverToDay(0xFFFFFFFFu);
    TEST_CHECK(hi.lastReadDay == 0xFFFFFFFFu && hi.advanceManualDay() == 0xFFFFFFFFu);
  }

  // 7. StudyLog & Session preserve streak on unset-RTC (<10000) -> valid-RTC (>=10000) jump,
  //    and StudyLog::load() clamps bestStreakDays >= streakDays.
  {
    inkcards::StudyLog sl;
    sl.recordReview(1u, inkcards::GRADE_GOOD, 30u);
    sl.recordReview(2u, inkcards::GRADE_GOOD, 30u);
    TEST_CHECK(sl.streakDays == 2u && sl.bestStreakDays == 2u);
    sl.rolloverToDay(20818u);
    TEST_CHECK(sl.streakDays == 2u && sl.lastStudyDay == 20818u && sl.todayStudySeconds == 0u);
    sl.recordReview(20818u, inkcards::GRADE_EASY, 20u);
    TEST_CHECK(sl.streakDays == 2u);
    sl.recordReview(20819u, inkcards::GRADE_GOOD, 20u);
    TEST_CHECK(sl.streakDays == 3u && sl.bestStreakDays == 3u);

    // Craft STLG with bestStreakDays < streakDays and verify load clamps it.
    inkcards::MemoryWriter mw;
    TEST_CHECK(sl.save(mw));
    auto bytes = mw.bytes();
    inkcards::writeU32Le(&bytes[24u], 1u);  // bestStreakDays = 1 < streakDays = 3
    const uint32_t crc = inkcards::crc32Bytes(bytes.data(), inkcards::kStudyLogPayloadSize);
    inkcards::writeU32Le(&bytes[inkcards::kStudyLogPayloadSize], crc);
    inkcards::MemoryReader mr(bytes);
    inkcards::StudyLog loaded;
    TEST_CHECK(loaded.load(mr));
    TEST_CHECK(loaded.streakDays == 3u && loaded.bestStreakDays == 3u);

    auto deckBytes = makeDeckBytes("RtcJump", 2u, {{"Q1", "A1"}, {"Q2", "A2"}});
    inkcards::MemoryReader drMem(deckBytes);
    inkcards::DeckReader dr(drMem);
    TEST_CHECK(dr.open());
    inkcards::ReviewStore st;
    inkcards::SessionConfig cfg;
    inkcards::Session sess(dr, st, cfg);
    TEST_CHECK(sess.build(1u));
    sess.grade(inkcards::GRADE_GOOD, 1u);
    TEST_CHECK(st.streakDays == 1u);
    TEST_CHECK(sess.build(2u));
    sess.grade(inkcards::GRADE_GOOD, 2u);
    TEST_CHECK(st.streakDays == 2u);
    TEST_CHECK(sess.build(20818u));
    sess.grade(inkcards::GRADE_GOOD, 20818u);
    TEST_CHECK(st.streakDays == 2u && st.lastReviewDay == 20818u);
  }
}

void testOmnibusSpineMatchingAndSync() {
  using inkcards::OmnibusTocItem;
  // 1. Key normalization handles straight/curly apostrophes, punctuation, dashes, and case.
  TEST_CHECK(inkcards::normalizeOmnibusMatchKey("The Hitchhiker's Guide to the Galaxy") ==
             "the hitchhikers guide to the galaxy");
  TEST_CHECK(inkcards::normalizeOmnibusMatchKey("The Hitchhiker\xE2\x80\x99s Guide: Book I") ==
             "the hitchhikers guide book i");
  TEST_CHECK(inkcards::normalizeOmnibusMatchKey("Life, the Universe, and Everything") ==
             "life the universe and everything");

  // 2. Match realistic Hitchhiker's 5-book anthology with uneven book lengths & anthology wrappers.
  const std::vector<std::string> subTitles = {
      "The Hitchhiker's Guide to the Galaxy",
      "The Restaurant at the End of the Universe",
      "Life, the Universe and Everything",
      "So Long, and Thanks for All the Fish",
      "Mostly Harmless",
  };
  const std::vector<OmnibusTocItem> toc = {
      {"Cover", 0},
      {"A Guide to the Guide", 2},
      {"The Hitchhiker\xE2\x80\x99s Guide to the Galaxy", 4},
      {"Chapter 1", 5},
      {"The Restaurant at the End of the Universe: Book II of the Trilogy", 38},
      {"Chapter 1", 39},
      {"Life, the Universe, and Everything by Douglas Adams", 72},
      {"Chapter 1", 73},
      {"So Long, and Thanks for All the Fish", 120},
      {"Mostly Harmless", 162},
  };
  int16_t spines[inkcards::kMaxOmnibusSubBooks] = {};
  const uint8_t matched = inkcards::matchOmnibusTocSpines(subTitles, 5u, toc, spines);
  TEST_CHECK(matched == 4u);
  TEST_CHECK(spines[0] == 4 && spines[1] == 38 && spines[2] == 72 && spines[3] == 120 && spines[4] == 162);

  // 3. Spine position resolves Book 3 even when whole-book progress is only 36% (< 40% equal slice!).
  uint8_t doneCnt = 0u;
  uint8_t activePart = 0u;
  TEST_CHECK(inkcards::resolveOmnibusPositionFromSpines(72, spines, 5u, 36u, doneCnt, activePart));
  TEST_CHECK(doneCnt == 2u && activePart == 3u);
  // Front matter -> Book 1 / 0 done; 99% -> Book 5 / 5 done.
  TEST_CHECK(inkcards::resolveOmnibusPositionFromSpines(0, spines, 5u, 0u, doneCnt, activePart));
  TEST_CHECK(doneCnt == 0u && activePart == 1u);
  TEST_CHECK(inkcards::resolveOmnibusPositionFromSpines(162, spines, 5u, 85u, doneCnt, activePart));
  TEST_CHECK(doneCnt == 4u && activePart == 5u);
  TEST_CHECK(inkcards::resolveOmnibusPositionFromSpines(190, spines, 5u, 99u, doneCnt, activePart));
  TEST_CHECK(doneCnt == 5u && activePart == 5u);

  // 4. BookLedger::syncOmnibusDoneCount advances bits & finished credits cleanly and round-trips BKLD v2.
  inkcards::BookLedger ledger;
  const uint32_t bh = inkcards::BookLedger::computeBookHash("/Books/Sci-Fi/Hitchhikers.epub", "Hitchhikers");
  TEST_CHECK(ledger.syncOmnibusDoneCount(bh, "Hitchhikers", 20818u, 1u, 5u) == 1u);
  TEST_CHECK(ledger.totalFinishedCredits() == 1u);
  TEST_CHECK(ledger.syncOmnibusDoneCount(bh, "Hitchhikers", 20819u, 2u, 5u) == 1u);
  TEST_CHECK(ledger.totalFinishedCredits() == 2u);
  TEST_CHECK(ledger.syncOmnibusDoneCount(bh, "Hitchhikers", 20819u, 2u, 5u) == 0u);
  const auto* rec = ledger.find(bh);
  TEST_CHECK(rec != nullptr && rec->omnibusSubCount == 5u && rec->omnibusDoneMask == 0x0003u);

  inkcards::MemoryWriter mw;
  TEST_CHECK(ledger.save(mw));
  inkcards::MemoryReader mr(mw.bytes());
  inkcards::BookLedger back;
  TEST_CHECK(back.load(mr));
  TEST_CHECK(back.totalFinishedCredits() == 2u);
  const auto* brec = back.find(bh);
  TEST_CHECK(brec != nullptr && brec->omnibusSubCount == 5u && brec->omnibusDoneMask == 0x0003u);
}

void testReadingUxUtil() {
  uint16_t bp = 0u;
  uint8_t pct = 0u;
  TEST_CHECK(!inkcards::computeOmnibusPartProgress(0u, 100u, 0.5f, 500u, 500u, bp, pct));
  TEST_CHECK(inkcards::computeOmnibusPartProgress(1000u, 2000u, 0.5f, 1000u, 3000u, bp, pct));
  TEST_CHECK(bp == 2500u && pct == 25u);
  TEST_CHECK(inkcards::computeOmnibusPartProgress(0u, 1000u, -0.5f, 500u, 1500u, bp, pct));
  TEST_CHECK(bp == 0u && pct == 0u);
  TEST_CHECK(inkcards::computeOmnibusPartProgress(1000u, 2000u, 1.5f, 500u, 1500u, bp, pct));
  TEST_CHECK(bp == 10000u && pct == 100u);

  TEST_CHECK(inkcards::estimateRemainingMinutes(4u, 20u) == 0u);
  TEST_CHECK(inkcards::estimateRemainingMinutes(30u, 4u) == 0u);
  TEST_CHECK(inkcards::estimateRemainingMinutes(30u, 99u) == 0u);
  TEST_CHECK(inkcards::estimateRemainingMinutes(60u, 25u) == 180u);
  TEST_CHECK(inkcards::estimateRemainingMinutes(100u, 50u) == 100u);

  TEST_CHECK(inkcards::linkedRefSheetForDeck("macro_econ.deck") == 1u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("MACROECONOMICS CLEP") == 1u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("college_algebra.deck") == 2u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("Calculus & Math") == 2u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("logic_fallacies_vocab.deck") == 3u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("Cognitive Biases") == 3u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("literature_philosophy.deck") == 4u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("science_foundations.deck") == 4u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("trivia.deck") == 4u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("us_history.deck") == 4u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("world_geography.deck") == 4u);
  TEST_CHECK(inkcards::linkedRefSheetForDeck("") == 4u);

  TEST_CHECK(std::string(inkcards::refSheetTitle(1u)) == "Macroeconomics CLEP");
  TEST_CHECK(std::string(inkcards::refSheetTitle(2u)) == "College Algebra");
  TEST_CHECK(std::string(inkcards::refSheetTitle(3u)) == "Logic, Fallacies & Biases");
  TEST_CHECK(std::string(inkcards::refSheetTitle(4u)) == "Field, Stoic & NATO");
  TEST_CHECK(std::string(inkcards::refSheetTitle(0u)) == "Field, Stoic & NATO");
  TEST_CHECK(std::string(inkcards::refSheetTitle(5u)) == "Field, Stoic & NATO");
  TEST_CHECK(std::string(inkcards::refSheetShortBadge(1u)) == "REF 01");
  TEST_CHECK(std::string(inkcards::refSheetShortBadge(2u)) == "REF 02");
  TEST_CHECK(std::string(inkcards::refSheetShortBadge(3u)) == "REF 03");
  TEST_CHECK(std::string(inkcards::refSheetShortBadge(4u)) == "REF 04");
  TEST_CHECK(std::string(inkcards::refSheetShortBadge(0u)) == "REF 04");
  TEST_CHECK(std::string(inkcards::refSheetShortBadge(9u)) == "REF 04");

  std::vector<std::string> q;
  inkcards::parseUpNextText("\r\n /Books/A.epub \n/Books/B.epub\n/Books/A.epub\n\n", q);
  TEST_CHECK(q.size() == 2u && q[0] == "/Books/A.epub" && q[1] == "/Books/B.epub");
  TEST_CHECK(inkcards::toggleUpNextEntry(q, "/Books/C.epub"));
  TEST_CHECK(q.size() == 3u && q[0] == "/Books/C.epub");
  TEST_CHECK(!inkcards::toggleUpNextEntry(q, "/Books/B.epub"));
  TEST_CHECK(q.size() == 2u);
  TEST_CHECK(inkcards::removeUpNextEntry(q, "/Books/C.epub"));
  TEST_CHECK(q.size() == 1u && q[0] == "/Books/A.epub");
  TEST_CHECK(inkcards::serializeUpNextText(q) == "/Books/A.epub\n");
}

void testYearCacheRoundTripAndRollover() {
  // Dec 31, 2026 = 20818, Jan 1, 2027 = 20819
  const uint32_t dec31_2026 = inkcards::epochDayFromCivil(2026, 12, 31);
  const uint32_t jan01_2027 = inkcards::epochDayFromCivil(2027, 1, 1);
  TEST_CHECK(inkcards::YearCache::yearFromEpochDay(dec31_2026) == 2026u);
  TEST_CHECK(inkcards::YearCache::yearFromEpochDay(jan01_2027) == 2027u);
  TEST_CHECK(inkcards::YearCache::isDecember(dec31_2026));
  TEST_CHECK(!inkcards::YearCache::isDecember(jan01_2027));
  TEST_CHECK(std::string(inkcards::YearCache::monthShortName(0)) == "JAN");
  TEST_CHECK(std::string(inkcards::YearCache::monthShortName(11)) == "DEC");
  TEST_CHECK(std::string(inkcards::YearCache::monthShortName(-1)) == "---");

  inkcards::ReadingStats rs;
  rs.recordSession(inkcards::epochDayFromCivil(2026, 1, 10), 40u, 80u, "Dune", 25u, false);
  rs.recordSession(inkcards::epochDayFromCivil(2026, 10, 15), 120u, 240u, "Dune", 75u, false);
  rs.recordSession(dec31_2026, 60u, 110u, "Dune", 100u, true);

  inkcards::YearCache yc2026;
  yc2026.updateFromStats(2026u, rs, dec31_2026, "Dune", 430u, 0x12345678u);
  TEST_CHECK(yc2026.year == 2026u);
  TEST_CHECK(yc2026.activeMonths == 3u);
  TEST_CHECK(yc2026.totalPages == 220u);
  TEST_CHECK(yc2026.totalMinutes == 430u);
  TEST_CHECK(yc2026.booksFinished == 1u);
  TEST_CHECK(yc2026.peakMonthIndex() == 9);  // October
  TEST_CHECK(yc2026.averageMinutesPerActiveMonth() == 430u / 3u);

  // Save/load round-trip + CRC rejection
  inkcards::MemoryWriter mw;
  TEST_CHECK(yc2026.save(mw));
  TEST_CHECK(mw.bytes().size() == inkcards::kYearCacheTotalSize);

  inkcards::MemoryReader mr(mw.bytes());
  TEST_CHECK(inkcards::YearCache::verifyCrc(mr));
  inkcards::YearCache loaded;
  TEST_CHECK(loaded.load(mr));
  TEST_CHECK(loaded.year == 2026u);
  TEST_CHECK(loaded.activeMonths == 3u);
  TEST_CHECK(loaded.totalPages == 220u);
  TEST_CHECK(loaded.totalMinutes == 430u);
  TEST_CHECK(loaded.monthlyMinutes[0] == 80u);
  TEST_CHECK(loaded.monthlyMinutes[9] == 240u);
  TEST_CHECK(loaded.monthlyMinutes[11] == 110u);
  TEST_CHECK(loaded.topBookHash == 0x12345678u);
  TEST_CHECK(std::string(loaded.topBookTitle) == "Dune");
  TEST_CHECK(loaded.topBookMinutes == 430u);
  TEST_CHECK(loaded.lastUpdatedDay == dec31_2026);

  // Corrupt 1 byte -> primary fails, backup succeeds
  std::vector<uint8_t> corrupt = mw.bytes();
  corrupt[10] ^= 0x55u;
  inkcards::MemoryReader badR(corrupt);
  TEST_CHECK(!inkcards::YearCache::verifyCrc(badR));
  inkcards::MemoryReader goodR(mw.bytes());
  inkcards::YearCache recovered;
  bool usedBak = false;
  TEST_CHECK(inkcards::YearCache::loadWithBackup(badR, &goodR, recovered, usedBak));
  TEST_CHECK(usedBak);
  TEST_CHECK(recovered.totalMinutes == 430u);

  // Rollover ReadingStats into Jan 1, 2027 clears live yearly buckets while archived yc2026 stays intact!
  rs.rolloverToDay(jan01_2027);
  TEST_CHECK(rs.yearlyMinutesSum() == 0u);
  TEST_CHECK(rs.yearlyPagesSum() == 0u);
  TEST_CHECK(loaded.totalMinutes == 430u);
  TEST_CHECK(loaded.totalPages == 220u);
}

}  // namespace

int main(int argc, char** argv) {
  const char* triviaPath = (argc > 1) ? argv[1] : "decks/trivia.deck";
  testTriviaDeck(triviaPath);
  testMalformedDecksAndVarints();
  testSm2AndReviewState();
  testLegacyV1AndFlaggedCram();
  testRevFaultInjectionAndBackup();
  testSm2PropertyInvariants();
  testDeckReaderFuzz();
  testSessionAndBackwardClock();
  testStudyEngineAndExam();
  testReadingStats();
  testBookLedger();
  testSeededDeckShuffle();
  testNormalStudyRespectsDueAndNewCap();
  testWeekStatsSunSatAlignment();
  testYearStatsMonthBucketingAndGhostSanitization();
  testArticleStrippedMonogramLogic();
  testMorningEditionBoilerplateFilter();
  testSanitizeYearlyBucketsPreservesHistory();
  testOmnibusActivePartAndHash();
  testV13CoreRegressions();
  testStudyLog();
  testV20StudyFeatures();
  testMidnightAndRolloverHardening();
  testOmnibusSpineMatchingAndSync();
  testReadingUxUtil();
  testYearCacheRoundTripAndRollover();
  std::cout << "ALL INKCARDS CORE HOST TESTS, PROPERTIES, AND FUZZ PASSED\n";
  return 0;
}
