#include "UniversalMesh.h"
#include <time.h>
#if defined(ARDUINO)
#include <math.h>
#if defined(ESP32)
  #include <Preferences.h>
#endif

uint8_t UniversalMesh::_coordinatorMac[6] = {0};

UniversalMesh::UniversalMesh()
  : _clusterMode(UM_DEFAULT_CLUSTER_MODE != 0),
    _loraWtwEnabled(UM_DEFAULT_LORA_WTW_ENABLED != 0),
    _allowRoaming(UM_DEFAULT_ALLOW_ROAMING != 0),
    _ham112Relay(UM_DEFAULT_HAM_112_RELAY != 0),
    _relayEmergency112(UM_NODE_RELAY_112 != 0),
    _mqttOnline(false),
    _registeredWithWijk(false),
    _initialLocalScanDone(false),
    _maxLoRaHops(UM_DEFAULT_MAX_LORA_HOPS),
    _loraBand(UM_ACTIVE_LORA_BAND),
    _latitude(UM_DEFAULT_LATITUDE),
    _longitude(UM_DEFAULT_LONGITUDE),
    _userCallback(nullptr),
    _userV2Callback(nullptr),
    _otaRequestCallback(nullptr),
    _otaStatusCallback(nullptr),
    _lastOtaCounter(0),
    _otaTxCounter(0),
    _role(MESH_NODE),
    _pongReceived(false),
    _coordinatorFound(false),
    _lastDiscoveryPing(0),
    _beginMs(0),
    _lastWijkDiscoveryMs(0),
    _lastClusterSyncMs(0),
    _lastClientRegMs(0),
    _lastTxDrainMs(0),
    _initialWijkDiscoveryDone(false),
    _initialClusterSyncDone(false),
    _meshKeySet(false),
    _bootCount(1),
    _msgSeq(0),
    _relayWindowStartMs(0),
    _relayCountInWindow(0),
    _pageVersion(0),
    _lastPageAnswerMs(0),
    _pendingPageTo{},
    _pendingPageDueMs(0),
    _pendingPage(false),
    _adminKey{},
    _hasAdminKey(false),
    _lastAdminCounter(0)
#if defined(ESP32)
    , _rxQueue(nullptr)
#endif
#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
    , _loraActive(false)
#endif
{
  memset(_myMac, 0, sizeof(_myMac));
  memset(_homeWijkMac, 0, sizeof(_homeWijkMac));
  memset(_preferredWijkMac, 0, sizeof(_preferredWijkMac));
  memset(_ownerWijkMac, 0, sizeof(_ownerWijkMac));
  memset(_homeWijkName, 0, sizeof(_homeWijkName));
  strncpy(_nodeName, UM_DEFAULT_NODE_NAME, sizeof(_nodeName) - 1);
  _nodeName[sizeof(_nodeName) - 1] = '\0';
  strncpy(_clusterName, UM_DEFAULT_CLUSTER_NAME, sizeof(_clusterName) - 1);
  _clusterName[sizeof(_clusterName) - 1] = '\0';
  memset(_meshKey, 0, sizeof(_meshKey));
  memset(_coordinatorMac, 0, sizeof(_coordinatorMac));
  memset(&_stats, 0, sizeof(_stats));
  memset(_channels, 0, sizeof(_channels));
  memset(_pages, 0, sizeof(_pages));
  memset(_hwTarget, 0, sizeof(_hwTarget));
  strncpy(_fwVersion, UM_VERSION, sizeof(_fwVersion) - 1);
  _fwVersion[sizeof(_fwVersion) - 1] = '\0';
  snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "Booted");

  // Slot 0 = Public Channel "1", Slot 1 = Emergency Channel "112"
  _channels[0] = UMCrypto::createPublic1Channel();
  _channels[1] = UMCrypto::createEmergency112Channel();
  _activeChannel = _channels[0];
}

bool UniversalMesh::begin(uint8_t channel, MeshRole role) {
  _role = role;
#if defined(ESP32)
  if (!_rxQueue) {
    _rxQueue = xQueueCreate(UM_ESPNOW_RX_QUEUE_DEPTH, sizeof(UMEspNowRxFrame));
  }
#endif
  _bootCount = UMConfig::incrementBootCount();
  _msgSeq = 0;

  _espNow.onReceive(transportRecvWrapper, this);
  if (!_espNow.begin(channel)) {
    return false;
  }
  _espNow.getLocalMac(_myMac);
  _beginMs = millis();
  _lastWijkDiscoveryMs = _beginMs;
  _lastClusterSyncMs = _beginMs;
  _lastClientRegMs = 0;
  _initialWijkDiscoveryDone = false;
  _initialClusterSyncDone = false;
  _initialLocalScanDone = false;

  if (_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY || _role == MESH_WTW_REPEATER) {
    umMacCopy(_homeWijkMac, _myMac);
    strncpy(_homeWijkName, _nodeName, sizeof(_homeWijkName) - 1);
    _homeWijkName[sizeof(_homeWijkName) - 1] = '\0';
    _registeredWithWijk = true;
    _relayEmergency112 = true;
  } else {
    umMacSetZero(_homeWijkMac);
    _homeWijkName[0] = '\0';
    _registeredWithWijk = false;
    _relayEmergency112 = (UM_NODE_RELAY_112 != 0);
  }

  char macStr[18];
  umMacToString(_myMac, macStr);
  UM_DEBUG_PRINTF("[MESH] v%s ESP-NOW Initialized MAC=%s (ch=%u role=%d name='%s')\n",
                  UM_VERSION, macStr, (unsigned)channel, (int)_role, _nodeName);
  return true;
}

void UniversalMesh::onReceive(MeshReceiveCallback callback) {
  _userCallback = callback;
}

void UniversalMesh::onReceiveV2(MeshReceiveV2Callback callback) {
  _userV2Callback = callback;
}

void UniversalMesh::setNetworkKey(const char* key) {
  memset(_meshKey, 0, 16);
  if (key) {
    strncpy((char*)_meshKey, key, 16);
    _meshKeySet = true;
  }
}

void UniversalMesh::setLocation(float latitude, float longitude) {
  _latitude  = latitude;
  _longitude = longitude;
}

void UniversalMesh::setNodeName(const char* name) {
  if (!name || !name[0]) return;
  strncpy(_nodeName, name, sizeof(_nodeName) - 1);
  _nodeName[sizeof(_nodeName) - 1] = '\0';
  if (_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY || _role == MESH_WTW_REPEATER) {
    strncpy(_homeWijkName, _nodeName, sizeof(_homeWijkName) - 1);
    _homeWijkName[sizeof(_homeWijkName) - 1] = '\0';
  }
}

void UniversalMesh::configureChannel(const char* channelName, const char* salt,
                                     uint8_t maxLoRaHops) {
  _channels[0] = UMCrypto::createPublic1Channel();
  _channels[1] = UMCrypto::createEmergency112Channel();

  if (channelName && strcmp(channelName, UM_CHANNEL_1_NAME) == 0) {
    _activeChannel = _channels[0];
  } else if (channelName && strcmp(channelName, UM_CHANNEL_112_NAME) == 0) {
    _activeChannel = _channels[1];
  } else if (channelName && channelName[0]) {
    _channels[2] = UMCrypto::createChannel(channelName, salt);
    _activeChannel = _channels[2];
  } else {
    _activeChannel = _channels[0];
  }

  _maxLoRaHops = (maxLoRaHops == 0) ? 1 : maxLoRaHops;

  UM_DEBUG_PRINTF("[LOWSECC] Primary='%s' Hash=0x%04X MaxHops=%u (Ch1=0x%04X Ch112=0x%04X)\n",
                  _activeChannel.channelName,
                  (unsigned)_activeChannel.channelHash,
                  (unsigned)_maxLoRaHops,
                  (unsigned)_channels[0].channelHash,
                  (unsigned)_channels[1].channelHash);
}

void UniversalMesh::configureFromConfig(const UMNodeConfig& cfg) {
  setNodeName(cfg.nodeName);
  _maxLoRaHops = (cfg.maxLoRaHops == 0) ? 1 : cfg.maxLoRaHops;
  _loraBand    = cfg.loraBand;
  _latitude    = cfg.latitude;
  _longitude   = cfg.longitude;
  _clusterMode = cfg.clusterMode;
  _loraWtwEnabled = cfg.loraWtwEnabled;
  _allowRoaming = cfg.allowRoaming;
  _ham112Relay = cfg.hamEmergency112Relay;
  strncpy(_clusterName, cfg.clusterName[0] ? cfg.clusterName : UM_DEFAULT_CLUSTER_NAME, sizeof(_clusterName) - 1);
  _clusterName[sizeof(_clusterName) - 1] = '\0';
  if (!_clusterMode) {
    _clusterDir.clear();
  }

  uint8_t prefMac[6] = {0};
  if (cfg.preferredWijkMac[0] && umParseMacString(cfg.preferredWijkMac, prefMac) &&
      !umMacIsZero(prefMac) && !umMacIsBroadcast(prefMac)) {
    umMacCopy(_preferredWijkMac, prefMac);
  } else {
    umMacSetZero(_preferredWijkMac);
  }

  uint8_t ownMac[6] = {0};
  if (cfg.ownerWijkMac[0] && umParseMacString(cfg.ownerWijkMac, ownMac) &&
      !umMacIsZero(ownMac) && !umMacIsBroadcast(ownMac)) {
    umMacCopy(_ownerWijkMac, ownMac);
  } else {
    umMacSetZero(_ownerWijkMac);
  }

  memset(_channels, 0, sizeof(_channels));
  _channels[0] = UMCrypto::createPublic1Channel();
  _channels[1] = UMCrypto::createEmergency112Channel();

  _hasAdminKey = cfg.adminKey[0] != '\0';
  if (_hasAdminKey) umAdminKey(cfg.adminKey, _adminKey);
  else memset(_adminKey, 0, sizeof(_adminKey));

  for (int i = 2; i < UM_MAX_CHANNELS; i++) {
    if (cfg.channels[i].enabled && cfg.channels[i].channelId[0] != '\0') {
      const char* slotKey = UMConfig::effectiveChannelKey(cfg, i);
      _channels[i] = UMCrypto::createChannel(cfg.channels[i].channelId, cfg.channels[i].salt, slotKey);
    }
  }

  int primarySlot = findChannelSlotByName(cfg.channel);
  if (primarySlot < 0 && _channels[UM_WIJK_CHANNEL_SLOT].valid) {
    primarySlot = UM_WIJK_CHANNEL_SLOT; // Default to dedicated Wijk/Home Channel when configured
  }
  _activeChannel = (primarySlot >= 0) ? _channels[primarySlot] : _channels[0];

  char macStr[18];
  umMacToString(_myMac, macStr);
  UM_DEBUG_PRINTF("[LOWSECC] Config loaded: Name='%s' MAC=%s Lat=%.5f Lon=%.5f Primary='%s'(0x%04X)\n",
                  _nodeName, macStr, _latitude, _longitude,
                  _activeChannel.channelName, (unsigned)_activeChannel.channelHash);
}

int UniversalMesh::findChannelSlotByHash(uint16_t channelHash) const {
  for (int i = 0; i < UM_MAX_CHANNELS; i++) {
    if (_channels[i].valid && _channels[i].channelHash == channelHash) {
      return i;
    }
  }
  return -1;
}

int UniversalMesh::findChannelSlotByName(const char* channelId) const {
  if (!channelId || !channelId[0]) return -1;
  for (int i = 0; i < UM_MAX_CHANNELS; i++) {
    if (_channels[i].valid && strcmp(_channels[i].channelName, channelId) == 0) {
      return i;
    }
  }
  return -1;
}

const UMCryptoChannel& UniversalMesh::channelAt(int slot) const {
  if (slot < 0 || slot >= UM_MAX_CHANNELS) return _channels[0];
  return _channels[slot];
}

uint32_t UniversalMesh::nextMessageId() {
  // Strictly monotonic per-boot sequence paired with NVS-persisted _bootCount (prevents CTR nonce reuse)
  _msgSeq++;
  if (_msgSeq == 0) {
    _msgSeq = 1;
    _bootCount = UMConfig::incrementBootCount();
  }
  return _msgSeq;
}

void UniversalMesh::recordPublicChannelMessage(const char* fromLabel, const uint8_t* payload, size_t len) {
  if (fromLabel && fromLabel[0]) {
    strncpy(_stats.lastPublicFrom, fromLabel, sizeof(_stats.lastPublicFrom) - 1);
    _stats.lastPublicFrom[sizeof(_stats.lastPublicFrom) - 1] = '\0';
  }
  if (!payload || len == 0) return;

  char raw[UM_MAX_PAYLOAD_SIZE + 1];
  size_t rLen = (len > UM_MAX_PAYLOAD_SIZE) ? UM_MAX_PAYLOAD_SIZE : len;
  memcpy(raw, payload, rLen);
  raw[rLen] = '\0';

  const char* src = raw;
  size_t srcLen = rLen;
  const char* msgKey = strstr(raw, "\"msg\":\"");
  if (msgKey) {
    const char* start = msgKey + 7;
    const char* end = start;
    while (*end && !(*end == '"' && *(end - 1) != '\\')) end++;
    if (end > start) {
      src = start;
      srcLen = (size_t)(end - start);
    }
  }

  size_t copyLen = (srcLen >= sizeof(_stats.lastPublicMsg)) ? (sizeof(_stats.lastPublicMsg) - 1) : srcLen;
  memcpy(_stats.lastPublicMsg, src, copyLen);
  _stats.lastPublicMsg[copyLen] = '\0';
}

