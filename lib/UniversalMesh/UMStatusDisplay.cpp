#include "UMStatusDisplay.h"

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY) && !defined(UM_BOARD_SENSECAP_D1L)

#include <string.h>

// Compact 5x7 ASCII font (0x20..0x7E) stored in flash
static const uint8_t UM_FONT_5X7[95][5] PROGMEM = {
  {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00}, {0x14,0x7F,0x14,0x7F,0x14},
  {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62}, {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00},
  {0x00,0x1C,0x22,0x41,0x00}, {0x00,0x41,0x22,0x1C,0x00}, {0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
  {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00}, {0x20,0x10,0x08,0x04,0x02},
  {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00}, {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31},
  {0x18,0x14,0x12,0x7F,0x10}, {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
  {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00}, {0x00,0x56,0x36,0x00,0x00},
  {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14}, {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06},
  {0x32,0x49,0x79,0x41,0x3E}, {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
  {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01}, {0x3E,0x41,0x49,0x49,0x7A},
  {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00}, {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41},
  {0x7F,0x40,0x40,0x40,0x40}, {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
  {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46}, {0x46,0x49,0x49,0x49,0x31},
  {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F}, {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F},
  {0x63,0x14,0x08,0x14,0x63}, {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
  {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04}, {0x40,0x40,0x40,0x40,0x40},
  {0x00,0x01,0x02,0x04,0x00}, {0x20,0x54,0x54,0x54,0x78}, {0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20},
  {0x38,0x44,0x44,0x48,0x7F}, {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x0C,0x52,0x52,0x52,0x3E},
  {0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x20,0x40,0x44,0x3D,0x00}, {0x7F,0x10,0x28,0x44,0x00},
  {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x18,0x04,0x78}, {0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38},
  {0x7C,0x14,0x14,0x14,0x08}, {0x08,0x14,0x14,0x18,0x7C}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x20},
  {0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C}, {0x3C,0x40,0x30,0x40,0x3C},
  {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C}, {0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00},
  {0x00,0x00,0x7F,0x00,0x00}, {0x00,0x41,0x36,0x08,0x00}, {0x10,0x08,0x08,0x10,0x08}
};

// TTGO T-Display ST7789 default SPI pins (overridable via build_flags)
#ifndef UM_TFT_MOSI
  #define UM_TFT_MOSI 19
#endif
#ifndef UM_TFT_SCLK
  #define UM_TFT_SCLK 18
#endif
#ifndef UM_TFT_CS
  #define UM_TFT_CS   5
#endif
#ifndef UM_TFT_DC
  #define UM_TFT_DC   16
#endif
#ifndef UM_TFT_RST
  #define UM_TFT_RST  23
#endif
#ifndef UM_TFT_BL
  #define UM_TFT_BL   4
#endif

static const uint16_t TFT_WIDTH  = 240;
static const uint16_t TFT_HEIGHT = 135;

static const uint16_t COL_BLACK  = 0x0000;
static const uint16_t COL_WHITE  = 0xFFFF;
static const uint16_t COL_GREEN  = 0x07E0;
static const uint16_t COL_CYAN   = 0x07FF;
static const uint16_t COL_YELLOW = 0xFFE0;
static const uint16_t COL_RED    = 0xF800;
static const uint16_t COL_NAVY   = 0x000F;
static const uint16_t COL_GRAY   = 0x8410;

UMStatusDisplay::UMStatusDisplay()
  : _type(UM_DISP_NONE),
    _i2cAddr(0x3C),
    _lastRenderMs(0),
    _lastHash(0),
    _heartbeatPhase(0),
    _on(true),
    _wakeMs(0),
    _btnWasDown(false),
    _last112Count(0) {
  memset(_oledBuf, 0, sizeof(_oledBuf));
}

const char* UMStatusDisplay::displayName() const {
  switch (_type) {
    case UM_DISP_OLED_SSD1306: return "SSD1306-OLED";
    case UM_DISP_TFT_ST7789:   return "ST7789-TFT";
    default:                   return "NONE";
  }
}

bool UMStatusDisplay::probeOledBus(int sda, int scl, int rstPin, int vextPin) {
  if (vextPin >= 0) {
    pinMode(vextPin, OUTPUT);
    digitalWrite(vextPin, LOW); // Enable Vext on Heltec V3
    delay(20);
  }
  if (rstPin >= 0) {
    pinMode(rstPin, OUTPUT);
    digitalWrite(rstPin, LOW);
    delay(15);
    digitalWrite(rstPin, HIGH);
    delay(15);
  }

  Wire.begin(sda, scl);
  Wire.setClock(400000);

  for (uint8_t addr : {(uint8_t)0x3C, (uint8_t)0x3D}) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      _i2cAddr = addr;
      UM_DEBUG_PRINTF("[DISPLAY] Found I2C OLED @ 0x%02X (SDA=%d SCL=%d RST=%d)\n",
                      addr, sda, scl, rstPin);
      return true;
    }
  }

  Wire.end();
  if (rstPin >= 0) pinMode(rstPin, INPUT);
  return false;
}

void UMStatusDisplay::oledCommand(uint8_t cmd) {
  Wire.beginTransmission(_i2cAddr);
  Wire.write(0x00);
  Wire.write(cmd);
  Wire.endTransmission();
}

void UMStatusDisplay::oledFlush() {
  for (uint8_t page = 0; page < 8; page++) {
    oledCommand(0xB0 | page);
    oledCommand(0x00);
    oledCommand(0x10);
    for (uint16_t col = 0; col < 128; col += 16) {
      Wire.beginTransmission(_i2cAddr);
      Wire.write(0x40);
      Wire.write(&_oledBuf[page * 128 + col], 16);
      Wire.endTransmission();
    }
  }
}

void UMStatusDisplay::oledClear() {
  memset(_oledBuf, 0, sizeof(_oledBuf));
}

void UMStatusDisplay::oledDrawChar(int x, int row, char c, bool invert) {
  if (row < 0 || row >= 8 || x < 0 || x + 5 >= 128) return;
  uint8_t idx = (c >= 0x20 && c <= 0x7E) ? (uint8_t)(c - 0x20) : 0;
  for (int i = 0; i < 5; i++) {
    uint8_t colByte = pgm_read_byte(&UM_FONT_5X7[idx][i]);
    _oledBuf[row * 128 + x + i] = invert ? (uint8_t)(~colByte) : colByte;
  }
  if (x + 5 < 128) {
    _oledBuf[row * 128 + x + 5] = invert ? 0xFF : 0x00;
  }
}

void UMStatusDisplay::oledDrawText(int row, const char* text, bool invert) {
  if (row < 0 || row >= 8) return;
  if (invert) {
    memset(&_oledBuf[row * 128], 0xFF, 128);
  }
  int col = 0;
  while (text && *text && col < 21) {
    oledDrawChar(col * 6, row, *text++, invert);
    col++;
  }
}

#if !defined(UM_PLUGIN_LORA_EX) && !defined(UM_DISPLAY_DISABLE_TFT)
// --- ST7789 SPI TFT (TTGO T-Display 240x135) ---
#if defined(VSPI)
static SPIClass umTftSpi(VSPI);
#elif defined(FSPI)
static SPIClass umTftSpi(FSPI);
#else
static SPIClass umTftSpi(0);
#endif

void UMStatusDisplay::tftWriteCmd(uint8_t cmd) {
  digitalWrite(UM_TFT_DC, LOW);
  digitalWrite(UM_TFT_CS, LOW);
  umTftSpi.transfer(cmd);
  digitalWrite(UM_TFT_CS, HIGH);
}

void UMStatusDisplay::tftWriteData(uint8_t data) {
  digitalWrite(UM_TFT_DC, HIGH);
  digitalWrite(UM_TFT_CS, LOW);
  umTftSpi.transfer(data);
  digitalWrite(UM_TFT_CS, HIGH);
}

void UMStatusDisplay::tftSetWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
  // TTGO T-Display 1.14" (240x135 landscape, MADCTL=0x60) offset: x+=40, y+=53
  uint16_t xs = x0 + 40, xe = x1 + 40;
  uint16_t ys = y0 + 53, ye = y1 + 53;

  tftWriteCmd(0x2A);
  tftWriteData(xs >> 8); tftWriteData(xs & 0xFF);
  tftWriteData(xe >> 8); tftWriteData(xe & 0xFF);

  tftWriteCmd(0x2B);
  tftWriteData(ys >> 8); tftWriteData(ys & 0xFF);
  tftWriteData(ye >> 8); tftWriteData(ye & 0xFF);

  tftWriteCmd(0x2C);
}

void UMStatusDisplay::tftFillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color565) {
  if (x >= TFT_WIDTH || y >= TFT_HEIGHT || w == 0 || h == 0) return;
  if (x + w > TFT_WIDTH) w = TFT_WIDTH - x;
  if (y + h > TFT_HEIGHT) h = TFT_HEIGHT - y;

  tftSetWindow(x, y, x + w - 1, y + h - 1);
  uint8_t hi = color565 >> 8;
  uint8_t lo = color565 & 0xFF;

  uint8_t lineBuf[TFT_WIDTH * 2];
  for (uint16_t i = 0; i < w; i++) {
    lineBuf[i * 2]     = hi;
    lineBuf[i * 2 + 1] = lo;
  }

  digitalWrite(UM_TFT_DC, HIGH);
  digitalWrite(UM_TFT_CS, LOW);
  for (uint16_t row = 0; row < h; row++) {
    umTftSpi.writeBytes(lineBuf, w * 2);
  }
  digitalWrite(UM_TFT_CS, HIGH);
}

