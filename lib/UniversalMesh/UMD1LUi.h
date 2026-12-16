#ifndef UM_D1L_UI_H
#define UM_D1L_UI_H

// Internal to the SenseCAP D1L screen (UMD1LDisplay*.cpp): layout, colours, the drawing pen, small helpers
// and the on-screen keyboard. Not part of the library's interface.

#include "UMBuildConfig.h"

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
#include <Arduino.h>
#define LGFX_USE_V1
#include <LovyanGFX.hpp>      // drawing only: sprites and fonts

namespace umd1lui {

// --- layout (480x480) ---
constexpr int W = 480, H = 480;
constexpr int BAND_H = 48, BANDS = H / BAND_H;
constexpr int HEADER_H = 76;
constexpr int BANNER_H = 40;            // 112 banner under the header
constexpr int TABS_H = 64;
constexpr int KB_ROWS = 4, KB_COLS = 10, KB_KEY_W = W / KB_COLS, KB_KEY_H = 50;
constexpr int KB_H = KB_ROWS * KB_KEY_H, KB_Y = H - KB_H;

// Wijks page: Discover button, list rows (from the top of the content area)
constexpr int DISC_W = 140, WROW_H = 52, WLIST_TOP = 78;

// --- colours (dark theme) ---
constexpr uint16_t rgb(uint32_t c) {
  return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
}
constexpr uint16_t C_PAGE   = rgb(0x0D1117);
constexpr uint16_t C_CARD   = rgb(0x161B22);
constexpr uint16_t C_LINE   = rgb(0x30363D);
constexpr uint16_t C_TEXT   = rgb(0xE6EDF3);
constexpr uint16_t C_SOFT   = rgb(0x8B949E);
constexpr uint16_t C_ACCENT = rgb(0x2F81F7);
constexpr uint16_t C_GREEN  = rgb(0x3FB950);
constexpr uint16_t C_ORANGE = rgb(0xD29922);
constexpr uint16_t C_RED    = rgb(0xF85149);
constexpr uint16_t C_DARKRED = rgb(0x8E1519);
constexpr uint16_t C_WHITE  = rgb(0xFFFFFF);
constexpr uint16_t C_ONBLUE = rgb(0xDCE8FF);

// Frames are drawn strip by strip into one 480x48 sprite in internal RAM (UMD1LDisplay.cpp sends a strip
// to the panel only when it changed). Pen forwards the drawing calls to the strip, with y moved by the
// strip's top, so the pages draw in screen coordinates.
struct Pen {
  LGFX_Sprite* s = nullptr;
  int oy = 0;   // top of the strip being drawn

  void fillScreen(uint16_t c) { s->fillScreen(c); }
  void fillRect(int x, int y, int w, int h, uint16_t c) { s->fillRect(x, y - oy, w, h, c); }
  void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) { s->fillRoundRect(x, y - oy, w, h, r, c); }
  void drawRoundRect(int x, int y, int w, int h, int r, uint16_t c) { s->drawRoundRect(x, y - oy, w, h, r, c); }
  void drawFastHLine(int x, int y, int w, uint16_t c) { s->drawFastHLine(x, y - oy, w, c); }
  void fillCircle(int x, int y, int r, uint16_t c) { s->fillCircle(x, y - oy, r, c); }
  void drawLine(int x0, int y0, int x1, int y1, uint16_t c) { s->drawLine(x0, y0 - oy, x1, y1 - oy, c); }
  void fillArc(int x, int y, int r0, int r1, float a0, float a1, uint16_t c) { s->fillArc(x, y - oy, r0, r1, a0, a1, c); }
  void drawWideLine(int x0, int y0, int x1, int y1, float w, uint16_t c) {
    s->drawWideLine(x0, y0 - oy, x1, y1 - oy, w, c);
  }
  void drawString(const char* t, int x, int y) { s->drawString(t, x, y - oy); }
  void setCursor(int x, int y) { s->setCursor(x, y - oy); }
  void print(const char* t) { s->print(t); }
  void setClipRect(int x, int y, int w, int h) { s->setClipRect(x, y - oy, w, h); }
  void clearClipRect() { s->clearClipRect(); }
  void setFont(const lgfx::IFont* f) { s->setFont(f); }
  void setTextColor(uint16_t c) { s->setTextColor(c); }
  void setTextDatum(textdatum_t d) { s->setTextDatum(d); }
  void setTextWrap(bool wx, bool wy) { s->setTextWrap(wx, wy); }
  int textWidth(const char* t) { return s->textWidth(t); }
};

