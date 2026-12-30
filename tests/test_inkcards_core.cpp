// Host unit tests, SM-2 property tests, and fault-injection/fuzzing for
// lib/inkcards_core (compiled with -Wall -Wextra -Werror -Wshadow -Wconversion
// -Wpedantic -fsanitize=address,undefined in CI).
#include <cassert>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "BookLedger.h"
#include "ByteStream.h"
#include "DeckReader.h"
#include "Fnv.h"
#include "InkCardsFormat.h"
#include "InkCardsSerialization.h"
#include "ReadingStats.h"
#include "ReviewState.h"
#include "Session.h"
#include "Sm2.h"
#include "StudyEngine.h"
#include "TimeUtil.h"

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
  assert(in && "failed to open test asset");
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::vector<uint8_t> makeDeckBytes(const std::string& name, uint32_t cardCount,
                                   const std::vector<std::pair<std::string, std::string>>& cards) {
  inkcards::MemoryWriter meta;
  assert(inkcards::writeString(meta, name));
  assert(inkcards::writeString(meta, ""));
  assert(inkcards::writeString(meta, ""));

  const uint32_t offsetTablePos = 20u + static_cast<uint32_t>(meta.bytes().size());
  const uint32_t cardDataPos = offsetTablePos + static_cast<uint32_t>(cards.size()) * 4u;

  std::vector<uint32_t> offsets;
  inkcards::MemoryWriter body;
  uint32_t cursor = cardDataPos;
  for (size_t i = 0; i < cards.size(); ++i) {
    offsets.push_back(cursor);
    inkcards::MemoryWriter one;
    assert(inkcards::writeU32(one, static_cast<uint32_t>(i + 1)));
    assert(inkcards::writeU8(one, 2));
    assert(inkcards::writeU8(one, inkcards::FIELD_FRONT));
    assert(inkcards::writeString(one, cards[i].first));
    assert(inkcards::writeU8(one, inkcards::FIELD_BACK));
    assert(inkcards::writeString(one, cards[i].second));
    body.write(one.bytes().data(), one.bytes().size());
    cursor += static_cast<uint32_t>(one.bytes().size());
  }

  inkcards::MemoryWriter out;
  out.write(inkcards::kDeckMagic, 4);
  assert(inkcards::writeU8(out, inkcards::kDeckVersion));
  assert(inkcards::writeU8(out, 0));
  assert(inkcards::writeU16(out, static_cast<uint16_t>(inkcards::fieldMaskBit(inkcards::FIELD_FRONT) |
                                                       inkcards::fieldMaskBit(inkcards::FIELD_BACK))));
  assert(inkcards::writeU32(out, cardCount));
  assert(inkcards::writeU32(out, offsetTablePos));
  assert(inkcards::writeU32(out, cardDataPos));
  out.write(meta.bytes().data(), meta.bytes().size());
  for (uint32_t off : offsets) assert(inkcards::writeU32(out, off));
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
  assert(bytes.size() == 17962u);

  inkcards::MemoryReader mr(bytes);
  inkcards::DeckReader dr(mr);
  assert(dr.open());
  assert(dr.isOpen());
  assert(dr.header().name == "World Trivia");
  assert(dr.header().fieldMask == 0x0073);
  assert(dr.header().offsetTablePos == 100);
  assert(dr.header().cardDataPos == 500);
  assert(dr.cardCount() == 100);

  inkcards::DeckCard c;
  assert(dr.readCard(0, c));
  assert(c.cardId == 1 && c.front == "Capital of Australia?" && c.back == "Canberra" &&
         c.hint == "Sydney|Melbourne|Perth" &&
         c.notes == "Chosen in 1908 as a compromise between Sydney and Melbourne.");
  assert(dr.readCard(1, c));
  assert(c.cardId == 2 &&
         c.front == "Which country has the most time zones, including overseas territories?" &&
         c.back == "France" && c.hint == "Russia|United States|United Kingdom");
  assert(dr.readCard(99, c));
  assert(c.cardId == 100 &&
         c.front == "Which continent has no permanent human population and no native land reptiles?" &&
         c.back == "Antarctica");
  assert(!dr.readCard(100, c));
}

void testMalformedDecksAndVarints() {
  // Byte-5 varint overflow (bits 4..7 set).
  {
    uint8_t badVarint[5] = {0x80, 0x80, 0x80, 0x80, 0x10};
    inkcards::MemoryReader r(badVarint, static_cast<uint32_t>(sizeof(badVarint)));
    uint32_t out = 0;
    assert(!inkcards::readVarint(r, out));
  }
  // Max valid uint32 varint.
  {
    uint8_t maxVarint[5] = {0xFF, 0xFF, 0xFF, 0xFF, 0x0F};
    inkcards::MemoryReader r(maxVarint, static_cast<uint32_t>(sizeof(maxVarint)));
    uint32_t out = 0;
    assert(inkcards::readVarint(r, out));
    assert(out == 0xFFFFFFFFu);
  }
  // Huge string length must fail before allocating.
  {
    uint8_t hugeStr[5] = {0xFF, 0xFF, 0xFF, 0xFF, 0x07};
    inkcards::MemoryReader r(hugeStr, static_cast<uint32_t>(sizeof(hugeStr)));
    std::string s;
    assert(!inkcards::readString(r, s));
    assert(r.seek(0));
    assert(!inkcards::skipString(r));
  }
  // Truncated header.
  {
    uint8_t trunc[8] = {'I', 'N', 'K', 'D', 1, 0, 0, 0};
    inkcards::MemoryReader r(trunc, static_cast<uint32_t>(sizeof(trunc)));
    inkcards::DeckReader dr(r);
    assert(!dr.open());
  }
  // Re-opening a malformed deck immediately after a valid deck must clear header_.
  {
    auto valid = makeDeckBytes("ValidFirst", 1, {{"Q", "A"}});
    inkcards::MemoryReader rv(valid);
    inkcards::DeckReader dr(rv);
    assert(dr.open());
    assert(dr.isOpen());
    assert(dr.header().name == "ValidFirst");
    assert(dr.cardCount() == 1);

    auto overflow = makeDeckBytes("Overflow", 0x40000001u, {});
    inkcards::MemoryReader ro(overflow);
    inkcards::DeckReader dr2(ro);
    assert(!dr2.open());
    assert(!dr2.isOpen());
    assert(dr2.header().name.empty());
    assert(dr2.cardCount() == 0);

    // Mutate the backing buffer of the already-open `dr` and re-open it.
    valid[8] = 0x01;
    valid[9] = 0x00;
    valid[10] = 0x00;
    valid[11] = 0x40;
    assert(!dr.open());
    assert(!dr.isOpen());
    assert(dr.header().name.empty());
    assert(dr.cardCount() == 0);
  }
  // Valid 0-card deck opens with cardCount() == 0.
  {
    auto bytes = makeDeckBytes("Empty", 0, {});
    inkcards::MemoryReader r(bytes);
    inkcards::DeckReader dr(r);
    assert(dr.open());
    assert(dr.cardCount() == 0);
    inkcards::DeckCard c;
    assert(!dr.readCard(0, c));
  }
  // ReviewStore huge record count must fail without OOM reserve.
  {
    inkcards::MemoryWriter w;
    w.write(inkcards::kRevMagic, 4);
    assert(inkcards::writeU8(w, inkcards::kRevVersion));
    assert(inkcards::writeU8(w, 0));
    assert(inkcards::writeU16(w, 0));
    assert(inkcards::writeU32(w, 0));
    assert(inkcards::writeU32(w, 0));
    assert(inkcards::writeU32(w, 0x0FFFFFFFu));
    assert(inkcards::writeU32(w, 0));  // dummy CRC32
    inkcards::MemoryReader r(w.bytes());
    inkcards::ReviewStore st;
    assert(!st.load(r));
  }
}

