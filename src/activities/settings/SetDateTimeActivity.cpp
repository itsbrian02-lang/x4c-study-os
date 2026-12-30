#include "SetDateTimeActivity.h"

#include <ByteStream.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <HighScoreStore.h>
#include <ReadingStats.h>
#include <TimeUtil.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "activities/X4cTheme.h"
#include "fontIds.h"

namespace {

constexpr char kReadingStatsPath[] = "/inkcards/state/reading_stats.rev";
constexpr char kReadingStatsBak[] = "/inkcards/state/reading_stats.rev.bak";
constexpr char kReadingStatsTmp[] = "/inkcards/state/reading_stats.rev.tmp";

bool s_bootContinuityChecked = false;

void dtSafeClose(HalFile& f) { f = HalFile{}; }

class DtByteReader final : public inkcards::ByteReader {
 public:
  mutable HalFile file;
  size_t read(void* dst, size_t n) override {
    if (!file) return 0u;
    const int got = file.read(dst, n);
    return got > 0 ? static_cast<size_t>(got) : 0u;
  }
  bool seek(uint32_t pos) override { return file && file.seek(pos); }
  uint32_t position() const override { return file ? static_cast<uint32_t>(file.position()) : 0u; }
  uint32_t size() const override { return file ? static_cast<uint32_t>(file.size()) : 0u; }
};

class DtByteWriter final : public inkcards::ByteWriter {
 public:
  HalFile file;
  bool ok = true;
  size_t write(const void* src, size_t n) override {
    if (!file) {
      ok = false;
      return 0u;
    }
    const size_t wrote = file.write(src, n);
    if (wrote != n) ok = false;
    return wrote;
  }
};

uint8_t loadUiThemeId() {
  const char* const kPaths[2] = {"/games/highscores.sav", "/games/highscores.sav.bak"};
  for (const char* path : kPaths) {
    HalFile rf;
    if (Storage.exists(path) && Storage.openFileForRead("CLK", path, rf) && rf) {
      const size_t sz = rf.size();
      if (sz == games::HighScoreData::kTotalSize) {
        std::vector<uint8_t> buf(sz);
        if (rf.read(buf.data(), sz) == static_cast<int>(sz)) {
          games::HighScoreData hs;
          if (hs.deserialize(buf.data(), buf.size())) {
            dtSafeClose(rf);
            return hs.themeId == 0u ? 0u : 1u;
          }
        }
      }
    }
    dtSafeClose(rf);
  }
  return 1u;
}

bool loadReadingStats(inkcards::ReadingStats& out) {
  DtByteReader pr;
  DtByteReader bk;
  const bool hasPr =
      Storage.exists(kReadingStatsPath) && Storage.openFileForRead("CLK", kReadingStatsPath, pr.file) && pr.file;
  const bool hasBk =
      Storage.exists(kReadingStatsBak) && Storage.openFileForRead("CLK", kReadingStatsBak, bk.file) && bk.file;
  bool ok = false;
  if (hasPr) {
    bool usedBk = false;
    ok = inkcards::ReadingStats::loadWithBackup(pr, hasBk ? &bk : nullptr, out, usedBk);
  } else if (hasBk) {
    ok = out.load(bk);
  }
  dtSafeClose(pr.file);
  dtSafeClose(bk.file);
  return ok;
}

void civilFromEpochDay(uint32_t epochDay, int& outYear, int& outMonth, int& outDay) {
  int64_t z = static_cast<int64_t>(epochDay) + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp + (mp < 10 ? 3 : -9);
  y += (m <= 2);
  outYear = y;
  outMonth = static_cast<int>(m);
  outDay = static_cast<int>(d);
}

uint32_t epochDayFromCivil(int year, int month, int day) {
  int64_t y = year;
  const unsigned m = static_cast<unsigned>(month);
  const unsigned d = static_cast<unsigned>(day);
  y -= (m <= 2u);
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153u * (m + (m > 2u ? -3u : 9u)) + 2u) / 5u + d - 1u;
  const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  const int64_t days = era * 146097 + static_cast<int64_t>(doe) - 719468;
  return days > 0 ? inkcards::dayNumber(static_cast<uint64_t>(days) * inkcards::kSecondsPerDay, 0) : 0u;
}

