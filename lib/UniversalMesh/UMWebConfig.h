#ifndef UM_WEB_CONFIG_H
#define UM_WEB_CONFIG_H

#include "UMBuildConfig.h"
#include "UMConfig.h"
#include "WijkDirectory.h"
#include "ClientDirectory.h"
#include "ClusterDirectory.h"

#if defined(ESP32) && defined(UM_FEATURE_WEBCONFIG)
  #include <Arduino.h>
  #include <WiFi.h>
  #include <WebServer.h>
  #include <DNSServer.h>
  #include <ESPmDNS.h>
  #include <ArduinoJson.h>
  #include "UMOta.h"
  #if !defined(UM_NO_OTA)
    #include <Update.h>
    #include <esp_ota_ops.h>
  #endif

struct UMWebStatusSnapshot {
  bool        wifiConnected;
  bool        mqttConnected;
  uint8_t     wifiChannel;
  const char* myMacStr;
  const char* homeWijkMacStr;
  const char* homeWijkName;
  bool        registered;
  uint8_t     activeClientCount;
  uint32_t    rxCount;
  uint32_t    txCount;
  uint32_t    fwdMeshCount;
  uint32_t    fwdMqttCount;
  uint32_t    blockedMqttCount;
  uint32_t    fwdLoRaCount;
  uint32_t    clusterBridgedCount;
  uint32_t    roamingForwardedCount;
  uint32_t    loraTxCount;
  uint32_t    loraRxCount;
  int16_t     lastLoRaRssi;
  const char* lastLoRaCallsign;
  uint32_t    emergency112Count;
  const char* lastEvent;
  const char* lastPublicMsg;
  const char* lastPublicFrom;
};

struct UMChatMessage {
  uint32_t id;
  uint32_t uptimeSec;
  bool     outgoing;
  bool     emergency112;
  char     channelId[24];
  char     sender[20];
  char     originWijk[18];
  char     targetWijk[18];
  char     targetClient[18];
  char     text[140];
};

using UMWebStatusProvider      = void (*)(UMWebStatusSnapshot* out);
using UMWebChatSendHandler     = bool (*)(const char* channelId,
                                          const uint8_t targetWijkMac[6],
                                          const uint8_t targetClientMac[6],
                                          const char* text,
                                          bool emergency112);
using UMWebDiscoverHandler     = bool (*)();
using UMWebRegisterWijkHandler = bool (*)(const uint8_t wijkMac[6], bool savePreferred);
// Wijk status page: ask a Wijk for its page / the last page it sent (nullptr = none; *ageMs = how long ago)
using UMWebPageRequestHandler  = bool (*)(const uint8_t wijkMac[6]);
using UMWebPageGetHandler      = const char* (*)(const uint8_t wijkMac[6], uint32_t* ageMs);
// Signed admin command (op = UM_ADMIN_OP_*) to a Wijk; returns UniversalMesh::AdminSendResult (0 = sent)
using UMWebAdminHandler        = int (*)(const uint8_t wijkMac[6], uint8_t op);
// Screenshot of the device's own screen: writes a complete BMP file to out (false = nothing written)
using UMWebScreenshotHandler   = bool (*)(Print& out);
using UMWebOtaTriggerHandler   = bool (*)(const uint8_t targetSensorMac[6],
                                          uint8_t op,
                                          const char* hwTarget,
                                          const char* url,
                                          const char* fwSha256Hex,
                                          const uint8_t targetWijkMac[6]);

/**
 * @brief Lightweight, zero-CDN Tabbed Web-UI & Captive Portal:
 *        - Tab 1 (/): Status, Channel 1 last public message, Active Clients (last 25),
 *          Discovered Wijks (5m discovery), & Telephone-Style Prefix Chat Dialer
 *        - Tab 2 (/config): HTTP Basic Auth protected (default admin/admin) 5-Channel,
 *          Node/Wijk Name, Lat/Lon, Callsign, and Admin Password NVS configuration.
 */
class UMWebConfig {
  public:
    UMWebConfig();

    bool checkBootButtonTrigger(int btnPin = UM_WEBCONFIG_BTN_PIN,
                                uint32_t holdMs = UM_WEBCONFIG_HOLD_MS);

    bool startIfNeeded(UMConfig& config,
                       int btnPin = UM_WEBCONFIG_BTN_PIN,
                       uint32_t holdMs = UM_WEBCONFIG_HOLD_MS);

    bool begin(UMConfig& config, uint32_t timeoutMs = 0);
    bool beginStation(UMConfig& config);

