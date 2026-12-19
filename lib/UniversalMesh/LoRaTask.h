#ifndef UM_LORA_TASK_H
#define UM_LORA_TASK_H

#include "UMBuildConfig.h"

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
  #include <Arduino.h>
  #include <freertos/FreeRTOS.h>
  #include <freertos/task.h>
  #include <freertos/semphr.h>
  #include "LoRaTransport.h"
  #include "WTWRouter.h"

// Stack of the LoRa task in bytes. 4096 was too small: the task holds a received packet, a copy of the
// config and the 255-byte TX frame, and the [LORA-RX] debug printf on top of that overflowed it (Heltec V4
// gateway: "Stack canary watchpoint triggered (UM_LoRaEx)" on every received packet). The SenseCAP D1L
// needed it anyway (every RadioLib pin access is an I2C transaction inside the task).
#ifndef UM_LORA_TASK_STACK
  #define UM_LORA_TASK_STACK 8192
#endif

/**
 * @brief Decouples blocking LoRa SPI/TX airtime onto a dedicated FreeRTOS task,
 *        communicating with the ESP-NOW core via thread-safe WTWRouter queues.
 */
class LoRaTaskRunner {
  public:
    LoRaTaskRunner();
    ~LoRaTaskRunner();

    bool begin(LoRaTransport* lora, WTWRouter* router, uint8_t coreId = 1, uint32_t stackBytes = UM_LORA_TASK_STACK);
    void stop();

    /**
     * @brief Thread-safe enqueue from ESP-NOW task/loop -> WTWRouter LoRa TX queue.
     */
    bool submitLocalPacket(const MeshPacketV2& pkt, bool forceEscalation = false);

    /**
     * @brief Thread-safe dequeue of a LoRa-received packet ready for ESP-NOW injection.
     */
    bool pollMeshInjection(PriorityPacketQueue::Item* outItem);

    bool isRunning() const { return _running; }
    uint32_t txCount() const { return _txCount; }
    uint32_t rxCount() const { return _rxCount; }
    int16_t lastRxRssi() const { return _lastRxRssi; }
    const char* lastRxCallsign() const { return _lastRxCallsign; }

  private:
    LoRaTransport*    _lora;
    WTWRouter*        _router;
    TaskHandle_t      _taskHandle;
    SemaphoreHandle_t _mutex;
    volatile bool     _running;
    volatile uint32_t _txCount;
    volatile uint32_t _rxCount;
    volatile int16_t  _lastRxRssi;
    char              _lastRxCallsign[UM_HAM_CALLSIGN_MAX + 1];

    static void taskEntry(void* arg);
    void taskLoop();
    static void loraRxBridge(const uint8_t* data, size_t len, const uint8_t* sender, int16_t rssi, void* ctx);
    void handleLoRaRx(const uint8_t* data, size_t len, int16_t rssi);
};

#endif // ESP32 && UM_PLUGIN_LORA_EX
#endif // UM_LORA_TASK_H