void UMStatusDisplay::tftDrawTextLine(int row, const char* text, uint16_t fg565, uint16_t bg565, uint8_t scale) {
  uint16_t cellW = 6 * scale;
  uint16_t cellH = 8 * scale;
  uint16_t y0 = (uint16_t)(row * cellH);
  if (y0 >= TFT_HEIGHT) return;
  uint16_t drawH = (y0 + cellH <= TFT_HEIGHT) ? cellH : (TFT_HEIGHT - y0);

  uint8_t lineBuf[TFT_WIDTH * 2];
  uint8_t fgHi = fg565 >> 8, fgLo = fg565 & 0xFF;
  uint8_t bgHi = bg565 >> 8, bgLo = bg565 & 0xFF;

  char padded[22];
  memset(padded, ' ', sizeof(padded));
  padded[20] = '\0';
  if (text) {
    size_t n = strlen(text);
    if (n > 20) n = 20;
    memcpy(padded, text, n);
  }

  tftSetWindow(0, y0, TFT_WIDTH - 1, y0 + drawH - 1);
  digitalWrite(UM_TFT_DC, HIGH);
  digitalWrite(UM_TFT_CS, LOW);

  for (uint16_t py = 0; py < drawH; py++) {
    uint8_t glyphRow = py / scale;
    for (uint16_t x = 0; x < TFT_WIDTH; x++) {
      uint16_t chIdx = x / cellW;
      bool on = false;
      if (chIdx < 20 && glyphRow < 7) {
        uint16_t pxInCell = (x % cellW) / scale;
        if (pxInCell < 5) {
          char c = padded[chIdx];
          uint8_t fi = (c >= 0x20 && c <= 0x7E) ? (uint8_t)(c - 0x20) : 0;
          uint8_t colBits = pgm_read_byte(&UM_FONT_5X7[fi][pxInCell]);
          on = (colBits & (1 << glyphRow)) != 0;
        }
      }
      lineBuf[x * 2]     = on ? fgHi : bgHi;
      lineBuf[x * 2 + 1] = on ? fgLo : bgLo;
    }
    umTftSpi.writeBytes(lineBuf, TFT_WIDTH * 2);
  }
  digitalWrite(UM_TFT_CS, HIGH);
}

