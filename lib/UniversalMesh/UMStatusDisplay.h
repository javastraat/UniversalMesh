#ifndef UM_STATUS_DISPLAY_H
#define UM_STATUS_DISPLAY_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY)
  #include <Arduino.h>
  #include <Wire.h>
  #include <SPI.h>

// Display power saving: the display switches off after UM_DISPLAY_TIMEOUT_S seconds and a press on
// UM_DISPLAY_BUTTON_PIN (the PRG / BOOT button) switches it on again for that time. It also wakes by
// itself for a new 112 emergency and while the setup AP is active. 0 = always on.
#ifndef UM_DISPLAY_TIMEOUT_S
  #define UM_DISPLAY_TIMEOUT_S 60
#endif
#ifndef UM_DISPLAY_BUTTON_PIN
  #define UM_DISPLAY_BUTTON_PIN UM_WEBCONFIG_BTN_PIN   // -1 = no button
#endif

enum UMDisplayType : uint8_t {
  UM_DISP_NONE = 0,
  UM_DISP_OLED_SSD1306 = 1,
  UM_DISP_TFT_ST7789 = 2
};

struct UMDisplayState {
  const char* role;
  const char* channelName;
  const char* wijkIdStr;         // Short MAC (e.g. F7:D7:4C) or friendly name
  uint8_t     clientCount;       // Active registered clients (up to 25)
  uint8_t     wifiChannel;
  bool        webConfigActive;
  const char* apSsid;
  uint16_t    apRemainSec;
  bool        wifiConnected;
  bool        mqttConnected;
  const char* ipStr;
  uint8_t     loraBand;          // 0=none, 1=433, 2=868
  uint32_t    rxCount;
  uint32_t    txCount;
  uint32_t    fwdMeshCount;
  uint32_t    fwdMqttCount;
  uint32_t    fwdLoRaCount;
  uint32_t    emergency112Count;
  const char* lastEvent;
  bool        emergencyBanner;
};

// The SenseCAP D1L has its own screen driver (UMD1LDisplay.h) with the same interface
#if !defined(UM_BOARD_SENSECAP_D1L)

/**
 * @brief Lightweight zero-external-dependency status display driver.
 *        Auto-probes I2C SSD1306 OLED (TTGO LoRa32 V1/V2.1, T-Beam, Heltec V2/V3)
 *        and falls back to SPI ST7789 TFT (TTGO T-Display 135x240) on non-LoRa boards.
 */
class UMStatusDisplay {
  public:
    UMStatusDisplay();

    bool begin();
    void render(const UMDisplayState& state, bool force = false);

    // Display power: render() handles the timeout and the button itself; wake() is for the sketch
    // (for example on a received message).
    void wake();
    void setPower(bool on);
    bool isOn() const { return _on; }

    UMDisplayType displayType() const { return _type; }
    const char* displayName() const;

  private:
    UMDisplayType _type;
    uint8_t       _i2cAddr;
    uint8_t       _oledBuf[128 * 8];
    uint32_t      _lastRenderMs;
    uint32_t      _lastHash;
    uint8_t       _heartbeatPhase;
    bool          _on;
    uint32_t      _wakeMs;
    bool          _btnWasDown;
    uint32_t      _last112Count;

    void handlePower(const UMDisplayState& state);

    // I2C OLED helpers
    bool probeOledBus(int sda, int scl, int rstPin, int vextPin = -1);
    void oledCommand(uint8_t cmd);
    void oledFlush();
    void oledClear();
    void oledDrawChar(int x, int row, char c, bool invert = false);
    void oledDrawText(int row, const char* text, bool invert = false);
    void renderOled(const UMDisplayState& state);

#if !defined(UM_PLUGIN_LORA_EX) && !defined(UM_DISPLAY_DISABLE_TFT)
    // ST7789 240x135 TFT helpers (TTGO T-Display)
    bool initSt7789();
    void tftWriteCmd(uint8_t cmd);
    void tftWriteData(uint8_t data);
    void tftSetWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
    void tftFillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color565);
    void tftDrawTextLine(int row, const char* text, uint16_t fg565, uint16_t bg565, uint8_t scale = 2);
    void renderTft(const UMDisplayState& state);
#endif

    static uint32_t computeStateHash(const UMDisplayState& s, uint8_t phase);
};

#endif // !UM_BOARD_SENSECAP_D1L

#endif // ESP32 && UM_FEATURE_DISPLAY
#endif // UM_STATUS_DISPLAY_H
