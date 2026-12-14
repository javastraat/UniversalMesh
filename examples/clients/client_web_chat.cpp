#include <Arduino.h>
#include <WiFi.h>
#include "UniversalMesh.h"
#include "UMConfig.h"

#if defined(UM_FEATURE_WEBCONFIG)
  #include "UMWebConfig.h"
#endif

#if __has_include("secrets.h")
  #include "secrets.h"
#else
  #include "secrets.example.h"
#endif

UniversalMesh mesh;
UMConfig      umConfig;

#if defined(UM_FEATURE_WEBCONFIG)
UMWebConfig   webConfig;
static char   gClientMacStr[18] = {0};
static char   gHomeWijkStr[18] = {0};
#endif

static bool sendChatMessage(const char* channelId,
                            const uint8_t targetWijkMac[6],
                            const uint8_t targetClientMac[6],
                            const char* text,
                            bool emergency112) {
  if (!text || !text[0]) return false;

  uint8_t ptype = emergency112 ? UM_PAYLOAD_EMERGENCY_TEXT : UM_PAYLOAD_CHAT_TEXT;
  const char* useCh = emergency112 ? UM_CHANNEL_112_NAME : (channelId && channelId[0] ? channelId : UM_CHANNEL_1_NAME);

  bool ok = mesh.sendV2Dial(useCh, targetWijkMac, targetClientMac, ptype, 0x01,
                            reinterpret_cast<const uint8_t*>(text), strlen(text), false, 4);
  if (ok) {
    mesh.update();
    char twStr[18], tcStr[18];
    umMacToString(targetWijkMac, twStr);
    umMacToString(targetClientMac, tcStr);
    Serial.printf("[CHAT-TX] Ch %s | Prefix=%s Client=%s (112=%d): %s\n",
                  useCh, twStr, tcStr, emergency112 ? 1 : 0, text);
  }
  return ok;
}

#if defined(UM_FEATURE_WEBCONFIG)
static void fillClientStatus(UMWebStatusSnapshot* out) {
  if (!out) return;
  const UMMeshStats& ms = mesh.stats();
  umMacToString(mesh.localMac(), gClientMacStr);
  umMacToString(mesh.homeWijkMac(), gHomeWijkStr);

  out->wifiConnected     = (WiFi.status() == WL_CONNECTED);
  out->mqttConnected     = false;
  out->wifiChannel       = mesh.wifiChannel();
  out->myMacStr          = gClientMacStr;
  out->homeWijkMacStr    = gHomeWijkStr;
  out->homeWijkName      = mesh.homeWijkName();
  out->registered        = mesh.isRegisteredWithWijk();
  out->activeClientCount = 0;
  out->rxCount           = ms.rxPackets;
  out->txCount           = ms.txPackets;
  out->fwdMeshCount      = ms.forwardedMesh;
  out->fwdMqttCount      = 0;
  out->fwdLoRaCount      = 0;
  out->emergency112Count = ms.emergency112;
  out->lastEvent         = ms.lastEvent;
  out->lastPublicMsg     = ms.lastPublicMsg;
  out->lastPublicFrom    = ms.lastPublicFrom;
}

static bool handleClientDiscover() {
  mesh.scanLocalWijks();
  return mesh.registerWithLocalWijk();
}

static bool handleClientRegisterWijk(const uint8_t wijkMac[6], bool savePreferred) {
  if (savePreferred) {
    UMNodeConfig next = umConfig.data();
    if (wijkMac && !umMacIsZero(wijkMac) && !umMacIsBroadcast(wijkMac)) {
      umMacToString(wijkMac, next.preferredWijkMac);
    } else {
      next.preferredWijkMac[0] = '\0';
    }
    umConfig.save(next);
  }
  return mesh.registerWithWijk(wijkMac);
}
#endif