int daysInMonth(int year, int month) {
  static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 31;
  if (month == 2) {
    const bool leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    return leap ? 29 : 28;
  }
  return kDays[month - 1];
}

void persistLastKnownEpochDay(uint32_t epochDay) {
  if (epochDay < 10000u || powerManager.getBatteryPercentage() < 10u) return;
  Storage.mkdir("/inkcards");
  Storage.mkdir("/inkcards/state");
  inkcards::ReadingStats st;
  (void)loadReadingStats(st);
  if (epochDay <= st.lastKnownEpochDay) return;
  st.lastKnownEpochDay = epochDay;

  DtByteWriter wr;
  if (!Storage.openFileForWrite("CLK", kReadingStatsTmp, wr.file) || !wr.file) {
    dtSafeClose(wr.file);
    return;
  }
  const bool saved = st.save(wr) && wr.ok;
  dtSafeClose(wr.file);
  if (!saved) {
    Storage.remove(kReadingStatsTmp);
    return;
  }
  DtByteReader vf;
  const bool verified = Storage.openFileForRead("CLK", kReadingStatsTmp, vf.file) && vf.file &&
                        inkcards::ReadingStats::verifyCrc(vf);
  dtSafeClose(vf.file);
  if (!verified) {
    Storage.remove(kReadingStatsTmp);
    return;
  }
  bool rotatedBak = false;
  if (Storage.exists(kReadingStatsPath)) {
    rotatedBak = Storage.replaceFile(kReadingStatsPath, kReadingStatsBak);
  }
  if (!Storage.replaceFile(kReadingStatsTmp, kReadingStatsPath)) {
    if (rotatedBak) (void)Storage.replaceFile(kReadingStatsBak, kReadingStatsPath);
    Storage.remove(kReadingStatsTmp);
  }
}

}  // namespace

SetDateTimeActivity::SetDateTimeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool bootPrompt,
                                         HomeMenuItem bootHomeItem, bool bootCleanRefresh,
                                         bool bootForceDefaultHome)
    : Activity("SetDateTime", renderer, mappedInput),
      bootPrompt_(bootPrompt),
      bootHomeItem_(bootHomeItem),
      bootCleanRefresh_(bootCleanRefresh),
      bootForceDefaultHome_(bootForceDefaultHome) {}

bool SetDateTimeActivity::shouldPromptOnBoot() {
  if (s_bootContinuityChecked) return false;
  s_bootContinuityChecked = true;
  struct tm tmNow = {};
  const time_t rawNow = time(nullptr);
  if (rawNow >= 1577836800 && localtime_r(&rawNow, &tmNow) != nullptr && tmNow.tm_year >= 120) {
    return false;
  }
  if (halClock.localTime(tmNow) && tmNow.tm_year >= 120) {
    return false;
  }
  return true;
}

void SetDateTimeActivity::seedInitialDateTime() {
  year_ = 2026;
  month_ = 12;
  day_ = 27;
  hour_ = 12;
  minute_ = 0;

  if (!bootPrompt_) {
    struct tm local = {};
    if (halClock.localTime(local) && local.tm_year >= 120) {
      year_ = std::clamp(local.tm_year + 1900, 2020, 2099);
      month_ = std::clamp(local.tm_mon + 1, 1, 12);
      day_ = std::clamp(local.tm_mday, 1, daysInMonth(year_, month_));
      hour_ = std::clamp(local.tm_hour, 0, 23);
      minute_ = std::clamp(local.tm_min, 0, 59);
      return;
    }
  }

  inkcards::ReadingStats st;
  if (loadReadingStats(st)) {
    const uint32_t seedDay = st.lastKnownEpochDay >= 10000u ? st.lastKnownEpochDay : st.lastReadDay;
    if (seedDay >= 10000u) {
      civilFromEpochDay(seedDay, year_, month_, day_);
      year_ = std::clamp(year_, 2020, 2099);
      month_ = std::clamp(month_, 1, 12);
      clampDay();
    }
  }
}

void SetDateTimeActivity::clampDay() {
  const int maxD = daysInMonth(year_, month_);
  if (day_ > maxD) day_ = maxD;
  if (day_ < 1) day_ = 1;
}

