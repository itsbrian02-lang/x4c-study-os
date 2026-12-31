#include "SimDisplay.h"

#include <cstdlib>
#include <fstream>
#include <vector>

namespace sim {

namespace {

// Classic 5x7 ASCII bitmap font (printable chars 32..126).
// Each glyph has 5 columns; bit 0 is top row, bit 6 is bottom row.
constexpr uint8_t kFont5x7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00},  // 32 ' '
    {0x00, 0x00, 0x5F, 0x00, 0x00},  // 33 '!'
    {0x00, 0x07, 0x00, 0x07, 0x00},  // 34 '"'
    {0x14, 0x7F, 0x14, 0x7F, 0x14},  // 35 '#'
    {0x24, 0x2A, 0x7F, 0x2A, 0x12},  // 36 '$'
    {0x23, 0x13, 0x08, 0x64, 0x62},  // 37 '%'
    {0x36, 0x49, 0x55, 0x22, 0x50},  // 38 '&'
    {0x00, 0x05, 0x03, 0x00, 0x00},  // 39 '\''
    {0x00, 0x1C, 0x22, 0x41, 0x00},  // 40 '('
    {0x00, 0x41, 0x22, 0x1C, 0x00},  // 41 ')'
    {0x14, 0x08, 0x3E, 0x08, 0x14},  // 42 '*'
    {0x08, 0x08, 0x3E, 0x08, 0x08},  // 43 '+'
    {0x00, 0x50, 0x30, 0x00, 0x00},  // 44 ','
    {0x08, 0x08, 0x08, 0x08, 0x08},  // 45 '-'
    {0x00, 0x60, 0x60, 0x00, 0x00},  // 46 '.'
    {0x20, 0x10, 0x08, 0x04, 0x02},  // 47 '/'
    {0x3E, 0x51, 0x49, 0x45, 0x3E},  // 48 '0'
    {0x00, 0x42, 0x7F, 0x40, 0x00},  // 49 '1'
    {0x42, 0x61, 0x51, 0x49, 0x46},  // 50 '2'
    {0x21, 0x41, 0x45, 0x4B, 0x31},  // 51 '3'
    {0x18, 0x14, 0x12, 0x7F, 0x10},  // 52 '4'
    {0x27, 0x45, 0x45, 0x45, 0x39},  // 53 '5'
    {0x3C, 0x4A, 0x49, 0x49, 0x30},  // 54 '6'
    {0x01, 0x71, 0x09, 0x05, 0x03},  // 55 '7'
    {0x36, 0x49, 0x49, 0x49, 0x36},  // 56 '8'
    {0x06, 0x49, 0x49, 0x29, 0x1E},  // 57 '9'
    {0x00, 0x36, 0x36, 0x00, 0x00},  // 58 ':'
    {0x00, 0x56, 0x36, 0x00, 0x00},  // 59 ';'
    {0x08, 0x14, 0x22, 0x41, 0x00},  // 60 '<'
    {0x14, 0x14, 0x14, 0x14, 0x14},  // 61 '='
    {0x00, 0x41, 0x22, 0x14, 0x08},  // 62 '>'
    {0x02, 0x01, 0x51, 0x09, 0x06},  // 63 '?'
    {0x32, 0x49, 0x79, 0x41, 0x3E},  // 64 '@'
    {0x7E, 0x11, 0x11, 0x11, 0x7E},  // 65 'A'
    {0x7F, 0x49, 0x49, 0x49, 0x36},  // 66 'B'
    {0x3E, 0x41, 0x41, 0x41, 0x22},  // 67 'C'
    {0x7F, 0x41, 0x41, 0x22, 0x1C},  // 68 'D'
    {0x7F, 0x49, 0x49, 0x49, 0x41},  // 69 'E'
    {0x7F, 0x09, 0x09, 0x09, 0x01},  // 70 'F'
    {0x3E, 0x41, 0x49, 0x49, 0x7A},  // 71 'G'
    {0x7F, 0x08, 0x08, 0x08, 0x7F},  // 72 'H'
    {0x00, 0x41, 0x7F, 0x41, 0x00},  // 73 'I'
    {0x20, 0x40, 0x41, 0x3F, 0x01},  // 74 'J'
    {0x7F, 0x08, 0x14, 0x22, 0x41},  // 75 'K'
    {0x7F, 0x40, 0x40, 0x40, 0x40},  // 76 'L'
    {0x7F, 0x02, 0x0C, 0x02, 0x7F},  // 77 'M'
    {0x7F, 0x04, 0x08, 0x10, 0x7F},  // 78 'N'
    {0x3E, 0x41, 0x41, 0x41, 0x3E},  // 79 'O'
    {0x7F, 0x09, 0x09, 0x09, 0x06},  // 80 'P'
    {0x3E, 0x41, 0x51, 0x21, 0x5E},  // 81 'Q'
    {0x7F, 0x09, 0x19, 0x29, 0x46},  // 82 'R'
    {0x46, 0x49, 0x49, 0x49, 0x31},  // 83 'S'
    {0x01, 0x01, 0x7F, 0x01, 0x01},  // 84 'T'
    {0x3F, 0x40, 0x40, 0x40, 0x3F},  // 85 'U'
    {0x1F, 0x20, 0x40, 0x20, 0x1F},  // 86 'V'
    {0x3F, 0x40, 0x38, 0x40, 0x3F},  // 87 'W'
    {0x63, 0x14, 0x08, 0x14, 0x63},  // 88 'X'
    {0x07, 0x08, 0x70, 0x08, 0x07},  // 89 'Y'
    {0x61, 0x51, 0x49, 0x45, 0x43},  // 90 'Z'
    {0x00, 0x7F, 0x41, 0x41, 0x00},  // 91 '['
    {0x02, 0x04, 0x08, 0x10, 0x20},  // 92 '\\'
    {0x00, 0x41, 0x41, 0x7F, 0x00},  // 93 ']'
    {0x04, 0x02, 0x01, 0x02, 0x04},  // 94 '^'
    {0x40, 0x40, 0x40, 0x40, 0x40},  // 95 '_'
    {0x00, 0x01, 0x02, 0x04, 0x00},  // 96 '`'
    {0x20, 0x54, 0x54, 0x54, 0x78},  // 97 'a'
    {0x7F, 0x48, 0x44, 0x44, 0x38},  // 98 'b'
    {0x38, 0x44, 0x44, 0x44, 0x20},  // 99 'c'
    {0x38, 0x44, 0x44, 0x48, 0x7F},  // 100 'd'
    {0x38, 0x54, 0x54, 0x54, 0x18},  // 101 'e'
    {0x08, 0x7E, 0x09, 0x01, 0x02},  // 102 'f'
    {0x0C, 0x52, 0x52, 0x52, 0x3E},  // 103 'g'
    {0x7F, 0x08, 0x04, 0x04, 0x78},  // 104 'h'
    {0x00, 0x44, 0x7D, 0x40, 0x00},  // 105 'i'
    {0x20, 0x40, 0x44, 0x3D, 0x00},  // 106 'j'
    {0x7F, 0x10, 0x28, 0x44, 0x00},  // 107 'k'
    {0x00, 0x41, 0x7F, 0x40, 0x00},  // 108 'l'
    {0x7C, 0x04, 0x18, 0x04, 0x78},  // 109 'm'
    {0x7C, 0x08, 0x04, 0x04, 0x78},  // 110 'n'
    {0x38, 0x44, 0x44, 0x44, 0x38},  // 111 'o'
    {0x7C, 0x14, 0x14, 0x14, 0x08},  // 112 'p'
    {0x08, 0x14, 0x14, 0x18, 0x7C},  // 113 'q'
    {0x7C, 0x08, 0x04, 0x04, 0x08},  // 114 'r'
    {0x48, 0x54, 0x54, 0x54, 0x20},  // 115 's'
    {0x04, 0x3F, 0x44, 0x40, 0x20},  // 116 't'
    {0x3C, 0x40, 0x40, 0x20, 0x7C},  // 117 'u'
    {0x1C, 0x20, 0x40, 0x20, 0x1C},  // 118 'v'
    {0x3C, 0x40, 0x30, 0x40, 0x3C},  // 119 'w'
    {0x44, 0x28, 0x10, 0x28, 0x44},  // 120 'x'
    {0x0C, 0x50, 0x50, 0x50, 0x3C},  // 121 'y'
    {0x44, 0x64, 0x54, 0x4C, 0x44},  // 122 'z'
    {0x00, 0x08, 0x36, 0x41, 0x00},  // 123 '{'
    {0x00, 0x00, 0x7F, 0x00, 0x00},  // 124 '|'
    {0x00, 0x41, 0x36, 0x08, 0x00},  // 125 '}'
    {0x10, 0x08, 0x08, 0x10, 0x08},  // 126 '~'
};

