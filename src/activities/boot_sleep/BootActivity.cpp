#include "BootActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <HalStorage.h>

#include <algorithm>
#include <cstdint>
#include <string>

#include "activities/X4cTheme.h"
#include "activities/boot_sleep/SleepActivity.h"
#include "fontIds.h"
#include "util/X4cStorage.h"

void BootActivity::onEnter() {
  Activity::onEnter();

  const bool safeMode = mappedInput.isPressed(MappedInputManager::Button::Back);
  SleepActivity::setSafeMode(safeMode);

  const uint8_t themeId = safeMode ? 0u : x4c::loadActiveThemeId();
  const x4c::Palette p = x4c::makePalette(themeId);
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int cx = w / 2;

  display.setInverted(false);
  renderer.clearScreen(p.bgByte);

  const char* leafPath = p.night ? "/screensavers/home_leaf.bin" : "/screensavers/light/home_leaf.bin";
  const int leafX = (w - 224) / 2;
  const int leafY = (h >= 720) ? 136 : std::max(16, (h - 284) / 5);
  if (!x4c::streamPlateBin(renderer, leafPath, leafX, leafY, 224, 284, p.ink, p.night)) {
    // Minimal Swiss-brutalist fallback emblem when SD plate is missing/unmounted.
    x4c::drawCardFrame(renderer, cx - 72, leafY + 48, 144, 180, p, false);
    renderer.drawCenteredText(UI_12_FONT_ID, leafY + 110, "X4C", p.ink, EpdFontFamily::BOLD);
    renderer.fillRect(cx - 32, leafY + 148, 64, 2, p.ink);
    renderer.drawCenteredText(SMALL_FONT_ID, leafY + 162, "STUDY OS", p.ink, EpdFontFamily::BOLD);
  }

  const int titleY = (h >= 720) ? 476 : (leafY + 300);
  const int ruleY = titleY + 60;
  const int subY = titleY + 88;
  renderer.drawCenteredText(UI_12_FONT_ID, titleY, safeMode ? "X4C // SAFE MODE" : "X4C // OS", p.ink,
                            EpdFontFamily::BOLD);
  const int ruleW = std::min(300, w - 80);
  renderer.fillRect(cx - ruleW / 2, ruleY, ruleW, 2, p.ink);
  const std::string bootSub = std::string(x4c::kVersionStr) + " // FIRMWARE BOOT";
  renderer.drawCenteredText(UI_10_FONT_ID, subY,
                            safeMode ? "RECOVERY ACTIVE // THEMES BYPASSED" : bootSub.c_str(), p.ink,
                            EpdFontFamily::REGULAR);

  const uint16_t battPct = powerManager.getBatteryPercentage();
  const int jointCy = (h >= 720) ? 706 : (h - 68);
  x4c::drawHeroBatteryGlyph(renderer, cx, jointCy, battPct, p.ink);
  const std::string pctLbl = std::to_string(battPct > 100u ? 100u : battPct) + "%";
  renderer.drawCenteredText(SMALL_FONT_ID, jointCy + 28, pctLbl.c_str(), p.ink, EpdFontFamily::REGULAR);

  x4c::noteDisplayRefresh(true);
  renderer.displayBuffer(HalDisplay::FULL_REFRESH);
}
