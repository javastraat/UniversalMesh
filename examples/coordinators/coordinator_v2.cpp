#include <Arduino.h>
#include <WiFi.h>
#include "UniversalMeshCoordinator.h"
#include "UMConfig.h"
#if defined(UM_FEATURE_WEBCONFIG)
  #include "UMWebConfig.h"
#endif
#if defined(UM_FEATURE_DISPLAY)
  #include "UMStatusDisplay.h"
#endif

#if __has_include("secrets.h")
  #include "secrets.h"
#else
  #include "secrets.example.h"
#endif

UniversalMeshCoordinator bridge;
UMConfig                 umConfig;
#if defined(UM_FEATURE_WEBCONFIG)
UMWebConfig              webConfig;
#endif
#if defined(UM_FEATURE_DISPLAY)
UMStatusDisplay          statusDisplay;
#endif

#if defined(UM_FEATURE_WEBCONFIG)
static char gCoordMacStr[18] = {0};

static void fillWebStatus(UMWebStatusSnapshot* out) {
  if (!out) return;
  const UMMeshStats& ms = bridge.mesh().stats();
  umMacToString(bridge.mesh().localMac(), gCoordMacStr);

  out->wifiConnected     = (WiFi.status() == WL_CONNECTED);
  out->mqttConnected     = bridge.isMqttConnected();
  out->wifiChannel       = bridge.mesh().wifiChannel();
  out->myMacStr          = gCoordMacStr;
  out->homeWijkMacStr    = gCoordMacStr;
  out->homeWijkName      = bridge.mesh().homeWijkName();
  out->registered        = true;
  out->activeClientCount = (uint8_t)bridge.mesh().clientDirectory().count();
  out->rxCount           = ms.rxPackets;
  out->txCount           = ms.txPackets;
  out->fwdMeshCount      = ms.forwardedMesh;
  out->fwdMqttCount      = bridge.forwardedMqtt();
  out->blockedMqttCount  = bridge.blockedMqtt();
  out->fwdLoRaCount      = 0;
  out->clusterBridgedCount = ms.clusterBridged;
  out->roamingForwardedCount = ms.roamingForwarded;
  out->emergency112Count = ms.emergency112;
  out->lastEvent         = ms.lastEvent;
  out->lastPublicMsg     = ms.lastPublicMsg;
  out->lastPublicFrom    = ms.lastPublicFrom;
}

static bool handleWebChatSend(const char* channelId,
                              const uint8_t targetWijkMac[6],
                              const uint8_t targetClientMac[6],
                              const char* text,
                              bool emergency112) {
  if (!text || !text[0]) return false;
  uint8_t ptype = emergency112 ? UM_PAYLOAD_EMERGENCY_TEXT : UM_PAYLOAD_CHAT_TEXT;
  bool ok = bridge.mesh().sendV2Dial(
    emergency112 ? UM_CHANNEL_112_NAME : channelId,
    targetWijkMac,
    targetClientMac,
    ptype, 0x01,
    reinterpret_cast<const uint8_t*>(text), strlen(text),
    false, 4
  );
  if (ok) bridge.mesh().update();
  return ok;
}

static bool handleWebDiscover() {
  return bridge.mesh().triggerWijkDiscovery();
}

static bool handleWebOtaTrigger(const uint8_t targetSensorMac[6], uint8_t op,
                                const char* hwTarget, const char* url,
                                const char* fwSha256Hex, const uint8_t targetWijkMac[6]) {
  return bridge.mesh().sendOtaCommand(targetSensorMac, op, hwTarget, url, fwSha256Hex, targetWijkMac);
}

static void onCoordV2Rx(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, bool is112, const uint8_t* senderMac) {
  (void)senderMac;
  if (!pkt) return;
  char macStr[18];
  umMacToString(pkt->srcMac, macStr);

  char buf[UM_MAX_PAYLOAD_SIZE + 1];
  size_t safeLen = (len > UM_MAX_PAYLOAD_SIZE) ? UM_MAX_PAYLOAD_SIZE : len;
  if (payload && safeLen > 0) memcpy(buf, payload, safeLen);
  buf[safeLen] = '\0';

  int slot = bridge.mesh().findChannelSlotByHash(pkt->channelHash);
  const char* chName = (slot >= 0) ? bridge.mesh().channelAt(slot).channelName : (is112 ? UM_CHANNEL_112_NAME : "?");
  webConfig.addChatMessage(chName, macStr, pkt->originWijkMac, pkt->targetWijkMac, pkt->destMac, buf, false, is112);
}
#endif