// ============================================================================
// V1 LEGACY SEND API
// ============================================================================

bool UniversalMesh::send(uint8_t destMac[6], uint8_t type, uint8_t appId, const uint8_t* payload, uint8_t len, uint8_t ttl, bool encrypt) {
  MeshPacket p = {};
  p.type = type;
  p.ttl = ttl;
  p.msgId = nextMessageId() % 1000000000UL;

  memcpy(p.destMac, destMac, 6);
  memcpy(p.srcMac, _myMac, 6);
  p.appId = appId;

  if (payload != nullptr && len > 0) {
    p.payloadLen = (len > UM_V1_MAX_PAYLOAD_SIZE) ? UM_V1_MAX_PAYLOAD_SIZE : len;
    if (encrypt && _meshKeySet) {
      uint8_t iv[16] = {0};
      memcpy(iv, &p.msgId, sizeof(p.msgId));
      UMCrypto::aes128Cfb128Crypt(_meshKey, iv, true, payload, p.payloadLen, p.payload);
    } else {
      memcpy(p.payload, payload, p.payloadLen);
    }
  } else {
    p.payloadLen = 0;
  }

  bool ok = _espNow.sendPacket(reinterpret_cast<const uint8_t*>(&p), sizeof(p), _broadcastMac);
  if (ok) {
    _stats.txPackets++;
    snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "TX v1 type 0x%02X", type);
  }
  return ok;
}

bool UniversalMesh::send(uint8_t destMac[6], uint8_t type, uint8_t appId, String payload, uint8_t ttl, bool encrypt) {
  return send(destMac, type, appId, (const uint8_t*)payload.c_str(), payload.length(), ttl, encrypt);
}

bool UniversalMesh::sendToCoordinator(uint8_t appId, uint8_t* payload, uint8_t len) {
  if (!_coordinatorFound) return false;
  return send(_coordinatorMac, MESH_TYPE_DATA, appId, payload, len, 4);
}

bool UniversalMesh::sendToCoordinator(uint8_t appId, String payload) {
  return sendToCoordinator(appId, (uint8_t*)payload.c_str(), payload.length());
}

bool UniversalMesh::sendSecureToCoordinator(uint8_t appId, String payload) {
  if (!_coordinatorFound) return false;
  return send(_coordinatorMac, MESH_TYPE_SECURE_DATA, appId, payload, 4, true);
}

// ============================================================================
// V2 TELEPHONE-STYLE MAC PREFIX & EMERGENCY 112 SEND API
// ============================================================================

bool UniversalMesh::sendV2Dial(const char* channelId,
                               const uint8_t targetWijkMac[6],
                               const uint8_t targetClientMac[6],
                               uint8_t payloadType, uint8_t appId,
                               const uint8_t* payload, size_t len,
                               bool unencryptedHam, uint8_t ttl) {
  int slot = findChannelSlotByName(channelId);
  const UMCryptoChannel& ch = (slot >= 0) ? _channels[slot] : _activeChannel;
  if (!ch.valid) return false;

  bool is112 = ch.isEmergency || UMCrypto::isEmergencyChannelName(ch.channelName);
  bool isPublic1 = UMCrypto::isPublicChannelName(ch.channelName);

  uint8_t effectiveTargetWijk[6];
  uint8_t effectiveDestClient[6];
  uint8_t flags = UM_FLAG_NONE;
  bool wtwRoutable = false;

  if (is112) {
    // Anti-flood & no-repeat guard at origin: prevents accidental double-tap / bouncing button bursts
    if (!_emergGuard.checkAndRecord(_myMac, payload, len, millis())) {
      UM_DEBUG_PRINTLN("[112] Suppressed duplicate/burst outgoing 112 emergency.");
      return false;
    }
    // 112 ALWAYS broadcasts to every Wijk and every client at highest priority
    umMacSetBroadcast(effectiveTargetWijk);
    umMacSetBroadcast(effectiveDestClient);
    flags |= UM_FLAG_PRIORITY_EMERGENCY | UM_FLAG_WTW_ROUTABLE;
    wtwRoutable = true;
    // Cap local ESP-NOW TTL for 112 (0 on coordinators/gateways so displays receive once without bouncing;
    // 1 on leaf nodes so the local gateway receives it once without a multi-hop ESP-NOW storm)
    if (_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY || _role == MESH_WTW_REPEATER) {
      ttl = 0;
    } else if (ttl > 1) {
      ttl = 1;
    }
  } else {
    bool isLocalOnly = (!targetWijkMac) ||
                       umMacIsZero(targetWijkMac) ||
                       (!umMacIsZero(_homeWijkMac) && umMacEqual(targetWijkMac, _homeWijkMac));
    if (isLocalOnly) {
      // Local Wijk communication: zero prefix => never leaves local ESP-NOW mesh
      umMacSetZero(effectiveTargetWijk);
      wtwRoutable = false;
    } else {
      // Remote Wijk prefix (specific Coordinator MAC or FF..FF all-Wijk broadcast)
      umMacCopy(effectiveTargetWijk, targetWijkMac);
      flags |= UM_FLAG_WTW_ROUTABLE;
      wtwRoutable = true;
    }

    if (!targetClientMac || umMacIsZero(targetClientMac)) {
      umMacSetBroadcast(effectiveDestClient);
    } else {
      umMacCopy(effectiveDestClient, targetClientMac);
    }
  }

  if (unencryptedHam) {
    flags |= UM_FLAG_UNENCRYPTED_HAM;
  }

  MeshPacketV2 pkt;
  umInitPacketV2(&pkt, ch.channelHash, nextMessageId(),
                 _homeWijkMac, effectiveTargetWijk,
                 _maxLoRaHops, payloadType, flags, ttl, nullptr, _bootCount);
  umMacCopy(pkt.srcMac, _myMac);
  umMacCopy(pkt.destMac, effectiveDestClient);
  pkt.appId = appId;

  if (!UMCrypto::encryptPacketPayload(ch, &pkt, payload, len)) {
    return false;
  }

  _seenCache.markSeen(pkt.messageId, pkt.payloadType, pkt.srcMac, millis(), pkt.bootCount);

  bool isControlPayload = (payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ ||
                           payloadType == UM_PAYLOAD_WIJK_DISCOVERY_RESP ||
                           payloadType == UM_PAYLOAD_CLIENT_REG_REQ ||
                           payloadType == UM_PAYLOAD_CLIENT_REG_ACK ||
                           payloadType == UM_PAYLOAD_LOCAL_WIJK_SCAN ||
                           payloadType == UM_PAYLOAD_LOCAL_WIJK_ANNOUNCE ||
                           payloadType == UM_PAYLOAD_CLUSTER_SYNC ||
                           payloadType == UM_PAYLOAD_WIJK_PAGE_REQ ||
                           payloadType == UM_PAYLOAD_WIJK_PAGE_RESP ||
                           payloadType == UM_PAYLOAD_WIJK_ADMIN);
  if (isPublic1 && !isControlPayload) {
    recordPublicChannelMessage("LOCAL", payload, len);
  }
  if (is112) {
    _stats.emergency112++;
  }

  // Push to local ESP-NOW unless this is a WTW Gateway sending strictly to a single remote Wijk
  // with Cluster Mode off (or no co-located cluster peers present).
  bool sendLocalEspNow = true;
#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX) && UM_STRICT_WTW_LORA
  if (_loraActive && wtwRoutable && !is112 && !umMacIsBroadcast(effectiveTargetWijk) &&
      !(_clusterMode && _clusterDir.count() > 0)) {
    sendLocalEspNow = false; // Strictly LoRa for remote-prefix WTW traffic from Gateway
  }
#endif
  if (sendLocalEspNow) {
    _txQueue.push(pkt, millis(), false, unencryptedHam);
  }

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
  if (_loraActive && (is112 || wtwRoutable)) {
    _loraTask.submitLocalPacket(pkt, is112);
  }
#endif

  if (is112) {
    update();
  }
  return true;
}

void UniversalMesh::setOwnerWijkMac(const uint8_t wijkMac[6]) {
  if (!wijkMac || umMacIsZero(wijkMac) || umMacIsBroadcast(wijkMac)) {
    umMacSetZero(_ownerWijkMac);
  } else {
    umMacCopy(_ownerWijkMac, wijkMac);
  }
}

bool UniversalMesh::sendHome(uint8_t payloadType, uint8_t appId, const uint8_t* payload, size_t len, uint8_t ttl) {
  if (!_channels[UM_WIJK_CHANNEL_SLOT].valid) {
    UM_DEBUG_PRINTLN("[HOME] Wijk/Home Channel (Slot 2) is not configured.");
    return false;
  }
  uint8_t targetWijk[6] = {0};
  if (!umMacIsZero(_ownerWijkMac) && !umMacEqual(_ownerWijkMac, _homeWijkMac)) {
    umMacCopy(targetWijk, _ownerWijkMac); // Roaming: dial Home Wijk via current serving Wijk over 868 MHz LoRa
  }
  return sendV2Dial(_channels[UM_WIJK_CHANNEL_SLOT].channelName,
                    targetWijk, _broadcastMac,
                    payloadType, appId, payload, len, false, ttl);
}

bool UniversalMesh::sendHome(uint8_t payloadType, uint8_t appId, const String& payload, uint8_t ttl) {
  return sendHome(payloadType, appId, reinterpret_cast<const uint8_t*>(payload.c_str()), payload.length(), ttl);
}

bool UniversalMesh::sendToSensor(const uint8_t sensorMac[6], uint8_t payloadType, uint8_t appId,
                                 const uint8_t* payload, size_t len, const char* channelId, uint8_t ttl) {
  if (!sensorMac || umMacIsZero(sensorMac)) return false;
  const char* chName = (channelId && channelId[0])
                       ? channelId
                       : (_channels[UM_WIJK_CHANNEL_SLOT].valid ? _channels[UM_WIJK_CHANNEL_SLOT].channelName : _activeChannel.channelName);
  uint8_t targetWijk[6] = {0};
  const UMClientEntry* ce = _clientDir.find(sensorMac);
  if (ce && ce->isRoaming && !umMacIsZero(ce->viaWijkMac)) {
    umMacCopy(targetWijk, ce->viaWijkMac); // Route to the foreign Wijk where this sensor is currently roaming!
  }
  return sendV2Dial(chName, targetWijk, sensorMac, payloadType, appId, payload, len, false, ttl);
}

void UniversalMesh::setHardwareTarget(const char* hwTarget, const char* fwVersion) {
  memset(_hwTarget, 0, sizeof(_hwTarget));
  if (hwTarget && hwTarget[0]) {
    strncpy(_hwTarget, hwTarget, sizeof(_hwTarget) - 1);
  }
  if (fwVersion && fwVersion[0]) {
    memset(_fwVersion, 0, sizeof(_fwVersion));
    strncpy(_fwVersion, fwVersion, sizeof(_fwVersion) - 1);
  }
}

bool UniversalMesh::sendOtaCommand(const uint8_t targetSensorMac[6], uint8_t op,
                                   const char* hwTarget, const char* url,
                                   const char* fwSha256Hex,
                                   const uint8_t targetWijkMacOverride[6]) {
  if (!_channels[UM_WIJK_CHANNEL_SLOT].valid) {
    UM_DEBUG_PRINTLN("[OTA] Cannot send OTA command: Wijk/Home Channel (Slot 2) is not configured.");
    return false;
  }
  uint8_t digest[UM_OTA_SHA256_SIZE];
  if (!umOtaParseHexSha256(fwSha256Hex, digest)) {
    UM_DEBUG_PRINTLN("[OTA] Invalid SHA-256 hex digest.");
    return false;
  }

  uint32_t ctr = (uint32_t)time(nullptr);
  if (ctr < 1700000000UL) {
    ctr = (millis() / 1000UL) + 1700000000UL;
  }
  if (ctr <= _otaTxCounter) ctr = _otaTxCounter + 1;
  _otaTxCounter = ctr;

  UMOtaCmdPayload cmd;
  umOtaBuildCmd(cmd, op, ctr, hwTarget, url, digest);

  uint8_t destClient[6];
  if (targetSensorMac && !umMacIsZero(targetSensorMac)) {
    umMacCopy(destClient, targetSensorMac);
  } else {
    umMacSetBroadcast(destClient);
  }

  uint8_t targetWijk[6] = {0};
  if (targetWijkMacOverride && !umMacIsZero(targetWijkMacOverride)) {
    umMacCopy(targetWijk, targetWijkMacOverride);
  } else if (!umMacIsBroadcast(destClient)) {
    const UMClientEntry* ce = _clientDir.find(destClient);
    if (ce && ce->isRoaming && !umMacIsZero(ce->viaWijkMac)) {
      umMacCopy(targetWijk, ce->viaWijkMac);
    }
  }

  return sendV2Dial(_channels[UM_WIJK_CHANNEL_SLOT].channelName,
                    targetWijk, destClient,
                    UM_PAYLOAD_OTA_CMD, 0x00,
                    reinterpret_cast<const uint8_t*>(&cmd), sizeof(cmd),
                    false, 4);
}

