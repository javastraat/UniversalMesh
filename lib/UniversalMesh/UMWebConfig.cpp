#include "UMWebConfig.h"

#if defined(ESP32) && defined(UM_FEATURE_WEBCONFIG)

#include "UMCrypto.h"
#include "UMAdmin.h"
#include <esp_wifi.h>
#include <esp_system.h>
#include <stdlib.h>

UMWebConfig::UMWebConfig()
  : _config(nullptr),
    _server(80),
    _active(false),
    _staMode(false),
    _startedMs(0),
    _timeoutMs(0),
    _runtimeRole(0),
    _runtimeRoleSet(false),
    _statusProvider(nullptr),
    _chatSendHandler(nullptr),
    _discoverHandler(nullptr),
    _registerWijkHandler(nullptr),
    _wijkDir(nullptr),
    _localWijkDir(nullptr),
    _clientDir(nullptr),
    _clusterDir(nullptr),
    _chatWriteIdx(0),
    _chatCount(0),
    _nextChatId(1),
    _authFailCount(0),
    _authLockoutUntilMs(0)
#if !defined(UM_NO_OTA)
    , _otaAuthOk(false),
    _otaCsrfOk(false),
    _otaLockedOut(false),
    _otaOk(false),
    _otaBytes(0)
#endif
{
  _apSsid[0] = '\0';
  _csrfToken[0] = '\0';
  umMacSetZero(_localMac);
  memset(_chatLog, 0, sizeof(_chatLog));
#if !defined(UM_NO_OTA)
  _otaError[0] = '\0';
#endif
}

void UMWebConfig::initCsrfToken() {
  if (_csrfToken[0] != '\0') return;
  uint32_t r1 = esp_random();
  uint32_t r2 = esp_random();
  snprintf(_csrfToken, sizeof(_csrfToken), "%08lx%08lx",
           (unsigned long)r1, (unsigned long)r2);
}

void UMWebConfig::addChatMessage(const char* channelId, const char* sender,
                                 const uint8_t originWijkMac[6], const uint8_t targetWijkMac[6],
                                 const uint8_t targetClientMac[6],
                                 const char* text, bool outgoing, bool emergency112) {
  UMChatMessage& m = _chatLog[_chatWriteIdx];
  memset(&m, 0, sizeof(m));
  m.id           = _nextChatId++;
  m.uptimeSec    = millis() / 1000UL;
  m.outgoing     = outgoing;
  m.emergency112 = emergency112;

  if (originWijkMac && !umMacIsZero(originWijkMac)) {
    umMacToString(originWijkMac, m.originWijk);
  }
  if (targetWijkMac && !umMacIsZero(targetWijkMac)) {
    umMacToString(targetWijkMac, m.targetWijk);
  }
  if (targetClientMac && !umMacIsZero(targetClientMac) && !umMacIsBroadcast(targetClientMac)) {
    umMacToString(targetClientMac, m.targetClient);
  }

  if (channelId && channelId[0]) {
    strncpy(m.channelId, channelId, sizeof(m.channelId) - 1);
  } else {
    strncpy(m.channelId, emergency112 ? UM_CHANNEL_112_NAME : UM_CHANNEL_1_NAME, sizeof(m.channelId) - 1);
  }
  if (sender && sender[0]) {
    strncpy(m.sender, sender, sizeof(m.sender) - 1);
  } else {
    strncpy(m.sender, outgoing ? "LOCAL" : "MESH", sizeof(m.sender) - 1);
  }
  if (text) {
    strncpy(m.text, text, sizeof(m.text) - 1);
  }
  _chatWriteIdx = (_chatWriteIdx + 1) % CHAT_CAPACITY;
  if (_chatCount < CHAT_CAPACITY) {
    _chatCount++;
  }
}

const UMChatMessage* UMWebConfig::chatAt(size_t index) const {
  if (index >= _chatCount) return nullptr;
  size_t oldest = (_chatWriteIdx + CHAT_CAPACITY - _chatCount) % CHAT_CAPACITY;
  return &_chatLog[(oldest + index) % CHAT_CAPACITY];
}

uint16_t UMWebConfig::remainingTimeoutSec() const {
  if (!_active || _timeoutMs == 0) return 0;
  uint32_t elapsed = millis() - _startedMs;
  if (elapsed >= _timeoutMs) return 0;
  return (uint16_t)((_timeoutMs - elapsed + 999) / 1000);
}

bool UMWebConfig::checkBootButtonTrigger(int btnPin, uint32_t holdMs) {
  pinMode(btnPin, INPUT_PULLUP);
  delay(10);
  if (digitalRead(btnPin) != LOW) {
    return false;
  }
  UM_DEBUG_PRINTF("[WEBCONFIG] BOOT pin %d held, waiting %lu ms...\n",
                  btnPin, (unsigned long)holdMs);
  uint32_t start = millis();
  while (millis() - start < holdMs) {
    if (digitalRead(btnPin) != LOW) {
      return false;
    }
    delay(25);
  }
  return true;
}

bool UMWebConfig::startIfNeeded(UMConfig& config, int btnPin, uint32_t holdMs) {
  if (checkBootButtonTrigger(btnPin, holdMs)) {
    return begin(config, 0);
  }
  if (!config.hasStoredConfig()) {
    UM_DEBUG_PRINTLN("[WEBCONFIG] NVS empty -> starting 60s auto-provisioning AP.");
    return begin(config, UM_WEBCONFIG_AUTO_TIMEOUT_MS);
  }
  return false;
}

bool UMWebConfig::isAuthLockedOut() const {
  if (_authLockoutUntilMs == 0) return false;
  return (int32_t)(millis() - _authLockoutUntilMs) < 0;
}

bool UMWebConfig::checkAuthCredentials(bool recordFailure) {
  if (isAuthLockedOut()) {
    return false;
  }
  const char* user = (_config && _config->data().webUser[0]) ? _config->data().webUser : UM_DEFAULT_WEB_USER;
  const char* pass = (_config && _config->data().webPass[0]) ? _config->data().webPass : UM_DEFAULT_WEB_PASS;
  if (_server.authenticate(user, pass)) {
    _authFailCount = 0;
    _authLockoutUntilMs = 0;
    return true;
  }
  if (recordFailure && _server.header("Authorization").length() > 0) {
    _authFailCount++;
    if (_authFailCount >= 5) {
      _authLockoutUntilMs = millis() + 30000UL;
      _authFailCount = 0;
      UM_DEBUG_PRINTLN("[WEBCONFIG] Auth lockout triggered (5 failed attempts -> 30s).");
    }
  }
  return false;
}

bool UMWebConfig::requireAuth() {
  if (isAuthLockedOut()) {
    _server.sendHeader("Retry-After", "30");
    _server.send(429, "text/plain", "Too many failed authentication attempts. Try again in 30 seconds.");
    return false;
  }
  if (!checkAuthCredentials(true)) {
    if (isAuthLockedOut()) {
      _server.sendHeader("Retry-After", "30");
      _server.send(429, "text/plain", "Too many failed authentication attempts. Try again in 30 seconds.");
      return false;
    }
    _server.requestAuthentication(BASIC_AUTH, "UniversalMesh Config", "Authentication required");
    return false;
  }
  return true;
}

bool UMWebConfig::checkCsrfToken() {
  initCsrfToken();
  // Custom header triggers CORS preflight in browsers, enabling CLI/curl automation safely
  String cliHdr = _server.header("X-UM-CLI");
  cliHdr.trim();
  if (cliHdr == "1") {
    return true;
  }
  String tok = _server.header("X-UM-CSRF");
  if (tok.length() == 0 && _server.hasArg("csrf")) {
    tok = _server.arg("csrf");
  }
  tok.trim();
  if (tok.length() != 16) return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < 16; i++) {
    diff |= (uint8_t)(tok[i] ^ _csrfToken[i]);
  }
  return diff == 0;
}

bool UMWebConfig::requireCsrf() {
  if (!checkCsrfToken()) {
    _server.send(403, "text/plain", "Forbidden: invalid or missing CSRF token. Reload /config and try again.");
    return false;
  }
  return true;
}

void UMWebConfig::registerRoutes() {
  initCsrfToken();
  static const char* kCollectedHeaders[] = {"Authorization", "X-UM-CSRF", "X-UM-CLI"};
  _server.collectHeaders(kCollectedHeaders, 3);

  _server.on("/", HTTP_GET, [this]() {
    if (!_staMode) {
      handleConfigPage();
    } else {
      handleStatusPage();
    }
  });
  _server.on("/config", HTTP_GET, [this]() { handleConfigPage(); });
  _server.on("/status", HTTP_GET, [this]() { handleStatusJson(); });
  _server.on("/chat", HTTP_GET, [this]() { handleChatGet(); });
  _server.on("/chat", HTTP_POST, [this]() { handleChatPost(); });
  _server.on("/discover", HTTP_POST, [this]() { handleDiscoverPost(); });
  _server.on("/register_wijk", HTTP_POST, [this]() { handleRegisterWijkPost(); });
  _server.on("/wijk_page", HTTP_POST, [this]() { handleWijkPagePost(); });
  _server.on("/wijk_page", HTTP_GET, [this]() { handleWijkPageGet(); });
  _server.on("/wijk_admin", HTTP_POST, [this]() { handleWijkAdminPost(); });
  _server.on("/screen.bmp", HTTP_GET, [this]() { handleScreenshot(); });
  _server.on("/save", HTTP_POST, [this]() { handleSave(); });
  _server.on("/reset", HTTP_POST, [this]() { handleReset(); });
  _server.on("/reboot", HTTP_POST, [this]() { handleReboot(); });
  _server.on("/api/config", HTTP_GET, [this]() { handleApiConfigGet(); });
  _server.on("/api/config", HTTP_POST, [this]() { handleApiConfigPost(); });
  _server.on("/api/telemetry/overview", HTTP_GET, [this]() { handleApiTelemetryOverview(); });
  _server.on("/api/mesh/ota", HTTP_POST, [this]() { handleApiMeshOta(); });
#if !defined(UM_NO_OTA)
  _server.on("/ota", HTTP_POST,
             [this]() { handleOtaComplete(); },
             [this]() { handleOtaUpload(); });
#endif
  _server.onNotFound([this]() {
    if (!_staMode) {
      handleConfigPage();
    } else {
      handleStatusPage();
    }
  });
}

bool UMWebConfig::begin(UMConfig& config, uint32_t timeoutMs) {
  _config = &config;
  _timeoutMs = timeoutMs;
  _startedMs = millis();
  _staMode = false;

  uint8_t mac[6] = {0};
  WiFi.mode(WIFI_AP);
  esp_wifi_get_mac(WIFI_IF_AP, mac);
  if (umMacIsZero(mac)) {
    esp_wifi_get_mac(WIFI_IF_STA, mac);
  }
  if (umMacIsZero(_localMac)) {
    umMacCopy(_localMac, mac);
  }

  snprintf(_apSsid, sizeof(_apSsid), "UniversalMesh-%02X%02X", mac[4], mac[5]);

  IPAddress apIp(192, 168, 4, 1);
  IPAddress netMask(255, 255, 255, 0);
  WiFi.softAPConfig(apIp, apIp, netMask);
  if (!WiFi.softAP(_apSsid)) {
    UM_DEBUG_PRINTLN("[WEBCONFIG] Failed to start SoftAP!");
    return false;
  }

  _dns.start(53, "*", apIp);
  registerRoutes();
  _server.begin();

  _active = true;
  UM_DEBUG_PRINTF("[WEBCONFIG] Captive portal active: SSID=%s URL=http://192.168.4.1\n", _apSsid);
  return true;
}

bool UMWebConfig::beginStation(UMConfig& config) {
  if (WiFi.status() != WL_CONNECTED) return false;
  if (_active && !_staMode) {
    stop();
  }
  _config = &config;
  _timeoutMs = 0;
  _startedMs = millis();
  _staMode = true;

  if (umMacIsZero(_localMac)) {
    esp_wifi_get_mac(WIFI_IF_STA, _localMac);
  }

  registerRoutes();
  _server.begin();
  _active = true;

  // Advertise over mDNS (_universalmesh._tcp) so the PC/Docker Fleet Console auto-discovers Coordinators
  char mdnsHost[20];
  snprintf(mdnsHost, sizeof(mdnsHost), "um-%02x%02x%02x", _localMac[3], _localMac[4], _localMac[5]);
  if (MDNS.begin(mdnsHost)) {
    MDNS.addService("universalmesh", "tcp", 80);
    char macTxt[18];
    umMacToString(_localMac, macTxt);
    MDNS.addServiceTxt("universalmesh", "tcp", "mac", static_cast<const char*>(macTxt));
    MDNS.addServiceTxt("universalmesh", "tcp", "name", static_cast<const char*>(config.data().nodeName));
    uint8_t effRole = _runtimeRoleSet ? _runtimeRole : config.data().role;
    MDNS.addServiceTxt("universalmesh", "tcp", "role", String((unsigned)effRole).c_str());
    MDNS.addServiceTxt("universalmesh", "tcp", "band", String((unsigned)config.data().loraBand).c_str());
    MDNS.addServiceTxt("universalmesh", "tcp", "ver", static_cast<const char*>(UM_VERSION));
    MDNS.addServiceTxt("universalmesh", "tcp", "roam", config.data().allowRoaming ? "1" : "0");
    UM_DEBUG_PRINTF("[WEBCONFIG] mDNS active: http://%s.local/ (_universalmesh._tcp)\n", mdnsHost);
  }

  UM_DEBUG_PRINTF("[WEBCONFIG] LAN Web-UI active: http://%s/ (Config tab: /config, Basic Auth)\n",
                  WiFi.localIP().toString().c_str());
  return true;
}

void UMWebConfig::stop() {
  if (!_active) return;
  _server.stop();
  if (!_staMode) {
    _dns.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    UM_DEBUG_PRINTLN("[WEBCONFIG] Portal stopped; AP disabled.");
  } else {
    UM_DEBUG_PRINTLN("[WEBCONFIG] LAN Web-UI stopped.");
  }
  _active = false;
  _staMode = false;
}

void UMWebConfig::update() {
  if (!_active) return;
  if (!_staMode) {
    _dns.processNextRequest();
  }
  _server.handleClient();

  if (!_staMode && _timeoutMs > 0 && (millis() - _startedMs >= _timeoutMs)) {
    UM_DEBUG_PRINTLN("[WEBCONFIG] Auto-timeout reached.");
    stop();
  }
}

