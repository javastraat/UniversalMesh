#ifndef UM_CLIENT_DIRECTORY_H
#define UM_CLIENT_DIRECTORY_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"
#include "UMPacket.h"

struct UMClientEntry {
  uint8_t  clientMac[6];       // Sensor/Client hardware MAC = canonical Client ID
  uint8_t  viaWijkMac[6];      // 00..00 = local ESP-NOW client; non-zero = roaming sensor heard via that remote Wijk
  char     nodeName[24];       // Friendly name reported during registration
  uint32_t lastSeenMs;
  uint32_t msgCount;
  uint32_t lastRoamTxMs;       // Per-client roaming rate-limit: last forwarded opaque TX timestamp
  uint32_t roamWindowStartMs;  // Per-client roaming rate-limit: 60s window start
  uint8_t  roamWindowCount;    // Per-client roaming rate-limit: count in current 60s window
  char     hwTarget[24];       // Reported hardware/app target from UM_PAYLOAD_OTA_STATUS
  char     fwVersion[20];      // Reported firmware version from UM_PAYLOAD_OTA_STATUS
  uint8_t  otaState;           // Last UM_OTA_STATE_* reported by this client
  char     otaDetail[32];      // Last OTA detail / error string
  bool     hasOtaInfo;         // True once client has reported OTA version/status
  bool     isRoaming;          // True when heard remotely via another Wijk (Home Wijk tracking)
  bool     valid;
};

/**
 * @brief Tracks the last UM_MAX_ACTIVE_CLIENTS (25) active clients registered
 *        with a local Wijk Coordinator/Gateway (plus roaming sensors reporting home).
 */
class ClientDirectory {
  public:
    static const size_t CAPACITY = UM_MAX_ACTIVE_CLIENTS;

    ClientDirectory();

    bool upsert(const uint8_t clientMac[6], const char* nodeName, uint32_t nowMs,
                const uint8_t viaWijkMac[6] = nullptr, bool isRoaming = false);
    bool recordOtaStatus(const uint8_t clientMac[6], uint8_t otaState,
                         const char* hwTarget, const char* fwVersion,
                         const char* detail, uint32_t nowMs);
    const UMClientEntry* find(const uint8_t clientMac[6]) const;
    const UMClientEntry* at(size_t index) const;

    /**
     * @brief True when clientMac is a locally registered ESP-NOW client (not a remote roaming record).
     */
    bool isLocalClient(const uint8_t clientMac[6]) const;

    /**
     * @brief Check and record per-client roaming uplink rate limits (local registered clients only).
     */
    bool allowRoamingTx(const uint8_t clientMac[6], uint32_t nowMs,
                        uint32_t minIntervalMs = UM_ROAMING_MIN_INTERVAL_MS,
                        uint8_t maxPerMin = UM_ROAMING_MAX_PER_MIN);

    size_t count() const { return _count; }
    void clear();

  private:
    UMClientEntry _entries[CAPACITY];
    size_t        _count;
};

#endif // UM_CLIENT_DIRECTORY_H
