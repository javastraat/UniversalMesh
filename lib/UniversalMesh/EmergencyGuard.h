#ifndef UM_EMERGENCY_GUARD_H
#define UM_EMERGENCY_GUARD_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"

/**
 * @brief Anti-flood & no-repeat guard for Channel 112 emergency messages.
 *
 * Prevents LCD displays, sensors, gateways, and repeaters from experiencing
 * 112 bursts, accidental double-sends, or broadcast storms by enforcing:
 *   1. Identical-content deduplication per sender (default 60s window), even
 *      when the sender generates a fresh messageId or reboots.
 *   2. Per-sender minimum interval between distinct 112 messages (default 10s).
 *   3. Global sliding-window cap across all senders (default 6 messages/min).
 */
class EmergencyGuard {
  public:
    static const size_t CONTENT_SLOTS = 16;
    static const size_t GLOBAL_SLOTS  = 16;

    EmergencyGuard(uint32_t dedupWindowMs = UM_112_DEDUP_WINDOW_MS,
                   uint32_t senderCooldownMs = UM_112_SENDER_COOLDOWN_MS,
                   uint8_t  maxPerMin = UM_112_MAX_PER_MIN);

    void clear();

    void setLimits(uint32_t dedupWindowMs, uint32_t senderCooldownMs, uint8_t maxPerMin);

    /**
     * @brief Check and record a 112 emergency event.
     * @param srcMac     6-byte originating sender MAC (may be nullptr -> treated as zero MAC).
     * @param content    Plaintext (or raw) payload bytes for content deduplication (may be nullptr to skip content hash).
     * @param contentLen Byte length of content.
     * @param nowMs      Current millisecond timestamp.
     * @return true if allowed (and recorded); false if suppressed as duplicate/burst/flood.
     */
    bool checkAndRecord(const uint8_t srcMac[6], const uint8_t* content, size_t contentLen, uint32_t nowMs);

    static uint32_t hashContent(const uint8_t* data, size_t len);

  private:
    struct ContentEntry {
      uint8_t  srcMac[6];
      uint32_t contentHash;
      uint32_t timestampMs;
      bool     hasContentHash;
      bool     valid;
    };

    struct GlobalEntry {
      uint32_t timestampMs;
      bool     valid;
    };

    ContentEntry _entries[CONTENT_SLOTS];
    size_t       _writeIdx;
    GlobalEntry  _globalTimes[GLOBAL_SLOTS];
    size_t       _globalIdx;

    uint32_t     _dedupWindowMs;
    uint32_t     _senderCooldownMs;
    uint8_t      _maxPerMin;
};

#endif // UM_EMERGENCY_GUARD_H
