/*
 * Seeed SenseCAP Solar Node P1 / P1 Pro (XIAO nRF52840 Plus + Wio-SX1262). Pin definitions from MeshCore
 * variants/sensecap_solar/variant.h (MIT). Arduino pin numbers D0..D26 through g_ADigitalPinMap (variant.cpp).
 * The Pro adds a GPS (L76KB, kept off: GPS_EN low) and ships with a battery; the radio and pins are the same.
 */
#pragma once
#include "WVariant.h"

#define USE_LFXO // 32.768 kHz crystal oscillator
#define VARIANT_MCK (64000000ul)

// pins
#define PINS_COUNT (33)
#define NUM_DIGITAL_PINS (33)
#define NUM_ANALOG_INPUTS (8)
#define NUM_ANALOG_OUTPUTS (0)

// LEDs
#define LED_WHITE (11) // P0.15: user LED (MeshCore uses it as the LoRa TX LED)
#define LED_BLUE (12)  // P0.19: "breathing" LED
#define LED_RED (PINS_COUNT)
#define LED_PWR (PINS_COUNT)
#define PIN_LED LED_BLUE
#define LED_BUILTIN PIN_LED
#define LED_STATE_ON (1)

// buttons
#define PIN_BUTTON1 (13) // P1.01: user button
#define PIN_BUTTON2 (20) // P1.07

// battery: P0.31 through a 1M / 512k divider (x3), read with VBAT_ENABLE low
#define VBAT_ENABLE (19) // P0.14
#define BATTERY_PIN (16) // P0.31 = AIN7
#define ADC_RESOLUTION (12)
#define AREF_VOLTAGE (3.0F)

// UART: the GPS (Pro)
#define PIN_SERIAL1_RX (7)
#define PIN_SERIAL1_TX (6)
#define GPS_EN (18) // P1.05: GPS power, kept low (off)

// SPI: the SX1262
#define SPI_INTERFACES_COUNT (1)
#define PIN_SPI_MISO (9)
#define PIN_SPI_MOSI (10)
#define PIN_SPI_SCK (8)

// I2C (Grove)
#define WIRE_INTERFACES_COUNT (1)
#define PIN_WIRE_SDA (14)
#define PIN_WIRE_SCL (15)

// QSPI flash (P25Q16H), not used: chip select kept high
#define PIN_QSPI_SCK (21)
#define PIN_QSPI_CS (22)
#define PIN_QSPI_IO0 (23)
#define PIN_QSPI_IO1 (24)
#define PIN_QSPI_IO2 (25)
#define PIN_QSPI_IO3 (26)
