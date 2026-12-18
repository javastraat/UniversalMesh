#include "ClusterDirectory.h"
#include <string.h>

ClusterDirectory::ClusterDirectory() : _count(0) {
  clear();
}

void ClusterDirectory::clear() {
  memset(_entries, 0, sizeof(_entries));
  _count = 0;
}

bool ClusterDirectory::upsert(const UMClusterBeaconPayload& beacon, uint32_t nowMs, int16_t rssi) {
  if (umMacIsZero(beacon.peerMac) || umMacIsBroadcast(beacon.peerMac)) {
    return false;
  }

  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && umMacEqual(_entries[i].peerMac, beacon.peerMac)) {
      _entries[i].role          = beacon.role;
      _entries[i].loraBand      = beacon.loraBand;
      _entries[i].loraWtwActive = (beacon.flags & UM_CLUSTER_FLAG_LORA_ACTIVE) != 0;
      _entries[i].mqttConnected = (beacon.flags & UM_CLUSTER_FLAG_MQTT_ONLINE) != 0;
      _entries[i].ham112Enabled = (beacon.flags & UM_CLUSTER_FLAG_HAM_112) != 0;
      _entries[i].clientCount   = beacon.clientCount;
      _entries[i].rssi          = rssi;
      _entries[i].lastSeenMs    = nowMs;
      _entries[i].beaconCount++;
      if (beacon.nodeName[0] != '\0') {
        strncpy(_entries[i].nodeName, beacon.nodeName, sizeof(_entries[i].nodeName) - 1);
        _entries[i].nodeName[sizeof(_entries[i].nodeName) - 1] = '\0';
      }
      return true;
    }
  }

  size_t slot = _count;
  if (_count >= CAPACITY) {
    slot = 0;
    uint32_t oldestAge = (uint32_t)(nowMs - _entries[0].lastSeenMs);
    for (size_t i = 1; i < CAPACITY; i++) {
      uint32_t age = (uint32_t)(nowMs - _entries[i].lastSeenMs);
      if (age > oldestAge) {
        oldestAge = age;
        slot = i;
      }
    }
  } else {
    _count++;
  }

  UMClusterPeerEntry& e = _entries[slot];
  memset(&e, 0, sizeof(e));
  e.valid         = true;
  umMacCopy(e.peerMac, beacon.peerMac);
  e.role          = beacon.role;
  e.loraBand      = beacon.loraBand;
  e.loraWtwActive = (beacon.flags & UM_CLUSTER_FLAG_LORA_ACTIVE) != 0;
  e.mqttConnected = (beacon.flags & UM_CLUSTER_FLAG_MQTT_ONLINE) != 0;
  e.ham112Enabled = (beacon.flags & UM_CLUSTER_FLAG_HAM_112) != 0;
  e.clientCount   = beacon.clientCount;
  strncpy(e.nodeName, beacon.nodeName, sizeof(e.nodeName) - 1);
  e.nodeName[sizeof(e.nodeName) - 1] = '\0';
  e.rssi          = rssi;
  e.lastSeenMs    = nowMs;
  e.beaconCount   = 1;
  return true;
}

void ClusterDirectory::pruneStale(uint32_t nowMs, uint32_t maxAgeMs) {
  if (maxAgeMs == 0 || _count == 0) return;
  size_t writeIdx = 0;
  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && (uint32_t)(nowMs - _entries[i].lastSeenMs) <= maxAgeMs) {
      if (writeIdx != i) {
        _entries[writeIdx] = _entries[i];
      }
      writeIdx++;
    }
  }
  for (size_t i = writeIdx; i < _count; i++) {
    memset(&_entries[i], 0, sizeof(_entries[i]));
  }
  _count = writeIdx;
}

const UMClusterPeerEntry* ClusterDirectory::find(const uint8_t peerMac[6]) const {
  if (!peerMac) return nullptr;
  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && umMacEqual(_entries[i].peerMac, peerMac)) {
      return &_entries[i];
    }
  }
  return nullptr;
}

const UMClusterPeerEntry* ClusterDirectory::at(size_t index) const {
  if (index >= _count || !_entries[index].valid) return nullptr;
  return &_entries[index];
}

bool ClusterDirectory::hasBand(uint8_t loraBand) const {
  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && _entries[i].loraWtwActive && _entries[i].loraBand == loraBand) {
      return true;
    }
  }
  return false;
}

bool ClusterDirectory::hasMqttCoordinator() const {
  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && _entries[i].mqttConnected) {
      return true;
    }
  }
  return false;
}

bool ClusterDirectory::hasLoRaGateway() const {
  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && _entries[i].loraWtwActive && _entries[i].loraBand != 0) {
      return true;
    }
  }
  return false;
}
