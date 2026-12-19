#include "EmergencyGuard.h"
#include <string.h>

namespace {
  bool macEq(const uint8_t a[6], const uint8_t b[6]) {
    if (!b) {
      for (int i = 0; i < 6; i++) if (a[i] != 0) return false;
      return true;
    }
    return memcmp(a, b, 6) == 0;
  }
}

EmergencyGuard::EmergencyGuard(uint32_t dedupWindowMs, uint32_t senderCooldownMs, uint8_t maxPerMin)
  : _writeIdx(0),
    _globalIdx(0),
    _dedupWindowMs(dedupWindowMs),
    _senderCooldownMs(senderCooldownMs),
    _maxPerMin(maxPerMin) {
  clear();
}

void EmergencyGuard::clear() {
  memset(_entries, 0, sizeof(_entries));
  memset(_globalTimes, 0, sizeof(_globalTimes));
  _writeIdx = 0;
  _globalIdx = 0;
}

void EmergencyGuard::setLimits(uint32_t dedupWindowMs, uint32_t senderCooldownMs, uint8_t maxPerMin) {
  _dedupWindowMs = dedupWindowMs;
  _senderCooldownMs = senderCooldownMs;
  _maxPerMin = maxPerMin;
}

uint32_t EmergencyGuard::hashContent(const uint8_t* data, size_t len) {
  // FNV-1a 32-bit hash (fast, zero-allocation, deterministic across ESP32/nRF52/native)
  uint32_t h = 2166136261UL;
  if (data) {
    for (size_t i = 0; i < len; i++) {
      h ^= data[i];
      h *= 16777619UL;
    }
  }
  return h;
}

bool EmergencyGuard::checkAndRecord(const uint8_t srcMac[6], const uint8_t* content, size_t contentLen, uint32_t nowMs) {
  bool checkHash = (content != nullptr && contentLen > 0);
  uint32_t cHash = checkHash ? hashContent(content, contentLen) : 0;

  // 1. Check global sliding 60-second flood cap across all senders
  if (_maxPerMin > 0) {
    uint8_t recentGlobal = 0;
    for (size_t i = 0; i < GLOBAL_SLOTS; i++) {
      if (_globalTimes[i].valid && (uint32_t)(nowMs - _globalTimes[i].timestampMs) < 60000UL) {
        recentGlobal++;
      }
    }
    if (recentGlobal >= _maxPerMin) {
      return false;
    }
  }

  // 2. Check per-sender identical-content dedup (60s) & per-sender burst cooldown (10s)
  for (size_t i = 0; i < CONTENT_SLOTS; i++) {
    if (!_entries[i].valid) continue;
    if (!macEq(_entries[i].srcMac, srcMac)) continue;

    uint32_t age = (uint32_t)(nowMs - _entries[i].timestampMs);
    if (_dedupWindowMs > 0 && checkHash && _entries[i].hasContentHash &&
        _entries[i].contentHash == cHash && age < _dedupWindowMs) {
      return false; // Duplicate 112 content from same sender -> suppress!
    }
    if (_senderCooldownMs > 0 && age < _senderCooldownMs) {
      return false; // Per-sender 112 burst cooldown -> suppress!
    }
  }

  // Record accepted 112 event
  ContentEntry& e = _entries[_writeIdx];
  if (srcMac) memcpy(e.srcMac, srcMac, 6);
  else memset(e.srcMac, 0, 6);
  e.contentHash = cHash;
  e.hasContentHash = checkHash;
  e.timestampMs = nowMs;
  e.valid = true;
  _writeIdx = (_writeIdx + 1) % CONTENT_SLOTS;

  _globalTimes[_globalIdx].timestampMs = nowMs;
  _globalTimes[_globalIdx].valid = true;
  _globalIdx = (_globalIdx + 1) % GLOBAL_SLOTS;
  return true;
}