String UMWebConfig::htmlEscape(const char* in) {
  if (!in) return "";
  String out;
  while (*in) {
    char c = *in++;
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else out += c;
  }
  return out;
}

String UMWebConfig::jsonEscape(const char* in) {
  if (!in) return "";
  String out;
  while (*in) {
    char c = *in++;
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if ((uint8_t)c >= 0x20) out += c;
  }
  return out;
}

String UMWebConfig::buildHtmlHead(const char* title, bool configTabActive) {
  const UMNodeConfig& cfg = _config->data();
  uint8_t effRole = _runtimeRoleSet ? _runtimeRole : cfg.role;
  const char* roleLabel = (effRole == 3) ? "WTW Repeater (No MQTT)"
                        : ((effRole == 2) ? (cfg.standaloneCoordinator ? "WTW Gateway (No MQTT)" : "WTW Gateway")
                        : ((effRole == 1) ? (cfg.standaloneCoordinator ? "Coordinator (No MQTT)" : "Coordinator") : "Client/Node"));
  const char* bandLabel = (cfg.loraBand == 1) ? "433 MHz HAM" : ((cfg.loraBand == 2) ? "868 MHz ISM" : "ESP-NOW");
  char macStr[18];
  umMacToString(_localMac, macStr);

  String html;
  html.reserve(2600);
  html += F("<!-- Copyright (c) 2026 by Joerg 'PD8JO' Stephan — UniversalMesh (https://github.com/johestephan/UniversalMesh) -->"
            "<!doctype html><html><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'><title>");
  html += htmlEscape(title);
  html += F("</title><style>"
            ":root{--hc:1}"
            "body{font-family:system-ui,-apple-system,sans-serif;max-width:740px;margin:0 auto;padding:18px 14px 28px;background:#050b09;color:#f0fdf6;filter:contrast(var(--hc))}"
            "html[data-hc='1'] body{background:#000;color:#fff}html[data-hc='1'] .card,html[data-hc='1'] input,html[data-hc='1'] select{background:#000;border:2px solid #34d399}"
            "body::before{content:'';position:fixed;top:0;left:0;right:0;height:3px;background:linear-gradient(90deg,#059669 0%,#34d399 30%,#3b82f6 68%,#8b5cf6 100%);z-index:99}"
            ".hdr{display:flex;justify-content:space-between;align-items:flex-start;gap:10px;flex-wrap:wrap;margin-bottom:8px}"
            "h1{font-size:1.35rem;margin:4px 0;background:linear-gradient(135deg,#34d399 0%,#60a5fa 55%,#c084fc 100%);-webkit-background-clip:text;-webkit-text-fill-color:transparent}"
            "h2{font-size:1rem;margin:0 0 8px;color:#fff}"
            ".meta{font-size:.82rem;color:#9cb8ac;margin-bottom:10px}"
            ".rtools{display:flex;align-items:center;gap:8px;margin-left:auto;flex-wrap:wrap}"
            ".hc{display:inline-flex;align-items:center;gap:6px;padding:4px 8px;background:rgba(11,24,19,.85);border:1px solid rgba(52,211,153,.32);border-radius:3px 10px 3px 10px;font-size:.76rem;color:#d1fae5}"
            ".hc input{width:76px;margin:0;padding:0;accent-color:#34d399}"
            "details.rmenu{position:relative}"
            "details.rmenu summary{list-style:none;cursor:pointer;padding:6px 12px;border-radius:3px 10px 3px 10px;background:rgba(11,24,19,.9);border:1px solid rgba(52,211,153,.38);color:#f0fdf6;font-size:.85rem;font-weight:600}"
            "details.rmenu summary::-webkit-details-marker{display:none}"
            ".rdrop{position:absolute;right:0;top:38px;min-width:190px;z-index:50;padding:6px;background:#07110d;border:1px solid rgba(52,211,153,.4);border-right:3px solid #8b5cf6;border-radius:4px 12px 4px 12px;display:flex;flex-direction:column;gap:5px;box-shadow:0 10px 24px rgba(0,0,0,.6)}"
            ".tab{padding:7px 12px;border-radius:3px 10px 3px 10px;text-decoration:none;color:#9cb8ac;background:rgba(11,24,19,.8);border:1px solid rgba(52,211,153,.18);font-size:.84rem;font-weight:600;display:block}"
            ".tab.act{background:linear-gradient(135deg,#059669 0%,#047857 50%,#1d4ed8 100%);color:#fff;border-color:rgba(52,211,153,.45)}"
            ".card{padding:14px;background:linear-gradient(160deg,rgba(13,29,23,.9) 0%,rgba(9,18,22,.94) 65%,rgba(18,13,31,.9) 100%);border:1px solid rgba(52,211,153,.16);border-left:3px solid #10b981;border-radius:4px 14px 4px 14px;margin-bottom:12px;font-size:.88rem}"
            ".pub{border-left-color:#34d399;border-color:rgba(52,211,153,.35)}"
            "label{display:block;margin-top:8px;font-size:.84rem;color:#d1fae5}"
            "input[type=text],input[type=number],input[type=password],select{width:100%;padding:7px 9px;margin-top:3px;box-sizing:border-box;background:#040807;color:#fff;border:1px solid rgba(52,211,153,.18);border-radius:4px}"
            "input:focus,select:focus{outline:none;border-color:#34d399;box-shadow:0 0 0 2px rgba(52,211,153,.18)}"
            ".chk{margin-top:8px;display:flex;align-items:center;gap:6px;font-size:.85rem;color:#f0fdf6}"
            "button{margin-top:8px;padding:8px 13px;border:1px solid transparent;border-radius:3px 10px 3px 10px;cursor:pointer;font-weight:600}"
            ".btn-p{background:linear-gradient(135deg,#059669 0%,#047857 50%,#1d4ed8 100%);border-color:rgba(52,211,153,.45);color:#fff;width:100%}"
            ".btn-b{background:linear-gradient(135deg,#059669,#2563eb);border-color:rgba(96,165,250,.4);color:#fff}"
            ".btn-s{background:rgba(11,24,19,.85);border-color:rgba(52,211,153,.32);color:#f0fdf6}.btn-d{background:rgba(220,38,38,.85);border-color:rgba(248,113,113,.45);color:#fff}"
            ".row{display:flex;gap:8px;align-items:center}.grid2{display:grid;grid-template-columns:1fr 1fr;gap:8px}"
            ".msg{padding:10px;background:rgba(16,185,129,.15);border:1px solid rgba(52,211,153,.4);border-left:3px solid #34d399;border-radius:4px 10px 4px 10px;margin-bottom:12px;color:#d1fae5}"
            ".mono{font-family:ui-monospace,monospace}"
            "table{width:100%;border-collapse:collapse;font-size:.8rem}th,td{padding:6px;border-bottom:1px solid rgba(52,211,153,.1);text-align:left}"
            "th{color:#5e7d71;font-family:ui-monospace,monospace;text-transform:uppercase;font-size:.73rem}"
            ".chatlog{height:210px;overflow-y:auto;background:#040807;border:1px solid rgba(52,211,153,.2);border-radius:4px 10px 4px 10px;padding:8px;font-family:ui-monospace,monospace;font-size:.82rem;margin-bottom:8px}"
            ".cm{margin:4px 0;padding:5px 8px;border-radius:4px;background:rgba(11,24,19,.8)}.cm.tx{border-left:3px solid #34d399}.cm.rx{border-left:3px solid #60a5fa}.cm.em{border-left:3px solid #f87171;background:rgba(127,29,29,.35)}"
            ".cm small{color:#9cb8ac;display:block}"
            ".ftr{margin-top:18px;padding-top:10px;border-top:1px solid rgba(52,211,153,.14);text-align:center;font-size:.78rem;color:#9cb8ac;font-family:ui-monospace,monospace}"
            ".ftr a{color:#34d399;text-decoration:none}"
            "</style></head><body>");

  html += F("<div class='hdr'><div><h1>UniversalMesh-LoRaEx</h1>");
  html += "<div class='meta'>v" UM_VERSION " | " + String(roleLabel) +
          " | <b>" + htmlEscape(cfg.nodeName) + "</b>" +
          " | <span class='mono'>" + String(macStr) + "</span>" +
          " | (" + String(cfg.latitude, 5) + ", " + String(cfg.longitude, 5) + ")" +
          " | " + String(bandLabel) + "</div></div>";

  // Right-aligned High Contrast slider + Collapsible Navigation Menu
  html += F("<div class='rtools'>"
            "<span class='hc'>Contrast <input type='range' id='hcSl' min='100' max='175' step='5' value='100' oninput='setHc(this.value)'></span>"
            "<details class='rmenu'><summary>Menu &#9776;</summary><div class='rdrop'>");
  html += "<a class='tab" + String(configTabActive ? "" : " act") + "' href='/'>Status &amp; Chat</a>";
  html += "<a class='tab" + String(configTabActive ? " act" : "") + "' href='/config'>Config (Auth)</a>";
  html += F("<a class='tab' href='/status' target='_blank'>Status JSON</a>"
            "<a class='tab' href='/api/telemetry/overview' target='_blank'>Telemetry Overview</a>"
            "<a class='tab' href='https://github.com/johestephan/UniversalMesh' target='_blank' rel='noopener'>GitHub &nearr;</a>"
            "</div></details></div></div>"
            "<script>function setHc(v){v=Math.max(100,Math.min(175,+v||100));document.documentElement.style.setProperty('--hc',(v/100).toFixed(2));document.documentElement.dataset.hc=v>=130?'1':'0';var s=document.getElementById('hcSl');if(s)s.value=v;try{localStorage.setItem('um_hc',v);}catch(e){}}try{var sv=localStorage.getItem('um_hc');if(sv)setHc(sv);}catch(e){}</script>");
  return html;
}

