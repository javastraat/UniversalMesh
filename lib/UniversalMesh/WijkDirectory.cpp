#include "WijkDirectory.h"
#include <string.h>

WijkDirectory::WijkDirectory() : _count(0) {
  clear();
}

void WijkDirectory::clear() {
  memset(_entries, 0, sizeof(_entries));
  _count = 0;
}

bool WijkDirectory::upsert(const UMWijkBeaconPayload& beacon, uint32_t nowMs) {
  if (umMacIsZero(beacon.wijkMac) || umMacIsBroadcast(beacon.wijkMac)) return false;

  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && umMacEqual(_entries[i].wijkMac, beacon.wijkMac)) {
      if (beacon.wijkName[0]) {
        strncpy(_entries[i].wijkName, beacon.wijkName, sizeof(_entries[i].wijkName) - 1);
        _entries[i].wijkName[sizeof(_entries[i].wijkName) - 1] = '\0';
      }
      _entries[i].latE7       = beacon.latE7;
      _entries[i].lonE7       = beacon.lonE7;
      _entries[i].role        = beacon.role;
      _entries[i].loraBand    = beacon.loraBand;
      _entries[i].hops        = beacon.hops;
      _entries[i].clientCount = beacon.clientCount;
      _entries[i].lastSeenMs  = nowMs;
      _entries[i].responseCount++;
      return true;
    }
  }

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

  UMWijkEntry& e = _entries[slot];
  memset(&e, 0, sizeof(e));
  umMacCopy(e.wijkMac, beacon.wijkMac);
  strncpy(e.wijkName, beacon.wijkName, sizeof(e.wijkName) - 1);
  e.latE7         = beacon.latE7;
  e.lonE7         = beacon.lonE7;
  e.role          = beacon.role;
  e.loraBand      = beacon.loraBand;
  e.hops          = beacon.hops;
  e.clientCount   = beacon.clientCount;
  e.lastSeenMs    = nowMs;
  e.responseCount = 1;
  e.valid         = true;
  return true;
}

const UMWijkEntry* WijkDirectory::find(const uint8_t wijkMac[6]) const {
  if (!wijkMac) return nullptr;
  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && umMacEqual(_entries[i].wijkMac, wijkMac)) {
      return &_entries[i];
    }
  }
  return nullptr;
}

const UMWijkEntry* WijkDirectory::at(size_t index) const {
  if (index >= _count || !_entries[index].valid) return nullptr;
  return &_entries[index];
}
