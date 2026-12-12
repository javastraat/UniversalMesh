#ifndef UM_ESPNOW_TRANSPORT_H
#define UM_ESPNOW_TRANSPORT_H

#include "ITransport.h"
#include "UMBuildConfig.h"

#if defined(ESP32) || defined(ESP8266)
  #include <Arduino.h>
  #if defined(ESP8266)
    #include <ESP8266WiFi.h>
    #include <espnow.h>
  #elif defined(ESP32)
    #include <WiFi.h>
    #include <esp_now.h>
    #include <esp_wifi.h>
    #include <esp_idf_version.h>
  #endif
#endif

/**
 * @brief ESP-NOW implementation of ITransport supporting ESP32 & ESP8266,
 *        unicast/broadcast TX, MAC-level send ACK tracking, and 3x retry fallback.
 */
class EspNowTransport : public ITransport {
  public:
    EspNowTransport();

    bool begin() override;
    bool begin(uint8_t channel);
    bool setChannel(uint8_t channel);

    bool sendPacket(const uint8_t* data, size_t len, const uint8_t* destAddr = nullptr) override;

    /**
     * @brief Attempts reliable ESP-NOW delivery up to maxRetries times.
     *        For unicast destAddr, waits on ESP-NOW MAC send callback ACK.
     *        Returns false if all retries fail (triggering LoRa/wtwgateway fallback).
     */
    bool sendPacketWithRetry(const uint8_t* data, size_t len, const uint8_t* destAddr,
                             uint8_t maxRetries = UM_ESPNOW_MAX_RETRIES,
                             uint32_t ackTimeoutMs = 40);

    void onReceive(ReceiveCallback cb, void* ctx = nullptr) override;
    size_t getMaxPayloadSize() const override { return 250; }
    const char* name() const override { return "ESP-NOW"; }
    bool isReady() const override { return _initialized; }

    void getLocalMac(uint8_t outMac[6]) const;
    uint8_t getChannel() const { return _channel; }
    bool ensurePeer(const uint8_t* mac);

  private:
    uint8_t _channel;
    uint8_t _myMac[6];
    uint8_t _broadcastMac[6];
    bool    _initialized;

    ReceiveCallback _recvCb;
    void*           _recvCtx;

    volatile bool _txDone;
    volatile bool _txSuccess;

    static EspNowTransport* _instance;

#if defined(ESP8266)
    static void espNowRecvCb(uint8_t* mac, uint8_t* data, uint8_t len);
    static void espNowSendCb(uint8_t* mac, uint8_t status);
#elif defined(ESP32)
  #if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    static void espNowRecvCb(const esp_now_recv_info_t* info, const uint8_t* data, int len);
  #else
    static void espNowRecvCb(const uint8_t* mac, const uint8_t* data, int len);
  #endif
  #if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
    static void espNowSendCb(const wifi_tx_info_t* info, esp_now_send_status_t status);
  #else
    static void espNowSendCb(const uint8_t* mac, esp_now_send_status_t status);
  #endif
#endif

    void handleRecv(const uint8_t* mac, const uint8_t* data, size_t len);
    void handleSendStatus(bool success);
};

#endif // UM_ESPNOW_TRANSPORT_H