String UMWebConfig::buildStatusHtml() {
  const UMNodeConfig& cfg = _config->data();
  String html = buildHtmlHead("UniversalMesh v2 - Status", false);

  // 1. Live Status Card
  html += F("<div class='card'><h2>Node Status</h2><div id='statbox'>Loading...</div></div>");

  // 2. Public Channel 1 Last Message Card
  html += F("<div class='card pub'><h2>Channel 1 (Public) — Last Message</h2>"
            "<div id='pubbox' class='mono'>No public message yet.</div></div>");

  // 3. Active Registered Clients (Coordinators/Gateways) OR Local Wijk Registration Picker (Clients)
  if (cfg.role != 0) {
    html += F("<div class='card'><h2>Active Registered Clients (Last 25)</h2>"
              "<div id='clientbox'><small style='color:#8b949e'>No clients registered yet.</small></div></div>");
    html += F("<div class='card'><h2>ESP-NOW Cluster Peers (433 &harr; 868 &harr; MQTT)</h2>"
              "<div id='clusterbox'><small style='color:#8b949e'>No cluster peers heard yet.</small></div></div>");
  } else {
    html += F("<div class='card'><div class='row' style='justify-content:space-between;margin-bottom:6px'>"
              "<h2 style='margin:0'>Local Wijks — Register Client</h2>"
              "<div class='row' style='gap:4px'>"
              "<button type='button' class='btn-s' style='margin:0;padding:5px 9px;font-size:.8rem' onclick='discoverNow()'>Scan Local</button>"
              "<button type='button' class='btn-s' style='margin:0;padding:5px 9px;font-size:.8rem' onclick='regWijk(\"\")'>Auto</button>"
              "</div></div><div id='localwijkbox'><small style='color:#8b949e'>Scanning local ESP-NOW Wijks...</small></div></div>");
  }

  // 4. Discovered Wijks & 2-Hop Routes Card
  html += F("<div class='card'><div class='row' style='justify-content:space-between;margin-bottom:6px'>"
            "<h2 style='margin:0'>Known Wijk Routes (1–3 Hops)</h2>"
            "<button type='button' class='btn-s' style='margin:0;padding:5px 10px;font-size:.8rem' onclick='discoverNow()'>Discover / Refresh</button>"
            "</div><div id='wijkbox'>No neighbor Wijks discovered yet.</div><div id='pagebox'></div></div>");

  // 5. Telephone-Style Mesh Test Chat Card
  if (_chatSendHandler) {
    html += F("<div class='card'><h2>Mesh Test Chat (Telephone Prefix Dialer)</h2>"
              "<div class='chatlog' id='chatlog'>Loading messages...</div>"
              "<form id='chatform' method='POST' action='/chat'>"
              "<div class='grid2' style='margin-bottom:6px'>"
              "<label style='margin:0'>Channel<select id='chSel' name='channel'>");
    for (int i = 0; i < UM_MAX_CHANNELS; i++) {
      if (cfg.channels[i].enabled && cfg.channels[i].channelId[0]) {
        html += "<option value='" + htmlEscape(cfg.channels[i].channelId) + "'>Ch " + htmlEscape(cfg.channels[i].channelId);
        if (i == 0) html += " (Public)";
        else if (i == 1) html += " (Emergency 112)";
        html += "</option>";
      }
    }
    html += F("</select></label>"
              "<label style='margin:0'>Wijk Prefix (Dial)<select id='twSel' name='targetWijk'>"
              "<option value='00:00:00:00:00:00'>Local Wijk Only (no prefix)</option>"
              "<option value='FF:FF:FF:FF:FF:FF'>All Wijks (Broadcast)</option>"
              "<option value='CUSTOM'>Custom Wijk MAC (Manual)...</option>"
              "</select></label></div>"
              "<div class='row' style='margin-bottom:6px'>"
              "<input type='text' id='twManual' maxlength='17' placeholder='Manual Target Wijk MAC (e.g. 24:0A:C4:F7:D7:4C)' style='display:none;flex:1'>"
              "<input type='text' id='tc' name='targetClient' list='clientList' maxlength='17' placeholder='Optional Target Client MAC (blank = Wijk / All)' style='flex:1'>"
              "<datalist id='clientList'></datalist>"
              "</div>"
              "<div class='row'>"
              "<input type='text' id='cm' name='msg' maxlength='120' placeholder='Message...' required>"
              "<button class='btn-b' style='margin-top:3px;white-space:nowrap' type='submit'>Send</button>"
              "<button type='button' class='btn-s' style='margin-top:3px;white-space:nowrap' onclick='sendPing()'>Ping</button>"
              "</div></form></div>");
  }

  // Live auto-refresh script (zero CDN)
  html += F("<script>"
            "function esc(s){return String(s).replace(/[&<>\"']/g,m=>({'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[m]));}"
            "function shortMac(m){return m&&m.length>=17?m.slice(9):m;}"
            // WTW repeater icon: a mast with radio waves (as on the D1L)
            "const RPT_ICON='<svg width=\"15\" height=\"15\" viewBox=\"0 0 18 18\" style=\"vertical-align:-2px;margin-left:5px\" "
            "fill=\"none\" stroke=\"#58a6ff\" stroke-width=\"1.6\"><title>WTW repeater</title><circle cx=\"9\" cy=\"6\" r=\"1.6\" fill=\"#58a6ff\"/>"
            "<path d=\"M9 6v11M9 10l-4 7M9 10l4 7M5 2.5a5 5 0 0 0 0 7M13 2.5a5 5 0 0 1 0 7M2.5 1a8 8 0 0 0 0 10M15.5 1a8 8 0 0 1 0 10\"/></svg>';"
            // Distance and compass direction from this Wijk to another (both need a position)
            "function wDist(a1,o1,a2,o2){if(!a1&&!o1||!a2&&!o2)return '-';const r=Math.PI/180,"
            "dl=(a2-a1)*r,dn=(o2-o1)*r,h=Math.sin(dl/2)**2+Math.cos(a1*r)*Math.cos(a2*r)*Math.sin(dn/2)**2,"
            "m=12742000*Math.asin(Math.sqrt(h)),y=Math.sin(dn)*Math.cos(a2*r),"
            "x=Math.cos(a1*r)*Math.sin(a2*r)-Math.sin(a1*r)*Math.cos(a2*r)*Math.cos(dn),"
            "b=(Math.atan2(y,x)/r+360)%360,c=['N','NE','E','SE','S','SW','W','NW'][Math.round(b/45)%8];"
            "return (m<1000?Math.round(m)+' m':(m/1000).toFixed(m<10000?1:0)+' km')+' '+c;}"
            "function syncWijkDropdown(wijks){"
            "const sel=document.getElementById('twSel');if(!sel)return;"
            "const cur=sel.value;"
            "const opts=[{v:'00:00:00:00:00:00',t:'Local Wijk Only (no prefix)'}];"
            "(wijks||[]).forEach(w=>{if(w.role==='WTW-RPT')return;"   // no chat to a repeater: nobody reads it there
            "const via=(w.hops>1&&w.nextHopMac)?(' via '+shortMac(w.nextHopMac)):'';"
            "opts.push({v:w.wijkMac,t:w.wijkMac+(w.name?(' ('+w.name+', '+w.hops+'h'+via+')'):(' ('+w.hops+'h'+via+')'))});});"
            "opts.push({v:'FF:FF:FF:FF:FF:FF',t:'All Wijks (Broadcast)'});"
            "opts.push({v:'CUSTOM',t:'Custom Wijk MAC (Manual)...'});"
            "const sig=opts.map(o=>o.v+'|'+o.t).join(';');"
            "if(sel.dataset.sig===sig)return;sel.dataset.sig=sig;"
            "sel.innerHTML=opts.map(o=>'<option value=\"'+esc(o.v)+'\">'+esc(o.t)+'</option>').join('');"
            "if(opts.some(o=>o.v===cur))sel.value=cur;}"
            "async function regWijk(mac){"
            "const fd=new URLSearchParams();fd.set('wijkMac',mac);fd.set('save','1');"
            "await fetch('/register_wijk',{method:'POST',body:fd});setTimeout(loadStatus,1200);}"
            "async function loadStatus(){"
            "try{const r=await fetch('/status');const d=await r.json();"
            "const idLine=(d.role===0)"
            "?('<b>Client MAC:</b> <span class=\"mono\">'+esc(d.myMac)+'</span> | <b>Home Wijk:</b> '+(d.registered?('<span class=\"mono\">'+esc(d.homeWijkMac)+'</span> ('+esc(d.homeWijkName||'')+')'):'<span style=\"color:#f0883e\">Registering...</span>'))"
            ":((d.role===3)?('<b>Repeater MAC:</b> <span class=\"mono\">'+esc(d.myMac)+'</span> | <span style=\"color:#f0883e\">Repeater-only (No MQTT configured)</span>'):('<b>Wijk ID (MAC):</b> <span class=\"mono\">'+esc(d.myMac)+'</span> | <b>Clients:</b> '+d.activeClientCount+'/25'));"
            "document.getElementById('statbox').innerHTML=idLine+'<br>'"
            "+'<b>WiFi:</b> '+(d.wifiConnected?esc(d.ip):'OFF')+' (Ch '+d.wifiChannel+') | <b>MQTT:</b> '+(d.standaloneCoordinator?'Off (Standalone)':((d.mqttConnected?'OK':'OFF')+(d.mqttChannelSlot>=2?(' [Slot '+(d.mqttChannelSlot+1)+(d.mqttBoundChannel?(':'+esc(d.mqttBoundChannel)):'')+']'):'')))+' | <b>Cluster:</b> '+(d.clusterMode?('ON ('+esc(d.clusterName)+', '+((d.clusterPeers||[]).length)+' peers)'):'OFF')+'<br>'"
            "+'<b>Mesh:</b> TX '+d.tx+' | RX '+d.rx+' | Fwd Mesh '+d.fwdMesh+' | Fwd MQTT '+d.fwdMqtt+(d.blockedMqtt?(' (Filtered '+d.blockedMqtt+')'):'')+' | Cluster '+d.clusterBridged+' | Roam '+d.roamingForwarded+' | 112: '+d.emergency112+'<br>'"
            "+'<b>LoRa:</b> '+(d.loraWtwEnabled?('TX '+d.loraTx+' | RX '+d.loraRx+' | Fwd '+d.fwdLoRa+' | RSSI '+d.lastLoRaRssi+' dBm'+(d.lastLoRaCallsign?(' ('+esc(d.lastLoRaCallsign)+')'):'')):'Disabled (Local Coordinator fallback)')+'<br>'"
            "+'<b>Last Event:</b> '+esc(d.lastEvent)+' &nbsp;<a href=\"/status\" style=\"color:#58a6ff\">[JSON]</a>'"
            "+(scrOn?' <a href=\"/screen.bmp\" target=\"_blank\" style=\"color:#58a6ff\">[Screen]</a>':'');"
            "const pub=d.lastPublicMsg?('<b>['+esc(d.lastPublicFrom||'?')+']</b> '+esc(d.lastPublicMsg)):'No Channel 1 message yet.';"
            "document.getElementById('pubbox').innerHTML=pub;"
            "const lb=document.getElementById('localwijkbox');"
            "if(lb){if(!d.localWijks||!d.localWijks.length){lb.innerHTML='<small style=\"color:#8b949e\">No local Wijks heard on ESP-NOW yet. Click Scan Local.</small>';}"
            "else{lb.innerHTML='<table><tr><th>Local Wijk MAC</th><th>Name</th><th>Clients</th><th>Action</th></tr>'+d.localWijks.map(w=>{"
            "const cur=(d.registered&&d.homeWijkMac===w.wijkMac);"
            "const btn=cur?'<b style=\"color:#3fb950\">Registered</b>':'<button type=\"button\" class=\"btn-b\" style=\"margin:0;padding:4px 8px;font-size:.78rem\" onclick=\"regWijk(\\''+esc(w.wijkMac)+'\\')\">Register</button>';"
            "return '<tr><td class=\"mono\"><b>'+esc(w.wijkMac)+'</b></td><td>'+esc(w.name||'-')+'</td><td>'+w.clients+'</td><td>'+btn+'</td></tr>';}).join('')+'</table>';}}"
            "const cb=document.getElementById('clientbox');"
            "if(cb){if(!d.activeClients||!d.activeClients.length){cb.innerHTML='<small style=\"color:#8b949e\">No clients registered yet.</small>';}"
            "else{cb.innerHTML='<table><tr><th>Client MAC</th><th>Name</th><th>Location</th><th>FW</th><th>Msgs</th><th>Age</th></tr>'+d.activeClients.map(c=>"
            "'<tr><td class=\"mono\"><b>'+esc(c.mac)+'</b></td><td>'+esc(c.name||'-')+'</td><td>'+(c.isRoaming?('<span style=\"color:#58a6ff\">Roam via '+esc(shortMac(c.viaWijkMac||''))+'</span>'):'Local')+'</td><td>'+esc(c.fwVersion||'-')+(c.otaState?(' ('+esc(c.otaState)+')'):'')+'</td><td>'+c.msgs+'</td><td>'+c.ageSec+'s</td></tr>').join('')+'</table>';}}"
            "const clb=document.getElementById('clusterbox');"
            "if(clb){if(!d.clusterMode){clb.innerHTML='<small style=\"color:#8b949e\">Cluster Mode disabled (strict isolated Wijk mode). Enable in /config.</small>';}"
            "else if(!d.clusterPeers||!d.clusterPeers.length){clb.innerHTML='<small style=\"color:#8b949e\">Cluster \"'+esc(d.clusterName)+'\" active — waiting for co-located 433/868/MQTT peers on Ch '+d.wifiChannel+'...</small>';}"
            "else{clb.innerHTML='<table><tr><th>Peer MAC</th><th>Name</th><th>Band / Transport</th><th>MQTT</th><th>RSSI</th><th>Age</th></tr>'+d.clusterPeers.map(p=>"
            "'<tr><td class=\"mono\"><b>'+esc(p.mac)+'</b></td><td>'+esc(p.name||'-')+'</td><td>'+esc(p.band)+'</td><td>'+(p.mqtt?'<b style=\"color:#3fb950\">OK</b>':'-')+'</td><td>'+p.rssi+' dBm</td><td>'+p.ageSec+'s</td></tr>').join('')+'</table>';}}"
            "const dl=document.getElementById('clientList');"
            "if(dl&&d.activeClients){dl.innerHTML=d.activeClients.map(c=>'<option value=\"'+esc(c.mac)+'\">'+esc(c.name||c.mac)+'</option>').join('');}"
            "const wb=document.getElementById('wijkbox');"
            "if(!d.knownWijks||!d.knownWijks.length){wb.innerHTML='<small style=\"color:#8b949e\">No neighbor Wijks responded yet.</small>';}"
            // One cell for name + MAC (short, full one on hover), short route text, no breaks inside a value; the table
            // scrolls sideways inside the card if it still does not fit
            "else{wb.innerHTML='<div style=\"overflow-x:auto\"><table><tr><th>Wijk</th><th>Route</th><th>Role</th><th>Signal</th><th>Distance</th><th>Clients</th><th>Age</th>'+(pageOn?'<th></th>':'')+'</tr>'+d.knownWijks.map(w=>{"
            "const rt=(w.hops<=1)?'Direct':(w.hops+'h via '+shortMac(w.nextHopMac||'?'));"
            // Signal: of the Wijk itself when direct, else of the next hop that told us about it (greyed)
            "const sg=(w.rssi||w.rssi===0)?((w.hops<=1)?w.rssi+' dBm':'<span style=\"color:#8b949e\" title=\"signal of the next hop\">'+w.rssi+' dBm</span>'):'-';"
            "const ds=wDist(d.lat,d.lon,w.lat,w.lon);"
            "const bt=(lbl,fn)=>'<button type=\"button\" class=\"btn-s\" style=\"margin:2px 4px 2px 0;padding:4px 8px;font-size:.78rem\" data-mac=\"'+esc(w.wijkMac)+'\" data-name=\"'+esc(w.name||'')+'\" onclick=\"'+fn+'\">'+lbl+'</button>';"
            "const pg=pageOn?'<td>'+bt('Status','askPage(this)')+((adminOn&&w.role==='WTW-RPT')?bt('Reboot','sendAdmin(this,\\'reboot\\')')+bt('DFU','sendAdmin(this,\\'dfu\\')'):'')+'</td>':'';"
            "const nw='<td style=\"white-space:nowrap\">';"
            "return '<tr>'+nw+'<b>'+esc(w.name||shortMac(w.wijkMac))+'</b>'+(w.role==='WTW-RPT'?RPT_ICON:'')"
            "+'<br><small class=\"mono\" style=\"color:#8b949e\" title=\"'+esc(w.wijkMac)+'\">'+esc(shortMac(w.wijkMac))+'</small></td>'"
            "+nw+esc(rt)+'</td>'+nw+esc(w.role||'-')+'</td>'+nw+sg+'</td>'+nw+esc(ds)+'</td><td>'+w.clients+'</td>'+nw+w.ageSec+'s</td>'+pg+'</tr>';}).join('')+'</table></div>';}"
            "syncWijkDropdown(d.knownWijks);"
            "}catch(e){}}"
            "async function discoverNow(){await fetch('/discover',{method:'POST'});setTimeout(loadStatus,1200);}");

  // Wijk status page: ask over LoRa, then look for the answer every 2 s for up to 20 s
  html += _pageRequestHandler && _pageGetHandler ? F("var pageOn=1;") : F("var pageOn=0;");
  html += _adminHandler ? F("var adminOn=1;") : F("var adminOn=0;");
  html += _screenshotHandler ? F("var scrOn=1;") : F("var scrOn=0;");
  html += F("let pageT=null;"
            "async function askPage(b){const mac=b.dataset.mac,nm=b.dataset.name||mac;"
            "const pb=document.getElementById('pagebox');clearInterval(pageT);"
            "pb.innerHTML='<p><small style=\"color:#58a6ff\">Asking '+esc(nm)+' for its status over LoRa...</small></p>';"
            "let r={};try{r=await(await fetch('/wijk_page',{method:'POST',body:new URLSearchParams({wijkMac:mac})})).json();}catch(e){}"
            "if(!r.ok){pb.innerHTML='<p><small style=\"color:#f85149\">Could not send the request.</small></p>';return;}"
            "pollPage(mac,nm,'status');}"
            "async function sendAdmin(b,op){const mac=b.dataset.mac,nm=b.dataset.name||mac;"
            "const q=op==='dfu'?'Put '+nm+' into Bluetooth update mode?\\n\\nIt stops relaying and waits for a firmware update over Bluetooth, '"
            "+'from anyone nearby, until someone updates it or it is power-cycled. Only do this with the DFU app ready nearby.'"
            ":'Reboot '+nm+'?';if(!confirm(q))return;"
            "const pb=document.getElementById('pagebox');clearInterval(pageT);"
            "pb.innerHTML='<p><small style=\"color:#58a6ff\">Sending '+op+' to '+esc(nm)+' over LoRa...</small></p>';"
            "let r={};try{r=await(await fetch('/wijk_admin',{method:'POST',headers:{'X-UM-CLI':'1'},body:new URLSearchParams({wijkMac:mac,op:op})})).json();}catch(e){}"
            "if(!r.ok){pb.innerHTML='<p><small style=\"color:#f85149\">Not sent: '+esc(r.error||'no answer from this Wijk (log in?)')+'</small></p>';return;}"
            "pollPage(mac,nm,'answer to '+op);}"
            "function pollPage(mac,nm,what){const pb=document.getElementById('pagebox');"
            "const t0=Date.now();"
            "const show=(g,note)=>'<p style=\"margin:10px 0 4px\"><b>'+esc(nm)+'</b> <small style=\"color:#8b949e\">'+note+'</small></p>'"
            "+'<pre style=\"background:#0d1117;border:1px solid #30363d;border-radius:6px;padding:8px;white-space:pre-wrap;margin:0\">'+esc(g.text)+'</pre>';"
            "pageT=setInterval(async()=>{const el=(Date.now()-t0)/1000;let g={};"
            "try{g=await(await fetch('/wijk_page?wijkMac='+encodeURIComponent(mac))).json();}catch(e){}"
            "if(g.ok&&g.ageSec<=el+1){clearInterval(pageT);pb.innerHTML=show(g,what+', received '+g.ageSec+'s ago');}"
            "else if(el>20){clearInterval(pageT);pb.innerHTML='<p><small style=\"color:#d29922\">No answer from '+esc(nm)+': out of range, or no '+what+'.</small></p>'"
            "+(g.ok?show(g,'older page, received '+g.ageSec+'s ago'):'');}},2000);}");

  if (_chatSendHandler) {
    html += F("document.getElementById('chSel').addEventListener('change',e=>{"
              "const tw=document.getElementById('twSel');const tm=document.getElementById('twManual');"
              "if(e.target.value==='112'){tw.value='FF:FF:FF:FF:FF:FF';tw.disabled=true;tm.style.display='none';}"
              "else{tw.disabled=false;tm.style.display=(tw.value==='CUSTOM')?'block':'none';}});"
              "document.getElementById('twSel').addEventListener('change',e=>{"
              "document.getElementById('twManual').style.display=(e.target.value==='CUSTOM')?'block':'none';});"
              "async function loadChat(){"
              "try{const r=await fetch('/chat');const d=await r.json();const box=document.getElementById('chatlog');"
              "if(!d.messages.length){box.innerHTML='<small style=\"color:#8b949e\">No messages yet.</small>';return;}"
              "box.innerHTML=d.messages.map(m=>{"
              "const cls=m.em?'cm em':(m.tx?'cm tx':'cm rx');"
              "const dir=m.tx?'TX':'RX';"
              "const dst=m.em?' -> ALL WIJKS':(m.toWijk?(' -> '+esc(m.toWijk)+(m.toClient?('/'+esc(m.toClient)):'')):(' -> LOCAL'+(m.toClient?('/'+esc(m.toClient)):'')));"
              "return '<div class=\"'+cls+'\"><small>['+dir+' Ch '+esc(m.ch)+'] '+esc(m.sender)+(m.fromWijk?(' @'+esc(m.fromWijk)):'')+dst+' ('+m.t+'s)</small>'+esc(m.text)+'</div>';"
              "}).join('');box.scrollTop=box.scrollHeight;}catch(e){}}"
              "async function postChat(msg){"
              "const fd=new URLSearchParams();"
              "const ch=document.getElementById('chSel').value;"
              "const twSel=document.getElementById('twSel').value;"
              "const twVal=(ch==='112')?'FF:FF:FF:FF:FF:FF':((twSel==='CUSTOM')?document.getElementById('twManual').value.trim():twSel);"
              "fd.set('channel',ch);fd.set('msg',msg);fd.set('targetWijk',twVal||'00:00:00:00:00:00');"
              "const tc=document.getElementById('tc').value.trim();if(tc)fd.set('targetClient',tc);"
              "if(ch==='112')fd.set('emergency','1');"
              "await fetch('/chat',{method:'POST',body:fd});await loadChat();await loadStatus();}"
              "document.getElementById('chatform').addEventListener('submit',async e=>{"
              "e.preventDefault();const inp=document.getElementById('cm');if(!inp.value.trim())return;"
              "const t=inp.value.trim();inp.value='';await postChat(t);});"
              "function sendPing(){const tw=document.getElementById('twSel');const lbl=(tw.value==='CUSTOM')?document.getElementById('twManual').value.trim():(tw.options[tw.selectedIndex]?.text||'Local');postChat('PING -> '+lbl);}"
              "loadChat();setInterval(loadChat,2000);");
  }

  html += F("loadStatus();setInterval(loadStatus,2500);</script>"
            "<footer class='ftr'>&copy; 2026 by Joerg 'PD8JO' Stephan &nbsp;|&nbsp; "
            "<a href='https://github.com/johestephan/UniversalMesh' target='_blank' rel='noopener'>GitHub: johestephan/UniversalMesh</a></footer>"
            "</body></html>");
  return html;
}