bool UMStatusDisplay::initSt7789() {
  pinMode(UM_TFT_CS, OUTPUT);
  digitalWrite(UM_TFT_CS, HIGH);
  pinMode(UM_TFT_DC, OUTPUT);
  pinMode(UM_TFT_RST, OUTPUT);
  pinMode(UM_TFT_BL, OUTPUT);
  digitalWrite(UM_TFT_BL, HIGH); // Backlight ON

  digitalWrite(UM_TFT_RST, HIGH); delay(5);
  digitalWrite(UM_TFT_RST, LOW);  delay(20);
  digitalWrite(UM_TFT_RST, HIGH); delay(120);

  umTftSpi.begin(UM_TFT_SCLK, -1, UM_TFT_MOSI, UM_TFT_CS);
  umTftSpi.setFrequency(26000000);

  tftWriteCmd(0x01); delay(150); // SWRESET
  tftWriteCmd(0x11); delay(120); // SLPOUT
  tftWriteCmd(0x3A); tftWriteData(0x55); // 16-bit RGB565
  tftWriteCmd(0x36); tftWriteData(0x60); // Landscape (MV|MX)
  tftWriteCmd(0x21);             // INVON (required for TTGO T-Display IPS panel)
  tftWriteCmd(0x13);             // NORON
  tftWriteCmd(0x29); delay(20);  // DISPON

  tftFillRect(0, 0, TFT_WIDTH, TFT_HEIGHT, COL_BLACK);
  UM_DEBUG_PRINTLN("[DISPLAY] Initialized ST7789 240x135 TFT (TTGO T-Display pins).");
  return true;
}
#endif // !UM_PLUGIN_LORA_EX && !UM_DISPLAY_DISABLE_TFT