void testSm2AndReviewState() {
  // Differentiated day-1 intervals: Hard < Good < Easy.
  inkcards::CardSchedule fresh;
  auto hard = inkcards::sm2Apply(fresh, inkcards::GRADE_HARD, 100);
  auto good = inkcards::sm2Apply(fresh, inkcards::GRADE_GOOD, 100);
  auto easy = inkcards::sm2Apply(fresh, inkcards::GRADE_EASY, 100);
  assert(hard.intervalDays == 1 && good.intervalDays == 2 && easy.intervalDays == 4);
  assert(hard.intervalDays < good.intervalDays && good.intervalDays < easy.intervalDays);

  inkcards::CardSchedule s;
  s = inkcards::sm2Apply(s, inkcards::GRADE_GOOD, 100);
  assert(s.reps == 1 && s.intervalDays == 2 && s.dueDay == 102);
  s = inkcards::sm2Apply(s, inkcards::GRADE_GOOD, 102);
  assert(s.reps == 2 && s.intervalDays == 6 && s.dueDay == 108);
  s = inkcards::sm2Apply(s, inkcards::GRADE_AGAIN, 108);
  assert(s.reps == 0 && s.lapses == 1 && s.intervalDays == 1 && s.dueDay == 109);
  assert(s.easinessMilli >= inkcards::kMinEasinessMilli);

  // Round-trip + binary search order + CRC32 trailer size check.
  inkcards::ReviewStore st;
  st.newIntroduced = 3;
  st.lastReviewDay = 107;
  st.streakDays = 5;
  st.upsert(20, s);
  st.upsert(5, s);
  st.upsert(10, s);
  st.setFlagged(10, true);
  assert(st.recordCount() == 3);
  assert(st.find(10) != nullptr);
  assert(st.find(99) == nullptr);
  assert(st.isFlagged(10) && !st.isFlagged(5));

  inkcards::MemoryWriter mw;
  assert(st.save(mw));
  assert(mw.bytes().size() == inkcards::ReviewStore::expectedSerializedSize(3));
  inkcards::MemoryReader mr(mw.bytes());
  assert(inkcards::ReviewStore::verifyCrc(mr));
  inkcards::ReviewStore loaded;
  assert(loaded.load(mr));
  assert(storesEqual(st, loaded));
  assert(loaded.records()[0].cardId == 5);
  assert(loaded.records()[1].cardId == 10);
  assert(loaded.records()[2].cardId == 20);
  assert(loaded.dueCount(109) == 3);
  assert(loaded.dueCount(108) == 0);
}

void testLegacyV1AndFlaggedCram() {
  // Craft a valid legacy INKR v1 buffer (no CRC32 trailer).
  inkcards::MemoryWriter v1;
  v1.write(inkcards::kRevMagic, 4);
  assert(inkcards::writeU8(v1, inkcards::kRevVersionLegacy));
  assert(inkcards::writeU8(v1, 0));
  assert(inkcards::writeU16(v1, 1));
  assert(inkcards::writeU32(v1, 50));
  assert(inkcards::writeU32(v1, 2));
  assert(inkcards::writeU32(v1, 1));
  assert(inkcards::writeU32(v1, 1));     // cardId=1
  assert(inkcards::writeU32(v1, 55));    // dueDay=55
  assert(inkcards::writeU16(v1, 5));     // interval=5
  assert(inkcards::writeU16(v1, 2500));  // easiness
  assert(inkcards::writeU8(v1, 2));      // reps
  assert(inkcards::writeU8(v1, 0));      // lapses
  assert(inkcards::writeU8(v1, 2));      // lastGrade
  assert(inkcards::writeU8(v1, 0));      // reserved

  inkcards::MemoryReader r1(v1.bytes());
  inkcards::ReviewStore st;
  assert(st.load(r1));
  assert(st.recordCount() == 1 && st.lastReviewDay == 50 && st.streakDays == 2);
  assert(!st.isFlagged(1));

  // Flag card 2 and test cram mode (queues only flagged cards regardless of dueDay).
  auto deckBytes = makeDeckBytes("CramTest", 3, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}});
  inkcards::MemoryReader dm(deckBytes);
  inkcards::DeckReader dr(dm);
  assert(dr.open());
  st.setFlagged(2, true);
  st.setFlagged(3, true);
  st.setFlagged(3, false);  // toggle off
  assert(st.flaggedCount() == 1);

  inkcards::SessionConfig cfg;
  cfg.flaggedOnly = true;
  cfg.newCardsPerDay = 0;
  inkcards::Session cram(dr, st, cfg);
  assert(cram.build(50));
  assert(cram.stats().dueReviews == 1 && cram.stats().newCards == 0);
  assert(cram.currentIndex() == 1);  // cardId=2
  cram.grade(inkcards::GRADE_GOOD, 50);
  assert(!cram.hasCurrent());
  assert(st.newIntroduced == 1);  // cram never increments newIntroduced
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
  assert(orig.save(w));
  const std::vector<uint8_t>& good = w.bytes();

  // Every possible truncation length must fail cleanly and recover from .bak.
  for (size_t len = 0; len < good.size(); ++len) {
    inkcards::MemoryReader truncated(good.data(), static_cast<uint32_t>(len));
    inkcards::MemoryReader backup(good);
    inkcards::ReviewStore out;
    bool usedBackup = false;
    assert(!inkcards::ReviewStore::verifyCrc(truncated));
    assert(inkcards::ReviewStore::loadWithBackup(truncated, &backup, out, usedBackup));
    assert(usedBackup);
    assert(storesEqual(orig, out));
  }

  // Flipping every byte offset must fail CRC validation and recover from .bak.
  for (size_t off = 0; off < good.size(); ++off) {
    std::vector<uint8_t> corrupt = good;
    corrupt[off] ^= 0x5Au;
    inkcards::MemoryReader primary(corrupt);
    inkcards::MemoryReader backup(good);
    inkcards::ReviewStore out;
    bool usedBackup = false;
    assert(!inkcards::ReviewStore::verifyCrc(primary));
    assert(inkcards::ReviewStore::loadWithBackup(primary, &backup, out, usedBackup));
    assert(usedBackup);
    assert(storesEqual(orig, out));
  }
}

void testSm2PropertyInvariants() {
  TestRng rng(0x12345678u);
  auto deckBytes = makeDeckBytes("PropTest", 5, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}, {"Q4", "A4"}, {"Q5", "A5"}});
  inkcards::MemoryReader drMem(deckBytes);
  inkcards::DeckReader dr(drMem);
  assert(dr.open());

  inkcards::CardSchedule s;
  uint32_t day = 1000;
  uint16_t prevGoodInterval = 0;
  bool prevWasGood = false;

  for (int i = 0; i < 10000; ++i) {
    const auto grade = static_cast<inkcards::Grade>(rng.next() % 4u);
    const inkcards::CardSchedule next = inkcards::sm2Apply(s, grade, day);
    // Invariant 1: Ease factor never drops below 1.3 (1300).
    assert(next.easinessMilli >= inkcards::kMinEasinessMilli);
    // Invariant 2: Consecutive Good/Easy grades produce non-decreasing intervals.
    if (prevWasGood && (grade == inkcards::GRADE_GOOD || grade == inkcards::GRADE_EASY)) {
      assert(next.intervalDays >= prevGoodInterval);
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
      assert(st.save(mw));
      inkcards::MemoryReader mr(mw.bytes());
      inkcards::ReviewStore back;
      assert(back.load(mr));
      assert(storesEqual(st, back));
    }
  }

  // Invariant 4: Undo bijection across randomized grade + restore cycles.
  inkcards::ReviewStore ust;
  inkcards::SessionConfig ucfg;
  ucfg.newCardsPerDay = 5;
  inkcards::Session usess(dr, ust, ucfg);
  assert(usess.build(500));
  for (int i = 0; i < 500; ++i) {
    if (!usess.hasCurrent()) assert(usess.build(500 + static_cast<uint32_t>(i)));
    const auto expectedStore = ust;
    const auto beforeSnap = usess.snapshot();
    const auto beforeStats = usess.stats();
    const uint32_t beforeIdx = usess.currentIndex();
    const uint32_t beforeQ = usess.queueSize();
    const auto grade = static_cast<inkcards::Grade>(rng.next() % 4u);

    usess.grade(grade, 500 + static_cast<uint32_t>(i));
    usess.restore(beforeSnap);

    assert(storesEqual(expectedStore, ust));
    assert(usess.queueSize() == beforeQ);
    assert(usess.currentIndex() == beforeIdx);
    assert(usess.stats().remaining == beforeStats.remaining);
    assert(usess.stats().reviewedToday == beforeStats.reviewedToday);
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
      assert(!dr.isOpen());
      assert(dr.header().name.empty());
      assert(dr.cardCount() == 0);
    }
  }
}