String UMWebConfig::buildConfigHtml(const char* statusMsg) {
  initCsrfToken();
  const UMNodeConfig& cfg = _config->data();
  String html = buildHtmlHead("UniversalMesh v2 - Config", true);
  char macStr[18];
  umMacToString(_localMac, macStr);

  if (statusMsg && statusMsg[0]) {
    html += "<div class='msg'>" + htmlEscape(statusMsg) + "</div>";
  }

  bool isDefaultAdmin = (strcmp(cfg.webUser, UM_DEFAULT_WEB_USER) == 0 &&
                         strcmp(cfg.webPass, UM_DEFAULT_WEB_PASS) == 0);
  if (isDefaultAdmin) {
    html += F("<div class='card' style='background:#2c1416;border-color:#f85149'>"
              "<b style='color:#ff7b72'>Security Warning:</b> Default Web Config credentials "
              "(<code>admin</code> / <code>admin</code>) are still active. Change the password below!</div>");
  }

  html += "<form method='POST' action='/save'><input type='hidden' name='csrf' value='" + String(_csrfToken) + "'>";

  // Node & Location Card
  html += F("<div class='card'><h2>Identity &amp; Location</h2>");
  html += "<label>" + String(cfg.role == 0 ? "Client ID (Hardware MAC)" : "Wijk ID (Coordinator MAC)") +
          "<input type='text' class='mono' value='" + String(macStr) + "' readonly></label>";
  html += "<label>Friendly Name (Wijk / Client Label)<input type='text' name='nodeName' maxlength='23' value='" + htmlEscape(cfg.nodeName) + "' required></label>";
  if (cfg.role == 0) {
    html += "<label>Home Wijk MAC (Owner Wijk &mdash; where Wijk-Channel data routes even while roaming)<input type='text' class='mono' name='ownerWijk' maxlength='17' placeholder='AA:BB:CC:DD:EE:FF' value='" + htmlEscape(cfg.ownerWijkMac) + "'></label>";
    html += "<label>Preferred Local Serving Wijk MAC (blank = auto-select nearest)<input type='text' class='mono' name='prefWijk' maxlength='17' placeholder='AA:BB:CC:DD:EE:FF' value='" + htmlEscape(cfg.preferredWijkMac) + "'></label>";
  }
  html += F("<div class='grid2'>");
  html += "<label>Latitude<input type='text' name='lat' value='" + String(cfg.latitude, 6) + "'></label>";
  html += "<label>Longitude<input type='text' name='lon' value='" + String(cfg.longitude, 6) + "'></label>";
  html += F("</div><div class='grid2'>");
  html += "<label>HAM Callsign (433 MHz)<input type='text' name='callsign' maxlength='15' value='" + htmlEscape(cfg.callsign) + "'></label>";
  html += "<label>Wi-Fi / ESP-NOW Ch (1-13)<input type='number' name='wifiCh' min='1' max='13' value='" + String(cfg.wifiChannel) + "' required></label>";
  html += F("</div><div class='grid2'>");
  html += "<label>Max LoRa Hops (1-7)<input type='number' name='maxHops' min='1' max='7' value='" + String(cfg.maxLoRaHops) + "' required></label>";
  html += "<label class='chk' style='margin-top:24px'><input type='checkbox' name='ham112' value='1'";
  if (cfg.hamEmergency112Relay) html += " checked";
  html += F("> 433 MHz 112 Relay</label></div></div>");

  // ESP-NOW Cluster Mode & LoRa WTW Fallback Card (Coordinators & Gateways)
  if (cfg.role != 0) {
    html += F("<div class='card'><h2>ESP-NOW Cluster Mode &amp; LoRa WTW</h2>");
    html += F("<label class='chk'><input type='checkbox' name='clusterMode' value='1'");
    if (cfg.clusterMode) html += " checked";
    html += F("> Enable ESP-NOW Cluster Mode (bridge co-located 433 MHz, 868 MHz &amp; MQTT coordinators)</label>");
    html += "<label>Cluster Name (co-located peers must match)<input type='text' name='clusterName' maxlength='15' value='" + htmlEscape(cfg.clusterName) + "'></label>";
    if (cfg.loraBand != 0) {
      html += F("<label class='chk'><input type='checkbox' name='loraWtwEnabled' value='1'");
      if (cfg.loraWtwEnabled) html += " checked";
      html += F("> Enable LoRa WTW Radio (uncheck to fall back to local ESP-NOW / MQTT Coordinator)</label>");
    }
    html += F("<label class='chk'><input type='checkbox' name='allowRoaming' value='1'");
    if (cfg.allowRoaming) html += " checked";
    html += F("> Allow Roaming Passthrough (868 MHz ISM &mdash; forward opaque encrypted Wijk-Channel packets for visiting sensors)</label>");
    html += F("</div>");
  }

  // 5-Channel Configuration Card
  html += F("<div class='card'><h2>Channels (Public 1, Emergency 112, Wijk/Home Channel, + 2 Custom)</h2>");
  for (int i = 0; i < UM_MAX_CHANNELS; i++) {
    const UMChannelSlot& s = cfg.channels[i];
    bool locked = (i < 2);
    html += "<div style='padding:8px;margin-bottom:8px;border:1px solid " +
            String(i == UM_WIJK_CHANNEL_SLOT ? "#1f6feb" : "#30363d") +
            ";border-radius:4px;background:#0d1117'>";
    if (i == 0) {
      html += F("<b>Slot 1 &mdash; Channel 1 (Default Public)</b>");
    } else if (i == 1) {
      html += F("<b style='color:#ff7b72'>Slot 2 &mdash; Channel 112 (Emergency &mdash; Always Broadcast to All Wijks)</b>");
    } else if (i == UM_WIJK_CHANNEL_SLOT) {
      html += "<label class='chk' style='margin:0 0 6px'><input type='checkbox' name='c" + String(i) + "_en' value='1'" +
              String(s.enabled ? " checked" : "") + "> <b style='color:#58a6ff'>Slot 3 &mdash; Wijk / Home Channel (Owner Default: Sensors, MQTT &amp; OTA)</b></label>";
    } else {
      html += "<label class='chk' style='margin:0 0 6px'><input type='checkbox' name='c" + String(i) + "_en' value='1'" +
              String(s.enabled ? " checked" : "") + "> <b>Custom / Shared Slot " + String(i + 1) + "</b></label>";
    }

    if (!locked) {
      html += F("<div class='grid2'>");
      html += "<label>Channel Name / ID<input type='text' name='c" + String(i) + "_id' maxlength='23' value='" + htmlEscape(s.channelId) + "'></label>";
      html += "<label>Salt<input type='text' name='c" + String(i) + "_sl' maxlength='31' value='" + htmlEscape(s.salt) + "'></label>";
      html += F("</div>");
      html += "<label>Channel Key (" + String(s.key[0] ? "configured &mdash; blank = keep" : "blank = use Network Key") +
              ")<input type='password' name='c" + String(i) + "_ky' maxlength='32' value=''></label>";
      if (s.key[0]) {
        html += "<label class='chk' style='margin:2px 0 4px'><input type='checkbox' name='c" + String(i) + "_ck' value='1'> Clear slot key</label>";
      }
    }
    html += "<label>MQTT Endpoint (topic prefix or host:port/topic)<input type='text' name='c" + String(i) + "_mq' maxlength='63' value='" + htmlEscape(s.mqttEndpoint) + "'></label>";
    html += F("</div>");
  }
  html += F("<div style='padding:8px;margin-top:8px;border:1px solid #30363d;border-radius:4px;background:#0d1117'>"
            "<b>Private Network Key (Custom Channels 2&ndash;4)</b>");
  html += String(cfg.networkKey[0]
                 ? "<div class='meta' style='color:#3fb950;margin:4px 0'>Status: Custom Network Key configured (isolates Custom Channels 2&ndash;4).</div>"
                 : "<div class='meta' style='color:#f0883e;margin:4px 0'>Status: Using public default base key. Set a shared secret below for private Custom Channels 2&ndash;4. (Public Ch 1 &amp; 112 remain open by design.)</div>");
  html += F("<label>New Network Key (blank = keep current, max 32 chars)<input type='password' name='networkKey' maxlength='32' value=''></label>"
            "<label class='chk'><input type='checkbox' name='clearNetworkKey' value='1'> Clear custom Network Key (revert to default)</label>"
            "</div>");
  html += F("<div style='padding:8px;margin-top:8px;border:1px solid #30363d;border-radius:4px;background:#0d1117'>"
            "<b>Repeater Admin Key</b>");
  html += String(cfg.adminKey[0]
                 ? "<div class='meta' style='color:#3fb950;margin:4px 0'>Status: set. WTW repeaters with the same key take Reboot / DFU from this Wijk.</div>"
                 : "<div class='meta' style='color:#8b949e;margin:4px 0'>Status: not set. Set the same passphrase here and on the repeater (serial: <code>set adminkey ...</code>) to reboot it or start its Bluetooth update remotely.</div>");
  html += F("<label>New Admin Key (blank = keep current, max 32 chars)<input type='password' name='adminKey' maxlength='32' value=''></label>"
            "<label class='chk'><input type='checkbox' name='clearAdminKey' value='1'> Clear Admin Key</label>"
            "</div></div>");

  // Wi-Fi & MQTT Network Override Card (enables zero-code Web-Flasher setup via Captive Portal)
  html += F("<div class='card'><h2>Wi-Fi &amp; MQTT (NVS Override — Optional)</h2><div class='grid2'>");
  html += "<label>Wi-Fi SSID<input type='text' name='wifiSsid' maxlength='32' placeholder='Leave blank for secrets.h' value='" + htmlEscape(cfg.wifiSsid) + "'></label>";
  html += F("<label>Wi-Fi Password (blank = keep)<input type='password' name='wifiPass' maxlength='64' value=''></label>");
  html += F("</div>");
  if (cfg.role != 0) {
    html += F("<label class='chk'><input type='checkbox' name='standaloneCoord' value='1'");
    if (cfg.standaloneCoordinator) html += " checked";
    html += F("> Standalone Coordinator (No MQTT &mdash; skip MQTT and still accept local clients, chat &amp; hotspots)</label>");
    html += F("<div class='grid2'>");
    html += "<label>MQTT Broker Host/IP<input type='text' name='mqttBroker' maxlength='63' placeholder='e.g. 192.168.1.10' value='" + htmlEscape(cfg.mqttBroker) + "'></label>";
    html += "<label>MQTT Port<input type='number' name='mqttPort' min='1' max='65535' value='" + String(cfg.mqttPort) + "'></label>";
    html += F("</div><div class='grid2'>");
    html += "<label>MQTT User<input type='text' name='mqttUser' maxlength='64' value='" + htmlEscape(cfg.mqttUser) + "'></label>";
    html += F("<label>MQTT Password (blank = keep)<input type='password' name='mqttPass' maxlength='64' value=''></label>");
    html += F("</div>");
    html += F("<label>MQTT Channel Binding (Anti-Flood &amp; Authenticated/Encrypted-Only Filter)<select name='mqttChannelSlot'>");
    for (int i = UM_WIJK_CHANNEL_SLOT; i < UM_MAX_CHANNELS; i++) {
      const UMChannelSlot& s = cfg.channels[i];
      String chDesc = s.channelId[0] ? ("\"" + htmlEscape(s.channelId) + "\"") : String("(not configured)");
      if (!s.enabled) chDesc += " [disabled]";
      String slotLbl = (i == UM_WIJK_CHANNEL_SLOT)
        ? ("Wijk / Home Channel (Slot 3) ONLY &mdash; " + chDesc + " [Recommended]")
        : ("Custom Slot " + String(i + 1) + " only &mdash; " + chDesc + " (AES-128 + HMAC Auth)");
      html += "<option value='" + String(i) + "'" + String(cfg.mqttChannelSlot == i ? " selected" : "") + ">" + slotLbl + "</option>";
    }
    html += "<option value='-1'" + String(cfg.mqttChannelSlot < 0 ? " selected" : "") +
            ">All Channels (Unrestricted / Legacy &mdash; includes Public Ch 1 &amp; 112)</option>";
    html += F("</select></label>");
    if (cfg.mqttChannelSlot >= UM_WIJK_CHANNEL_SLOT && cfg.mqttChannelSlot < UM_MAX_CHANNELS) {
      const UMChannelSlot& bs = cfg.channels[cfg.mqttChannelSlot];
      if (!bs.enabled || !bs.channelId[0]) {
        html += "<div class='meta' style='color:#f0883e;margin-top:4px'>Warning: Bound Slot " +
                String(cfg.mqttChannelSlot + 1) + " is disabled or has no Channel Name &mdash; configure &amp; enable your Wijk/Home Channel above so packets can reach MQTT.</div>";
      } else if (!bs.key[0] && !bs.salt[0] && !cfg.networkKey[0]) {
        html += "<div class='meta' style='color:#f0883e;margin-top:4px'>Warning: Bound Slot " +
                String(cfg.mqttChannelSlot + 1) + " (\"" + htmlEscape(bs.channelId) +
                "\") has no Key, Salt, or Private Network Key &mdash; set a Key or Salt above before MQTT publishing is allowed.</div>";
      } else {
        html += "<div class='meta' style='color:#3fb950;margin-top:4px'>Locked to Slot " +
                String(cfg.mqttChannelSlot + 1) + " (\"" + htmlEscape(bs.channelId) +
                "\"): only AES-128 encrypted + HMAC-SHA256 authenticated frames reach MQTT. Public Ch 1, 112, HAM plaintext, and v1 are blocked from MQTT.</div>";
      }
    } else {
      html += F("<div class='meta' style='color:#f0883e;margin-top:4px'>Unrestricted mode: open channels (1 &amp; 112) will also publish to MQTT. Bind to your Wijk/Home Channel (Slot 3) for production brokers like Home Assistant.</div>");
    }
  }
  html += F("</div>");

  // Community Telemetry Overview Opt-In Card (Future Central Map/DB)
  if (cfg.role != 0) {
    html += F("<div class='card'><h2>Community Telemetry Overview (Opt-In)</h2>");
    html += F("<label class='chk'><input type='checkbox' name='ctelOptIn' value='1'");
    if (cfg.communityTelemetryOptIn) html += " checked";
    html += F("> Opt in to share non-private Wijk overview metadata (name, coordinates, band, neighbor links) with a central UniversalMesh map/database</label>");
    html += "<label>Collector Endpoint URL (optional, leave blank until configured)<input type='text' name='ctelUrl' maxlength='95' placeholder='https://telemetry.example.org/api/v1/wijk' value='" + htmlEscape(cfg.communityTelemetryUrl) + "'></label>";
    html += F("<div class='meta'>Strictly opt-in (OFF by default). Never transmits sensor payloads, channel keys/salts, credentials, or private messages. Preview live payload at <a href='/api/telemetry/overview' style='color:#58a6ff'>/api/telemetry/overview</a>.</div></div>");
  }

  // Admin Basic Auth Card
  html += F("<div class='card'><h2>Web Config Protection (HTTP Basic Auth)</h2><div class='grid2'>");
  html += "<label>Username<input type='text' name='webUser' maxlength='23' value='" + htmlEscape(cfg.webUser) + "' required></label>";
  html += F("<label>New Password (blank = keep)<input type='password' name='webPass' maxlength='23' value=''></label>");
  html += F("</div><label class='chk'><input type='checkbox' name='lockStatusPage' value='1'");
  if (cfg.lockStatusPage) html += " checked";
  html += F("> Require Basic Auth for Status, Chat &amp; JSON API (<code>/</code>, <code>/status</code>, <code>/chat</code>)</label></div>");

  html += F("<button class='btn-p' type='submit'>Save Configuration to NVS</button></form>");

#if !defined(UM_NO_OTA)
  const esp_partition_t* runPart = esp_ota_get_running_partition();
  const char* partLabel = (runPart && runPart->label[0]) ? runPart->label : "app";
  uint32_t freeKb = ESP.getFreeSketchSpace() / 1024UL;
  html += F("<div class='card' style='margin-top:12px'><h2>Firmware Update (OTA)</h2>");
  html += "<div class='meta'>Running: <b>v" UM_VERSION "</b> | Partition: <span class='mono'>" + String(partLabel) +
          "</span> | Free OTA slot: <b>" + String((unsigned long)freeKb) + " KB</b></div>";
  html += F("<div class='row'>"
            "<input type='file' id='otaFile' accept='.bin' style='flex:1;color:#c9d1d9'>"
            "<button type='button' id='otaBtn' class='btn-b' style='margin:0;white-space:nowrap' onclick='uploadOta()'>Upload .bin</button>"
            "</div>"
            "<progress id='otaProg' value='0' max='100' style='width:100%;margin-top:8px;display:none'></progress>"
            "<div id='otaMsg' class='meta' style='margin-top:6px'>Select a compiled <code>firmware.bin</code> (not factory.bin) or upload via <code>curl -u &lt;user&gt;:&lt;pass&gt; -H \"X-UM-CLI: 1\" -F firmware=@firmware.bin http://&lt;ip&gt;/ota</code>.</div>"
            "<script>"
            "function uploadOta(){"
            "const f=document.getElementById('otaFile').files[0];"
            "if(!f){alert('Choose a .bin file first');return;}"
            "const p=document.getElementById('otaProg'),m=document.getElementById('otaMsg'),b=document.getElementById('otaBtn');"
            "p.style.display='block';p.value=0;b.disabled=true;m.textContent='Uploading '+f.name+' ('+Math.round(f.size/1024)+' KB)...';"
            "const x=new XMLHttpRequest();x.open('POST','/ota',true);x.setRequestHeader('X-UM-CSRF','");
  html += String(_csrfToken);
  html += F("');"
            "x.upload.onprogress=e=>{if(e.lengthComputable){const pct=Math.round(e.loaded*100/e.total);p.value=pct;m.textContent='Flashing '+pct+'%...';}};"
            "x.onload=()=>{b.disabled=false;try{const r=JSON.parse(x.responseText);"
            "if(r.ok){p.value=100;m.innerHTML='<b style=\"color:#3fb950\">OTA complete! Rebooting... reloading in 10s.</b>';setTimeout(()=>location.href='/',10000);}"
            "else{m.innerHTML='<b style=\"color:#f85149\">OTA failed: '+(r.error||x.status)+'</b>';}}"
            "catch(e){m.innerHTML='<b style=\"color:#f85149\">OTA error (HTTP '+x.status+')</b>';}};"
            "x.onerror=()=>{b.disabled=false;m.innerHTML='<b style=\"color:#f85149\">Connection lost during upload.</b>';};"
            "const fd=new FormData();fd.append('firmware',f,f.name);x.send(fd);}"
            "</script></div>");
#endif

  html += "<div class='row' style='margin-top:8px'>"
          "<form style='flex:1' method='POST' action='/reboot'><input type='hidden' name='csrf' value='" + String(_csrfToken) + "'><button class='btn-s' style='width:100%' type='submit'>Reboot</button></form>"
          "<form style='flex:1' method='POST' action='/reset'><input type='hidden' name='csrf' value='" + String(_csrfToken) + "'><button class='btn-d' style='width:100%' type='submit'>Reset Defaults</button></form>"
          "</div><footer class='ftr'>&copy; 2026 by Joerg 'PD8JO' Stephan &nbsp;|&nbsp; "
          "<a href='https://github.com/johestephan/UniversalMesh' target='_blank' rel='noopener'>GitHub: johestephan/UniversalMesh</a></footer></body></html>";
  return html;
}

