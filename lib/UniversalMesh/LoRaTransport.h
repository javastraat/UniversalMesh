#ifndef UM_LORA_TRANSPORT_H
#define UM_LORA_TRANSPORT_H

#include "ITransport.h"
#include "UMBuildConfig.h"

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
  #include <Arduino.h>
  #include <SPI.h>
  #include <RadioLib.h>

  // --- DEFAULT BOARD PINOUTS (override via build_flags if using custom wiring) ---
  #if defined(ARDUINO_heltec_wifi_lora_32_V3) || defined(ARDUINO_HELTEC_WIFI_LORA_32_V3)
    #ifndef UM_LORA_CHIP_SX1262
      #define UM_LORA_CHIP_SX1262
    #endif
    #ifndef UM_LORA_PIN_NSS
      #define UM_LORA_PIN_NSS  8
    #endif
    #ifndef UM_LORA_PIN_DIO1
      #define UM_LORA_PIN_DIO1 14
    #endif
    #ifndef UM_LORA_PIN_RST
      #define UM_LORA_PIN_RST  12
    #endif
    #ifndef UM_LORA_PIN_BUSY
      #define UM_LORA_PIN_BUSY 13
    #endif
    #ifndef UM_LORA_PIN_SCK
      #define UM_LORA_PIN_SCK  9
    #endif
    #ifndef UM_LORA_PIN_MISO
      #define UM_LORA_PIN_MISO 11
    #endif
    #ifndef UM_LORA_PIN_MOSI
      #define UM_LORA_PIN_MOSI 10
    #endif
  #else
    // Default Heltec WiFi LoRa 32 V2 (SX1278 / SX1276)
    #ifndef UM_LORA_CHIP_SX1278
      #if !defined(UM_LORA_CHIP_SX1262) && !defined(UM_LORA_CHIP_SX1276)
        #define UM_LORA_CHIP_SX1278
      #endif
    #endif
    #ifndef UM_LORA_PIN_NSS
      #define UM_LORA_PIN_NSS  18
    #endif
    #ifndef UM_LORA_PIN_DIO0
      #define UM_LORA_PIN_DIO0 26
    #endif
    #ifndef UM_LORA_PIN_RST
      #define UM_LORA_PIN_RST  14
    #endif
    #ifndef UM_LORA_PIN_DIO1
      #define UM_LORA_PIN_DIO1 35
    #endif
    #ifndef UM_LORA_PIN_BUSY
      #define UM_LORA_PIN_BUSY RADIOLIB_NC
    #endif
    #ifndef UM_LORA_PIN_SCK
      #define UM_LORA_PIN_SCK  5
    #endif
    #ifndef UM_LORA_PIN_MISO
      #define UM_LORA_PIN_MISO 19
    #endif
    #ifndef UM_LORA_PIN_MOSI
      #define UM_LORA_PIN_MOSI 27
    #endif
  #endif

  #ifndef UM_LORA_FREQ_MHZ
    #if defined(UM_LORA_BAND_433)
      #define UM_LORA_FREQ_MHZ 433.775f
    #else
      #define UM_LORA_FREQ_MHZ 868.1f
    #endif
  #endif

  #ifndef UM_LORA_BW_KHZ
    #define UM_LORA_BW_KHZ 125.0f
  #endif

  #ifndef UM_LORA_SF
    #define UM_LORA_SF 9
  #endif

  #ifndef UM_LORA_CR
    #define UM_LORA_CR 5
  #endif

  #ifndef UM_LORA_TX_POWER_DBM
    #define UM_LORA_TX_POWER_DBM 14
  #endif

/**
 * @brief RadioLib-backed LoRa transport implementing ITransport for
 *        SX1262 (868 MHz ISM) and SX1278 (433 MHz HAM_MODE).
 */
class LoRaTransport : public ITransport {
  public:
    LoRaTransport();
    ~LoRaTransport() override;

    bool begin() override;
    void update() override;

    bool sendPacket(const uint8_t* data, size_t len, const uint8_t* destAddr = nullptr) override;
    void onReceive(ReceiveCallback cb, void* ctx = nullptr) override;

    size_t getMaxPayloadSize() const override { return 255; }
    const char* name() const override;
    bool isReady() const override { return _initialized; }

    int16_t getLastRssi() const { return _lastRssi; }
    float getLastSnr() const { return _lastSnr; }
    uint32_t getLastTxAirtimeMs() const { return _lastTxAirtimeMs; }

  private:
    SPIClass*       _spi;
    Module*         _module;
#if defined(UM_LORA_CHIP_SX1262)
    SX1262*         _radio;
#elif defined(UM_LORA_CHIP_SX1276)
    SX1276*         _radio;
#else
    SX1278*         _radio;
#endif
    bool            _initialized;
    ReceiveCallback _recvCb;
    void*           _recvCtx;
    int16_t         _lastRssi;
    float           _lastSnr;
    uint32_t        _lastTxAirtimeMs;

    static volatile bool _rxFlag;
    static void IRAM_ATTR onDioIsr();
    bool startListening();
};

#endif // ESP32 && UM_PLUGIN_LORA_EX
#endif // UM_LORA_TRANSPORT_H
