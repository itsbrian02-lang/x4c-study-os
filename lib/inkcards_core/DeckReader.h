// Streaming reader for .deck files. Holds at most one card in RAM and seeks
// directly to any card by index via the on-disk offset table. Matches
// tools/csv2deck.py (INKD v1).
#pragma once

#include <cstdint>
#include <string>

#include "ByteStream.h"
#include "InkCardsFormat.h"

namespace inkcards {

constexpr uint32_t kMaxDeckFieldBytes = 16384u;

struct DeckCard {
  uint32_t cardId = 0;
  std::string front;
  std::string back;
  std::string pinyin;
  std::string example;
  std::string notes;
  std::string hint;
  std::string tags;
  uint16_t present = 0;

  bool has(FieldType t) const { return (present & fieldMaskBit(t)) != 0u; }
  void clear() {
    cardId = 0u;
    front.clear();
    back.clear();
    pinyin.clear();
    example.clear();
    notes.clear();
    hint.clear();
    tags.clear();
    present = 0u;
  }
};

struct DeckHeader {
  uint8_t version = 0;
  uint8_t flags = 0;
  uint16_t fieldMask = 0;
  uint32_t cardCount = 0;
  uint32_t offsetTablePos = 0;
  uint32_t cardDataPos = 0;
  std::string name;
  std::string description;
  std::string fontHint;

  bool hasPinyin() const { return (flags & DECK_FLAG_HAS_PINYIN) != 0u; }
};

class DeckReader {
 public:
  explicit DeckReader(ByteReader& reader) : reader_(reader) {}

  bool open();

  bool isOpen() const { return open_; }
  const DeckHeader& header() const { return header_; }
  uint32_t cardCount() const { return header_.cardCount; }

  bool cardOffset(uint32_t index, uint32_t& offsetOut);
  bool readCard(uint32_t index, DeckCard& out);
  bool readCardId(uint32_t index, uint32_t& cardIdOut);

 private:
  ByteReader& reader_;
  DeckHeader header_;
  bool open_ = false;

  bool readCardAt(uint32_t offset, DeckCard& out);
};

}  // namespace inkcards
