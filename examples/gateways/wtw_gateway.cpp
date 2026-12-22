#include <Arduino.h>
#include <WiFi.h>
#include "UniversalMeshCoordinator.h"
#include "UMConfig.h"

#if defined(UM_FEATURE_WEBCONFIG)
  #include "UMWebConfig.h"
#endif

#if defined(UM_PLUGIN_COMPANION)
  #include "CompanionProtocol.h"
#endif

#if defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
  #include "UMD1LDisplay.h"
#elif defined(UM_FEATURE_DISPLAY)
  #include "UMStatusDisplay.h"
#endif

#if __has_include("secrets.h")
  #include "secrets.h"
#else
  #include "secrets.example.h"
#endif

UniversalMeshCoordinator gateway;
UMConfig                 umConfig;

#if defined(UM_FEATURE_WEBCONFIG)
UMWebConfig              webConfig;
#endif

#if defined(UM_PLUGIN_COMPANION)
UMCompanionBridge        companion;
#endif

#if defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
UMD1LDisplay             statusDisplay;
#elif defined(UM_FEATURE_DISPLAY)
UMStatusDisplay          statusDisplay;
#endif

#if defined(UM_FEATURE_WEBCONFIG)
static char gMyMacStr[18] = {0};
static char gHomeWijkStr[18] = {0};

static void fillGatewayWebStatus(UMWebStatusSnapshot* out) {
  if (!out) return;
  const UMMeshStats& ms = gateway.mesh().stats();
  umMacToString(gateway.mesh().localMac(), gMyMacStr);
  umMacToString(gateway.mesh().homeWijkMac(), gHomeWijkStr);

  out->wifiConnected     = (WiFi.status() == WL_CONNECTED);
  out->mqttConnected     = gateway.isMqttConnected();
  out->wifiChannel       = gateway.mesh().wifiChannel();
  out->myMacStr          = gMyMacStr;
  out->homeWijkMacStr    = gHomeWijkStr;
  out->homeWijkName      = gateway.mesh().homeWijkName();
  out->registered        = true;
  out->activeClientCount = (uint8_t)gateway.mesh().clientDirectory().count();
  out->rxCount           = ms.rxPackets;
  out->txCount           = ms.txPackets;
  out->fwdMeshCount      = ms.forwardedMesh;
  out->fwdMqttCount      = gateway.forwardedMqtt();
  out->blockedMqttCount  = gateway.blockedMqtt();
#if defined(UM_PLUGIN_LORA_EX)
  out->fwdLoRaCount      = gateway.mesh().wtwRouter().stats().forwardedToLoRa;
  out->clusterBridgedCount = ms.clusterBridged + gateway.mesh().wtwRouter().stats().clusterBridged;
#else
  out->fwdLoRaCount      = 0;
  out->clusterBridgedCount = ms.clusterBridged;
#endif
  out->roamingForwardedCount = ms.roamingForwarded;
  out->loraTxCount       = ms.loraTxPackets;
  out->loraRxCount       = ms.loraRxPackets;
  out->lastLoRaRssi      = ms.lastLoRaRssi;
  out->lastLoRaCallsign  = ms.lastLoRaCallsign;
  out->emergency112Count = ms.emergency112;
  out->lastEvent         = ms.lastEvent;
  out->lastPublicMsg     = ms.lastPublicMsg;
  out->lastPublicFrom    = ms.lastPublicFrom;
}

static bool handleGatewayChatSend(const char* channelId,
                                  const uint8_t targetWijkMac[6],
                                  const uint8_t targetClientMac[6],
                                  const char* text,
                                  bool emergency112) {
  if (!text || !text[0]) return false;
  uint8_t ptype = emergency112 ? UM_PAYLOAD_EMERGENCY_TEXT : UM_PAYLOAD_CHAT_TEXT;
  bool ok = gateway.mesh().sendV2Dial(
    emergency112 ? UM_CHANNEL_112_NAME : channelId,
    targetWijkMac,
    targetClientMac,
    ptype, 0x01,
    reinterpret_cast<const uint8_t*>(text), strlen(text),
    false, 4
  );
  if (ok) gateway.mesh().update();
  return ok;
}

#if defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
// Chat from the D1L's screen: same path as the web chat, and into the same log
static bool d1lChatSend(const char* channel, const uint8_t targetWijk[6], const uint8_t targetClient[6],
                        const char* text, bool emergency) {
  const char* ch = emergency ? UM_CHANNEL_112_NAME : channel;
  bool ok = handleGatewayChatSend(ch, targetWijk, targetClient, text, emergency);
  String logged = ok ? String(text) : String("[TX FAILED] ") + text;
  webConfig.addChatMessage(ch, "LOCAL", gateway.mesh().localMac(), targetWijk, targetClient,
                           logged.c_str(), true, emergency);
  return ok;
}
#endif

static bool handleGatewayDiscover() {
  return gateway.mesh().triggerWijkDiscovery();
}

