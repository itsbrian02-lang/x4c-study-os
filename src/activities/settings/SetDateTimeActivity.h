#pragma once

#include <cstdint>

#include "activities/Activity.h"

// Post-reboot RTC continuity & manual clock setter (Swiss-brutalist 1-bit UI).
class SetDateTimeActivity final : public Activity {
 public:
  SetDateTimeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool bootPrompt = false,
                      HomeMenuItem bootHomeItem = HomeMenuItem::NONE, bool bootCleanRefresh = false,
                      bool bootForceDefaultHome = false);

  PolarityMode polarityMode() const override { return PolarityMode::NativePalette; }
  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

  // Returns true once per power-on/hard-reboot when RTC continuity is lost.
  static bool shouldPromptOnBoot();

 private:
  enum FocusField {
    FIELD_YEAR = 0,
    FIELD_MONTH,
    FIELD_DAY,
    FIELD_HOUR,
    FIELD_MINUTE,
    FIELD_CONFIRM,
    FIELD_SKIP,
    FIELD_COUNT
  };

  bool bootPrompt_ = false;
  HomeMenuItem bootHomeItem_ = HomeMenuItem::NONE;
  bool bootCleanRefresh_ = false;
  bool bootForceDefaultHome_ = false;

  uint8_t uiThemeId_ = 1u;
  int focus_ = FIELD_YEAR;
  int year_ = 2026;
  int month_ = 12;
  int day_ = 27;
  int hour_ = 12;
  int minute_ = 0;
  int repeatSlot_ = -1;
  uint32_t repeatNextMs_ = 0u;
  const char* errorMsg_ = nullptr;

  void seedInitialDateTime();
  void adjustField(int delta);
  void clampDay();
  void applyAndExit();
  void skipAndExit();
};