bool UniversalMesh::sendOtaStatus(uint8_t state, uint32_t counter, const char* detail) {
  UMOtaStatusPayload st;
  umOtaBuildStatus(st, state, counter, _hwTarget, _fwVersion, detail);
  return sendHome(UM_PAYLOAD_OTA_STATUS, 0x00, reinterpret_cast<const uint8_t*>(&st), sizeof(st), 4);
}

void UniversalMesh::handleOtaCommandPacket(const MeshPacketV2* pkt, int chSlot, const uint8_t* payload, size_t len) {
  if (!pkt || !payload) return;
  // Security: OTA commands are ONLY accepted on the encrypted + HMAC-authenticated Wijk/Home Channel (Slot 2)
  if (chSlot != UM_WIJK_CHANNEL_SLOT || umHasFlag(pkt, UM_FLAG_UNENCRYPTED_HAM)) {
    return;
  }
  if (_role != MESH_NODE) return; // Gateways/Coordinators update via HTTP /ota, not sensor OTA triggers

#if defined(ESP32)
  if (_lastOtaCounter == 0) {
    Preferences p;
    if (p.begin("um_ota", true)) {
      _lastOtaCounter = p.getULong("cnt", 0);
      p.end();
    }
  }
#endif

  UMOtaCmdPayload cmd;
  const char* rejectReason = nullptr;
  if (!umOtaValidateCmd(payload, len, _lastOtaCounter, _hwTarget, cmd, &rejectReason)) {
    UM_DEBUG_PRINTF("[OTA] Rejected command (%s)\n", rejectReason ? rejectReason : "invalid");
    if (rejectReason && strcmp(rejectReason, "hw_mismatch") != 0) {
      sendOtaStatus(UM_OTA_STATE_REJECTED, 0, rejectReason);
    }
    return;
  }

  _lastOtaCounter = cmd.counter;
#if defined(ESP32)
  {
    Preferences p;
    if (p.begin("um_ota", false)) {
      p.putULong("cnt", _lastOtaCounter);
      p.end();
    }
  }
#endif

  if (cmd.op == UM_OTA_OP_CHECK_VER) {
    sendOtaStatus(UM_OTA_STATE_REPORT, cmd.counter, "online");
    return;
  }

  if (_otaRequestCallback) {
    _otaRequestCallback(&cmd, pkt->originWijkMac);
  } else {
    sendOtaStatus(UM_OTA_STATE_REJECTED, cmd.counter, "no_ota_handler");
  }
}

void UniversalMesh::handleOtaStatusPacket(const MeshPacketV2* pkt, int chSlot, const uint8_t* payload, size_t len) {
  if (!pkt || !payload || len != sizeof(UMOtaStatusPayload)) return;
  if (chSlot != UM_WIJK_CHANNEL_SLOT || umHasFlag(pkt, UM_FLAG_UNENCRYPTED_HAM)) return;

  UMOtaStatusPayload st;
  memcpy(&st, payload, sizeof(st));
  st.hwTarget[sizeof(st.hwTarget) - 1] = '\0';
  st.fwVersion[sizeof(st.fwVersion) - 1] = '\0';
  st.detail[sizeof(st.detail) - 1] = '\0';
  if (st.version != UM_OTA_VERSION) return;

  _clientDir.recordOtaStatus(pkt->srcMac, st.state, st.hwTarget, st.fwVersion, st.detail, millis());
  char sShort[9];
  umMacToShortString(pkt->srcMac, sShort);
  snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "OTA %s %s", sShort, umOtaStateName(st.state));
  if (_otaStatusCallback) {
    _otaStatusCallback(pkt->srcMac, &st, pkt->originWijkMac);
  }
}

bool UniversalMesh::sendV2OnChannel(const char* channelId, const uint8_t destMac[6],
                                    uint8_t payloadType, uint8_t appId,
                                    const uint8_t* payload, size_t len,
                                    bool wtwRoutable, bool unencryptedHam, uint8_t ttl) {
  uint8_t targetWijk[6];
  if (wtwRoutable) {
    umMacSetBroadcast(targetWijk);
  } else {
    umMacSetZero(targetWijk);
  }
  return sendV2Dial(channelId, targetWijk, destMac, payloadType, appId, payload, len, unencryptedHam, ttl);
}

bool UniversalMesh::sendV2(const uint8_t destMac[6], uint8_t payloadType, uint8_t appId,
                           const uint8_t* payload, size_t len,
                           bool emergency112, bool wtwRoutable,
                           bool unencryptedHam, uint8_t ttl) {
  const char* targetCh = emergency112 ? UM_CHANNEL_112_NAME : _activeChannel.channelName;
  return sendV2OnChannel(targetCh, destMac, payloadType, appId, payload, len,
                         wtwRoutable || emergency112, unencryptedHam, ttl);
}

bool UniversalMesh::sendEmergency112(uint8_t payloadType, const uint8_t* payload, size_t len, uint8_t appId) {
  return sendV2Dial(UM_CHANNEL_112_NAME, _broadcastMac, _broadcastMac, payloadType, appId, payload, len, false, 1);
}

bool UniversalMesh::sendEmergency112(const char* text, uint8_t payloadType) {
  if (!text) return false;
  return sendEmergency112(payloadType, reinterpret_cast<const uint8_t*>(text), strlen(text), 0x10);
}

bool UniversalMesh::sendV2ToCoordinator(uint8_t appId, const uint8_t* payload, size_t len,
                                        bool wtwRoutable, bool emergency112, uint8_t payloadType) {
  const UMCryptoChannel& ch = emergency112 ? _channels[1] : _activeChannel;
  uint8_t flags = UM_FLAG_ACK_REQ;
  uint8_t targetWijk[6];
  if (emergency112 || ch.isEmergency) {
    if (!_emergGuard.checkAndRecord(_myMac, payload, len, millis())) {
      UM_DEBUG_PRINTLN("[112] Suppressed duplicate/burst outgoing 112 emergency.");
      return false;
    }
    flags |= UM_FLAG_PRIORITY_EMERGENCY | UM_FLAG_WTW_ROUTABLE;
    umMacSetBroadcast(targetWijk);
  } else if (wtwRoutable) {
    flags |= UM_FLAG_WTW_ROUTABLE;
    umMacSetBroadcast(targetWijk);
  } else {
    umMacSetZero(targetWijk);
  }

  MeshPacketV2 pkt;
  umInitPacketV2(&pkt, ch.channelHash, nextMessageId(),
                 _homeWijkMac, targetWijk, _maxLoRaHops, payloadType, flags, 4, nullptr, _bootCount);
  umMacCopy(pkt.srcMac, _myMac);
  umMacCopy(pkt.destMac, (emergency112 || !_coordinatorFound) ? _broadcastMac : _coordinatorMac);
  pkt.appId = appId;

  if (!UMCrypto::encryptPacketPayload(ch, &pkt, payload, len)) {
    return false;
  }

  _seenCache.markSeen(pkt.messageId, pkt.payloadType, pkt.srcMac, millis(), pkt.bootCount);
  size_t wireLen = umPacketV2WireSize(&pkt);

  bool espNowOk = false;
  if (!emergency112 && _coordinatorFound) {
    espNowOk = _espNow.sendPacketWithRetry(reinterpret_cast<const uint8_t*>(&pkt), wireLen,
                                           _coordinatorMac, UM_ESPNOW_MAX_RETRIES);
  } else {
    espNowOk = _espNow.sendPacket(reinterpret_cast<const uint8_t*>(&pkt), wireLen, _broadcastMac);
  }

  if (!espNowOk) {
    UM_DEBUG_PRINTLN("[MESH] UNREACHABLE_LOCAL after 3x ESP-NOW retry -> escalating to WTW gateway!");
#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
    if (_loraActive) {
      return _loraTask.submitLocalPacket(pkt, true);
    }
#endif
    return false;
  }

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
  if (_loraActive && (emergency112 || wtwRoutable)) {
    _loraTask.submitLocalPacket(pkt, emergency112);
  }
#endif

  _stats.txPackets++;
  if (emergency112) {
    _stats.emergency112++;
    snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "TX 112");
  } else {
    snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "TX v2 ch %s", ch.channelName);
    if (UMCrypto::isPublicChannelName(ch.channelName)) {
      recordPublicChannelMessage("LOCAL", payload, len);
    }
  }
  return true;
}

bool UniversalMesh::decryptV2(const MeshPacketV2* pkt, uint8_t* outPlaintext, size_t* outLen,
                              bool* outIs112, int* outChannelSlot) const {
  if (!pkt || !outPlaintext) return false;

  int slot = findChannelSlotByHash(pkt->channelHash);
  if (slot < 0) return false;

  if (outChannelSlot) *outChannelSlot = slot;
  if (outIs112) *outIs112 = _channels[slot].isEmergency || (slot == 1);
  return UMCrypto::decryptPacketPayload(_channels[slot], pkt, outPlaintext, outLen);
}

// ============================================================================
// CLIENT REGISTRATION & LOCAL WIJK SCAN (TRACK LAST 25 ACTIVE CLIENTS PER WIJK)
// ============================================================================

void UniversalMesh::setPreferredWijkMac(const uint8_t wijkMac[6]) {
  if (!wijkMac || umMacIsZero(wijkMac) || umMacIsBroadcast(wijkMac)) {
    umMacSetZero(_preferredWijkMac);
  } else {
    umMacCopy(_preferredWijkMac, wijkMac);
  }
}

bool UniversalMesh::scanLocalWijks() {
  if (_role != MESH_NODE) return false;
  uint8_t zeroWijk[6] = {0};
  UM_DEBUG_PRINTLN("[WIJK-SCAN] Scanning local ESP-NOW Wijks...");
  return sendV2Dial(UM_CHANNEL_1_NAME, zeroWijk, _broadcastMac,
                    UM_PAYLOAD_LOCAL_WIJK_SCAN, 0x00,
                    _myMac, 6, false, 2);
}

bool UniversalMesh::registerWithWijk(const uint8_t wijkMac[6]) {
  if (_role != MESH_NODE) return false;
  _lastClientRegMs = millis();

  bool explicitTarget = (wijkMac != nullptr) && !umMacIsZero(wijkMac) && !umMacIsBroadcast(wijkMac);
  if (explicitTarget) {
    bool changingWijk = !umMacEqual(_homeWijkMac, wijkMac) && !umMacEqual(_preferredWijkMac, wijkMac);
    if (!umMacEqual(_homeWijkMac, wijkMac)) {
      _registeredWithWijk = false;
      umMacSetZero(_homeWijkMac);
      _homeWijkName[0] = '\0';
    }
    if (changingWijk) {
      _wijkDir.clear();
    }
    umMacCopy(_preferredWijkMac, wijkMac);
  } else {
    umMacSetZero(_preferredWijkMac);
  }

  UMClientRegPayload reg;
  memset(&reg, 0, sizeof(reg));
  umMacCopy(reg.clientMac, _myMac);
  strncpy(reg.nodeName, _nodeName, sizeof(reg.nodeName) - 1);

  uint8_t zeroWijk[6] = {0};
  const uint8_t* dest = explicitTarget ? _preferredWijkMac : (_coordinatorFound ? _coordinatorMac : _broadcastMac);
  char destStr[18];
  umMacToString(dest, destStr);
  UM_DEBUG_PRINTF("[CLIENT-REG] Sending registration req as '%s' -> %s\n", _nodeName, destStr);
  return sendV2Dial(UM_CHANNEL_1_NAME, zeroWijk, dest,
                    UM_PAYLOAD_CLIENT_REG_REQ, 0x00,
                    reinterpret_cast<const uint8_t*>(&reg), sizeof(reg), false, 4);
}

bool UniversalMesh::registerWithLocalWijk() {
  if (_role != MESH_NODE) return false;
  if (!umMacIsZero(_preferredWijkMac)) {
    return registerWithWijk(_preferredWijkMac);
  }
  _lastClientRegMs = millis();

  UMClientRegPayload reg;
  memset(&reg, 0, sizeof(reg));
  umMacCopy(reg.clientMac, _myMac);
  strncpy(reg.nodeName, _nodeName, sizeof(reg.nodeName) - 1);

  uint8_t zeroWijk[6] = {0};
  const uint8_t* dest = _coordinatorFound ? _coordinatorMac : _broadcastMac;
  UM_DEBUG_PRINTF("[CLIENT-REG] Sending registration req as '%s'\n", _nodeName);
  return sendV2Dial(UM_CHANNEL_1_NAME, zeroWijk, dest,
                    UM_PAYLOAD_CLIENT_REG_REQ, 0x00,
                    reinterpret_cast<const uint8_t*>(&reg), sizeof(reg), false, 4);
}