void writeLe16(uint8_t* dst, uint16_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void writeLe32(uint8_t* dst, uint32_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

}  // namespace

void SimDisplay::clear(bool white) { fb_.fill(white ? 0x00u : 0xFFu); }

void SimDisplay::setPixel(int x, int y, bool black) {
  if (x < 0 || x >= kWidth || y < 0 || y >= kHeight) return;
  const size_t bitIdx = static_cast<size_t>(y * kWidth + x);
  const size_t byteIdx = bitIdx / 8u;
  const uint8_t mask = static_cast<uint8_t>(1u << (bitIdx % 8u));
  if (black) {
    fb_[byteIdx] = static_cast<uint8_t>(fb_[byteIdx] | mask);
  } else {
    fb_[byteIdx] = static_cast<uint8_t>(fb_[byteIdx] & static_cast<uint8_t>(~mask));
  }
}

bool SimDisplay::getPixel(int x, int y) const {
  if (x < 0 || x >= kWidth || y < 0 || y >= kHeight) return false;
  const size_t bitIdx = static_cast<size_t>(y * kWidth + x);
  const uint8_t mask = static_cast<uint8_t>(1u << (bitIdx % 8u));
  return (fb_[bitIdx / 8u] & mask) != 0u;
}

void SimDisplay::drawLine(int x0, int y0, int x1, int y1, bool black) {
  const int dx = std::abs(x1 - x0);
  const int sx = x0 < x1 ? 1 : -1;
  const int dy = -std::abs(y1 - y0);
  const int sy = y0 < y1 ? 1 : -1;
  int err = dx + dy;
  for (;;) {
    setPixel(x0, y0, black);
    if (x0 == x1 && y0 == y1) break;
    const int e2 = 2 * err;
    if (e2 >= dy) {
      err += dy;
      x0 += sx;
    }
    if (e2 <= dx) {
      err += dx;
      y0 += sy;
    }
  }
}

void SimDisplay::fillRect(int x, int y, int w, int h, bool black) {
  if (w <= 0 || h <= 0) return;
  const int xEnd = x + w;
  const int yEnd = y + h;
  for (int yy = y; yy < yEnd; ++yy) {
    for (int xx = x; xx < xEnd; ++xx) {
      setPixel(xx, yy, black);
    }
  }
}

void SimDisplay::drawRect(int x, int y, int w, int h, int thickness, bool black) {
  if (w <= 0 || h <= 0 || thickness <= 0) return;
  fillRect(x, y, w, thickness, black);
  fillRect(x, y + h - thickness, w, thickness, black);
  fillRect(x, y, thickness, h, black);
  fillRect(x + w - thickness, y, thickness, h, black);
}

void SimDisplay::drawCircle(int cx, int cy, int radius, int thickness, bool black) {
  if (radius <= 0 || thickness <= 0) return;
  const int inner = (radius > thickness) ? (radius - thickness) : 0;
  const int inner2 = inner * inner;
  const int outer2 = radius * radius;
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      const int d2 = dx * dx + dy * dy;
      if (d2 >= inner2 && d2 <= outer2) {
        setPixel(cx + dx, cy + dy, black);
      }
    }
  }
}

