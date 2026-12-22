#include "UniversalMeshCoordinator.h"
#include <time.h>

UniversalMeshCoordinator* UniversalMeshCoordinator::_instance = nullptr;

UniversalMeshCoordinator::UniversalMeshCoordinator()
  : _mqtt(_wifiClient),
    _meshKeySet(false),
    _mqttEnabled(false),
    _forwardedMqtt(0),
    _blockedMqtt(0),
    _brokerPort(1883),
    _lastMqttReconnect(0),
    _mqttBackoffMs(5000UL),
    _mqttFirstAttemptDone(false),
    _haDiscWriteIdx(0),
    _v2Observer(nullptr) {
  _instance = this;
  UMConfig::loadDefaults(_cfg);
  memset(_publicKey, 0xAA, 32);
  memset(_meshKey, 0, sizeof(_meshKey));
  memset(_haDiscCache, 0, sizeof(_haDiscCache));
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
    _mqtt.setBufferSize(1024);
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
    _mqtt.setBufferSize(1024);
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
      if (_cfg.mqttChannelSlot >= 0 && i != _cfg.mqttChannelSlot) continue;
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
    clearHaDiscoveryCache();
    snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Connected");
    // Publish Home Assistant MQTT Discovery for this Gateway device itself so child sensors link cleanly via via_device
    char gwMacStr[13];
    const uint8_t* gwMac = _mesh.localMac();
    snprintf(gwMacStr, sizeof(gwMacStr), "%02X%02X%02X%02X%02X%02X",
             gwMac[0], gwMac[1], gwMac[2], gwMac[3], gwMac[4], gwMac[5]);
    String gwId = "um_" + String(gwMacStr);
    String gwStateTopic = "mesh/gateway/" + String(gwMacStr) + "/state";
    JsonDocument gwDisc;
    gwDisc["name"] = "Forwarded MQTT";
    gwDisc["uniq_id"] = gwId + "_fwd_mqtt";
    gwDisc["stat_t"] = gwStateTopic;
    gwDisc["val_tpl"] = "{{ value_json.fwd_mqtt }}";
    gwDisc["stat_cla"] = "total_increasing";
    JsonObject gdev = gwDisc["dev"].to<JsonObject>();
    JsonArray gids = gdev["ids"].to<JsonArray>();
    gids.add(gwId);
    gdev["name"] = _cfg.nodeName[0] ? _cfg.nodeName : "UniversalMesh Gateway";
    gdev["mf"] = "UniversalMesh";
    gdev["mdl"] = "WTW Gateway / Coordinator";
    gdev["sw"] = UM_VERSION;
    String gwDiscStr;
    serializeJson(gwDisc, gwDiscStr);
    _mqtt.publish(("homeassistant/sensor/" + gwId + "_fwd_mqtt/config").c_str(), gwDiscStr.c_str(), true);
    String initState = "{\"fwd_mqtt\":" + String((unsigned long)_forwardedMqtt) +
                       ",\"clients\":" + String((unsigned)_mesh.clientDirectory().count()) + "}";
    _mqtt.publish(gwStateTopic.c_str(), initState.c_str(), true);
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
                                                        const char* fallbackTopic, const char* payload,
                                                        String* outPublishedTopic) {
  if (_cfg.standaloneCoordinator) return false;
  if (_cfg.mqttChannelSlot >= 0 && slot != _cfg.mqttChannelSlot) return false;
  const char* ep = (slot >= 0 && slot < UM_MAX_CHANNELS) ? _cfg.channels[slot].mqttEndpoint : "";
  if (!ep || ep[0] == '\0') {
    if (_mqttEnabled && _mqtt.connected()) {
      if (outPublishedTopic) *outPublishedTopic = fallbackTopic;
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
    while (topicPrefix.endsWith("/")) topicPrefix.remove(topicPrefix.length() - 1);
    String fullTopic = topicPrefix + "/" + String(macStr) + "/" + String(appId);
    if (outPublishedTopic) *outPublishedTopic = fullTopic;

    if (_mqttEnabled && _mqtt.connected() && host == _brokerIp && port == _brokerPort) {
      return _mqtt.publish(fullTopic.c_str(), payload);
    }

    WiFiClient tmpClient;
#if defined(ESP32)
    tmpClient.setConnectionTimeout(2000);
#endif
    PubSubClient tmpMqtt(tmpClient);
    tmpMqtt.setServer(host.c_str(), port);
    tmpMqtt.setBufferSize(1024);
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
    if (outPublishedTopic) *outPublishedTopic = fullTopic;
    return _mqtt.publish(fullTopic.c_str(), payload);
  }
  return false;
}

void UniversalMeshCoordinator::clearHaDiscoveryCache() {
  memset(_haDiscCache, 0, sizeof(_haDiscCache));
  _haDiscWriteIdx = 0;
}

void UniversalMeshCoordinator::publishHaDiscoveryIfNeeded(const char* macStr, const char* stateTopic,
                                                          const char* jsonPayload) {
  if (!_mqttEnabled || !_mqtt.connected() || !macStr || !stateTopic || !jsonPayload) return;
  if (jsonPayload[0] != '{') return;

  JsonDocument doc;
  if (deserializeJson(doc, jsonPayload) || !doc.is<JsonObject>()) return;
  JsonObject obj = doc.as<JsonObject>();

  // Compute lightweight FNV-1a hash of numeric/boolean key names so discovery publishes once per sensor schema
  uint32_t fieldHash = 2166136261UL;
  size_t sensorFields = 0;
  for (JsonPair kv : obj) {
    const char* k = kv.key().c_str();
    if (!k || !k[0] || strcmp(k, "ts") == 0) continue;
    if (!kv.value().is<float>() && !kv.value().is<long>() && !kv.value().is<int>() && !kv.value().is<bool>()) continue;
    for (const char* p = k; *p; p++) {
      fieldHash ^= (uint8_t)(*p);
      fieldHash *= 16777619UL;
    }
    fieldHash ^= 0xFF;
    sensorFields++;
  }
  if (sensorFields == 0) return;

  for (size_t i = 0; i < HA_DISC_CACHE_SIZE; i++) {
    if (_haDiscCache[i].valid && strcmp(_haDiscCache[i].macStr, macStr) == 0 && _haDiscCache[i].fieldHash == fieldHash) {
      return; // Already published HA Discovery for this sensor + field schema
    }
  }

  const char* nodeLabel = obj["node"].is<const char*>() ? obj["node"].as<const char*>() : nullptr;
  const char* roleLabel = obj["role"].is<const char*>() ? obj["role"].as<const char*>() : "UniversalMesh Sensor";
  String devName = (nodeLabel && nodeLabel[0]) ? String(nodeLabel) : ("UM-" + String(macStr + 6));
  String devId = "um_" + String(macStr);

  char gwMacStr[13];
  const uint8_t* gwMac = _mesh.localMac();
  snprintf(gwMacStr, sizeof(gwMacStr), "%02X%02X%02X%02X%02X%02X",
           gwMac[0], gwMac[1], gwMac[2], gwMac[3], gwMac[4], gwMac[5]);

  for (JsonPair kv : obj) {
    const char* key = kv.key().c_str();
    if (!key || !key[0] || strcmp(key, "ts") == 0) continue;
    bool isNum = kv.value().is<float>() || kv.value().is<long>() || kv.value().is<int>();
    bool isBool = kv.value().is<bool>();
    if (!isNum && !isBool) continue;

    // Sanitize key for unique_id / discovery topic
    String safeKey;
    for (const char* p = key; *p; p++) {
      char c = *p;
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
        safeKey += (char)tolower(c);
      } else {
        safeKey += '_';
      }
    }

    const char* devClass = nullptr;
    const char* unit = nullptr;
    const char* stateClass = "measurement";
    if (safeKey.indexOf("temp") >= 0) {
      devClass = "temperature"; unit = "°C";
    } else if (safeKey == "hum" || safeKey.indexOf("humid") >= 0) {
      devClass = "humidity"; unit = "%";
    } else if (safeKey == "rssi") {
      devClass = "signal_strength"; unit = "dBm";
    } else if (safeKey == "batt" || safeKey.indexOf("battery") >= 0) {
      devClass = "battery"; unit = "%";
    } else if (safeKey == "volt" || safeKey.indexOf("voltage") >= 0) {
      devClass = "voltage"; unit = "V";
    } else if (safeKey == "press" || safeKey.indexOf("pressure") >= 0) {
      devClass = "pressure"; unit = "hPa";
    } else if (safeKey == "bri" || safeKey.indexOf("bright") >= 0) {
      unit = "%";
    } else if (safeKey == "uptime") {
      devClass = "duration"; unit = "s"; stateClass = "total_increasing";
    } else if (safeKey == "heap") {
      unit = "B";
    }

    JsonDocument cfgDoc;
    String uid = devId + "_" + safeKey;
    cfgDoc["name"] = safeKey;
    cfgDoc["uniq_id"] = uid;
    cfgDoc["stat_t"] = stateTopic;
    cfgDoc["val_tpl"] = String("{{ value_json.") + key + " }}";
    if (devClass) cfgDoc["dev_cla"] = devClass;
    if (unit) cfgDoc["unit_of_meas"] = unit;
    if (isNum && stateClass) cfgDoc["stat_cla"] = stateClass;

    JsonObject dev = cfgDoc["dev"].to<JsonObject>();
    JsonArray ids = dev["ids"].to<JsonArray>();
    ids.add(devId);
    dev["name"] = devName;
    dev["mf"] = "UniversalMesh";
    dev["mdl"] = roleLabel;
    dev["via_device"] = String("um_") + gwMacStr;

    String discTopic = "homeassistant/sensor/" + uid + "/config";
    String discPayload;
    serializeJson(cfgDoc, discPayload);
    _mqtt.publish(discTopic.c_str(), discPayload.c_str(), true); // retained!
  }

  // Record in cache
  size_t slotIdx = _haDiscWriteIdx % HA_DISC_CACHE_SIZE;
  for (size_t i = 0; i < HA_DISC_CACHE_SIZE; i++) {
    if (_haDiscCache[i].valid && strcmp(_haDiscCache[i].macStr, macStr) == 0) {
      slotIdx = i;
      break;
    }
  }
  if (!_haDiscCache[slotIdx].valid) _haDiscWriteIdx++;
  strncpy(_haDiscCache[slotIdx].macStr, macStr, sizeof(_haDiscCache[slotIdx].macStr) - 1);
  _haDiscCache[slotIdx].macStr[sizeof(_haDiscCache[slotIdx].macStr) - 1] = '\0';
  _haDiscCache[slotIdx].fieldHash = fieldHash;
  _haDiscCache[slotIdx].valid = true;
  UM_DEBUG_PRINTF("[HA-DISC] Published Home Assistant MQTT Discovery for %s (%s, %u entities)\n",
                  devName.c_str(), macStr, (unsigned)sensorFields);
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

  String publishedTopic;
  uint8_t pktFlags = umGetFlags(packet->versionFlags);
  if (!UMConfig::isMqttV2PublishAllowed(_cfg, slot, pktFlags, isEmergency112)) {
    if (!_cfg.standaloneCoordinator) {
      _blockedMqtt++;
      UM_DEBUG_PRINTF("[MQTT-FILTER] Blocked slot=%d ch=%s flags=0x%02X (bound slot=%d)\n",
                      slot, chName, (unsigned)pktFlags, (int)_cfg.mqttChannelSlot);
    }
  } else if (publishToChannelEndpoint(slot, macStr, packet->appId, fallbackTopic.c_str(), textPayload.c_str(), &publishedTopic)) {
    _forwardedMqtt++;
    snprintf(_lastMqttStatus, sizeof(_lastMqttStatus), "Pub %s %02X:%02X", chName, packet->srcMac[4], packet->srcMac[5]);
    publishHaDiscoveryIfNeeded(macStr, publishedTopic.c_str(), textPayload.c_str());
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

    if (!UMConfig::isMqttV1PublishAllowed(_cfg)) {
      if (!_cfg.standaloneCoordinator) _blockedMqtt++;
    } else if (_mqttEnabled && _mqtt.connected()) {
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

      if (!UMConfig::isMqttV1PublishAllowed(_cfg)) {
        if (!_cfg.standaloneCoordinator) _blockedMqtt++;
      } else if (_mqttEnabled && _mqtt.connected()) {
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

    if (!UMConfig::isMqttV1PublishAllowed(_cfg)) {
      if (!_cfg.standaloneCoordinator) _blockedMqtt++;
    } else if (_mqttEnabled && _mqtt.connected()) {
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