void UniversalMesh::handleLocalWijkScan(const MeshPacketV2* pkt) {
  if (_role != MESH_COORDINATOR && _role != MESH_WTW_GATEWAY) return;
  if (!pkt || umMacEqual(pkt->srcMac, _myMac)) return;

  UMWijkBeaconPayload ann;
  memset(&ann, 0, sizeof(ann));
  umMacCopy(ann.wijkMac, _myMac);
  ann.latE7       = (int32_t)lroundf(_latitude * 1e7f);
  ann.lonE7       = (int32_t)lroundf(_longitude * 1e7f);
  ann.role        = (uint8_t)_role;
  ann.loraBand    = _loraBand;
  ann.hops        = 0;
  ann.clientCount = (uint8_t)_clientDir.count();
  ann.uptimeSec   = millis() / 1000UL;
  strncpy(ann.wijkName, _nodeName, sizeof(ann.wijkName) - 1);

  uint8_t zeroWijk[6] = {0};
  sendV2Dial(UM_CHANNEL_1_NAME, zeroWijk, pkt->srcMac,
             UM_PAYLOAD_LOCAL_WIJK_ANNOUNCE, 0x00,
             reinterpret_cast<const uint8_t*>(&ann), sizeof(ann), false, 2);
}

void UniversalMesh::handleLocalWijkAnnounce(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, int16_t rssi) {
  if (_role != MESH_NODE) return;
  if (!pkt || !payload || len < sizeof(UMWijkBeaconPayload)) return;
  if (!umMacEqual(pkt->destMac, _myMac) && !umMacIsBroadcast(pkt->destMac)) return;

  UMWijkBeaconPayload ann;
  memcpy(&ann, payload, sizeof(ann));
  ann.hops = 0;
  if (umMacIsZero(ann.wijkMac)) return;

  _localWijkDir.upsert(ann, millis(), ann.wijkMac, rssi);
  char wShort[9];
  umMacToShortString(ann.wijkMac, wShort);
  UM_DEBUG_PRINTF("[WIJK-SCAN] Found local Wijk %s ('%s') clients=%u rssi=%d\n",
                  wShort, ann.wijkName, (unsigned)ann.clientCount, (int)rssi);
}

void UniversalMesh::handleClientRegReq(const MeshPacketV2* pkt, const uint8_t* payload, size_t len) {
  if (_role != MESH_COORDINATOR && _role != MESH_WTW_GATEWAY) return;
  if (!pkt || !payload || len < sizeof(UMClientRegPayload)) return;
  // Honor explicit unicast client registration to a specific Wijk!
  if (!umMacIsBroadcast(pkt->destMac) && !umMacEqual(pkt->destMac, _myMac)) return;

  UMClientRegPayload reg;
  memcpy(&reg, payload, sizeof(reg));
  const uint8_t* clientMac = umMacIsZero(reg.clientMac) ? pkt->srcMac : reg.clientMac;
  if (umMacEqual(clientMac, _myMac)) return;

  _clientDir.upsert(clientMac, reg.nodeName, millis());

  char cShort[9];
  umMacToShortString(clientMac, cShort);
  UM_DEBUG_PRINTF("[CLIENT-REG] Registered client %s ('%s') total=%u\n",
                  cShort, reg.nodeName, (unsigned)_clientDir.count());
  snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "Reg %s (%u)", cShort, (unsigned)_clientDir.count());

  // Reply atomically with our Wijk identity + up to 6 known neighbor Wijks (1-3 hops) in ONE packet!
  UMWijkBeaconExtPayload ack;
  memset(&ack, 0, sizeof(ack));
  umMacCopy(ack.base.wijkMac, _myMac);
  ack.base.latE7       = (int32_t)lroundf(_latitude * 1e7f);
  ack.base.lonE7       = (int32_t)lroundf(_longitude * 1e7f);
  ack.base.role        = (uint8_t)_role;
  ack.base.loraBand    = _loraBand;
  ack.base.hops        = 0;
  ack.base.clientCount = (uint8_t)_clientDir.count();
  ack.base.uptimeSec   = millis() / 1000UL;
  strncpy(ack.base.wijkName, _nodeName, sizeof(ack.base.wijkName) - 1);
  uint8_t ackRoles[UM_BEACON_MAX_NEIGHBORS];
  ack.neighborCount    = _wijkDir.fillNeighborAds(ack.neighbors, _myMac, UM_MAX_ROUTE_HOPS, ackRoles);
  umPutNeighborRoles(reinterpret_cast<uint8_t*>(ack.neighbors), ack.neighborCount, ackRoles);

  uint8_t zeroWijk[6] = {0};
  sendV2Dial(UM_CHANNEL_1_NAME, zeroWijk, clientMac,
             UM_PAYLOAD_CLIENT_REG_ACK, 0x00,
             reinterpret_cast<const uint8_t*>(&ack), umWijkBeaconExtWireSize(ack.neighborCount), false, 4);

  // Also share full metadata beacons (lat/lon/clients) for known remote Wijks
  shareKnownWijksWithLocalClient(clientMac);
}

void UniversalMesh::shareKnownWijksWithLocalClient(const uint8_t clientMac[6]) {
  size_t total = _wijkDir.count();
  size_t limit = (total > 12) ? 12 : total;
  for (size_t i = 0; i < limit; i++) {
    const UMWijkEntry* e = _wijkDir.at(i);
    if (!e || !e->valid || umMacEqual(e->wijkMac, _myMac)) continue;

    UMWijkBeaconPayload b;
    memset(&b, 0, sizeof(b));
    umMacCopy(b.wijkMac, e->wijkMac);
    b.latE7       = e->latE7;
    b.lonE7       = e->lonE7;
    b.role        = e->role;
    b.loraBand    = e->loraBand;
    b.hops        = (e->hops == 0) ? 1 : e->hops;
    b.clientCount = e->clientCount;
    b.uptimeSec   = 0;
    strncpy(b.wijkName, e->wijkName, sizeof(b.wijkName) - 1);

    MeshPacketV2 respPkt;
    umInitPacketV2(&respPkt, _channels[0].channelHash, nextMessageId(),
                   e->wijkMac, _myMac, _maxLoRaHops,
                   UM_PAYLOAD_WIJK_DISCOVERY_RESP, UM_FLAG_NONE, 2, e->nextHopMac, _bootCount);
    respPkt.hops = umMakeHops(b.hops, _maxLoRaHops);
    umMacCopy(respPkt.srcMac, _myMac);
    umMacCopy(respPkt.destMac, clientMac ? clientMac : _broadcastMac);
    respPkt.appId = 0x00;

    if (UMCrypto::encryptPacketPayload(_channels[0], &respPkt,
                                       reinterpret_cast<const uint8_t*>(&b), sizeof(b))) {
      _seenCache.markSeen(respPkt.messageId, respPkt.payloadType, respPkt.srcMac, millis(), respPkt.bootCount);
      _txQueue.push(respPkt, millis(), false, false);
    }
  }
}

void UniversalMesh::handleClientRegAck(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, int16_t rssi) {
  if (_role != MESH_NODE) return;
  if (!pkt || !payload || len < sizeof(UMWijkBeaconPayload)) return;
  if (!umMacEqual(pkt->destMac, _myMac) && !umMacIsBroadcast(pkt->destMac)) return;

  UMWijkBeaconPayload ack;
  memcpy(&ack, payload, sizeof(ack));
  if (umMacIsZero(ack.wijkMac)) return;

  // Record this local Wijk in _localWijkDir regardless of whether we bind to it
  ack.hops = 0;
  _localWijkDir.upsert(ack, millis(), ack.wijkMac, rssi);

  // If a preferred Wijk is pinned, only accept registration ACK from that Wijk
  if (!umMacIsZero(_preferredWijkMac) && !umMacEqual(_preferredWijkMac, ack.wijkMac)) {
    return;
  }

  // Stay pinned to our registered home Wijk when multiple gateways share a Wi-Fi channel
  if (_registeredWithWijk && !umMacIsZero(_homeWijkMac) && !umMacEqual(_homeWijkMac, ack.wijkMac)) {
    return;
  }

  umMacCopy(_homeWijkMac, ack.wijkMac);
  umMacCopy(_coordinatorMac, ack.wijkMac);
  _coordinatorFound = true;
  _registeredWithWijk = true;
  strncpy(_homeWijkName, ack.wijkName, sizeof(_homeWijkName) - 1);
  _homeWijkName[sizeof(_homeWijkName) - 1] = '\0';

  // Immediately populate known remote Wijk prefixes embedded atomically in CLIENT_REG_ACK!
  if (len >= sizeof(UMWijkBeaconPayload) + 1) {
    uint8_t nCount = payload[sizeof(UMWijkBeaconPayload)];
    if (nCount > UM_BEACON_MAX_NEIGHBORS) nCount = UM_BEACON_MAX_NEIGHBORS;
    size_t needed = sizeof(UMWijkBeaconPayload) + 1 + (size_t)nCount * sizeof(UMWijkNeighborAdv);
    if (len >= needed) {
      uint32_t now = millis();
      const uint8_t* adBase = payload + sizeof(UMWijkBeaconPayload) + 1;
      for (uint8_t i = 0; i < nCount; i++) {
        UMWijkNeighborAdv adv;
        memcpy(&adv, adBase + (size_t)i * sizeof(UMWijkNeighborAdv), sizeof(adv));
        if (umMacIsZero(adv.wijkMac) || umMacIsBroadcast(adv.wijkMac)) continue;
        if (umMacEqual(adv.wijkMac, _myMac) || umMacEqual(adv.wijkMac, _homeWijkMac)) continue;
        uint8_t h = (adv.hops == 0) ? 1 : adv.hops;
        if (h <= UM_MAX_ROUTE_HOPS) {
          char safeName[13];
          memcpy(safeName, adv.wijkName, 12);
          safeName[12] = '\0';
          _wijkDir.upsertIndirectRoute(adv.wijkMac, _homeWijkMac, h, safeName, now, rssi,
                                       umNeighborRole(adBase, len - (size_t)(adBase - payload), nCount, i));
        }
      }
    }
  }

  char wShort[9];
  umMacToShortString(_homeWijkMac, wShort);
  UM_DEBUG_PRINTF("[CLIENT-REG] Registered with home Wijk %s ('%s')\n", wShort, _homeWijkName);
  snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "Wijk %s", wShort);
}

// ============================================================================
// WIJK DISCOVERY (PERIODIC 5-MIN BEACON WITH LAT/LON + 2-HOP NEIGHBOR TABLE)
// ============================================================================

bool UniversalMesh::sendWijkBeacon(uint8_t payloadType) {
  UMWijkBeaconExtPayload ext;
  memset(&ext, 0, sizeof(ext));
  umMacCopy(ext.base.wijkMac, _myMac);
  ext.base.latE7       = (int32_t)lroundf(_latitude * 1e7f);
  ext.base.lonE7       = (int32_t)lroundf(_longitude * 1e7f);
  ext.base.role        = (uint8_t)_role;
  ext.base.loraBand    = _loraBand;
  ext.base.hops        = 0;
  ext.base.clientCount = (uint8_t)_clientDir.count();
  ext.base.uptimeSec   = millis() / 1000UL;
  strncpy(ext.base.wijkName, _nodeName, sizeof(ext.base.wijkName) - 1);

  // Advertise up to 6 known neighbor Wijks (1-hop & 2-hop) so neighbors build a 2..3-hop routing table!
  uint8_t extRoles[UM_BEACON_MAX_NEIGHBORS];
  ext.neighborCount = _wijkDir.fillNeighborAds(ext.neighbors, _myMac, 2, extRoles);
  umPutNeighborRoles(reinterpret_cast<uint8_t*>(ext.neighbors), ext.neighborCount, extRoles);
  size_t wirePayloadLen = umWijkBeaconExtWireSize(ext.neighborCount);

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX) && UM_STRICT_WTW_LORA
  if (_loraActive) {
    // Strictly transmit Wijk Discovery REQ/RESP over LoRa ONLY (never ESP-NOW!)
    MeshPacketV2 pkt;
    umInitPacketV2(&pkt, _channels[0].channelHash, nextMessageId(),
                   _myMac, _broadcastMac, _maxLoRaHops,
                   payloadType, UM_FLAG_WTW_ROUTABLE, 4, _broadcastMac, _bootCount);
    umMacCopy(pkt.srcMac, _myMac);
    umMacCopy(pkt.destMac, _broadcastMac);
    pkt.appId = 0x00;
    if (!UMCrypto::encryptPacketPayload(_channels[0], &pkt,
                                        reinterpret_cast<const uint8_t*>(&ext), wirePayloadLen)) {
      return false;
    }
    _seenCache.markSeen(pkt.messageId, pkt.payloadType, pkt.srcMac, millis(), pkt.bootCount);
    return _loraTask.submitLocalPacket(pkt, true);
  }
