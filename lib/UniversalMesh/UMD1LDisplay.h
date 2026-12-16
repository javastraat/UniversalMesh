#ifndef UM_D1L_DISPLAY_H
#define UM_D1L_DISPLAY_H

// Screen for the SenseCAP Indicator D1L: ST7701 480x480 RGB panel, FT6336-family touch on the shared I2C bus,
// PWM backlight. Same interface as UMStatusDisplay, so the sketches use either one.
//
// Tabs: Status (links, counters, last event), Wijks (the Wijk directory), Chat (one tab per channel, a "To"
// picker, an on-screen keyboard, 112 with a confirm) and Settings (screen, Wijk name and position, Wi-Fi,
// info, restart). A boot screen shows from begin() until the first render() after UM_D1L_SPLASH_MS.
// Power: the backlight switches off after the screen timeout (Settings); a touch or the button wakes it (that
// touch does nothing else), as do a new chat message, a new 112 and the setup AP.
//
// Files: UMD1LDisplay.cpp (panel, input, Status/Wijks, frame), UMD1LChat.cpp, UMD1LSettings.cpp, UMD1LUi.h.

#include "UMBuildConfig.h"
#include "UMStatusDisplay.h"   // UMDisplayState

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
#include <Arduino.h>

#ifndef UM_D1L_SPLASH_MS
  #define UM_D1L_SPLASH_MS 2500
#endif

class UniversalMesh;
class UMWebConfig;
class UMConfig;

// Sends a chat text from the screen (and adds it to the chat log). channel: the channel name ("1", "112",
// a custom one); targetWijk 00:00:00:00:00:00 = this Wijk only; targetClient FF:FF:FF:FF:FF:FF = everyone
// in the target Wijk; emergency = a 112 to all Wijks.
typedef bool (*UMD1LChatSend)(const char* channel, const uint8_t targetWijk[6], const uint8_t targetClient[6],
                              const char* text, bool emergency);

class UMD1LDisplay {
  public:
    UMD1LDisplay();

    bool begin();
    void render(const UMDisplayState& state, bool force = false);

    // The mesh: Wijks page, LoRa RSSI, Wijk name, channels, clients (optional)
    void setMesh(UniversalMesh* mesh) { _mesh = mesh; }
    // The chat: the web config's log (shared with the web page) and the send function (optional)
    void setChat(const UMWebConfig* log, UMD1LChatSend send) { _chatLog = log; _chatSend = send; }
    // The stored configuration, for the Settings tab (optional)
    void setConfig(UMConfig* config) { _config = config; }

    // True once after boot when Settings > Info asked for the setup access point (the sketch opens it)
    static bool takeSetupApRequest();

    void wake();
    void setPower(bool on);
    bool isOn() const { return _on; }

    // Draws the current page for this state (also with the screen off) and writes it to out as a
    // 480x480 24-bit BMP; the panel itself is not touched. False before the first page (boot screen).
    bool screenshot(const UMDisplayState& state, Print& out);

  private:
    enum Page : uint8_t { PAGE_STATUS = 0, PAGE_WIJKS, PAGE_CHAT, PAGE_SETTINGS, PAGE_COUNT };
    enum Edit : uint8_t { EDIT_NONE = 0, EDIT_CHAT, EDIT_NAME, EDIT_LAT, EDIT_LON, EDIT_WIFIPASS,
                          EDIT_MQTTHOST, EDIT_MQTTPORT, EDIT_MQTTUSER, EDIT_MQTTPASS };
    enum Sub : uint8_t { SUB_NONE = 0, SUB_WIJK, SUB_WIFI, SUB_MESH, SUB_MQTT, SUB_INFO };            // Settings sub pages
    enum Confirm : uint8_t { CONFIRM_NONE = 0, CONFIRM_112, CONFIRM_RESTART, CONFIRM_SETUPAP, CONFIRM_RPT_REBOOT,
                             CONFIRM_RPT_DFU };

    struct Target {
      uint8_t wijk[6];
      uint8_t client[6];
      char    label[48];
      bool    emergency;
    };
    struct WifiNet {
      char   ssid[33];
      int8_t rssi;
      bool   open;
    };
    static const int MAX_TARGETS = 12;
    static const int MAX_NETS = 6;
    static const size_t CHAT_MAX = 120;

    UniversalMesh* _mesh;           // read for the pages; the Wijks page also starts a discovery
    const UMWebConfig*   _chatLog;
    UMD1LChatSend        _chatSend;
    UMConfig*            _config;

    bool     _ok;
    bool     _on;
    bool     _splash;
    uint32_t _splashMs;
    volatile float _splashFrac;   // boot bar 0..1
    volatile bool  _splashRun;    // the boot-bar task keeps drawing while true
    void* volatile _splashTask;   // its handle; cleared by the task on exit
    uint32_t _wakeMs;
    uint32_t _lastDrawMs;
    uint32_t _lastHash;
    uint32_t _uiVer;              // bumped on every change the frame must show
    uint8_t  _page;
    int      _y0;                 // top of the content area in the last frame (below header / 112 banner)

