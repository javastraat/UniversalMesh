#include "UniversalMeshCoordinator.h"
#include <time.h>

UniversalMeshCoordinator* UniversalMeshCoordinator::_instance = nullptr;

UniversalMeshCoordinator::UniversalMeshCoordinator()
  : _mqtt(_wifiClient),
    _meshKeySet(false),
    _mqttEnabled(false),
    _forwardedMqtt(0),
    _brokerPort(1883),
    _lastMqttReconnect(0),
    _mqttBackoffMs(5000UL),
    _mqttFirstAttemptDone(false),
    _v2Observer(nullptr) {
  _instance = this;
  UMConfig::loadDefaults(_cfg);
  memset(_publicKey, 0xAA, 32);
  memset(_meshKey, 0, sizeof(_meshKey));
  snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Init");
}

void UniversalMeshCoordinator::setNetworkKey(const char* key) {
  memset(_meshKey, 0, 16);
  if (key) {
    strncpy((char*)_meshKey, key, 16);
    _meshKeySet = true;
  }
}

void UniversalMeshCoordinator::configureChannel(const char* channelName, const char* salt,
                                                uint8_t maxLoRaHops) {
  _mesh.configureChannel(channelName, salt, maxLoRaHops);
}

void UniversalMeshCoordinator::configureFromConfig(const UMNodeConfig& cfg) {
  _cfg = cfg;
  UMConfig::sanitize(_cfg);
  _mesh.configureFromConfig(_cfg);
}