#endif

  return sendV2Dial(UM_CHANNEL_1_NAME, _broadcastMac, _broadcastMac,
                    payloadType, 0x00,
                    reinterpret_cast<const uint8_t*>(&ext), wirePayloadLen, false, 4);
}

bool UniversalMesh::triggerWijkDiscovery() {
  if (_role == MESH_NODE) {
    scanLocalWijks();
    return registerWithLocalWijk();
  }
  if (_clusterMode) {
    sendClusterBeacon();
  }
  _lastWijkDiscoveryMs = millis();
  char macStr[18];
  umMacToString(_myMac, macStr);
  UM_DEBUG_PRINTF("[WIJK-DISC] Broadcasting discovery from Wijk %s '%s' (%.5f, %.5f)\n",
                  macStr, _nodeName, _latitude, _longitude);
  return sendWijkBeacon(UM_PAYLOAD_WIJK_DISCOVERY_REQ);
}

bool UniversalMesh::triggerClusterSync() {
  if (!_clusterMode || _role == MESH_NODE) return false;
  return sendClusterBeacon();
}

bool UniversalMesh::sendClusterBeacon() {
  if (!_clusterMode || _role == MESH_NODE || !_espNow.isReady()) return false;
  _lastClusterSyncMs = millis();

  UMClusterBeaconPayload cb;
  memset(&cb, 0, sizeof(cb));
  umMacCopy(cb.peerMac, _myMac);
  cb.role = (uint8_t)_role;
  bool loraUp = false;
#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
  loraUp = _loraActive && _loraWtwEnabled;
#endif
  cb.loraBand = loraUp ? _loraBand : 0;
  cb.flags = 0;
  if (loraUp)       cb.flags |= UM_CLUSTER_FLAG_LORA_ACTIVE;
  if (_mqttOnline)  cb.flags |= UM_CLUSTER_FLAG_MQTT_ONLINE;
  if (_ham112Relay) cb.flags |= UM_CLUSTER_FLAG_HAM_112;
  cb.clientCount = (uint8_t)_clientDir.count();
  cb.clusterHash = UMCrypto::computeChannelHash(_clusterName, "cluster");
  strncpy(cb.clusterName, _clusterName, sizeof(cb.clusterName) - 1);
  strncpy(cb.nodeName, _nodeName, sizeof(cb.nodeName) - 1);

  // Advertise up to 6 non-cluster remote Wijks so cluster peers (433, 868, ESP-NOW MQTT) share routes
  UMWijkNeighborAdv tmpAds[UM_BEACON_MAX_NEIGHBORS];
  uint8_t tmpRoles[UM_BEACON_MAX_NEIGHBORS];
  uint8_t outRoles[UM_BEACON_MAX_NEIGHBORS];
  uint8_t rawCount = _wijkDir.fillNeighborAds(tmpAds, _myMac, 2, tmpRoles);
  uint8_t outCount = 0;
  for (uint8_t i = 0; i < rawCount && outCount < UM_BEACON_MAX_NEIGHBORS; i++) {
    uint8_t nh[6];
    if (_wijkDir.resolveNextHop(tmpAds[i].wijkMac, nh) && _clusterDir.find(nh) != nullptr) {
      continue; // Split-horizon: do not re-advertise routes learned via another cluster peer
    }
    if (_clusterDir.find(tmpAds[i].wijkMac) != nullptr) continue;
    outRoles[outCount] = tmpRoles[i];
    cb.neighbors[outCount++] = tmpAds[i];
  }
  cb.neighborCount = outCount;
  umPutNeighborRoles(reinterpret_cast<uint8_t*>(cb.neighbors), outCount, outRoles);

  size_t wireLen = umClusterBeaconWireSize(outCount);
  MeshPacketV2 pkt;
  uint8_t zeroMac[6] = {0};
  umInitPacketV2(&pkt, _channels[0].channelHash, nextMessageId(),
                 _myMac, zeroMac, 0, UM_PAYLOAD_CLUSTER_SYNC, UM_FLAG_NONE, 0, zeroMac, _bootCount);
  umMacCopy(pkt.srcMac, _myMac);
  umMacCopy(pkt.destMac, _broadcastMac);
  pkt.appId = 0x00;
  if (!UMCrypto::encryptPacketPayload(_channels[0], &pkt,
                                      reinterpret_cast<const uint8_t*>(&cb), wireLen)) {
    return false;
  }
  _seenCache.markSeen(pkt.messageId, pkt.payloadType, pkt.srcMac, millis(), pkt.bootCount);
  return _txQueue.push(pkt, millis(), false, false);
}

void UniversalMesh::handleClusterSync(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, int16_t rssi) {
  (void)pkt;
  if (!_clusterMode || _role == MESH_NODE || !payload) return;
  size_t baseSize = umClusterBeaconWireSize(0);
  if (len < baseSize) return;

  UMClusterBeaconPayload cb;
  memset(&cb, 0, sizeof(cb));
  memcpy(&cb, payload, baseSize);
  cb.clusterName[sizeof(cb.clusterName) - 1] = '\0';
  cb.nodeName[sizeof(cb.nodeName) - 1] = '\0';

  if (umMacEqual(cb.peerMac, _myMac) || umMacIsZero(cb.peerMac)) return;
  if (strcmp(cb.clusterName, _clusterName) != 0) return;

  uint32_t now = millis();
  _clusterDir.upsert(cb, now, rssi);

  // Import remote Wijks reachable via this cluster peer (e.g. 868 MHz peer shares its 868 Wijks with 433/MQTT peers)
  uint8_t nCount = cb.neighborCount;
  if (nCount > UM_BEACON_MAX_NEIGHBORS) nCount = UM_BEACON_MAX_NEIGHBORS;
  size_t needed = umClusterBeaconWireSize(nCount);
  if (len >= needed && nCount > 0) {
    const uint8_t* adBase = payload + baseSize;
    for (uint8_t i = 0; i < nCount; i++) {
      UMWijkNeighborAdv adv;
      memcpy(&adv, adBase + (size_t)i * sizeof(UMWijkNeighborAdv), sizeof(adv));
      if (umMacIsZero(adv.wijkMac) || umMacIsBroadcast(adv.wijkMac)) continue;
      if (umMacEqual(adv.wijkMac, _myMac)) continue;
      if (_clusterDir.find(adv.wijkMac) != nullptr) continue;

      uint8_t totalHops = (uint8_t)(1 + (adv.hops == 0 ? 1 : adv.hops));
      if (totalHops <= UM_MAX_ROUTE_HOPS) {
        char safeName[13];
        memcpy(safeName, adv.wijkName, 12);
        safeName[12] = '\0';
        _wijkDir.upsertIndirectRoute(adv.wijkMac, cb.peerMac, totalHops, safeName, now, rssi,
                                     umNeighborRole(adBase, len - baseSize, nCount, i));
      }
    }
  }

  char pShort[9];
  umMacToShortString(cb.peerMac, pShort);
  UM_DEBUG_PRINTF("[CLUSTER] Peer %s '%s' band=%u mqtt=%d lora=%d routes=%u rssi=%d\n",
                  pShort, cb.nodeName, (unsigned)cb.loraBand,
                  (cb.flags & UM_CLUSTER_FLAG_MQTT_ONLINE) ? 1 : 0,
                  (cb.flags & UM_CLUSTER_FLAG_LORA_ACTIVE) ? 1 : 0,
                  (unsigned)nCount, (int)rssi);
}

void UniversalMesh::handleWijkDiscoveryPacket(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, int16_t rssi) {
  if (!pkt || !payload || len < sizeof(UMWijkBeaconPayload)) return;
  UMWijkBeaconPayload beacon;
  memcpy(&beacon, payload, sizeof(beacon));
  if (umMacIsZero(beacon.wijkMac)) return;

  uint8_t pktHops = umGetHopCount(pkt->hops);
  if (pktHops > 0) beacon.hops = pktHops;
  if (beacon.hops == 0) beacon.hops = 1;

  // Ignore our own Wijk (both for Coordinator and for a registered Client's home Wijk)
  if (umMacEqual(beacon.wijkMac, _myMac) ||
      (!umMacIsZero(_homeWijkMac) && umMacEqual(beacon.wijkMac, _homeWijkMac))) {
    return;
  }

  // Determine nextHopMac:
  // - On Client receiving shared route from Coordinator: use pkt->nextHopWijkMac if specific
  // - On Gateway receiving direct 1-hop LoRa beacon: nextHopMac = beacon.wijkMac
  const uint8_t* viaMac = beacon.wijkMac;
  if (!umMacIsZero(pkt->nextHopWijkMac) && !umMacIsBroadcast(pkt->nextHopWijkMac)) {
    viaMac = pkt->nextHopWijkMac;
  }

  uint32_t now = millis();
  _wijkDir.upsert(beacon, now, viaMac, rssi);

  // Learn 2-hop & 3-hop indirect routes from advertised neighbors inside extended beacon!
  if (len >= sizeof(UMWijkBeaconPayload) + 1) {
    uint8_t nCount = payload[sizeof(UMWijkBeaconPayload)];
    if (nCount > UM_BEACON_MAX_NEIGHBORS) nCount = UM_BEACON_MAX_NEIGHBORS;
    size_t needed = sizeof(UMWijkBeaconPayload) + 1 + (size_t)nCount * sizeof(UMWijkNeighborAdv);
    if (len >= needed) {
      const uint8_t* adBase = payload + sizeof(UMWijkBeaconPayload) + 1;
      for (uint8_t i = 0; i < nCount; i++) {
        UMWijkNeighborAdv adv;
        memcpy(&adv, adBase + (size_t)i * sizeof(UMWijkNeighborAdv), sizeof(adv));
        if (umMacIsZero(adv.wijkMac) || umMacIsBroadcast(adv.wijkMac)) continue;
        // Split-horizon: never install a route to ourselves or our home Wijk
        if (umMacEqual(adv.wijkMac, _myMac)) continue;
        if (!umMacIsZero(_homeWijkMac) && umMacEqual(adv.wijkMac, _homeWijkMac)) continue;

        uint8_t totalHops = (uint8_t)(beacon.hops + (adv.hops == 0 ? 1 : adv.hops));
        if (totalHops <= UM_MAX_ROUTE_HOPS) {
          char safeName[13];
          memcpy(safeName, adv.wijkName, 12);
          safeName[12] = '\0';
          _wijkDir.upsertIndirectRoute(adv.wijkMac, viaMac, totalHops, safeName, now, rssi,
                                       umNeighborRole(adBase, len - (size_t)(adBase - payload), nCount, i));
        }
      }
    }
  }

  char wShort[9];
  umMacToShortString(beacon.wijkMac, wShort);
  UM_DEBUG_PRINTF("[WIJK-DISC] %s from Wijk %s '%s' (%.5f, %.5f) clients=%u hops=%u\n",
                  (pkt->payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ) ? "REQ" : "RESP",
                  wShort, beacon.wijkName,
                  beacon.latE7 / 1e7f, beacon.lonE7 / 1e7f,
                  (unsigned)beacon.clientCount, (unsigned)beacon.hops);

  if (pkt->payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ &&
      (_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY || _role == MESH_WTW_REPEATER)) {
    sendWijkBeacon(UM_PAYLOAD_WIJK_DISCOVERY_RESP);

    // Share newly updated remote Wijk routes with local clients on ESP-NOW (Coordinators/Gateways)
    if (_role != MESH_WTW_REPEATER) {
      shareKnownWijksWithLocalClient(_broadcastMac);
    }
  }
}

// ============================================================================
// WIJK STATUS PAGE (UM_PAYLOAD_WIJK_PAGE_REQ / _RESP, Public channel, routed like WTW traffic)
// ============================================================================

bool UniversalMesh::requestWijkPage(const uint8_t wijkMac[6]) {
  if (!wijkMac || umMacIsZero(wijkMac) || umMacIsBroadcast(wijkMac) || umMacEqual(wijkMac, _myMac)) return false;
  const uint8_t page = 0;
  return sendV2Dial(UM_CHANNEL_1_NAME, wijkMac, _broadcastMac, UM_PAYLOAD_WIJK_PAGE_REQ, 0x00, &page, 1, false, 4);
}

