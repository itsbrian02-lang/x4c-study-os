#include "DeckReader.h"

#include <utility>

#include "InkCardsSerialization.h"

namespace inkcards {

bool DeckReader::open() {
  open_ = false;
  header_ = DeckHeader{};
  if (!reader_.seek(0u)) return false;

  uint8_t magic[4];
  if (reader_.read(magic, 4u) != 4u) return false;
  for (int i = 0; i < 4; ++i) {
    if (magic[i] != kDeckMagic[i]) return false;
  }

  DeckHeader parsed{};
  if (!readU8(reader_, parsed.version)) return false;
  if (parsed.version != kDeckVersion) return false;
  if (!readU8(reader_, parsed.flags)) return false;
  if (!readU16(reader_, parsed.fieldMask)) return false;
  if (!readU32(reader_, parsed.cardCount)) return false;
  if (!readU32(reader_, parsed.offsetTablePos)) return false;
  if (!readU32(reader_, parsed.cardDataPos)) return false;
  if (!readString(reader_, parsed.name, kMaxDeckFieldBytes)) return false;
  if (!readString(reader_, parsed.description, kMaxDeckFieldBytes)) return false;
  if (!readString(reader_, parsed.fontHint, kMaxDeckFieldBytes)) return false;

  const uint32_t sz = reader_.size();
  const uint32_t headerEnd = reader_.position();
  if (parsed.offsetTablePos < headerEnd || parsed.offsetTablePos > sz) return false;
  const uint32_t remaining = sz - parsed.offsetTablePos;
  if (parsed.cardCount > remaining / 4u) return false;
  const uint32_t tableBytes = parsed.cardCount * 4u;
  if (parsed.cardDataPos > sz || parsed.cardDataPos < parsed.offsetTablePos + tableBytes) return false;

  header_ = std::move(parsed);
  open_ = true;
  return true;
}

bool DeckReader::cardOffset(uint32_t index, uint32_t& offsetOut) {
  if (!open_ || index >= header_.cardCount) return false;
  if (!reader_.seek(header_.offsetTablePos + index * 4u)) return false;
  if (!readU32(reader_, offsetOut)) return false;
  const uint32_t sz = reader_.size();
  if (offsetOut >= sz || offsetOut < header_.cardDataPos) return false;
  return true;
}

bool DeckReader::readCard(uint32_t index, DeckCard& out) {
  uint32_t offset = 0u;
  if (!cardOffset(index, offset)) return false;
  return readCardAt(offset, out);
}

bool DeckReader::readCardId(uint32_t index, uint32_t& cardIdOut) {
  uint32_t offset = 0u;
  if (!cardOffset(index, offset)) return false;
  if (!reader_.seek(offset)) return false;
  return readU32(reader_, cardIdOut);
}

bool DeckReader::readCardAt(uint32_t offset, DeckCard& out) {
  if (!reader_.seek(offset)) return false;
  DeckCard tmp;
  if (!readU32(reader_, tmp.cardId)) return false;

  uint8_t fieldCount = 0u;
  if (!readU8(reader_, fieldCount)) return false;

  for (uint8_t i = 0u; i < fieldCount; ++i) {
    uint8_t type = 0u;
    if (!readU8(reader_, type)) return false;

    std::string* slot = nullptr;
    switch (type) {
      case FIELD_FRONT: slot = &tmp.front; break;
      case FIELD_BACK: slot = &tmp.back; break;
      case FIELD_PINYIN: slot = &tmp.pinyin; break;
      case FIELD_EXAMPLE: slot = &tmp.example; break;
      case FIELD_NOTES: slot = &tmp.notes; break;
      case FIELD_HINT: slot = &tmp.hint; break;
      case FIELD_TAGS: slot = &tmp.tags; break;
      default: break;
    }

    if (slot) {
      if (!readString(reader_, *slot, kMaxDeckFieldBytes)) return false;
      tmp.present = static_cast<uint16_t>(tmp.present | fieldMaskBit(static_cast<FieldType>(type)));
    } else {
      if (!skipString(reader_)) return false;
    }
  }
  out.cardId = tmp.cardId;
  out.front = std::move(tmp.front);
  out.back = std::move(tmp.back);
  out.pinyin = std::move(tmp.pinyin);
  out.example = std::move(tmp.example);
  out.notes = std::move(tmp.notes);
  out.hint = std::move(tmp.hint);
  out.tags = std::move(tmp.tags);
  out.present = tmp.present;
  return true;
}

}  // namespace inkcards
