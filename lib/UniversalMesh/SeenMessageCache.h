#ifndef UM_SEEN_MESSAGE_CACHE_H
#define UM_SEEN_MESSAGE_CACHE_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"

/**
 * @brief Memory-efficient ring buffer deduplication cache storing recent
 *        (messageId, payloadType, timestampMs) tuples to block mesh loops.
 */
class SeenMessageCache {
  public:
    static const size_t CAPACITY = UM_SEEN_CACHE_SIZE;

    explicit SeenMessageCache(uint32_t expiryMs = 0);

    /**
     * @brief Configure optional entry expiration in milliseconds (0 = ring eviction only).
     */
    void setExpiryMs(uint32_t expiryMs);

    /**
     * @brief Returns true if (messageId, payloadType) is already present and not expired.
     */
    bool isSeen(uint32_t messageId, uint8_t payloadType, uint32_t nowMs = 0) const;

    /**
     * @brief Records (messageId, payloadType) at timestamp nowMs in the ring buffer.
     */
    void markSeen(uint32_t messageId, uint8_t payloadType, uint32_t nowMs = 0);

    /**
     * @brief Atomically checks if seen; if not seen, marks it and returns false.
     * @return true if duplicate (already seen), false if new (now marked).
     */
    bool checkAndMark(uint32_t messageId, uint8_t payloadType, uint32_t nowMs = 0);

    /**
     * @brief Clears all cached entries.
     */
    void clear();

    /**
     * @brief Number of currently populated slots (up to CAPACITY).
     */
    size_t count() const;

  private:
    struct Entry {
      uint32_t messageId;
      uint32_t timestampMs;
      uint8_t  payloadType;
      bool     valid;
    };

    Entry    _entries[CAPACITY];
    size_t   _writeIdx;
    size_t   _count;
    uint32_t _expiryMs;

    bool isExpired(const Entry& e, uint32_t nowMs) const;
};

#endif // UM_SEEN_MESSAGE_CACHE_H