    // input
    bool     _btnWasDown;
    bool     _touchOk;
    bool     _touchDown;
    bool     _swallowTouch;
    bool     _holdFired;
    int16_t  _touchX, _touchY;
    uint32_t _touchDownMs;
    uint32_t _lastTouchPollMs;

    // screen settings (NVS "umd1l")
    uint8_t  _brightStep;         // 0..3
    uint8_t  _timeoutStep;        // 0 = never, 1/5/15 min

    // editor (keyboard open while _edit != EDIT_NONE)
    Edit     _edit;
    bool     _shift;
    char     _editBuf[72];        // name / lat / lon / Wi-Fi password
    char     _chatText[CHAT_MAX + 1];

    // chat
    uint8_t  _chan;               // channel slot (0 = public "1", 1 = "112", 2..4 custom)
    uint8_t  _unreadMask;         // per channel slot
    uint32_t _lastChatId;
    uint32_t _ack112;             // 112 count already seen (the banner shows above it)
    bool     _pickerOpen;
    bool     _wijkOpen;           // Wijks page: the detail of _wijkSel instead of the list
    uint8_t  _wijkSel[6];
    bool     _wijkPageView;       // the detail shows that Wijk's status page (asked over LoRa)
    uint32_t _pageAskMs;          // when the page was asked (0 = not asked)
    uint32_t _pageSeenVer;        // UniversalMesh::pageVersion() at the last frame
    uint8_t  _adminOp;            // admin command sent to the open Wijk (UM_ADMIN_OP_*), 0 = a page was asked
    Target   _target;
    Confirm  _confirm;
    char     _notice[32];         // "Sent", "Saved", ... for a moment
    uint32_t _noticeMs;

    // settings
    Sub      _sub;
    bool     _scanning;
    int      _netCount;
    WifiNet  _nets[MAX_NETS];
    char     _pickedSsid[33];

    // UMD1LDisplay.cpp
    void paint(const UMDisplayState* s);
    void drawSplash();
    static void splashTask(void* arg);
    void endSplash();
    void drawFrame(const UMDisplayState& s);
    void drawHeader(const UMDisplayState& s);
    void drawStatusPage(const UMDisplayState& s, int y0, int y1);
    void drawWijksPage(int y0, int y1);
    // UMD1LWijks.cpp
    void drawWijkDetail(int y0, int y1);
    void wijksTap(int x, int y);
    void drawSetupPage(const UMDisplayState& s, int y0, int y1);
    void drawTabs();
    void drawConfirm(int y0, int y1);
    void pollInput(uint32_t now);
    void onTap(int x, int y);
    void onHold(int x, int y);
    void confirmTap(int x, int y);
    void openPage(uint8_t page);
    bool readTouch(int16_t& x, int16_t& y);
    void backlight(uint8_t level);
    void notice(const char* text);
    bool noticeShown() const;
    uint32_t stateHash(const UMDisplayState& s) const;
    uint32_t timeoutMs() const;

    // editor (UMD1LDisplay.cpp)
    char*  editBuffer(size_t* max);
    void   startEdit(Edit kind);
    void   keyTap(char key);
    void   commitEdit();

    // UMD1LChat.cpp
    void drawChatPage(int y0, int y1);
    void drawChannelTabs(int y);
    void drawPicker(int y0, int y1);
    int  buildTargets(Target* out, int max) const;
    int  channelSlots(uint8_t* slots, int max) const;
    const char* channelLabel(uint8_t slot) const;
    void chatTap(int x, int y);
    void chatHold(int x, int y);
    void sendChat(bool confirmed);
    void checkNewChat();
    bool holdingOn112(uint32_t now, uint8_t* progress) const;

    // UMD1LSettings.cpp
    void loadScreenSettings();
    void saveScreenSettings();
    void drawSettingsPage(int y0, int y1);
    void drawSettingsList(int y0, int y1);
    void drawWifiPage(int y0, int y1);
    void drawWijkPage(int y0, int y1);
    void drawMeshPage(int y0, int y1);
    void drawMqttPage(int y0, int y1);
    void subTitle(int y0, const char* title);
    void saveConfig();
    void drawInfoPage(int y0, int y1);
    void drawEditor(int y0);
    void settingsTap(int x, int y);
    void editorTap(int x, int y);
    void settingsTick();
    void doConfirmed(Confirm c);
    void sendRepeaterAdmin(uint8_t op);   // after the confirm screen: reboot / DFU to the open Wijk
};

#endif
#endif // UM_D1L_DISPLAY_H