inline Pen gPen;
inline Pen* const gCanvas = &gPen;

// --- small helpers ---
inline void card(int x, int y, int w, int h, uint16_t fill = C_CARD, uint16_t line = C_LINE) {
  gCanvas->fillRoundRect(x, y, w, h, 10, fill);
  gCanvas->drawRoundRect(x, y, w, h, 10, line);
}

inline void dot(int x, int y, uint16_t c) { gCanvas->fillCircle(x, y, 6, c); }

// Small WTW repeater icon (18 x 18, top-left x/y): a mast with radio waves on both sides
inline void repeaterIcon(int x, int y, uint16_t c) {
  int cx = x + 9, cy = y + 6;
  gCanvas->fillCircle(cx, cy, 2, c);
  gCanvas->fillRect(cx - 1, cy, 2, 12, c);
  gCanvas->drawLine(cx, cy + 5, cx - 4, y + 17, c);
  gCanvas->drawLine(cx, cy + 5, cx + 4, y + 17, c);
  for (int r = 5; r <= 8; r += 3) {
    gCanvas->fillArc(cx, cy, r, r + 1, 140, 220, c);   // left wave
    gCanvas->fillArc(cx, cy, r, r + 1, 320, 359, c);   // right wave (two parts: no wrap past 0 degrees)
    gCanvas->fillArc(cx, cy, r, r + 1, 0, 40, c);
  }
}

// A filled button with a centred label
inline void button(int x, int y, int w, int h, const char* label, uint16_t fill, uint16_t text = C_WHITE) {
  gCanvas->fillRoundRect(x, y, w, h, 10, fill);
  gCanvas->setTextDatum(textdatum_t::middle_center);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(text);
  gCanvas->drawString(label, x + w / 2, y + h / 2);
}