void testSessionAndBackwardClock() {
  auto bytes = makeDeckBytes("ClockTest", 3, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}});
  inkcards::MemoryReader mr(bytes);
  inkcards::DeckReader dr(mr);
  assert(dr.open());

  inkcards::ReviewStore st;
  inkcards::SessionConfig cfg;
  cfg.newCardsPerDay = 2;
  inkcards::Session sess(dr, st, cfg);

  assert(sess.build(200));
  assert(sess.stats().newCards == 2);
  assert(sess.stats().remaining == 2);

  // Snapshot + rollback check.
  auto snap = sess.snapshot();
  sess.grade(inkcards::GRADE_GOOD, 200);
  assert(st.streakDays == 1 && st.lastReviewDay == 200 && st.newIntroduced == 1);
  sess.restore(snap);
  assert(st.streakDays == 0 && st.lastReviewDay == 0 && st.newIntroduced == 0);

  // Real day 200 (Hard -> dueDay 201 under differentiated day-1 SM-2 intervals) + day 201 streak advance.
  sess.grade(inkcards::GRADE_HARD, 200);
  assert(st.streakDays == 1 && st.lastReviewDay == 200 && st.newIntroduced == 1);
  assert(sess.build(201));
  assert(sess.stats().dueReviews == 1 && sess.stats().newCards == 2);
  sess.grade(inkcards::GRADE_EASY, 201);
  assert(st.streakDays == 2 && st.lastReviewDay == 201 && st.newIntroduced == 0);
  sess.grade(inkcards::GRADE_GOOD, 201);
  assert(st.newIntroduced == 1);

  // Backward clock jump to day 195 must preserve streakDays, lastReviewDay, newIntroduced.
  assert(sess.build(195));
  assert(sess.stats().newCards == 1);
  sess.grade(inkcards::GRADE_GOOD, 195);
  assert(st.streakDays == 2);
  assert(st.lastReviewDay == 201);
  assert(st.newIntroduced == 2);

  // Intraday re-queueing on GRADE_AGAIN + Undo via Snapshot.
  {
    auto qbytes = makeDeckBytes("RequeueTest", 3, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}});
    inkcards::MemoryReader qr(qbytes);
    inkcards::DeckReader qd(qr);
    assert(qd.open());
    inkcards::ReviewStore qs;
    inkcards::SessionConfig qcfg;
    qcfg.newCardsPerDay = 10;
    inkcards::Session qsess(qd, qs, qcfg);
    assert(qsess.build(300));
    assert(qsess.stats().remaining == 3);
    assert(qsess.currentIndex() == 0);

    const auto undoSnap = qsess.snapshot();
    qsess.grade(inkcards::GRADE_AGAIN, 300);
    assert(qsess.queueSize() == 4);
    assert(qsess.stats().remaining == 3);
    assert(qsess.currentIndex() == 1);
    assert(qs.newIntroduced == 1);

    qsess.restore(undoSnap);
    assert(qsess.queueSize() == 3);
    assert(qsess.stats().remaining == 3);
    assert(qsess.currentIndex() == 0);
    assert(qs.recordCount() == 0 && qs.newIntroduced == 0);

    qsess.grade(inkcards::GRADE_AGAIN, 300);
    qsess.grade(inkcards::GRADE_GOOD, 300);
    qsess.grade(inkcards::GRADE_GOOD, 300);
    assert(qsess.hasCurrent());
    assert(qsess.currentIndex() == 0);
    assert(!qsess.currentIsNew());
    qsess.grade(inkcards::GRADE_GOOD, 300);
    assert(!qsess.hasCurrent());
    assert(qs.newIntroduced == 3);
  }

  assert(inkcards::deckIdHex("Trivia").size() == 8);
  assert(inkcards::dayNumber(86400u * 10u, 0) == 10u);
}

void testStudyEngineAndExam() {
  // Cloze deletion parsing
  const auto c1 = inkcards::parseCloze("The capital of France is {{c1::Paris}}.");
  assert(c1.hasCloze);
  assert(c1.maskedPrompt == "The capital of France is [...].");
  assert(c1.answerText == "Paris");

  const auto c2 = inkcards::parseCloze("MV = {{c1::PY::price x output}}");
  assert(c2.hasCloze);
  assert(c2.maskedPrompt == "MV = [price x output]");
  assert(c2.answerText == "PY");
  assert(c2.clozeHint == "price x output");

  const auto plain = inkcards::parseCloze("Plain prompt without cloze");
  assert(!plain.hasCloze && plain.maskedPrompt == "Plain prompt without cloze");

  // Readiness index bounds
  inkcards::ReadinessInputs ri;
  ri.totalCards = 20u;
  ri.masteredCards = 10u;
  ri.totalReps = 18u;
  ri.totalLapses = 2u;
  ri.streakDays = 7u;
  const uint8_t score = inkcards::computeReadinessScore(ri);
  assert(score >= 65u && score <= 100u);

  inkcards::ReadinessInputs empty;
  assert(inkcards::computeReadinessScore(empty) == 0u);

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
  assert(weakIdx.size() == 1u && weakIdx[0] == 0u);

  // Timed exam session
  inkcards::ExamSession ex;
  ex.start(4u, 120u, 1000u);
  ex.recordAnswer(0u, true);
  ex.recordAnswer(1u, false);
  ex.recordAnswer(2u, true);
  ex.recordAnswer(3u, true);
  ex.finish(1040u);
  assert(ex.scorePercent() == 75u);
  assert(ex.elapsedSeconds(1200u) == 40u);
  assert(ex.remainingSeconds(1040u) == 80u);
  assert(ex.avgSecPerQuestion(1040u) == 10u);
  assert(ex.missedIndices().size() == 1u && ex.missedIndices()[0] == 1u);
}

