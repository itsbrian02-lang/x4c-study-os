// Zero-dependency 480x800 portrait 1-bit monochrome framebuffer + 5x7 bitmap font +
// 24-bit uncompressed BMP exporter for visually inspecting X4C Study OS v2.0.0 screens.
#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace sim {

class SimDisplay {
 public:
  static constexpr int kWidth = 480;
  static constexpr int kHeight = 800;
  static constexpr size_t kFramebufferBytes = static_cast<size_t>(kWidth * kHeight / 8);
  static constexpr int kFooterHeight = 44;

  SimDisplay() { clear(true); }

  void clear(bool white = true);
  void setPixel(int x, int y, bool black = true);
  bool getPixel(int x, int y) const;

  void drawLine(int x0, int y0, int x1, int y1, bool black = true);
  void drawRect(int x, int y, int w, int h, int thickness = 1, bool black = true);
  void fillRect(int x, int y, int w, int h, bool black = true);
  void drawCircle(int cx, int cy, int radius, int thickness = 2, bool black = true);

  int textWidth(const std::string& text, int scale = 2) const;
  void drawChar(int x, int y, char ch, int scale = 2, bool black = true);
  void drawText(int x, int y, const std::string& text, int scale = 2, bool black = true);
  void drawTextCentered(int cx, int y, const std::string& text, int scale = 2, bool black = true);
  int drawWrappedText(int x, int y, int maxW, const std::string& text, int scale = 2, int maxLines = 4,
                      bool black = true);

  void drawStatusBar(const std::string& leftText, const std::string& rightText);
  void drawFooterHints(const char* b1, const char* b2, const char* b3, const char* b4);

  // Writes a standard uncompressed 24-bit BMP (exactly 1,152,054 bytes).
  bool saveBmp(const std::string& path) const;

 private:
  // 1 bit per pixel: 0 = paper white, 1 = e-ink black.
  std::array<uint8_t, kFramebufferBytes> fb_{};
};

}  // namespace sim
