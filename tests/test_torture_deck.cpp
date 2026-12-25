// End-to-end pipeline test for a torture CSV compiled via tools/csv2deck.py.
#include <cassert>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "ByteStream.h"
#include "DeckReader.h"
#include "ReviewState.h"
#include "Session.h"

namespace {

std::vector<uint8_t> readAll(const char* path) {
  std::ifstream in(path, std::ios::binary);
  assert(in && "failed to open torture deck");
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

int main(int argc, char** argv) {
  assert(argc > 1 && "usage: test_torture_deck <path.deck>");
  const auto bytes = readAll(argv[1]);
  inkcards::MemoryReader mr(bytes);
  inkcards::DeckReader dr(mr);
  assert(dr.open());
  assert(dr.header().name == "Torture");
  assert(dr.cardCount() == 5u);

  inkcards::DeckCard c;
  // Row 0: UTF-8 accents, CJK, Greek, currency.
  assert(dr.readCard(0, c));
  assert(c.front.find("caf") != std::string::npos);
  assert(c.back.find("100") != std::string::npos);
  // Row 1: embedded commas and escaped quotes.
  assert(dr.readCard(1, c));
  assert(c.front == "Hello, \"world\"");
  assert(c.back == "Answer, with comma");
  // Rows 2 & 3: duplicate prompts with distinct cardIds.
  assert(dr.readCard(2, c));
  const uint32_t id2 = c.cardId;
  assert(c.front == "Duplicate prompt?");
  assert(dr.readCard(3, c));
  assert(c.cardId != id2);
  assert(c.front == "Duplicate prompt?");
  // Row 4: near-max-length string payload.
  assert(dr.readCard(4, c));
  assert(c.front.size() >= 1500u && c.back.size() >= 1500u);

  // Full review cycle + Undo + CRC32 save/reload.
  inkcards::ReviewStore st;
  inkcards::SessionConfig cfg;
  cfg.newCardsPerDay = 10;
  inkcards::Session sess(dr, st, cfg);
  assert(sess.build(500));
  assert(sess.stats().newCards == 5u);

  const auto snap = sess.snapshot();
  sess.grade(inkcards::GRADE_AGAIN, 500);
  assert(sess.queueSize() == 6u);
  sess.restore(snap);
  assert(sess.queueSize() == 5u && st.recordCount() == 0u);

  sess.grade(inkcards::GRADE_HARD, 500);
  sess.grade(inkcards::GRADE_GOOD, 500);
  sess.grade(inkcards::GRADE_EASY, 500);
  st.setFlagged(id2, true);

  inkcards::MemoryWriter mw;
  assert(st.save(mw));
  inkcards::MemoryReader rm(mw.bytes());
  inkcards::ReviewStore reloaded;
  assert(reloaded.load(rm));
  assert(reloaded.recordCount() == 3u);
  assert(reloaded.isFlagged(id2));

  std::cout << "TORTURE CSV->DECK->SESSION PIPELINE TEST PASSED\n";
  return 0;
}