void testReadingStats() {
  inkcards::ReadingStats rs;
  rs.recordSession(500u, 12u, 18u, "Dune", 15u, false);
  assert(rs.booksStarted == 1u && rs.booksFinished == 0u);
  assert(rs.totalPages == 12u && rs.todayPages == 12u && rs.totalMinutes == 18u);
  // Day 500: (500 + 4) % 7 = 0 (Sunday bucket).
  assert(rs.streakDays == 1u && rs.pagesPerDay[0] == 12u && rs.lastBookPercent == 15u);

  // Next consecutive day (501 = Monday, bucket 1) increments streak inside same calendar week.
  rs.recordSession(501u, 20u, 25u, "Dune", 25u, false);
  assert(rs.streakDays == 2u && rs.pagesPerDay[0] == 12u && rs.pagesPerDay[1] == 20u);
  assert(rs.totalPages == 32u && rs.todayPages == 20u && rs.booksStarted == 1u);

  // Skip 2 days (504 = Thursday, bucket 4) -> streak resets to 1, Tuesday/Wednesday remain 0.
  rs.recordSession(504u, 7u, 10u, "Dune", 100u, true);
  assert(rs.streakDays == 1u && rs.booksFinished == 1u);
  assert(rs.pagesPerDay[0] == 12u && rs.pagesPerDay[1] == 20u && rs.pagesPerDay[2] == 0u &&
         rs.pagesPerDay[3] == 0u && rs.pagesPerDay[4] == 7u);

  // Serialization round-trip + exact 256-byte CRC32 check.
  inkcards::MemoryWriter mw;
  assert(rs.save(mw));
  assert(mw.bytes().size() == inkcards::ReadingStats::expectedSerializedSize());
  inkcards::MemoryReader mr(mw.bytes());
  assert(inkcards::ReadingStats::verifyCrc(mr));
  inkcards::ReadingStats loaded;
  assert(loaded.load(mr));
  assert(loaded.totalPages == rs.totalPages && loaded.streakDays == rs.streakDays &&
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
    assert(inkcards::ReadingStats::loadWithBackup(pr, &bk, recFlip, usedBk));
    assert(usedBk && recFlip.totalPages == 39u && recFlip.booksFinished == 1u);
  }
  const size_t truncLens[3] = {0u, 127u, mw.bytes().size() - 1u};
  for (size_t tlen : truncLens) {
    std::vector<uint8_t> trunc(mw.bytes().begin(), mw.bytes().begin() + static_cast<std::ptrdiff_t>(tlen));
    inkcards::MemoryReader pr(trunc);
    inkcards::MemoryReader bk(mw.bytes());
    inkcards::ReadingStats recTrunc;
    bool usedBk = false;
    assert(inkcards::ReadingStats::loadWithBackup(pr, &bk, recTrunc, usedBk));
    assert(usedBk && recTrunc.totalPages == 39u && recTrunc.booksFinished == 1u);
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
    assert(!inkcards::ReadingStats::loadWithBackup(pr, &bk, emptyRec, usedBk));
  }
  std::vector<uint8_t> corrupt = mw.bytes();
  corrupt[20] ^= 0xA5u;
  inkcards::MemoryReader pr(corrupt);
  inkcards::MemoryReader bk(mw.bytes());
  inkcards::ReadingStats rec;
  bool usedBackup = false;
  assert(inkcards::ReadingStats::loadWithBackup(pr, &bk, rec, usedBackup));
  assert(usedBackup && rec.totalPages == 39u && rec.booksFinished == 1u);

  // Skip >= 7 days zeroes histogram on rollover.
  rec.rolloverToDay(520u);
  assert(rec.streakDays == 0u && rec.todayPages == 0u);
  for (size_t i = 0u; i < 7u; ++i) assert(rec.pagesPerDay[i] == 0u);

  // Per-book time accumulation (sub-minute seconds roll into minutes) + formatDuration.
  inkcards::ReadingStats pb;
  assert(inkcards::ReadingStats::formatDuration(0u).empty());
  assert(inkcards::ReadingStats::formatDuration(42u) == "42m");
  assert(inkcards::ReadingStats::formatDuration(72u) == "1h 12m");
  assert(inkcards::ReadingStats::formatDuration(120u) == "2h");

  pb.recordSessionSeconds(600u, 3u, 45u, "Meditations", 5u, false);
  assert(pb.lastBookSeconds == 45u && pb.lastBookMinutes == 0u && pb.totalMinutes == 0u);
  pb.recordSessionSeconds(600u, 4u, 45u, "Meditations", 8u, false);
  assert(pb.lastBookSeconds == 90u && pb.lastBookMinutes == 1u && pb.totalMinutes == 1u);
  pb.recordSession(600u, 10u, 71u, "Meditations", 22u, false);
  assert(pb.lastBookMinutes == 72u && pb.totalMinutes == 72u);
  assert(inkcards::ReadingStats::formatDuration(pb.lastBookMinutes) == "1h 12m");

  // Round-trip preserves per-book seconds & minutes.
  inkcards::MemoryWriter pbmw;
  assert(pb.save(pbmw));
  inkcards::MemoryReader pbmr(pbmw.bytes());
  inkcards::ReadingStats pbl;
  assert(pbl.load(pbmr));
  assert(pbl.lastBookMinutes == 72u && pbl.lastBookSeconds == 4350u && pbl.totalMinutes == 72u);

  // Switching book resets per-book counter while keeping lifetime totalMinutes.
  pbl.recordSessionSeconds(601u, 5u, 120u, "The Road", 3u, false);
  assert(pbl.booksStarted == 2u && pbl.lastBookMinutes == 2u && pbl.lastBookSeconds == 120u);
  assert(pbl.totalMinutes == 74u);

  // Weekly / Monthly / Yearly rollups + daily goal progress + streak continuation.
  assert(pbl.weeklyPages() == 22u && pbl.monthlyPages() == 22u && pbl.yearlyPagesSum() == 22u);
  assert(pbl.weeklyMinutes() == 74u && pbl.todayMinutes == 2u);
  assert(pbl.dailyGoalMinutes == inkcards::kDefaultDailyGoalMinutes);
  assert(pbl.goalProgressPercent() == 3u);
  pbl.recordSession(601u, 8u, 58u, "The Road", 6u, false);
  assert(pbl.todayMinutes == 60u && pbl.goalProgressPercent() == 100u);

  // Window pruning across 35 days clears 7d & 30d windows, resets streak, preserves yearly bucket sum.
  pbl.rolloverToDay(636u);
  assert(pbl.weeklyPages() == 0u && pbl.monthlyPages() == 0u && pbl.streakDays == 0u && pbl.todayMinutes == 0u);
  assert(pbl.yearlyPagesSum() == 30u);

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
  assert(inkcards::ReadingStats::verifyCrc(lmr));
  inkcards::ReadingStats migrated;
  assert(migrated.load(lmr));
  assert(migrated.totalPages == 42u && migrated.totalMinutes == 35u && migrated.dailyGoalMinutes == 60u);

  // booksFinished dedupe: exiting same finished book repeatedly only counts once.
  inkcards::ReadingStats fin;
  fin.recordSession(700u, 5u, 10u, "The Road", 99u, true);
  assert(fin.booksFinished == 1u);
  fin.recordSession(700u, 1u, 2u, "The Road", 100u, true);
  assert(fin.booksFinished == 1u);
  inkcards::MemoryWriter fmw;
  assert(fin.save(fmw));
  inkcards::MemoryReader fmr(fmw.bytes());
  inkcards::ReadingStats finLoaded;
  assert(finLoaded.load(fmr));
  assert(finLoaded.booksFinished == 1u);
  finLoaded.recordSession(701u, 0u, 5u, "The Road", 100u, true);
  assert(finLoaded.booksFinished == 1u);
  finLoaded.recordSession(701u, 10u, 12u, "Dune", 100u, true);
  assert(finLoaded.booksFinished == 2u);

  // Titles >= 64 bytes must match their stored 63-byte prefix without resetting duration or bumping booksStarted.
  const std::string longTitle =
      "A Very Long Book Title That Deliberately Exceeds Sixty Four Characters In Total Length";
  assert(longTitle.size() > inkcards::kReadingStatsTitleCap);
  inkcards::ReadingStats lt;
  lt.recordSessionSeconds(800u, 5u, 120u, longTitle.c_str(), 10u, false);
  assert(lt.booksStarted == 1u && lt.lastBookMinutes == 2u && lt.lastBookSeconds == 120u);
  lt.recordSessionSeconds(800u, 8u, 180u, longTitle.c_str(), 20u, false);
  assert(lt.booksStarted == 1u && lt.lastBookMinutes == 5u && lt.lastBookSeconds == 300u);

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
    assert(migratedV2.load(mrV2));
    assert(migratedV2.streakDays == 3u && migratedV2.bestStreakDays == 7u);
    assert(migratedV2.lastKnownEpochDay == 20813u);
    assert(migratedV2.minsForDaysAgo(0u) == 25u);
    assert(migratedV2.minsForDaysAgo(1u) == 15u);
    assert(migratedV2.rollingMonthlyMinutes() == 40u);
    // Goal progress clamps denominator to max(60, dailyGoalMinutes)
    migratedV2.dailyGoalMinutes = 20u;
    assert(migratedV2.goalProgressPercent() == 41u);  // 25*100/60 = 41
  }

  // minsPerDay30 ring buffer rollover + offline NEW DAY advancement + resolveEffectiveDay().
  {
    inkcards::ReadingStats r3;
    r3.recordSession(20800u, 20u, 30u, "Dune", 10u, false);
    assert(r3.lastKnownEpochDay == 20800u && r3.streakDays == 1u && r3.rollingMonthlyMinutes() == 30u);
    // Manual NEW DAY (+1) preserves streak and resets daily ring without wiping 30d history.
    const uint32_t nextDay = r3.advanceManualDay();
    assert(nextDay == 20801u && r3.lastReadDay == 20801u && r3.lastKnownEpochDay == 20801u);
    assert(r3.todayMinutes == 0u && r3.streakDays == 1u && r3.rollingMonthlyMinutes() == 30u);
    assert(r3.minsForDaysAgo(1u) == 30u && r3.minsForDaysAgo(0u) == 0u);
    assert(r3.resolveEffectiveDay(0u) == 20801u);
    assert(r3.resolveEffectiveDay(20810u) == 20810u);
    // Advance +29 days (day 20830): day 20800 wraps out of the 30-day ring buffer.
    r3.recordSession(20829u, 10u, 20u, "Dune", 25u, false);
    assert(r3.rollingMonthlyMinutes() == 50u);
    r3.rolloverToDay(20830u);
    assert(r3.rollingMonthlyMinutes() == 20u);
    assert(r3.averagePagesPerHour30d() == 30u);  // 10 pages * 60 / 20 mins = 30 p/hr
  }

  // Gregorian calendar month & year rollover (2026-12-31 -> 2027-01-01 resets yearly, keeps streak).
  {
    inkcards::ReadingStats cal;
    constexpr uint32_t k2026Dec31 = 20818u;
    constexpr uint32_t k2027Jan01 = 20819u;
    constexpr uint32_t k2027Feb01 = 20850u;
    cal.recordSession(k2026Dec31, 40u, 60u, "Dune", 10u, false);
    assert(cal.yearlyPages[11] == 40u && cal.yearlyMinutes[11] == 60u && cal.streakDays == 1u);
    cal.recordSession(k2027Jan01, 15u, 20u, "Dune", 15u, false);
    assert(cal.streakDays == 2u);  // streak survives year rollover!
    assert(cal.yearlyPages[11] == 0u && cal.yearlyMinutes[11] == 0u);  // 2026 cleared!
    assert(cal.yearlyPages[0] == 15u && cal.yearlyMinutes[0] == 20u);   // Jan 2027 bucket
    cal.recordSession(k2027Feb01, 25u, 30u, "Dune", 20u, false);
    assert(cal.yearlyPages[0] == 15u && cal.yearlyPages[1] == 25u);  // Jan & Feb distinct
    assert(cal.yearlyPagesSum() == 40u && cal.yearlyMinutesSum() == 50u);

    // Sunday-Saturday calendar week rollover (2027-01-02 Sat -> 2027-01-03 Sun resets week, keeps streak).
    inkcards::ReadingStats wk;
    wk.recordSession(20820u, 18u, 25u, "Dune", 10u, false);  // Sat (bucket 6)
    assert(wk.pagesPerDay[6] == 18u && wk.weeklyPages() == 18u && wk.streakDays == 1u);
    wk.recordSession(20821u, 12u, 15u, "Dune", 15u, false);  // Sun (bucket 0, new week)
    assert(wk.streakDays == 2u);  // streak survives Sunday rollover!
    assert(wk.pagesPerDay[6] == 0u && wk.pagesPerDay[0] == 12u && wk.weeklyPages() == 12u);
  }
}