void UMWebConfig::handleStatusPage() {
  if (_config && _config->data().lockStatusPage && !requireAuth()) return;
  _server.send(200, "text/html", buildStatusHtml());
}

void UMWebConfig::handleConfigPage(const char* statusMsg) {
  if (!requireAuth()) return;
  _server.send(200, "text/html", buildConfigHtml(statusMsg));
}

void UMWebConfig::handleStatusJson() {
  if (_config && _config->data().lockStatusPage && !requireAuth()) return;
  const UMNodeConfig& cfg = _config->data();
  UMWebStatusSnapshot st = {};
  if (_statusProvider) _statusProvider(&st);

  char fallbackMac[18];
  umMacToString(_localMac, fallbackMac);
  const char* myMac = (st.myMacStr && st.myMacStr[0]) ? st.myMacStr : fallbackMac;
  uint8_t activeClients = _clientDir ? (uint8_t)_clientDir->count() : st.activeClientCount;

  String json;
  json.reserve(2400);
  json += "{";
  json += "\"version\":\"" UM_VERSION "\",";
#if !defined(UM_NO_OTA)
  const esp_partition_t* stPart = esp_ota_get_running_partition();
  json += "\"otaEnabled\":true,";
  json += "\"otaPartition\":\"" + jsonEscape((stPart && stPart->label[0]) ? stPart->label : "app") + "\",";
  json += "\"freeSketchKB\":" + String((unsigned long)(ESP.getFreeSketchSpace() / 1024UL)) + ",";
#else
  json += "\"otaEnabled\":false,";
#endif
  uint8_t effRole = _runtimeRoleSet ? _runtimeRole : cfg.role;
  json += "\"role\":" + String((unsigned)effRole) + ",";
  json += "\"nodeName\":\"" + jsonEscape(cfg.nodeName) + "\",";
  json += "\"myMac\":\"" + jsonEscape(myMac) + "\",";
  json += "\"homeWijkMac\":\"" + jsonEscape(st.homeWijkMacStr ? st.homeWijkMacStr : "") + "\",";
  json += "\"homeWijkName\":\"" + jsonEscape(st.homeWijkName ? st.homeWijkName : "") + "\",";
  json += "\"preferredWijkMac\":\"" + jsonEscape(cfg.preferredWijkMac) + "\",";
  json += "\"ownerWijkMac\":\"" + jsonEscape(cfg.ownerWijkMac) + "\",";
  json += "\"registered\":" + String(st.registered ? "true" : "false") + ",";
  json += "\"activeClientCount\":" + String((unsigned)activeClients) + ",";
  json += "\"channel\":\"" + jsonEscape(cfg.channel) + "\",";
  json += "\"wijkChannel\":\"" + jsonEscape(cfg.channels[UM_WIJK_CHANNEL_SLOT].channelId) + "\",";
  json += "\"wijkChannelEnabled\":" + String(cfg.channels[UM_WIJK_CHANNEL_SLOT].enabled ? "true" : "false") + ",";
  json += "\"loraBand\":" + String((unsigned)cfg.loraBand) + ",";
  json += "\"lat\":" + String(cfg.latitude, 6) + ",";
  json += "\"lon\":" + String(cfg.longitude, 6) + ",";
  json += "\"ham112\":" + String(cfg.hamEmergency112Relay ? "true" : "false") + ",";
  json += "\"clusterMode\":" + String(cfg.clusterMode ? "true" : "false") + ",";
  json += "\"clusterName\":\"" + jsonEscape(cfg.clusterName) + "\",";
  json += "\"loraWtwEnabled\":" + String(cfg.loraWtwEnabled ? "true" : "false") + ",";
  json += "\"standaloneCoordinator\":" + String(cfg.standaloneCoordinator ? "true" : "false") + ",";
  json += "\"allowRoaming\":" + String(cfg.allowRoaming ? "true" : "false") + ",";
  json += "\"communityTelemetryOptIn\":" + String(cfg.communityTelemetryOptIn ? "true" : "false") + ",";
  json += "\"communityTelemetryUrl\":\"" + jsonEscape(cfg.communityTelemetryUrl) + "\",";
  json += "\"hasNetworkKey\":" + String(cfg.networkKey[0] ? "true" : "false") + ",";
  json += "\"lockStatusPage\":" + String(cfg.lockStatusPage ? "true" : "false") + ",";
  json += "\"wifiConnected\":" + String(st.wifiConnected ? "true" : "false") + ",";
  json += "\"ip\":\"" + (st.wifiConnected ? WiFi.localIP().toString() : String("")) + "\",";
  json += "\"wifiChannel\":" + String(st.wifiChannel) + ",";
  json += "\"mqttConnected\":" + String(st.mqttConnected ? "true" : "false") + ",";
  json += "\"mqttChannelSlot\":" + String((int)cfg.mqttChannelSlot) + ",";
  const char* boundCh = (cfg.mqttChannelSlot >= 2 && cfg.mqttChannelSlot < UM_MAX_CHANNELS)
                        ? cfg.channels[cfg.mqttChannelSlot].channelId : "";
  json += "\"mqttBoundChannel\":\"" + jsonEscape(boundCh) + "\",";
  json += "\"tx\":" + String((unsigned long)st.txCount) + ",";
  json += "\"rx\":" + String((unsigned long)st.rxCount) + ",";
  json += "\"fwdMesh\":" + String((unsigned long)st.fwdMeshCount) + ",";
  json += "\"fwdMqtt\":" + String((unsigned long)st.fwdMqttCount) + ",";
  json += "\"blockedMqtt\":" + String((unsigned long)st.blockedMqttCount) + ",";
  json += "\"fwdLoRa\":" + String((unsigned long)st.fwdLoRaCount) + ",";
  json += "\"clusterBridged\":" + String((unsigned long)st.clusterBridgedCount) + ",";
  json += "\"roamingForwarded\":" + String((unsigned long)st.roamingForwardedCount) + ",";
  json += "\"loraTx\":" + String((unsigned long)st.loraTxCount) + ",";
  json += "\"loraRx\":" + String((unsigned long)st.loraRxCount) + ",";
  json += "\"lastLoRaRssi\":" + String((int)st.lastLoRaRssi) + ",";
  json += "\"lastLoRaCallsign\":\"" + jsonEscape(st.lastLoRaCallsign ? st.lastLoRaCallsign : "") + "\",";
  json += "\"strictLoRaWtw\":" + String(UM_STRICT_WTW_LORA ? "true" : "false") + ",";
  json += "\"emergency112\":" + String((unsigned long)st.emergency112Count) + ",";
  json += "\"lastEvent\":\"" + jsonEscape(st.lastEvent ? st.lastEvent : "Idle") + "\",";
  json += "\"lastPublicMsg\":\"" + jsonEscape(st.lastPublicMsg ? st.lastPublicMsg : "") + "\",";
  json += "\"lastPublicFrom\":\"" + jsonEscape(st.lastPublicFrom ? st.lastPublicFrom : "") + "\",";

  uint32_t now = millis();
  json += "\"activeClients\":[";
  if (_clientDir) {
    for (size_t i = 0; i < _clientDir->count(); i++) {
      const UMClientEntry* c = _clientDir->at(i);
      if (!c) continue;
      if (i > 0) json += ",";
      char cMac[18], vMac[18];
      umMacToString(c->clientMac, cMac);
      umMacToString(c->viaWijkMac, vMac);
      uint32_t ageSec = (uint32_t)(now - c->lastSeenMs) / 1000UL;
      json += "{\"mac\":\"" + String(cMac) + "\"" +
              ",\"name\":\"" + jsonEscape(c->nodeName) + "\"" +
              ",\"isRoaming\":" + String(c->isRoaming ? "true" : "false") +
              ",\"viaWijkMac\":\"" + String(c->isRoaming ? vMac : "") + "\"" +
              ",\"hwTarget\":\"" + jsonEscape(c->hwTarget) + "\"" +
              ",\"fwVersion\":\"" + jsonEscape(c->fwVersion) + "\"" +
              ",\"otaState\":\"" + String(c->hasOtaInfo ? umOtaStateName(c->otaState) : "") + "\"" +
              ",\"otaDetail\":\"" + jsonEscape(c->otaDetail) + "\"" +
              ",\"msgs\":" + String((unsigned long)c->msgCount) +
              ",\"ageSec\":" + String((unsigned long)ageSec) + "}";
    }
  }
  json += "],";

  json += "\"clusterPeers\":[";
  if (_clusterDir) {
    for (size_t i = 0; i < _clusterDir->count(); i++) {
      const UMClusterPeerEntry* p = _clusterDir->at(i);
      if (!p) continue;
      if (i > 0) json += ",";
      char pMac[18];
      umMacToString(p->peerMac, pMac);
      const char* bandLbl = (p->loraBand == 1 && p->loraWtwActive) ? "433 MHz HAM"
                          : ((p->loraBand == 2 && p->loraWtwActive) ? "868 MHz ISM" : "ESP-NOW / MQTT");
      uint32_t ageSec = (uint32_t)(now - p->lastSeenMs) / 1000UL;
      json += "{\"mac\":\"" + String(pMac) + "\"" +
              ",\"name\":\"" + jsonEscape(p->nodeName) + "\"" +
              ",\"band\":\"" + String(bandLbl) + "\"" +
              ",\"mqtt\":" + String(p->mqttConnected ? "true" : "false") +
              ",\"lora\":" + String(p->loraWtwActive ? "true" : "false") +
              ",\"clients\":" + String((unsigned)p->clientCount) +
              ",\"rssi\":" + String((int)p->rssi) +
              ",\"ageSec\":" + String((unsigned long)ageSec) + "}";
    }
  }
  json += "],";

  json += "\"localWijks\":[";
  if (_localWijkDir) {
    for (size_t i = 0; i < _localWijkDir->count(); i++) {
      const UMWijkEntry* e = _localWijkDir->at(i);
      if (!e) continue;
      if (i > 0) json += ",";
      char wMac[18];
      umMacToString(e->wijkMac, wMac);
      uint32_t ageSec = (uint32_t)(now - e->lastSeenMs) / 1000UL;
      json += "{\"wijkMac\":\"" + String(wMac) + "\"" +
              ",\"name\":\"" + jsonEscape(e->wijkName) + "\"" +
              ",\"clients\":" + String((unsigned)e->clientCount) +
              ",\"rssi\":" + String((int)e->rssi) +
              ",\"ageSec\":" + String((unsigned long)ageSec) + "}";
    }
  }
  json += "],";

  json += "\"knownWijks\":[";
  if (_wijkDir) {
    for (size_t i = 0; i < _wijkDir->count(); i++) {
      const UMWijkEntry* e = _wijkDir->at(i);
      if (!e) continue;
      if (i > 0) json += ",";
      char wMac[18], nhMac[18];
      umMacToString(e->wijkMac, wMac);
      umMacToString(e->nextHopMac, nhMac);
      const char* rLbl = (e->role == 3) ? "WTW-RPT" : (e->role == 2) ? "WTW-GW" : ((e->role == 1) ? "COORD" : "NODE");
      uint32_t ageSec = (uint32_t)(now - e->lastSeenMs) / 1000UL;
      json += "{\"wijkMac\":\"" + String(wMac) + "\"" +
              ",\"nextHopMac\":\"" + String(nhMac) + "\"" +
              ",\"name\":\"" + jsonEscape(e->wijkName) + "\"" +
              ",\"lat\":" + String(e->latitude(), 6) +
              ",\"lon\":" + String(e->longitude(), 6) +
              ",\"role\":\"" + String(rLbl) + "\"" +
              ",\"clients\":" + String((unsigned)e->clientCount) +
              ",\"hops\":" + String((unsigned)e->hops) +
              ",\"rssi\":" + String((int)e->rssi) +
              ",\"ageSec\":" + String((unsigned long)ageSec) + "}";
    }
  }
  json += "]}";
  _server.send(200, "application/json", json);
}