static bool handleGatewayOtaTrigger(const uint8_t targetSensorMac[6], uint8_t op,
                                    const char* hwTarget, const char* url,
                                    const char* fwSha256Hex, const uint8_t targetWijkMac[6]) {
  return gateway.mesh().sendOtaCommand(targetSensorMac, op, hwTarget, url, fwSha256Hex, targetWijkMac);
}

static void onGatewayV2Rx(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, bool is112, const uint8_t* senderMac) {
  (void)senderMac;
  if (!pkt) return;
  char macStr[18];
  umMacToString(pkt->srcMac, macStr);

  char buf[UM_MAX_PAYLOAD_SIZE + 1];
  size_t safeLen = (len > UM_MAX_PAYLOAD_SIZE) ? UM_MAX_PAYLOAD_SIZE : len;
  if (payload && safeLen > 0) memcpy(buf, payload, safeLen);
  buf[safeLen] = '\0';

  int slot = gateway.mesh().findChannelSlotByHash(pkt->channelHash);
  const char* chName = (slot >= 0) ? gateway.mesh().channelAt(slot).channelName : (is112 ? UM_CHANNEL_112_NAME : "?");
  webConfig.addChatMessage(chName, macStr, pkt->originWijkMac, pkt->targetWijkMac, pkt->destMac, buf, false, is112);
}
#endif

#if defined(UM_FEATURE_DISPLAY)
// What the screen shows; ip and wijkShort hold the strings st points to
static void fillDisplayState(UMDisplayState& st, bool apMode, String& ip, char wijkShort[9]) {
  umMacToShortString(gateway.mesh().localMac(), wijkShort);

  bool isRpt = (gateway.mesh().role() == MESH_WTW_REPEATER);
  st.role = (umConfig.data().loraBand == 1) ? (isRpt ? "RPT-433" : "WTW-433") : (isRpt ? "RPT-868" : "WTW-868");
  st.channelName = umConfig.data().channel;
  st.wijkIdStr = wijkShort;
  st.clientCount = (uint8_t)gateway.mesh().clientDirectory().count();
  st.wifiChannel = gateway.mesh().wifiChannel();
  st.webConfigActive = apMode;
#if defined(UM_FEATURE_WEBCONFIG)
  st.apSsid = webConfig.apSsid();
  st.apRemainSec = webConfig.remainingTimeoutSec();
#endif
  st.wifiConnected = (!apMode && WiFi.status() == WL_CONNECTED);
  st.mqttConnected = gateway.isMqttConnected();
  ip = st.wifiConnected ? WiFi.localIP().toString() : "";
  st.ipStr = ip.c_str();
  st.loraBand = umConfig.data().loraBand;
  const UMMeshStats& ms = gateway.mesh().stats();
  st.rxCount = ms.rxPackets;
  st.txCount = ms.txPackets;
  st.fwdMeshCount = ms.forwardedMesh;
  st.fwdMqttCount = gateway.forwardedMqtt();
#if defined(UM_PLUGIN_LORA_EX)
  st.fwdLoRaCount = gateway.mesh().wtwRouter().stats().forwardedToLoRa;
#endif
  st.emergency112Count = ms.emergency112;
  st.emergencyBanner = (ms.emergency112 > 0);
  st.lastEvent = (ms.lastPublicMsg[0] != '\0') ? ms.lastPublicMsg : ms.lastEvent;
}
#endif

static void refreshGatewayDisplay(bool apMode, bool force = false) {
#if defined(UM_FEATURE_DISPLAY)
  static char wijkShort[9] = {0};
  String ip;
  UMDisplayState st = {};
  fillDisplayState(st, apMode, ip, wijkShort);
  statusDisplay.render(st, force);
#else
  (void)apMode;
  (void)force;
#endif
}

