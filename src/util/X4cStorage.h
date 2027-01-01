// Shared X4C storage, HalFile stream adapters, atomic CRC32 persistence, and RTC helpers.
// Consolidates duplicated safeClose(), ByteReader/ByteWriter, atomic .tmp/.bak saves,
// low-battery write guards (<10%), and civil-to-epoch-day calls across all activities.
#pragma once

#include <BookLedger.h>
#include <ByteStream.h>
#include <HalStorage.h>
#include <ReadingStats.h>
#include <StudyLog.h>
#include <SystemPrefs.h>
#include <YearCache.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace x4c {

constexpr char kSystemPrefsPath[] = "/inkcards/state/system_prefs.rev";
constexpr char kSystemPrefsBak[] = "/inkcards/state/system_prefs.rev.bak";
constexpr char kReadingStatsPath[] = "/inkcards/state/reading_stats.rev";
constexpr char kReadingStatsBak[] = "/inkcards/state/reading_stats.rev.bak";
constexpr char kBookLedgerPath[] = "/inkcards/state/books_stats.rev";
constexpr char kBookLedgerBak[] = "/inkcards/state/books_stats.rev.bak";
constexpr char kStudyLogPath[] = "/inkcards/state/study_log.rev";
constexpr char kStudyLogBak[] = "/inkcards/state/study_log.rev.bak";
constexpr char kNewsSeenPath[] = "/inkcards/state/news_seen.txt";
constexpr char kNewsSeenBak[] = "/inkcards/state/news_seen.txt.bak";
constexpr char kUpNextPath[] = "/inkcards/state/up_next.txt";
constexpr char kUpNextBak[] = "/inkcards/state/up_next.txt.bak";
constexpr char kDemoModeFlagPath[] = "/inkcards/state/demo_mode.flag";

// Reset HalFile without calling HalFile::close() (avoids impl==nullptr assert & double-close).
inline void safeClose(HalFile& f) {
  if (f) f = HalFile{};
}

class HalByteReader final : public inkcards::ByteReader {
 public:
  HalFile file;
  bool seek(uint32_t pos) override { return file && pos <= size() && file.seek(pos); }
  uint32_t position() const override { return file ? file.position() : 0u; }
  uint32_t size() const override { return file ? const_cast<HalFile&>(file).size() : 0u; }
  size_t read(void* dst, size_t n) override {
    if (!file || !dst || n == 0u) return 0u;
    const int got = file.read(dst, n);
    return got > 0 ? static_cast<size_t>(got) : 0u;
  }
};

class HalByteWriter final : public inkcards::ByteWriter {
 public:
  HalFile file;
  bool ok = true;
  size_t write(const void* src, size_t n) override {
    if (!file) {
      ok = false;
      return 0u;
    }
    const size_t done = (n == 0u) ? 0u : file.write(src, n);
    ok = ok && (done == n);
    return done;
  }
};

bool batteryAllowsWrite();
bool isDemoMode();
bool setDemoMode(bool enabled);
void refreshDemoModeFromSd();

bool readFileAll(const char* tag, const char* path, std::vector<uint8_t>& out, size_t maxBytes);
bool writeAtomicVerified(const char* tag, const char* path, const char* bakPath, const uint8_t* data, size_t len,
                         bool (*verifyFn)(inkcards::ByteReader&) = nullptr, bool checkBattery = true);

bool loadSystemPrefs(inkcards::SystemPrefs& out, bool* outUsedBackup = nullptr);
bool saveSystemPrefs(const inkcards::SystemPrefs& prefs);
bool setActiveThemeId(uint8_t themeId);
uint8_t loadActiveThemeId();
uint8_t cachedThemeId();

bool loadReadingStats(inkcards::ReadingStats& out, bool* outUsedBackup = nullptr);
bool saveReadingStats(const inkcards::ReadingStats& stats);

bool loadBookLedger(inkcards::BookLedger& out, bool* outUsedBackup = nullptr);
bool saveBookLedger(const inkcards::BookLedger& ledger);

bool loadStudyLog(inkcards::StudyLog& out, bool* outUsedBackup = nullptr);
bool saveStudyLog(const inkcards::StudyLog& log);

std::string yearCachePath(uint16_t year);
std::string yearCacheBakPath(uint16_t year);
bool loadYearCache(uint16_t year, inkcards::YearCache& out, bool* outUsedBackup = nullptr);
bool saveYearCache(const inkcards::YearCache& yc);
bool listCachedYears(std::vector<uint16_t>& outYears);

bool loadUpNextQueue(std::vector<std::string>& outPaths);
bool saveUpNextQueue(const std::vector<std::string>& paths);
bool toggleUpNextPath(const std::string& path, bool& outNowQueued);
bool removeUpNextPath(const std::string& path);
bool isPathInUpNext(const std::string& path);

uint32_t rtcTodayEpochDay();

}  // namespace x4c
