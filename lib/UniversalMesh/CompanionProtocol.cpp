#include "CompanionProtocol.h"
#include <string.h>

#if defined(ESP32) && defined(UM_PLUGIN_COMPANION)
  #include "UniversalMesh.h"
#endif

uint16_t UMCompanionCodec::crc16(const uint8_t* data, size_t len) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; i++) {
    crc ^= (uint16_t)data[i] << 8;
    for (int b = 0; b < 8; b++) {
      if (crc & 0x8000) {
        crc = (uint16_t)((crc << 1) ^ 0x1021);
      } else {
        crc <<= 1;
      }
    }
  }
  return crc;
}

size_t UMCompanionCodec::encodeFrame(uint8_t sensorType, uint8_t targetChannel,
                                     const uint8_t* payload, uint8_t len,
                                     uint8_t* outBuf, size_t outCap) {
  if (!outBuf || len > UM_MAX_PAYLOAD_SIZE) return 0;
  size_t total = sizeof(UMCompanionFrameHeader) + (size_t)len + 2;
  if (total > outCap) return 0;

  UMCompanionFrameHeader hdr;
  hdr.magic0 = UM_COMPANION_MAGIC_0;
  hdr.magic1 = UM_COMPANION_MAGIC_1;
  hdr.version = UM_COMPANION_PROTO_VER;
  hdr.sensorType = sensorType;
  hdr.targetChannel = targetChannel;
  hdr.payloadLen = len;

  memcpy(outBuf, &hdr, sizeof(hdr));
  if (len > 0 && payload) {
    memcpy(outBuf + sizeof(hdr), payload, len);
  }
  uint16_t c = crc16(outBuf, sizeof(hdr) + len);
  outBuf[sizeof(hdr) + len]     = (uint8_t)(c & 0xFF);
  outBuf[sizeof(hdr) + len + 1] = (uint8_t)((c >> 8) & 0xFF);
  return total;
}

bool UMCompanionCodec::decodeFrame(const uint8_t* frameBuf, size_t frameLen,
                                   UMCompanionFrameHeader* outHdr,
                                   uint8_t* outPayload, size_t outCap) {
  if (!frameBuf || !outHdr || frameLen < sizeof(UMCompanionFrameHeader) + 2) return false;

  UMCompanionFrameHeader hdr;
  memcpy(&hdr, frameBuf, sizeof(hdr));
  if (hdr.magic0 != UM_COMPANION_MAGIC_0 ||
      hdr.magic1 != UM_COMPANION_MAGIC_1 ||
      hdr.version != UM_COMPANION_PROTO_VER ||
      hdr.payloadLen > UM_MAX_PAYLOAD_SIZE) {
    return false;
  }

  size_t expectedLen = sizeof(UMCompanionFrameHeader) + (size_t)hdr.payloadLen + 2;
  if (frameLen != expectedLen) return false;

  uint16_t calcCrc = crc16(frameBuf, sizeof(hdr) + hdr.payloadLen);
  uint16_t rxCrc = (uint16_t)frameBuf[sizeof(hdr) + hdr.payloadLen] |
                   ((uint16_t)frameBuf[sizeof(hdr) + hdr.payloadLen + 1] << 8);
  if (calcCrc != rxCrc) return false;

  if (outPayload && hdr.payloadLen > 0) {
    if (outCap < hdr.payloadLen) return false;
    memcpy(outPayload, frameBuf + sizeof(hdr), hdr.payloadLen);
  }
  *outHdr = hdr;
  return true;
}

bool UMCompanionCodec::validateBiometricPayload(const uint8_t* data, size_t len,
                                                UMBiometricEmergencyPayload* outBio) {
  if (!data || !outBio || len != sizeof(UMBiometricEmergencyPayload)) return false;
  UMBiometricEmergencyPayload bio;
  memcpy(&bio, data, sizeof(bio));

  if (bio.eventType < UM_BIO_FALL_DETECTED || bio.eventType > UM_BIO_MANUAL_SOS) {
    return false;
  }
  if (bio.confidencePct > 100) return false;
  if (bio.latE7 < -900000000 || bio.latE7 > 900000000) return false;
  if (bio.lonE7 < -1800000000 || bio.lonE7 > 1800000000) return false;

  *outBio = bio;
  return true;
}

#if defined(ESP32) && defined(UM_PLUGIN_COMPANION)

UMCompanionBridge::UMCompanionBridge()
  : _mesh(nullptr), _stream(nullptr), _rxPos(0), _ingestedCount(0) {
  memset(_rxBuf, 0, sizeof(_rxBuf));
}

void UMCompanionBridge::begin(UniversalMesh* mesh, Stream* serialPort) {
  _mesh = mesh;
  _stream = serialPort;
  _rxPos = 0;
  UM_DEBUG_PRINTLN("[COMPANION] Bridge stub ready (Serial framing + BLE NUS UUIDs defined).");
}

bool UMCompanionBridge::processFrame(const uint8_t* frameData, size_t frameLen) {
  if (!_mesh) return false;

  UMCompanionFrameHeader hdr;
  uint8_t payload[UM_MAX_PAYLOAD_SIZE];
  if (!UMCompanionCodec::decodeFrame(frameData, frameLen, &hdr, payload, sizeof(payload))) {
    return false;
  }

  if (hdr.sensorType == UM_PAYLOAD_BIOMETRIC_EMERGENCY) {
    UMBiometricEmergencyPayload bio;
    if (!UMCompanionCodec::validateBiometricPayload(payload, hdr.payloadLen, &bio)) {
      UM_DEBUG_PRINTLN("[COMPANION] Rejected invalid biometric emergency payload.");
      return false;
    }
  }

  bool is112 = (hdr.targetChannel == UM_COMP_CH_EMERGENCY_112) ||
               (hdr.sensorType == UM_PAYLOAD_BIOMETRIC_EMERGENCY);

  bool ok = _mesh->sendV2ToCoordinator(hdr.sensorType, payload, hdr.payloadLen, true, is112, hdr.sensorType);
  if (ok) {
    _ingestedCount++;
  }
  return ok;
}

void UMCompanionBridge::update() {
  if (!_stream) return;

  while (_stream->available() > 0) {
    int b = _stream->read();
    if (b < 0) break;
    uint8_t byteVal = (uint8_t)b;

    if (_rxPos == 0 && byteVal != UM_COMPANION_MAGIC_0) {
      continue;
    }
    if (_rxPos == 1 && byteVal != UM_COMPANION_MAGIC_1) {
      _rxPos = (byteVal == UM_COMPANION_MAGIC_0) ? 1 : 0;
      continue;
    }

    if (_rxPos < sizeof(_rxBuf)) {
      _rxBuf[_rxPos++] = byteVal;
    } else {
      _rxPos = 0;
      continue;
    }

    if (_rxPos >= sizeof(UMCompanionFrameHeader)) {
      const UMCompanionFrameHeader* hdr = reinterpret_cast<const UMCompanionFrameHeader*>(_rxBuf);
      if (hdr->payloadLen > UM_MAX_PAYLOAD_SIZE) {
        _rxPos = 0;
        continue;
      }
      size_t expected = sizeof(UMCompanionFrameHeader) + (size_t)hdr->payloadLen + 2;
      if (_rxPos >= expected) {
        processFrame(_rxBuf, expected);
        _rxPos = 0;
      }
    }
  }
}

#endif // ESP32 && UM_PLUGIN_COMPANION
