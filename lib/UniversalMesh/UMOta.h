#ifndef UM_OTA_H
#define UM_OTA_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include "UMPacket.h"

/**
 * @file UMOta.h
 * @brief UniversalMesh OTA Protocol Stack (Control Plane over the encrypted + HMAC-authenticated
 *        Wijk / Home Channel, Slot 2).
 *
 * Firmware binaries themselves are the application creator's choice and are fetched out-of-band
 * (e.g., on-demand Wi-Fi HTTP pull from the UniversalMesh Console or GitHub Releases).
 * UniversalMesh supplies the authenticated trigger, board-target guard, SHA-256 verification digest,
 * replay protection, and status ACK protocol that works both locally and across 868 MHz roaming Wijks.
 */

#define UM_OTA_VERSION            1
#define UM_OTA_OP_PULL_HTTP       1  // Sensor wakes Wi-Fi (or uses creator handler), downloads URL, verifies SHA-256, flashes
#define UM_OTA_OP_WAKE_AP         2  // Sensor opens its local setup/OTA SoftAP for manual upload
#define UM_OTA_OP_CHECK_VER       3  // Sensor replies with UM_PAYLOAD_OTA_STATUS reporting hwTarget & fwVersion

#define UM_OTA_STATE_REPORT       0
#define UM_OTA_STATE_ACCEPTED     1
#define UM_OTA_STATE_DOWNLOADING  2
#define UM_OTA_STATE_OK           3
#define UM_OTA_STATE_REJECTED     4
#define UM_OTA_STATE_ERROR        5

#define UM_OTA_SHA256_SIZE        32
#define UM_OTA_TARGET_MAX         24
#define UM_OTA_URL_MAX            112
#define UM_OTA_FWVER_MAX          20
#define UM_OTA_DETAIL_MAX         48

struct __attribute__((packed)) UMOtaCmdPayload {
  uint8_t  version;                      // UM_OTA_VERSION
  uint8_t  op;                           // UM_OTA_OP_*
  uint32_t counter;                      // Monotonic anti-replay counter (Unix time from Coordinator/Console)
  uint8_t  fwSha256[UM_OTA_SHA256_SIZE]; // Expected SHA-256 of firmware .bin (all zeros = omitted)
  char     hwTarget[UM_OTA_TARGET_MAX];  // Target board/app ID (e.g. "esp32s3-display" or "*")
  char     url[UM_OTA_URL_MAX];          // Firmware download URL for UM_OTA_OP_PULL_HTTP
};

struct __attribute__((packed)) UMOtaStatusPayload {
  uint8_t  version;                     // UM_OTA_VERSION
  uint8_t  state;                       // UM_OTA_STATE_*
  uint32_t counter;                     // Echoed command counter (0 for unsolicited report)
  char     hwTarget[UM_OTA_TARGET_MAX]; // Sensor board/app identifier
  char     fwVersion[UM_OTA_FWVER_MAX]; // Sensor firmware version string
  char     detail[UM_OTA_DETAIL_MAX];   // Human-readable detail / error reason
};

static_assert(sizeof(UMOtaCmdPayload) <= UM_MAX_PAYLOAD_SIZE, "UMOtaCmdPayload exceeds MeshPacketV2 payload");
static_assert(sizeof(UMOtaStatusPayload) <= UM_MAX_PAYLOAD_SIZE, "UMOtaStatusPayload exceeds MeshPacketV2 payload");