UniversalMesh::AdminSendResult UniversalMesh::sendWijkAdmin(const uint8_t wijkMac[6], uint8_t op) {
  if (!wijkMac || umMacIsZero(wijkMac) || umMacIsBroadcast(wijkMac) || umMacEqual(wijkMac, _myMac)) return ADMIN_BAD_TARGET;
  if (op != UM_ADMIN_OP_REBOOT && op != UM_ADMIN_OP_DFU_BLE) return ADMIN_BAD_TARGET;
  if (!_hasAdminKey) return ADMIN_NO_KEY;
  time_t now = time(nullptr);
  if (now < (time_t)UM_ADMIN_MIN_TIME) return ADMIN_NO_TIME;   // the counter is our clock: wait for NTP
  uint32_t counter = (uint32_t)now;
  if (counter <= _lastAdminCounter) counter = _lastAdminCounter + 1;   // two commands in one second
  _lastAdminCounter = counter;
  UMAdminPayload p;
  umAdminSign(_adminKey, op, counter, wijkMac, p);
  bool ok = sendV2Dial(UM_CHANNEL_1_NAME, wijkMac, _broadcastMac, UM_PAYLOAD_WIJK_ADMIN, 0x00,
                       reinterpret_cast<const uint8_t*>(&p), sizeof(p), false, 4);
  char w[9];
  umMacToShortString(wijkMac, w);
  UM_DEBUG_PRINTF("[ADMIN] %s to Wijk %s: %s\n", umAdminOpName(op), w, ok ? "sent" : "send failed");
  return ok ? ADMIN_SENT : ADMIN_SEND_FAILED;
}

const char* UniversalMesh::wijkPage(const uint8_t wijkMac[6], uint32_t* ageMs) const {
  for (int i = 0; i < UM_PAGE_CACHE; i++) {
    if (_pages[i].valid && umMacEqual(_pages[i].wijkMac, wijkMac)) {
      if (ageMs) *ageMs = millis() - _pages[i].receivedMs;
      return _pages[i].text;
    }
  }
  return nullptr;
}

size_t UniversalMesh::buildOwnPage(char* out, size_t max) const {
  uint32_t up = millis() / 1000UL;
  size_t wijks = 0, repeaters = 0;
  _wijkDir.countByRole(&wijks, &repeaters);
  int n = snprintf(out, max, "%s\n%s, up %lud %02lu:%02lu\nclients %u, Wijks %u, repeaters %u\nmesh rx %lu tx %lu\n",
                   _nodeName,
                   _role == MESH_WTW_REPEATER ? "WTW repeater" : (_role == MESH_WTW_GATEWAY ? "WTW gateway" : "Coordinator"),
                   (unsigned long)(up / 86400UL), (unsigned long)(up / 3600UL % 24UL), (unsigned long)(up / 60UL % 60UL),
                   (unsigned)_clientDir.count(), (unsigned)wijks, (unsigned)repeaters,
                   (unsigned long)_stats.rxPackets, (unsigned long)_stats.txPackets);
#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
  if (_loraActive && n > 0 && (size_t)n < max) {
    const WTWRouter::Stats& rs = const_cast<WTWRouter&>(_wtwRouter).stats();
    const DutyCycleTracker& d = const_cast<WTWRouter&>(_wtwRouter).dutyCycle();
    uint32_t budget = d.getHourlyBudgetMs();
    unsigned dutyPct = budget ? (unsigned)(d.usedMsInWindow(millis()) * 100UL / budget) : 0;
    n += snprintf(out + n, max - n, "LoRa rx %lu tx %lu relayed %lu\nduty %u%%\nduty-drop %lu\n",
                  (unsigned long)_loraTask.rxCount(), (unsigned long)_loraTask.txCount(),
                  (unsigned long)rs.relayedLoRa, dutyPct, (unsigned long)rs.droppedDutyCycle);
  }
#endif
  // boot count, free heap and firmware (the D1L shows them as tiles; older D1Ls skip the line)
  if (n > 0 && (size_t)n < max) {
#if defined(ESP32)
    n += snprintf(out + n, max - n, "boot %u heap %luk v%s\n", (unsigned)_bootCount,
                  (unsigned long)(ESP.getFreeHeap() / 1024UL), UM_VERSION);
#else
    n += snprintf(out + n, max - n, "boot %u v%s\n", (unsigned)_bootCount, UM_VERSION);
#endif
  }
  if (n < 0) return 0;
  return (size_t)n < max ? (size_t)n : max - 1;
}

void UniversalMesh::handleWijkPagePacket(const MeshPacketV2* pkt, const uint8_t* payload, size_t len) {
  // Only pages and requests addressed to this Wijk; Coordinators / Gateways see all traffic go by
  if (!pkt || _role == MESH_NODE || !umMacEqual(pkt->targetWijkMac, _myMac)) return;
  if (umMacIsZero(pkt->originWijkMac) || umMacEqual(pkt->originWijkMac, _myMac)) return;

  if (pkt->payloadType == UM_PAYLOAD_WIJK_PAGE_REQ) {
    uint32_t now = millis();
    if (_lastPageAnswerMs && now - _lastPageAnswerMs < 10000UL) return;   // at most one page per 10 s (air time)
    _lastPageAnswerMs = now;
    umMacCopy(_pendingPageTo, pkt->originWijkMac);
    _pendingPageDueMs = now + 300UL + (uint32_t)(micros() % 400UL);
    _pendingPage = true;
    return;
  }

  // An answer: keep it per Wijk (replace that Wijk's old page, else the oldest entry)
  int slot = -1;
  for (int i = 0; i < UM_PAGE_CACHE && slot < 0; i++)
    if (_pages[i].valid && umMacEqual(_pages[i].wijkMac, pkt->originWijkMac)) slot = i;
  if (slot < 0) {
    slot = 0;
    for (int i = 0; i < UM_PAGE_CACHE; i++) {
      if (!_pages[i].valid) { slot = i; break; }
      if (_pages[i].receivedMs < _pages[slot].receivedMs) slot = i;
    }
  }
  UMPageEntry& e = _pages[slot];
  umMacCopy(e.wijkMac, pkt->originWijkMac);
  e.receivedMs = millis();
  e.valid = true;
  size_t n = len > UM_MAX_PAYLOAD_SIZE ? UM_MAX_PAYLOAD_SIZE : len;
  for (size_t i = 0; i < n; i++) {
    char ch = (char)payload[i];
    e.text[i] = (ch == '\n' || (ch >= 0x20 && ch < 0x7F)) ? ch : '?';   // plain text only
  }
  e.text[n] = '\0';
  _pageVersion++;
  char w[9];
  umMacToShortString(pkt->originWijkMac, w);
  UM_DEBUG_PRINTF("[PAGE] page from Wijk %s (%u bytes)\n", w, (unsigned)n);
}

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
bool UniversalMesh::enableLoRaEx(const UMNodeConfig& cfg) {
  configureFromConfig(cfg);
  if (!cfg.loraWtwEnabled) {
    _loraActive = false;
    _role = MESH_COORDINATOR;
    UM_DEBUG_PRINTLN("[LORAEX] LoRa WTW disabled in config -> falling back to local ESP-NOW/MQTT Coordinator.");
    return false;
  }
  _wtwRouter.begin(cfg, _myMac, _activeChannel, &_wijkDir, &_clusterDir);
  _loraActive = _loraTask.begin(&_loraTransport, &_wtwRouter);
  if (!_loraActive) {
    _role = MESH_COORDINATOR;
  }
  char macStr[18];
  umMacToString(_myMac, macStr);
  UM_DEBUG_PRINTF("[LORAEX] Gateway start %s (band=%u wijk=%s cluster=%s/'%s')\n",
                  _loraActive ? "OK" : "FAILED (local fallback)",
                  (unsigned)cfg.loraBand, macStr,
                  _clusterMode ? "ON" : "OFF", _clusterName);
  return _loraActive;
}
#endif

#if defined(ESP32)
bool UniversalMesh::connectWiFiOnChannel(const char* ssid, const char* pass,
                                         uint8_t preferredChannel, uint32_t timeoutMs) {
  if (!ssid || ssid[0] == '\0') return false;

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, false);
  delay(100);

  int32_t bestRssi = -999;
  uint8_t bestBssid[6] = {0};
  bool foundPreferred = false;

  if (preferredChannel >= 1 && preferredChannel <= 13) {
    UM_DEBUG_PRINTF("[WIFI] Scanning '%s' for preferred Channel %u...\n", ssid, (unsigned)preferredChannel);
    int n = WiFi.scanNetworks(false, false, false, 150);
    for (int i = 0; i < n; i++) {
      if (WiFi.SSID(i) == ssid && WiFi.channel(i) == preferredChannel) {
        int32_t rssi = WiFi.RSSI(i);
        uint8_t* bssid = WiFi.BSSID(i);
        if (bssid && (!foundPreferred || rssi > bestRssi)) {
          bestRssi = rssi;
          memcpy(bestBssid, bssid, 6);
          foundPreferred = true;
        }
      }
    }
    WiFi.scanDelete();
  }

  if (foundPreferred) {
    UM_DEBUG_PRINTF("[WIFI] Pinning '%s' on Ch %u (BSSID %02X:%02X:%02X:%02X:%02X:%02X, RSSI %ld)\n",
                    ssid, (unsigned)preferredChannel,
                    bestBssid[0], bestBssid[1], bestBssid[2], bestBssid[3], bestBssid[4], bestBssid[5],
                    (long)bestRssi);
    WiFi.begin(ssid, pass, preferredChannel, bestBssid, true);
  } else {
    UM_DEBUG_PRINTF("[WIFI] Preferred Ch %u not found for '%s'; connecting to strongest AP...\n",
                    (unsigned)preferredChannel, ssid);
    WiFi.begin(ssid, pass);
  }

  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0 < timeoutMs)) {
    delay(250);
    UM_DEBUG_PRINT(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    UM_DEBUG_PRINTF("\n[WIFI] Connected IP=%s ch=%u\n",
                    WiFi.localIP().toString().c_str(),
                    (unsigned)WiFi.channel());
    return true;
  }

  if (foundPreferred) {
    UM_DEBUG_PRINTLN("\n[WIFI] Pinned AP failed, retrying any AP...");
    WiFi.disconnect(false, false);
    WiFi.begin(ssid, pass);
    t0 = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - t0 < timeoutMs / 2)) {
      delay(250);
      UM_DEBUG_PRINT(".");
    }
    if (WiFi.status() == WL_CONNECTED) {
      UM_DEBUG_PRINTF("\n[WIFI] Connected IP=%s ch=%u\n",
                      WiFi.localIP().toString().c_str(),
                      (unsigned)WiFi.channel());
      return true;
    }
  }

  UM_DEBUG_PRINTLN("\n[WIFI] Connection timed out.");
  return false;
}
#endif

// ============================================================================
// DISCOVERY & RTC HELPERS
// ============================================================================

uint8_t UniversalMesh::findCoordinatorChannel(const char* nodeName) {
  (void)nodeName;
  uint8_t pingData[] = {0x50, 0x49, 0x4E, 0x47}; // "PING"
  size_t pingLen = sizeof(pingData);

  for (uint8_t ch = 1; ch <= 13; ch++) {
    _espNow.setChannel(ch);
    delay(10);

    UM_DEBUG_PRINTF("[MESH] Pinging Channel %d...\n", ch);
    _pongReceived = false;
    _espNow.sendPacket(pingData, pingLen, _broadcastMac);

    unsigned long startWait = millis();
    while (millis() - startWait < 150) {
#if defined(ESP32)
      drainRxQueue();
#endif
      if (_pongReceived) {
        UM_DEBUG_PRINTF("[MESH] PONG received on Channel %d!\n", ch);
        return ch;
      }
      delay(5);
    }
  }
  return 0;
}

void UniversalMesh::setCoordinatorMac(uint8_t* mac) {
  memcpy(_coordinatorMac, mac, 6);
  _coordinatorFound = true;
}

void UniversalMesh::getCoordinatorMac(uint8_t* mac) {
  memcpy(mac, _coordinatorMac, 6);
}

bool UniversalMesh::isCoordinatorFound() {
  return _coordinatorFound;
}

// ============================================================================
// RECEIVE DISPATCH (V1 + V2 MAC PREFIX ROUTING + CLIENT REG + WIJK DISCOVERY)
// ============================================================================

void UniversalMesh::transportRecvWrapper(const uint8_t* data, size_t len, const uint8_t* senderMac, int16_t rssi, void* ctx) {
  UniversalMesh* self = static_cast<UniversalMesh*>(ctx);
  if (!self || !data || len == 0) return;
#if defined(ESP32)
  if (self->_rxQueue) {
    UMEspNowRxFrame frame;
    if (senderMac) memcpy(frame.senderMac, senderMac, 6);
    else memset(frame.senderMac, 0, 6);
    frame.rssi = rssi;
    frame.len = (len > sizeof(frame.data)) ? (uint16_t)sizeof(frame.data) : (uint16_t)len;
    memcpy(frame.data, data, frame.len);
    xQueueSend(self->_rxQueue, &frame, 0);
    return;
  }
#endif
  self->handleTransportReceive(senderMac, data, len, rssi);
}

#if defined(ESP32)
void UniversalMesh::drainRxQueue() {
  if (!_rxQueue) return;
  UMEspNowRxFrame frame;
  int budget = 8;
  while (budget-- > 0 && xQueueReceive(_rxQueue, &frame, 0) == pdTRUE) {
    handleTransportReceive(frame.senderMac, frame.data, frame.len, frame.rssi);
  }
}
#endif