void testBookLedger() {
  inkcards::BookLedger ledger;
  const uint32_t h1 = inkcards::BookLedger::computeBookHash("/Books/Dune.epub", "Dune");
  const uint32_t h2 = inkcards::BookLedger::computeBookHash("/Books/Hobbit.epub", "The Hobbit");
  assert(h1 != 0u && h2 != 0u && h1 != h2);
  assert(h1 == inkcards::BookLedger::computeBookHash("  /books/Dune.epub  ", "Ignored"));

  // v12.0: 1-5 star ratings round-trip + CRC32 + clamping.
  {
    assert(ledger.setRating(h1, "Dune", 5u, 20820u));
    assert(ledger.rating(h1) == 5u);
    assert(ledger.setRating(h2, "The Hobbit", 99u, 20820u));
    assert(ledger.rating(h2) == 5u);  // clamped to 5
    assert(ledger.setRating(h2, "The Hobbit", 0u, 20820u));
    assert(ledger.rating(h2) == 0u);  // cleared

    inkcards::MemoryWriter mw;
    assert(ledger.save(mw));
    inkcards::MemoryReader mr(mw.bytes());
    inkcards::BookLedger reloaded;
    assert(reloaded.load(mr));
    assert(reloaded.rating(h1) == 5u && reloaded.rating(h2) == 0u);

    // v12.0: Omnibus multi-book counting (4-book omnibus, idempotent across re-crossings).
    const uint32_t hOmni = inkcards::BookLedger::computeBookHash("/Books/Hitchhiker.epub", "Hitchhiker Omnibus");
    uint32_t booksFin = 0u;
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20820u, 25u, 4u);
    assert(booksFin == 1u);  // Book 1 completed at 25%
    // Re-crossing Book 1 boundary must NOT double-count.
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20821u, 20u, 4u);
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20821u, 25u, 4u);
    assert(booksFin == 1u);
    // Finishing Books 2, 3, 4 brings total to 4.
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20822u, 50u, 4u);
    assert(booksFin == 2u);
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20823u, 75u, 4u);
    assert(booksFin == 3u);
    booksFin += reloaded.syncOmnibusProgress(hOmni, "Hitchhiker Omnibus", 20824u, 100u, 4u);
    assert(booksFin == 4u);
    assert(reloaded.find(hOmni)->isFinished());
    assert(reloaded.find(hOmni)->completedSubBookCount() == 4u);
    // Normal single-book EPUB unaffected (subCount < 2 returns 0).
    assert(reloaded.syncOmnibusProgress(h1, "Dune", 20824u, 100u, 1u) == 0u);

    // Corrupted BKLD v2 CRC32 must fall back to backup cleanly.
    std::vector<uint8_t> badBuf = mw.bytes();
    badBuf[badBuf.size() / 2u] ^= 0x40u;
    inkcards::MemoryReader badR(badBuf);
    inkcards::MemoryReader goodR(mw.bytes());
    inkcards::BookLedger recovered;
    bool usedBackup = false;
    assert(inkcards::BookLedger::loadWithBackup(badR, &goodR, recovered, usedBackup));
    assert(usedBackup && recovered.rating(h1) == 5u);
  }

  assert(!ledger.recordSession(h1, "Dune", 10u, 600u, 20810u, 25u, false));
  assert(!ledger.recordSession(h1, "Dune", 15u, 1200u, 20811u, 60u, false));
  // First finish returns true; second finish MUST return false (no double counting).
  assert(ledger.recordSession(h1, "Dune", 20u, 900u, 20812u, 100u, true));
  assert(!ledger.recordSession(h1, "Dune", 2u, 120u, 20813u, 100u, true));
  assert(!ledger.recordSession(h2, "The Hobbit", 8u, 360u, 20814u, 15u, false));

  const auto* r1 = ledger.find(h1);
  assert(r1 != nullptr && r1->totalSeconds == 2820u && r1->totalMinutes() == 47u);
  assert(r1->pagesRead == 47u && r1->isFinished() && r1->progressPercent == 100u);
  const auto top = ledger.topBooks(2u);
  assert(top.size() == 2u && top[0].bookHash == h1 && top[1].bookHash == h2);

  // CRC32 save/load round-trip and bit-flip rejection.
  inkcards::MemoryWriter mw;
  assert(ledger.save(mw));
  assert(mw.bytes().size() == inkcards::BookLedger::expectedSerializedSize(2u));
  inkcards::MemoryReader mr(mw.bytes());
  inkcards::BookLedger loaded;
  assert(loaded.load(mr));
  assert(loaded.recordCount() == 2u && loaded.find(h2) != nullptr && loaded.find(h2)->totalMinutes() == 6u);

  auto corrupt = mw.bytes();
  corrupt[corrupt.size() / 2u] ^= 0x01u;
  inkcards::MemoryReader cmr(corrupt);
  inkcards::BookLedger bad;
  assert(!bad.load(cmr));

  // Manual markFinished() / markUnread() toggling + no double-counting of booksFinished.
  const uint32_t h3 = inkcards::BookLedger::computeBookHash("/Books/Meditations.epub", "Meditations");
  assert(!ledger.isFinished(h3));
  assert(ledger.finishedCount() == 1u);
  assert(ledger.markFinished(h3, "Meditations", 20815u));
  assert(ledger.isFinished(h3) && ledger.finishedCount() == 2u);
  // Repeated markFinished MUST return false (no double-count).
  assert(!ledger.markFinished(h3, "Meditations", 20816u));
  assert(ledger.finishedCount() == 2u);
  // Move back to main Library via markUnread().
  assert(ledger.markUnread(h3));
  assert(!ledger.isFinished(h3) && ledger.finishedCount() == 1u);
  assert(!ledger.markUnread(h3));
  // v12.5: markFinished() -> markUnread() clears both finished & countedFinished so
  // ReadingStats::booksFinished decrements on unread and increments once on re-finish.
  const uint32_t hA = inkcards::BookLedger::computeBookHash("/Books/BookA.epub", "Book A");
  const uint32_t hB = inkcards::BookLedger::computeBookHash("/Books/BookB.epub", "Book B");
  inkcards::BookLedger reconLedger;
  inkcards::ReadingStats reconStats;
  if (reconLedger.markFinished(hA, "Book A", 20818u)) reconStats.booksFinished = static_cast<uint16_t>(reconLedger.totalFinishedCredits());
  if (reconLedger.markFinished(hB, "Book B", 20819u)) reconStats.booksFinished = static_cast<uint16_t>(reconLedger.totalFinishedCredits());
  assert(reconStats.booksFinished == 2u && reconLedger.isFinished(hA) && reconLedger.isFinished(hB));
  // Repeated markFinished / recordSession while already finished MUST NOT double-count.
  assert(!reconLedger.markFinished(hA, "Book A", 20819u));
  assert(!reconLedger.recordSession(hA, "Book A", 1u, 60u, 20819u, 100u, true));
  assert(reconLedger.totalFinishedCredits() == 2u);
  // Unreading decrements reconciled booksFinished immediately.
  assert(reconLedger.markUnread(hA) && !reconLedger.isFinished(hA));
  reconStats.booksFinished = static_cast<uint16_t>(reconLedger.totalFinishedCredits());
  assert(reconStats.booksFinished == 1u);
  // Re-finishing increments once (returns true because kBookFlagCountedFinished was cleared).
  assert(reconLedger.markFinished(hA, "Book A", 20820u));
  assert(reconLedger.isFinished(hA));
  reconStats.booksFinished = static_cast<uint16_t>(reconLedger.totalFinishedCredits());
  assert(reconStats.booksFinished == 2u);
  assert(!reconLedger.markFinished(hA, "Book A", 20821u));
  assert(reconLedger.totalFinishedCredits() == 2u);

  // v12.5: Omnibus at 25% (1/5 sub-books done, finished == false) preserves totalFinishedCredits() == 1.
  inkcards::BookLedger omniLedger;
  const uint32_t hOmni5 = inkcards::BookLedger::computeBookHash("/Books/FiveBookOmni.epub", "Five Book Omni");
  assert(omniLedger.syncOmnibusProgress(hOmni5, "Five Book Omni", 20820u, 25u, 5u) == 1u);
  assert(omniLedger.find(hOmni5) != nullptr && !omniLedger.find(hOmni5)->isFinished());
  assert(omniLedger.find(hOmni5)->completedSubBookCount() == 1u);
  assert(omniLedger.totalFinishedCredits() == 1u);
  // Marking partial omnibus unread clears omnibusDoneMask and drops credits to 0.
  assert(omniLedger.markUnread(hOmni5));
  assert(omniLedger.totalFinishedCredits() == 0u);
  assert(!omniLedger.markUnread(hOmni5));
}

