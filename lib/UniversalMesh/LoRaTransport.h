#ifndef UM_LORA_TRANSPORT_H
#define UM_LORA_TRANSPORT_H

#include "ITransport.h"
#include "UMBuildConfig.h"

// ESP32 boards, and nRF52840 boards (SenseCAP Solar P1) for a LoRa-only relay
#if (defined(ESP32) || defined(ARDUINO_ARCH_NRF52)) && defined(UM_PLUGIN_LORA_EX)
  #include <Arduino.h>
  #include <SPI.h>
  #include <RadioLib.h>
  #ifndef IRAM_ATTR
    #define IRAM_ATTR        // ESP32 only: keep the interrupt handler in RAM
  #endif

  // --- DEFAULT BOARD PINOUTS (override via build_flags if using custom wiring) ---
  #if defined(UM_BOARD_SENSECAP_D1L)
    // SenseCAP Indicator D1L: SX1262 with CS/RESET/BUSY/DIO1 on an I2C expander (SenseCapD1L.h)
    #include "SenseCapD1L.h"
    #ifndef UM_LORA_CHIP_SX1262
      #define UM_LORA_CHIP_SX1262
    #endif
    #define UM_LORA_PIN_NSS  umd1l::LORA_NSS
    #define UM_LORA_PIN_DIO1 umd1l::LORA_DIO1
    #define UM_LORA_PIN_RST  umd1l::LORA_RESET
    #define UM_LORA_PIN_BUSY umd1l::LORA_BUSY
    #define UM_LORA_PIN_SCK  umd1l::LORA_SCK
    #define UM_LORA_PIN_MISO umd1l::LORA_MISO
    #define UM_LORA_PIN_MOSI umd1l::LORA_MOSI
    #ifndef UM_SX1262_TCXO_VOLTAGE
      #define UM_SX1262_TCXO_VOLTAGE umd1l::TCXO_VOLTAGE
    #endif
  #elif defined(UM_BOARD_SENSECAP_P1)
    // SenseCAP Solar P1 (XIAO nRF52840 Plus + Wio-SX1262): Arduino pin numbers from variants/sensecap_p1.
    // DIO2 switches the transmit side of the RF switch by itself, UM_LORA_PIN_RXEN the receive side.
    #ifndef UM_LORA_CHIP_SX1262
      #define UM_LORA_CHIP_SX1262
    #endif
    #define UM_LORA_PIN_NSS  4
    #define UM_LORA_PIN_DIO1 1
    #define UM_LORA_PIN_RST  2
    #define UM_LORA_PIN_BUSY 3
    #define UM_LORA_PIN_SCK  8     // the SPI pins are fixed in the variant; listed for reference
    #define UM_LORA_PIN_MISO 9
    #define UM_LORA_PIN_MOSI 10
    #define UM_LORA_PIN_RXEN 5
    #ifndef UM_SX1262_TCXO_VOLTAGE
      #define UM_SX1262_TCXO_VOLTAGE 1.8f
    #endif
  #elif defined(ARDUINO_heltec_wifi_lora_32_V3) || defined(ARDUINO_HELTEC_WIFI_LORA_32_V3)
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

  // --- DEFAULT RF PROFILES ---
  // 433 MHz HAM_MODE: 433.775 MHz / 125 kHz / SF9 / CR 4/5 / sync 0x12 (unencrypted + callsign)
  // 868 MHz ISM (EU h1.6 10% sub-band, 869.4-869.65 MHz, up to 500 mW ERP):
  //   869.556 MHz / 62.5 kHz / SF7 / CR 4/5 / sync 0x68 — sits cleanly between ReticulumNet (869.463)
  //   and MeshCore NL (869.618), with its own sync word (apart from MeshCore 0x12, LoRaWAN 0x34, Meshtastic 0x2B).
  // All 868 MHz boards (Heltec V3/V4, LilyGO LoRa32, T-ETH Elite LR1121) share these defaults out of the box.
  #ifndef UM_LORA_FREQ_MHZ
    #if defined(UM_LORA_BAND_433)
      #define UM_LORA_FREQ_MHZ 433.775f
    #else
      #define UM_LORA_FREQ_MHZ 869.556f
    #endif
  #endif

  #ifndef UM_LORA_BW_KHZ
    #if defined(UM_LORA_BAND_433)
      #define UM_LORA_BW_KHZ 125.0f
    #else
      #define UM_LORA_BW_KHZ 62.5f
    #endif
  #endif

  #ifndef UM_LORA_SF
    #if defined(UM_LORA_BAND_433)
      #define UM_LORA_SF 9
    #else
      #define UM_LORA_SF 7
    #endif
  #endif

  #ifndef UM_LORA_CR
    #define UM_LORA_CR 5
  #endif

  #ifndef UM_LORA_TX_POWER_DBM
    #define UM_LORA_TX_POWER_DBM 14
  #endif

  // LoRa sync word. 0x12 on 433 MHz HAM; 0x68 on 868 MHz ISM (keeps UniversalMesh apart from
  // MeshCore 0x12, LoRaWAN 0x34, and Meshtastic 0x2B). Every node of one network must match.
  #ifndef UM_LORA_SYNC_WORD
    #if defined(UM_LORA_BAND_433)
      #define UM_LORA_SYNC_WORD 0x12
    #else
      #define UM_LORA_SYNC_WORD 0x68
    #endif
  #endif

  // SX1262 only: TCXO voltage, passed to begin(). 1.6 V for the Heltec V3/V4.
  #ifndef UM_SX1262_TCXO_VOLTAGE
    #define UM_SX1262_TCXO_VOLTAGE 1.6f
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

#endif // (ESP32 || NRF52) && UM_PLUGIN_LORA_EX
#endif // UM_LORA_TRANSPORT_H
