#include "ClientDirectory.h"
#include <string.h>

ClientDirectory::ClientDirectory() : _count(0) {
  clear();
}

void ClientDirectory::clear() {
  memset(_entries, 0, sizeof(_entries));
  _count = 0;
}

bool ClientDirectory::upsert(const uint8_t clientMac[6], const char* nodeName, uint32_t nowMs) {
  if (umMacIsZero(clientMac) || umMacIsBroadcast(clientMac)) return false;

  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && umMacEqual(_entries[i].clientMac, clientMac)) {
      if (nodeName && nodeName[0]) {
        strncpy(_entries[i].nodeName, nodeName, sizeof(_entries[i].nodeName) - 1);
        _entries[i].nodeName[sizeof(_entries[i].nodeName) - 1] = '\0';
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
  if (nodeName && nodeName[0]) {
    strncpy(e.nodeName, nodeName, sizeof(e.nodeName) - 1);
  }
  e.lastSeenMs = nowMs;
  e.msgCount   = 1;
  e.valid      = true;
  return true;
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
