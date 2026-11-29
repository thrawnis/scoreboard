// Drawing for the 64x64 LED board: a frame buffer of 16-bit colours (RGB565, what Adafruit Protomatter
// shows), rectangles, bitmaps and text. Plain C++, so the layouts can be drawn on the computer for tests.
//
// Text is placed exactly as CircuitPython's adafruit_display_text Label placed it (the layouts were made
// with it): glyph positions from the BDF metrics, a bounding box, and anchor_point/anchored_position
// with Python's round() (half to even).
#pragma once

#include <stdint.h>
#include <string.h>

#include <cmath>
#include <string>

struct Glyph {
  uint8_t w, h;
  int8_t dx, dy;
  uint8_t shift;
  uint16_t offset;
  uint8_t present;
};

struct Font {
  const Glyph *glyphs;
  const uint8_t *bits;
  uint8_t first, last;
  int8_t ascent, descent;  // FONT_ASCENT / FONT_DESCENT (adafruit_bitmap_font reads these)
  uint8_t bbw, bbh;        // FONTBOUNDINGBOX
  const Glyph *glyph(char c) const {
    unsigned char u = (unsigned char)c;
    if (u < first || u > last) return nullptr;
    const Glyph *g = &glyphs[u - first];
    return g->present ? g : nullptr;
  }
};

// 24-bit colour (0xRRGGBB) scaled to a brightness in percent, as panel.py's _scale()
inline uint32_t scale(uint32_t c, int pct) {
  uint32_t r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
  return ((r * pct / 100) << 16) | ((g * pct / 100) << 8) | (b * pct / 100);
}

inline uint16_t rgb565(uint32_t c) {
  return (uint16_t)((((c >> 16) & 0xF8) << 8) | (((c >> 8) & 0xFC) << 3) | ((c & 0xFF) >> 3));
}

inline int pyround(double v) {  // Python's round(): half to even
  double f = std::floor(v);
  double diff = v - f;
  if (diff > 0.5) return (int)f + 1;
  if (diff < 0.5) return (int)f;
  return ((long)f % 2 == 0) ? (int)f : (int)f + 1;
}

struct Canvas {
  static const int W = 64, H = 64;
  uint16_t px[W * H];
  int ox = 0, oy = 0;  // offset of what is drawn (a "group" position)
  void clear() { memset(px, 0, sizeof(px)); }
  void set(int x, int y, uint32_t rgb) {
    x += ox;
    y += oy;
    if (x >= 0 && x < W && y >= 0 && y < H) px[y * W + x] = rgb565(rgb);
  }
  void fill(int x, int y, int w, int h, uint32_t rgb) {
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++) set(x + i, y + j, rgb);
  }
  void outline(int x, int y, int w, int h, uint32_t rgb) {  // 1-pixel rectangle
    fill(x, y, w, 1, rgb);
    fill(x, y + h - 1, w, 1, rgb);
    fill(x, y, 1, h, rgb);
    fill(x + w - 1, y, 1, h, rgb);
  }
};

// A text label as display_text's Label: build it (font, text), then place it by anchor point and position.
struct Label {
  const Font *font = nullptr;
  std::string text;
  int bx = 0, by = 0, bw = 0, bh = 0;  // bounding box, relative to the label's origin
  int x = 0, y = 0;                    // the label's origin
  int yoff = 0;

  Label() {}
  Label(const Font *f, const std::string &t) { set(f, t); }

  void set(const Font *f, const std::string &t) {
    font = f;
    text = t;
    yoff = f->ascent / 2;  // _y_offset = ascent // 2 (no base alignment)
    int px = 0, top = 0, bottom = 0, right = 0;
    bool haveLeft = false;
    int left = 0;
    for (char c : t) {
      const Glyph *g = f->glyph(c);
      if (!g) continue;
      bottom = std::max(bottom, 0 - g->dy + yoff);
      top = std::min(top, -g->h - g->dy + yoff);
      right = std::max(right, std::max(px + g->shift, px + g->w + g->dx));
      if (px == 0) {
        if (!haveLeft) {
          left = 0;
          haveLeft = true;
        } else {
          left = std::min(left, (int)g->dx);
        }
      }
      px += g->shift;
    }
    bx = left;
    by = top;
    bw = right - left;
    bh = bottom - top;
  }

  // anchor_point (ax, ay) and anchored_position (px, py), at a group scale of 1
  void anchor(double ax, double ay, int px, int py) {
    x = (int)(px - bx - pyround(ax * bw));
    y = (int)(py - by - pyround(ay * bh));
  }

  void draw(Canvas &cv, uint32_t rgb) const {
    if (!font || !rgb) return;
    int pxx = 0;
    for (char c : text) {
      const Glyph *g = font->glyph(c);
      if (!g) continue;
      int gx = x + pxx + g->dx;
      int gy = y + (0 - g->h - g->dy + yoff);
      int per = (g->w + 7) / 8;
      for (int r = 0; r < g->h; r++) {
        const uint8_t *row = font->bits + g->offset + r * per;
        for (int col = 0; col < g->w; col++)
          if (row[col / 8] & (0x80 >> (col % 8))) cv.set(gx + col, gy + r, rgb);
      }
      pxx += g->shift;
    }
  }
};

// An 8x8 icon: rows of characters, '.' transparent, others looked up in a legend (char -> 0xRRGGBB).
struct Icon {
  const char *rows[8];
  const char *keys;
  const uint32_t *colors;
  void draw(Canvas &cv, int x, int y, int pct, int scaleBy = 1) const {
    for (int r = 0; r < 8; r++)
      for (int c = 0; c < 8; c++) {
        const char *k = strchr(keys, rows[r][c]);
        if (rows[r][c] == '.' || !k) continue;
        uint32_t rgb = scale(colors[k - keys], pct);
        cv.fill(x + c * scaleBy, y + r * scaleBy, scaleBy, scaleBy, rgb);
      }
  }
};
