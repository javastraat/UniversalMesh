#include "LoRaTask.h"

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)

LoRaTaskRunner::LoRaTaskRunner()
  : _lora(nullptr),
    _router(nullptr),
    _taskHandle(nullptr),
    _mutex(nullptr),
    _running(false),
    _txCount(0),
    _rxCount(0),
    _lastRxRssi(0) {
  _lastRxCallsign[0] = '\0';
}

LoRaTaskRunner::~LoRaTaskRunner() {
  stop();
  if (_mutex) {
    vSemaphoreDelete(_mutex);
    _mutex = nullptr;
  }
}

bool LoRaTaskRunner::begin(LoRaTransport* lora, WTWRouter* router, uint8_t coreId, uint32_t stackBytes) {
  if (!lora || !router) return false;
  _lora = lora;
  _router = router;

  if (!_mutex) {
    _mutex = xSemaphoreCreateMutex();
    if (!_mutex) return false;
  }

  _lora->onReceive(loraRxBridge, this);
  if (!_lora->begin()) {
    return false;
  }

  _running = true;
  BaseType_t ok = xTaskCreatePinnedToCore(
    taskEntry,
    "UM_LoRaEx",
    stackBytes,
    this,
    2,
    &_taskHandle,
    coreId
  );

  if (ok != pdPASS) {
    // Fallback to any core (important for single-core chips like ESP32-C3)
    ok = xTaskCreate(taskEntry, "UM_LoRaEx", stackBytes, this, 2, &_taskHandle);
  }

  if (ok != pdPASS) {
    _running = false;
    return false;
  }
  return true;
}

void LoRaTaskRunner::stop() {
  _running = false;
  if (_taskHandle) {
    vTaskDelay(pdMS_TO_TICKS(20));
    vTaskDelete(_taskHandle);
    _taskHandle = nullptr;
  }
}

bool LoRaTaskRunner::submitLocalPacket(const MeshPacketV2& pkt, bool forceEscalation) {
  if (!_router || !_mutex) return false;
  bool queued = false;
  if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(25)) == pdTRUE) {
    queued = _router->routeLocalToLoRa(pkt, millis(), forceEscalation);
    xSemaphoreGive(_mutex);
  }
  return queued;
}

bool LoRaTaskRunner::pollMeshInjection(PriorityPacketQueue::Item* outItem) {
  if (!_router || !_mutex || !outItem) return false;
  bool popped = false;
  if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
    popped = _router->meshInjectQueue().pop(outItem);
    xSemaphoreGive(_mutex);
  }
  return popped;
}

void LoRaTaskRunner::taskEntry(void* arg) {
  LoRaTaskRunner* self = static_cast<LoRaTaskRunner*>(arg);
  if (self) self->taskLoop();
  vTaskDelete(nullptr);
}

void LoRaTaskRunner::loraRxBridge(const uint8_t* data, size_t len, const uint8_t* sender, int16_t rssi, void* ctx) {
  (void)sender;
  LoRaTaskRunner* self = static_cast<LoRaTaskRunner*>(ctx);
  if (self) self->handleLoRaRx(data, len, rssi);
}

void LoRaTaskRunner::handleLoRaRx(const uint8_t* data, size_t len, int16_t rssi) {
  if (!_router || !_mutex || !data) return;

  MeshPacketV2 rxPkt;
  bool rxFromHam = false;
  char rxCallsign[UM_HAM_CALLSIGN_MAX] = {0};

  if (_router->config().loraBand == 1) {
    if (umDecodeHamFrame(data, len, rxCallsign, sizeof(rxCallsign), &rxPkt)) {
      rxFromHam = true;
    } else if (umIsValidPacketV2(data, len)) {
      memcpy(&rxPkt, data, len > sizeof(MeshPacketV2) ? sizeof(MeshPacketV2) : len);
      rxFromHam = umHasFlag(&rxPkt, UM_FLAG_UNENCRYPTED_HAM);
    } else {
      return;
    }
  } else {
    if (!umIsValidPacketV2(data, len)) return;
    memset(&rxPkt, 0, sizeof(rxPkt));
    memcpy(&rxPkt, data, len > sizeof(MeshPacketV2) ? sizeof(MeshPacketV2) : len);
  }

  _rxCount++;
  _lastRxRssi = rssi;
  strncpy(_lastRxCallsign, rxCallsign, UM_HAM_CALLSIGN_MAX);
  _lastRxCallsign[UM_HAM_CALLSIGN_MAX] = '\0';

  char origStr[18], tgtStr[18];
  umMacToString(rxPkt.originWijkMac, origStr);
  umMacToString(rxPkt.targetWijkMac, tgtStr);
  UM_DEBUG_PRINTF("[LORA-RX] id=%lu from=%s to=%s hops=%u/%u rssi=%d callsign=%s\n",
                  (unsigned long)rxPkt.messageId,
                  origStr,
                  tgtStr,
                  (unsigned)umGetHopCount(rxPkt.hops),
                  (unsigned)umGetMaxHops(rxPkt.hops),
                  (int)rssi,
                  rxCallsign[0] ? rxCallsign : "-");

  if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(25)) == pdTRUE) {
    _router->routeLoRaToLocal(rxPkt, millis(), rxFromHam);
    xSemaphoreGive(_mutex);
  }
}

void LoRaTaskRunner::taskLoop() {
  uint8_t txFrame[255];

  while (_running) {
    _lora->update();

    PriorityPacketQueue::Item txItem;
    bool hasTx = false;
    uint8_t loraBand = 0;
    char callsign[16] = {0};

    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      hasTx = _router->loraTxQueue().pop(&txItem);
      if (hasTx) {
        const UMNodeConfig& cfg = _router->config();
        loraBand = cfg.loraBand;
        strncpy(callsign, cfg.callsign, sizeof(callsign) - 1);
        callsign[sizeof(callsign) - 1] = '\0';
      }
      xSemaphoreGive(_mutex);
    }

    if (hasTx) {
      size_t txLen = 0;
      if (loraBand == 1) {
        // 433 MHz HAM_MODE: wrap with Callsign header
        txLen = umEncodeHamFrame(callsign, &txItem.packet, txFrame, sizeof(txFrame));
      } else {
        txLen = umPacketV2WireSize(&txItem.packet);
        if (txLen <= sizeof(txFrame)) {
          memcpy(txFrame, &txItem.packet, txLen);
        } else {
          txLen = 0;
        }
      }

      if (txLen > 0 && _lora->sendPacket(txFrame, txLen)) {
        _txCount++;
        uint32_t airtime = _lora->getLastTxAirtimeMs();
        if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
          _router->dutyCycle().recordTransmission(millis(), airtime);
          xSemaphoreGive(_mutex);
        }
        UM_DEBUG_PRINTF("[LORA-TX] Sent id=%lu len=%u airtime=%lums\n",
                        (unsigned long)txItem.packet.messageId,
                        (unsigned)txLen,
                        (unsigned long)airtime);
      }
    }

    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

#endif // ESP32 && UM_PLUGIN_LORA_EX
