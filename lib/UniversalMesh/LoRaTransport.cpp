#include "LoRaTransport.h"

#if (defined(ESP32) || defined(ARDUINO_ARCH_NRF52)) && defined(UM_PLUGIN_LORA_EX)

#include "WTWRouter.h"
#if defined(UM_BOARD_SENSECAP_D1L)
  #include "SenseCapD1L.h"
#endif

volatile bool LoRaTransport::_rxFlag = false;

#if defined(UM_LORA_CHIP_LR1121)
// LR1121 antenna switch on its own DIO5 / DIO6 (RadioLib pin ids, not ESP32 GPIOs). TX as in LilyGO's
// LR1121 examples; the RX levels differ per board (UM_LR1121_RX_DIO5 / _DIO6, LoRaTransport.h).
static const uint32_t kLr1121RfSwitchPins[] = {
  RADIOLIB_LR11X0_DIO5, RADIOLIB_LR11X0_DIO6, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC
};
static const Module::RfSwitchMode_t kLr1121RfSwitchTable[] = {
  { LR11x0::MODE_STBY,  { LOW,  LOW  } },
  { LR11x0::MODE_RX,    { UM_LR1121_RX_DIO5, UM_LR1121_RX_DIO6 } },
  { LR11x0::MODE_TX,    { LOW,  HIGH } },
  { LR11x0::MODE_TX_HP, { LOW,  HIGH } },
  { LR11x0::MODE_TX_HF, { LOW,  LOW  } },
  { LR11x0::MODE_GNSS,  { LOW,  LOW  } },
  { LR11x0::MODE_WIFI,  { LOW,  LOW  } },
  END_OF_MODE_TABLE,
};
#endif

void IRAM_ATTR LoRaTransport::onDioIsr() {
  _rxFlag = true;
}

LoRaTransport::LoRaTransport()
  : _spi(nullptr),
    _module(nullptr),
    _radio(nullptr),
    _initialized(false),
    _recvCb(nullptr),
    _recvCtx(nullptr),
    _lastRssi(0),
    _lastSnr(0.0f),
    _lastTxAirtimeMs(0) {}

LoRaTransport::~LoRaTransport() {
  delete _radio;
  delete _module;
}

const char* LoRaTransport::name() const {
#if defined(UM_LORA_BAND_433)
  return "LoRa-433-HAM";
#else
  return "LoRa-868-ISM";
#endif
}