void setup() {
  Serial.begin(115200);
  delay(1500);

  Serial.println("\n==========================================");
  Serial.println("  UniversalMesh-LoRaEx WTW Gateway v" UM_VERSION);
  Serial.println("==========================================");

  umConfig.load();

#if defined(UM_FEATURE_DISPLAY)
  statusDisplay.begin();
#if defined(UM_BOARD_SENSECAP_D1L)
  statusDisplay.setMesh(&gateway.mesh());
#if defined(UM_FEATURE_WEBCONFIG)
  statusDisplay.setChat(&webConfig, d1lChatSend);
#endif
  statusDisplay.setConfig(&umConfig);
#endif
  refreshGatewayDisplay(false, true);
#endif

#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.setStatusProvider(fillGatewayWebStatus);
  webConfig.setChatSendHandler(handleGatewayChatSend);
  webConfig.setWijkDirectory(&gateway.mesh().wijkDirectory());
  webConfig.setClientDirectory(&gateway.mesh().clientDirectory());
  webConfig.setClusterDirectory(&gateway.mesh().clusterDirectory());
  webConfig.setDiscoverHandler(handleGatewayDiscover);
  webConfig.setOtaTriggerHandler(handleGatewayOtaTrigger);
  webConfig.setPageHandlers(
      [](const uint8_t wijkMac[6]) { return gateway.mesh().requestWijkPage(wijkMac); },
      [](const uint8_t wijkMac[6], uint32_t* ageMs) { return gateway.mesh().wijkPage(wijkMac, ageMs); });
  webConfig.setAdminHandler(
      [](const uint8_t wijkMac[6], uint8_t op) { return (int)gateway.mesh().sendWijkAdmin(wijkMac, op); });
#if defined(UM_BOARD_SENSECAP_D1L)
  webConfig.setScreenshotHandler([](Print& out) {
    char wijkShort[9] = {0};
    String ip;
    UMDisplayState st = {};
    fillDisplayState(st, false, ip, wijkShort);
    return statusDisplay.screenshot(st, out);
  });
#endif
  gateway.onV2Message(onGatewayV2Rx);

  bool setupAp = webConfig.checkBootButtonTrigger();
#if defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
  setupAp = setupAp || UMD1LDisplay::takeSetupApRequest();   // Settings > Info > Setup mode
#endif
  if (setupAp) {
    webConfig.begin(umConfig, 0);
    refreshGatewayDisplay(true, true);
    while (webConfig.isActive()) {
      webConfig.update();
      refreshGatewayDisplay(true);
      delay(10);
    }
  }
#endif

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();

  // Resolve Wi-Fi & MQTT credentials: NVS override first (Web-Flasher / Captive Portal), then secrets.h
  const char* wifiSsid = umConfig.data().wifiSsid[0] ? umConfig.data().wifiSsid : WIFI_SSID;
  const char* wifiPass = umConfig.data().wifiSsid[0] ? umConfig.data().wifiPass : WIFI_PASS;
  bool hasWifiCreds = (wifiSsid && wifiSsid[0] != '\0' && strcmp(wifiSsid, "YOUR SSID HERE") != 0);

  const char* mqttHost = nullptr;
  uint16_t    mqttPort = MQTT_PORT;
  const char* mqttUser = MQTT_USER;
  const char* mqttPass = MQTT_PASS;

  if (umConfig.data().mqttBroker[0] != '\0') {
    mqttHost = umConfig.data().mqttBroker;
    mqttPort = umConfig.data().mqttPort;
    mqttUser = umConfig.data().mqttUser;
    mqttPass = umConfig.data().mqttPass;
  } else if (strcmp(MQTT_BROKER, "MQTT BROKER IP HERE") != 0 && MQTT_BROKER[0] != '\0') {
    mqttHost = MQTT_BROKER;
    if (umConfig.data().mqttUser[0] != '\0') mqttUser = umConfig.data().mqttUser;
    if (umConfig.data().mqttPass[0] != '\0') mqttPass = umConfig.data().mqttPass;
  }

  if (hasWifiCreds) {
    if (UniversalMesh::connectWiFiOnChannel(wifiSsid, wifiPass, umConfig.data().wifiChannel, 12000)) {
      umConfig.data().wifiChannel = WiFi.channel();
    }
  } else {
#if defined(UM_FEATURE_WEBCONFIG)
    // Fresh Web-Flashed gateway with no Wi-Fi configured -> open 60s setup AP (UniversalMesh-XXXX)
    Serial.println("[WIFI] No Wi-Fi configured; starting 60s Captive Portal (192.168.4.1)...");
    webConfig.begin(umConfig, UM_WEBCONFIG_AUTO_TIMEOUT_MS);
    refreshGatewayDisplay(true, true);
    while (webConfig.isActive()) {
      webConfig.update();
      refreshGatewayDisplay(true);
      delay(10);
    }
#endif
  }

  // Keep mqttHost even if Wi-Fi is momentarily offline at boot so the gateway stays a Coordinator
  // and reconnects with exponential backoff once Wi-Fi + MQTT broker become reachable.

#if defined(UM_PLUGIN_LORA_EX)
  String clientId = "UM-WTW-" + String(random(0xffff), HEX);
  gateway.beginGateway(umConfig.data(), mqttHost, mqttPort, clientId.c_str(), mqttUser, mqttPass);
#else
  gateway.configureFromConfig(umConfig.data());
  gateway.begin(umConfig.data().wifiChannel, mqttHost, mqttPort, "UM-Gateway", mqttUser, mqttPass);
#endif

#if defined(UM_PLUGIN_COMPANION)
  companion.begin(&gateway.mesh(), &Serial);
#endif

#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.setLocalMac(gateway.mesh().localMac());
  webConfig.setRuntimeRole((uint8_t)gateway.mesh().role());
  if (WiFi.status() == WL_CONNECTED) {
    webConfig.beginStation(umConfig);
  }
#endif

  refreshGatewayDisplay(false, true);
}

void loop() {
  gateway.update();
#if defined(UM_PLUGIN_COMPANION)
  companion.update();
#endif
#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.update();
#endif
  refreshGatewayDisplay(false);
}