void UniversalMesh::handleTransportReceive(const uint8_t* mac, const uint8_t* data, size_t len, int16_t rssi) {
  if (!data || len == 0) return;

  if (len == 4 && memcmp(data, "PING", 4) == 0) {
    if (_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY) {
      uint8_t pongData[] = {0x50, 0x4F, 0x4E, 0x47}; // "PONG"
      _espNow.sendPacket(pongData, 4, _broadcastMac);
    }
    return;
  }
  if (len == 4 && memcmp(data, "PONG", 4) == 0) {
    _pongReceived = true;
    if (mac) {
      memcpy(_coordinatorMac, mac, 6);
      _coordinatorFound = true;
    }
    return;
  }

  if (umIsValidPacketV2(data, len)) {
    handleV2Receive(mac, data, len, rssi);
  } else if (umIsLegacyPacketV1(data, len)) {
    handleLegacyV1Receive(mac, data, len);
  }
}

void UniversalMesh::handleLegacyV1Receive(const uint8_t* mac, const uint8_t* data, size_t len) {
  if (len < sizeof(MeshPacket)) return;
  MeshPacket* p = const_cast<MeshPacket*>(reinterpret_cast<const MeshPacket*>(data));

  if (!_seenCache.checkAndMark(p->msgId, p->type, millis())) {
    _stats.rxPackets++;
    snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "RX v1 %02X:%02X type %02X", p->srcMac[4], p->srcMac[5], p->type);
    if (p->type == MESH_TYPE_PING) {
      uint8_t replyAppId = (_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY) ? 0xFF : 0x00;
      send(p->srcMac, MESH_TYPE_PONG, replyAppId, nullptr, 0, p->ttl);

      if ((_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY) && p->payloadLen > 0 && _userCallback) {
        _userCallback(p, const_cast<uint8_t*>(mac));
      }
    }

    if (_role == MESH_NODE && p->type == MESH_TYPE_PONG && p->appId == 0xFF) {
      memcpy(_coordinatorMac, p->srcMac, 6);
      _coordinatorFound = true;
    }

    bool isForMe = (memcmp(p->destMac, _myMac, 6) == 0) || (memcmp(p->destMac, _broadcastMac, 6) == 0);
    bool terminalData = (p->type == MESH_TYPE_DATA && memcmp(p->destMac, _myMac, 6) == 0);

    if (isForMe && _userCallback && p->type != MESH_TYPE_PING) {
      _userCallback(p, const_cast<uint8_t*>(mac));
    }

    if (p->ttl > 0 && !terminalData) {
      uint8_t relayBuffer[sizeof(MeshPacket)];
      memcpy(relayBuffer, data, sizeof(MeshPacket));
      reinterpret_cast<MeshPacket*>(relayBuffer)->ttl--;
      if (_espNow.sendPacket(relayBuffer, sizeof(MeshPacket), _broadcastMac)) {
        _stats.forwardedMesh++;
      }
    }
  }
}

void UniversalMesh::handleV2Receive(const uint8_t* mac, const uint8_t* data, size_t len, int16_t rssi) {
  MeshPacketV2 pkt;
  memset(&pkt, 0, sizeof(pkt));
  memcpy(&pkt, data, len > sizeof(MeshPacketV2) ? sizeof(MeshPacketV2) : len);

  bool fromClusterPeer = _clusterMode &&
                         (_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY || _role == MESH_WTW_REPEATER) &&
                         ((mac && _clusterDir.find(mac) != nullptr) ||
                          (!umMacIsZero(pkt.originWijkMac) && _clusterDir.find(pkt.originWijkMac) != nullptr));

#if UM_STRICT_WTW_LORA
  // Strict Wijk-to-Wijk over LoRa enforcement (bypassed for authenticated co-located Cluster Peers when Cluster Mode is ON):
  bool isLocalWijkControl = (pkt.payloadType == UM_PAYLOAD_LOCAL_WIJK_SCAN ||
                             pkt.payloadType == UM_PAYLOAD_LOCAL_WIJK_ANNOUNCE ||
                             pkt.payloadType == UM_PAYLOAD_CLIENT_REG_REQ ||
                             pkt.payloadType == UM_PAYLOAD_CLIENT_REG_ACK ||
                             pkt.payloadType == UM_PAYLOAD_CLUSTER_SYNC);
  bool fromForeignWijk = !umMacIsZero(pkt.originWijkMac) &&
                         !umMacIsZero(_homeWijkMac) &&
                         !umMacEqual(pkt.originWijkMac, _homeWijkMac);
  if (fromForeignWijk && !isLocalWijkControl && !fromClusterPeer) {
    if (_role == MESH_WTW_GATEWAY || _role == MESH_WTW_REPEATER || umGetHopCount(pkt.hops) == 0) {
      return;
    }
  }
#endif

  // Verify channel is known AND 8-byte HMAC-SHA256 MIC is authentic BEFORE touching seen-cache or relaying!
  int chSlot = findChannelSlotByHash(pkt.channelHash);
  if (chSlot < 0) {
    // Roaming uplink passthrough (868 MHz ISM only, allowRoaming ON, registered local client,
    // WTW-routable to a remote Home Wijk, per-client rate-limited):
#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
    if (_allowRoaming && _loraActive && _loraWtwEnabled && _loraBand == 2 &&
        (_role == MESH_WTW_GATEWAY || _role == MESH_COORDINATOR) &&
        umHasFlag(&pkt, UM_FLAG_WTW_ROUTABLE) &&
        !umHasFlag(&pkt, UM_FLAG_UNENCRYPTED_HAM) &&
        !umMacIsZero(pkt.targetWijkMac) &&
        !umMacIsBroadcast(pkt.targetWijkMac) &&
        !umMacEqual(pkt.targetWijkMac, _myMac)) {
      uint32_t nowRoam = millis();
      if (_clientDir.allowRoamingTx(pkt.srcMac, nowRoam) &&
          !_seenCache.checkAndMark(pkt.messageId, pkt.payloadType, pkt.srcMac, nowRoam, pkt.bootCount)) {
        if (_loraTask.submitLocalPacket(pkt, false)) {
          _stats.roamingForwarded++;
          char sShort[9], tShort[9];
          umMacToShortString(pkt.srcMac, sShort);
          umMacToShortString(pkt.targetWijkMac, tShort);
          snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "Roam %s->%s", sShort, tShort);
          UM_DEBUG_PRINTF("[ROAM-UP] Opaque 868 forward %s -> Home Wijk %s (chHash=0x%04X)\n",
                          sShort, tShort, (unsigned)pkt.channelHash);
        }
      }
    }
#endif
    return; // Unknown channel: never decrypt, never touch local MQTT/chat, never amplify ESP-NOW
  }
  if (!UMCrypto::verifyPacketMic(_channels[chSlot], &pkt)) {
    UM_DEBUG_PRINTF("[SEC] Dropped forged/corrupt v2 packet (chHash=0x%04X)\n", (unsigned)pkt.channelHash);
    return;
  }

  uint32_t nowMs = millis();
  if (_seenCache.checkAndMark(pkt.messageId, pkt.payloadType, pkt.srcMac, nowMs, pkt.bootCount)) {
    return;
  }

  _stats.rxPackets++;
  bool isEmergency = umHasFlag(&pkt, UM_FLAG_PRIORITY_EMERGENCY) || (chSlot == 1);
  bool isPublic1   = (chSlot == 0);

  bool isControl = (pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ ||
                    pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_RESP ||
                    pkt.payloadType == UM_PAYLOAD_CLIENT_REG_REQ ||
                    pkt.payloadType == UM_PAYLOAD_CLIENT_REG_ACK ||
                    pkt.payloadType == UM_PAYLOAD_LOCAL_WIJK_SCAN ||
                    pkt.payloadType == UM_PAYLOAD_LOCAL_WIJK_ANNOUNCE ||
                    pkt.payloadType == UM_PAYLOAD_CLUSTER_SYNC ||
                    pkt.payloadType == UM_PAYLOAD_WIJK_PAGE_REQ ||
                    pkt.payloadType == UM_PAYLOAD_WIJK_PAGE_RESP ||
                    pkt.payloadType == UM_PAYLOAD_WIJK_ADMIN ||
                    pkt.payloadType == UM_PAYLOAD_OTA_CMD ||
                    pkt.payloadType == UM_PAYLOAD_OTA_STATUS);

  // Track active local clients automatically on Coordinator / Gateway (never add neighbor Wijk gateways or cluster peers)
  if ((_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY) &&
      !isControl &&
      !umMacEqual(pkt.srcMac, _myMac) &&
      !_wijkDir.find(pkt.srcMac) &&
      !_clusterDir.find(pkt.srcMac) &&
      (umMacIsZero(pkt.originWijkMac) || umMacEqual(pkt.originWijkMac, _myMac))) {
    _clientDir.upsert(pkt.srcMac, nullptr, millis());
  }

  char srcShort[9];
  umMacToShortString(pkt.srcMac, srcShort);
  if (pkt.payloadType == UM_PAYLOAD_CLIENT_REG_REQ || pkt.payloadType == UM_PAYLOAD_CLIENT_REG_ACK) {
    snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "Reg %s", srcShort);
  } else if (pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ || pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_RESP) {
    snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "Disc %s", srcShort);
  } else if (!isEmergency) {
    snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "RX %s", srcShort);
  }

  bool clientMatch = umMacEqual(pkt.destMac, _myMac) || umMacIsBroadcast(pkt.destMac);
  bool wijkMatch   = umMacIsZero(pkt.targetWijkMac) ||
                     umMacIsBroadcast(pkt.targetWijkMac) ||
                     umMacIsZero(_homeWijkMac) ||
                     umMacEqual(pkt.targetWijkMac, _homeWijkMac);

  // Coordinators/Gateways/Repeaters observe local outgoing WTW traffic too; Clients only receive calls for their Wijk + MAC
  bool deliverLocal = isEmergency || isControl ||
                      ((_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY || _role == MESH_WTW_REPEATER) ? true : (wijkMatch && clientMatch));

  bool emergencyAllowed = true;
  if (deliverLocal && (chSlot >= 0 || umHasFlag(&pkt, UM_FLAG_UNENCRYPTED_HAM))) {
    uint8_t plain[UM_MAX_PAYLOAD_SIZE + 1];
    size_t plainLen = 0;
    bool is112 = false;
    bool decryptedOk = false;

    if (umHasFlag(&pkt, UM_FLAG_UNENCRYPTED_HAM)) {
      plainLen = pkt.payloadLen;
      if (plainLen > 0) memcpy(plain, pkt.payload, plainLen);
      is112 = isEmergency;
      decryptedOk = true;
    } else {
      decryptedOk = decryptV2(&pkt, plain, &plainLen, &is112, &chSlot);
    }

    if (decryptedOk) {
      plain[plainLen] = '\0';
      // 112 No-Repeat & Anti-Flood Guard: drop duplicate content (60s), sender bursts (10s), or global flood (6/min)
      // BEFORE delivering to LCD displays / callbacks or relaying!
      if (isEmergency || is112) {
        if (!_emergGuard.checkAndRecord(pkt.srcMac, plain, plainLen, nowMs)) {
          UM_DEBUG_PRINTF("[112] Suppressed repeat/flood 112 from %s\n", srcShort);
          return;
        }
        _stats.emergency112++;
        snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "112 %s", srcShort);
      }

      if (pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ || pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_RESP) {
        handleWijkDiscoveryPacket(&pkt, plain, plainLen, rssi);
      } else if (pkt.payloadType == UM_PAYLOAD_CLIENT_REG_REQ) {
        handleClientRegReq(&pkt, plain, plainLen);
      } else if (pkt.payloadType == UM_PAYLOAD_CLIENT_REG_ACK) {
        handleClientRegAck(&pkt, plain, plainLen, rssi);
      } else if (pkt.payloadType == UM_PAYLOAD_LOCAL_WIJK_SCAN) {
        handleLocalWijkScan(&pkt);
      } else if (pkt.payloadType == UM_PAYLOAD_LOCAL_WIJK_ANNOUNCE) {
        handleLocalWijkAnnounce(&pkt, plain, plainLen, rssi);
      } else if (pkt.payloadType == UM_PAYLOAD_CLUSTER_SYNC) {
        handleClusterSync(&pkt, plain, plainLen, rssi);
      } else if (pkt.payloadType == UM_PAYLOAD_WIJK_PAGE_REQ || pkt.payloadType == UM_PAYLOAD_WIJK_PAGE_RESP) {
        handleWijkPagePacket(&pkt, plain, plainLen);
      } else if (pkt.payloadType == UM_PAYLOAD_WIJK_ADMIN) {
        // Admin commands are for repeaters; a gateway takes none and never shows them in the chat
      } else if (pkt.payloadType == UM_PAYLOAD_OTA_CMD) {
        handleOtaCommandPacket(&pkt, chSlot, plain, plainLen);
      } else if (pkt.payloadType == UM_PAYLOAD_OTA_STATUS) {
        handleOtaStatusPacket(&pkt, chSlot, plain, plainLen);
      } else {
        if (isPublic1) {
          char fromLbl[28];
          snprintf(fromLbl, sizeof(fromLbl), "%s", srcShort);
          recordPublicChannelMessage(fromLbl, plain, plainLen);
        }
        if (_userV2Callback) {
          _userV2Callback(&pkt, plain, plainLen, is112, mac);
        }
      }
    } else if (isEmergency) {
      emergencyAllowed = false;
    }
  }
  if (!emergencyAllowed) return;

  // Forward to WTW LoRa Gateway if active (WTWRouter filters local-only vs remote prefix vs 112 & HAM rules!)
