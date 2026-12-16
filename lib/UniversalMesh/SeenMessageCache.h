#ifndef UM_SEEN_MESSAGE_CACHE_H
#define UM_SEEN_MESSAGE_CACHE_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"

/**
 * @brief Memory-efficient ring buffer deduplication & replay cache storing recent
 *        (messageId, payloadType, srcMac[6], bootCount, timestampMs) tuples with default expiry.
 *        bootCount is the sender's boot counter from the packet: after a reboot its message IDs start again
 *        at 1, and without it those new packets would be taken for old ones until they expire.
 */
class SeenMessageCache {
  public:
    static const size_t CAPACITY = UM_SEEN_CACHE_SIZE;

    explicit SeenMessageCache(uint32_t expiryMs = UM_SEEN_CACHE_EXPIRY_MS);

    void setExpiryMs(uint32_t expiryMs);

    bool isSeen(uint32_t messageId, uint8_t payloadType, const uint8_t srcMac[6], uint32_t nowMs = 0, uint16_t bootCount = 0) const;
    void markSeen(uint32_t messageId, uint8_t payloadType, const uint8_t srcMac[6], uint32_t nowMs = 0, uint16_t bootCount = 0);
    bool checkAndMark(uint32_t messageId, uint8_t payloadType, const uint8_t srcMac[6], uint32_t nowMs = 0, uint16_t bootCount = 0);

    // Legacy 3-argument overloads (zero srcMac)
    bool isSeen(uint32_t messageId, uint8_t payloadType, uint32_t nowMs = 0) const;
    void markSeen(uint32_t messageId, uint8_t payloadType, uint32_t nowMs = 0);
    bool checkAndMark(uint32_t messageId, uint8_t payloadType, uint32_t nowMs = 0);

    void clear();
    size_t count() const;

  private:
    struct Entry {
      uint32_t messageId;
      uint32_t timestampMs;
      uint8_t  srcMac[6];
      uint16_t bootCount;
      uint8_t  payloadType;
      bool     valid;
    };

    Entry    _entries[CAPACITY];
    size_t   _writeIdx;
    size_t   _count;
    uint32_t _expiryMs;

    bool isExpired(const Entry& e, uint32_t nowMs) const;
    static bool macMatches(const uint8_t a[6], const uint8_t b[6]);
};

#endif // UM_SEEN_MESSAGE_CACHE_H