bool UMStatusDisplay::begin() {
  _type = UM_DISP_NONE;

#if defined(ARDUINO_heltec_wifi_lora_32_V3) || defined(ARDUINO_HELTEC_WIFI_LORA_32_V3)
  if (probeOledBus(17, 18, 21, 36)) {
    _type = UM_DISP_OLED_SSD1306;
  }
#else
  if (probeOledBus(21, 22, -1, -1)) {
    _type = UM_DISP_OLED_SSD1306;
  } else if (probeOledBus(4, 15, 16, -1)) {
    _type = UM_DISP_OLED_SSD1306;
  }
#endif

  if (_type == UM_DISP_OLED_SSD1306) {
    static const uint8_t initSeq[] = {
      0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
      0x8D, 0x14, 0x20, 0x00, 0xA1, 0xC8, 0xDA, 0x12,
      0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
    };
    for (uint8_t c : initSeq) oledCommand(c);
    oledClear();
    oledFlush();
#if UM_DISPLAY_BUTTON_PIN >= 0
    pinMode(UM_DISPLAY_BUTTON_PIN, INPUT_PULLUP);
#endif
    _on = true;
    _wakeMs = millis();
    return true;
  }

#if !defined(UM_PLUGIN_LORA_EX) && !defined(UM_DISPLAY_DISABLE_TFT)
  // No I2C OLED detected and LoRa SPI is not active -> initialize TTGO T-Display ST7789 TFT
  if (initSt7789()) {
    _type = UM_DISP_TFT_ST7789;
#if UM_DISPLAY_BUTTON_PIN >= 0
    pinMode(UM_DISPLAY_BUTTON_PIN, INPUT_PULLUP);
#endif
    _on = true;
    _wakeMs = millis();
    return true;
  }
#endif

  UM_DEBUG_PRINTLN("[DISPLAY] No OLED/TFT display detected.");
  return false;
}

uint32_t UMStatusDisplay::computeStateHash(const UMDisplayState& s, uint8_t phase) {
  uint32_t h = 2166136261u;
  auto mix = [&](uint32_t v) {
    h ^= v;
    h *= 16777619u;
  };
  auto mixStr = [&](const char* str) {
    if (!str) return;
    while (*str) mix((uint8_t)*str++);
  };
  mixStr(s.role);
  mixStr(s.channelName);
  mixStr(s.wijkIdStr);
  mixStr(s.apSsid);
  mixStr(s.ipStr);
  mixStr(s.lastEvent);
  mix(s.clientCount);
  mix(s.wifiChannel);
  mix(s.webConfigActive ? 1 : 0);
  mix(s.apRemainSec);
  mix(s.wifiConnected ? 1 : 0);
  mix(s.mqttConnected ? 1 : 0);
  mix(s.loraBand);
  mix(s.rxCount);
  mix(s.txCount);
  mix(s.fwdMeshCount);
  mix(s.fwdMqttCount);
  mix(s.fwdLoRaCount);
  mix(s.emergency112Count);
  mix(s.emergencyBanner ? 1 : 0);
  mix(phase);
  return h;
}