bool UniversalMeshCoordinator::begin(uint8_t channel, const char* mqttBroker, uint16_t mqttPort,
                                     const char* clientId, const char* mqttUser, const char* mqttPass) {
  _mqttEnabled = (!_cfg.standaloneCoordinator) && (mqttBroker != nullptr && mqttBroker[0] != '\0');
  if (_cfg.standaloneCoordinator) {
    snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Off (No MQTT)");
  }
  if (_mqttEnabled) {
    _brokerIp = mqttBroker;
    _brokerPort = mqttPort;
    _clientId = clientId ? clientId : "MeshBridge";
    _mqttUser = mqttUser ? mqttUser : "";
    _mqttPass = mqttPass ? mqttPass : "";

#if defined(ESP32)
    _wifiClient.setConnectionTimeout(2000);
#endif
    _mqtt.setServer(_brokerIp.c_str(), _brokerPort);
    _mqtt.setBufferSize(256);
    _mqtt.setSocketTimeout(2);
    _mqttBackoffMs = 5000UL;
    _mqttFirstAttemptDone = false;
  }
  // NTP needs only WiFi, not MQTT: signed admin commands (reboot/DFU) use the clock as their
  // counter, so a Standalone/No-MQTT gateway must still sync time.
  configTime(0, 0, "pool.ntp.org");

  if (_mesh.begin(channel, MESH_COORDINATOR)) {
    _mesh.onReceive(meshCallbackWrapper);
    _mesh.onReceiveV2(meshV2CallbackWrapper);
    UM_DEBUG_PRINTLN("[BRIDGE] Mesh Radio Online. Role: Coordinator.");
    return true;
  }
  UM_DEBUG_PRINTLN("[BRIDGE] FATAL: ESP-NOW Init Failed!");
  return false;
}

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
bool UniversalMeshCoordinator::beginGateway(const UMNodeConfig& cfg,
                                            const char* mqttBroker, uint16_t mqttPort,
                                            const char* clientId, const char* mqttUser, const char* mqttPass) {
  _cfg = cfg;
  UMConfig::sanitize(_cfg);
  _mqttEnabled = (!_cfg.standaloneCoordinator) && (mqttBroker != nullptr && mqttBroker[0] != '\0');
  if (_cfg.standaloneCoordinator) {
    snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Off (No MQTT)");
  }
  if (_mqttEnabled) {
    _brokerIp = mqttBroker;
    _brokerPort = mqttPort;
    _clientId = clientId ? clientId : "UM-WTW-Gateway";
    _mqttUser = mqttUser ? mqttUser : "";
    _mqttPass = mqttPass ? mqttPass : "";
#if defined(ESP32)
    _wifiClient.setConnectionTimeout(2000);
#endif
    _mqtt.setServer(_brokerIp.c_str(), _brokerPort);
    _mqtt.setBufferSize(256);
    _mqtt.setSocketTimeout(2);
    _mqttBackoffMs = 5000UL;
    _mqttFirstAttemptDone = false;
  }
  // NTP needs only WiFi, not MQTT: signed admin commands (reboot/DFU) use the clock as their
  // counter, so a Standalone/No-MQTT gateway or a WTW Repeater must still sync time.
  configTime(0, 0, "pool.ntp.org");

  bool hasChannelBroker = false;
  if (!_cfg.standaloneCoordinator) {
    for (int i = 0; i < UM_MAX_CHANNELS; i++) {
      if (_cfg.channels[i].enabled && strchr(_cfg.channels[i].mqttEndpoint, ':') != nullptr) {
        hasChannelBroker = true;
        break;
      }
    }
  }
  bool hasAnyMqtt = _mqttEnabled || hasChannelBroker;

  // Sensors -> Wijk -> Coordinator -> Channel -> MQTT is Priority 1:
  // - If standaloneCoordinator == true: skip MQTT completely and run as a full Coordinator/Gateway
  //   (chat, displays, hotspots without an MQTT broker).
  // - Else if LoRa WTW is enabled and NO MQTT is configured: run as WTW Repeater only (role 3).
  MeshRole initialRole = MESH_COORDINATOR;
  if (_cfg.loraWtwEnabled) {
    initialRole = (hasAnyMqtt || _cfg.standaloneCoordinator) ? MESH_WTW_GATEWAY : MESH_WTW_REPEATER;
  }

  if (!_mesh.begin(cfg.wifiChannel, initialRole)) {
    UM_DEBUG_PRINTLN("[GATEWAY] FATAL: ESP-NOW Init Failed!");
    return false;
  }

  _mesh.configureFromConfig(_cfg);
  _mesh.onReceive(meshCallbackWrapper);
  _mesh.onReceiveV2(meshV2CallbackWrapper);

  if (!_cfg.loraWtwEnabled) {
    UM_DEBUG_PRINTLN("[GATEWAY] LoRa WTW disabled in config -> running as local ESP-NOW Coordinator.");
  } else if (!_mesh.enableLoRaEx(_cfg)) {
    UM_DEBUG_PRINTLN("[GATEWAY] WARNING: LoRaEx failed to initialize; running as local ESP-NOW Coordinator.");
  } else if (_cfg.standaloneCoordinator) {
    UM_DEBUG_PRINTLN("[GATEWAY] Standalone Coordinator Mode (No MQTT) -> WTW Gateway Online (ESP-NOW + LoRaEx).");
  } else if (!hasAnyMqtt) {
    UM_DEBUG_PRINTLN("[GATEWAY] No MQTT broker configured -> running as WTW Repeater (relays LoRa & ESP-NOW Cluster; sensors bind to MQTT Coordinators).");
  } else {
    UM_DEBUG_PRINTLN("[GATEWAY] WTW Gateway Online (ESP-NOW + LoRaEx + MQTT).");
  }
  return true;
}
#endif

void UniversalMeshCoordinator::update() {
  _mesh.setMqttOnline(_mqttEnabled && _mqtt.connected());
  _mesh.update();

  if (_mqttEnabled && WiFi.status() == WL_CONNECTED) {
    if (!_mqtt.connected()) {
      unsigned long now = millis();
      if (!_mqttFirstAttemptDone || (now - _lastMqttReconnect >= _mqttBackoffMs)) {
        _lastMqttReconnect = now;
        _mqttFirstAttemptDone = true;
        reconnectMQTT();
      }
    } else {
      _mqtt.loop();
    }
  }
}

void UniversalMeshCoordinator::reconnectMQTT() {
  UM_DEBUG_PRINT("[BRIDGE] Connecting to MQTT Broker... ");
  bool connected = false;
  if (_mqttUser.length() > 0) {
    connected = _mqtt.connect(_clientId.c_str(), _mqttUser.c_str(), _mqttPass.c_str());
  } else {
    connected = _mqtt.connect(_clientId.c_str());
  }

  if (connected) {
    UM_DEBUG_PRINTLN("Connected!");
    _mqttBackoffMs = 5000UL;
    snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Connected");
  } else {
    unsigned long nextMs = _mqttBackoffMs * 2UL;
    if (nextMs > 300000UL) nextMs = 300000UL; // Cap exponential backoff at 5 minutes
    _mqttBackoffMs = nextMs;
    UM_DEBUG_PRINTF("Failed, rc=%d. Retrying in %lus (continuing as Coordinator).\n",
                    _mqtt.state(), (unsigned long)(_mqttBackoffMs / 1000UL));
    snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Err rc=%d (%lus)",
             _mqtt.state(), (unsigned long)(_mqttBackoffMs / 1000UL));
  }
}