void UMWebConfig::handleChatGet() {
  if (_config && _config->data().lockStatusPage && !requireAuth()) return;
  const UMNodeConfig& cfg = _config->data();
  char myMac[18];
  umMacToString(_localMac, myMac);
  String json;
  json.reserve(2400);
  json += "{\"myMac\":\"" + String(myMac) + "\"" +
          ",\"nodeName\":\"" + jsonEscape(cfg.nodeName) + "\"" +
          ",\"channel\":\"" + jsonEscape(cfg.channel) + "\",\"messages\":[";

  size_t startIdx = (_chatCount == CHAT_CAPACITY) ? _chatWriteIdx : 0;
  for (size_t i = 0; i < _chatCount; i++) {
    const UMChatMessage& m = _chatLog[(startIdx + i) % CHAT_CAPACITY];
    if (i > 0) json += ",";
    json += "{\"id\":" + String((unsigned long)m.id) +
            ",\"t\":" + String((unsigned long)m.uptimeSec) +
            ",\"ch\":\"" + jsonEscape(m.channelId) + "\"" +
            ",\"fromWijk\":\"" + jsonEscape(m.originWijk) + "\"" +
            ",\"toWijk\":\"" + jsonEscape(m.targetWijk) + "\"" +
            ",\"toClient\":\"" + jsonEscape(m.targetClient) + "\"" +
            ",\"tx\":" + String(m.outgoing ? "true" : "false") +
            ",\"em\":" + String(m.emergency112 ? "true" : "false") +
            ",\"sender\":\"" + jsonEscape(m.sender) + "\"" +
            ",\"text\":\"" + jsonEscape(m.text) + "\"}";
  }
  json += "]}";
  _server.send(200, "application/json", json);
}

void UMWebConfig::handleChatPost() {
  if (_config && _config->data().lockStatusPage && !requireAuth()) return;
  if (!_chatSendHandler) {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"chat disabled\"}");
    return;
  }
  String msg = _server.hasArg("msg") ? _server.arg("msg") : "";
  msg.trim();
  if (msg.length() == 0) {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"empty message\"}");
    return;
  }
  String ch = _server.hasArg("channel") ? _server.arg("channel") : String(UM_CHANNEL_1_NAME);
  ch.trim();
  if (ch.length() == 0) ch = UM_CHANNEL_1_NAME;

  uint8_t targetWijk[6]   = {0}; // Default = 00..00 (Local Wijk only)
  uint8_t targetClient[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

  if (_server.hasArg("targetWijk")) {
    String tw = _server.arg("targetWijk");
    tw.trim();
    if (tw.length() > 0) {
      umParseMacString(tw.c_str(), targetWijk);
    }
  }
  if (_server.hasArg("targetClient")) {
    String tc = _server.arg("targetClient");
    tc.trim();
    if (tc.length() > 0) {
      uint8_t parsed[6];
      if (umParseMacString(tc.c_str(), parsed) && !umMacIsZero(parsed)) {
        umMacCopy(targetClient, parsed);
      }
    }
  }

  bool emergency = (ch == UM_CHANNEL_112_NAME) ||
                   (_server.hasArg("emergency") && _server.arg("emergency") != "0");
  if (emergency) {
    ch = UM_CHANNEL_112_NAME;
    umMacSetBroadcast(targetWijk);
    umMacSetBroadcast(targetClient);
  }

  bool sent = _chatSendHandler(ch.c_str(), targetWijk, targetClient, msg.c_str(), emergency);
  if (sent) {
    addChatMessage(ch.c_str(), "LOCAL", _localMac, targetWijk, targetClient, msg.c_str(), true, emergency);
  } else {
    String failTxt = "[TX FAILED] " + msg;
    addChatMessage(ch.c_str(), "LOCAL", _localMac, targetWijk, targetClient, failTxt.c_str(), true, emergency);
  }

  _server.send(200, "application/json", sent ? "{\"ok\":true}" : "{\"ok\":false}");
}

void UMWebConfig::handleDiscoverPost() {
  if (_config && _config->data().lockStatusPage && !requireAuth()) return;
  bool ok = _discoverHandler ? _discoverHandler() : false;
  _server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

// Wijk status page: POST asks the Wijk (wijkMac) for its page over LoRa; GET returns the last page it sent
void UMWebConfig::handleWijkPagePost() {
  if (_config && _config->data().lockStatusPage && !requireAuth()) return;
  uint8_t mac[6] = {0};
  bool ok = _pageRequestHandler && _server.hasArg("wijkMac") && umParseMacString(_server.arg("wijkMac").c_str(), mac) &&
            _pageRequestHandler(mac);
  _server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

void UMWebConfig::handleWijkPageGet() {
  if (_config && _config->data().lockStatusPage && !requireAuth()) return;
  uint8_t mac[6] = {0};
  uint32_t ageMs = 0;
  const char* text = nullptr;
  if (_pageGetHandler && _server.hasArg("wijkMac") && umParseMacString(_server.arg("wijkMac").c_str(), mac)) {
    text = _pageGetHandler(mac, &ageMs);
  }
  if (!text) {
    _server.send(200, "application/json", "{\"ok\":false}");
    return;
  }
  String json = "{\"ok\":true,\"ageSec\":" + String(ageMs / 1000UL) + ",\"text\":\"" + jsonEscape(text) + "\"}";
  _server.send(200, "application/json", json);
}

namespace {
// Streams what a screenshot handler writes as HTTP chunks
class UMChunkPrint : public Print {
  public:
    explicit UMChunkPrint(WebServer& s) : _s(s) {}
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t* b, size_t n) override {
      _s.sendContent((const char*)b, n);
      return n;
    }
  private:
    WebServer& _s;
};
}  // namespace

// The device's screen as a BMP: always behind the web password (it can show chat and settings)
void UMWebConfig::handleScreenshot() {
  if (!requireAuth()) return;
  if (!_screenshotHandler) {
    _server.send(404, "text/plain", "no screen");
    return;
  }
  _server.sendHeader("Cache-Control", "no-store");
  _server.sendHeader("Content-Disposition", "inline; filename=\"screen.bmp\"");
  _server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  _server.send(200, "image/bmp", "");
  UMChunkPrint out(_server);
  _screenshotHandler(out);
  _server.sendContent("");   // last chunk
}

// Admin command to a Wijk (reboot / Bluetooth update mode on a WTW repeater): always behind the web password
void UMWebConfig::handleWijkAdminPost() {
  if (!requireAuth() || !requireCsrf()) return;
  uint8_t mac[6] = {0};
  String op = _server.arg("op");
  uint8_t code = op == "reboot" ? UM_ADMIN_OP_REBOOT : op == "dfu" ? UM_ADMIN_OP_DFU_BLE : 0;
  if (!_adminHandler || !code || !_server.hasArg("wijkMac") || !umParseMacString(_server.arg("wijkMac").c_str(), mac)) {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"bad request\"}");
    return;
  }
  static const char* const kErr[] = {"", "no admin key set (Config)", "clock not set yet (no NTP)", "bad target",
                                     "send failed (duty cycle?)"};
  int r = _adminHandler(mac, code);
  if (r == 0) {
    _server.send(200, "application/json", "{\"ok\":true}");
  } else {
    String err = (r > 0 && r < 5) ? kErr[r] : "error";
    _server.send(200, "application/json", "{\"ok\":false,\"error\":\"" + err + "\"}");
  }
}

