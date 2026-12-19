// SenseCAP Solar Node P1 / P1 Pro: pin map and early pin setup. From MeshCore variants/sensecap_solar/variant.cpp (MIT).
#include "variant.h"
#include "nrf.h"
#include "wiring_constants.h"
#include "wiring_digital.h"

const uint32_t g_ADigitalPinMap[] = {
    2,  // D0  P0.02 GNSS wake-up
    3,  // D1  P0.03 LoRa DIO1
    28, // D2  P0.28 LoRa reset
    29, // D3  P0.29 LoRa busy
    4,  // D4  P0.04 LoRa CS
    5,  // D5  P0.05 LoRa RX enable (LORA_SW)
    43, // D6  P1.11 GNSS TX
    44, // D7  P1.12 GNSS RX
    45, // D8  P1.13 LoRa SCK
    46, // D9  P1.14 LoRa MISO
    47, // D10 P1.15 LoRa MOSI
    15, // D11 P0.15 white LED
    19, // D12 P0.19 blue LED
    33, // D13 P1.01 user button
    9,  // D14 P0.09 NFC1 / Grove
    10, // D15 P0.10 NFC2 / Grove
    31, // D16 P0.31 battery ADC
    35, // D17 P1.03 GNSS reset
    37, // D18 P1.05 GNSS enable
    14, // D19 P0.14 battery read enable
    39, // D20 P1.07 second button
    21, // D21 P0.21 QSPI SCK
    25, // D22 P0.25 QSPI CS
    20, // D23 P0.20 QSPI IO0
    24, // D24 P0.24 QSPI IO1
    22, // D25 P0.22 QSPI IO2
    23, // D26 P0.23 QSPI IO3
};

void initVariant() {
  pinMode(GPS_EN, OUTPUT); // GPS off (Pro): not used by the relay
  digitalWrite(GPS_EN, LOW);
  pinMode(VBAT_ENABLE, OUTPUT); // battery divider off until a reading
  digitalWrite(VBAT_ENABLE, HIGH);
  pinMode(PIN_QSPI_CS, OUTPUT); // external flash deselected
  digitalWrite(PIN_QSPI_CS, HIGH);
  pinMode(LED_WHITE, OUTPUT);
  digitalWrite(LED_WHITE, LOW);
  pinMode(LED_BLUE, OUTPUT);
  digitalWrite(LED_BLUE, LOW);
}