void testSeededDeckShuffle() {
  std::vector<std::pair<std::string, std::string>> cards;
  for (int i = 0; i < 20; ++i) {
    cards.emplace_back("Q" + std::to_string(i), "A" + std::to_string(i));
  }
  const auto bytes = makeDeckBytes("ShuffleTest", static_cast<uint32_t>(cards.size()), cards);
  inkcards::MemoryReader reader(bytes);
  inkcards::DeckReader deck(reader);
  assert(deck.open());
  const uint32_t total = deck.cardCount();
  assert(total == 20u);

  inkcards::ReviewStore store;
  auto collectOrder = [&](uint32_t seed) {
    inkcards::SessionConfig cfg;
    cfg.includeAll = true;
    cfg.shuffleSeed = seed;
    inkcards::Session s(deck, store, cfg);
    assert(s.build(100u));
    std::vector<uint32_t> out;
    while (s.hasCurrent()) {
      out.push_back(s.currentIndex());
      s.grade(inkcards::GRADE_GOOD, 100u);
    }
    return out;
  };

  // Seed 0 = natural deck order (0, 1, 2, ..., total-1).
  const auto nat = collectOrder(0u);
  assert(nat.size() == total);
  for (uint32_t i = 0u; i < total; ++i) assert(nat[i] == i);

  // Seeded permutation covers every card exactly once (no drops, no duplicates).
  const auto s1a = collectOrder(0xA5A55A5Au);
  const auto s1b = collectOrder(0xA5A55A5Au);
  const auto s2 = collectOrder(0x12345678u);
  assert(s1a.size() == total && s1b.size() == total && s2.size() == total);
  assert(s1a == s1b);  // Resume with same seed reproduces exact card sequence.
  assert(s1a != nat);
  assert(s1a != s2);
  std::vector<uint8_t> seen(total, 0u);
  for (uint32_t idx : s1a) {
    assert(idx < total);
    assert(seen[idx] == 0u);
    seen[idx] = 1u;
  }
}