void UMStatusDisplay::renderOled(const UMDisplayState& s) {
  oledClear();
  char line[32];
  char hb = (_heartbeatPhase & 1) ? '*' : ' ';

  if (s.emergencyBanner) {
    oledDrawText(0, "!! 112 EMERGENCY !!  ", true);
  } else {
    snprintf(line, sizeof(line), "UM v" UM_VERSION " %-7s %c", s.role ? s.role : "NODE", hb);
    oledDrawText(0, line, true);
  }

  if (s.webConfigActive) {
    oledDrawText(1, "SETUP AP ACTIVE");
    snprintf(line, sizeof(line), "SSID:%s", s.apSsid ? s.apSsid : "UniversalMesh");
    oledDrawText(2, line);
    oledDrawText(3, "URL: 192.168.4.1");
    snprintf(line, sizeof(line), "Auto-exit: %us", (unsigned)s.apRemainSec);
    oledDrawText(4, line);
  } else {
    snprintf(line, sizeof(line), "WiFi:%-3s MQTT:%-3s C%u",
             s.wifiConnected ? "OK" : "--",
             s.mqttConnected ? "OK" : "--",
             (unsigned)s.wifiChannel);
    oledDrawText(1, line);
    snprintf(line, sizeof(line), "IP:%s", (s.ipStr && s.ipStr[0]) ? s.ipStr : "offline");
    oledDrawText(2, line);
  }

  snprintf(line, sizeof(line), "Ch:%-10s", s.channelName ? s.channelName : "default");
  oledDrawText(3 + (s.webConfigActive ? 2 : 0), line);

  if (!s.webConfigActive) {
    snprintf(line, sizeof(line), "W:%-8s C%u %s",
             (s.wijkIdStr && s.wijkIdStr[0]) ? s.wijkIdStr : "--",
             (unsigned)s.clientCount,
             (s.loraBand == 1) ? "433H" : ((s.loraBand == 2) ? "868L" : "NOW"));
    oledDrawText(4, line);
  }

  snprintf(line, sizeof(line), "TX:%-5lu RX:%-5lu", (unsigned long)s.txCount, (unsigned long)s.rxCount);
  oledDrawText(5, line);

  if (s.loraBand > 0) {
    snprintf(line, sizeof(line), "FWD M:%lu Q:%lu L:%lu",
             (unsigned long)s.fwdMeshCount, (unsigned long)s.fwdMqttCount, (unsigned long)s.fwdLoRaCount);
  } else {
    snprintf(line, sizeof(line), "FWD M:%-4lu MQTT:%-4lu",
             (unsigned long)s.fwdMeshCount, (unsigned long)s.fwdMqttCount);
  }
  oledDrawText(6, line);

  snprintf(line, sizeof(line), "%s", (s.lastEvent && s.lastEvent[0]) ? s.lastEvent : "Idle");
  oledDrawText(7, line);

  oledFlush();
}

#if !defined(UM_PLUGIN_LORA_EX) && !defined(UM_DISPLAY_DISABLE_TFT)
void UMStatusDisplay::renderTft(const UMDisplayState& s) {
  char line[32];
  char hb = (_heartbeatPhase & 1) ? '*' : ' ';

  if (s.emergencyBanner) {
    tftDrawTextLine(0, "!! 112 EMERGENCY !! ", COL_WHITE, COL_RED, 2);
  } else {
    snprintf(line, sizeof(line), "UM v" UM_VERSION " %-7s %c", s.role ? s.role : "NODE", hb);
    tftDrawTextLine(0, line, COL_WHITE, COL_NAVY, 2);
  }

  if (s.webConfigActive) {
    tftDrawTextLine(1, "SETUP AP ACTIVE", COL_YELLOW, COL_BLACK, 2);
    snprintf(line, sizeof(line), "%s", s.apSsid ? s.apSsid : "UniversalMesh");
    tftDrawTextLine(2, line, COL_CYAN, COL_BLACK, 2);
    tftDrawTextLine(3, "http://192.168.4.1", COL_WHITE, COL_BLACK, 2);
    snprintf(line, sizeof(line), "Auto-exit: %us", (unsigned)s.apRemainSec);
    tftDrawTextLine(4, line, COL_GRAY, COL_BLACK, 2);
  } else {
    snprintf(line, sizeof(line), "WiFi:%-3s MQTT:%-3s C%u",
             s.wifiConnected ? "OK" : "--",
             s.mqttConnected ? "OK" : "--",
             (unsigned)s.wifiChannel);
    tftDrawTextLine(1, line, (s.wifiConnected && s.mqttConnected) ? COL_GREEN : COL_YELLOW, COL_BLACK, 2);

    snprintf(line, sizeof(line), "IP:%s", (s.ipStr && s.ipStr[0]) ? s.ipStr : "offline");
    tftDrawTextLine(2, line, COL_WHITE, COL_BLACK, 2);

    snprintf(line, sizeof(line), "Ch:%s", s.channelName ? s.channelName : "default");
    tftDrawTextLine(3, line, COL_CYAN, COL_BLACK, 2);

    snprintf(line, sizeof(line), "W:%-8s C%u %s",
             (s.wijkIdStr && s.wijkIdStr[0]) ? s.wijkIdStr : "--",
             (unsigned)s.clientCount,
             (s.loraBand == 1) ? "433H" : ((s.loraBand == 2) ? "868L" : "NOW"));
    tftDrawTextLine(4, line, COL_CYAN, COL_BLACK, 2);
  }

  snprintf(line, sizeof(line), "TX:%-5lu RX:%-5lu", (unsigned long)s.txCount, (unsigned long)s.rxCount);
  tftDrawTextLine(5, line, COL_WHITE, COL_BLACK, 2);

  if (s.loraBand > 0) {
    snprintf(line, sizeof(line), "FWD M:%lu Q:%lu L:%lu",
             (unsigned long)s.fwdMeshCount, (unsigned long)s.fwdMqttCount, (unsigned long)s.fwdLoRaCount);
  } else {
    snprintf(line, sizeof(line), "FWD M:%-4lu MQTT:%-4lu",
             (unsigned long)s.fwdMeshCount, (unsigned long)s.fwdMqttCount);
  }
  tftDrawTextLine(6, line, COL_GREEN, COL_BLACK, 2);

  snprintf(line, sizeof(line), "> %s", (s.lastEvent && s.lastEvent[0]) ? s.lastEvent : "Idle");
  tftDrawTextLine(7, line, s.emergencyBanner ? COL_RED : COL_YELLOW, COL_BLACK, 2);
}
#endif // !UM_PLUGIN_LORA_EX && !UM_DISPLAY_DISABLE_TFT

