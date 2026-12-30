#include "DeckReader.h"

#include <utility>

#include "InkCardsSerialization.h"

namespace inkcards {

bool DeckReader::open() {
  open_ = false;
  header_ = DeckHeader{};
  if (!reader_.seek(0)) return false;

  uint8_t magic[4];
  if (reader_.read(magic, 4) != 4) return false;
  for (int i = 0; i < 4; ++i) {
    if (magic[i] != kDeckMagic[i]) return false;
  }

  // Parse into a temporary header so any validation failure leaves header_
  // completely cleared rather than retaining partial metadata.
  DeckHeader parsed{};
  if (!readU8(reader_, parsed.version)) return false;
  if (parsed.version != kDeckVersion) return false;
  if (!readU8(reader_, parsed.flags)) return false;
  if (!readU16(reader_, parsed.fieldMask)) return false;
  if (!readU32(reader_, parsed.cardCount)) return false;
  if (!readU32(reader_, parsed.offsetTablePos)) return false;
  if (!readU32(reader_, parsed.cardDataPos)) return false;
  if (!readString(reader_, parsed.name)) return false;
  if (!readString(reader_, parsed.description)) return false;
  if (!readString(reader_, parsed.fontHint)) return false;

  // Overflow-safe check that the offset table and card data region fit in file.
  const uint32_t sz = reader_.size();
  if (parsed.offsetTablePos < 20u || parsed.offsetTablePos > sz) return false;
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
  if (offsetOut >= sz || (header_.cardDataPos <= sz && offsetOut < header_.cardDataPos)) return false;
  return true;
}

bool DeckReader::readCard(uint32_t index, DeckCard& out) {
  uint32_t offset;
  if (!cardOffset(index, offset)) return false;
  return readCardAt(offset, out);
}

bool DeckReader::readCardId(uint32_t index, uint32_t& cardIdOut) {
  uint32_t offset;
  if (!cardOffset(index, offset)) return false;
  if (!reader_.seek(offset)) return false;
  return readU32(reader_, cardIdOut);
}

bool DeckReader::readCardAt(uint32_t offset, DeckCard& out) {
  out.clear();
  if (!reader_.seek(offset)) return false;
  if (!readU32(reader_, out.cardId)) return false;

  uint8_t fieldCount;
  if (!readU8(reader_, fieldCount)) return false;

  for (uint8_t i = 0; i < fieldCount; ++i) {
    uint8_t type;
    if (!readU8(reader_, type)) return false;

    // Route known fields to their slot; skip unknown ones so the format can
    // grow without breaking this reader.
    std::string* slot = nullptr;
    switch (type) {
      case FIELD_FRONT: slot = &out.front; break;
      case FIELD_BACK: slot = &out.back; break;
      case FIELD_PINYIN: slot = &out.pinyin; break;
      case FIELD_EXAMPLE: slot = &out.example; break;
      case FIELD_NOTES: slot = &out.notes; break;
      case FIELD_HINT: slot = &out.hint; break;
      case FIELD_TAGS: slot = &out.tags; break;
      default: break;
    }

    if (slot) {
      if (!readString(reader_, *slot)) return false;
      out.present = static_cast<uint16_t>(out.present | fieldMaskBit(static_cast<FieldType>(type)));
    } else {
      if (!skipString(reader_)) return false;
    }
  }
  return true;
}

}  // namespace inkcards
