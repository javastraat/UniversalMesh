#include "EspNowTransport.h"
#include <string.h>

EspNowTransport* EspNowTransport::_instance = nullptr;

EspNowTransport::EspNowTransport()
  : _channel(UM_DEFAULT_WIFI_CHANNEL),
    _initialized(false),
    _recvCb(nullptr),
    _recvCtx(nullptr),
    _txDone(false),
    _txSuccess(false) {
  memset(_myMac, 0, sizeof(_myMac));
  memset(_broadcastMac, 0xFF, sizeof(_broadcastMac));
  _instance = this;
}

bool EspNowTransport::begin() {
  return begin(_channel);
}

bool EspNowTransport::begin(uint8_t channel) {
  _channel = channel;

#if defined(ESP8266)
  wifi_set_channel(_channel);
  WiFi.macAddress(_myMac);

  if (esp_now_init() != 0) return false;
  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
  esp_now_register_recv_cb(espNowRecvCb);
  esp_now_register_send_cb(espNowSendCb);
  if (!esp_now_is_peer_exist(_broadcastMac)) {
    esp_now_add_peer(_broadcastMac, ESP_NOW_ROLE_COMBO, _channel, NULL, 0);
  }
  _initialized = true;
  return true;

#elif defined(ESP32)
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(_channel, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
  esp_wifi_get_mac(WIFI_IF_STA, _myMac);

  if (!_initialized) {
    if (esp_now_init() != ESP_OK) return false;
    esp_now_register_recv_cb(espNowRecvCb);
    esp_now_register_send_cb(reinterpret_cast<esp_now_send_cb_t>(espNowSendCb));
  }

  ensurePeer(_broadcastMac);
  _initialized = true;
  return true;

#else
  (void)channel;
  return false;
#endif
}

bool EspNowTransport::setChannel(uint8_t channel) {
  _channel = channel;
#if defined(ESP8266)
  wifi_set_channel(_channel);
  if (esp_now_is_peer_exist(_broadcastMac)) {
    esp_now_del_peer(_broadcastMac);
  }
  esp_now_add_peer(_broadcastMac, ESP_NOW_ROLE_COMBO, _channel, NULL, 0);
  return true;
#elif defined(ESP32)
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(_channel, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);

  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, _broadcastMac, 6);
  peerInfo.channel = _channel;
  peerInfo.encrypt = false;
  if (esp_now_is_peer_exist(_broadcastMac)) {
    esp_now_mod_peer(&peerInfo);
  } else {
    esp_now_add_peer(&peerInfo);
  }
  return true;
#else
  return false;
#endif
}

bool EspNowTransport::ensurePeer(const uint8_t* mac) {
  if (!mac) return false;
#if defined(ESP8266)
  if (!esp_now_is_peer_exist((uint8_t*)mac)) {
    return esp_now_add_peer((uint8_t*)mac, ESP_NOW_ROLE_COMBO, _channel, NULL, 0) == 0;
  }
  return true;
#elif defined(ESP32)
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = _channel;
  peer.encrypt = false;
  if (esp_now_is_peer_exist(mac)) {
    return esp_now_mod_peer(&peer) == ESP_OK;
  }
  return esp_now_add_peer(&peer) == ESP_OK;
#else
  return false;
#endif
}

bool EspNowTransport::sendPacket(const uint8_t* data, size_t len, const uint8_t* destAddr) {
  if (!_initialized || !data || len == 0 || len > getMaxPayloadSize()) return false;
#if defined(ESP8266) || defined(ESP32)
  const uint8_t* target = destAddr ? destAddr : _broadcastMac;
  if (destAddr && memcmp(destAddr, _broadcastMac, 6) != 0) {
    ensurePeer(destAddr);
  }
  _txDone = false;
  _txSuccess = false;
  return esp_now_send((uint8_t*)target, (uint8_t*)data, (int)len) == 0;
#else
  (void)destAddr;
  return false;
#endif
}

bool EspNowTransport::sendPacketWithRetry(const uint8_t* data, size_t len, const uint8_t* destAddr,
                                          uint8_t maxRetries, uint32_t ackTimeoutMs) {
  if (!_initialized || !data || len == 0) return false;
  if (maxRetries == 0) maxRetries = 1;

  bool isBroadcast = (!destAddr || memcmp(destAddr, _broadcastMac, 6) == 0);
  if (isBroadcast) {
    // Broadcast has no MAC-level ACK in 802.11; send once via sendPacket.
    return sendPacket(data, len, _broadcastMac);
  }

#if defined(ESP8266) || defined(ESP32)
  for (uint8_t attempt = 0; attempt < maxRetries; attempt++) {
    if (!sendPacket(data, len, destAddr)) {
      delay(5);
      continue;
    }
    uint32_t start = millis();
    while (!_txDone && (millis() - start < ackTimeoutMs)) {
      delay(1);
    }
    if (_txDone && _txSuccess) {
      return true;
    }
    UM_DEBUG_PRINTF("[ESPNOW] Retry %u/%u failed (no MAC ACK)\n",
                    (unsigned)(attempt + 1), (unsigned)maxRetries);
    delay(10);
  }
  return false;
#else
  (void)ackTimeoutMs;
  return false;
#endif
}

void EspNowTransport::onReceive(ReceiveCallback cb, void* ctx) {
  _recvCb = cb;
  _recvCtx = ctx;
}

void EspNowTransport::getLocalMac(uint8_t outMac[6]) const {
  if (outMac) memcpy(outMac, _myMac, 6);
}

void EspNowTransport::handleRecv(const uint8_t* mac, const uint8_t* data, size_t len) {
  if (_recvCb) {
    _recvCb(data, len, mac, 0, _recvCtx);
  }
}

void EspNowTransport::handleSendStatus(bool success) {
  _txSuccess = success;
  _txDone = true;
}

#if defined(ESP8266)
void EspNowTransport::espNowRecvCb(uint8_t* mac, uint8_t* data, uint8_t len) {
  if (_instance) _instance->handleRecv(mac, data, len);
}
void EspNowTransport::espNowSendCb(uint8_t* mac, uint8_t status) {
  (void)mac;
  if (_instance) _instance->handleSendStatus(status == 0);
}
#elif defined(ESP32)
  #if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
void EspNowTransport::espNowRecvCb(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (_instance && info && len > 0) {
    _instance->handleRecv(info->src_addr, data, (size_t)len);
  }
}
  #else
void EspNowTransport::espNowRecvCb(const uint8_t* mac, const uint8_t* data, int len) {
  if (_instance && mac && len > 0) {
    _instance->handleRecv(mac, data, (size_t)len);
  }
}
  #endif

  #if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
void EspNowTransport::espNowSendCb(const wifi_tx_info_t* info, esp_now_send_status_t status) {
  (void)info;
  if (_instance) _instance->handleSendStatus(status == ESP_NOW_SEND_SUCCESS);
}
  #else
void EspNowTransport::espNowSendCb(const uint8_t* mac, esp_now_send_status_t status) {
  (void)mac;
  if (_instance) _instance->handleSendStatus(status == ESP_NOW_SEND_SUCCESS);
}
  #endif
#endif
