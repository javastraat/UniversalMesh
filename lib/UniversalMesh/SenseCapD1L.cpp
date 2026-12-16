#include "SenseCapD1L.h"

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX) && defined(UM_BOARD_SENSECAP_D1L)
#include <Wire.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace umd1l {

// --- one I2C bus for the expander (LoRa task) and the touch controller (screen, main loop) ---
static SemaphoreHandle_t i2cMutex = nullptr;

void i2cLock() {
  if (!i2cMutex) i2cMutex = xSemaphoreCreateRecursiveMutex(); // first call comes from setup(), before any task
  xSemaphoreTakeRecursive(i2cMutex, portMAX_DELAY);
}

void i2cUnlock() {
  if (i2cMutex) xSemaphoreGiveRecursive(i2cMutex);
}

struct I2CGuard {
  I2CGuard() { i2cLock(); }
  ~I2CGuard() { i2cUnlock(); }
};

// --- TCA9535-family 16-bit I2C expander: registers 0/1 input, 2/3 output, 6/7 direction (1 = input) ---
static uint16_t outReg = 0xFFFF, dirReg = 0xFFFF; // power-on state: all inputs, outputs latched high
static bool expanderOk = false;

static void write16(uint8_t reg, uint16_t v) {
  I2CGuard g;
  Wire.beginTransmission(EXPANDER_ADDR);
  Wire.write(reg);
  Wire.write((uint8_t)(v & 0xFF));
  Wire.write((uint8_t)(v >> 8));
  Wire.endTransmission();
}

static uint16_t read16(uint8_t reg) { // reading the inputs also releases the INT line
  I2CGuard g;
  Wire.beginTransmission(EXPANDER_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return 0;
  if (Wire.requestFrom((int)EXPANDER_ADDR, 2) != 2) return 0;
  uint16_t lo = Wire.read(), hi = Wire.read();
  return lo | (hi << 8);
}

void expanderMode(uint8_t bit, bool output) {
  uint16_t d = output ? (dirReg & ~(1u << bit)) : (dirReg | (1u << bit));
  if (d == dirReg) return;
  dirReg = d;
  write16(6, dirReg);
}

void expanderWrite(uint8_t bit, bool high) {
  uint16_t o = high ? (outReg | (1u << bit)) : (outReg & ~(1u << bit));
  if (o == outReg) return;
  outReg = o;
  write16(2, outReg);
}

static bool expanderRead(uint8_t bit) { return (read16(0) >> bit) & 1; }

bool begin() {
  static bool done = false;
  if (done) return expanderOk;
  done = true;
  I2CGuard g;
  Wire.begin(I2C_SDA, I2C_SCL, 400000);
  Wire.beginTransmission(EXPANDER_ADDR);
  expanderOk = Wire.endTransmission() == 0;
  UM_DEBUG_PRINTF("[D1L] I/O expander 0x%02X %s\n", EXPANDER_ADDR, expanderOk ? "ok" : "NOT ANSWERING");
  write16(2, outReg);
  write16(6, dirReg);
  expanderMode(TFT_CS_BIT, true); // the screen shares the SPI pins: keep it deselected
  expanderWrite(TFT_CS_BIT, true);
  return expanderOk;
}

// --- the expander's INT line: an edge only says "an input changed"; the LoRa task reads DIO1 to know more ---
static volatile bool irqPending = false;
static void IRAM_ATTR onExpanderInt() { irqPending = true; }

bool takeInterrupt() {
  if (!irqPending) return false;
  irqPending = false;
  return true;
}

bool dio1High() { return expanderRead(LORA_DIO1 & 0x0F); }

// --- RadioLib's GPIO calls: expander bits over I2C, everything else as usual ---
class D1LHal : public ArduinoHal {
  public:
    explicit D1LHal(SPIClass& spi) : ArduinoHal(spi, SPISettings(8000000, MSBFIRST, SPI_MODE0)) {}

    void pinMode(uint32_t pin, uint32_t mode) override {
      if (ext(pin)) expanderMode(bitOf(pin), mode == OUTPUT);
      else ArduinoHal::pinMode(pin, mode);
    }
    void digitalWrite(uint32_t pin, uint32_t value) override {
      if (ext(pin)) expanderWrite(bitOf(pin), value != LOW);
      else ArduinoHal::digitalWrite(pin, value);
    }
    uint32_t digitalRead(uint32_t pin) override {
      if (ext(pin)) return expanderRead(bitOf(pin)) ? HIGH : LOW;
      return ArduinoHal::digitalRead(pin);
    }
    // DIO1: RadioLib's callback is never called from here; the INT edge only raises a flag (see the header)
    void attachInterrupt(uint32_t num, void (*cb)(void), uint32_t mode) override {
      if (ext(num)) {
        ::pinMode(EXPANDER_INT, INPUT_PULLUP); // open drain, active low
        ::attachInterrupt(digitalPinToInterrupt(EXPANDER_INT), onExpanderInt, FALLING);
        return;
      }
      ArduinoHal::attachInterrupt(num, cb, mode);
    }
    void detachInterrupt(uint32_t num) override {
      if (ext(num)) {
        ::detachInterrupt(digitalPinToInterrupt(EXPANDER_INT));
        return;
      }
      ArduinoHal::detachInterrupt(num);
    }
    uint32_t pinToInterrupt(uint32_t pin) override { return ext(pin) ? pin : ArduinoHal::pinToInterrupt(pin); }

  private:
    static bool ext(uint32_t pin) { return pin != RADIOLIB_NC && (pin & EXPANDER); }
    static uint8_t bitOf(uint32_t pin) { return (uint8_t)(pin & 0x0F); }
};

RadioLibHal* radioHal(SPIClass& spi) {
  static D1LHal hal(spi);
  return &hal;
}

} // namespace umd1l

#endif
