#include "SetDateTimeActivity.h"

#include <Arduino.h>
#include <ByteStream.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <ReadingStats.h>
#include <TimeUtil.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "activities/X4cTheme.h"
#include "fontIds.h"
#include "util/X4cStorage.h"

namespace {

bool s_bootContinuityChecked = false;

void persistLastKnownEpochDay(uint32_t epochDay) {
  if (epochDay < 10000u || !x4c::batteryAllowsWrite()) return;
  inkcards::ReadingStats st;
  (void)x4c::loadReadingStats(st);
  // User explicitly confirmed the manual clock date, so allow updating lastKnownEpochDay backward too.
  if (epochDay == st.lastKnownEpochDay) return;
  st.lastKnownEpochDay = epochDay;
  (void)x4c::saveReadingStats(st);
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
      day_ = std::clamp(local.tm_mday, 1, inkcards::daysInMonth(year_, month_));
      hour_ = std::clamp(local.tm_hour, 0, 23);
      minute_ = std::clamp(local.tm_min, 0, 59);
      return;
    }
  }

  inkcards::ReadingStats st;
  if (x4c::loadReadingStats(st)) {
    const uint32_t seedDay = st.lastKnownEpochDay >= 10000u ? st.lastKnownEpochDay : st.lastReadDay;
    if (seedDay >= 10000u) {
      inkcards::civilFromEpochDay(seedDay, year_, month_, day_);
      year_ = std::clamp(year_, 2020, 2099);
      month_ = std::clamp(month_, 1, 12);
      clampDay();
    }
  }
}

void SetDateTimeActivity::clampDay() {
  const int maxD = inkcards::daysInMonth(year_, month_);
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
      const int maxD = inkcards::daysInMonth(year_, month_);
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
  const uint32_t chosenDay = inkcards::epochDayFromCivil(year_, month_, day_);
  persistLastKnownEpochDay(chosenDay);
  if (x4c::batteryAllowsWrite()) {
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
  uiThemeId_ = x4c::loadActiveThemeId();
  focus_ = FIELD_YEAR;
  seedInitialDateTime();
  requestUpdate();
}

void SetDateTimeActivity::loop() {
  // Route buttons through mapLabels() so physical positions match the footer bar in all orientations.
  static constexpr MappedInputManager::Button kBtns[4] = {
      MappedInputManager::Button::Back,
      MappedInputManager::Button::Confirm,
      MappedInputManager::Button::Left,
      MappedInputManager::Button::Right,
  };
  const auto m = mappedInput.mapLabels("0", "1", "2", "3");
  const char* at[4] = {m.btn1, m.btn2, m.btn3, m.btn4};
  int slot = -1;
  int heldDir = 0;
  for (int i = 0; i < 4; ++i) {
    if (!at[i] || at[i][0] < '0' || at[i][0] > '3' || at[i][1] != '\0') continue;
    const auto btn = kBtns[at[i][0] - '0'];
    if (mappedInput.wasPressed(btn)) {
      slot = i;
    }
    if ((i == 2 || i == 3) && mappedInput.isPressed(btn)) {
      heldDir = (i == 3) ? 1 : -1;
    }
  }
  if (mappedInput.isPressed(MappedInputManager::Button::Up)) heldDir = 1;
  if (mappedInput.isPressed(MappedInputManager::Button::Down)) heldDir = -1;

  const uint32_t nowMs = static_cast<uint32_t>(millis());
  if (slot == 3 || mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    adjustField(1);
    repeatSlot_ = 1;
    repeatNextMs_ = nowMs + 420u;
    requestUpdate();
    return;
  }
  if (slot == 2 || mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    adjustField(-1);
    repeatSlot_ = -1;
    repeatNextMs_ = nowMs + 420u;
    requestUpdate();
    return;
  }
  if (heldDir != 0 && heldDir == repeatSlot_ && static_cast<int32_t>(nowMs - repeatNextMs_) >= 0) {
    adjustField(heldDir);
    repeatNextMs_ = nowMs + 120u;
    requestUpdate();
    return;
  }
  if (heldDir == 0) repeatSlot_ = 0;
  if (slot == 1) {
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
  if (slot == 0) {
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

  display.setInverted(false);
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

  const char* const hints[4] = {focus_ > FIELD_YEAR ? "Prev" : (bootPrompt_ ? "Skip" : "Cancel"),
                                focus_ < FIELD_CONFIRM ? "Next" : "Select", "Dec", "Inc"};
  x4c::drawFooterBar(renderer, w, h, 46, hints, p, SMALL_FONT_ID);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
