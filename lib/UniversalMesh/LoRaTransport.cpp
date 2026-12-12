#include "LoRaTransport.h"

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)

#include "WTWRouter.h"

volatile bool LoRaTransport::_rxFlag = false;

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
  _spi->begin(UM_LORA_PIN_SCK, UM_LORA_PIN_MISO, UM_LORA_PIN_MOSI, UM_LORA_PIN_NSS);

#if defined(UM_LORA_CHIP_SX1262)
  _module = new Module(UM_LORA_PIN_NSS, UM_LORA_PIN_DIO1, UM_LORA_PIN_RST, UM_LORA_PIN_BUSY, *_spi);
  _radio  = new SX1262(_module);
  int state = _radio->begin(UM_LORA_FREQ_MHZ, UM_LORA_BW_KHZ, UM_LORA_SF, UM_LORA_CR,
                            0x12, UM_LORA_TX_POWER_DBM, 8, 1.6f, false);
  if (state == RADIOLIB_ERR_NONE) {
    _radio->setDio1Action(onDioIsr);
  }
#elif defined(UM_LORA_CHIP_SX1276)
  _module = new Module(UM_LORA_PIN_NSS, UM_LORA_PIN_DIO0, UM_LORA_PIN_RST, UM_LORA_PIN_DIO1, *_spi);
  _radio  = new SX1276(_module);
  int state = _radio->begin(UM_LORA_FREQ_MHZ, UM_LORA_BW_KHZ, UM_LORA_SF, UM_LORA_CR,
                            0x12, UM_LORA_TX_POWER_DBM, 8, 0);
  if (state == RADIOLIB_ERR_NONE) {
    _radio->setDio0Action(onDioIsr, RISING);
  }
#else
  _module = new Module(UM_LORA_PIN_NSS, UM_LORA_PIN_DIO0, UM_LORA_PIN_RST, UM_LORA_PIN_DIO1, *_spi);
  _radio  = new SX1278(_module);
  int state = _radio->begin(UM_LORA_FREQ_MHZ, UM_LORA_BW_KHZ, UM_LORA_SF, UM_LORA_CR,
                            0x12, UM_LORA_TX_POWER_DBM, 8, 0);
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
    UM_DEBUG_PRINTF("[LORA] %s online @ %.3f MHz (SF%d BW%.1f)\n",
                    name(), UM_LORA_FREQ_MHZ, UM_LORA_SF, UM_LORA_BW_KHZ);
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
  int state = _radio->transmit(const_cast<uint8_t*>(data), len);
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

#endif // ESP32 && UM_PLUGIN_LORA_EX
