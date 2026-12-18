#include "UMD1LDisplay.h"

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
#include <Wire.h>
#include <esp_heap_caps.h>
#include <math.h>
#include "SenseCapD1L.h"
#include "UniversalMesh.h"
#include "WijkDirectory.h"
#include "ClientDirectory.h"
#if defined(UM_FEATURE_WEBCONFIG)
  #include "UMWebConfig.h"
#endif

#include <Preferences.h>
#include "UMConfig.h"
#include "UMD1LUi.h"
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


using namespace umd1lui;

constexpr uint8_t TOUCH_ADDR = 0x48;
constexpr uint32_t HOLD_MS = 2000;     // a long press (112)

LGFX_Sprite* gStrip = nullptr;   // 480x48 RGB565 (LovyanGFX byte order), internal RAM
uint16_t*    gOut   = nullptr;   // the same strip turned 180 degrees in native RGB565, for the panel
uint32_t     gBandHash[BANDS];   // what each strip on the panel shows now

const uint8_t  BRIGHT_LEVELS[4] = { 40, 100, 180, 255 };
const uint16_t TIMEOUT_S[4]     = { 0, 60, 300, 900 };

} // namespace

using namespace umd1lui;

// ---------------------------------------------------------------------------------------------------------

UMD1LDisplay::UMD1LDisplay()
  : _mesh(nullptr), _chatLog(nullptr), _chatSend(nullptr), _config(nullptr),
    _ok(false), _on(false), _splash(false), _splashMs(0), _splashFrac(0), _splashRun(false), _splashTask(nullptr), _wakeMs(0), _lastDrawMs(0), _lastHash(0), _uiVer(0),
    _page(PAGE_STATUS), _y0(HEADER_H),
    _btnWasDown(false), _touchOk(false), _touchDown(false), _swallowTouch(false), _holdFired(false),
    _touchX(0), _touchY(0), _touchDownMs(0), _lastTouchPollMs(0),
    _brightStep(2), _timeoutStep(1),
    _edit(EDIT_NONE), _shift(false),
    _chan(0), _unreadMask(0), _lastChatId(0), _ack112(0), _pickerOpen(false), _wijkOpen(false), _wijkPageView(false), _pageAskMs(0), _pageSeenVer(0), _adminOp(0), _confirm(CONFIRM_NONE),
    _noticeMs(0), _sub(SUB_NONE), _scanning(false), _netCount(0) {
  _editBuf[0] = '\0';
  _chatText[0] = '\0';
  _notice[0] = '\0';
  _pickedSsid[0] = '\0';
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
  loadScreenSettings();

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
  _splashFrac = 0.0f;
  paint(nullptr);
  backlight(BRIGHT_LEVELS[_brightStep]);
  // setup() blocks (Wi-Fi, LoRa) while the boot screen is up: a small task fills the bar meanwhile.
  // It is the only one drawing until render() stops it (render() returns early during the splash).
  _splashRun = true;
  if (xTaskCreatePinnedToCore(splashTask, "UM_D1LSplash", 6144, this, 1, (TaskHandle_t*)&_splashTask, 1) != pdPASS) {
    _splashRun = false;
    _splashTask = nullptr;
  }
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

// Screenshot: the same strips as paint(), as a top-down 24-bit BMP (negative height), not sent to the panel.
// paint() redraws every strip before it compares, so borrowing gStrip here changes nothing on screen.
bool UMD1LDisplay::screenshot(const UMDisplayState& s, Print& out) {
  if (!_ok || _splash || !gStrip) return false;
  const uint32_t rowBytes = W * 3, imgBytes = rowBytes * H;
  uint8_t* row = (uint8_t*)malloc(rowBytes);
  if (!row) return false;
  uint8_t hdr[54] = {0};
  auto put32 = [&hdr](int at, uint32_t v) { for (int i = 0; i < 4; i++) hdr[at + i] = (uint8_t)(v >> (8 * i)); };
  hdr[0] = 'B'; hdr[1] = 'M';
  put32(2, 54 + imgBytes);   // file size
  put32(10, 54);             // pixel data offset
  put32(14, 40);             // BITMAPINFOHEADER
  put32(18, W);
  put32(22, (uint32_t)(-H)); // top-down rows
  hdr[26] = 1;               // planes
  hdr[28] = 24;              // bits per pixel
  put32(34, imgBytes);
  put32(38, 2835); put32(42, 2835);   // 72 dpi
  out.write(hdr, sizeof hdr);
  for (int b = 0; b < BANDS; b++) {
    gPen.oy = b * BAND_H;
    gStrip->clearClipRect();
    drawFrame(s);
    const uint16_t* in = (const uint16_t*)gStrip->getBuffer();
    for (int y = 0; y < BAND_H; y++) {
      for (int x = 0; x < W; x++) {
        uint16_t v = __builtin_bswap16(in[y * W + x]);   // LovyanGFX byte order -> RGB565
        uint8_t r = (v >> 11) & 0x1F, g = (v >> 5) & 0x3F, bl = v & 0x1F;
        row[x * 3 + 0] = (uint8_t)((bl << 3) | (bl >> 2));
        row[x * 3 + 1] = (uint8_t)((g << 2) | (g >> 4));
        row[x * 3 + 2] = (uint8_t)((r << 3) | (r >> 2));
      }
      out.write(row, rowBytes);
    }
  }
  free(row);
  return true;
}

// Boot bar: eases toward 95 % over the expected boot time; render() completes it
void UMD1LDisplay::splashTask(void* arg) {
  UMD1LDisplay* d = (UMD1LDisplay*)arg;
  while (d->_splashRun) {
    float t = (millis() - d->_splashMs) / 4000.0f;
    d->_splashFrac = 0.95f * (1.0f - expf(-t));
    d->paint(nullptr);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  d->_splashTask = nullptr;
  vTaskDelete(nullptr);
}

void UMD1LDisplay::endSplash() {
  _splashRun = false;
  for (int i = 0; i < 40 && _splashTask; i++) delay(10);   // let the task finish its frame and exit
  _splashFrac = 1.0f;
  paint(nullptr);
  delay(150);                                            // a glimpse of the full bar
}

void UMD1LDisplay::setPower(bool on) {
  if (!_ok || on == _on) return;
  _on = on;
  backlight(on ? BRIGHT_LEVELS[_brightStep] : 0);
  _uiVer++;
}

void UMD1LDisplay::wake() {
  _wakeMs = millis();
  setPower(true);
}

uint32_t UMD1LDisplay::timeoutMs() const { return (uint32_t)TIMEOUT_S[_timeoutStep] * 1000UL; }

void UMD1LDisplay::notice(const char* text) {
  strncpy(_notice, text, sizeof _notice - 1);
  _notice[sizeof _notice - 1] = '\0';
  _noticeMs = millis();
  _uiVer++;
}

bool UMD1LDisplay::noticeShown() const { return _notice[0] && millis() - _noticeMs < 2500; }

void UMD1LDisplay::openPage(uint8_t page) {
  _page = page;
  _pickerOpen = false;
  _wijkOpen = false;
  _wijkPageView = false;
  _sub = SUB_NONE;
  _edit = EDIT_NONE;
  if (_page == PAGE_CHAT) _unreadMask &= ~(1u << _chan);
  _uiVer++;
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
  // Button: wakes a dark screen; else "back" (confirm, keyboard, picker, sub page), else the next tab
  bool down = digitalRead(umd1l::USER_BUTTON) == LOW;
  if (down && !_btnWasDown) {
    if (!_on) wake();
    else {
      _wakeMs = now;
      if (_confirm != CONFIRM_NONE) _confirm = CONFIRM_NONE;
      else if (_edit != EDIT_NONE) _edit = EDIT_NONE;
      else if (_pickerOpen) _pickerOpen = false;
      else if (_wijkPageView) _wijkPageView = false;
      else if (_wijkOpen) _wijkOpen = false;
      else if (_sub != SUB_NONE) _sub = SUB_NONE;
      else openPage((_page + 1) % PAGE_COUNT);
      _uiVer++;
    }
  }
  _btnWasDown = down;

  if (!_touchOk || now - _lastTouchPollMs < 30) return;
  _lastTouchPollMs = now;
  int16_t x, y;
  bool touching = readTouch(x, y);
  if (touching && !_touchDown) {          // finger down
    _touchDown = true;
    _holdFired = false;
    _touchDownMs = now;
    _touchX = x;
    _touchY = y;
    _swallowTouch = !_on;                 // a touch on a dark screen only wakes it
    wake();
    _uiVer++;                             // a held button shows as pressed
  } else if (touching && _touchDown) {    // held: a long press fires once, while the finger is still down
    _wakeMs = now;
    if (!_swallowTouch && !_holdFired && now - _touchDownMs >= HOLD_MS) {
      _holdFired = true;
      onHold(_touchX, _touchY);
    }
  } else if (!touching && _touchDown) {   // finger up: a tap where it went down
    _touchDown = false;
    _uiVer++;
    if (!_swallowTouch && !_holdFired) onTap(_touchX, _touchY);
  }
}

void UMD1LDisplay::onHold(int x, int y) {
  if (_page == PAGE_CHAT && _confirm == CONFIRM_NONE && !_pickerOpen) chatHold(x, y);
  _uiVer++;
}

void UMD1LDisplay::onTap(int x, int y) {
  _uiVer++;
  if (_confirm != CONFIRM_NONE) { confirmTap(x, y); return; }
  if (_edit != EDIT_NONE) {                         // no tabs while typing
    if (y >= KB_Y) {
      char k = keyAt(x, y, _shift);
      if (k) keyTap(k);
    } else if (_edit == EDIT_CHAT) chatTap(x, y);
    else editorTap(x, y);
    return;
  }
  if (y >= H - TABS_H) {
    openPage((uint8_t)(x * PAGE_COUNT / W));
    return;
  }
  if (y >= HEADER_H && y < _y0) {                   // the 112 banner: open the 112 chat
    _chan = 1;
    openPage(PAGE_CHAT);
    return;
  }
  if (_page == PAGE_CHAT) chatTap(x, y);
  else if (_page == PAGE_SETTINGS) settingsTap(x, y);
  else if (_page == PAGE_WIJKS) wijksTap(x, y);
}

// ---------------------------------------------------------------------------------------------------------
// Editor: one text buffer at a time, the keyboard at the bottom
// ---------------------------------------------------------------------------------------------------------

char* UMD1LDisplay::editBuffer(size_t* max) {
  if (_edit == EDIT_CHAT) {
    *max = CHAT_MAX;
    return _chatText;
  }
  switch (_edit) {
    case EDIT_NAME:     *max = 23; break;
    case EDIT_WIFIPASS: *max = 64; break;
    case EDIT_MQTTHOST: *max = 63; break;
    case EDIT_MQTTPORT: *max = 5;  break;
    case EDIT_MQTTUSER:
    case EDIT_MQTTPASS: *max = 31; break;
    default:            *max = 14;
  }
  if (*max > sizeof _editBuf - 1) *max = sizeof _editBuf - 1;
  return _editBuf;
}

void UMD1LDisplay::startEdit(Edit kind) {
  _edit = kind;
  _shift = false;
  _editBuf[0] = '\0';
  if (_config) {
    const UMNodeConfig& c = _config->data();
    if (kind == EDIT_NAME) snprintf(_editBuf, sizeof _editBuf, "%s", c.nodeName);
    if (kind == EDIT_LAT) snprintf(_editBuf, sizeof _editBuf, "%.5f", c.latitude);
    if (kind == EDIT_LON) snprintf(_editBuf, sizeof _editBuf, "%.5f", c.longitude);
    if (kind == EDIT_MQTTHOST) snprintf(_editBuf, sizeof _editBuf, "%s", c.mqttBroker);
    if (kind == EDIT_MQTTPORT) snprintf(_editBuf, sizeof _editBuf, "%u", (unsigned)c.mqttPort);
    if (kind == EDIT_MQTTUSER) snprintf(_editBuf, sizeof _editBuf, "%s", c.mqttUser);
  }
  _uiVer++;
}

void UMD1LDisplay::keyTap(char key) {
  size_t max;
  char* buf = editBuffer(&max);
  size_t len = strlen(buf);
  if (key == KEY_SHIFT) { _shift = !_shift; return; }
  if (key == KEY_OK) {
    if (_edit == EDIT_CHAT) sendChat(false);
    else commitEdit();
    return;
  }
  if (key == KEY_BACK) {
    if (len > 0) buf[len - 1] = '\0';
    return;
  }
  if (len < max) {
    buf[len] = key;
    buf[len + 1] = '\0';
  }
  _shift = false;
}

// ---------------------------------------------------------------------------------------------------------
// Confirm dialog (112, restart, setup AP)
// ---------------------------------------------------------------------------------------------------------

void UMD1LDisplay::drawConfirm(int y0, int y1) {
  gCanvas->fillRect(0, y0, W, y1 - y0, C_PAGE);
  bool red = (_confirm == CONFIRM_112);
  bool rpt = (_confirm == CONFIRM_RPT_REBOOT || _confirm == CONFIRM_RPT_DFU);
  char rptName[24] = "this repeater";
  if (rpt && _mesh) {
    const UMWijkEntry* e = _mesh->wijkDirectory().find(_wijkSel);
    if (e && e->wijkName[0]) snprintf(rptName, sizeof rptName, "%s", e->wijkName);
  }
  int top = y0 + 16, h = y1 - y0 - 32;
  card(16, top, W - 32, h, red ? C_DARKRED : C_CARD, red ? C_RED : C_LINE);
  gCanvas->setTextDatum(textdatum_t::top_center);
  gCanvas->setFont(&fonts::FreeSansBold18pt7b);
  gCanvas->setTextColor(C_WHITE);
  const char* title = red ? "112 EMERGENCY"
                    : (_confirm == CONFIRM_RESTART)    ? "Restart now?"
                    : (_confirm == CONFIRM_RPT_REBOOT) ? "Reboot repeater?"
                    : (_confirm == CONFIRM_RPT_DFU)    ? "Bluetooth update?"
                                                       : "Setup mode?";
  gCanvas->drawString(title, W / 2, top + 18);
  gCanvas->setFont(&fonts::FreeSans12pt7b);
  gCanvas->setTextColor(red ? C_ONBLUE : C_SOFT);
  if (red) {
    gCanvas->drawString("Goes to ALL Wijks, ahead of", W / 2, top + 66);
    gCanvas->drawString("all other traffic.", W / 2, top + 92);
    char lines[3][72];
    gCanvas->setFont(&fonts::FreeSansBold12pt7b);
    int n = wrapText(_chatText, W - 80, lines, 3);
    gCanvas->setTextColor(C_WHITE);
    for (int i = 0; i < n; i++) gCanvas->drawString(lines[i], W / 2, top + 134 + i * 28);
  } else if (_confirm == CONFIRM_RPT_REBOOT) {
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(rptName, W / 2, top + 66);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString("restarts over LoRa (signed", W / 2, top + 100);
    gCanvas->drawString("with the admin key).", W / 2, top + 126);
  } else if (_confirm == CONFIRM_RPT_DFU) {
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(rptName, W / 2, top + 66);
    gCanvas->setTextColor(C_ORANGE);
    gCanvas->drawString("stops relaying and waits for", W / 2, top + 100);
    gCanvas->drawString("a Bluetooth update from anyone", W / 2, top + 126);
    gCanvas->drawString("nearby, until power-cycled.", W / 2, top + 152);
    gCanvas->setTextColor(C_SOFT);
    if (top + 212 < top + h - 72) gCanvas->drawString("Only with the DFU app ready.", W / 2, top + 186);   // not with the 112 banner
  } else if (_confirm == CONFIRM_RESTART) {
    gCanvas->drawString("The new settings apply", W / 2, top + 66);
    gCanvas->drawString("after a restart.", W / 2, top + 92);
  } else {
    gCanvas->drawString("Restarts with the setup Wi-Fi", W / 2, top + 66);
    gCanvas->drawString("network on (192.168.4.1).", W / 2, top + 92);
  }
  int by = top + h - 72, bw = (W - 32 - 48) / 2;
  button(32, by, bw, 56, "Cancel", C_LINE, C_TEXT);
  const char* ok = red ? "SEND 112"
                 : (_confirm == CONFIRM_RESTART)    ? "Restart"
                 : (_confirm == CONFIRM_RPT_REBOOT) ? "Reboot"
                 : (_confirm == CONFIRM_RPT_DFU)    ? "Start DFU"
                                                    : "Setup";
  button(48 + bw, by, bw, 56, ok, red ? C_RED : (_confirm == CONFIRM_RPT_DFU) ? C_ORANGE : C_ACCENT);
}

void UMD1LDisplay::confirmTap(int x, int y) {
  int y1 = H - TABS_H;
  int top = _y0 + 16, h = y1 - _y0 - 32;
  int by = top + h - 72, bw = (W - 32 - 48) / 2;
  Confirm c = _confirm;
  _confirm = CONFIRM_NONE;                           // any tap closes it
  if (inside(x, y, 48 + bw, by, bw, 56)) {
    if (c == CONFIRM_112) sendChat(true);
    else doConfirmed(c);
  }
}

// ---------------------------------------------------------------------------------------------------------
// Drawing: boot screen, header, Status, Wijks, setup AP, tabs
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
  // progress bar instead of a "starting..." line
  const int bw = 300, bh = 14, bx = (W - bw) / 2, by = 432;
  gCanvas->fillRoundRect(bx, by, bw, bh, bh / 2, C_CARD);
  gCanvas->drawRoundRect(bx, by, bw, bh, bh / 2, C_LINE);
  int fw = (int)(bw * _splashFrac);
  if (fw > bw) fw = bw;
  if (fw >= bh) gCanvas->fillRoundRect(bx, by, fw, bh, bh / 2, C_ACCENT);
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

  const char* role = s.role ? s.role : "";
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  int tw = gCanvas->textWidth(role) + 24;
  gCanvas->fillRoundRect(W - tw - 12, 20, tw, 36, 18, C_ACCENT);
  gCanvas->setTextColor(C_WHITE);
  gCanvas->setTextDatum(textdatum_t::middle_center);
  gCanvas->drawString(role, W - 12 - tw / 2, 38);
}

void UMD1LDisplay::drawStatusPage(const UMDisplayState& s, int y0, int y1) {
  char buf[24];

  // 3 x 4 tiles: the links on top, then the counters. Their height follows the room (the 112 banner takes some).
  const int gap = 8, x0 = 12, tw = (W - 2 * x0 - 2 * gap) / 3;
  const int top = y0 + 10;
  int th = (y1 - 8 - top - 3 * gap) / 4;
  if (th > 80) th = 80;
  auto tx = [&](int col) { return x0 + col * (tw + gap); };
  auto ty = [&](int row) { return top + row * (th + gap); };

  // Links: Wi-Fi, MQTT, LoRa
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
    { "LoRa", s.loraBand == 1 ? "433 MHz" : s.loraBand == 2 ? "868 MHz" : "off", s.loraBand ? loraSub : "",
      s.loraBand ? C_GREEN : C_SOFT },
  };
  for (int i = 0; i < 3; i++) {
    int x = tx(i), y = ty(0);
    card(x, y, tw, th);
    dot(x + 18, y + 17, links[i].colour);
    gCanvas->setTextDatum(textdatum_t::middle_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(links[i].title, x + 32, y + 17);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(links[i].value, x + 12, y + th * 50 / 100 + 2);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(links[i].sub, x + 12, y + th * 78 / 100);
  }

  // Counters. Wijks and WTW repeaters apart: a repeater is no Wijk with clients.
  size_t wijks = 0, repeaters = 0;
  if (_mesh) _mesh->wijkDirectory().countByRole(&wijks, &repeaters);
  struct Count { const char* title; uint32_t value; };
  const Count counts[7] = {
    { "Clients", s.clientCount }, { "Wijks", (uint32_t)wijks }, { "Repeaters", (uint32_t)repeaters },
    { "RX", s.rxCount },          { "TX", s.txCount },          { "Fwd mesh", s.fwdMeshCount },
    { "Fwd LoRa", s.fwdLoRaCount },
  };
  for (int i = 0; i < 7; i++) {
    snprintf(buf, sizeof buf, "%lu", (unsigned long)counts[i].value);
    bigTile(tx(i % 3), ty(1 + i / 3), tw, th, counts[i].title, buf);
  }

  // Uptime
  uptimeText(millis() / 1000UL, buf, sizeof buf);
  bigTile(tx(1), ty(3), tw, th, "Uptime", buf);

  // LoRa duty cycle: the share of the hourly airtime budget used, as a bar
  {
    int x = tx(2), y = ty(3);
    card(x, y, tw, th);
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString("LoRa duty", x + 12, y + 8);
    uint32_t budget = 0, used = 0;
#if defined(UM_PLUGIN_LORA_EX)
    if (_mesh && _mesh->isLoRaExActive()) {
      const DutyCycleTracker& d = _mesh->wtwRouter().dutyCycle();
      budget = d.getHourlyBudgetMs();
      used = d.usedMsInWindow(millis());
    }
#endif
    if (!budget) {
      gCanvas->setTextDatum(textdatum_t::middle_left);
      gCanvas->setFont(&fonts::FreeSansBold18pt7b);
      gCanvas->setTextColor(C_SOFT);
      gCanvas->drawString("-", x + 12, y + 8 + (th - 8) / 2 + 6);
    } else {
      unsigned pct = (unsigned)(used * 100ULL / budget);
      uint16_t c = pct < 50 ? C_GREEN : pct < 80 ? C_ORANGE : C_RED;
      snprintf(buf, sizeof buf, "%u%%", pct);
      gCanvas->setTextDatum(textdatum_t::middle_left);
      gCanvas->setFont(&fonts::FreeSansBold18pt7b);
      gCanvas->setTextColor(C_TEXT);
      gCanvas->drawString(buf, x + 12, y + th / 2 + 2);
      const int bx = x + 12, bw = tw - 24, bh = 8, by = y + th - 16;
      gCanvas->fillRoundRect(bx, by, bw, bh, bh / 2, C_LINE);
      int fw = (int)(bw * (pct > 100 ? 100 : pct) / 100);
      if (fw >= bh) gCanvas->fillRoundRect(bx, by, fw, bh, bh / 2, c);
    }
  }
}

void UMD1LDisplay::drawWijksPage(int y0, int y1) {
  if (_wijkOpen) { drawWijkDetail(y0, y1); return; }
  const int x0 = 12, rowH = WROW_H;
  size_t n = _mesh ? _mesh->wijkDirectory().count() : 0;
  // title row: count (or the last notice) and the Discover button
  char title[40];
  if (noticeShown()) snprintf(title, sizeof title, "%s", _notice);
  else snprintf(title, sizeof title, "Known Wijks (%u)", (unsigned)n);
  gCanvas->setTextDatum(textdatum_t::middle_left);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(noticeShown() ? C_GREEN : C_TEXT);
  gCanvas->drawString(title, x0 + 4, y0 + 25);
  button(W - 12 - DISC_W, y0 + 6, DISC_W, 38, "Discover", C_ACCENT);
  int y = y0 + 52;                                  // column labels; the rows start at y0 + WLIST_TOP
  gCanvas->setTextDatum(textdatum_t::top_left);
  gCanvas->setFont(&fonts::FreeSans9pt7b);
  gCanvas->setTextColor(C_SOFT);
  gCanvas->drawString("Wijk", x0 + 12, y);
  gCanvas->drawString("hops", 270, y);
  gCanvas->drawString("RSSI", 330, y);
  gCanvas->drawString("seen", 410, y);
  y += 26;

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
    const char* nm = e->wijkName[0] ? e->wijkName : mac;
    gCanvas->drawString(nm, x0 + 12, y + 5);
    bool rpt = e->role == MESH_WTW_REPEATER;
    if (rpt) repeaterIcon(x0 + 12 + gCanvas->textWidth(nm) + 6, y + 2, C_ACCENT);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    if (rpt) snprintf(buf, sizeof buf, "%s  -  repeater", mac);
    else snprintf(buf, sizeof buf, "%s  -  %u clients", mac, (unsigned)e->clientCount);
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

void UMD1LDisplay::drawTabs() {
  static const char* const NAMES[PAGE_COUNT] = { "Status", "Wijks", "Chat", "Settings" };
  int y = H - TABS_H;
  gCanvas->fillRect(0, y, W, TABS_H, C_CARD);
  gCanvas->drawFastHLine(0, y, W, C_LINE);
  int tw = W / PAGE_COUNT;
  gCanvas->setTextDatum(textdatum_t::middle_center);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  for (int i = 0; i < PAGE_COUNT; i++) {
    bool active = (i == _page);
    if (active) gCanvas->fillRect(i * tw + 16, y + TABS_H - 6, tw - 32, 4, C_ACCENT);
    gCanvas->setTextColor(active ? C_TEXT : C_SOFT);
    gCanvas->drawString(NAMES[i], i * tw + tw / 2, y + TABS_H / 2 - 2);
    if (i == PAGE_CHAT && _unreadMask)
      gCanvas->fillCircle(i * tw + tw / 2 + gCanvas->textWidth(NAMES[i]) / 2 + 9, y + TABS_H / 2 - 12, 5,
                          (_unreadMask & 0x02) ? C_RED : C_ACCENT);
  }
}

void UMD1LDisplay::drawFrame(const UMDisplayState& s) {
  gCanvas->fillScreen(C_PAGE);
  drawHeader(s);
  int y0 = HEADER_H;
  if (s.emergency112Count > _ack112) {               // until the 112 chat has been opened
    gCanvas->fillRect(0, y0, W, BANNER_H, C_RED);
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSansBold12pt7b);
    gCanvas->setTextColor(C_WHITE);
    gCanvas->drawString("112 EMERGENCY  -  tap to read", W / 2, y0 + BANNER_H / 2);
    y0 += BANNER_H;
  }
  _y0 = y0;
  int y1 = H - TABS_H;
  bool keyboard = (_edit != EDIT_NONE) && !s.webConfigActive;
  if (s.webConfigActive) drawSetupPage(s, y0, y1);
  else if (_confirm != CONFIRM_NONE) drawConfirm(y0, y1);
  else if (_page == PAGE_WIJKS) drawWijksPage(y0, y1);
  else if (_page == PAGE_CHAT && _pickerOpen) drawPicker(y0, y1);
  else if (_page == PAGE_CHAT) drawChatPage(y0, y1);
  else if (_page == PAGE_SETTINGS) drawSettingsPage(y0, y1);
  else drawStatusPage(s, y0, y1);
  if (keyboard && _confirm == CONFIRM_NONE) drawKeyboard(_shift, _edit == EDIT_CHAT && _chan == 1);
  else drawTabs();
}

uint32_t UMD1LDisplay::stateHash(const UMDisplayState& s) const {
  uint32_t h = 2166136261u;
  auto mix = [&h](uint32_t v) { h = (h ^ v) * 16777619u; };
  auto mixStr = [&mix](const char* p) { if (p) while (*p) mix((uint8_t)*p++); };
  mix(_uiVer); mix(_page); mix(s.webConfigActive); mix(s.apRemainSec); mix(s.wifiConnected);
  mix(s.mqttConnected); mix(s.clientCount); mix(s.wifiChannel); mix(s.emergency112Count > _ack112);
  mixStr(s.ipStr); mixStr(s.channelName);
  if (_mesh) { mix(_mesh->wijkDirectory().count()); mix(_mesh->clientDirectory().count()); }
  mix(_lastChatId); mix(_unreadMask); mix(noticeShown()); mix(_scanning); mix(_netCount);
  uint8_t progress = 0;
  if (holdingOn112(millis(), &progress)) mix(progress);
  return h;
}

void UMD1LDisplay::render(const UMDisplayState& s, bool force) {
  if (!_ok) return;
  uint32_t now = millis();

  if (_splash) {
    if (now - _splashMs < UM_D1L_SPLASH_MS) return;   // the boot screen stays a moment
    endSplash();
    _splash = false;
    _ack112 = s.emergency112Count;                    // nothing to show from before the start
    force = true;
  }

  pollInput(now);
  checkNewChat();
  settingsTick();

  // A new 112 wakes the screen; reading the 112 chat clears the banner
  static uint32_t last112 = 0;
  if (s.emergency112Count != last112) {
    last112 = s.emergency112Count;
    if (s.emergency112Count > _ack112) wake();
  }
  if (_page == PAGE_CHAT && _chan == 1 && _on) _ack112 = s.emergency112Count;

  // Power: on while the setup AP runs or while typing; otherwise off after the timeout
  if (s.webConfigActive || _edit != EDIT_NONE || _confirm != CONFIRM_NONE) _wakeMs = now;
  uint32_t tmo = timeoutMs();
  // wake() during this call stores a millis() newer than 'now': compare signed against a fresh clock,
  // or the difference wraps around and the screen goes dark right after a tap
  if (_on && tmo > 0 && (int32_t)(millis() - _wakeMs) > (int32_t)tmo) setPower(false);
  if (!_on) return;

  // Draw at once on a change; the counters, RSSI, ages and last event once a second.
  // Only the strips that changed reach the panel (paint()).
  if (_mesh && _mesh->pageVersion() != _pageSeenVer) {   // a Wijk status page arrived: show it at once
    _pageSeenVer = _mesh->pageVersion();
    _uiVer++;
  }
  uint32_t h = stateHash(s);
  bool changed = (h != _lastHash);
  if (!force && !changed && now - _lastDrawMs < 1000) return;
  _lastHash = h;
  _lastDrawMs = now;
  paint(&s);
}

bool UMD1LDisplay::takeSetupApRequest() {
  Preferences p;
  if (!p.begin("umd1l", false)) return false;
  bool req = p.getUChar("setupap", 0) != 0;
  if (req) p.remove("setupap");
  p.end();
  return req;
}

#endif