void UniversalMeshCoordinator::meshCallbackWrapper(MeshPacket* packet, uint8_t* senderMac) {
  if (_instance) {
    _instance->handleMeshMessage(packet, senderMac);
  }
}

void UniversalMeshCoordinator::meshV2CallbackWrapper(const MeshPacketV2* packet,
                                                     const uint8_t* decryptedPayload,
                                                     size_t decryptedLen,
                                                     bool isEmergency112,
                                                     const uint8_t* senderMac) {
  if (_instance) {
    _instance->handleMeshV2Message(packet, decryptedPayload, decryptedLen, isEmergency112, senderMac);
  }
}

bool UniversalMeshCoordinator::publishToChannelEndpoint(int slot, const char* macStr, uint8_t appId,
                                                        const char* fallbackTopic, const char* payload) {
  if (_cfg.standaloneCoordinator) return false;
  const char* ep = (slot >= 0 && slot < UM_MAX_CHANNELS) ? _cfg.channels[slot].mqttEndpoint : "";
  if (!ep || ep[0] == '\0') {
    if (_mqttEnabled && _mqtt.connected()) {
      return _mqtt.publish(fallbackTopic, payload);
    }
    return false;
  }

  // Check if endpoint specifies a dedicated broker ("mqtt://host:port/topic" or "host:port/topic")
  String epStr(ep);
  if (epStr.startsWith("mqtt://")) {
    epStr = epStr.substring(7);
  }
  int colonIdx = epStr.indexOf(':');
  int slashIdx = epStr.indexOf('/');
  bool hasCustomBroker = (colonIdx > 0 && (slashIdx < 0 || colonIdx < slashIdx));

  if (hasCustomBroker && WiFi.status() == WL_CONNECTED) {
    String host = epStr.substring(0, colonIdx);
    String portStr = (slashIdx > 0) ? epStr.substring(colonIdx + 1, slashIdx) : epStr.substring(colonIdx + 1);
    uint16_t port = (uint16_t)portStr.toInt();
    if (port == 0) port = 1883;
    String topicPrefix = (slashIdx > 0 && slashIdx + 1 < (int)epStr.length()) ? epStr.substring(slashIdx + 1) : String(fallbackTopic);
    String fullTopic = topicPrefix + "/" + String(macStr) + "/" + String(appId);

    if (_mqttEnabled && _mqtt.connected() && host == _brokerIp && port == _brokerPort) {
      return _mqtt.publish(fullTopic.c_str(), payload);
    }

    WiFiClient tmpClient;
#if defined(ESP32)
    tmpClient.setConnectionTimeout(2000);
#endif
    PubSubClient tmpMqtt(tmpClient);
    tmpMqtt.setServer(host.c_str(), port);
    tmpMqtt.setBufferSize(256);
    tmpMqtt.setSocketTimeout(2);
    String cid = "UMCh-" + String(slot) + "-" + String(random(0xffff), HEX);
    bool connected = (_mqttUser.length() > 0)
      ? tmpMqtt.connect(cid.c_str(), _mqttUser.c_str(), _mqttPass.c_str())
      : tmpMqtt.connect(cid.c_str());
    bool ok = false;
    if (connected) {
      ok = tmpMqtt.publish(fullTopic.c_str(), payload);
      tmpMqtt.disconnect();
    }
    return ok;
  }

  // Otherwise treat endpoint as a custom MQTT topic prefix on the primary broker
  if (_mqttEnabled && _mqtt.connected()) {
    String fullTopic = epStr;
    while (fullTopic.endsWith("/")) fullTopic.remove(fullTopic.length() - 1);
    fullTopic += "/" + String(macStr) + "/" + String(appId);
    return _mqtt.publish(fullTopic.c_str(), payload);
  }
  return false;
}

