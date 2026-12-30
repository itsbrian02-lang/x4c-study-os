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

namespace {

void streamBootLeafBin(const GfxRenderer& r, const char* path, int destX, int destY, bool ink, bool drawBit) {
  constexpr uint32_t kRowBytes = 28u;
  constexpr uint32_t kWidth = 224u;
  constexpr uint32_t kHeight = 284u;
  constexpr uint32_t kExpectedBytes = kRowBytes * kHeight;
  if (!Storage.exists(path)) return;
  HalFile f;
  if (!Storage.openFileForRead("BOOT", path, f) || !f) {
    x4c::safeClose(f);
    return;
  }
  if (f.size() != kExpectedBytes) {
    x4c::safeClose(f);
    return;
  }
  uint8_t rowBuf[kRowBytes] = {};
  const int maxCols = std::max(0, std::min(static_cast<int>(kWidth), r.getScreenWidth() - destX));
  const int maxRows = std::max(0, std::min(static_cast<int>(kHeight), r.getScreenHeight() - destY));
  for (int row = 0; row < maxRows; ++row) {
    if (f.read(rowBuf, kRowBytes) != static_cast<int>(kRowBytes)) break;
    const int dy = destY + row;
    int runStart = -1;
    for (int x = 0; x < maxCols; ++x) {
      const bool bitOn = ((rowBuf[x >> 3] >> (7 - (x & 7))) & 1u) != 0u;
      if (bitOn == drawBit) {
        if (runStart < 0) runStart = x;
      } else if (runStart >= 0) {
        r.fillRect(destX + runStart, dy, x - runStart, 1, ink);
        runStart = -1;
      }
    }
    if (runStart >= 0) {
      r.fillRect(destX + runStart, dy, maxCols - runStart, 1, ink);
    }
  }
  x4c::safeClose(f);
}

}  // namespace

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
  streamBootLeafBin(renderer, leafPath, leafX, leafY, p.ink, p.night);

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

  renderer.displayBuffer(HalDisplay::FULL_REFRESH);
}