void UMWebConfig::handleRegisterWijkPost() {
  if (_config && _config->data().lockStatusPage && !requireAuth()) return;
  if (!_registerWijkHandler) {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"unsupported\"}");
    return;
  }
  uint8_t wijkMac[6] = {0};
  if (_server.hasArg("wijkMac")) {
    String wm = _server.arg("wijkMac");
    wm.trim();
    if (wm.length() > 0 && wm != "auto") {
      umParseMacString(wm.c_str(), wijkMac);
    }
  }
  bool savePref = _server.hasArg("save") && _server.arg("save") != "0";
  bool ok = _registerWijkHandler(wijkMac, savePref);
  _server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

void UMWebConfig::handleSave() {
  if (!requireAuth()) return;
  if (!requireCsrf()) return;
  if (!_config) {
    _server.send(500, "text/plain", "Config unavailable");
    return;
  }

  UMNodeConfig next = _config->data();
  if (_server.hasArg("nodeName")) {
    String nm = _server.arg("nodeName");
    nm.trim();
    if (nm.length() > 0) {
      strncpy(next.nodeName, nm.c_str(), sizeof(next.nodeName) - 1);
      next.nodeName[sizeof(next.nodeName) - 1] = '\0';
    }
  }
  if (_server.hasArg("ownerWijk")) {
    String ow = _server.arg("ownerWijk");
    ow.trim();
    ow.toUpperCase();
    uint8_t parsed[6] = {0};
    if (ow.length() > 0 && umParseMacString(ow.c_str(), parsed) && !umMacIsZero(parsed) && !umMacIsBroadcast(parsed)) {
      umMacToString(parsed, next.ownerWijkMac);
    } else {
      next.ownerWijkMac[0] = '\0';
    }
  }
  if (_server.hasArg("prefWijk")) {
    String pw = _server.arg("prefWijk");
    pw.trim();
    pw.toUpperCase();
    uint8_t parsed[6] = {0};
    if (pw.length() > 0 && umParseMacString(pw.c_str(), parsed) && !umMacIsZero(parsed) && !umMacIsBroadcast(parsed)) {
      umMacToString(parsed, next.preferredWijkMac);
    } else {
      next.preferredWijkMac[0] = '\0';
    }
  }
  if (_server.hasArg("lat")) {
    next.latitude = strtof(_server.arg("lat").c_str(), nullptr);
  }
  if (_server.hasArg("lon")) {
    next.longitude = strtof(_server.arg("lon").c_str(), nullptr);
  }
  if (_server.hasArg("callsign")) {
    strncpy(next.callsign, _server.arg("callsign").c_str(), sizeof(next.callsign) - 1);
    next.callsign[sizeof(next.callsign) - 1] = '\0';
  }
  if (_server.hasArg("maxHops")) {
    next.maxLoRaHops = (uint8_t)constrain(_server.arg("maxHops").toInt(), 1, 7);
  }
  if (_server.hasArg("wifiCh")) {
    next.wifiChannel = (uint8_t)constrain(_server.arg("wifiCh").toInt(), 1, 13);
  }
  next.hamEmergency112Relay = _server.hasArg("ham112");
  if (next.role != 0) {
    next.clusterMode = _server.hasArg("clusterMode");
    if (_server.hasArg("clusterName")) {
      String cn = _server.arg("clusterName");
      cn.trim();
      if (cn.length() > 0) {
        strncpy(next.clusterName, cn.c_str(), sizeof(next.clusterName) - 1);
        next.clusterName[sizeof(next.clusterName) - 1] = '\0';
      }
    }
    if (next.loraBand != 0) {
      next.loraWtwEnabled = _server.hasArg("loraWtwEnabled");
    }
    next.allowRoaming = _server.hasArg("allowRoaming");
    next.standaloneCoordinator = _server.hasArg("standaloneCoord");
    next.communityTelemetryOptIn = _server.hasArg("ctelOptIn");
    if (_server.hasArg("ctelUrl")) {
      String cu = _server.arg("ctelUrl");
      cu.trim();
      strncpy(next.communityTelemetryUrl, cu.c_str(), sizeof(next.communityTelemetryUrl) - 1);
      next.communityTelemetryUrl[sizeof(next.communityTelemetryUrl) - 1] = '\0';
    }
  }

  // Save 5-channel slots
  for (int i = 0; i < UM_MAX_CHANNELS; i++) {
    String pfx = "c" + String(i) + "_";
    if (i >= 2) {
      next.channels[i].enabled = _server.hasArg(pfx + "en");
      if (_server.hasArg(pfx + "id")) {
        strncpy(next.channels[i].channelId, _server.arg(pfx + "id").c_str(), sizeof(next.channels[i].channelId) - 1);
        next.channels[i].channelId[sizeof(next.channels[i].channelId) - 1] = '\0';
      }
      if (_server.hasArg(pfx + "sl")) {
        strncpy(next.channels[i].salt, _server.arg(pfx + "sl").c_str(), sizeof(next.channels[i].salt) - 1);
        next.channels[i].salt[sizeof(next.channels[i].salt) - 1] = '\0';
      }
      if (_server.hasArg(pfx + "ck")) {
        next.channels[i].key[0] = '\0';
      } else if (_server.hasArg(pfx + "ky")) {
        String ky = _server.arg(pfx + "ky");
        ky.trim();
        if (ky.length() > 0) {
          strncpy(next.channels[i].key, ky.c_str(), sizeof(next.channels[i].key) - 1);
          next.channels[i].key[sizeof(next.channels[i].key) - 1] = '\0';
        }
      }
    }
    if (_server.hasArg(pfx + "mq")) {
      strncpy(next.channels[i].mqttEndpoint, _server.arg(pfx + "mq").c_str(), sizeof(next.channels[i].mqttEndpoint) - 1);
      next.channels[i].mqttEndpoint[sizeof(next.channels[i].mqttEndpoint) - 1] = '\0';
    }
  }

  // Wi-Fi & MQTT NVS overrides
  if (_server.hasArg("wifiSsid")) {
    String s = _server.arg("wifiSsid");
    s.trim();
    strncpy(next.wifiSsid, s.c_str(), sizeof(next.wifiSsid) - 1);
    next.wifiSsid[sizeof(next.wifiSsid) - 1] = '\0';
  }
  if (_server.hasArg("wifiPass")) {
    String wp = _server.arg("wifiPass");
    if (wp.length() > 0) {
      strncpy(next.wifiPass, wp.c_str(), sizeof(next.wifiPass) - 1);
      next.wifiPass[sizeof(next.wifiPass) - 1] = '\0';
    }
  }
  if (_server.hasArg("mqttBroker")) {
    String mb = _server.arg("mqttBroker");
    mb.trim();
    strncpy(next.mqttBroker, mb.c_str(), sizeof(next.mqttBroker) - 1);
    next.mqttBroker[sizeof(next.mqttBroker) - 1] = '\0';
  }
  if (_server.hasArg("mqttPort")) {
    int mp = _server.arg("mqttPort").toInt();
    if (mp > 0 && mp <= 65535) next.mqttPort = (uint16_t)mp;
  }
  if (_server.hasArg("mqttUser")) {
    String mu = _server.arg("mqttUser");
    mu.trim();
    strncpy(next.mqttUser, mu.c_str(), sizeof(next.mqttUser) - 1);
    next.mqttUser[sizeof(next.mqttUser) - 1] = '\0';
  }
  if (_server.hasArg("mqttPass")) {
    String mpw = _server.arg("mqttPass");
    if (mpw.length() > 0) {
      strncpy(next.mqttPass, mpw.c_str(), sizeof(next.mqttPass) - 1);
      next.mqttPass[sizeof(next.mqttPass) - 1] = '\0';
    }
  }
  if (_server.hasArg("mqttChannelSlot")) {
    next.mqttChannelSlot = (int8_t)_server.arg("mqttChannelSlot").toInt();
  }

  // Admin credentials & security options
  if (_server.hasArg("clearNetworkKey")) {
    next.networkKey[0] = '\0';
  } else if (_server.hasArg("networkKey")) {
    String nk = _server.arg("networkKey");
    nk.trim();
    if (nk.length() > 0) {
      strncpy(next.networkKey, nk.c_str(), sizeof(next.networkKey) - 1);
      next.networkKey[sizeof(next.networkKey) - 1] = '\0';
    }
  }
  if (_server.hasArg("clearAdminKey")) {
    next.adminKey[0] = '\0';
  } else if (_server.hasArg("adminKey")) {
    String ak = _server.arg("adminKey");
    ak.trim();
    if (ak.length() > 0) {
      strncpy(next.adminKey, ak.c_str(), sizeof(next.adminKey) - 1);
      next.adminKey[sizeof(next.adminKey) - 1] = '\0';
    }
  }
  next.lockStatusPage = _server.hasArg("lockStatusPage");

  if (_server.hasArg("webUser")) {
    String u = _server.arg("webUser");
    u.trim();
    if (u.length() > 0) {
      strncpy(next.webUser, u.c_str(), sizeof(next.webUser) - 1);
      next.webUser[sizeof(next.webUser) - 1] = '\0';
    }
  }
  if (_server.hasArg("webPass")) {
    String p = _server.arg("webPass");
    if (p.length() > 0) {
      strncpy(next.webPass, p.c_str(), sizeof(next.webPass) - 1);
      next.webPass[sizeof(next.webPass) - 1] = '\0';
    }
  }

  _config->save(next);
  _timeoutMs = 0;
  handleConfigPage("Saved to NVS! Click Reboot to apply changes.");
}

void UMWebConfig::handleReset() {
  if (!requireAuth()) return;
  if (!requireCsrf()) return;
  if (_config) {
    _config->reset();
  }
  handleConfigPage("NVS cleared. Compile-time defaults restored.");
}

void UMWebConfig::handleReboot() {
  if (!requireAuth()) return;
  if (!requireCsrf()) return;
  _server.send(200, "text/html", "<html><body style='font-family:sans-serif;background:#0d1117;color:#eee'><h2>Rebooting...</h2></body></html>");
  delay(300);
  ESP.restart();
}

void UMWebConfig::handleApiConfigGet() {
  if (!requireAuth()) return;
  if (!_config) {
    _server.send(500, "application/json", "{\"ok\":false,\"error\":\"Config unavailable\"}");
    return;
  }
  const UMNodeConfig& cfg = _config->data();
  char macStr[18];
  umMacToString(_localMac, macStr);

  JsonDocument doc;
  doc["version"] = UM_VERSION;
  doc["myMac"] = macStr;
  doc["role"] = _runtimeRoleSet ? _runtimeRole : cfg.role;
  doc["loraBand"] = cfg.loraBand;
  doc["nodeName"] = cfg.nodeName;
  doc["preferredWijkMac"] = cfg.preferredWijkMac;
  doc["ownerWijkMac"] = cfg.ownerWijkMac;
  doc["lat"] = cfg.latitude;
  doc["lon"] = cfg.longitude;
  doc["callsign"] = cfg.callsign;
  doc["maxLoRaHops"] = cfg.maxLoRaHops;
  doc["wifiChannel"] = cfg.wifiChannel;
  doc["hamEmergency112Relay"] = cfg.hamEmergency112Relay;
  doc["clusterMode"] = cfg.clusterMode;
  doc["clusterName"] = cfg.clusterName;
  doc["loraWtwEnabled"] = cfg.loraWtwEnabled;
  doc["standaloneCoordinator"] = cfg.standaloneCoordinator;
  doc["allowRoaming"] = cfg.allowRoaming;
  doc["communityTelemetryOptIn"] = cfg.communityTelemetryOptIn;
  doc["communityTelemetryUrl"] = cfg.communityTelemetryUrl;
  doc["webUser"] = cfg.webUser;
  doc["lockStatusPage"] = cfg.lockStatusPage;
  doc["hasNetworkKey"] = (cfg.networkKey[0] != '\0');
  doc["hasAdminKey"] = (cfg.adminKey[0] != '\0');
  doc["wifiSsid"] = cfg.wifiSsid;
  doc["hasWifiPass"] = (cfg.wifiPass[0] != '\0');
  doc["mqttBroker"] = cfg.mqttBroker;
  doc["mqttPort"] = cfg.mqttPort;
  doc["mqttUser"] = cfg.mqttUser;
  doc["hasMqttPass"] = (cfg.mqttPass[0] != '\0');
  doc["mqttChannelSlot"] = (int)cfg.mqttChannelSlot;

  JsonArray chArr = doc["channels"].to<JsonArray>();
  for (int i = 0; i < UM_MAX_CHANNELS; i++) {
    JsonObject c = chArr.add<JsonObject>();
    c["slot"] = i;
    c["isWijkChannel"] = (i == UM_WIJK_CHANNEL_SLOT);
    c["enabled"] = cfg.channels[i].enabled;
    c["channelId"] = cfg.channels[i].channelId;
    c["salt"] = cfg.channels[i].salt;
    c["hasKey"] = (cfg.channels[i].key[0] != '\0');
    c["mqttEndpoint"] = cfg.channels[i].mqttEndpoint;
  }

  String out;
  serializeJson(doc, out);
  _server.send(200, "application/json", out);
}

