#pragma once
#include <string>

#include "activities/Activity.h"

class Bitmap;
class HalFile;

class SleepActivity final : public Activity {
 public:
  explicit SleepActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool fromTimeout = false)
      : Activity("Sleep", renderer, mappedInput), fromTimeout(fromTimeout) {}
  PolarityMode polarityMode() const override { return PolarityMode::NativePalette; }
  void onEnter() override;

  static int artCount();
  static uint8_t currentArtIndex();
  static uint8_t nextArtIndex();
  static void setArtIndex(uint8_t idx);
  static void setSleepMask(uint16_t mask);
  static uint16_t getSleepMask();
  static void setPinnedArt(uint8_t idx);
  static uint8_t getPinnedArt();
  static void setSleepPolarityMode(uint8_t mode);
  static uint8_t getSleepPolarityMode();
  static void setSafeMode(bool on);
  static bool isSafeMode();
  static int16_t lastSleepBattDelta();
  static bool isArtPortrait(uint8_t idx);
  static const char* artName(uint8_t idx);
  static void drawArt(GfxRenderer& renderer, uint8_t idx);

 private:
  void renderDefaultSleepScreen() const;
  void renderCustomSleepScreen() const;
  bool renderCustomSleepBmp(const std::string& path) const;
  void renderCoverSleepScreen() const;
  void renderBitmapSleepScreen(const Bitmap& bitmap, bool preserveBackground = false) const;
  bool renderSleepOverlayFile(HalFile& file, const char* pathForLog) const;
  bool renderTransparentOverlayPng(const std::string& path) const;
  bool renderSleepOverlayPath(const std::string& path) const;
  void renderLastScreenSleepScreen() const;
  void renderTransparentCustomSleepScreen() const;
  void renderBlankSleepScreen() const;

  bool fromTimeout = false;
  // Cover + Transparent: the cover under the overlay, and the same cover while its gray planes are redrawn.
  mutable const Bitmap* overlayCover = nullptr;
  mutable const Bitmap* overlayGrayCover = nullptr;
};