int SimDisplay::textWidth(const std::string& text, int scale) const {
  if (text.empty() || scale <= 0) return 0;
  return static_cast<int>(text.size()) * (6 * scale) - scale;
}

void SimDisplay::drawChar(int x, int y, char ch, int scale, bool black) {
  if (scale <= 0) return;
  const int code = static_cast<unsigned char>(ch);
  const size_t idx = (code >= 32 && code <= 126) ? static_cast<size_t>(code - 32) : 0u;
  for (size_t col = 0; col < 5u; ++col) {
    const uint8_t bits = kFont5x7[idx][col];
    for (unsigned row = 0; row < 7u; ++row) {
      if ((bits & static_cast<uint8_t>(1u << row)) != 0u) {
        fillRect(x + static_cast<int>(col) * scale, y + static_cast<int>(row) * scale, scale, scale, black);
      }
    }
  }
}

void SimDisplay::drawText(int x, int y, const std::string& text, int scale, bool black) {
  int cx = x;
  for (char ch : text) {
    drawChar(cx, y, ch, scale, black);
    cx += 6 * scale;
  }
}

void SimDisplay::drawTextCentered(int cx, int y, const std::string& text, int scale, bool black) {
  drawText(cx - textWidth(text, scale) / 2, y, text, scale, black);
}