    void setStatusProvider(UMWebStatusProvider provider) { _statusProvider = provider; }
    void setChatSendHandler(UMWebChatSendHandler handler) { _chatSendHandler = handler; }
    void setWijkDirectory(const WijkDirectory* dir) { _wijkDir = dir; }
    void setLocalWijkDirectory(const WijkDirectory* dir) { _localWijkDir = dir; }
    void setClientDirectory(const ClientDirectory* dir) { _clientDir = dir; }
    void setClusterDirectory(const ClusterDirectory* dir) { _clusterDir = dir; }
    void setDiscoverHandler(UMWebDiscoverHandler handler) { _discoverHandler = handler; }
    void setRegisterWijkHandler(UMWebRegisterWijkHandler handler) { _registerWijkHandler = handler; }
    // Both set: the Known Wijk Routes table gets a Status button per Wijk (the Wijk status page)
    void setPageHandlers(UMWebPageRequestHandler request, UMWebPageGetHandler get) {
      _pageRequestHandler = request;
      _pageGetHandler = get;
    }
    // Set (with the page handlers): WTW repeaters in the Known Wijk Routes table get Reboot / DFU buttons
    void setAdminHandler(UMWebAdminHandler handler) { _adminHandler = handler; }
    // Set: GET /screen.bmp (web password) returns what the device's screen shows, and the status page links it
    void setScreenshotHandler(UMWebScreenshotHandler handler) { _screenshotHandler = handler; }
    void setOtaTriggerHandler(UMWebOtaTriggerHandler handler) { _otaTriggerHandler = handler; }
    void setLocalMac(const uint8_t mac[6]) { umMacCopy(_localMac, mac); }
    void setRuntimeRole(uint8_t role) { _runtimeRole = role; _runtimeRoleSet = true; }

    void addChatMessage(const char* channelId, const char* sender,
                        const uint8_t originWijkMac[6], const uint8_t targetWijkMac[6],
                        const uint8_t targetClientMac[6],
                        const char* text, bool outgoing, bool emergency112 = false);

    // Read access to the chat log (also shown on a device screen): 0 = oldest
    size_t chatCount() const { return _chatCount; }
    const UMChatMessage* chatAt(size_t index) const;
    uint32_t chatLastId() const { return _nextChatId - 1; }

    void stop();
    void update();

    bool isActive() const { return _active; }
    bool isStationMode() const { return _active && _staMode; }
    const char* apSsid() const { return _apSsid; }
    uint16_t remainingTimeoutSec() const;

  private:
    static const size_t CHAT_CAPACITY = 16;

    UMConfig*              _config;
    WebServer              _server;
    DNSServer              _dns;
    bool                   _active;
    bool                   _staMode;
    uint32_t               _startedMs;
    uint32_t               _timeoutMs;
    char                   _apSsid[32];
    uint8_t                _localMac[6];
    uint8_t                _runtimeRole;
    bool                   _runtimeRoleSet;
    UMWebStatusProvider      _statusProvider;
    UMWebChatSendHandler     _chatSendHandler;
    UMWebDiscoverHandler     _discoverHandler;
    UMWebRegisterWijkHandler _registerWijkHandler;
    UMWebPageRequestHandler  _pageRequestHandler = nullptr;
    UMWebPageGetHandler      _pageGetHandler = nullptr;
    UMWebAdminHandler        _adminHandler = nullptr;
    UMWebScreenshotHandler   _screenshotHandler = nullptr;
    UMWebOtaTriggerHandler   _otaTriggerHandler = nullptr;
    const WijkDirectory*     _wijkDir;
    const WijkDirectory*     _localWijkDir;
    const ClientDirectory*   _clientDir;
    const ClusterDirectory*  _clusterDir;

    UMChatMessage          _chatLog[CHAT_CAPACITY];
    size_t                 _chatWriteIdx;
    size_t                 _chatCount;
    uint32_t               _nextChatId;
    char                   _csrfToken[17];
    uint8_t                _authFailCount;
    uint32_t               _authLockoutUntilMs;
#if !defined(UM_NO_OTA)
    bool                   _otaAuthOk;
    bool                   _otaCsrfOk;
    bool                   _otaLockedOut;
    bool                   _otaOk;
    size_t                 _otaBytes;
    char                   _otaError[64];
#endif

    void initCsrfToken();
    void registerRoutes();
    bool isAuthLockedOut() const;
    bool checkAuthCredentials(bool recordFailure);
    bool requireAuth();
    bool checkCsrfToken();
    bool requireCsrf();
    void handleStatusPage();
    void handleConfigPage(const char* statusMsg = nullptr);
    void handleStatusJson();
    void handleChatGet();
    void handleChatPost();
    void handleDiscoverPost();
    void handleRegisterWijkPost();
    void handleWijkPagePost();
    void handleWijkPageGet();
    void handleWijkAdminPost();
    void handleScreenshot();
    void handleSave();
    void handleReset();
    void handleReboot();
    void handleApiConfigGet();
    void handleApiConfigPost();
    void handleApiTelemetryOverview();
    void handleApiMeshOta();
#if !defined(UM_NO_OTA)
    void handleOtaUpload();
    void handleOtaComplete();
#endif

    String buildHtmlHead(const char* title, bool configTabActive);
    String buildStatusHtml();
    String buildConfigHtml(const char* statusMsg = nullptr);
    static String htmlEscape(const char* in);
    static String jsonEscape(const char* in);
};

#endif // ESP32 && UM_FEATURE_WEBCONFIG
#endif // UM_WEB_CONFIG_H