void testNormalStudyRespectsDueAndNewCap() {
  auto bytes = makeDeckBytes("CapTest", 5, {{"Q1", "A1"}, {"Q2", "A2"}, {"Q3", "A3"}, {"Q4", "A4"}, {"Q5", "A5"}});
  inkcards::MemoryReader mr(bytes);
  inkcards::DeckReader dr(mr);
  assert(dr.open());

  inkcards::ReviewStore st;
  inkcards::SessionConfig cfg;
  cfg.newCardsPerDay = 2u;
  cfg.flaggedOnly = false;
  cfg.includeAll = false;

  inkcards::Session sess(dr, st, cfg);
  assert(sess.build(1000u));
  // Only 2 new cards queued (respecting dailyNewCap = 2), not all 5 cards.
  assert(sess.stats().newCards == 2u);
  assert(sess.stats().dueReviews == 0u);
  assert(sess.stats().remaining == 2u);

  // Grade both cards Good so they are scheduled in the future (not due today).
  assert(sess.hasCurrent());
  sess.grade(inkcards::GRADE_GOOD, 1000u);
  assert(sess.hasCurrent());
  sess.grade(inkcards::GRADE_GOOD, 1000u);
  assert(!sess.hasCurrent());

  // Rebuilding on the same day with includeAll = false yields 0 due and 0 new.
  inkcards::Session sess2(dr, st, cfg);
  assert(sess2.build(1000u));
  assert(sess2.stats().remaining == 0u);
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
  assert(rs.lastReadDay == tuesday);

  uint32_t weekMins[7] = {0u, 0u, 0u, 0u, 0u, 0u, 0u};
  uint32_t weekTotal = 0u;
  const int dow = static_cast<int>((rs.lastReadDay + 4u) % 7u);
  assert(dow == 2);
  for (int slot = 0; slot <= dow; ++slot) {
    const uint32_t daysAgo = static_cast<uint32_t>(dow - slot);
    const uint32_t wm = rs.minsForDaysAgo(daysAgo);
    weekMins[slot] = wm;
    weekTotal += wm;
  }
  assert(weekMins[0] == 120u);
  assert(weekMins[1] == 150u);
  assert(weekMins[2] == 27u);
  assert(weekMins[3] == 0u && weekMins[4] == 0u && weekMins[5] == 0u && weekMins[6] == 0u);
  assert(weekTotal == 297u);  // strictly excludes -3d (10m)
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
  assert(rs.totalMinutes == decSum);
  assert(rs.yearlyMinutes[11] == decSum);
  assert(rs.yearlyMinutes[9] == 0u);

  // Inject bogus October ghost bucket (e.g., from pre-NTP clock glitch)
  rs.yearlyMinutes[9] = 180u;
  assert(rs.yearlyMinutesSum() > rs.totalMinutes);
  rs.sanitizeYearlyBuckets();
  assert(rs.yearlyMinutes[9] == 0u);
  assert(rs.yearlyMinutes[11] == decSum);

  // v12.11: Legacy (day / 30) % 12 == 9 bug where sum(yearlyMinutes) == totalMinutes
  // (116m mis-bucketed into Oct [9] + 232m in Dec [11] == 348m total, all within 30d).
  inkcards::ReadingStats leg;
  leg.recordSessionSeconds(dec29 - 3u, 50u, 5u * 60u, "Dec Book", 10u, false);
  leg.recordSessionSeconds(dec29 - 2u, 200u, 153u * 60u, "Dec Book", 35u, false);
  leg.recordSessionSeconds(dec29 - 1u, 300u, 163u * 60u, "Dec Book", 75u, false);
  leg.recordSessionSeconds(dec29, 166u, 27u * 60u, "Dec Book", 90u, false);
  assert(leg.totalMinutes == 348u && leg.totalPages == 716u);
  leg.yearlyMinutes[9] = 116u;
  leg.yearlyMinutes[11] = 232u;
  leg.yearlyPages[9] = 291u;
  leg.yearlyPages[11] = 425u;
  assert(leg.yearlyMinutesSum() == leg.totalMinutes);
  assert(leg.yearlyPagesSum() == leg.totalPages);
  leg.sanitizeYearlyBuckets();
  assert(leg.yearlyMinutes[9] == 0u && leg.yearlyMinutes[11] == 348u);
  assert(leg.yearlyPages[9] == 0u && leg.yearlyPages[11] == 716u);
}

void testArticleStrippedMonogramLogic() {
  // Mirror of x4c::formatArticleStrippedMonogram() contract (keeps apostrophes, skips stop words).
  auto monogram = [](const std::string& title) -> std::string {
    auto toUpper = [](char c) -> char {
      return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
    };
    auto isWordChar = [](const std::string& s, size_t idx) -> bool {
      const char c = s[idx];
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '\'') return true;
      if (idx + 2u < s.size() && static_cast<unsigned char>(s[idx]) == 0xE2u &&
          static_cast<unsigned char>(s[idx + 1u]) == 0x80u && static_cast<unsigned char>(s[idx + 2u]) == 0x99u) {
        return true;
      }
      return false;
    };
    auto lowerWord = [](const std::string& w) -> std::string {
      std::string out;
      for (char c : w) out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
      return out;
    };
    auto isStopWord = [&](const std::string& w) -> bool {
      const std::string lw = lowerWord(w);
      return lw == "of" || lw == "the" || lw == "and" || lw == "to" || lw == "in" ||
             lw == "a" || lw == "an" || lw == "for" || lw == "on";
    };
    std::string s = title;
    size_t st = 0u;
    while (st < s.size() && (s[st] == ' ' || s[st] == '\t')) ++st;
    s = s.substr(st);
    const std::string ls = lowerWord(s.substr(0u, 4u));
    if (ls.rfind("the ", 0u) == 0u) s = s.substr(4u);
    else if (ls.rfind("an ", 0u) == 0u) s = s.substr(3u);
    else if (ls.rfind("a ", 0u) == 0u) s = s.substr(2u);

    std::vector<std::string> words;
    size_t i = 0u;
    while (i < s.size()) {
      while (i < s.size() && !isWordChar(s, i)) ++i;
      if (i >= s.size()) break;
      const size_t ws = i;
      while (i < s.size() && isWordChar(s, i)) {
        if (i + 2u < s.size() && static_cast<unsigned char>(s[i]) == 0xE2u &&
            static_cast<unsigned char>(s[i + 1u]) == 0x80u && static_cast<unsigned char>(s[i + 2u]) == 0x99u) {
          i += 3u;
        } else {
          ++i;
        }
      }
      words.push_back(s.substr(ws, i - ws));
    }
    if (words.empty()) return "BK";
    std::string res;
    res.push_back(toUpper(words[0][0]));
    for (size_t k = 1u; k < words.size(); ++k) {
      if (!isStopWord(words[k])) {
        res.push_back(toUpper(words[k][0]));
        return res;
      }
    }
    if (words[0].size() > 1u) res.push_back(toUpper(words[0][1]));
    else if (words.size() > 1u) res.push_back(toUpper(words[1][0]));
    return res;
  };
  assert(monogram("The Hitchhiker's Guide to the Galaxy") == "HG");
  assert(monogram("The Hitchhiker\xE2\x80\x99s Guide to the Galaxy") == "HG");
  assert(monogram("Atlas Shrugged") == "AS");
  assert(monogram("The Anarchist Cookbook") == "AC");
  assert(monogram("The Count of Monte Cristo") == "CM");
  assert(monogram("The Forgotten Soldier") == "FS");
}