inline bool inside(int x, int y, int rx, int ry, int rw, int rh) {
  return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

// The UniversalMesh mark: six nodes on a ring around a centre node, all linked to it and to their neighbours
inline void drawMark(int cx, int cy, int r, uint16_t line, uint16_t node) {
  int px[6], py[6];
  for (int i = 0; i < 6; i++) {
    float a = (float)i * (float)M_PI / 3.0f - (float)M_PI / 2.0f;
    px[i] = cx + (int)(cosf(a) * r);
    py[i] = cy + (int)(sinf(a) * r);
  }
  for (int i = 0; i < 6; i++) {
    gCanvas->drawWideLine(cx, cy, px[i], py[i], 3, line);
    gCanvas->drawWideLine(px[i], py[i], px[(i + 1) % 6], py[(i + 1) % 6], 3, line);
  }
  for (int i = 0; i < 6; i++) gCanvas->fillCircle(px[i], py[i], r / 6, node);
  gCanvas->fillCircle(cx, cy, r / 4, node);
}

inline void shortMac(const uint8_t mac[6], char out[9]) {
  snprintf(out, 9, "%02X:%02X:%02X", mac[3], mac[4], mac[5]);
}

inline void ageText(uint32_t ms, char* out, size_t n) {
  uint32_t s = ms / 1000;
  if (s < 60) snprintf(out, n, "%lus", (unsigned long)s);
  else if (s < 3600) snprintf(out, n, "%lum", (unsigned long)(s / 60));
  else snprintf(out, n, "%luh", (unsigned long)(s / 3600));
}

// Up to maxLines lines of text that fit maxW pixels in the current font (words kept whole where possible)
inline int wrapText(const char* text, int maxW, char lines[][72], int maxLines) {
  int n = 0;
  const char* p = text;
  while (*p && n < maxLines) {
    while (*p == ' ') p++;
    int len = 0, lastSpace = -1;
    char buf[72];
    while (p[len] && len < 71) {
      buf[len] = p[len];
      buf[len + 1] = '\0';
      if (gCanvas->textWidth(buf) > maxW) break;
      if (p[len] == ' ') lastSpace = len;
      len++;
    }
    if (p[len] && lastSpace > 0) len = lastSpace;   // break at the last space
    if (len == 0) len = 1;
    memcpy(lines[n], p, len);
    lines[n][len] = '\0';
    if (n == maxLines - 1 && p[len]) {              // more than fits: end with dots
      size_t l = strlen(lines[n]);
      if (l > 3) strcpy(lines[n] + l - 3, "...");
    }
    n++;
    p += len;
  }
  return n;
}

// --- on-screen keyboard: 4 rows of 10 at the bottom ---
// digits (shift: punctuation), qwerty, asdf + backspace, shift + zxcvbnm + space + OK. Shift is one-shot.
constexpr char KEY_SHIFT = '\x01', KEY_BACK = '\b', KEY_OK = '\r';
inline const char* const KB_LOWER[KB_ROWS] = { "1234567890", "qwertyuiop", "asdfghjkl\b", "\x01zxcvbnm \r" };
inline const char* const KB_UPPER[KB_ROWS] = { "!?.,:;-'@/", "QWERTYUIOP", "ASDFGHJKL\b", "\x01ZXCVBNM \r" };

// The key under (x, y), 0 = none
inline char keyAt(int x, int y, bool shift) {
  int row = (y - KB_Y) / KB_KEY_H, col = x / KB_KEY_W;
  if (y < KB_Y || row >= KB_ROWS || col < 0 || col >= KB_COLS) return 0;
  return (shift ? KB_UPPER : KB_LOWER)[row][col];
}

inline void drawKeyboard(bool shift, bool okRed = false) {
  gCanvas->fillRect(0, KB_Y, W, KB_H, C_PAGE);
  gCanvas->setTextDatum(textdatum_t::middle_center);
  for (int r = 0; r < KB_ROWS; r++) {
    for (int c = 0; c < KB_COLS; c++) {
      char ch = (shift ? KB_UPPER : KB_LOWER)[r][c];
      char one[2] = { ch, 0 };
      const char* label = one;
      bool special = true;
      switch (ch) {
        case KEY_BACK:  label = "<-"; break;
        case KEY_OK:    label = "OK"; break;
        case ' ':       label = "space"; break;
        case KEY_SHIFT: label = shift ? "abc" : "ABC"; break;
        default:        special = false;
      }
      int x = c * KB_KEY_W, y = KB_Y + r * KB_KEY_H;
      uint16_t bg = (ch == KEY_OK) ? (okRed ? C_RED : C_ACCENT) : (ch == KEY_SHIFT && shift) ? C_ACCENT
                  : special ? C_LINE : C_CARD;
      gCanvas->fillRoundRect(x + 2, y + 3, KB_KEY_W - 4, KB_KEY_H - 6, 6, bg);
      gCanvas->setFont(special ? &fonts::FreeSans9pt7b : &fonts::FreeSans12pt7b);
      gCanvas->setTextColor(C_TEXT);
      gCanvas->drawString(label, x + KB_KEY_W / 2, y + KB_KEY_H / 2);
    }
  }
}

// A text field: the end of the text when it is longer than the field, a cursor when focused
inline void drawField(int x, int y, int w, int h, const char* text, const char* placeholder, bool focused) {
  gCanvas->fillRoundRect(x, y, w, h, 10, C_PAGE);
  gCanvas->drawRoundRect(x, y, w, h, 10, focused ? C_ACCENT : C_LINE);
  gCanvas->setTextDatum(textdatum_t::middle_left);
  gCanvas->setFont(&fonts::FreeSans12pt7b);
  int inner = w - 28;
  if (text && text[0]) {
    const char* t = text;
    while (*t && gCanvas->textWidth(t) > inner) t++;
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(t, x + 12, y + h / 2);
    if (focused) gCanvas->fillRect(x + 14 + gCanvas->textWidth(t), y + 12, 2, h - 24, C_ACCENT);
  } else {
    if (focused) gCanvas->fillRect(x + 12, y + 12, 2, h - 24, C_ACCENT);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    if (placeholder) gCanvas->drawString(placeholder, x + 20, y + h / 2);
  }
}

} // namespace umd1lui

#endif
#endif // UM_D1L_UI_H
