#ifndef UM_D1L_DISPLAY_H
#define UM_D1L_DISPLAY_H

// Status screen for the SenseCAP Indicator D1L: ST7701 480x480 RGB panel (LovyanGFX), FT6336-family touch on
// the shared I2C bus, PWM backlight. Same interface as UMStatusDisplay, so the sketches use either one.
//
// Pages: Status (links, counters, last event) and Wijks (the Wijk directory); the tabs at the bottom switch
// between them. A boot screen shows from begin() until the first render() after UM_D1L_SPLASH_MS.
// Power: the backlight switches off after UM_DISPLAY_TIMEOUT_S; a touch or the button wakes it (that touch
// does nothing else), as do a new 112 emergency and the setup AP.

#include "UMBuildConfig.h"
#include "UMStatusDisplay.h"   // UMDisplayState

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
#include <Arduino.h>

#ifndef UM_DISPLAY_TIMEOUT_S
  #define UM_DISPLAY_TIMEOUT_S 60
#endif
#ifndef UM_D1L_SPLASH_MS
  #define UM_D1L_SPLASH_MS 2500
#endif
#ifndef UM_D1L_BRIGHTNESS
  #define UM_D1L_BRIGHTNESS 200   // 0..255
#endif

class UniversalMesh;

class UMD1LDisplay {
  public:
    UMD1LDisplay();

    bool begin();
    void render(const UMDisplayState& state, bool force = false);

    // The mesh, for the Wijks page, the LoRa RSSI and the Wijk name (optional)
    void setMesh(const UniversalMesh* mesh) { _mesh = mesh; }

    void wake();
    void setPower(bool on);
    bool isOn() const { return _on; }

  private:
    enum Page : uint8_t { PAGE_STATUS = 0, PAGE_WIJKS = 1, PAGE_COUNT };

    const UniversalMesh* _mesh;
    bool     _ok;
    bool     _on;
    bool     _splash;
    uint32_t _splashMs;
    uint32_t _wakeMs;
    uint32_t _lastDrawMs;
    uint32_t _lastHash;
    uint32_t _last112;
    uint8_t  _page;
    bool     _btnWasDown;
    bool     _touchOk;
    bool     _touchDown;
    bool     _swallowTouch;
    int16_t  _touchX, _touchY;
    uint32_t _lastTouchPollMs;

    void drawSplash();
    void drawFrame(const UMDisplayState& s);
    void drawHeader(const UMDisplayState& s);
    void drawStatusPage(const UMDisplayState& s, int y0, int y1);
    void drawWijksPage(int y0, int y1);
    void drawSetupPage(const UMDisplayState& s, int y0, int y1);
    void drawTabs();
    void paint(const UMDisplayState* s);

    void pollInput(uint32_t now);
    void onTap(int x, int y);
    bool readTouch(int16_t& x, int16_t& y);
    void backlight(uint8_t level);
    uint32_t stateHash(const UMDisplayState& s) const;
};

#endif
#endif // UM_D1L_DISPLAY_H