inline bool umOtaParseHexSha256(const char* hex, uint8_t out[UM_OTA_SHA256_SIZE]) {
  if (!out) return false;
  memset(out, 0, UM_OTA_SHA256_SIZE);
  if (!hex || hex[0] == '\0') return true; // Empty = omitted
  size_t len = strlen(hex);
  if (len != 64) return false;
  for (size_t i = 0; i < UM_OTA_SHA256_SIZE; i++) {
    auto hexVal = [](char c) -> int {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
      if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
      return -1;
    };
    int hi = hexVal(hex[i * 2]);
    int lo = hexVal(hex[i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return true;
}

inline void umOtaFormatSha256Hex(const uint8_t digest[UM_OTA_SHA256_SIZE], char out[65]) {
  if (!out) return;
  if (!digest) {
    out[0] = '\0';
    return;
  }
  for (size_t i = 0; i < UM_OTA_SHA256_SIZE; i++) {
    snprintf(out + i * 2, 3, "%02x", (unsigned)digest[i]);
  }
  out[64] = '\0';
}

inline bool umOtaHasSha256(const uint8_t digest[UM_OTA_SHA256_SIZE]) {
  if (!digest) return false;
  uint8_t acc = 0;
  for (size_t i = 0; i < UM_OTA_SHA256_SIZE; i++) acc |= digest[i];
  return acc != 0;
}

inline void umOtaBuildCmd(UMOtaCmdPayload& out, uint8_t op, uint32_t counter,
                          const char* hwTarget, const char* url,
                          const uint8_t fwSha256[UM_OTA_SHA256_SIZE] = nullptr) {
  memset(&out, 0, sizeof(out));
  out.version = UM_OTA_VERSION;
  out.op = op;
  out.counter = counter;
  if (fwSha256) memcpy(out.fwSha256, fwSha256, UM_OTA_SHA256_SIZE);
  if (hwTarget && hwTarget[0]) {
    strncpy(out.hwTarget, hwTarget, sizeof(out.hwTarget) - 1);
  }
  if (url && url[0]) {
    strncpy(out.url, url, sizeof(out.url) - 1);
  }
}

inline void umOtaBuildStatus(UMOtaStatusPayload& out, uint8_t state, uint32_t counter,
                             const char* hwTarget, const char* fwVersion, const char* detail = nullptr) {
  memset(&out, 0, sizeof(out));
  out.version = UM_OTA_VERSION;
  out.state = state;
  out.counter = counter;
  if (hwTarget && hwTarget[0]) {
    strncpy(out.hwTarget, hwTarget, sizeof(out.hwTarget) - 1);
  }
  if (fwVersion && fwVersion[0]) {
    strncpy(out.fwVersion, fwVersion, sizeof(out.fwVersion) - 1);
  }
  if (detail && detail[0]) {
    strncpy(out.detail, detail, sizeof(out.detail) - 1);
  }
}

/**
 * @brief Validate a received OTA command (version, monotonic replay counter, and hwTarget match).
 *        Caller MUST have already verified the packet arrived on the encrypted + HMAC-authenticated
 *        Wijk / Home Channel (Slot 2)!
 */
inline bool umOtaValidateCmd(const uint8_t* data, size_t len, uint32_t lastCounter,
                             const char* localHwTarget, UMOtaCmdPayload& out,
                             const char** rejectReason = nullptr) {
  if (!data || len != sizeof(UMOtaCmdPayload)) {
    if (rejectReason) *rejectReason = "bad_size";
    return false;
  }
  memcpy(&out, data, sizeof(out));
  out.hwTarget[sizeof(out.hwTarget) - 1] = '\0';
  out.url[sizeof(out.url) - 1] = '\0';
  if (out.version != UM_OTA_VERSION) {
    if (rejectReason) *rejectReason = "bad_version";
    return false;
  }
  if (out.op < UM_OTA_OP_PULL_HTTP || out.op > UM_OTA_OP_CHECK_VER) {
    if (rejectReason) *rejectReason = "bad_op";
    return false;
  }
  if (out.counter == 0 || out.counter <= lastCounter) {
    if (rejectReason) *rejectReason = "replay_counter";
    return false;
  }
  if (out.op == UM_OTA_OP_PULL_HTTP && out.url[0] == '\0') {
    if (rejectReason) *rejectReason = "missing_url";
    return false;
  }
  // Wildcard "*" or empty hwTarget matches any board; otherwise exact match required
  if (out.hwTarget[0] != '\0' && strcmp(out.hwTarget, "*") != 0) {
    if (!localHwTarget || localHwTarget[0] == '\0' || strcmp(out.hwTarget, localHwTarget) != 0) {
      if (rejectReason) *rejectReason = "hw_mismatch";
      return false;
    }
  }
  return true;
}

inline const char* umOtaStateName(uint8_t state) {
  switch (state) {
    case UM_OTA_STATE_REPORT:      return "report";
    case UM_OTA_STATE_ACCEPTED:    return "accepted";
    case UM_OTA_STATE_DOWNLOADING: return "downloading";
    case UM_OTA_STATE_OK:          return "ok";
    case UM_OTA_STATE_REJECTED:    return "rejected";
    case UM_OTA_STATE_ERROR:       return "error";
    default:                       return "unknown";
  }
}

#endif // UM_OTA_H