void UMStatusDisplay::setPower(bool on) {
  if (_type == UM_DISP_NONE || on == _on) return;
  _on = on;
  if (_type == UM_DISP_OLED_SSD1306) {
    oledCommand(on ? 0xAF : 0xAE);   // display on / off (sleep), the buffer is kept
  }
#if !defined(UM_PLUGIN_LORA_EX) && !defined(UM_DISPLAY_DISABLE_TFT)
  else if (_type == UM_DISP_TFT_ST7789) {
    tftWriteCmd(on ? 0x29 : 0x28);   // DISPON / DISPOFF
    digitalWrite(UM_TFT_BL, on ? HIGH : LOW);
  }
#endif
  if (on) _lastHash = 0;             // draw the current state at once
  UM_DEBUG_PRINTF("[DISPLAY] %s\n", on ? "On" : "Off (press the button to wake)");
}

void UMStatusDisplay::wake() {
  _wakeMs = millis();
  setPower(true);
}

void UMStatusDisplay::handlePower(const UMDisplayState& state) {
#if UM_DISPLAY_BUTTON_PIN >= 0
  bool down = (digitalRead(UM_DISPLAY_BUTTON_PIN) == LOW);
  if (down && !_btnWasDown) wake();   // press (falling edge)
  _btnWasDown = down;
#endif
  if (state.emergency112Count != _last112Count) {
    if (state.emergency112Count > _last112Count) wake();   // new 112 emergency
    _last112Count = state.emergency112Count;
  }
  if (state.webConfigActive) wake();                         // setup AP: keep the SSID visible
#if UM_DISPLAY_TIMEOUT_S > 0
  if (_on && (millis() - _wakeMs >= (uint32_t)UM_DISPLAY_TIMEOUT_S * 1000UL)) setPower(false);
#endif
}

void UMStatusDisplay::render(const UMDisplayState& state, bool force) {
  if (_type == UM_DISP_NONE) return;

  handlePower(state);
  if (!_on) return;

  uint32_t now = millis();
  if (!force && (now - _lastRenderMs < 500)) return;
  if (now - _lastRenderMs >= 1000) {
    _heartbeatPhase ^= 1;
  }

  uint32_t h = computeStateHash(state, _heartbeatPhase);
  if (!force && h == _lastHash) return;

  _lastHash = h;
  _lastRenderMs = now;

  if (_type == UM_DISP_OLED_SSD1306) {
    renderOled(state);
  }
#if !defined(UM_PLUGIN_LORA_EX) && !defined(UM_DISPLAY_DISABLE_TFT)
  else if (_type == UM_DISP_TFT_ST7789) {
    renderTft(state);
  }
#endif
}

#endif // ESP32 && UM_FEATURE_DISPLAY