void UMWebConfig::handleApiConfigPost() {
  if (!requireAuth()) return;
  if (!requireCsrf()) return;
  if (!_config) {
    _server.send(500, "application/json", "{\"ok\":false,\"error\":\"Config unavailable\"}");
    return;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, _server.arg("plain"));
  if (err) {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid JSON body\"}");
    return;
  }

  UMNodeConfig next = _config->data();
  auto copyOpt = [&](const char* key, char* dst, size_t cap, bool skipEmpty = false) {
    if (!doc[key].is<const char*>()) return;
    const char* v = doc[key].as<const char*>();
    if (!v) return;
    if (skipEmpty && v[0] == '\0') return;
    strncpy(dst, v, cap - 1);
    dst[cap - 1] = '\0';
  };

  copyOpt("nodeName", next.nodeName, sizeof(next.nodeName), true);
  copyOpt("preferredWijkMac", next.preferredWijkMac, sizeof(next.preferredWijkMac));
  copyOpt("ownerWijkMac", next.ownerWijkMac, sizeof(next.ownerWijkMac));
  copyOpt("callsign", next.callsign, sizeof(next.callsign));
  copyOpt("clusterName", next.clusterName, sizeof(next.clusterName), true);
  copyOpt("communityTelemetryUrl", next.communityTelemetryUrl, sizeof(next.communityTelemetryUrl));
  copyOpt("wifiSsid", next.wifiSsid, sizeof(next.wifiSsid));
  copyOpt("wifiPass", next.wifiPass, sizeof(next.wifiPass), true);
  copyOpt("mqttBroker", next.mqttBroker, sizeof(next.mqttBroker));
  copyOpt("mqttUser", next.mqttUser, sizeof(next.mqttUser));
  copyOpt("mqttPass", next.mqttPass, sizeof(next.mqttPass), true);
  copyOpt("webUser", next.webUser, sizeof(next.webUser), true);
  copyOpt("webPass", next.webPass, sizeof(next.webPass), true);

  if (doc["clearNetworkKey"].is<bool>() && doc["clearNetworkKey"].as<bool>()) {
    next.networkKey[0] = '\0';
  } else {
    copyOpt("networkKey", next.networkKey, sizeof(next.networkKey), true);
  }
  if (doc["clearAdminKey"].is<bool>() && doc["clearAdminKey"].as<bool>()) {
    next.adminKey[0] = '\0';
  } else {
    copyOpt("adminKey", next.adminKey, sizeof(next.adminKey), true);
  }

  if (doc["lat"].is<float>()) next.latitude = doc["lat"].as<float>();
  if (doc["lon"].is<float>()) next.longitude = doc["lon"].as<float>();
  if (doc["maxLoRaHops"].is<int>()) next.maxLoRaHops = (uint8_t)constrain(doc["maxLoRaHops"].as<int>(), 1, 7);
  if (doc["wifiChannel"].is<int>()) next.wifiChannel = (uint8_t)constrain(doc["wifiChannel"].as<int>(), 1, 13);
  if (doc["mqttPort"].is<int>()) {
    int mp = doc["mqttPort"].as<int>();
    if (mp > 0 && mp <= 65535) next.mqttPort = (uint16_t)mp;
  }
  if (doc["mqttChannelSlot"].is<int>()) next.mqttChannelSlot = (int8_t)doc["mqttChannelSlot"].as<int>();

  if (doc["hamEmergency112Relay"].is<bool>()) next.hamEmergency112Relay = doc["hamEmergency112Relay"].as<bool>();
  if (doc["clusterMode"].is<bool>()) next.clusterMode = doc["clusterMode"].as<bool>();
  if (doc["loraWtwEnabled"].is<bool>()) next.loraWtwEnabled = doc["loraWtwEnabled"].as<bool>();
  if (doc["standaloneCoordinator"].is<bool>()) next.standaloneCoordinator = doc["standaloneCoordinator"].as<bool>();
  if (doc["allowRoaming"].is<bool>()) next.allowRoaming = doc["allowRoaming"].as<bool>();
  if (doc["communityTelemetryOptIn"].is<bool>()) next.communityTelemetryOptIn = doc["communityTelemetryOptIn"].as<bool>();
  if (doc["lockStatusPage"].is<bool>()) next.lockStatusPage = doc["lockStatusPage"].as<bool>();

  if (doc["channels"].is<JsonArray>()) {
    JsonArray chArr = doc["channels"].as<JsonArray>();
    for (JsonObject c : chArr) {
      int idx = c["slot"] | -1;
      if (idx < 0 || idx >= UM_MAX_CHANNELS) continue;
      if (idx >= 2) {
        if (c["enabled"].is<bool>()) next.channels[idx].enabled = c["enabled"].as<bool>();
        if (c["channelId"].is<const char*>()) {
          strncpy(next.channels[idx].channelId, c["channelId"].as<const char*>(), sizeof(next.channels[idx].channelId) - 1);
          next.channels[idx].channelId[sizeof(next.channels[idx].channelId) - 1] = '\0';
        }
        if (c["salt"].is<const char*>()) {
          strncpy(next.channels[idx].salt, c["salt"].as<const char*>(), sizeof(next.channels[idx].salt) - 1);
          next.channels[idx].salt[sizeof(next.channels[idx].salt) - 1] = '\0';
        }
        if (c["clearKey"].is<bool>() && c["clearKey"].as<bool>()) {
          next.channels[idx].key[0] = '\0';
        } else if (c["key"].is<const char*>()) {
          const char* kv = c["key"].as<const char*>();
          if (kv && kv[0] != '\0') {
            strncpy(next.channels[idx].key, kv, sizeof(next.channels[idx].key) - 1);
            next.channels[idx].key[sizeof(next.channels[idx].key) - 1] = '\0';
          }
        }
      }
      if (c["mqttEndpoint"].is<const char*>()) {
        strncpy(next.channels[idx].mqttEndpoint, c["mqttEndpoint"].as<const char*>(), sizeof(next.channels[idx].mqttEndpoint) - 1);
        next.channels[idx].mqttEndpoint[sizeof(next.channels[idx].mqttEndpoint) - 1] = '\0';
      }
    }
  }

  _config->save(next);
  _timeoutMs = 0;
  bool rebootNow = doc["reboot"].is<bool>() && doc["reboot"].as<bool>();
  _server.send(200, "application/json", rebootNow ? "{\"ok\":true,\"rebooting\":true}" : "{\"ok\":true,\"rebootRequired\":true}");
  if (rebootNow) {
    delay(250);
    ESP.restart();
  }
}

void UMWebConfig::handleApiTelemetryOverview() {
  if (_config && _config->data().lockStatusPage && !requireAuth()) return;
  const UMNodeConfig& cfg = _config->data();
  char macStr[18];
  umMacToString(_localMac, macStr);

  uint8_t localClients = 0, roamingClients = 0;
  if (_clientDir) {
    for (size_t i = 0; i < _clientDir->count(); i++) {
      const UMClientEntry* ce = _clientDir->at(i);
      if (!ce) continue;
      if (ce->isRoaming) roamingClients++;
      else localClients++;
    }
  }

  JsonDocument doc;
  doc["schema"] = "um-wijk-overview-v1";
  doc["optIn"] = cfg.communityTelemetryOptIn;
  doc["collectorUrl"] = cfg.communityTelemetryUrl;
  doc["wijkMac"] = macStr;
  doc["name"] = cfg.nodeName;
  doc["role"] = _runtimeRoleSet ? _runtimeRole : cfg.role;
  doc["loraBand"] = cfg.loraBand;
  doc["version"] = UM_VERSION;
  doc["uptimeSec"] = millis() / 1000UL;
  doc["lat"] = cfg.latitude;
  doc["lon"] = cfg.longitude;
  doc["allowRoaming"] = cfg.allowRoaming;
  doc["clusterMode"] = cfg.clusterMode;
  doc["localClients"] = localClients;
  doc["roamingClients"] = roamingClients;

  JsonArray nbrs = doc["neighbors"].to<JsonArray>();
  uint32_t now = millis();
  if (_wijkDir) {
    for (size_t i = 0; i < _wijkDir->count(); i++) {
      const UMWijkEntry* w = _wijkDir->at(i);
      if (!w) continue;
      char wMac[18], nhMac[18];
      umMacToString(w->wijkMac, wMac);
      umMacToString(w->nextHopMac, nhMac);
      JsonObject n = nbrs.add<JsonObject>();
      n["wijkMac"] = wMac;
      n["name"] = w->wijkName;
      n["lat"] = w->latitude();
      n["lon"] = w->longitude();
      n["role"] = w->role;
      n["loraBand"] = w->loraBand;
      n["hops"] = w->hops;
      n["nextHopMac"] = nhMac;
      n["rssi"] = w->rssi;
      n["clients"] = w->clientCount;
      n["ageSec"] = (uint32_t)(now - w->lastSeenMs) / 1000UL;
    }
  }

  String out;
  serializeJson(doc, out);
  _server.send(200, "application/json", out);
}

void UMWebConfig::handleApiMeshOta() {
  if (!requireAuth()) return;
  if (!requireCsrf()) return;
  if (!_otaTriggerHandler) {
    _server.send(501, "application/json", "{\"ok\":false,\"error\":\"OTA trigger handler not attached\"}");
    return;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, _server.arg("plain"));
  if (err) {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid JSON body\"}");
    return;
  }

  uint8_t sensorMac[6];
  umMacSetBroadcast(sensorMac);
  if (doc["targetSensorMac"].is<const char*>()) {
    const char* sm = doc["targetSensorMac"].as<const char*>();
    if (sm && sm[0] && !umParseMacString(sm, sensorMac)) {
      _server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid targetSensorMac\"}");
      return;
    }
  }

  uint8_t wijkMac[6] = {0};
  if (doc["targetWijkMac"].is<const char*>()) {
    const char* wm = doc["targetWijkMac"].as<const char*>();
    if (wm && wm[0] && !umParseMacString(wm, wijkMac)) {
      _server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid targetWijkMac\"}");
      return;
    }
  }

  const char* opStr = doc["op"] | "pull_http";
  uint8_t op = UM_OTA_OP_PULL_HTTP;
  if (strcmp(opStr, "wake_ap") == 0) op = UM_OTA_OP_WAKE_AP;
  else if (strcmp(opStr, "check_ver") == 0) op = UM_OTA_OP_CHECK_VER;
  else if (strcmp(opStr, "pull_http") != 0) {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"Unknown op (use pull_http, wake_ap, or check_ver)\"}");
    return;
  }

  const char* hwTarget = doc["hwTarget"] | "*";
  const char* url = doc["url"] | "";
  const char* sha256 = doc["sha256"] | "";
  if (op == UM_OTA_OP_PULL_HTTP && (!url || url[0] == '\0')) {
    _server.send(400, "application/json", "{\"ok\":false,\"error\":\"url is required for pull_http\"}");
    return;
  }

  bool ok = _otaTriggerHandler(sensorMac, op, hwTarget, url, sha256, umMacIsZero(wijkMac) ? nullptr : wijkMac);
  _server.send(ok ? 200 : 400, "application/json",
               ok ? "{\"ok\":true,\"queued\":true}" : "{\"ok\":false,\"error\":\"Failed (ensure Wijk/Home Channel Slot 3 is enabled & sha256 is valid)\"}");
}

#if !defined(UM_NO_OTA)
void UMWebConfig::handleOtaUpload() {
  HTTPUpload& upload = _server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    _otaLockedOut = isAuthLockedOut();
    _otaAuthOk = !_otaLockedOut && checkAuthCredentials(true);
    if (isAuthLockedOut()) {
      _otaLockedOut = true;
      _otaAuthOk = false;
    }
    _otaCsrfOk = _otaAuthOk && checkCsrfToken();
    _otaOk = false;
    _otaBytes = 0;
    _otaError[0] = '\0';
    if (!_otaAuthOk || !_otaCsrfOk) {
      UM_DEBUG_PRINTLN("[OTA] Rejected unauthenticated or CSRF-invalid upload attempt.");
      return;
    }
    UM_DEBUG_PRINTF("[OTA] Start upload: %s (free sketch space=%lu bytes)\n",
                    upload.filename.c_str(), (unsigned long)ESP.getFreeSketchSpace());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      strncpy(_otaError, Update.errorString(), sizeof(_otaError) - 1);
      _otaError[sizeof(_otaError) - 1] = '\0';
      UM_DEBUG_PRINTF("[OTA] Update.begin failed: %s\n", _otaError);
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (!_otaAuthOk || !_otaCsrfOk || _otaError[0] != '\0') return;
    size_t written = Update.write(upload.buf, upload.currentSize);
    if (written != upload.currentSize) {
      strncpy(_otaError, Update.errorString(), sizeof(_otaError) - 1);
      _otaError[sizeof(_otaError) - 1] = '\0';
      UM_DEBUG_PRINTF("[OTA] Write failed: %s\n", _otaError);
    } else {
      _otaBytes += written;
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (!_otaAuthOk || !_otaCsrfOk || _otaError[0] != '\0') return;
    if (Update.end(true)) {
      _otaOk = true;
      UM_DEBUG_PRINTF("[OTA] Success: %lu bytes written. Rebooting...\n", (unsigned long)_otaBytes);
    } else {
      strncpy(_otaError, Update.errorString(), sizeof(_otaError) - 1);
      _otaError[sizeof(_otaError) - 1] = '\0';
      UM_DEBUG_PRINTF("[OTA] Update.end failed: %s\n", _otaError);
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    if (_otaAuthOk && _otaCsrfOk) {
      Update.abort();
      strncpy(_otaError, "Upload aborted", sizeof(_otaError) - 1);
      _otaError[sizeof(_otaError) - 1] = '\0';
      UM_DEBUG_PRINTLN("[OTA] Upload aborted.");
    }
  }
}

void UMWebConfig::handleOtaComplete() {
  if (_otaLockedOut || isAuthLockedOut()) {
    _server.sendHeader("Retry-After", "30");
    _server.send(429, "application/json", "{\"ok\":false,\"error\":\"Too many failed auth attempts; retry in 30s\"}");
    return;
  }
  if (!_otaAuthOk) {
    _server.requestAuthentication(BASIC_AUTH, "UniversalMesh Config", "Authentication required");
    return;
  }
  if (!_otaCsrfOk) {
    _server.send(403, "application/json", "{\"ok\":false,\"error\":\"Invalid or missing CSRF/X-UM-CLI header\"}");
    return;
  }
  _server.sendHeader("Connection", "close");
  if (_otaOk) {
    String json = "{\"ok\":true,\"bytes\":" + String((unsigned long)_otaBytes) +
                  ",\"msg\":\"OTA complete, rebooting\"}";
    _server.send(200, "application/json", json);
    delay(400);
    ESP.restart();
  } else {
    String json = "{\"ok\":false,\"error\":\"" + jsonEscape(_otaError[0] ? _otaError : "OTA failed") + "\"}";
    _server.send(500, "application/json", json);
  }
}
#endif // !UM_NO_OTA

#endif // ESP32 && UM_FEATURE_WEBCONFIG
