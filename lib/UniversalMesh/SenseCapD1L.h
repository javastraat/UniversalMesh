#ifndef UM_SENSECAP_D1L_H
#define UM_SENSECAP_D1L_H

// Seeed SenseCAP Indicator D1L: ESP32-S3 (8 MB flash, 8 MB OPI PSRAM), CH340 USB-UART, SX1262, ST7701 480x480
// RGB touch screen, an RP2040 for sensors and the buzzer, one user button (GPIO 38).
//
// The SX1262's CS, RESET, BUSY and DIO1 are not ESP32 pins: they are bits 0-3 of a TCA9535-family I2C expander
// at 0x20 (I2C on GPIO 39/40, shared with the touch controller). The expander's INT output (GPIO 42, open drain,
// active low) fires on every input change, BUSY included, so it only says "look": the LoRa task then reads DIO1
// over I2C. Never talk to the radio from that interrupt. SPI (41/47/48) is shared with the screen, whose CS and
// RESET are expander bits 4 and 5.

#include "UMBuildConfig.h"

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX) && defined(UM_BOARD_SENSECAP_D1L)
#include <Arduino.h>
#include <SPI.h>
#include <RadioLib.h>

namespace umd1l {

// RadioLib pin numbers: an expander bit is EXPANDER | bit (the HAL below routes them over I2C)
constexpr uint32_t EXPANDER = 0x8000;
constexpr uint32_t LORA_NSS = EXPANDER | 0, LORA_RESET = EXPANDER | 1, LORA_BUSY = EXPANDER | 2, LORA_DIO1 = EXPANDER | 3;
constexpr int LORA_SCK = 41, LORA_MISO = 47, LORA_MOSI = 48;
constexpr int I2C_SDA = 39, I2C_SCL = 40, EXPANDER_INT = 42;
constexpr uint8_t EXPANDER_ADDR = 0x20;
constexpr uint8_t TFT_CS_BIT = 4, TFT_RST_BIT = 5;
constexpr int TFT_BACKLIGHT = 45;
constexpr int USER_BUTTON = 38;
constexpr float TCXO_VOLTAGE = 2.4f;

// The I2C bus is shared by the expander (LoRa task) and the touch controller (screen): hold this lock around
// every transaction. Recursive.
void i2cLock();
void i2cUnlock();

// I2C and the expander; keeps the screen's chip select high (it shares the SPI pins). Before the radio starts.
bool begin();

// RadioLib's GPIO calls, with the expander bits routed over I2C
RadioLibHal* radioHal(SPIClass& spi);

// True when the expander's INT line fired since the last call (any input, BUSY included)
bool takeInterrupt();

// DIO1 read over I2C (this also releases the expander's INT line)
bool dio1High();

// The expander's other bits (the screen's CS and RESET)
void expanderMode(uint8_t bit, bool output);
void expanderWrite(uint8_t bit, bool high);

} // namespace umd1l

#endif
#endif // UM_SENSECAP_D1L_H
