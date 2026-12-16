#include "UMD1LDisplay.h"

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
#include <Wire.h>
#include <esp_heap_caps.h>
#include "SenseCapD1L.h"
#include "UniversalMesh.h"
#include "WijkDirectory.h"
#include "ClientDirectory.h"
#if defined(UM_FEATURE_WEBCONFIG)
  #include "UMWebConfig.h"
#endif

#define LGFX_USE_V1
#include <LovyanGFX.hpp>      // drawing only: sprites and fonts
#include <esp_lcd_panel_rgb.h>
#include <esp_lcd_panel_ops.h>

// ---------------------------------------------------------------------------------------------------------
// Panel: ST7701, 480x480, 16-bit RGB on GPIO 15..0 (D0..D15), PCLK 21, DE 18, HSYNC 16, VSYNC 17, 8 MHz.
// Scanout: ESP-IDF's RGB driver with bounce buffers in internal RAM. The frame buffer stays in PSRAM, but the
// panel is fed from the bounce buffers, so a busy PSRAM (Wi-Fi, flash cache, drawing) no longer starves it:
// a direct PSRAM-to-LCD stream flickered on this board.
// Init commands: 9-bit SPI, bit-banged on the radio's SPI pins (SCK 41 / MOSI 48) with the panel's CS on
// expander bit 4, held LOW for the whole sequence. Command list from LovyanGFX's Panel_ST7701 (FreeBSD
// licence, lovyan03). The panel is mounted turned 180 degrees: paint() turns each strip.
// ---------------------------------------------------------------------------------------------------------
namespace {

esp_lcd_panel_handle_t gLcd = nullptr;

void swspi9(uint16_t v) {
  for (uint16_t mask = 0x100; mask; mask >>= 1) {
    digitalWrite(umd1l::LORA_SCK, LOW);
    digitalWrite(umd1l::LORA_MOSI, (v & mask) ? HIGH : LOW);
    digitalWrite(umd1l::LORA_SCK, HIGH);
  }
}
void lcdCmd(uint8_t c) { swspi9(c); }
void lcdData(uint8_t d) { swspi9(0x100 | d); }

// cmd, count (0x80 = a delay in ms follows the data), data...; 0xFF 0xFF ends
const uint8_t ST7701_INIT[] = {
  0xFF, 5, 0x77, 0x01, 0x00, 0x00, 0x10,             // Command2 BK0
  0xC0, 2, 0x3D, 0x00,                               // LNSET: 480 lines
  0xC3, 3, 0x0D, 0x10, 0x08,                         // RGBCTRL: DE high idle, HSYNC/VSYNC active low
  0xC1, 2, 0x0D, 0x02,
  0xC2, 2, 0x31, 0x05,
  0xCD, 1, 0x08,
  0xB0, 16, 0x00, 0x11, 0x18, 0x0E, 0x11, 0x06, 0x07, 0x08, 0x07, 0x22, 0x04, 0x12, 0x0F, 0xAA, 0x31, 0x18,
  0xB1, 16, 0x00, 0x11, 0x19, 0x0E, 0x12, 0x07, 0x08, 0x08, 0x08, 0x22, 0x04, 0x11, 0x11, 0xA9, 0x32, 0x18,
  0xFF, 5, 0x77, 0x01, 0x00, 0x00, 0x11,             // Command2 BK1
  0xB0, 1, 0x60, 0xB1, 1, 0x32, 0xB2, 1, 0x07, 0xB3, 1, 0x80, 0xB5, 1, 0x49,
  0xB7, 1, 0x85, 0xB8, 1, 0x21, 0xC1, 1, 0x78, 0xC2, 1, 0x78,
  0xE0, 3, 0x00, 0x1B, 0x02,
  0xE1, 11, 0x08, 0xA0, 0x00, 0x00, 0x07, 0xA0, 0x00, 0x00, 0x00, 0x44, 0x44,
  0xE2, 12, 0x11, 0x11, 0x44, 0x44, 0xED, 0xA0, 0x00, 0x00, 0xEC, 0xA0, 0x00, 0x00,
  0xE3, 4, 0x00, 0x00, 0x11, 0x11,
  0xE4, 2, 0x44, 0x44,
  0xE5, 16, 0x0A, 0xE9, 0xD8, 0xA0, 0x0C, 0xEB, 0xD8, 0xA0, 0x0E, 0xED, 0xD8, 0xA0, 0x10, 0xEF, 0xD8, 0xA0,
  0xE6, 4, 0x00, 0x00, 0x11, 0x11,
  0xE7, 2, 0x44, 0x44,
  0xE8, 16, 0x09, 0xE8, 0xD8, 0xA0, 0x0B, 0xEA, 0xD8, 0xA0, 0x0D, 0xEC, 0xD8, 0xA0, 0x0F, 0xEE, 0xD8, 0xA0,
  0xEB, 7, 0x02, 0x00, 0xE4, 0xE4, 0x88, 0x00, 0x40,
  0xEC, 2, 0x3C, 0x00,
  0xED, 16, 0xAB, 0x89, 0x76, 0x54, 0x02, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x20, 0x45, 0x67, 0x98, 0xBA,
  0xFF, 5, 0x77, 0x01, 0x00, 0x00, 0x13,             // Command2 BK3
  0xE5, 1, 0xE4,
  0xFF, 5, 0x77, 0x01, 0x00, 0x00, 0x00,             // Command2 off
  0x21, 0,                                           // inversion on (IPS)
  0x3A, 1, 0x60,                                     // RGB666 interface (16 lines wired)
  0x11, 0x80, 120,                                   // sleep out
  0x29, 0,                                           // display on
  0xFF, 0xFF,
};

void st7701Init() {
  pinMode(umd1l::LORA_SCK, OUTPUT);
  pinMode(umd1l::LORA_MOSI, OUTPUT);
  digitalWrite(umd1l::LORA_SCK, LOW);
  digitalWrite(umd1l::LORA_MOSI, LOW);
  umd1l::expanderMode(umd1l::TFT_CS_BIT, true);
  umd1l::expanderWrite(umd1l::TFT_CS_BIT, false);   // CS low for the whole sequence
  const uint8_t* p = ST7701_INIT;
  while (!(p[0] == 0xFF && p[1] == 0xFF)) {
    uint8_t cmd = *p++, n = *p++;
    bool wait = n & 0x80;
    n &= 0x7F;
    lcdCmd(cmd);
    while (n--) lcdData(*p++);
    if (wait) delay(*p++);
  }
  umd1l::expanderWrite(umd1l::TFT_CS_BIT, true);
  // SCK/MOSI were plain GPIOs here: LoRaTransport::begin() (after this) gives them to the SPI bus.
}

bool rgbBegin() {
  esp_lcd_rgb_panel_config_t c = {};
  c.clk_src = LCD_CLK_SRC_DEFAULT;
  c.timings.pclk_hz = 8 * 1000 * 1000;
  c.timings.h_res = 480;
  c.timings.v_res = 480;
  c.timings.hsync_pulse_width = 8;
  c.timings.hsync_back_porch = 50;
  c.timings.hsync_front_porch = 10;
  c.timings.vsync_pulse_width = 8;
  c.timings.vsync_back_porch = 20;
  c.timings.vsync_front_porch = 10;
  c.timings.flags.hsync_idle_low = 1;
  c.timings.flags.vsync_idle_low = 1;
  c.timings.flags.de_idle_high = 1;
  c.timings.flags.pclk_active_neg = 0;
  c.timings.flags.pclk_idle_high = 0;
  c.data_width = 16;
  c.bits_per_pixel = 16;
  c.num_fbs = 1;
  c.bounce_buffer_size_px = 480 * 10;   // two of these in internal RAM; 480*480 is a multiple
  c.dma_burst_size = 64;
  c.hsync_gpio_num = 16;
  c.vsync_gpio_num = 17;
  c.de_gpio_num = 18;
  c.pclk_gpio_num = 21;
  c.disp_gpio_num = -1;
  static const int data[16] = { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
  for (int i = 0; i < 16; i++) c.data_gpio_nums[i] = data[i];
  c.flags.fb_in_psram = 1;
  if (esp_lcd_new_rgb_panel(&c, &gLcd) != ESP_OK) return false;
  if (esp_lcd_panel_reset(gLcd) != ESP_OK) return false;
  return esp_lcd_panel_init(gLcd) == ESP_OK;
}

constexpr int W = 480, H = 480;
constexpr int BAND_H = 48, BANDS = H / BAND_H;

// Frames are drawn strip by strip into one 480x48 sprite in internal RAM; a strip goes to the panel only
// when its checksum changed. The RGB panel streams its frame buffer out of PSRAM all the time, and heavy
// PSRAM traffic from the CPU (a full-screen canvas) starves that stream: the picture flickers.
// Pen forwards the drawing calls to the strip, with y moved by the strip's top.
struct Pen {
  LGFX_Sprite* s = nullptr;
  int oy = 0;   // top of the strip being drawn

  void fillScreen(uint16_t c) { s->fillScreen(c); }
  void fillRect(int x, int y, int w, int h, uint16_t c) { s->fillRect(x, y - oy, w, h, c); }
  void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) { s->fillRoundRect(x, y - oy, w, h, r, c); }
  void drawRoundRect(int x, int y, int w, int h, int r, uint16_t c) { s->drawRoundRect(x, y - oy, w, h, r, c); }
  void drawFastHLine(int x, int y, int w, uint16_t c) { s->drawFastHLine(x, y - oy, w, c); }
  void fillCircle(int x, int y, int r, uint16_t c) { s->fillCircle(x, y - oy, r, c); }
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

LGFX_Sprite* gStrip = nullptr;   // 480x48 RGB565 (LovyanGFX byte order), internal RAM
uint16_t*    gOut   = nullptr;   // the same strip turned 180 degrees in native RGB565, for the panel
Pen          gPen;
Pen* const   gCanvas = &gPen;
uint32_t     gBandHash[BANDS];   // what each strip on the panel shows now
constexpr int HEADER_H = 76;
constexpr int TABS_H = 64;
constexpr uint8_t TOUCH_ADDR = 0x48;

// Chat page
constexpr int TO_ROW_H = 52;            // "To: ..." row (keyboard closed)
constexpr int INPUT_H = 56;             // text field + Send
constexpr int KB_ROWS = 4, KB_COLS = 10, KB_KEY_W = 480 / 10, KB_KEY_H = 50;
constexpr int KB_H = KB_ROWS * KB_KEY_H, KB_Y = 480 - KB_H;
constexpr int PICK_ROW_H = 50;

// 4 rows of 10: digits (shift: punctuation), qwerty, asdf + backspace, shift + zxcvbnm + space + OK.
// Shift is one-shot.
const char* const KB_LOWER[KB_ROWS] = { "1234567890", "qwertyuiop", "asdfghjkl\b", "\x01zxcvbnm \r" };
const char* const KB_UPPER[KB_ROWS] = { "!?.,:;-'@/", "QWERTYUIOP", "ASDFGHJKL\b", "\x01ZXCVBNM \r" };

// Colours (dark theme)
constexpr uint16_t rgb(uint32_t c) {
  return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
}
const uint16_t C_PAGE   = rgb(0x0D1117);
const uint16_t C_CARD   = rgb(0x161B22);
const uint16_t C_LINE   = rgb(0x30363D);
const uint16_t C_TEXT   = rgb(0xE6EDF3);
const uint16_t C_SOFT   = rgb(0x8B949E);
const uint16_t C_ACCENT = rgb(0x2F81F7);
const uint16_t C_GREEN  = rgb(0x3FB950);
const uint16_t C_ORANGE = rgb(0xD29922);
const uint16_t C_RED    = rgb(0xF85149);

void card(int x, int y, int w, int h) {
  gCanvas->fillRoundRect(x, y, w, h, 10, C_CARD);
  gCanvas->drawRoundRect(x, y, w, h, 10, C_LINE);
}

void dot(int x, int y, uint16_t c) { gCanvas->fillCircle(x, y, 6, c); }

// The UniversalMesh mark: six nodes on a ring around a centre node, all linked to it and to their neighbours
void drawMark(int cx, int cy, int r, uint16_t line, uint16_t node) {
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

void shortMac(const uint8_t mac[6], char out[9]) {
  snprintf(out, 9, "%02X:%02X:%02X", mac[3], mac[4], mac[5]);
}

void ageText(uint32_t ms, char* out, size_t n) {
  uint32_t s = ms / 1000;
  if (s < 60) snprintf(out, n, "%lus", (unsigned long)s);
  else if (s < 3600) snprintf(out, n, "%lum", (unsigned long)(s / 60));
  else snprintf(out, n, "%luh", (unsigned long)(s / 3600));
}

} // namespace

// ---------------------------------------------------------------------------------------------------------

UMD1LDisplay::UMD1LDisplay()
  : _mesh(nullptr), _chatLog(nullptr), _chatSend(nullptr), _ok(false), _on(false), _splash(false), _splashMs(0), _wakeMs(0),
    _lastDrawMs(0), _lastHash(0), _last112(0), _page(PAGE_STATUS), _btnWasDown(false),
    _touchOk(false), _touchDown(false), _swallowTouch(false), _touchX(0), _touchY(0), _lastTouchPollMs(0),
    _y0(HEADER_H), _kbOpen(false), _shift(false), _pickerOpen(false), _unread(false), _lastChatId(0),
    _inputLen(0), _noticeMs(0) {
  _input[0] = '\0';
  _notice[0] = '\0';
  memset(&_target, 0, sizeof _target);
  memset(_target.client, 0xFF, 6);
  strncpy(_target.label, "This Wijk (local)", sizeof _target.label - 1);
}

void UMD1LDisplay::backlight(uint8_t level) {
  static bool attached = false;
  if (!attached) {
    ledcAttach(umd1l::TFT_BACKLIGHT, 5000, 8);
    attached = true;
  }
  ledcWrite(umd1l::TFT_BACKLIGHT, level);
}

bool UMD1LDisplay::begin() {
  umd1l::begin();   // I2C + expander (also keeps the panel's CS high until now)

  st7701Init();
  if (!rgbBegin()) {
    UM_DEBUG_PRINTLN("[D1L] Display: RGB panel start failed");
    return false;
  }

  gStrip = new LGFX_Sprite();
  gStrip->setPsram(false);
  gStrip->setColorDepth(16);
  gOut = (uint16_t*)heap_caps_malloc(W * BAND_H * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!gStrip->createSprite(W, BAND_H) || !gOut) {
    UM_DEBUG_PRINTLN("[D1L] Display: no RAM for the 480x48 strips");
    return false;
  }
  gPen.s = gStrip;
  memset(gBandHash, 0, sizeof gBandHash);   // the first frame sends every strip

  pinMode(umd1l::USER_BUTTON, INPUT_PULLUP);
  umd1l::i2cLock();
  Wire.beginTransmission(TOUCH_ADDR);
  _touchOk = Wire.endTransmission() == 0;
  umd1l::i2cUnlock();

  _ok = true;
  _on = true;
  _wakeMs = millis();
  _splash = true;
  _splashMs = millis();
  paint(nullptr);
  backlight(UM_D1L_BRIGHTNESS);
  UM_DEBUG_PRINTF("[D1L] Display: ST7701 480x480 ok (bounce buffers), touch %s, internal RAM free %u\n",
                  _touchOk ? "ok" : "NOT ANSWERING", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  return true;
}

// Draw the frame strip by strip (nullptr = the boot screen); send a strip only when it changed
void UMD1LDisplay::paint(const UMDisplayState* s) {
  for (int b = 0; b < BANDS; b++) {
    gPen.oy = b * BAND_H;
    gStrip->clearClipRect();
    if (s) drawFrame(*s);
    else drawSplash();
    const uint32_t* px = (const uint32_t*)gStrip->getBuffer();
    uint32_t h = 2166136261u;
    for (int i = 0; i < W * BAND_H / 2; i++) h = (h ^ px[i]) * 16777619u;
    if (h == gBandHash[b]) continue;
    gBandHash[b] = h;
    // turned 180 degrees (the panel is mounted upside down) and from LovyanGFX's byte order to native
    const uint16_t* in = (const uint16_t*)gStrip->getBuffer();
    const int n = W * BAND_H;
    for (int i = 0; i < n; i++) gOut[n - 1 - i] = __builtin_bswap16(in[i]);
    int top = H - (b + 1) * BAND_H;
    esp_lcd_panel_draw_bitmap(gLcd, 0, top, W, top + BAND_H, gOut);
  }
}

void UMD1LDisplay::setPower(bool on) {
  if (!_ok || on == _on) return;
  _on = on;
  backlight(on ? UM_D1L_BRIGHTNESS : 0);
  if (on) _lastHash = 0;   // draw again
}

void UMD1LDisplay::wake() {
  _wakeMs = millis();
  setPower(true);
}

// ---------------------------------------------------------------------------------------------------------
// Input: FT6336 touch (polled every 30 ms) and the user button
// ---------------------------------------------------------------------------------------------------------

bool UMD1LDisplay::readTouch(int16_t& x, int16_t& y) {
  umd1l::i2cLock();
  bool got = false;
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(0x02);
  if (Wire.endTransmission(false) == 0 && Wire.requestFrom((int)TOUCH_ADDR, 5) == 5) {
    uint8_t n = Wire.read() & 0x0F, xh = Wire.read(), xl = Wire.read(), yh = Wire.read(), yl = Wire.read();
    if (n >= 1 && n <= 2) {
      // the touch frame is turned 180 degrees against the screen
      x = W - 1 - (((xh & 0x0F) << 8) | xl);
      y = H - 1 - (((yh & 0x0F) << 8) | yl);
      x = constrain(x, 0, W - 1);
      y = constrain(y, 0, H - 1);
      got = true;
    }
  }
  umd1l::i2cUnlock();
  return got;
}

void UMD1LDisplay::pollInput(uint32_t now) {
  // Button: wakes a dark screen, else next page
  bool down = digitalRead(umd1l::USER_BUTTON) == LOW;
  if (down && !_btnWasDown) {
    if (!_on) wake();
    else {
      _wakeMs = now;
      if (_kbOpen || _pickerOpen) {          // back: close the keyboard or the picker
        _kbOpen = false;
        _pickerOpen = false;
      } else {
        _page = (_page + 1) % PAGE_COUNT;
        if (_page == PAGE_CHAT) _unread = false;
      }
      _lastHash = 0;
    }
  }
  _btnWasDown = down;

  if (!_touchOk || now - _lastTouchPollMs < 30) return;
  _lastTouchPollMs = now;
  int16_t x, y;
  bool touching = readTouch(x, y);
  if (touching && !_touchDown) {          // finger down
    _touchDown = true;
    _touchX = x;
    _touchY = y;
    _swallowTouch = !_on;                 // a touch on a dark screen only wakes it
    wake();
  } else if (!touching && _touchDown) {   // finger up: a tap where it went down
    _touchDown = false;
    if (!_swallowTouch) onTap(_touchX, _touchY);
  }
}

void UMD1LDisplay::onTap(int x, int y) {
  _lastHash = 0;
  if (_page == PAGE_CHAT && _kbOpen) {          // no tabs while typing
    if (y >= KB_Y) keyTap(x, y);
    else chatTap(x, y);
    return;
  }
  if (y >= H - TABS_H) {
    _pickerOpen = false;
    _page = (uint8_t)(x * PAGE_COUNT / W);
    if (_page == PAGE_CHAT) _unread = false;
    return;
  }
  if (_page == PAGE_CHAT) chatTap(x, y);
}

// ---------------------------------------------------------------------------------------------------------
// Chat
// ---------------------------------------------------------------------------------------------------------

// Who a message can go to: this Wijk, each Wijk heard (all of it), each client registered here
int UMD1LDisplay::buildTargets(Target* out, int max) const {
  int n = 0;
  char mac[9];
  Target& local = out[n++];
  memset(local.wijk, 0, 6);
  memset(local.client, 0xFF, 6);
  snprintf(local.label, sizeof local.label, "This Wijk (local)");
  if (!_mesh) return n;
  const WijkDirectory& wd = _mesh->wijkDirectory();
  for (size_t i = 0; i < wd.count() && n < max; i++) {
    const UMWijkEntry* e = wd.at(i);
    if (!e || !e->valid) continue;
    Target& t = out[n++];
    memcpy(t.wijk, e->wijkMac, 6);
    memset(t.client, 0xFF, 6);
    shortMac(e->wijkMac, mac);
    snprintf(t.label, sizeof t.label, "Wijk %s (%s)", e->wijkName[0] ? e->wijkName : mac, mac);
  }
  const ClientDirectory& cd = _mesh->clientDirectory();
  for (size_t i = 0; i < cd.count() && n < max; i++) {
    const UMClientEntry* c = cd.at(i);
    if (!c || !c->valid) continue;
    Target& t = out[n++];
    memset(t.wijk, 0, 6);
    memcpy(t.client, c->clientMac, 6);
    shortMac(c->clientMac, mac);
    snprintf(t.label, sizeof t.label, "%s (%s) here", c->nodeName[0] ? c->nodeName : "Client", mac);
  }
  return n;
}

void UMD1LDisplay::chatTap(int x, int y) {
  int y1 = H - TABS_H;
  if (_pickerOpen) {
    Target list[MAX_TARGETS];
    int n = buildTargets(list, MAX_TARGETS);
    int row = (y - (_y0 + 44)) / PICK_ROW_H;
    if (y >= _y0 + 44 && row >= 0 && row < n) _target = list[row];
    _pickerOpen = false;                       // a tap anywhere else cancels
    return;
  }
  int inputTop = _kbOpen ? KB_Y - INPUT_H : y1 - INPUT_H;
  if (y >= inputTop && y < inputTop + INPUT_H) {
    if (x >= W - 100) sendInput();             // Send
    else _kbOpen = true;                       // the text field
    return;
  }
  if (_kbOpen) {                               // a tap above the field closes the keyboard
    _kbOpen = false;
    return;
  }
  if (y >= _y0 && y < _y0 + TO_ROW_H) _pickerOpen = true;
}

void UMD1LDisplay::keyTap(int x, int y) {
  int row = (y - KB_Y) / KB_KEY_H, col = x / KB_KEY_W;
  if (row < 0 || row >= KB_ROWS || col < 0 || col >= KB_COLS) return;
  char c = (_shift ? KB_UPPER : KB_LOWER)[row][col];
  if (c == '\x01') { _shift = !_shift; return; }
  if (c == '\r') { sendInput(); return; }
  if (c == '\b') {
    if (_inputLen > 0) _input[--_inputLen] = '\0';
    return;
  }
  if (_inputLen < INPUT_MAX) {
    _input[_inputLen++] = c;
    _input[_inputLen] = '\0';
  }
  _shift = false;
}

void UMD1LDisplay::sendInput() {
  if (_inputLen == 0) {
    _kbOpen = true;
    return;
  }
  bool ok = _chatSend ? _chatSend(_target.wijk, _target.client, _input) : false;
  snprintf(_notice, sizeof _notice, ok ? "Sent" : "Not sent");
  _noticeMs = millis();
  if (ok) {
    _inputLen = 0;
    _input[0] = '\0';
    _kbOpen = false;
  }
}

// ---------------------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------------------

void UMD1LDisplay::drawSplash() {
  gCanvas->fillScreen(C_PAGE);
  drawMark(W / 2, 170, 80, C_ACCENT, C_TEXT);
  gCanvas->setTextDatum(textdatum_t::middle_center);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->setFont(&fonts::FreeSansBold24pt7b);
  gCanvas->drawString("UniversalMesh", W / 2, 310);
  gCanvas->setFont(&fonts::FreeSans12pt7b);
  gCanvas->setTextColor(C_SOFT);
  gCanvas->drawString("v" UM_VERSION, W / 2, 360);
  gCanvas->drawString("WTW Gateway - SenseCAP Indicator D1L", W / 2, 395);
  gCanvas->setTextColor(C_ACCENT);
  gCanvas->drawString("starting...", W / 2, 440);
}

void UMD1LDisplay::drawHeader(const UMDisplayState& s) {
  gCanvas->fillRect(0, 0, W, HEADER_H, C_CARD);
  gCanvas->drawFastHLine(0, HEADER_H - 1, W, C_LINE);
  drawMark(36, HEADER_H / 2, 20, C_ACCENT, C_TEXT);

  const char* name = (_mesh && _mesh->nodeName()[0]) ? _mesh->nodeName() : "Wijk";
  gCanvas->setTextDatum(textdatum_t::top_left);
  gCanvas->setFont(&fonts::FreeSansBold18pt7b);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->drawString(name, 72, 8);
  gCanvas->setFont(&fonts::FreeSans9pt7b);
  gCanvas->setTextColor(C_SOFT);
  char line[48];
  snprintf(line, sizeof line, "Wijk %s  -  channel %s", s.wijkIdStr ? s.wijkIdStr : "?",
           s.channelName ? s.channelName : "?");
  gCanvas->drawString(line, 72, 48);

  // role pill
  const char* role = s.role ? s.role : "";
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  int tw = gCanvas->textWidth(role) + 24;
  gCanvas->fillRoundRect(W - tw - 12, 20, tw, 36, 18, C_ACCENT);
  gCanvas->setTextColor(TFT_WHITE);
  gCanvas->setTextDatum(textdatum_t::middle_center);
  gCanvas->drawString(role, W - 12 - tw / 2, 38);
}

void UMD1LDisplay::drawStatusPage(const UMDisplayState& s, int y0, int y1) {
  (void)y1;
  char buf[48];
  int y = y0 + 12;

  // Links: Wi-Fi, MQTT, LoRa
  const int lw = 148, lh = 92, gap = 8, x0 = 12;
  struct Link { const char* title; const char* value; const char* sub; uint16_t colour; };
  char wifiSub[24], loraSub[24];
  snprintf(wifiSub, sizeof wifiSub, "channel %u", (unsigned)s.wifiChannel);
  int16_t rssi = _mesh ? _mesh->stats().lastLoRaRssi : 0;
  if (rssi != 0) snprintf(loraSub, sizeof loraSub, "last %d dBm", rssi);
  else snprintf(loraSub, sizeof loraSub, "nothing heard");
  Link links[3] = {
    { "Wi-Fi", s.wifiConnected ? (s.ipStr ? s.ipStr : "") : "offline", s.wifiConnected ? wifiSub : "",
      s.wifiConnected ? C_GREEN : C_RED },
    { "MQTT", s.mqttConnected ? "connected" : "offline", "", s.mqttConnected ? C_GREEN : C_ORANGE },
    { "LoRa", s.loraBand == 1 ? "433 MHz" : s.loraBand == 2 ? "868 MHz" : "off", loraSub,
      s.loraBand ? C_GREEN : C_SOFT },
  };
  for (int i = 0; i < 3; i++) {
    int x = x0 + i * (lw + gap);
    card(x, y, lw, lh);
    dot(x + 18, y + 22, links[i].colour);
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(links[i].title, x + 32, y + 12);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(links[i].value, x + 12, y + 40);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(links[i].sub, x + 12, y + 64);
  }
  y += lh + 12;

  // Counters
  size_t wijks = _mesh ? _mesh->wijkDirectory().count() : 0;
  struct Count { const char* title; uint32_t value; };
  Count counts[6] = {
    { "Clients", s.clientCount }, { "Wijks heard", (uint32_t)wijks }, { "Fwd LoRa", s.fwdLoRaCount },
    { "RX", s.rxCount },          { "TX", s.txCount },                { "Fwd mesh", s.fwdMeshCount },
  };
  const int cw = 148, ch = 76;
  for (int i = 0; i < 6; i++) {
    int x = x0 + (i % 3) * (cw + gap);
    int yy = y + (i / 3) * (ch + gap);
    card(x, yy, cw, ch);
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(counts[i].title, x + 12, yy + 10);
    gCanvas->setFont(&fonts::FreeSansBold18pt7b);
    gCanvas->setTextColor(C_TEXT);
    snprintf(buf, sizeof buf, "%lu", (unsigned long)counts[i].value);
    gCanvas->drawString(buf, x + 12, yy + 34);
  }
  y += 2 * ch + gap + 12;

  // Last event
  int eh = (H - TABS_H - 12) - y;
  if (eh > 40) {
    card(x0, y, W - 2 * x0, eh);
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString("Last", x0 + 12, y + 10);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(C_TEXT);
    gCanvas->setClipRect(x0 + 12, y + 32, W - 2 * x0 - 24, eh - 40);
    gCanvas->setCursor(x0 + 12, y + 34);
    gCanvas->setTextWrap(true, false);
    gCanvas->print((s.lastEvent && s.lastEvent[0]) ? s.lastEvent : "-");
    gCanvas->setTextWrap(false, false);
    gCanvas->clearClipRect();
  }
}

void UMD1LDisplay::drawWijksPage(int y0, int y1) {
  const int x0 = 12, rowH = 52;
  int y = y0 + 12;
  gCanvas->setTextDatum(textdatum_t::top_left);
  gCanvas->setFont(&fonts::FreeSans9pt7b);
  gCanvas->setTextColor(C_SOFT);
  gCanvas->drawString("Wijk", x0 + 12, y);
  gCanvas->drawString("hops", 270, y);
  gCanvas->drawString("RSSI", 330, y);
  gCanvas->drawString("seen", 410, y);
  y += 26;

  size_t n = _mesh ? _mesh->wijkDirectory().count() : 0;
  if (n == 0) {
    card(x0, y, W - 2 * x0, 80);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->drawString("No other Wijks heard yet", W / 2, y + 40);
    return;
  }

  uint32_t now = millis();
  char buf[32], mac[9];
  for (size_t i = 0; i < n && y + rowH <= y1 - 8; i++) {
    const UMWijkEntry* e = _mesh->wijkDirectory().at(i);
    if (!e || !e->valid) continue;
    card(x0, y, W - 2 * x0, rowH - 6);
    shortMac(e->wijkMac, mac);
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(e->wijkName[0] ? e->wijkName : mac, x0 + 12, y + 5);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    snprintf(buf, sizeof buf, "%s  -  %u clients", mac, (unsigned)e->clientCount);
    gCanvas->drawString(buf, x0 + 12, y + 25);

    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(e->hops <= 1 ? C_GREEN : C_ORANGE);
    snprintf(buf, sizeof buf, "%u", (unsigned)e->hops);
    gCanvas->drawString(buf, 280, y + 14);
    gCanvas->setTextColor(C_TEXT);
    if (e->rssi != 0) snprintf(buf, sizeof buf, "%d", e->rssi);
    else snprintf(buf, sizeof buf, "-");
    gCanvas->drawString(buf, 330, y + 14);
    ageText(now - e->lastSeenMs, buf, sizeof buf);
    gCanvas->drawString(buf, 410, y + 14);
    y += rowH;
  }
}

void UMD1LDisplay::drawSetupPage(const UMDisplayState& s, int y0, int y1) {
  (void)y1;
  int y = y0 + 24;
  card(12, y, W - 24, 300);
  gCanvas->setTextDatum(textdatum_t::top_center);
  gCanvas->setFont(&fonts::FreeSansBold18pt7b);
  gCanvas->setTextColor(C_ORANGE);
  gCanvas->drawString("Setup mode", W / 2, y + 20);
  gCanvas->setFont(&fonts::FreeSans12pt7b);
  gCanvas->setTextColor(C_SOFT);
  gCanvas->drawString("Connect to the Wi-Fi network", W / 2, y + 80);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->drawString(s.apSsid ? s.apSsid : "UniversalMesh", W / 2, y + 112);
  gCanvas->setFont(&fonts::FreeSans12pt7b);
  gCanvas->setTextColor(C_SOFT);
  gCanvas->drawString("and open", W / 2, y + 160);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(C_ACCENT);
  gCanvas->drawString("http://192.168.4.1", W / 2, y + 192);
  if (s.apRemainSec > 0) {
    char buf[32];
    snprintf(buf, sizeof buf, "closes in %u s", (unsigned)s.apRemainSec);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(buf, W / 2, y + 250);
  }
}

// Up to maxLines lines of text that fit maxW pixels in the current font (words kept whole where possible)
static int wrapText(const char* text, int maxW, char lines[][72], int maxLines) {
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

void UMD1LDisplay::drawChatPage(int y0, int y1) {
  const int x0 = 12;
  int inputTop = _kbOpen ? KB_Y - INPUT_H : y1 - INPUT_H;
  int msgTop = _kbOpen ? y0 : y0 + TO_ROW_H;

  // "To:" row (opens the picker)
  if (!_kbOpen) {
    card(x0, y0 + 6, W - 2 * x0, TO_ROW_H - 10);
    gCanvas->setTextDatum(textdatum_t::middle_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString("To", x0 + 14, y0 + TO_ROW_H / 2 + 1);
    gCanvas->setFont(&fonts::FreeSansBold12pt7b);
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(_target.label, x0 + 50, y0 + TO_ROW_H / 2 + 1);
    gCanvas->setTextDatum(textdatum_t::middle_right);
    gCanvas->setTextColor(C_ACCENT);
    gCanvas->drawString("change", W - x0 - 14, y0 + TO_ROW_H / 2 + 1);
  }

  // Messages, newest at the bottom
  gCanvas->setClipRect(0, msgTop, W, inputTop - msgTop);
  size_t count = 0;
#if defined(UM_FEATURE_WEBCONFIG)
  count = _chatLog ? _chatLog->chatCount() : 0;
#endif
  if (count == 0) {
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString("No messages yet", W / 2, (msgTop + inputTop) / 2);
  }
#if defined(UM_FEATURE_WEBCONFIG)
  int y = inputTop - 8;
  uint32_t nowSec = millis() / 1000UL;
  for (size_t k = count; k-- > 0 && y > msgTop;) {
    const UMChatMessage* m = _chatLog->chatAt(k);
    if (!m) continue;
    char lines[4][72];
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    int n = wrapText(m->text, 330, lines, 4);
    int textW = 0;
    for (int i = 0; i < n; i++) textW = max(textW, (int)gCanvas->textWidth(lines[i]));

    char meta[64], age[8], who[24];
    ageText((nowSec - m->uptimeSec) * 1000UL, age, sizeof age);
    if (m->outgoing) {
      snprintf(meta, sizeof meta, "you  -  %s", age);
    } else {
      // sender: the name of its Wijk if known, else the end of its MAC
      const char* sm = m->sender;
      size_t sl = strlen(sm);
      snprintf(who, sizeof who, "%s", sl > 8 ? sm + sl - 8 : sm);
      const char* wijkName = nullptr;
      uint8_t ow[6];
      if (_mesh && m->originWijk[0] && umParseMacString(m->originWijk, ow)) {
        const UMWijkEntry* e = _mesh->wijkDirectory().find(ow);
        if (e && e->wijkName[0]) wijkName = e->wijkName;
      }
      if (wijkName) snprintf(meta, sizeof meta, "%s  -  %s  -  %s", who, wijkName, age);
      else snprintf(meta, sizeof meta, "%s  -  %s", who, age);
    }
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    textW = max(textW, (int)gCanvas->textWidth(meta));

    int bw = textW + 28, bh = 30 + n * 26;
    int bx = m->outgoing ? W - x0 - bw : x0;
    int by = y - bh;
    uint16_t bg = m->emergency112 ? C_RED : m->outgoing ? C_ACCENT : C_CARD;
    gCanvas->fillRoundRect(bx, by, bw, bh, 12, bg);
    if (!m->outgoing && !m->emergency112) gCanvas->drawRoundRect(bx, by, bw, bh, 12, C_LINE);
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setTextColor(m->outgoing || m->emergency112 ? rgb(0xDCE8FF) : C_SOFT);
    gCanvas->drawString(meta, bx + 14, by + 8);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(m->outgoing || m->emergency112 ? TFT_WHITE : C_TEXT);
    for (int i = 0; i < n; i++) gCanvas->drawString(lines[i], bx + 14, by + 30 + i * 26);
    y = by - 8;
  }
#endif
  gCanvas->clearClipRect();

  // Text field + Send
  gCanvas->fillRect(0, inputTop, W, INPUT_H, C_CARD);
  gCanvas->drawFastHLine(0, inputTop, W, C_LINE);
  gCanvas->fillRoundRect(x0, inputTop + 8, W - 2 * x0 - 100, INPUT_H - 16, 10, C_PAGE);
  gCanvas->drawRoundRect(x0, inputTop + 8, W - 2 * x0 - 100, INPUT_H - 16, 10, _kbOpen ? C_ACCENT : C_LINE);
  gCanvas->setTextDatum(textdatum_t::middle_left);
  gCanvas->setFont(&fonts::FreeSans12pt7b);
  int fieldW = W - 2 * x0 - 100 - 24;
  bool showNotice = _notice[0] && millis() - _noticeMs < 2500;
  if (_inputLen) {
    // the end of the text when it is longer than the field
    const char* t = _input;
    while (*t && gCanvas->textWidth(t) > fieldW - 12) t++;
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(t, x0 + 12, inputTop + INPUT_H / 2);
    if (_kbOpen) {
      int cx = x0 + 12 + gCanvas->textWidth(t) + 2;
      gCanvas->fillRect(cx, inputTop + 18, 2, INPUT_H - 36, C_ACCENT);
    }
  } else {
    gCanvas->setTextColor(showNotice ? C_GREEN : C_SOFT);
    if (showNotice) gCanvas->drawString(_notice, x0 + 12, inputTop + INPUT_H / 2);
    else if (_kbOpen) {
      char ph[64];
      snprintf(ph, sizeof ph, "To %s", _target.label);
      gCanvas->setFont(&fonts::FreeSans9pt7b);
      gCanvas->drawString(ph, x0 + 12, inputTop + INPUT_H / 2);
    } else gCanvas->drawString("Type a message", x0 + 12, inputTop + INPUT_H / 2);
  }
  gCanvas->fillRoundRect(W - x0 - 88, inputTop + 8, 88, INPUT_H - 16, 10, _inputLen ? C_ACCENT : C_LINE);
  gCanvas->setTextDatum(textdatum_t::middle_center);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(TFT_WHITE);
  gCanvas->drawString("Send", W - x0 - 44, inputTop + INPUT_H / 2);
}

void UMD1LDisplay::drawPicker(int y0, int y1) {
  gCanvas->fillRect(0, y0, W, y1 - y0, C_PAGE);
  gCanvas->setTextDatum(textdatum_t::top_left);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->drawString("Send to", 24, y0 + 12);
  Target list[MAX_TARGETS];
  int n = buildTargets(list, MAX_TARGETS);
  int y = y0 + 44;
  for (int i = 0; i < n && y + PICK_ROW_H <= y1; i++, y += PICK_ROW_H) {
    bool sel = memcmp(list[i].wijk, _target.wijk, 6) == 0 && memcmp(list[i].client, _target.client, 6) == 0;
    gCanvas->fillRoundRect(12, y + 3, W - 24, PICK_ROW_H - 6, 10, sel ? C_ACCENT : C_CARD);
    gCanvas->setTextDatum(textdatum_t::middle_left);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(sel ? TFT_WHITE : C_TEXT);
    gCanvas->drawString(list[i].label, 28, y + PICK_ROW_H / 2);
  }
  if (n == 1) {
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString("Other Wijks show up here once they are heard.", 24, y + 8);
  }
}

void UMD1LDisplay::drawKeyboard() {
  gCanvas->fillRect(0, KB_Y, W, KB_H, C_PAGE);
  gCanvas->setTextDatum(textdatum_t::middle_center);
  for (int r = 0; r < KB_ROWS; r++) {
    for (int c = 0; c < KB_COLS; c++) {
      char ch = (_shift ? KB_UPPER : KB_LOWER)[r][c];
      char one[2] = { ch, 0 };
      const char* label = one;
      bool special = true;
      switch (ch) {
        case '\b':   label = "<-"; break;
        case '\r':   label = "OK"; break;
        case ' ':    label = "space"; break;
        case '\x01': label = _shift ? "abc" : "ABC"; break;
        default:     special = false;
      }
      int x = c * KB_KEY_W, y = KB_Y + r * KB_KEY_H;
      uint16_t bg = (ch == '\r') ? C_ACCENT : (ch == '\x01' && _shift) ? C_ACCENT : special ? C_LINE : C_CARD;
      gCanvas->fillRoundRect(x + 2, y + 3, KB_KEY_W - 4, KB_KEY_H - 6, 6, bg);
      gCanvas->setFont(special ? &fonts::FreeSans9pt7b : &fonts::FreeSans12pt7b);
      gCanvas->setTextColor(C_TEXT);
      gCanvas->drawString(label, x + KB_KEY_W / 2, y + KB_KEY_H / 2);
    }
  }
}

void UMD1LDisplay::drawTabs() {
  static const char* const NAMES[PAGE_COUNT] = { "Status", "Wijks", "Chat" };
  int y = H - TABS_H;
  gCanvas->fillRect(0, y, W, TABS_H, C_CARD);
  gCanvas->drawFastHLine(0, y, W, C_LINE);
  int tw = W / PAGE_COUNT;
  gCanvas->setTextDatum(textdatum_t::middle_center);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  for (int i = 0; i < PAGE_COUNT; i++) {
    bool active = (i == _page);
    if (active) gCanvas->fillRect(i * tw + 24, y + TABS_H - 6, tw - 48, 4, C_ACCENT);
    gCanvas->setTextColor(active ? C_TEXT : C_SOFT);
    gCanvas->drawString(NAMES[i], i * tw + tw / 2, y + TABS_H / 2 - 2);
    if (i == PAGE_CHAT && _unread) gCanvas->fillCircle(i * tw + tw / 2 + gCanvas->textWidth(NAMES[i]) / 2 + 10,
                                                        y + TABS_H / 2 - 10, 5, C_RED);
  }
}

void UMD1LDisplay::drawFrame(const UMDisplayState& s) {
  gCanvas->fillScreen(C_PAGE);
  drawHeader(s);
  int y0 = HEADER_H;
  if (s.emergencyBanner) {
    gCanvas->fillRect(0, y0, W, 40, C_RED);
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSansBold12pt7b);
    gCanvas->setTextColor(TFT_WHITE);
    char buf[40];
    snprintf(buf, sizeof buf, "112 EMERGENCY (%lu)", (unsigned long)s.emergency112Count);
    gCanvas->drawString(buf, W / 2, y0 + 20);
    y0 += 40;
  }
  _y0 = y0;
  int y1 = H - TABS_H;
  bool typing = (_page == PAGE_CHAT && _kbOpen && !s.webConfigActive);
  if (s.webConfigActive) drawSetupPage(s, y0, y1);
  else if (_page == PAGE_WIJKS) drawWijksPage(y0, y1);
  else if (_page == PAGE_CHAT && _pickerOpen) drawPicker(y0, y1);
  else if (_page == PAGE_CHAT) drawChatPage(y0, y1);
  else drawStatusPage(s, y0, y1);
  if (typing) drawKeyboard();
  else drawTabs();
}

uint32_t UMD1LDisplay::stateHash(const UMDisplayState& s) const {
  uint32_t h = 2166136261u;
  auto mix = [&h](uint32_t v) { h = (h ^ v) * 16777619u; };
  auto mixStr = [&mix](const char* p) { if (p) while (*p) mix((uint8_t)*p++); };
  mix(_page); mix(s.webConfigActive); mix(s.apRemainSec); mix(s.wifiConnected); mix(s.mqttConnected);
  mix(s.clientCount); mix(s.wifiChannel); mix(s.emergency112Count); mix(s.emergencyBanner);
  mixStr(s.ipStr); mixStr(s.channelName);
  if (_mesh) { mix(_mesh->wijkDirectory().count()); mix(_mesh->clientDirectory().count()); }
  mix(_kbOpen); mix(_shift); mix(_pickerOpen); mix(_unread); mix(_lastChatId); mixStr(_input);
  mixStr(_target.label); mix(_notice[0] && millis() - _noticeMs < 2500);
  return h;
}

void UMD1LDisplay::render(const UMDisplayState& s, bool force) {
  if (!_ok) return;
  uint32_t now = millis();

  if (_splash) {
    if (now - _splashMs < UM_D1L_SPLASH_MS) return;   // the boot screen stays a moment
    _splash = false;
    force = true;
  }

  pollInput(now);

  // Power: a new 112 emergency or the setup AP keeps it on; otherwise off after the timeout
  if (s.emergency112Count != _last112) {
    _last112 = s.emergency112Count;
    wake();
  }
  if (s.webConfigActive) _wakeMs = now;
#if defined(UM_FEATURE_WEBCONFIG)
  // A new chat message wakes the screen; a red dot on the Chat tab until it is opened
  if (_chatLog && _chatLog->chatLastId() != _lastChatId) {
    _lastChatId = _chatLog->chatLastId();
    const UMChatMessage* m = _chatLog->chatCount() ? _chatLog->chatAt(_chatLog->chatCount() - 1) : nullptr;
    if (m && !m->outgoing) {
      wake();
      if (_page != PAGE_CHAT) _unread = true;
    }
  }
#endif
  if (_kbOpen) _wakeMs = now;   // no timeout while typing
  if (_on && UM_DISPLAY_TIMEOUT_S > 0 && now - _wakeMs > (uint32_t)UM_DISPLAY_TIMEOUT_S * 1000UL) setPower(false);
  if (!_on) return;

  // Draw at once on a change of page, links or Wijks; the counters, RSSI and last event (busy with
  // traffic) once a second. Only the strips that changed reach the panel (paint()).
  uint32_t h = stateHash(s);
  bool changed = (h != _lastHash);
  if (!force && !changed && now - _lastDrawMs < 1000) return;
  _lastHash = h;
  _lastDrawMs = now;
  paint(&s);
}

#endif
