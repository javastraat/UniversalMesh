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

bool SeenMessageCache::isSeen(uint32_t messageId, uint8_t payloadType, uint32_t nowMs) const {
  for (size_t i = 0; i < CAPACITY; i++) {
    const Entry& e = _entries[i];
    if (e.valid && e.messageId == messageId && e.payloadType == payloadType) {
      if (!isExpired(e, nowMs)) {
        return true;
      }
    }
  }
  return false;
}

void SeenMessageCache::markSeen(uint32_t messageId, uint8_t payloadType, uint32_t nowMs) {
  // Refresh timestamp if already present
  for (size_t i = 0; i < CAPACITY; i++) {
    if (_entries[i].valid &&
        _entries[i].messageId == messageId &&
        _entries[i].payloadType == payloadType) {
      _entries[i].timestampMs = nowMs;
      return;
    }
  }

  _entries[_writeIdx].messageId   = messageId;
  _entries[_writeIdx].payloadType = payloadType;
  _entries[_writeIdx].timestampMs = nowMs;
  _entries[_writeIdx].valid       = true;

  _writeIdx = (_writeIdx + 1) % CAPACITY;
  if (_count < CAPACITY) {
    _count++;
  }
}

bool SeenMessageCache::checkAndMark(uint32_t messageId, uint8_t payloadType, uint32_t nowMs) {
  if (isSeen(messageId, payloadType, nowMs)) {
    return true;
  }
  markSeen(messageId, payloadType, nowMs);
  return false;
}