bool LoRaTransport::begin() {
  _spi = &SPI;
#if defined(UM_BOARD_SENSECAP_D1L)
  // CS is an expander bit, driven by RadioLib through the board's HAL
  _spi->begin(UM_LORA_PIN_SCK, UM_LORA_PIN_MISO, UM_LORA_PIN_MOSI, -1);
  umd1l::begin();
#elif defined(ARDUINO_ARCH_NRF52)
  // nRF52: the SPI pins come from the board variant
  _spi->begin();
#elif defined(UM_LORA_CHIP_LR1121)
  // No CS pin here: RadioLib drives CS itself; hardware CS makes the LR1121 answer -707
  _spi->begin(UM_LORA_PIN_SCK, UM_LORA_PIN_MISO, UM_LORA_PIN_MOSI, -1);
#else
  _spi->begin(UM_LORA_PIN_SCK, UM_LORA_PIN_MISO, UM_LORA_PIN_MOSI, UM_LORA_PIN_NSS);
#endif

#if defined(UM_LORA_CHIP_SX1262)
#if defined(UM_BOARD_SENSECAP_D1L)
  _module = new Module(umd1l::radioHal(*_spi), UM_LORA_PIN_NSS, UM_LORA_PIN_DIO1, UM_LORA_PIN_RST, UM_LORA_PIN_BUSY);
#else
  _module = new Module(UM_LORA_PIN_NSS, UM_LORA_PIN_DIO1, UM_LORA_PIN_RST, UM_LORA_PIN_BUSY, *_spi);
#endif
  _radio  = new SX1262(_module);
#if defined(UM_LORA_PIN_PA_TX_EN)
  int paTxPin = UM_LORA_PIN_PA_TX_EN;
#endif
#if defined(UM_LORA_PIN_PA_POWER) && defined(UM_LORA_PIN_PA_EN)
  // External LoRa front end (Heltec V4: GC1109 or KCT8103L): power and enable it before the radio starts
  pinMode(UM_LORA_PIN_PA_POWER, OUTPUT);
  digitalWrite(UM_LORA_PIN_PA_POWER, HIGH);
  delay(1);
#if defined(UM_LORA_PIN_PA_TX_EN) && defined(UM_LORA_PIN_PA_TX_EN_ALT)
  // Two front ends share this footprint. With the front end powered, the enable pin reads HIGH on a
  // KCT8103L and LOW on a GC1109; the KCT8103L takes its TX switch on UM_LORA_PIN_PA_TX_EN_ALT.
  pinMode(UM_LORA_PIN_PA_EN, INPUT);
  delay(1);
  bool altFrontEnd = digitalRead(UM_LORA_PIN_PA_EN) == HIGH;
  if (altFrontEnd) paTxPin = UM_LORA_PIN_PA_TX_EN_ALT;
  UM_DEBUG_PRINTF("[LORA] Front end: %s (TX switch GPIO %d)\n", altFrontEnd ? "KCT8103L" : "GC1109", paTxPin);
#endif
  pinMode(UM_LORA_PIN_PA_EN, OUTPUT);
  digitalWrite(UM_LORA_PIN_PA_EN, HIGH);
  delay(1);
#endif
#if defined(UM_LORA_PIN_RXEN) && !defined(UM_LORA_PIN_PA_TX_EN)
  // RF switch receive side: HIGH = receive (the normal state), LOW while transmitting (sendPacket); DIO2 drives the
  // transmit side by itself
  pinMode(UM_LORA_PIN_RXEN, OUTPUT);
  digitalWrite(UM_LORA_PIN_RXEN, HIGH);
#endif
  int state = _radio->begin(UM_LORA_FREQ_MHZ, UM_LORA_BW_KHZ, UM_LORA_SF, UM_LORA_CR,
                            UM_LORA_SYNC_WORD, UM_LORA_TX_POWER_DBM, 8, UM_SX1262_TCXO_VOLTAGE, false);
#if defined(UM_BOARD_SENSECAP_D1L)
  if (state == RADIOLIB_ERR_SPI_CMD_INVALID || state == RADIOLIB_ERR_SPI_CMD_FAILED) {
    // The D1L's TCXO voltage is not confirmed: if the chip refuses it, start without the TCXO setting
    UM_DEBUG_PRINTF("[LORA] SX1262 refused TCXO %.1f V (err=%d), retrying without\n", UM_SX1262_TCXO_VOLTAGE, state);
    state = _radio->begin(UM_LORA_FREQ_MHZ, UM_LORA_BW_KHZ, UM_LORA_SF, UM_LORA_CR,
                          UM_LORA_SYNC_WORD, UM_LORA_TX_POWER_DBM, 8, 0.0f, false);
  }
#endif
  if (state == RADIOLIB_ERR_NONE) {
#if defined(UM_LORA_PIN_PA_TX_EN)
    // Front end TX path: RadioLib sets this pin HIGH while transmitting, LOW while receiving
    _radio->setRfSwitchPins(RADIOLIB_NC, paTxPin);
#endif
    // begin() leaves the over-current protection at 60 mA: too little for the PA at full power (22 dBm needs ~120 mA),
    // the output then stays far below the setting. 140 mA is the SX1262's maximum, as other LoRa firmware sets it.
    _radio->setCurrentLimit(140);
    _radio->setRxBoostedGainMode(true);   // ~2 dB better sensitivity for a few mA more in receive
    UM_DEBUG_PRINTF("[LORA] SX1262 %d dBm, current limit %.0f mA, RX boosted gain on\n", (int)UM_LORA_TX_POWER_DBM,
                    _radio->getCurrentLimit());
    _radio->setDio1Action(onDioIsr);
  }
#elif defined(UM_LORA_CHIP_LR1121)
  // UM_LORA_PIN_DIO1 = the LR1121 IRQ line
  _module = new Module(UM_LORA_PIN_NSS, UM_LORA_PIN_DIO1, UM_LORA_PIN_RST, UM_LORA_PIN_BUSY, *_spi);
  _radio  = new LR1121(_module);
  _radio->reset();
  delay(200);                       // let the chip finish booting before the first command
  int state = _radio->begin(UM_LORA_FREQ_MHZ, UM_LORA_BW_KHZ, UM_LORA_SF, UM_LORA_CR,
                            UM_LORA_SYNC_WORD, UM_LORA_TX_POWER_DBM, 8, UM_LORA_TCXO_VOLTAGE);
  if (state == RADIOLIB_ERR_NONE) {
    _radio->setRfSwitchTable(kLr1121RfSwitchPins, kLr1121RfSwitchTable);
    _radio->setRegulatorDCDC();     // RadioLib leaves the LDO on; DC-DC uses less current
    _radio->setRxBoostedGainMode(true);   // ~2 dB better sensitivity for a few mA more in receive
    UM_DEBUG_PRINTF("[LORA] LR1121 %d dBm, RX boosted gain on, RX switch DIO5=%d DIO6=%d\n", (int)UM_LORA_TX_POWER_DBM,
                    (int)UM_LR1121_RX_DIO5, (int)UM_LR1121_RX_DIO6);
    _radio->setIrqAction(onDioIsr);
  }
#elif defined(UM_LORA_CHIP_SX1276)
  _module = new Module(UM_LORA_PIN_NSS, UM_LORA_PIN_DIO0, UM_LORA_PIN_RST, UM_LORA_PIN_DIO1, *_spi);
  _radio  = new SX1276(_module);
  int state = _radio->begin(UM_LORA_FREQ_MHZ, UM_LORA_BW_KHZ, UM_LORA_SF, UM_LORA_CR,
                            UM_LORA_SYNC_WORD, UM_LORA_TX_POWER_DBM, 8, 0);
  if (state == RADIOLIB_ERR_NONE) {
    _radio->setDio0Action(onDioIsr, RISING);
  }
#else
  _module = new Module(UM_LORA_PIN_NSS, UM_LORA_PIN_DIO0, UM_LORA_PIN_RST, UM_LORA_PIN_DIO1, *_spi);
  _radio  = new SX1278(_module);
  int state = _radio->begin(UM_LORA_FREQ_MHZ, UM_LORA_BW_KHZ, UM_LORA_SF, UM_LORA_CR,
                            UM_LORA_SYNC_WORD, UM_LORA_TX_POWER_DBM, 8, 0);
  if (state == RADIOLIB_ERR_NONE) {
    _radio->setDio0Action(onDioIsr, RISING);
  }
#endif

  if (state != RADIOLIB_ERR_NONE) {
    UM_DEBUG_PRINTF("[LORA] Init failed on %.3f MHz, err=%d\n", UM_LORA_FREQ_MHZ, state);
    _initialized = false;
    return false;
  }

  _initialized = startListening();
  if (_initialized) {
    UM_DEBUG_PRINTF("[LORA] %s online @ %.3f MHz (SF%d BW%.1f sync 0x%02X)\n",
                    name(), UM_LORA_FREQ_MHZ, UM_LORA_SF, UM_LORA_BW_KHZ, UM_LORA_SYNC_WORD);
  }
  return _initialized;
}

