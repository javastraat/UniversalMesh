#include "ClientDirectory.h"
#include <string.h>

ClientDirectory::ClientDirectory() : _count(0) {
  clear();
}

void ClientDirectory::clear() {
  memset(_entries, 0, sizeof(_entries));
  _count = 0;
}

bool ClientDirectory::upsert(const uint8_t clientMac[6], const char* nodeName, uint32_t nowMs,
                             const uint8_t viaWijkMac[6], bool isRoaming) {
  if (umMacIsZero(clientMac) || umMacIsBroadcast(clientMac)) return false;

  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && umMacEqual(_entries[i].clientMac, clientMac)) {
      if (nodeName && nodeName[0]) {
        strncpy(_entries[i].nodeName, nodeName, sizeof(_entries[i].nodeName) - 1);
        _entries[i].nodeName[sizeof(_entries[i].nodeName) - 1] = '\0';
      }
      _entries[i].isRoaming = isRoaming;
      if (isRoaming && viaWijkMac) {
        umMacCopy(_entries[i].viaWijkMac, viaWijkMac);
      } else {
        umMacSetZero(_entries[i].viaWijkMac);
      }
      _entries[i].lastSeenMs = nowMs;
      _entries[i].msgCount++;
      return true;
    }
  }

  // Evict least-recently-seen client if already at capacity (25)
  size_t slot = _count;
  if (_count >= CAPACITY) {
    slot = 0;
    uint32_t oldestAge = 0;
    for (size_t i = 0; i < CAPACITY; i++) {
      uint32_t age = (uint32_t)(nowMs - _entries[i].lastSeenMs);
      if (age >= oldestAge) {
        oldestAge = age;
        slot = i;
      }
    }
  } else {
    _count++;
  }

  UMClientEntry& e = _entries[slot];
  memset(&e, 0, sizeof(e));
  umMacCopy(e.clientMac, clientMac);
  e.isRoaming = isRoaming;
  if (isRoaming && viaWijkMac) {
    umMacCopy(e.viaWijkMac, viaWijkMac);
  }
  if (nodeName && nodeName[0]) {
    strncpy(e.nodeName, nodeName, sizeof(e.nodeName) - 1);
  }
  e.lastSeenMs = nowMs;
  e.msgCount   = 1;
  e.valid      = true;
  return true;
}

bool ClientDirectory::recordOtaStatus(const uint8_t clientMac[6], uint8_t otaState,
                                      const char* hwTarget, const char* fwVersion,
                                      const char* detail, uint32_t nowMs) {
  if (umMacIsZero(clientMac) || umMacIsBroadcast(clientMac)) return false;
  if (!find(clientMac)) {
    upsert(clientMac, nullptr, nowMs);
  }
  for (size_t i = 0; i < _count; i++) {
    UMClientEntry& e = _entries[i];
    if (!e.valid || !umMacEqual(e.clientMac, clientMac)) continue;
    e.otaState = otaState;
    e.hasOtaInfo = true;
    e.lastSeenMs = nowMs;
    if (hwTarget && hwTarget[0]) {
      strncpy(e.hwTarget, hwTarget, sizeof(e.hwTarget) - 1);
      e.hwTarget[sizeof(e.hwTarget) - 1] = '\0';
    }
    if (fwVersion && fwVersion[0]) {
      strncpy(e.fwVersion, fwVersion, sizeof(e.fwVersion) - 1);
      e.fwVersion[sizeof(e.fwVersion) - 1] = '\0';
    }
    if (detail) {
      strncpy(e.otaDetail, detail, sizeof(e.otaDetail) - 1);
      e.otaDetail[sizeof(e.otaDetail) - 1] = '\0';
    }
    return true;
  }
  return false;
}

const UMClientEntry* ClientDirectory::find(const uint8_t clientMac[6]) const {
  if (!clientMac) return nullptr;
  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && umMacEqual(_entries[i].clientMac, clientMac)) {
      return &_entries[i];
    }
  }
  return nullptr;
}

const UMClientEntry* ClientDirectory::at(size_t index) const {
  if (index >= _count || !_entries[index].valid) return nullptr;
  return &_entries[index];
}

bool ClientDirectory::isLocalClient(const uint8_t clientMac[6]) const {
  const UMClientEntry* e = find(clientMac);
  return e != nullptr && !e->isRoaming;
}

bool ClientDirectory::allowRoamingTx(const uint8_t clientMac[6], uint32_t nowMs,
                                     uint32_t minIntervalMs, uint8_t maxPerMin) {
  if (!clientMac) return false;
  for (size_t i = 0; i < _count; i++) {
    UMClientEntry& e = _entries[i];
    if (!e.valid || !umMacEqual(e.clientMac, clientMac)) continue;
    if (e.isRoaming) return false; // Only locally registered clients may initiate roaming uplinks here

    if (e.lastRoamTxMs != 0 && (uint32_t)(nowMs - e.lastRoamTxMs) < minIntervalMs) {
      return false;
    }
    if (e.roamWindowStartMs == 0 || (uint32_t)(nowMs - e.roamWindowStartMs) >= 60000UL) {
      e.roamWindowStartMs = nowMs;
      e.roamWindowCount = 0;
    }
    if (e.roamWindowCount >= maxPerMin) {
      return false;
    }
    e.lastRoamTxMs = nowMs;
    e.roamWindowCount++;
    e.lastSeenMs = nowMs;
    e.msgCount++;
    return true;
  }
  return false;
}