void SetDateTimeActivity::adjustField(int delta) {
  switch (focus_) {
    case FIELD_YEAR:
      year_ += delta;
      if (year_ < 2020) year_ = 2099;
      if (year_ > 2099) year_ = 2020;
      clampDay();
      break;
    case FIELD_MONTH:
      month_ += delta;
      if (month_ < 1) month_ = 12;
      if (month_ > 12) month_ = 1;
      clampDay();
      break;
    case FIELD_DAY: {
      const int maxD = daysInMonth(year_, month_);
      day_ += delta;
      if (day_ < 1) day_ = maxD;
      if (day_ > maxD) day_ = 1;
      break;
    }
    case FIELD_HOUR:
      hour_ = (hour_ + delta + 24) % 24;
      break;
    case FIELD_MINUTE:
      minute_ = (minute_ + delta + 60) % 60;
      break;
    case FIELD_CONFIRM:
    case FIELD_SKIP:
      focus_ = (focus_ == FIELD_CONFIRM) ? FIELD_SKIP : FIELD_CONFIRM;
      break;
    default:
      break;
  }
}

void SetDateTimeActivity::applyAndExit() {
  if (!halClock.setLocalDateTime(year_, month_, day_, hour_, minute_)) {
    errorMsg_ = "Failed to set clock - try again";
    requestUpdate();
    return;
  }
  errorMsg_ = nullptr;
  const uint32_t chosenDay = epochDayFromCivil(year_, month_, day_);
  persistLastKnownEpochDay(chosenDay);
  if (powerManager.getBatteryPercentage() >= 10u) {
    SETTINGS.clockHasBeenSynced = 1;
    SETTINGS.saveToFile();
  }
  if (bootPrompt_) {
    activityManager.goHome(bootHomeItem_, bootCleanRefresh_, bootForceDefaultHome_);
  } else {
    finish();
  }
}

void SetDateTimeActivity::skipAndExit() {
  if (bootPrompt_) {
    activityManager.goHome(bootHomeItem_, bootCleanRefresh_, bootForceDefaultHome_);
  } else {
    finish();
  }
}

void SetDateTimeActivity::onEnter() {
  Activity::onEnter();
  uiThemeId_ = loadUiThemeId();
  focus_ = FIELD_YEAR;
  seedInitialDateTime();
  requestUpdate();
}

void SetDateTimeActivity::loop() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Up) ||
      mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    adjustField(1);
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Down) ||
      mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    adjustField(-1);
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    if (focus_ < FIELD_CONFIRM) {
      ++focus_;
      requestUpdate();
    } else if (focus_ == FIELD_CONFIRM) {
      applyAndExit();
    } else {
      skipAndExit();
    }
    return;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    if (focus_ > FIELD_YEAR) {
      --focus_;
      requestUpdate();
    } else {
      skipAndExit();
    }
  }
}

