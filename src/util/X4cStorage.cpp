#include "X4cStorage.h"

#include <HalClock.h>
#include <HalPowerManager.h>
#include <ReadingUxUtil.h>
#include <TimeUtil.h>

#include <ctime>

namespace x4c {

namespace {
constexpr uint8_t kMinWriteBatteryPct = 10u;
uint8_t g_cachedThemeId = 1u;  // Updated on load/save SystemPrefs; default Night Ink (1u).

bool ensureStateDirs() {
  Storage.mkdir("/inkcards");
  return Storage.mkdir("/inkcards/state");
}

template <typename T>
bool loadWithBak(const char* tag, const char* primaryPath, const char* bakPath, T& out, bool* outUsedBackup) {
  out = T{};
  bool usedBackup = false;
  HalByteReader pr;
  HalByteReader bk;
  const bool hasPr = Storage.exists(primaryPath) && Storage.openFileForRead(tag, primaryPath, pr.file) && pr.file;
  const bool hasBk = Storage.exists(bakPath) && Storage.openFileForRead(tag, bakPath, bk.file) && bk.file;
  bool ok = false;
  if (hasPr || hasBk) {
    if (hasPr) {
      ok = T::loadWithBackup(pr, hasBk ? &bk : nullptr, out, usedBackup);
    } else {
      ok = out.load(bk);
      usedBackup = ok;
    }
  }
  safeClose(pr.file);
  safeClose(bk.file);
  if (outUsedBackup != nullptr) *outUsedBackup = usedBackup;
  return ok;
}

template <typename T>
bool saveWithBak(const char* tag, const char* primaryPath, const char* bakPath, const T& obj) {
  if (!batteryAllowsWrite()) return false;
  (void)ensureStateDirs();
  inkcards::MemoryWriter mw;
  if (!obj.save(mw)) return false;
  return writeAtomicVerified(tag, primaryPath, bakPath, mw.bytes().data(), mw.bytes().size(), &T::verifyCrc, false);
}

}  // namespace

bool batteryAllowsWrite() { return powerManager.getBatteryPercentage() >= kMinWriteBatteryPct; }

bool readFileAll(const char* tag, const char* path, std::vector<uint8_t>& out, size_t maxBytes) {
  out.clear();
  if (!path || !Storage.exists(path)) return false;
  HalFile f;
  if (!Storage.openFileForRead(tag, path, f) || !f) {
    safeClose(f);
    return false;
  }
  const uint32_t sz = f.size();
  if (sz == 0u || sz > maxBytes) {
    safeClose(f);
    return false;
  }
  out.resize(sz);
  const int got = f.read(out.data(), sz);
  safeClose(f);
  if (got != static_cast<int>(sz)) {
    out.clear();
    return false;
  }
  return true;
}

bool writeAtomicVerified(const char* tag, const char* path, const char* bakPath, const uint8_t* data, size_t len,
                         bool (*verifyFn)(inkcards::ByteReader&), bool checkBattery) {
  if (!path || (len > 0u && !data)) return false;
  if (checkBattery && !batteryAllowsWrite()) return false;
  const std::string tempPath = std::string(path) + ".tmp";
  HalFile wf;
  if (!Storage.openFileForWrite(tag, tempPath, wf) || !wf) {
    safeClose(wf);
    return false;
  }
  const size_t wrote = (len == 0u) ? 0u : wf.write(data, len);
  safeClose(wf);
  if (wrote != len) {
    Storage.remove(tempPath.c_str());
    return false;
  }
  HalByteReader vf;
  const bool opened = Storage.openFileForRead(tag, tempPath, vf.file) && vf.file;
  const bool sizeOk = opened && (vf.size() == len);
  const bool crcOk = sizeOk && (verifyFn == nullptr || verifyFn(vf));
  safeClose(vf.file);
  if (!crcOk) {
    Storage.remove(tempPath.c_str());
    return false;
  }
  bool rotatedBak = false;
  if (bakPath && bakPath[0] != '\0' && Storage.exists(path)) {
    bool primaryValid = true;
    if (verifyFn != nullptr) {
      HalByteReader pf;
      const bool pOpen = Storage.openFileForRead(tag, path, pf.file) && pf.file;
      primaryValid = pOpen && verifyFn(pf);
      safeClose(pf.file);
    }
    if (primaryValid) {
      rotatedBak = Storage.replaceFile(path, bakPath);
      if (!rotatedBak) {
        Storage.remove(tempPath.c_str());
        return false;
      }
    }
  }
  if (!Storage.replaceFile(tempPath.c_str(), path)) {
    if (rotatedBak && bakPath && bakPath[0] != '\0') {
      (void)Storage.replaceFile(bakPath, path);
    }
    Storage.remove(tempPath.c_str());
    return false;
  }
  return true;
}

bool loadSystemPrefs(inkcards::SystemPrefs& out, bool* outUsedBackup) {
  const bool ok = loadWithBak("PREF", kSystemPrefsPath, kSystemPrefsBak, out, outUsedBackup);
  if (ok) g_cachedThemeId = out.themeId == 0u ? 0u : 1u;
  return ok;
}

bool saveSystemPrefs(const inkcards::SystemPrefs& prefs) {
  g_cachedThemeId = (prefs.themeId == 0u) ? 0u : 1u;
  return saveWithBak("PREF", kSystemPrefsPath, kSystemPrefsBak, prefs);
}

bool setActiveThemeId(uint8_t themeId) {
  const uint8_t norm = (themeId == 0u) ? 0u : 1u;
  inkcards::SystemPrefs prefs;
  (void)loadSystemPrefs(prefs);
  prefs.themeId = norm;
  g_cachedThemeId = norm;
  return saveSystemPrefs(prefs);
}

uint8_t loadActiveThemeId() {
  inkcards::SystemPrefs prefs;
  if (loadSystemPrefs(prefs)) return prefs.themeId;
  return g_cachedThemeId;
}

uint8_t cachedThemeId() { return g_cachedThemeId; }

bool loadReadingStats(inkcards::ReadingStats& out, bool* outUsedBackup) {
  return loadWithBak("RDST", kReadingStatsPath, kReadingStatsBak, out, outUsedBackup);
}

bool saveReadingStats(const inkcards::ReadingStats& stats) {
  return saveWithBak("RDST", kReadingStatsPath, kReadingStatsBak, stats);
}

bool loadBookLedger(inkcards::BookLedger& out, bool* outUsedBackup) {
  return loadWithBak("BKLD", kBookLedgerPath, kBookLedgerBak, out, outUsedBackup);
}

bool saveBookLedger(const inkcards::BookLedger& ledger) {
  return saveWithBak("BKLD", kBookLedgerPath, kBookLedgerBak, ledger);
}

bool loadStudyLog(inkcards::StudyLog& out, bool* outUsedBackup) {
  return loadWithBak("STLG", kStudyLogPath, kStudyLogBak, out, outUsedBackup);
}

bool saveStudyLog(const inkcards::StudyLog& log) {
  return saveWithBak("STLG", kStudyLogPath, kStudyLogBak, log);
}

bool loadUpNextQueue(std::vector<std::string>& outPaths) {
  outPaths.clear();
  std::vector<uint8_t> raw;
  if (!readFileAll("NEXT", kUpNextPath, raw, 8192u) &&
      !readFileAll("NEXT", kUpNextBak, raw, 8192u)) {
    return false;
  }
  const std::string txt(reinterpret_cast<const char*>(raw.data()), raw.size());
  inkcards::parseUpNextText(txt, outPaths);
  return true;
}

bool saveUpNextQueue(const std::vector<std::string>& paths) {
  if (!batteryAllowsWrite()) return false;
  (void)ensureStateDirs();
  const std::string txt = inkcards::serializeUpNextText(paths);
  return writeAtomicVerified("NEXT", kUpNextPath, kUpNextBak,
                             reinterpret_cast<const uint8_t*>(txt.data()), txt.size(), nullptr, false);
}

bool toggleUpNextPath(const std::string& path, bool& outNowQueued) {
  std::vector<std::string> paths;
  (void)loadUpNextQueue(paths);
  outNowQueued = inkcards::toggleUpNextEntry(paths, path);
  return saveUpNextQueue(paths);
}

bool removeUpNextPath(const std::string& path) {
  std::vector<std::string> paths;
  if (!loadUpNextQueue(paths)) return false;
  if (!inkcards::removeUpNextEntry(paths, path)) return false;
  return saveUpNextQueue(paths);
}

bool isPathInUpNext(const std::string& path) {
  if (path.empty()) return false;
  std::vector<std::string> paths;
  if (!loadUpNextQueue(paths)) return false;
  const std::string clean = inkcards::trimReadingUxText(path);
  for (const auto& p : paths) {
    if (p == clean) return true;
  }
  return false;
}

uint32_t rtcTodayEpochDay() {
  struct tm local = {};
  if (!halClock.localTime(local) || local.tm_year < 120) return 0u;
  return inkcards::epochDayFromCivil(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
}

}  // namespace x4c
