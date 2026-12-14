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
      #if !defined(UM_LORA_CHIP_SX1262) && !defined(UM_LORA_CHIP_SX1276) && !defined(UM_LORA_CHIP_LR1121)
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

  // LoRa sync word. 0x12 is RadioLib's "private" default, so existing networks keep working.
  // A network that shares its channel or a neighbouring one with others (0x12 is also used by
  // MeshCore, 0x34 by LoRaWAN, 0x2B by Meshtastic) can pick its own. Every node of one network
  // must use the same value.
  #ifndef UM_LORA_SYNC_WORD
    #define UM_LORA_SYNC_WORD 0x12
  #endif

  // LR1121 only: TCXO voltage, passed to begin() (the calibration in begin() fails with -707 when it
  // is wrong). 3.0 V for the LilyGO T-LR1121 module.
  #ifndef UM_LORA_TCXO_VOLTAGE
    #define UM_LORA_TCXO_VOLTAGE 3.0f
  #endif

  // LR1121 only: antenna switch levels (DIO5, DIO6) while receiving. Default HIGH/LOW, the table in
  // LilyGO's LR1121 examples (T-ETH Elite shield, T3-S3, T-Beam Supreme), which transmit with
  // LOW/HIGH. Override for a board whose switch is wired differently.
  #ifndef UM_LR1121_RX_DIO5
    #define UM_LR1121_RX_DIO5 HIGH
  #endif
  #ifndef UM_LR1121_RX_DIO6
    #define UM_LR1121_RX_DIO6 LOW
  #endif

/**
 * @brief RadioLib-backed LoRa transport implementing ITransport for
 *        SX1262 / LR1121 (868 MHz ISM) and SX1278 (433 MHz HAM_MODE).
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
#elif defined(UM_LORA_CHIP_LR1121)
    LR1121*         _radio;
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