bool LoRaTransport::startListening() {
  if (!_radio) return false;
  _rxFlag = false;
  int state = _radio->startReceive();
  return state == RADIOLIB_ERR_NONE;
}

bool LoRaTransport::sendPacket(const uint8_t* data, size_t len, const uint8_t* destAddr) {
  (void)destAddr;
  if (!_initialized || !_radio || !data || len == 0 || len > getMaxPayloadSize()) {
    return false;
  }

  uint32_t t0 = millis();
#if defined(UM_LORA_CHIP_SX1262) && defined(UM_LORA_PIN_RXEN) && !defined(UM_LORA_PIN_PA_TX_EN)
  digitalWrite(UM_LORA_PIN_RXEN, LOW);    // receive side off, DIO2 switches the transmit side on
  int state = _radio->transmit(const_cast<uint8_t*>(data), len);
  digitalWrite(UM_LORA_PIN_RXEN, HIGH);
#else
  int state = _radio->transmit(const_cast<uint8_t*>(data), len);
#endif
  uint32_t elapsed = millis() - t0;
  _lastTxAirtimeMs = (elapsed > 0) ? elapsed : DutyCycleTracker::estimateAirtimeMs(len, UM_LORA_SF, UM_LORA_BW_KHZ);

  // Return immediately to RX mode after TX
  startListening();

  if (state != RADIOLIB_ERR_NONE) {
    UM_DEBUG_PRINTF("[LORA] TX failed, err=%d\n", state);
    return false;
  }
  return true;
}

void LoRaTransport::onReceive(ReceiveCallback cb, void* ctx) {
  _recvCb = cb;
  _recvCtx = ctx;
}

void LoRaTransport::update() {
#if defined(UM_BOARD_SENSECAP_D1L)
  // DIO1 sits on the I2C expander: read it when the expander's INT fired, and every 50 ms in case an edge
  // was taken by another input (BUSY) at the same moment
  if (_initialized && _radio && !_rxFlag) {
    static uint32_t lastPollMs = 0;
    uint32_t now = millis();
    if (umd1l::takeInterrupt() || now - lastPollMs >= 50) {
      lastPollMs = now;
      if (umd1l::dio1High()) _rxFlag = true;
    }
  }
#endif
  if (!_initialized || !_radio || !_rxFlag) return;
  _rxFlag = false;

  size_t len = _radio->getPacketLength();
  if (len == 0 || len > getMaxPayloadSize()) {
    startListening();
    return;
  }

  uint8_t buf[255];
  int state = _radio->readData(buf, len);
  if (state == RADIOLIB_ERR_NONE) {
    _lastRssi = (int16_t)_radio->getRSSI();
    _lastSnr  = _radio->getSNR();
    if (_recvCb) {
      _recvCb(buf, len, nullptr, _lastRssi, _recvCtx);
    }
  }
  startListening();
}

#endif // (ESP32 || NRF52) && UM_PLUGIN_LORA_EX
