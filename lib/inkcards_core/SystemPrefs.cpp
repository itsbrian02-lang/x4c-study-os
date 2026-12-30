#include "SystemPrefs.h"

#include <cstring>

#include "InkCardsSerialization.h"

namespace inkcards {

void SystemPrefs::sanitize() {
  themeId = (themeId == 0u) ? 0u : 1u;
  if (refreshCadenceIdx > 3u) refreshCadenceIdx = 3u;
  deckShuffle = (deckShuffle != 0u) ? 1u : 0u;
  sleepPolarityMode = (sleepPolarityMode == kSleepModePin) ? kSleepModePin : kSleepModeCycle;
  if (pinnedSleepSlot >= kSleepArtSlotCount && pinnedSleepSlot != kSleepSlotUnpinned) {
    pinnedSleepSlot = kSleepSlotUnpinned;
  }
  sleepArtMask = static_cast<uint16_t>(sleepArtMask & kSleepArtFullMask);
  if (sleepArtMask == 0u) sleepArtMask = kSleepArtFullMask;
}

void SystemPrefs::serialize(std::vector<uint8_t>& out) const {
  SystemPrefs clean = *this;
  clean.sanitize();
  out.assign(kTotalSize, 0u);
  std::memcpy(out.data(), kSystemPrefsMagic, 4u);
  out[4] = kSystemPrefsVersion;
  out[5] = clean.themeId;
  out[6] = clean.refreshCadenceIdx;
  out[7] = clean.deckShuffle;
  out[8] = clean.sleepPolarityMode;
  out[9] = clean.pinnedSleepSlot;
  writeU16Le(&out[10], clean.sleepArtMask);
  writeU32Le(&out[kPayloadSize], crc32Bytes(out.data(), kPayloadSize));
}

bool SystemPrefs::deserialize(const uint8_t* data, size_t len) {
  if (data == nullptr || len != kTotalSize) return false;
  if (std::memcmp(data, kSystemPrefsMagic, 4u) != 0) return false;
  if (data[4] != kSystemPrefsVersion) return false;
  if (crc32Bytes(data, kPayloadSize) != readU32Le(&data[kPayloadSize])) return false;
  themeId = data[5];
  refreshCadenceIdx = data[6];
  deckShuffle = data[7];
  sleepPolarityMode = data[8];
  pinnedSleepSlot = data[9];
  sleepArtMask = readU16Le(&data[10]);
  sanitize();
  return true;
}

bool SystemPrefs::save(ByteWriter& w) const {
  std::vector<uint8_t> buf;
  serialize(buf);
  return w.write(buf.data(), buf.size()) == buf.size();
}

bool SystemPrefs::verifyCrc(ByteReader& r) {
  if (r.size() != kTotalSize) return false;
  if (!r.seek(0u)) return false;
  uint8_t buf[kTotalSize] = {};
  if (r.read(buf, kTotalSize) != kTotalSize) return false;
  if (std::memcmp(buf, kSystemPrefsMagic, 4u) != 0) return false;
  if (buf[4] != kSystemPrefsVersion) return false;
  return crc32Bytes(buf, kPayloadSize) == readU32Le(&buf[kPayloadSize]);
}

bool SystemPrefs::load(ByteReader& r) {
  *this = SystemPrefs{};
  if (r.size() != kTotalSize) return false;
  if (!r.seek(0u)) return false;
  uint8_t buf[kTotalSize] = {};
  if (r.read(buf, kTotalSize) != kTotalSize) return false;
  SystemPrefs tmp;
  if (!tmp.deserialize(buf, kTotalSize)) return false;
  *this = tmp;
  return true;
}

bool SystemPrefs::loadWithBackup(ByteReader& primary, ByteReader* backup, SystemPrefs& out, bool& usedBackup) {
  usedBackup = false;
  if (out.load(primary)) return true;
  if (backup != nullptr && out.load(*backup)) {
    usedBackup = true;
    return true;
  }
  out = SystemPrefs{};
  return false;
}

}  // namespace inkcards