void SetDateTimeActivity::render(RenderLock&&) {
  const x4c::Palette p = x4c::makePalette(uiThemeId_);
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int pad = x4c::kEdgeMargin;
  const int innerW = w - pad * 2;

  renderer.clearScreen(p.bgByte);
  x4c::drawStatusBar(renderer, w, "CLOCK", bootPrompt_ ? "// CONTINUITY" : "// MANUAL", nullptr, nullptr, true,
                     powerManager.getBatteryPercentage(), p, UI_10_FONT_ID, SMALL_FONT_ID);

  int y = x4c::kHeaderH + 28;
  renderer.drawText(UI_12_FONT_ID, pad, y, "SET DATE & TIME", p.ink, EpdFontFamily::BOLD);
  y += renderer.getLineHeight(UI_12_FONT_ID) + 8;
  const char* sub = bootPrompt_ ? "RTC reset detected - confirm to keep streaks accurate"
                                : "Adjust system clock and offline study day anchor";
  renderer.drawText(SMALL_FONT_ID, pad, y, sub, p.ink, EpdFontFamily::REGULAR);
  y += renderer.getLineHeight(SMALL_FONT_ID) + 22;

  char yearBuf[8], monBuf[8], dayBuf[8], hrBuf[8], minBuf[8];
  std::snprintf(yearBuf, sizeof(yearBuf), "%04d", year_);
  std::snprintf(monBuf, sizeof(monBuf), "%02d", month_);
  std::snprintf(dayBuf, sizeof(dayBuf), "%02d", day_);
  std::snprintf(hrBuf, sizeof(hrBuf), "%02d", hour_);
  std::snprintf(minBuf, sizeof(minBuf), "%02d", minute_);

  struct FieldBox {
    const char* label;
    const char* val;
    int fieldIdx;
  };
  const FieldBox dateBoxes[3] = {
      {"YEAR", yearBuf, FIELD_YEAR},
      {"MONTH", monBuf, FIELD_MONTH},
      {"DAY", dayBuf, FIELD_DAY},
  };

  // Date row (3 columns)
  const int gap = 12;
  const int colW = (innerW - gap * 2) / 3;
  const int boxH = 88;
  for (int i = 0; i < 3; ++i) {
    const int bx = pad + i * (colW + gap);
    const bool sel = (focus_ == dateBoxes[i].fieldIdx);
    x4c::drawCardFrame(renderer, bx, y, colW, boxH, p, sel);
    if (sel) {
      x4c::drawPillTag(renderer, SMALL_FONT_ID, bx + 10, y + 10, dateBoxes[i].label, p.ink, p.bg, 6, 2);
    } else {
      renderer.drawText(SMALL_FONT_ID, bx + 12, y + 12, dateBoxes[i].label, p.ink, EpdFontFamily::REGULAR);
    }
    const int vw = renderer.getTextWidth(UI_12_FONT_ID, dateBoxes[i].val, EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, bx + (colW - vw) / 2, y + 42, dateBoxes[i].val, p.ink, EpdFontFamily::BOLD);
  }
  y += boxH + 20;

  // Time row (2 columns)
  const FieldBox timeBoxes[2] = {
      {"HOUR", hrBuf, FIELD_HOUR},
      {"MINUTE", minBuf, FIELD_MINUTE},
  };
  const int tColW = (innerW - gap) / 2;
  for (int i = 0; i < 2; ++i) {
    const int bx = pad + i * (tColW + gap);
    const bool sel = (focus_ == timeBoxes[i].fieldIdx);
    x4c::drawCardFrame(renderer, bx, y, tColW, boxH, p, sel);
    if (sel) {
      x4c::drawPillTag(renderer, SMALL_FONT_ID, bx + 10, y + 10, timeBoxes[i].label, p.ink, p.bg, 6, 2);
    } else {
      renderer.drawText(SMALL_FONT_ID, bx + 12, y + 12, timeBoxes[i].label, p.ink, EpdFontFamily::REGULAR);
    }
    const int vw = renderer.getTextWidth(UI_12_FONT_ID, timeBoxes[i].val, EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, bx + (tColW - vw) / 2, y + 42, timeBoxes[i].val, p.ink, EpdFontFamily::BOLD);
  }
  y += boxH + 34;

  // Action pills: CONFIRM & SKIP
  const int actW = (innerW - gap) / 2;
  const int actH = 54;
  const char* actLabels[2] = {"CONFIRM", bootPrompt_ ? "SKIP" : "CANCEL"};
  for (int i = 0; i < 2; ++i) {
    const int ax = pad + i * (actW + gap);
    const bool sel = (focus_ == (FIELD_CONFIRM + i));
    if (sel) {
      renderer.fillRect(ax, y, actW, actH, p.ink);
    } else {
      renderer.fillRect(ax, y, actW, actH, p.bg);
      renderer.drawRect(ax, y, actW, actH, 1, p.ink);
    }
    const int lw = renderer.getTextWidth(UI_10_FONT_ID, actLabels[i], EpdFontFamily::BOLD);
    const int lh = renderer.getLineHeight(UI_10_FONT_ID);
    renderer.drawText(UI_10_FONT_ID, ax + (actW - lw) / 2, y + (actH - lh) / 2, actLabels[i], sel ? p.bg : p.ink,
                      EpdFontFamily::BOLD);
  }
  if (errorMsg_ != nullptr) {
    const int ew = renderer.getTextWidth(SMALL_FONT_ID, errorMsg_, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, pad + (innerW - ew) / 2, y + actH + 18, errorMsg_, p.ink, EpdFontFamily::BOLD);
  }

  const char* const hints[4] = {focus_ > FIELD_YEAR ? "Prev" : "Skip", focus_ < FIELD_CONFIRM ? "Next" : "Select",
                                "Dec", "Inc"};
  x4c::drawFooterBar(renderer, w, h, 46, hints, p, SMALL_FONT_ID);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
