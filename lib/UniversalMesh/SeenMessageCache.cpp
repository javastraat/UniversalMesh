#include "SeenMessageCache.h"
#include <string.h>

SeenMessageCache::SeenMessageCache(uint32_t expiryMs)
  : _writeIdx(0), _count(0), _expiryMs(expiryMs) {
  clear();
}

void SeenMessageCache::setExpiryMs(uint32_t expiryMs) {
  _expiryMs = expiryMs;
}

void SeenMessageCache::clear() {
  memset(_entries, 0, sizeof(_entries));
  _writeIdx = 0;
  _count = 0;
}

size_t SeenMessageCache::count() const {
  return _count;
}

bool SeenMessageCache::isExpired(const Entry& e, uint32_t nowMs) const {
  if (_expiryMs == 0 || nowMs == 0) return false;
  return (uint32_t)(nowMs - e.timestampMs) >= _expiryMs;
}

bool SeenMessageCache::macMatches(const uint8_t a[6], const uint8_t b[6]) {
  static const uint8_t zero[6] = {0, 0, 0, 0, 0, 0};
  const uint8_t* ma = a ? a : zero;
  const uint8_t* mb = b ? b : zero;
  return memcmp(ma, mb, 6) == 0;
}

bool SeenMessageCache::isSeen(uint32_t messageId, uint8_t payloadType,
                              const uint8_t srcMac[6], uint32_t nowMs, uint16_t bootCount) const {
  for (size_t i = 0; i < CAPACITY; i++) {
    const Entry& e = _entries[i];
    if (e.valid && e.messageId == messageId && e.bootCount == bootCount &&
        e.payloadType == payloadType && macMatches(e.srcMac, srcMac)) {
      if (!isExpired(e, nowMs)) {
        return true;
      }
    }
  }
  return false;
}

void SeenMessageCache::markSeen(uint32_t messageId, uint8_t payloadType,
                                const uint8_t srcMac[6], uint32_t nowMs, uint16_t bootCount) {
  for (size_t i = 0; i < CAPACITY; i++) {
    if (_entries[i].valid &&
        _entries[i].messageId == messageId &&
        _entries[i].bootCount == bootCount &&
        _entries[i].payloadType == payloadType &&
        macMatches(_entries[i].srcMac, srcMac)) {
      _entries[i].timestampMs = nowMs;
      return;
    }
  }

  _entries[_writeIdx].messageId   = messageId;
  _entries[_writeIdx].bootCount   = bootCount;
  _entries[_writeIdx].payloadType = payloadType;
  _entries[_writeIdx].timestampMs = nowMs;
  if (srcMac) {
    memcpy(_entries[_writeIdx].srcMac, srcMac, 6);
  } else {
    memset(_entries[_writeIdx].srcMac, 0, 6);
  }
  _entries[_writeIdx].valid = true;

  _writeIdx = (_writeIdx + 1) % CAPACITY;
  if (_count < CAPACITY) {
    _count++;
  }
}

bool SeenMessageCache::checkAndMark(uint32_t messageId, uint8_t payloadType,
                                    const uint8_t srcMac[6], uint32_t nowMs, uint16_t bootCount) {
  if (isSeen(messageId, payloadType, srcMac, nowMs, bootCount)) {
    return true;
  }
  markSeen(messageId, payloadType, srcMac, nowMs, bootCount);
  return false;
}

bool SeenMessageCache::isSeen(uint32_t messageId, uint8_t payloadType, uint32_t nowMs) const {
  return isSeen(messageId, payloadType, nullptr, nowMs);
}

void SeenMessageCache::markSeen(uint32_t messageId, uint8_t payloadType, uint32_t nowMs) {
  markSeen(messageId, payloadType, nullptr, nowMs);
}

bool SeenMessageCache::checkAndMark(uint32_t messageId, uint8_t payloadType, uint32_t nowMs) {
  return checkAndMark(messageId, payloadType, nullptr, nowMs);
}
