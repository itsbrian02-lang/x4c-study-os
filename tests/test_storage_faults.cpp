// In-memory mock filesystem / IStorage fault-injection harness verifying the
// exact write-ahead commit protocol (.rev.tmp -> verify CRC32 -> rotate .rev ->
// .rev.bak -> promote .tmp -> .rev) under hostile embedded failure modes.
#include <cassert>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "ByteStream.h"
#include "ReviewState.h"

namespace {

struct FaultConfig {
  bool enospc = false;
  size_t failWriteAt = 0;         // max bytes allowed before simulated ENOSPC
  bool flipTmpBitOnVerify = false;
  bool failRotateToBak = false;
  bool failPromoteTmp = false;
};

class MockFs {
 public:
  std::map<std::string, std::vector<uint8_t>> files;
  FaultConfig faults;

  bool exists(const std::string& p) const { return files.find(p) != files.end(); }

  void remove(const std::string& p) { files.erase(p); }

  bool writeFile(const std::string& p, const std::vector<uint8_t>& data) {
    if (faults.enospc) {
      const size_t take = faults.failWriteAt < data.size() ? faults.failWriteAt : data.size();
      files[p].assign(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(take));
      return false;
    }
    files[p] = data;
    return true;
  }

  bool replaceFile(const std::string& src, const std::string& dst, bool isRotate, bool isPromote) {
    if (isRotate && faults.failRotateToBak) return false;
    if (isPromote && faults.failPromoteTmp) return false;
    auto it = files.find(src);
    if (it == files.end()) return false;
    files[dst] = it->second;
    files.erase(it);
    return true;
  }
};

// Mirrors InkCardsActivity::saveState() write-ahead protocol exactly.
bool atomicCommitRev(MockFs& fs, const std::string& path, const inkcards::ReviewStore& st) {
  const std::string tmp = path + ".tmp";
  const std::string bak = path + ".bak";

  inkcards::MemoryWriter mw;
  if (!st.save(mw)) return false;

  if (!fs.writeFile(tmp, mw.bytes())) {
    fs.remove(tmp);
    return false;
  }

  if (fs.faults.flipTmpBitOnVerify && !fs.files[tmp].empty()) {
    fs.files[tmp][fs.files[tmp].size() / 2u] ^= 0x01u;
  }

  // Read-back size + CRC32 verification before touching live .rev / .bak.
  const auto& tmpBytes = fs.files[tmp];
  inkcards::MemoryReader vr(tmpBytes);
  const bool verified = tmpBytes.size() == inkcards::ReviewStore::expectedSerializedSize(st.recordCount()) &&
                        inkcards::ReviewStore::verifyCrc(vr);
  if (!verified) {
    fs.remove(tmp);
    return false;
  }

  if (fs.exists(path)) {
    if (!fs.replaceFile(path, bak, true, false)) {
      fs.remove(tmp);
      return false;
    }
  }
  if (!fs.replaceFile(tmp, path, false, true)) {
    fs.remove(tmp);
    return false;
  }
  return true;
}

bool loadAnyValid(const MockFs& fs, const std::string& path, inkcards::ReviewStore& out, bool& usedBackup) {
  const std::string bak = path + ".bak";
  const bool hasPrimary = fs.exists(path);
  const bool hasBak = fs.exists(bak);
  usedBackup = false;
  if (hasPrimary && hasBak) {
    inkcards::MemoryReader p(fs.files.at(path));
    inkcards::MemoryReader b(fs.files.at(bak));
    return inkcards::ReviewStore::loadWithBackup(p, &b, out, usedBackup);
  }
  if (hasPrimary) {
    inkcards::MemoryReader p(fs.files.at(path));
    return out.load(p);
  }
  if (hasBak) {
    inkcards::MemoryReader b(fs.files.at(bak));
    if (out.load(b)) {
      usedBackup = true;
      return true;
    }
  }
  return false;
}

inkcards::ReviewStore makeStore(uint32_t day, uint32_t streak, uint32_t cardId, bool flagged) {
  inkcards::ReviewStore s;
  s.lastReviewDay = day;
  s.streakDays = streak;
  s.newIntroduced = 1;
  inkcards::CardSchedule cs;
  cs.dueDay = day + 2u;
  cs.intervalDays = 2;
  cs.reps = 1;
  s.upsert(cardId, cs);
  s.setFlagged(cardId, flagged);
  return s;
}

void assertMatches(const inkcards::ReviewStore& a, const inkcards::ReviewStore& b) {
  assert(a.lastReviewDay == b.lastReviewDay);
  assert(a.streakDays == b.streakDays);
  assert(a.recordCount() == b.recordCount());
  assert(a.flaggedCount() == b.flaggedCount());
}

}  // namespace

int main() {
  const std::string kRevPath = "/inkcards/state/deadbeef.rev";
  const auto baseline = makeStore(100, 3, 1, false);
  const auto updated = makeStore(101, 4, 2, true);

  inkcards::MemoryWriter sample;
  assert(updated.save(sample));
  const size_t fullSize = sample.bytes().size();

  // 1. Simulated ENOSPC / partial writes at 0, 1, mid, size - 1.
  const size_t cutOffsets[4] = {0u, 1u, fullSize / 2u, fullSize - 1u};
  for (size_t cut : cutOffsets) {
    MockFs fs;
    assert(atomicCommitRev(fs, kRevPath, baseline));
    fs.faults.enospc = true;
    fs.faults.failWriteAt = cut;
    assert(!atomicCommitRev(fs, kRevPath, updated));
    assert(!fs.exists(kRevPath + ".tmp"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    assert(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    assert(!usedBackup);
    assertMatches(baseline, recovered);
  }

  // 2. Silent bit-flip during .rev.tmp read-back CRC32 verification.
  {
    MockFs fs;
    assert(atomicCommitRev(fs, kRevPath, baseline));
    fs.faults.flipTmpBitOnVerify = true;
    assert(!atomicCommitRev(fs, kRevPath, updated));
    assert(!fs.exists(kRevPath + ".tmp"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    assert(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    assert(!usedBackup);
    assertMatches(baseline, recovered);
  }

  // 3a. Failed rename during .rev -> .rev.bak rotation.
  {
    MockFs fs;
    assert(atomicCommitRev(fs, kRevPath, baseline));
    fs.faults.failRotateToBak = true;
    assert(!atomicCommitRev(fs, kRevPath, updated));
    assert(!fs.exists(kRevPath + ".tmp"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    assert(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    assert(!usedBackup);
    assertMatches(baseline, recovered);
  }

  // 3b. Failed rename during .rev.tmp -> .rev promotion (baseline preserved in .bak).
  {
    MockFs fs;
    assert(atomicCommitRev(fs, kRevPath, baseline));
    fs.faults.failPromoteTmp = true;
    assert(!atomicCommitRev(fs, kRevPath, updated));
    assert(!fs.exists(kRevPath + ".tmp"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    assert(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    assert(usedBackup);
    assertMatches(baseline, recovered);
  }

  // 4. Power loss between rotation and promotion (only .rev.bak exists).
  {
    MockFs fs;
    assert(atomicCommitRev(fs, kRevPath, baseline));
    assert(fs.replaceFile(kRevPath, kRevPath + ".bak", false, false));
    assert(!fs.exists(kRevPath) && fs.exists(kRevPath + ".bak"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    assert(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    assert(usedBackup);
    assertMatches(baseline, recovered);
  }

  std::cout << "ALL STORAGE FAULT-INJECTION TESTS PASSED\n";
  return 0;
}
