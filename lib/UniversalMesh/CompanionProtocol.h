#ifndef UM_COMPANION_PROTOCOL_H
#define UM_COMPANION_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"
#include "UMPacket.h"

// Nordic UART Service (NUS) UUIDs for Mobile App BLE Companion integration
#define UM_NUS_SERVICE_UUID "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define UM_NUS_RX_CHAR_UUID "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define UM_NUS_TX_CHAR_UUID "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

#define UM_COMPANION_MAGIC_0   0xAA
#define UM_COMPANION_MAGIC_1   0x55
#define UM_COMPANION_PROTO_VER 0x01

enum UMCompanionChannelTarget : uint8_t {
  UM_COMP_CH_CONFIGURED    = 0,
  UM_COMP_CH_EMERGENCY_112 = 1
};

enum UMBiometricEventType : uint8_t {
  UM_BIO_NONE           = 0,
  UM_BIO_FALL_DETECTED  = 1,
  UM_BIO_CARDIAC_ARREST = 2,
  UM_BIO_MANUAL_SOS     = 3
};

/**
 * @brief Compact 16-byte biometric/accident payload injected by mobile companion apps
 *        into UniversalMesh (payloadType = UM_PAYLOAD_BIOMETRIC_EMERGENCY = 0x10).
 */
struct __attribute__((packed)) UMBiometricEmergencyPayload {
  uint8_t  eventType;
  uint8_t  heartRateBpm;
  uint8_t  confidencePct;
  uint8_t  reserved;
  int32_t  latE7;        // Latitude * 1e7
  int32_t  lonE7;        // Longitude * 1e7
  uint32_t timestampUtc;
};

/**
 * @brief Serial/BLE framing header for Companion <-> LoRa Node bridge.
 *        Wire layout: [UMCompanionFrameHeader (6B)] [payload (N B)] [CRC-16/CCITT (2B LE)]
 */
struct __attribute__((packed)) UMCompanionFrameHeader {
  uint8_t magic0;
  uint8_t magic1;
  uint8_t version;
  uint8_t sensorType;
  uint8_t targetChannel;
  uint8_t payloadLen;
};

/**
 * @brief Pure C++ framing encoder/decoder & validator for Mobile Companion payloads.
 */
class UMCompanionCodec {
  public:
    static uint16_t crc16(const uint8_t* data, size_t len);

    static size_t encodeFrame(uint8_t sensorType, uint8_t targetChannel,
                              const uint8_t* payload, uint8_t len,
                              uint8_t* outBuf, size_t outCap);

    static bool decodeFrame(const uint8_t* frameBuf, size_t frameLen,
                            UMCompanionFrameHeader* outHdr,
                            uint8_t* outPayload, size_t outCap);

    static bool validateBiometricPayload(const uint8_t* data, size_t len,
                                         UMBiometricEmergencyPayload* outBio);
};

#if defined(ESP32) && defined(UM_PLUGIN_COMPANION)
  #include <Arduino.h>
  class UniversalMesh;

/**
 * @brief Companion Bridge Stub (Serial framing now + BLE NUS hook points)
 *        receiving validated app sensor packets and injecting them into UniversalMesh.
 */
class UMCompanionBridge {
  public:
    UMCompanionBridge();

    void begin(UniversalMesh* mesh, Stream* serialPort = nullptr);
    void update();

    /**
     * @brief Entry point for BLE NUS RX or Serial parser to inject a complete frame.
     */
    bool processFrame(const uint8_t* frameData, size_t frameLen);

    uint32_t ingestedCount() const { return _ingestedCount; }

  private:
    UniversalMesh* _mesh;
    Stream*        _stream;
    uint8_t        _rxBuf[sizeof(UMCompanionFrameHeader) + UM_MAX_PAYLOAD_SIZE + 2];
    size_t         _rxPos;
    uint32_t       _ingestedCount;
};
#endif // ESP32 && UM_PLUGIN_COMPANION

#endif // UM_COMPANION_PROTOCOL_H