void testMorningEditionBoilerplateFilter() {
  // All 6 real news headlines containing section keywords must PASS (return false).
  assert(!inkcards::isMorningEditionBoilerplate("Local council approves Tucson transit expansion"));
  assert(!inkcards::isMorningEditionBoilerplate("Global markets tumble after central bank guidance"));
  assert(!inkcards::isMorningEditionBoilerplate("Severe weather warning issued across valley counties"));
  assert(!inkcards::isMorningEditionBoilerplate("Sports betting revenue sets quarterly state record"));
  assert(!inkcards::isMorningEditionBoilerplate("Consumer price index ticks higher in latest report"));
  assert(!inkcards::isMorningEditionBoilerplate("Editorial board resigns over newsroom policy shift"));
  // Exact boilerplate section headers & Roman-numeral prefixes must be filtered (return true).
  assert(inkcards::isMorningEditionBoilerplate("Cover"));
  assert(inkcards::isMorningEditionBoilerplate("  local  "));
  assert(inkcards::isMorningEditionBoilerplate("Markets"));
  assert(inkcards::isMorningEditionBoilerplate("WEATHER"));
  assert(inkcards::isMorningEditionBoilerplate("Sports"));
  assert(inkcards::isMorningEditionBoilerplate("Index"));
  assert(inkcards::isMorningEditionBoilerplate("Editorial"));
  assert(inkcards::isMorningEditionBoilerplate("Front Page"));
  assert(inkcards::isMorningEditionBoilerplate("Corroborated Wire"));
  assert(inkcards::isMorningEditionBoilerplate("Table of Contents"));
  assert(inkcards::isMorningEditionBoilerplate("The Morning Edition"));
  assert(inkcards::isMorningEditionBoilerplate("Daily Briefing"));
  assert(inkcards::isMorningEditionBoilerplate("Masthead"));
  assert(inkcards::isMorningEditionBoilerplate("I. Front Page Briefing For Readers"));
  assert(inkcards::isMorningEditionBoilerplate("X. Final Wire Summary Of Today"));
  assert(inkcards::isMorningEditionBoilerplate("Too short line"));
}

void testSanitizeYearlyBucketsPreservesHistory() {
  // When !allIn30d (history extends beyond the 30-day rolling ring), sanitizeYearlyBuckets()
  // must NOT wipe >30-day yearly buckets even if yearlySum > total.
  inkcards::ReadingStats rs;
  const uint32_t dec29 = 20816u;
  rs.recordSessionSeconds(dec29, 30u, 60u * 60u, "Recent Book", 20u, false);
  // Simulate >30-day cumulative reading history and earlier-month yearly totals.
  rs.totalMinutes = 600u;
  rs.totalPages = 1200u;
  rs.yearlyMinutes[8] = 300u;   // Sep
  rs.yearlyMinutes[9] = 280u;   // Oct
  rs.yearlyMinutes[11] = 120u;  // Dec -> sum = 700 > totalMinutes (600), !allMinsIn30d
  rs.yearlyPages[8] = 600u;
  rs.yearlyPages[9] = 550u;
  rs.yearlyPages[11] = 150u;    // sum = 1300 > totalPages (1200), !allPagesIn30d
  assert(rs.rollingMonthlyMinutes() < rs.totalMinutes);
  assert(rs.monthlyPages() < rs.totalPages);
  rs.sanitizeYearlyBuckets();
  assert(rs.yearlyMinutes[8] == 300u && rs.yearlyMinutes[9] == 280u && rs.yearlyMinutes[11] == 120u);
  assert(rs.yearlyPages[8] == 600u && rs.yearlyPages[9] == 550u && rs.yearlyPages[11] == 150u);
}

void testOmnibusActivePartAndHash() {
  assert(inkcards::computeActiveOmnibusPart(0u, 0u, 0u) == 0u);
  assert(inkcards::computeActiveOmnibusPart(0u, 1u, 50u) == 0u);
  assert(inkcards::computeActiveOmnibusPart(0u, 5u, 0u) == 1u);
  assert(inkcards::computeActiveOmnibusPart(1u, 5u, 25u) == 2u);
  assert(inkcards::computeActiveOmnibusPart(4u, 5u, 85u) == 5u);
  assert(inkcards::computeActiveOmnibusPart(5u, 5u, 100u) == 5u);
  assert(inkcards::computeActiveOmnibusPart(2u, 5u, 99u) == 5u);
  // Byte-for-byte FNV-1a 32-bit hash parity with tools/build_omni_covers.py
  assert(inkcards::BookLedger::computeBookHash(
             "/Books/Sci-Fi & Fantasy/The Hitchhiker's Guide to the G - Douglas Adams.epub", "") == 0xe63fb936u);
  assert(inkcards::BookLedger::computeBookHash(
             "/Books/Sci-Fi & Fantasy/Red Rising Anthology Anthology - Pierce Brown.epub", "") == 0x86411cc1u);
  assert(inkcards::BookLedger::computeBookHash(
             "/Books/Sci-Fi & Fantasy/The Gentleman Bastard Series (1-3) - Scott Lynch.epub", "") == 0xf7eb81ddu);
  assert(inkcards::BookLedger::computeBookHash(
             "/Books/History/David McCullough Library E-Book - David McCullough.epub", "") == 0x2229b7d9u);
}

}  // namespace

int main(int argc, char** argv) {
  static_assert(sizeof(inkcards::Session::Snapshot) <= 64u, "Undo must stay bounded");
  static_assert(inkcards::alternativesNeeded(false) == 3u);
  static_assert(inkcards::alternativesNeeded(true) == 1u);
  {
    TestRng randomSource(1234u);
    for (uint32_t n : {0u, 1u, 14u, 15u, 16u, 10000u}) {
      const auto ids = inkcards::sampleCards(n, 15u, [&]() { return randomSource.next(); });
      assert(ids.size() == (n < 15u ? n : 15u));
      for (size_t i = 0; i < ids.size(); ++i) {
        assert(ids[i] < n);
        for (size_t j = 0; j < i; ++j) assert(ids[i] != ids[j]);
      }
    }
    inkcards::ExamSession timed;
    timed.start(4u, 120u, 0u);
    assert(!timed.isExpired(119u) && timed.isExpired(120u) && timed.isExpired(121u));
    timed.recordAnswer(0u, true);
    timed.finish(120u);
    timed.recordAnswer(1u, true);
    assert(timed.answeredCount() == 1u && timed.scorePercent() == 25u);
    auto data = makeDeckBytes("Practice", 3, {{"A","a"},{"B","b"},{"C","c"}});
    inkcards::MemoryReader reader(data);
    inkcards::DeckReader deck(reader);
    assert(deck.open());
    inkcards::ReviewStore history;
    inkcards::SessionConfig config;
    config.newCardsPerDay = 1u;
    inkcards::Session due(deck, history, config);
    assert(due.build(42u) && due.queueSize() == 1u);
    due.grade(inkcards::GRADE_GOOD, 42u);
    assert(due.build(42u) && !due.hasCurrent());
    const auto expected = history;
    config.includeAll = true;
    inkcards::Session practice(deck, history, config);
    assert(practice.build(42u) && practice.queueSize() == 3u);
    for (int i = 0; i < 3; ++i) practice.practiceNext();
    assert(!practice.hasCurrent() && storesEqual(expected, history));
    assert(practice.build(42u));
    const auto checkpoint = practice.snapshot();
    practice.grade(inkcards::GRADE_AGAIN, 43u);
    history.setFlagged(practice.currentCardId(), true);
    const auto flaggedId = practice.currentCardId();
    practice.restore(checkpoint);
    assert(history.isFlagged(flaggedId) && history.lastReviewDay == 42u);
    assert(practice.queueSize() == 3u && practice.currentIndex() == 0u);
  }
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
  std::cout << "ALL INKCARDS CORE HOST TESTS, PROPERTIES, AND FUZZ PASSED\n";
  return 0;
}