static void onClientV2Rx(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, bool is112, const uint8_t* senderMac) {
  (void)senderMac;
  if (!pkt) return;

  char macStr[18];
  umMacToString(pkt->srcMac, macStr);

  char buf[UM_MAX_PAYLOAD_SIZE + 1];
  size_t safeLen = (len > UM_MAX_PAYLOAD_SIZE) ? UM_MAX_PAYLOAD_SIZE : len;
  if (payload && safeLen > 0) {
    memcpy(buf, payload, safeLen);
  }
  buf[safeLen] = '\0';

  int slot = mesh.findChannelSlotByHash(pkt->channelHash);
  const char* chName = (slot >= 0) ? mesh.channelAt(slot).channelName : (is112 ? UM_CHANNEL_112_NAME : "?");

  char origShort[9], tgtShort[9];
  umMacToShortString(pkt->originWijkMac, origShort);
  umMacToShortString(pkt->targetWijkMac, tgtShort);
  Serial.printf("[CHAT-RX] Ch %s | %s (Wijk %s -> %s, 112=%d): %s\n",
                chName, macStr, origShort, tgtShort, is112 ? 1 : 0, buf);

#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.addChatMessage(chName, macStr, pkt->originWijkMac, pkt->targetWijkMac, pkt->destMac, buf, false, is112);
#endif
}

void setup() {
  Serial.begin(115200);
  delay(2000);

  Serial.println("\n=== UniversalMesh v" UM_VERSION " Web Chat Client ===");

  umConfig.load();

#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.setStatusProvider(fillClientStatus);
  webConfig.setChatSendHandler(sendChatMessage);
  webConfig.setWijkDirectory(&mesh.wijkDirectory());
  webConfig.setLocalWijkDirectory(&mesh.localWijkDirectory());
  webConfig.setDiscoverHandler(handleClientDiscover);
  webConfig.setRegisterWijkHandler(handleClientRegisterWijk);

  if (webConfig.checkBootButtonTrigger()) {
    webConfig.begin(umConfig, 0);
    while (webConfig.isActive()) {
      webConfig.update();
      delay(10);
    }
  }
#endif

  const char* wifiSsid = umConfig.data().wifiSsid[0] ? umConfig.data().wifiSsid : WIFI_SSID;
  const char* wifiPass = umConfig.data().wifiSsid[0] ? umConfig.data().wifiPass : WIFI_PASS;
  bool hasWifiCreds = (wifiSsid && wifiSsid[0] != '\0' && strcmp(wifiSsid, "YOUR SSID HERE") != 0);
  if (hasWifiCreds) {
    UniversalMesh::connectWiFiOnChannel(wifiSsid, wifiPass, umConfig.data().wifiChannel, 15000);
  } else {
#if defined(UM_FEATURE_WEBCONFIG)
    Serial.println("[WIFI] No Wi-Fi configured; starting 60s Captive Portal (192.168.4.1)...");
    webConfig.begin(umConfig, UM_WEBCONFIG_AUTO_TIMEOUT_MS);
    while (webConfig.isActive()) {
      webConfig.update();
      delay(10);
    }
#endif
  }

  uint8_t ch = umConfig.data().wifiChannel;
  if (WiFi.status() == WL_CONNECTED) {
    ch = WiFi.channel();
  } else {
    Serial.println("[WIFI] Not connected; running ESP-NOW on configured channel.");
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
  }

  mesh.configureFromConfig(umConfig.data());
  if (mesh.begin(ch, MESH_NODE)) {
    mesh.onReceiveV2(onClientV2Rx);
    char myMac[18];
    umMacToString(mesh.localMac(), myMac);
    Serial.printf("[CLIENT] Ready: ClientMAC=%s Name='%s' (ch=%u)\n",
                  myMac, umConfig.data().nodeName, (unsigned)ch);
  } else {
    Serial.println("[CLIENT] FATAL: ESP-NOW Init Failed!");
  }

#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.setLocalMac(mesh.localMac());
  if (WiFi.status() == WL_CONNECTED) {
    webConfig.beginStation(umConfig);
  }
#endif
}

void loop() {
  mesh.update();
#if defined(UM_FEATURE_WEBCONFIG)
  webConfig.update();
#endif
}
