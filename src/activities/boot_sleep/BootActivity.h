#pragma once
#include "activities/Activity.h"

class BootActivity final : public Activity {
 public:
  explicit BootActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Boot", renderer, mappedInput) {}
  PolarityMode polarityMode() const override { return PolarityMode::NativePalette; }
  void onEnter() override;
};
