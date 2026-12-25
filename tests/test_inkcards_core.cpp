// Host unit tests for lib/inkcards_core (compiled with -Wall -Wextra -Werror
// -fsanitize=address,undefined in CI).
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "ByteStream.h"
#include "DeckReader.h"
#include "Fnv.h"
#include "InkCardsFormat.h"
#include "ReviewState.h"
#include "InkCardsSerialization.h"
#include "Session.h"
#include "Sm2.h"
#include "TimeUtil.h"

namespace {

std::vector<uint8_t> readFileBytes(const char* path) {
  std::ifstream in(path, std::ios::binary);
  assert(in && "failed to open test asset");
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::vector<uint8_t> makeDeckBytes(const std::string& name, uint32_t cardCount,
                                   const std::vector<std::pair<std::string, std::string>>& cards) {
  inkcards::MemoryWriter meta;
  inkcards::writeString(meta, name);
  inkcards::writeString(meta, "");
  inkcards::writeString(meta, "");

  const uint32_t offsetTablePos = 20u + static_cast<uint32_t>(meta.bytes().size());
  const uint32_t cardDataPos = offsetTablePos + static_cast<uint32_t>(cards.size()) * 4u;

  std::vector<uint32_t> offsets;
  inkcards::MemoryWriter body;
  uint32_t cursor = cardDataPos;
  for (size_t i = 0; i < cards.size(); ++i) {
    offsets.push_back(cursor);
    inkcards::MemoryWriter one;
    inkcards::writeU32(one, static_cast<uint32_t>(i + 1));
    inkcards::writeU8(one, 2);
    inkcards::writeU8(one, inkcards::FIELD_FRONT);
    inkcards::writeString(one, cards[i].first);
    inkcards::writeU8(one, inkcards::FIELD_BACK);
    inkcards::writeString(one, cards[i].second);
    body.write(one.bytes().data(), one.bytes().size());
    cursor += static_cast<uint32_t>(one.bytes().size());
  }

  inkcards::MemoryWriter out;
  out.write(inkcards::kDeckMagic, 4);
  inkcards::writeU8(out, inkcards::kDeckVersion);
  inkcards::writeU8(out, 0);
  inkcards::writeU16(out, static_cast<uint16_t>(inkcards::fieldMaskBit(inkcards::FIELD_FRONT) |
                                                 inkcards::fieldMaskBit(inkcards::FIELD_BACK)));
  inkcards::writeU32(out, cardCount);
  inkcards::writeU32(out, offsetTablePos);
  inkcards::writeU32(out, cardDataPos);
  out.write(meta.bytes().data(), meta.bytes().size());
  for (uint32_t off : offsets) inkcards::writeU32(out, off);
  out.write(body.bytes().data(), body.bytes().size());
  return out.bytes();
}

void testTriviaDeck(const char* deckPath) {
  auto bytes = readFileBytes(deckPath);
  assert(bytes.size() == 349);

  inkcards::MemoryReader mr(bytes);
  inkcards::DeckReader dr(mr);
  assert(dr.open());
  assert(dr.isOpen());
  assert(dr.header().name == "Trivia");
  assert(dr.header().fieldMask == 0x0033);
  assert(dr.header().offsetTablePos == 29);
  assert(dr.header().cardDataPos == 49);
  assert(dr.cardCount() == 5);

  inkcards::DeckCard c;
  assert(dr.readCard(0, c));
  assert(c.cardId == 1 && c.front == "Largest planet?" && c.back == "Jupiter" &&
         c.hint == "Saturn|Neptune|Uranus" && c.notes.empty());
  assert(dr.readCard(1, c));
  assert(c.cardId == 2 && c.front == "Year of the first Moon landing?" && c.back == "1969" &&
         c.notes == "Apollo 11" && c.hint == "1965|1971|1973");
  assert(dr.readCard(4, c));
  assert(c.cardId == 5 && c.front == "Capital of Australia?" && c.back == "Canberra");
  assert(!dr.readCard(5, c));
}

void testMalformedDecksAndVarints() {
  // Byte-5 varint overflow (bits 4..7 set).
  {
    uint8_t badVarint[5] = {0x80, 0x80, 0x80, 0x80, 0x10};
    inkcards::MemoryReader r(badVarint, sizeof(badVarint));
    uint32_t out = 0;
    assert(!inkcards::readVarint(r, out));
  }
  // Max valid uint32 varint.
  {
    uint8_t maxVarint[5] = {0xFF, 0xFF, 0xFF, 0xFF, 0x0F};
    inkcards::MemoryReader r(maxVarint, sizeof(maxVarint));
    uint32_t out = 0;
    assert(inkcards::readVarint(r, out));
    assert(out == 0xFFFFFFFFu);
  }
  // Huge string length must fail before allocating.
  {
    uint8_t hugeStr[5] = {0xFF, 0xFF, 0xFF, 0xFF, 0x07};
    inkcards::MemoryReader r(hugeStr, sizeof(hugeStr));
    std::string s;
    assert(!inkcards::readString(r, s));
    assert(r.seek(0));
    assert(!inkcards::skipString(r));
  }
  // Truncated header.
  {
    uint8_t trunc[8] = {'I', 'N', 'K', 'D', 1, 0, 0, 0};
    inkcards::MemoryReader r(trunc, sizeof(trunc));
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

    // Mutate the backing buffer of the already-open `dr` to overflow cardCount
    // and re-open the exact same DeckReader instance.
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
    inkcards::writeU8(w, inkcards::kRevVersion);
    inkcards::writeU8(w, 0);
    inkcards::writeU16(w, 0);
    inkcards::writeU32(w, 0);
    inkcards::writeU32(w, 0);
    inkcards::writeU32(w, 0x0FFFFFFFu);
    inkcards::MemoryReader r(w.bytes());
    inkcards::ReviewStore st;
    assert(!st.load(r));
  }
}

void testSm2AndReviewState() {
  // New cards must have strictly differentiated initial intervals: Hard < Good < Easy.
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

  // Round-trip + binary search order.
  inkcards::ReviewStore st;
  st.newIntroduced = 3;
  st.lastReviewDay = 107;
  st.streakDays = 5;
  st.upsert(20, s);
  st.upsert(5, s);
  st.upsert(10, s);
  assert(st.recordCount() == 3);
  assert(st.find(10) != nullptr);
  assert(st.find(99) == nullptr);

  inkcards::MemoryWriter mw;
  assert(st.save(mw));
  inkcards::MemoryReader mr(mw.bytes());
  inkcards::ReviewStore loaded;
  assert(loaded.load(mr));
  assert(loaded.newIntroduced == 3);
  assert(loaded.lastReviewDay == 107);
  assert(loaded.streakDays == 5);
  assert(loaded.recordCount() == 3);
  assert(loaded.records()[0].cardId == 5);
  assert(loaded.records()[1].cardId == 10);
  assert(loaded.records()[2].cardId == 20);
  assert(loaded.dueCount(109) == 3);
  assert(loaded.dueCount(108) == 0);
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
  // First item is due review Q1 (isNew=false), so newIntroduced resets to 0 on day 201.
  sess.grade(inkcards::GRADE_EASY, 201);
  assert(st.streakDays == 2 && st.lastReviewDay == 201 && st.newIntroduced == 0);
  // Second item is new card Q2 (isNew=true), raising newIntroduced to 1.
  sess.grade(inkcards::GRADE_GOOD, 201);
  assert(st.newIntroduced == 1);

  // Backward clock jump to day 195 must preserve streakDays, lastReviewDay, newIntroduced.
  assert(sess.build(195));
  assert(sess.stats().newCards == 1);  // budget respects newIntroduced=1 (only Q3 left)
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
    // Card 0 was re-queued within the same session (queue size grew 3 -> 4, remaining still 3).
    assert(qsess.queueSize() == 4);
    assert(qsess.stats().remaining == 3);
    assert(qsess.currentIndex() == 1);
    assert(qs.newIntroduced == 1);

    // Undo restores exact queue, position, and store (no duplicate re-queued card).
    qsess.restore(undoSnap);
    assert(qsess.queueSize() == 3);
    assert(qsess.stats().remaining == 3);
    assert(qsess.currentIndex() == 0);
    assert(qs.recordCount() == 0 && qs.newIntroduced == 0);

    // Re-apply Again and confirm card 0 returns after remaining items.
    qsess.grade(inkcards::GRADE_AGAIN, 300);
    qsess.grade(inkcards::GRADE_GOOD, 300);  // card 1
    qsess.grade(inkcards::GRADE_GOOD, 300);  // card 2
    assert(qsess.hasCurrent());
    assert(qsess.currentIndex() == 0);
    assert(!qsess.currentIsNew());
    qsess.grade(inkcards::GRADE_GOOD, 300);  // re-queued card 0
    assert(!qsess.hasCurrent());
    assert(qs.newIntroduced == 3);
  }

  // FNV sanity + TimeUtil sanity.
  assert(inkcards::deckIdHex("Trivia").size() == 8);
  assert(inkcards::dayNumber(86400u * 10u, 0) == 10u);
}

}  // namespace

int main(int argc, char** argv) {
  const char* triviaPath = (argc > 1) ? argv[1] : "decks/trivia.deck";
  testTriviaDeck(triviaPath);
  testMalformedDecksAndVarints();
  testSm2AndReviewState();
  testSessionAndBackwardClock();
  std::cout << "ALL INKCARDS CORE HOST TESTS PASSED\n";
  return 0;
}