int SimDisplay::drawWrappedText(int x, int y, int maxW, const std::string& text, int scale, int maxLines,
                                bool black) {
  const int lineH = 7 * scale + 4 * scale;
  const int maxChars = maxW / (6 * scale);
  if (maxChars <= 0) return y;
  size_t pos = 0;
  int lines = 0;
  while (pos < text.size() && lines < maxLines) {
    while (pos < text.size() && text[pos] == ' ') ++pos;
    if (pos >= text.size()) break;
    size_t end = pos + static_cast<size_t>(maxChars);
    if (end >= text.size()) {
      end = text.size();
    } else {
      const size_t sp = text.rfind(' ', end);
      if (sp != std::string::npos && sp > pos) end = sp;
    }
    drawText(x, y, text.substr(pos, end - pos), scale, black);
    y += lineH;
    pos = end;
    ++lines;
  }
  return y;
}

void SimDisplay::drawStatusBar(const std::string& leftText, const std::string& rightText) {
  drawText(20, 12, leftText, 2, true);
  const int rw = textWidth(rightText, 2);
  drawText(kWidth - 20 - rw, 12, rightText, 2, true);
  fillRect(0, 34, kWidth, 2, true);
}

void SimDisplay::drawFooterHints(const char* b1, const char* b2, const char* b3, const char* b4) {
  const int topY = kHeight - kFooterHeight;
  fillRect(0, topY, kWidth, 2, true);
  const char* labels[4] = {b1, b2, b3, b4};
  const int slotW = kWidth / 4;
  for (int i = 0; i < 4; ++i) {
    if (i > 0) fillRect(i * slotW, topY, 2, kFooterHeight, true);
    if (labels[i] != nullptr && labels[i][0] != '\0') {
      drawTextCentered(i * slotW + slotW / 2, topY + 15, labels[i], 2, true);
    }
  }
}

bool SimDisplay::saveBmp(const std::string& path) const {
  constexpr uint32_t kRowBytes = static_cast<uint32_t>(kWidth * 3);
  constexpr uint32_t kPixelBytes = kRowBytes * static_cast<uint32_t>(kHeight);
  constexpr uint32_t kHeaderBytes = 54u;
  constexpr uint32_t kFileBytes = kHeaderBytes + kPixelBytes;

  uint8_t header[kHeaderBytes] = {};
  header[0] = 'B';
  header[1] = 'M';
  writeLe32(&header[2], kFileBytes);
  writeLe32(&header[10], kHeaderBytes);
  writeLe32(&header[14], 40u);  // BITMAPINFOHEADER
  writeLe32(&header[18], static_cast<uint32_t>(kWidth));
  writeLe32(&header[22], static_cast<uint32_t>(kHeight));
  writeLe16(&header[26], 1u);   // planes
  writeLe16(&header[28], 24u);  // 24-bit BGR
  writeLe32(&header[34], kPixelBytes);

  std::ofstream out(path, std::ios::binary);
  if (!out) return false;
  out.write(reinterpret_cast<const char*>(header), static_cast<std::streamsize>(kHeaderBytes));

  std::vector<uint8_t> row(kRowBytes, 0u);
  // BMP stores scanlines bottom-up.
  for (int y = kHeight - 1; y >= 0; --y) {
    for (int x = 0; x < kWidth; ++x) {
      const bool black = getPixel(x, y);
      const uint8_t shade = black ? 20u : 248u;
      const size_t off = static_cast<size_t>(x * 3);
      row[off + 0] = shade;
      row[off + 1] = shade;
      row[off + 2] = shade;
    }
    out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(kRowBytes));
  }
  return static_cast<bool>(out);
}

}  // namespace sim