#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
  bool isClusterWtwControl = fromClusterPeer &&
                             (pkt.payloadType == UM_PAYLOAD_WIJK_PAGE_REQ ||
                              pkt.payloadType == UM_PAYLOAD_WIJK_PAGE_RESP ||
                              pkt.payloadType == UM_PAYLOAD_WIJK_ADMIN ||
                              pkt.payloadType == UM_PAYLOAD_OTA_CMD ||
                              pkt.payloadType == UM_PAYLOAD_OTA_STATUS);
  if (_loraActive && _loraWtwEnabled && (_role == MESH_WTW_GATEWAY || _role == MESH_WTW_REPEATER) && (!isControl || isClusterWtwControl)) {
    if (_loraTask.submitLocalPacket(pkt, isEmergency) && fromClusterPeer) {
      _stats.clusterBridged++;
    }
  }
#endif

  // Local ESP-NOW TTL relay (skip control handshakes & terminal unicasts; token-bucket rate-limited).
  // For 112 emergencies: leaf devices (LCD displays/sensors) do NOT repeat 112 by default (_relayEmergency112 == false),
  // and Coordinators/Gateways emit with ttl = 0 so local displays receive once without a broadcast burst!
  bool terminalUnicast = umMacEqual(pkt.destMac, _myMac) && !isEmergency;
  if (pkt.ttl > 0 && !terminalUnicast && !isControl) {
    bool allowRelay = false;
    if (isEmergency) {
      allowRelay = _relayEmergency112;
    } else {
      if (nowMs - _relayWindowStartMs >= 1000UL) {
        _relayWindowStartMs = nowMs;
        _relayCountInWindow = 0;
      }
      if (_relayCountInWindow < UM_RELAY_MAX_PER_SEC) {
        _relayCountInWindow++;
        allowRelay = true;
      }
    }
    if (allowRelay) {
      MeshPacketV2 relay = pkt;
      relay.ttl = isEmergency ? 0 : (uint8_t)(relay.ttl - 1);
      _txQueue.push(relay, nowMs, false, umHasFlag(&relay, UM_FLAG_UNENCRYPTED_HAM));
    }
  }
}

void UniversalMesh::update() {
#if defined(ESP32)
  // Process incoming ESP-NOW frames on the main loop task (thread-safe!)
  drainRxQueue();
#endif

  if (_pendingPage && (int32_t)(millis() - _pendingPageDueMs) >= 0) {
    _pendingPage = false;
    char page[UM_MAX_PAYLOAD_SIZE + 1];
    size_t n = buildOwnPage(page, sizeof(page));
    if (n > UM_MAX_PAYLOAD_SIZE) n = UM_MAX_PAYLOAD_SIZE;
    sendV2Dial(UM_CHANNEL_1_NAME, _pendingPageTo, _broadcastMac, UM_PAYLOAD_WIJK_PAGE_RESP, 0x00,
               reinterpret_cast<const uint8_t*>(page), n, false, 4);
  }

  // Drain local priority TX queue (112 Emergency packets go immediately; normal frames paced by 20ms to prevent back-to-back ESP-NOW RX loss)
  PriorityPacketQueue::Item item;
  unsigned long nowDrain = millis();
  bool hasEmergency = (_txQueue.emergencyCount() > 0);
  if (!_txQueue.empty() && (hasEmergency || (nowDrain - _lastTxDrainMs >= 20UL))) {
    if (_txQueue.pop(&item)) {
      _lastTxDrainMs = nowDrain;
      size_t wireLen = umPacketV2WireSize(&item.packet);
      if (_espNow.sendPacket(reinterpret_cast<const uint8_t*>(&item.packet), wireLen, _broadcastMac)) {
        if (umMacEqual(item.packet.srcMac, _myMac)) {
          _stats.txPackets++;
        } else {
          _stats.forwardedMesh++;
        }
      }
    }
  }

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
  if (_loraActive) {
    _stats.loraTxPackets = _loraTask.txCount();
    _stats.loraRxPackets = _loraTask.rxCount();
    _stats.lastLoRaRssi  = _loraTask.lastRxRssi();
    strncpy(_stats.lastLoRaCallsign, _loraTask.lastRxCallsign(), sizeof(_stats.lastLoRaCallsign) - 1);
    _stats.lastLoRaCallsign[sizeof(_stats.lastLoRaCallsign) - 1] = '\0';

    PriorityPacketQueue::Item rxItem;
    while (_loraTask.pollMeshInjection(&rxItem)) {
      _seenCache.markSeen(rxItem.packet.messageId, rxItem.packet.payloadType, rxItem.packet.srcMac, millis(), rxItem.packet.bootCount);
      _stats.rxPackets++;

      uint8_t plain[UM_MAX_PAYLOAD_SIZE + 1];
      size_t plainLen = 0;
      bool is112 = false;
      int chSlot = -1;
      bool decryptedOk = decryptV2(&rxItem.packet, plain, &plainLen, &is112, &chSlot);
      bool isEmergPkt = is112 || umHasFlag(&rxItem.packet, UM_FLAG_PRIORITY_EMERGENCY);

      if (isEmergPkt) {
        if (!_emergGuard.checkAndRecord(rxItem.packet.srcMac, decryptedOk ? plain : nullptr, decryptedOk ? plainLen : 0, millis())) {
          UM_DEBUG_PRINTLN("[112] Suppressed repeat/flood LoRa 112 before local injection.");
          continue;
        }
        _stats.emergency112++;
      }

      // Inject LoRa-bridged packets into local ESP-NOW mesh (skip REQ beacons; REQ handler shares RESP locally;
      // Wijk status pages & admin frames stay off ESP-NOW unless addressed to a co-located cluster peer;
      // unknown-channel opaque downlink frames only inject if allowRoaming is ON, 868 MHz ISM, and destMac
      // is a locally registered visiting client; 112 emergencies inject with ttl=0).
      bool isPage = rxItem.packet.payloadType == UM_PAYLOAD_WIJK_PAGE_REQ ||
                    rxItem.packet.payloadType == UM_PAYLOAD_WIJK_PAGE_RESP;
      bool isAdmin = rxItem.packet.payloadType == UM_PAYLOAD_WIJK_ADMIN;
      bool forClusterPeer = _clusterMode && !umMacIsZero(rxItem.packet.targetWijkMac) &&
                            !umMacIsBroadcast(rxItem.packet.targetWijkMac) &&
                            (_clusterDir.find(rxItem.packet.targetWijkMac) != nullptr);
      bool isRoamingDownlink = !decryptedOk && _allowRoaming && _loraBand == 2 &&
                               !umHasFlag(&rxItem.packet, UM_FLAG_UNENCRYPTED_HAM) &&
                               !umMacIsZero(rxItem.packet.destMac) &&
                               !umMacIsBroadcast(rxItem.packet.destMac) &&
                               _clientDir.isLocalClient(rxItem.packet.destMac);
      bool allowEspInject = (decryptedOk || forClusterPeer || isRoamingDownlink) &&
                            (rxItem.packet.payloadType != UM_PAYLOAD_WIJK_DISCOVERY_REQ) &&
                            ((!isPage && !isAdmin) || forClusterPeer);
      if (allowEspInject) {
        MeshPacketV2 espPkt = rxItem.packet;
        if (isEmergPkt || isRoamingDownlink) {
          espPkt.ttl = 0; // Single-shot delivery to local displays / roaming client
        }
        size_t wireLen = umPacketV2WireSize(&espPkt);
        if (_espNow.sendPacket(reinterpret_cast<const uint8_t*>(&espPkt), wireLen, _broadcastMac)) {
          _stats.forwardedMesh++;
          if (isRoamingDownlink) {
            _stats.roamingForwarded++;
            char dShort[9];
            umMacToShortString(espPkt.destMac, dShort);
            snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "RoamDL %s", dShort);
          }
        }
      }

      if (decryptedOk) {
        plain[plainLen] = '\0';
        char origShort[9];
        umMacToShortString(rxItem.packet.originWijkMac, origShort);

        // Home Wijk roaming tracker: remember which foreign Wijk our Wijk-Channel sensor is visiting!
        if ((_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY) &&
            chSlot == UM_WIJK_CHANNEL_SLOT &&
            !umMacIsZero(rxItem.packet.originWijkMac) &&
            !umMacEqual(rxItem.packet.originWijkMac, _myMac) &&
            !umMacEqual(rxItem.packet.srcMac, _myMac)) {
          _clientDir.upsert(rxItem.packet.srcMac, nullptr, millis(), rxItem.packet.originWijkMac, true);
        }

        if (rxItem.packet.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ ||
            rxItem.packet.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_RESP) {
          handleWijkDiscoveryPacket(&rxItem.packet, plain, plainLen, _stats.lastLoRaRssi);
          snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "LoRa Disc %s", origShort);
        } else if (isPage) {
          handleWijkPagePacket(&rxItem.packet, plain, plainLen);   // never into the public chat log
          snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "LoRa Page %s", origShort);
        } else if (isAdmin) {
          // For a repeater, not for us: never into the chat log
        } else if (rxItem.packet.payloadType == UM_PAYLOAD_OTA_CMD) {
          handleOtaCommandPacket(&rxItem.packet, chSlot, plain, plainLen);
        } else if (rxItem.packet.payloadType == UM_PAYLOAD_OTA_STATUS) {
          handleOtaStatusPacket(&rxItem.packet, chSlot, plain, plainLen);
        } else {
          snprintf(_stats.lastEvent, sizeof(_stats.lastEvent), "LoRa %s %ddBm",
                   origShort, (int)_stats.lastLoRaRssi);
          if (chSlot == 0) {
            char fromLbl[28];
            snprintf(fromLbl, sizeof(fromLbl), "%s LoRa %ddBm",
                     origShort, (int)_stats.lastLoRaRssi);
            recordPublicChannelMessage(fromLbl, plain, plainLen);
          }
          if (_userV2Callback) {
            _userV2Callback(&rxItem.packet, plain, plainLen, is112, rxItem.packet.srcMac);
          }
        }
      }
    }
  }
#endif

  unsigned long now = millis();
  if (_espNow.isReady()) {
    // Coordinator / WTW Gateway / WTW Repeater: ESP-NOW Cluster Sync (30s) + Periodic Wijk Discovery (5 min)
    if (_role == MESH_COORDINATOR || _role == MESH_WTW_GATEWAY || _role == MESH_WTW_REPEATER) {
      if (_clusterMode) {
        _clusterDir.pruneStale(now);
        unsigned long clusterInitDelay = 1500UL + (unsigned long)(_myMac[5] % 6) * 200UL;
        if (!_initialClusterSyncDone && (now - _beginMs >= clusterInitDelay)) {
          _initialClusterSyncDone = true;
          sendClusterBeacon();
        } else if (_initialClusterSyncDone && (now - _lastClusterSyncMs >= UM_CLUSTER_BEACON_INTERVAL_MS)) {
          sendClusterBeacon();
        }
      }

      unsigned long initDelay = 5000UL + (unsigned long)(_myMac[5] % 8) * 750UL;
      if (!_initialWijkDiscoveryDone && (now - _beginMs >= initDelay)) {
        _initialWijkDiscoveryDone = true;
        triggerWijkDiscovery();
      } else if (_initialWijkDiscoveryDone && (now - _lastWijkDiscoveryMs >= UM_WIJK_DISCOVERY_INTERVAL_MS)) {
        triggerWijkDiscovery();
      }
    }

    // Client (MESH_NODE): Scan local Wijks at 1.2s, register at 2s (5s retry while unregistered, 60s heartbeat)
    if (_role == MESH_NODE) {
      if (!_initialLocalScanDone && (now - _beginMs >= 1200UL)) {
        _initialLocalScanDone = true;
        scanLocalWijks();
      }
      unsigned long regInterval = _registeredWithWijk ? UM_CLIENT_REG_INTERVAL_MS : 5000UL;
      if ((_lastClientRegMs == 0 && (now - _beginMs >= 2000UL)) ||
          (_lastClientRegMs != 0 && (now - _lastClientRegMs >= regInterval))) {
        registerWithLocalWijk();
      }
    }
  }

  // Legacy v1 background discovery if a node hasn't found the Coordinator yet
  if (_role == MESH_NODE && !_coordinatorFound) {
    if (now - _lastDiscoveryPing > 10000) {
      _lastDiscoveryPing = now;
      send(_broadcastMac, MESH_TYPE_PING, 0x00, nullptr, 0, 4);
    }
  }
}

#endif // ARDUINO
