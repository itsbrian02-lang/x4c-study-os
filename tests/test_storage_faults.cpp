// In-memory mock filesystem / IStorage fault-injection harness verifying the
// exact write-ahead commit protocol (.rev.tmp -> verify CRC32 -> rotate .rev ->
// .rev.bak -> promote .tmp -> .rev) under hostile embedded failure modes.
#include <cstdlib>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "BookLedger.h"
#include "ByteStream.h"
#include "ReadingStats.h"
#include "ReviewState.h"
#include "StudyLog.h"
#include "SystemPrefs.h"

#define TEST_CHECK(expr)                                                               \
  do {                                                                                 \
    if (!(expr)) {                                                                     \
      std::cerr << "CHECK FAILED at line " << __LINE__ << ": " #expr << std::endl;     \
      std::abort();                                                                    \
    }                                                                                  \
  } while (0)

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

void checkMatches(const inkcards::ReviewStore& a, const inkcards::ReviewStore& b) {
  TEST_CHECK(a.lastReviewDay == b.lastReviewDay);
  TEST_CHECK(a.streakDays == b.streakDays);
  TEST_CHECK(a.recordCount() == b.recordCount());
  TEST_CHECK(a.flaggedCount() == b.flaggedCount());
}

}  // namespace

int main() {
  const std::string kRevPath = "/inkcards/state/deadbeef.rev";
  const auto baseline = makeStore(100, 3, 1, false);
  const auto updated = makeStore(101, 4, 2, true);

  inkcards::MemoryWriter sample;
  TEST_CHECK(updated.save(sample));
  const size_t fullSize = sample.bytes().size();

  const size_t cutOffsets[4] = {0u, 1u, fullSize / 2u, fullSize - 1u};
  for (size_t cut : cutOffsets) {
    MockFs fs;
    TEST_CHECK(atomicCommitRev(fs, kRevPath, baseline));
    fs.faults.enospc = true;
    fs.faults.failWriteAt = cut;
    TEST_CHECK(!atomicCommitRev(fs, kRevPath, updated));
    TEST_CHECK(!fs.exists(kRevPath + ".tmp"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    TEST_CHECK(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    TEST_CHECK(!usedBackup);
    checkMatches(baseline, recovered);
  }

  {
    MockFs fs;
    TEST_CHECK(atomicCommitRev(fs, kRevPath, baseline));
    fs.faults.flipTmpBitOnVerify = true;
    TEST_CHECK(!atomicCommitRev(fs, kRevPath, updated));
    TEST_CHECK(!fs.exists(kRevPath + ".tmp"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    TEST_CHECK(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    TEST_CHECK(!usedBackup);
    checkMatches(baseline, recovered);
  }

  {
    MockFs fs;
    TEST_CHECK(atomicCommitRev(fs, kRevPath, baseline));
    fs.faults.failRotateToBak = true;
    TEST_CHECK(!atomicCommitRev(fs, kRevPath, updated));
    TEST_CHECK(!fs.exists(kRevPath + ".tmp"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    TEST_CHECK(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    TEST_CHECK(!usedBackup);
    checkMatches(baseline, recovered);
  }

  {
    MockFs fs;
    TEST_CHECK(atomicCommitRev(fs, kRevPath, baseline));
    fs.faults.failPromoteTmp = true;
    TEST_CHECK(!atomicCommitRev(fs, kRevPath, updated));
    TEST_CHECK(!fs.exists(kRevPath + ".tmp"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    TEST_CHECK(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    TEST_CHECK(usedBackup);
    checkMatches(baseline, recovered);
  }

  {
    MockFs fs;
    TEST_CHECK(atomicCommitRev(fs, kRevPath, baseline));
    TEST_CHECK(fs.replaceFile(kRevPath, kRevPath + ".bak", false, false));
    TEST_CHECK(!fs.exists(kRevPath) && fs.exists(kRevPath + ".bak"));

    inkcards::ReviewStore recovered;
    bool usedBackup = false;
    TEST_CHECK(loadAnyValid(fs, kRevPath, recovered, usedBackup));
    TEST_CHECK(usedBackup);
    checkMatches(baseline, recovered);
  }

  {
    const std::string kLedgerPath = "/inkcards/state/books_stats.rev";
    auto commitLedger = [](MockFs& mfs, const std::string& path, const inkcards::BookLedger& bl) {
      inkcards::MemoryWriter w;
      if (!bl.save(w)) return false;
      const std::string tmp = path + ".tmp";
      const std::string bak = path + ".bak";
      if (!mfs.writeFile(tmp, w.bytes())) {
        mfs.remove(tmp);
        return false;
      }
      inkcards::MemoryReader vr(mfs.files[tmp]);
      if (!inkcards::BookLedger::verifyCrc(vr)) {
        mfs.remove(tmp);
        return false;
      }
      if (mfs.exists(path) && !mfs.replaceFile(path, bak, true, false)) {
        mfs.remove(tmp);
        return false;
      }
      if (!mfs.replaceFile(tmp, path, false, true)) {
        mfs.remove(tmp);
        return false;
      }
      return true;
    };
    auto loadLedger = [](MockFs& mfs, const std::string& path, inkcards::BookLedger& out, bool& usedBackup) {
      usedBackup = false;
      const std::string bak = path + ".bak";
      static const std::vector<uint8_t> kEmpty;
      auto primIt = mfs.files.find(path);
      auto bakIt = mfs.files.find(bak);
      if (primIt != mfs.files.end()) {
        inkcards::MemoryReader pr(primIt->second);
        inkcards::MemoryReader br(bakIt != mfs.files.end() ? bakIt->second : kEmpty);
        return inkcards::BookLedger::loadWithBackup(pr, bakIt != mfs.files.end() ? &br : nullptr, out, usedBackup);
      }
      if (bakIt != mfs.files.end()) {
        inkcards::MemoryReader br(bakIt->second);
        if (out.load(br)) {
          usedBackup = true;
          return true;
        }
      }
      return false;
    };

    MockFs fs;
    inkcards::BookLedger bl1;
    const uint32_t bh = inkcards::BookLedger::computeBookHash("/Books/Dune.epub", "Dune");
    (void)bl1.recordSession(bh, "Dune", 12u, 900u, 20813u, 25u, false);
    TEST_CHECK(commitLedger(fs, kLedgerPath, bl1));

    inkcards::BookLedger bl2 = bl1;
    (void)bl2.recordSession(bh, "Dune", 20u, 1500u, 20814u, 100u, true);
    fs.faults.failPromoteTmp = true;
    TEST_CHECK(!commitLedger(fs, kLedgerPath, bl2));
    TEST_CHECK(!fs.exists(kLedgerPath + ".tmp"));

    inkcards::BookLedger recovered;
    bool usedBk = false;
    TEST_CHECK(loadLedger(fs, kLedgerPath, recovered, usedBk));
    TEST_CHECK(usedBk && recovered.recordCount() == 1u);
    const auto* rec = recovered.find(bh);
    TEST_CHECK(rec != nullptr && rec->totalSeconds == 900u && !rec->isFinished());
  }

  // Corrupt primary + valid .bak + failed promote must NOT overwrite the valid .bak.
  {
    const std::string kLedgerPath = "/inkcards/state/books_stats.rev";
    auto commitSafeLedger = [](MockFs& mfs, const std::string& path, const inkcards::BookLedger& bl) {
      inkcards::MemoryWriter w;
      if (!bl.save(w)) return false;
      const std::string tmp = path + ".tmp";
      const std::string bak = path + ".bak";
      if (!mfs.writeFile(tmp, w.bytes())) {
        mfs.remove(tmp);
        return false;
      }
      inkcards::MemoryReader vr(mfs.files[tmp]);
      if (!inkcards::BookLedger::verifyCrc(vr)) {
        mfs.remove(tmp);
        return false;
      }
      if (mfs.exists(path)) {
        inkcards::MemoryReader pr(mfs.files[path]);
        if (inkcards::BookLedger::verifyCrc(pr)) {
          if (!mfs.replaceFile(path, bak, true, false)) {
            mfs.remove(tmp);
            return false;
          }
        }
      }
      if (!mfs.replaceFile(tmp, path, false, true)) {
        mfs.remove(tmp);
        return false;
      }
      return true;
    };

    MockFs fs;
    inkcards::BookLedger goodBak;
    const uint32_t bh = inkcards::BookLedger::computeBookHash("/Books/Foundation.epub", "Foundation");
    (void)goodBak.recordSession(bh, "Foundation", 18u, 1200u, 20815u, 40u, false);
    TEST_CHECK(commitSafeLedger(fs, kLedgerPath, goodBak));
    // Seed valid .bak, then corrupt primary.
    TEST_CHECK(fs.replaceFile(kLedgerPath, kLedgerPath + ".bak", false, false));
    fs.files[kLedgerPath] = {0xDE, 0xAD, 0xBE, 0xEF};

    inkcards::BookLedger nextState = goodBak;
    (void)nextState.recordSession(bh, "Foundation", 10u, 600u, 20816u, 55u, false);
    fs.faults.failPromoteTmp = true;
    TEST_CHECK(!commitSafeLedger(fs, kLedgerPath, nextState));
    TEST_CHECK(!fs.exists(kLedgerPath + ".tmp"));

    // Valid .bak MUST still decode cleanly with original 1200s!
    inkcards::MemoryReader br(fs.files[kLedgerPath + ".bak"]);
    inkcards::BookLedger recovered;
    TEST_CHECK(recovered.load(br));
    const auto* rec = recovered.find(bh);
    TEST_CHECK(rec != nullptr && rec->totalSeconds == 1200u && rec->lastReadDay == 20815u);
  }

  // Verify StudyLog (STLG v1) atomic .tmp/.bak rollback preserves valid backup.
  {
    const std::string kStudyLogPath = "/inkcards/state/study_log.rev";
    auto commitSafeStudyLog = [](MockFs& mfs, const std::string& path, const inkcards::StudyLog& log) -> bool {
      const std::string tmp = path + ".tmp";
      const std::string bak = path + ".bak";
      inkcards::MemoryWriter mw;
      if (!log.save(mw)) return false;
      if (!mfs.writeFile(tmp, mw.bytes())) {
        mfs.remove(tmp);
        return false;
      }
      if (!mfs.exists(tmp)) return false;
      inkcards::MemoryReader vf(mfs.files[tmp]);
      if (vf.size() != inkcards::StudyLog::expectedSerializedSize() || !inkcards::StudyLog::verifyCrc(vf)) {
        mfs.remove(tmp);
        return false;
      }
      if (mfs.exists(path)) {
        inkcards::MemoryReader pf(mfs.files[path]);
        if (inkcards::StudyLog::verifyCrc(pf)) {
          if (!mfs.replaceFile(path, bak, false, false)) {
            mfs.remove(tmp);
            return false;
          }
        }
      }
      if (!mfs.replaceFile(tmp, path, false, true)) {
        mfs.remove(tmp);
        return false;
      }
      return true;
    };

    MockFs fs;
    inkcards::StudyLog good;
    good.recordReview(20820u, inkcards::GRADE_GOOD, 25u);
    good.recordReview(20821u, inkcards::GRADE_EASY, 40u);
    TEST_CHECK(commitSafeStudyLog(fs, kStudyLogPath, good));
    TEST_CHECK(fs.replaceFile(kStudyLogPath, kStudyLogPath + ".bak", false, false));
    fs.files[kStudyLogPath] = {0xBA, 0xAD, 0xF0, 0x0D};

    inkcards::StudyLog next = good;
    next.recordReview(20822u, inkcards::GRADE_AGAIN, 15u);
    fs.faults.failPromoteTmp = true;
    TEST_CHECK(!commitSafeStudyLog(fs, kStudyLogPath, next));
    TEST_CHECK(!fs.exists(kStudyLogPath + ".tmp"));

    inkcards::MemoryReader br(fs.files[kStudyLogPath + ".bak"]);
    inkcards::StudyLog recovered;
    TEST_CHECK(recovered.load(br));
    TEST_CHECK(recovered.totalReviews == 2u && recovered.streakDays == 2u && recovered.totalStudySeconds == 65u);
  }

  // Verify ReadingStats (RDST v3) atomic .tmp/.bak rollback preserves valid backup.
  {
    const std::string kRdstPath = "/inkcards/state/reading_stats.rev";
    auto commitSafeRdst = [](MockFs& mfs, const std::string& path, const inkcards::ReadingStats& rs) -> bool {
      const std::string tmp = path + ".tmp";
      const std::string bak = path + ".bak";
      inkcards::MemoryWriter mw;
      if (!rs.save(mw)) return false;
      if (!mfs.writeFile(tmp, mw.bytes())) {
        mfs.remove(tmp);
        return false;
      }
      inkcards::MemoryReader vf(mfs.files[tmp]);
      if (vf.size() != inkcards::ReadingStats::expectedSerializedSize() || !inkcards::ReadingStats::verifyCrc(vf)) {
        mfs.remove(tmp);
        return false;
      }
      if (mfs.exists(path)) {
        inkcards::MemoryReader pf(mfs.files[path]);
        if (inkcards::ReadingStats::verifyCrc(pf)) {
          if (!mfs.replaceFile(path, bak, false, false)) {
            mfs.remove(tmp);
            return false;
          }
        }
      }
      if (!mfs.replaceFile(tmp, path, false, true)) {
        mfs.remove(tmp);
        return false;
      }
      return true;
    };

    MockFs fs;
    inkcards::ReadingStats good;
    good.recordSession(20820u, 24u, 65u, "Dune", 40u, false);
    TEST_CHECK(commitSafeRdst(fs, kRdstPath, good));
    TEST_CHECK(fs.replaceFile(kRdstPath, kRdstPath + ".bak", false, false));
    fs.files[kRdstPath] = {0xDE, 0xAD, 0x00, 0x01};

    inkcards::ReadingStats next = good;
    next.recordSession(20821u, 10u, 20u, "Dune", 48u, false);
    fs.faults.failPromoteTmp = true;
    TEST_CHECK(!commitSafeRdst(fs, kRdstPath, next));
    TEST_CHECK(!fs.exists(kRdstPath + ".tmp"));

    inkcards::MemoryReader br(fs.files[kRdstPath + ".bak"]);
    inkcards::ReadingStats recovered;
    TEST_CHECK(recovered.load(br));
    TEST_CHECK(recovered.totalPages == 24u && recovered.totalMinutes == 65u && recovered.streakDays == 1u);
  }

  // Verify SystemPrefs (X4PR v1) atomic .tmp/.bak rollback preserves valid backup.
  {
    const std::string kPrefsPath = "/inkcards/state/system_prefs.rev";
    auto commitSafePrefs = [](MockFs& mfs, const std::string& path, const inkcards::SystemPrefs& prefs) -> bool {
      const std::string tmp = path + ".tmp";
      const std::string bak = path + ".bak";
      inkcards::MemoryWriter mw;
      if (!prefs.save(mw)) return false;
      if (!mfs.writeFile(tmp, mw.bytes())) {
        mfs.remove(tmp);
        return false;
      }
      inkcards::MemoryReader vf(mfs.files[tmp]);
      if (vf.size() != inkcards::SystemPrefs::expectedSerializedSize() || !inkcards::SystemPrefs::verifyCrc(vf)) {
        mfs.remove(tmp);
        return false;
      }
      if (mfs.exists(path)) {
        inkcards::MemoryReader pf(mfs.files[path]);
        if (inkcards::SystemPrefs::verifyCrc(pf)) {
          if (!mfs.replaceFile(path, bak, false, false)) {
            mfs.remove(tmp);
            return false;
          }
        }
      }
      if (!mfs.replaceFile(tmp, path, false, true)) {
        mfs.remove(tmp);
        return false;
      }
      return true;
    };

    MockFs fs;
    inkcards::SystemPrefs good;
    good.themeId = 0u;
    good.refreshCadenceIdx = 2u;
    good.sleepArtMask = 0x0555u;
    TEST_CHECK(commitSafePrefs(fs, kPrefsPath, good));
    TEST_CHECK(fs.replaceFile(kPrefsPath, kPrefsPath + ".bak", false, false));
    fs.files[kPrefsPath] = {0xFF, 0x00, 0xAA, 0x55};

    inkcards::SystemPrefs next = good;
    next.themeId = 1u;
    fs.faults.failPromoteTmp = true;
    TEST_CHECK(!commitSafePrefs(fs, kPrefsPath, next));
    TEST_CHECK(!fs.exists(kPrefsPath + ".tmp"));

    inkcards::MemoryReader br(fs.files[kPrefsPath + ".bak"]);
    inkcards::SystemPrefs recovered;
    TEST_CHECK(recovered.load(br));
    TEST_CHECK(recovered.themeId == 0u && recovered.refreshCadenceIdx == 2u && recovered.sleepArtMask == 0x0555u);
  }

  std::cout << "ALL STORAGE FAULT-INJECTION TESTS PASSED\n";
  return 0;
}