void UniversalMeshCoordinator::handleMeshV2Message(const MeshPacketV2* packet,
                                                   const uint8_t* decryptedPayload,
                                                   size_t decryptedLen,
                                                   bool isEmergency112,
                                                   const uint8_t* senderMac) {
  (void)senderMac;
  if (!packet) return;

  char macStr[13];
  snprintf(macStr, sizeof(macStr), "%02X%02X%02X%02X%02X%02X",
           packet->srcMac[0], packet->srcMac[1], packet->srcMac[2],
           packet->srcMac[3], packet->srcMac[4], packet->srcMac[5]);

  char safePayload[UM_MAX_PAYLOAD_SIZE + 1];
  size_t safeLen = (decryptedLen > UM_MAX_PAYLOAD_SIZE) ? UM_MAX_PAYLOAD_SIZE : decryptedLen;
  if (decryptedPayload && safeLen > 0) {
    memcpy(safePayload, decryptedPayload, safeLen);
  }
  safePayload[safeLen] = '\0';

  String textPayload(safePayload);
  injectTimestamp(textPayload);

  int slot = _mesh.findChannelSlotByHash(packet->channelHash);
  const char* chName = (slot >= 0) ? _mesh.channelAt(slot).channelName : _mesh.activeChannel().channelName;

  char origShort[9];
  char tgtShort[9];
  umMacToShortString(packet->originWijkMac, origShort);
  umMacToShortString(packet->targetWijkMac, tgtShort);

  String fallbackTopic;
  if (isEmergency112 || umHasFlag(packet, UM_FLAG_PRIORITY_EMERGENCY) || slot == 1) {
    fallbackTopic = "mesh/emergency/112/" + String(macStr) + "/" + String(packet->appId);
    UM_DEBUG_PRINTF("[EMERGENCY-112] wijk=%s hops=%u/%u src=%s payload=%s\n",
                    origShort,
                    (unsigned)umGetHopCount(packet->hops),
                    (unsigned)umGetMaxHops(packet->hops),
                    macStr,
                    textPayload.c_str());
  } else if (slot == 0) {
    fallbackTopic = "mesh/public/1/" + String(macStr) + "/" + String(packet->appId);
    UM_DEBUG_PRINTF("[PUBLIC-CH1] wijk=%s->%s src=%s payload=%s\n",
                    origShort, tgtShort, macStr, textPayload.c_str());
  } else {
    fallbackTopic = "mesh/v2/" + String(chName) + "/" + String(macStr) + "/" + String(packet->appId);
    UM_DEBUG_PRINTF("[V2-DATA] ch=%s(0x%04X) wijk=%s->%s src=%s payload=%s\n",
                    chName,
                    (unsigned)packet->channelHash,
                    origShort, tgtShort, macStr, textPayload.c_str());
  }

  if (publishToChannelEndpoint(slot, macStr, packet->appId, fallbackTopic.c_str(), textPayload.c_str())) {
    _forwardedMqtt++;
    snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Pub %s %02X:%02X", chName, packet->srcMac[4], packet->srcMac[5]);
  }

  if (_v2Observer) {
    _v2Observer(packet, decryptedPayload, decryptedLen, isEmergency112, senderMac);
  }
}