static void refreshDisplay(bool apMode, bool force = false) {
#if defined(UM_FEATURE_DISPLAY)
  static char wijkShort[9] = {0};
  umMacToShortString(bridge.mesh().localMac(), wijkShort);

  UMDisplayState st = {};
  st.role = "COORD";
  st.channelName = umConfig.data().channel;
  st.wijkIdStr = wijkShort;
  st.clientCount = (uint8_t)bridge.mesh().clientDirectory().count();
  st.wifiChannel = bridge.mesh().wifiChannel();
  st.webConfigActive = apMode;
#if defined(UM_FEATURE_WEBCONFIG)
  st.apSsid = webConfig.apSsid();
  st.apRemainSec = webConfig.remainingTimeoutSec();
#endif
  st.wifiConnected = (!apMode && WiFi.status() == WL_CONNECTED);
  st.mqttConnected = bridge.isMqttConnected();
  String ip = st.wifiConnected ? WiFi.localIP().toString() : "";
  st.ipStr = ip.c_str();
  st.loraBand = 0;
  const UMMeshStats& ms = bridge.mesh().stats();
  st.rxCount = ms.rxPackets;
  st.txCount = ms.txPackets;
  st.fwdMeshCount = ms.forwardedMesh;
  st.fwdMqttCount = bridge.forwardedMqtt();
  st.emergency112Count = ms.emergency112;
  st.emergencyBanner = (ms.emergency112 > 0);
  st.lastEvent = (ms.lastPublicMsg[0] != '\0') ? ms.lastPublicMsg : ms.lastEvent;
  statusDisplay.render(st, force);
#else
  (void)apMode;
  (void)force;
#endif
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println("\n=== UniversalMesh v" UM_VERSION " Coordinator ===");

  umConfig.load();

#if defined(UM_FEATURE_DISPLAY)
  statusDisplay.begin();
  refreshDisplay(false, true);
#endif

#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.setStatusProvider(fillWebStatus);
  webConfig.setChatSendHandler(handleWebChatSend);
  webConfig.setWijkDirectory(&bridge.mesh().wijkDirectory());
  webConfig.setClientDirectory(&bridge.mesh().clientDirectory());
  webConfig.setClusterDirectory(&bridge.mesh().clusterDirectory());
  webConfig.setDiscoverHandler(handleWebDiscover);
  webConfig.setOtaTriggerHandler(handleWebOtaTrigger);
  bridge.onV2Message(onCoordV2Rx);

  if (webConfig.checkBootButtonTrigger()) {
    webConfig.begin(umConfig, 0);
    refreshDisplay(true, true);
    while (webConfig.isActive()) {
      webConfig.update();
      refreshDisplay(true);
      delay(10);
    }
  }
#endif

  const char* wifiSsid = umConfig.data().wifiSsid[0] ? umConfig.data().wifiSsid : WIFI_SSID;
  const char* wifiPass = umConfig.data().wifiSsid[0] ? umConfig.data().wifiPass : WIFI_PASS;
  bool hasWifiCreds = (wifiSsid && wifiSsid[0] != '\0' && strcmp(wifiSsid, "YOUR SSID HERE") != 0);
  if (hasWifiCreds) {
    UniversalMesh::connectWiFiOnChannel(wifiSsid, wifiPass, umConfig.data().wifiChannel, 15000);
  }

  if (WiFi.status() != WL_CONNECTED) {
#if defined(UM_FEATURE_WEBCONFIG)
    if (!hasWifiCreds || !umConfig.hasStoredConfig()) {
      webConfig.begin(umConfig, UM_WEBCONFIG_AUTO_TIMEOUT_MS);
      refreshDisplay(true, true);
      while (webConfig.isActive()) {
        webConfig.update();
        refreshDisplay(true);
        delay(10);
      }
    }
#endif
  }

  uint8_t ch = (WiFi.status() == WL_CONNECTED) ? WiFi.channel() : umConfig.data().wifiChannel;
  String clientId = "UMCoordinatorV2-" + String(random(0xffff), HEX);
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

  bridge.configureFromConfig(umConfig.data());
  bridge.begin(ch, mqttHost, mqttPort, clientId.c_str(), mqttUser, mqttPass);

#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.setLocalMac(bridge.mesh().localMac());
  if (WiFi.status() == WL_CONNECTED) {
    webConfig.beginStation(umConfig);
  }
#endif

  refreshDisplay(false, true);
}

void loop() {
  bridge.update();
#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.update();
#endif
  refreshDisplay(false);
}
