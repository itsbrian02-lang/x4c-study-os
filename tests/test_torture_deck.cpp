// End-to-end pipeline test for a torture CSV compiled via tools/csv2deck.py.
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "ByteStream.h"
#include "DeckReader.h"
#include "ReviewState.h"
#include "Session.h"

#define TEST_CHECK(expr)                                                           \
  do {                                                                             \
    if (!(expr)) {                                                                 \
      std::cerr << "CHECK FAILED at line " << __LINE__ << ": " #expr << std::endl; \
      std::abort();                                                                \
    }                                                                              \
  } while (0)

namespace {

std::vector<uint8_t> readAll(const char* path) {
  std::ifstream in(path, std::ios::binary);
  TEST_CHECK(static_cast<bool>(in));
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

int main(int argc, char** argv) {
  TEST_CHECK(argc > 1);
  const auto bytes = readAll(argv[1]);
  inkcards::MemoryReader mr(bytes);
  inkcards::DeckReader dr(mr);
  TEST_CHECK(dr.open());
  TEST_CHECK(dr.header().name == "Torture");
  TEST_CHECK(dr.cardCount() == 5u);

  inkcards::DeckCard c;
  // Row 0: verify exact UTF-8 byte sequences for accented Latin, CJK, and Euro.
  TEST_CHECK(dr.readCard(0, c));
  TEST_CHECK(c.front.find("caf\xC3\xA9") != std::string::npos);
  TEST_CHECK(c.front.find("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E") != std::string::npos);
  TEST_CHECK(c.back == "\xE2\x82\xAC" "100");
  // Row 1: embedded commas and escaped quotes.
  TEST_CHECK(dr.readCard(1, c));
  TEST_CHECK(c.front == "Hello, \"world\"");
  TEST_CHECK(c.back == "Answer, with comma");
  // Rows 2 & 3: duplicate prompts with distinct cardIds.
  TEST_CHECK(dr.readCard(2, c));
  const uint32_t id2 = c.cardId;
  TEST_CHECK(c.front == "Duplicate prompt?");
  TEST_CHECK(dr.readCard(3, c));
  TEST_CHECK(c.cardId != id2);
  TEST_CHECK(c.front == "Duplicate prompt?");
  // Row 4: near-max-length string payload.
  TEST_CHECK(dr.readCard(4, c));
  TEST_CHECK(c.front.size() >= 1500u && c.back.size() >= 1500u);

  // Full review cycle + Undo + CRC32 save/reload.
  inkcards::ReviewStore st;
  inkcards::SessionConfig cfg;
  cfg.newCardsPerDay = 10;
  inkcards::Session sess(dr, st, cfg);
  TEST_CHECK(sess.build(500));
  TEST_CHECK(sess.stats().newCards == 5u);

  const auto snap = sess.snapshot();
  sess.grade(inkcards::GRADE_AGAIN, 500);
  TEST_CHECK(sess.queueSize() == 6u);
  sess.restore(snap);
  TEST_CHECK(sess.queueSize() == 5u && st.recordCount() == 0u);

  sess.grade(inkcards::GRADE_HARD, 500);
  sess.grade(inkcards::GRADE_GOOD, 500);
  sess.grade(inkcards::GRADE_EASY, 500);
  st.setFlagged(id2, true);

  inkcards::MemoryWriter mw;
  TEST_CHECK(st.save(mw));
  inkcards::MemoryReader rm(mw.bytes());
  inkcards::ReviewStore reloaded;
  TEST_CHECK(reloaded.load(rm));
  TEST_CHECK(reloaded.recordCount() == 3u);
  TEST_CHECK(reloaded.isFlagged(id2));

  std::cout << "TORTURE CSV->DECK->SESSION PIPELINE TEST PASSED\n";
  return 0;
}