void UniversalMeshCoordinator::handleMeshMessage(MeshPacket* packet, uint8_t* senderMac) {
  (void)senderMac;
  char macStr[13];
  snprintf(macStr, sizeof(macStr), "%02X%02X%02X%02X%02X%02X",
           packet->srcMac[0], packet->srcMac[1], packet->srcMac[2],
           packet->srcMac[3], packet->srcMac[4], packet->srcMac[5]);

  if (packet->type == MESH_TYPE_DATA) {
    String topic = "mesh/telemetry/" + String(macStr) + "/" + String(packet->appId);

    char safePayload[UM_V1_MAX_PAYLOAD_SIZE + 1];
    uint8_t safeLen = packet->payloadLen > UM_V1_MAX_PAYLOAD_SIZE ? UM_V1_MAX_PAYLOAD_SIZE : packet->payloadLen;
    memcpy(safePayload, packet->payload, safeLen);
    safePayload[safeLen] = '\0';

    String textPayload(safePayload);
    injectTimestamp(textPayload);

    if (_mqttEnabled && _mqtt.connected()) {
      if (_mqtt.publish(topic.c_str(), textPayload.c_str())) {
        _forwardedMqtt++;
        snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Pub %02X:%02X", packet->srcMac[4], packet->srcMac[5]);
      }
    }
    UM_DEBUG_PRINTF("[DATA] Received from %s: %s\n", macStr, textPayload.c_str());
  }
  else if (packet->type == MESH_TYPE_KEY_REQ) {
    UM_DEBUG_PRINTF("[SECURITY] Node %s requested Public Key. Sending...\n", macStr);
    _mesh.send(packet->srcMac, MESH_TYPE_KEY_REQ, 0x00, _publicKey, 32, 4);
  }
  else if (packet->type == MESH_TYPE_SECURE_DATA) {
    uint8_t decryptedBuffer[200];
    uint8_t decryptedLen = 0;

    if (decryptPayload(packet, decryptedBuffer, &decryptedLen)) {
      String topic = "mesh/secure/" + String(macStr) + "/" + String(packet->appId);
      char safePayload[201];
      uint8_t safeLen = decryptedLen > 200 ? 200 : decryptedLen;
      memcpy(safePayload, decryptedBuffer, safeLen);
      safePayload[safeLen] = '\0';

      String textPayload(safePayload);
      injectTimestamp(textPayload);

      if (_mqttEnabled && _mqtt.connected()) {
        if (_mqtt.publish(topic.c_str(), textPayload.c_str())) {
          _forwardedMqtt++;
          snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Sec %02X:%02X", packet->srcMac[4], packet->srcMac[5]);
        }
      }
      UM_DEBUG_PRINTF("[SECURITY] Decrypted payload from %s: %s\n", macStr, textPayload.c_str());
    } else {
      UM_DEBUG_PRINTLN("[SECURITY] ERROR: Failed to decrypt payload!");
    }
  }
  else if (packet->type == MESH_TYPE_PARANOID_DATA) {
    String topic = "mesh/paranoid/" + String(macStr) + "/" + String(packet->appId);
    String hexPayload = bytesToHex(packet->payload, packet->payloadLen);

    if (_mqttEnabled && _mqtt.connected()) {
      if (_mqtt.publish(topic.c_str(), hexPayload.c_str())) {
        _forwardedMqtt++;
        snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "E2E %02X:%02X", packet->srcMac[4], packet->srcMac[5]);
      }
    }
    UM_DEBUG_PRINTF("[SECURITY] Forwarded PARANOID payload from %s\n", macStr);
  }
  else if (packet->type == MESH_TYPE_PING && packet->payloadLen > 0) {
    char nodeName[65];
    uint8_t nameLen = (packet->payloadLen < 64) ? packet->payloadLen : 64;
    memcpy(nodeName, packet->payload, nameLen);
    nodeName[nameLen] = '\0';
    UM_DEBUG_PRINTF("[DISCOVERY] New Node Joined: %s (%s)\n", macStr, nodeName);
  }
}

String UniversalMeshCoordinator::bytesToHex(const uint8_t* data, uint8_t length) {
  String hexString = "";
  hexString.reserve(length * 2);
  for (size_t i = 0; i < length; i++) {
    if (data[i] < 0x10) {
      hexString += "0";
    }
    hexString += String(data[i], HEX);
  }
  hexString.toUpperCase();
  return hexString;
}

bool UniversalMeshCoordinator::decryptPayload(MeshPacket* packet, uint8_t* output, uint8_t* outputLen) {
  if (!_meshKeySet) return false;

  uint8_t iv[16] = {0};
  memcpy(iv, &packet->msgId, sizeof(packet->msgId));

  if (!UMCrypto::aes128Cfb128Crypt(_meshKey, iv, false, packet->payload, packet->payloadLen, output)) {
    return false;
  }

  *outputLen = packet->payloadLen;
  return true;
}

void UniversalMeshCoordinator::injectTimestamp(String& payload) {
  time_t now;
  time(&now);
  if (now > 1600000000) {
    if (payload.startsWith("{") && payload.endsWith("}")) {
      payload.remove(payload.length() - 1);
      payload += ",\"ts\":";
      payload += String((unsigned long)now);
      payload += "}";
    }
  }
}
