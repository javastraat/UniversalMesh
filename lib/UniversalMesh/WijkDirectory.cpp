#include "WijkDirectory.h"
#include <string.h>

WijkDirectory::WijkDirectory() : _count(0) {
  clear();
}

void WijkDirectory::clear() {
  memset(_entries, 0, sizeof(_entries));
  _count = 0;
}

size_t WijkDirectory::allocateSlot(uint32_t nowMs) {
  if (_count < CAPACITY) {
    return _count++;
  }
  size_t slot = 0;
  uint32_t oldestAge = 0;
  for (size_t i = 0; i < CAPACITY; i++) {
    uint32_t age = (uint32_t)(nowMs - _entries[i].lastSeenMs);
    if (age >= oldestAge) {
      oldestAge = age;
      slot = i;
    }
  }
  return slot;
}

bool WijkDirectory::upsert(const UMWijkBeaconPayload& beacon, uint32_t nowMs,
                           const uint8_t nextHopMac[6], int16_t rssi) {
  if (umMacIsZero(beacon.wijkMac) || umMacIsBroadcast(beacon.wijkMac)) return false;

  const uint8_t* effectiveNextHop = (nextHopMac && !umMacIsZero(nextHopMac) && !umMacIsBroadcast(nextHopMac))
                                      ? nextHopMac : beacon.wijkMac;
  uint8_t newHops = beacon.hops;
  if (newHops > UM_MAX_ROUTE_HOPS) newHops = UM_MAX_ROUTE_HOPS;

  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && umMacEqual(_entries[i].wijkMac, beacon.wijkMac)) {
      UMWijkEntry& e = _entries[i];
      bool sameNextHop = umMacEqual(e.nextHopMac, effectiveNextHop);
      bool stale = (uint32_t)(nowMs - e.lastSeenMs) >= ROUTE_STALE_MS;
      bool betterOrRefresh = (newHops < e.hops) || (newHops == e.hops && sameNextHop) || stale || (newHops <= 1);

      if (beacon.wijkName[0]) {
        strncpy(e.wijkName, beacon.wijkName, sizeof(e.wijkName) - 1);
        e.wijkName[sizeof(e.wijkName) - 1] = '\0';
      }
      if (beacon.latE7 != 0 || beacon.lonE7 != 0) {
        e.latE7 = beacon.latE7;
        e.lonE7 = beacon.lonE7;
      }
      e.role        = beacon.role;
      e.loraBand    = beacon.loraBand;
      e.clientCount = beacon.clientCount;
      e.responseCount++;

      if (betterOrRefresh) {
        umMacCopy(e.nextHopMac, effectiveNextHop);
        e.hops       = newHops;
        e.rssi       = rssi;
        e.lastSeenMs = nowMs;
      }
      return true;
    }
  }

  size_t slot = allocateSlot(nowMs);
  UMWijkEntry& e = _entries[slot];
  memset(&e, 0, sizeof(e));
  umMacCopy(e.wijkMac, beacon.wijkMac);
  umMacCopy(e.nextHopMac, effectiveNextHop);
  strncpy(e.wijkName, beacon.wijkName, sizeof(e.wijkName) - 1);
  e.latE7         = beacon.latE7;
  e.lonE7         = beacon.lonE7;
  e.role          = beacon.role;
  e.loraBand      = beacon.loraBand;
  e.hops          = newHops;
  e.clientCount   = beacon.clientCount;
  e.rssi          = rssi;
  e.lastSeenMs    = nowMs;
  e.responseCount = 1;
  e.valid         = true;
  return true;
}

bool WijkDirectory::upsertIndirectRoute(const uint8_t destWijkMac[6],
                                        const uint8_t viaWijkMac[6],
                                        uint8_t hops,
                                        const char* wijkName,
                                        uint32_t nowMs,
                                        int16_t rssi,
                                        uint8_t role) {
  if (!destWijkMac || !viaWijkMac) return false;
  if (umMacIsZero(destWijkMac) || umMacIsBroadcast(destWijkMac)) return false;
  if (umMacIsZero(viaWijkMac) || umMacIsBroadcast(viaWijkMac)) return false;
  if (hops == 0 || hops > UM_MAX_ROUTE_HOPS) return false;

  for (size_t i = 0; i < _count; i++) {
    if (_entries[i].valid && umMacEqual(_entries[i].wijkMac, destWijkMac)) {
      UMWijkEntry& e = _entries[i];
      bool sameNextHop = umMacEqual(e.nextHopMac, viaWijkMac);
      bool stale = (uint32_t)(nowMs - e.lastSeenMs) >= ROUTE_STALE_MS;

      if ((hops < e.hops) || (hops == e.hops && sameNextHop) || stale) {
        umMacCopy(e.nextHopMac, viaWijkMac);
        e.hops       = hops;
        e.rssi       = rssi;
        e.lastSeenMs = nowMs;
        e.responseCount++;
        if (wijkName && wijkName[0] && e.wijkName[0] == '\0') {
          strncpy(e.wijkName, wijkName, sizeof(e.wijkName) - 1);
          e.wijkName[sizeof(e.wijkName) - 1] = '\0';
        }
        // Fill in the role only if we still don't know it; never clobber a role
        // learned from the node's own direct beacon with a relayed one.
        if (role != MESH_NODE && e.role == MESH_NODE) e.role = role;
        return true;
      }
      return false; // Existing shorter & fresh route preserved
    }
  }

  size_t slot = allocateSlot(nowMs);
  UMWijkEntry& e = _entries[slot];
  memset(&e, 0, sizeof(e));
  umMacCopy(e.wijkMac, destWijkMac);
  umMacCopy(e.nextHopMac, viaWijkMac);
  if (wijkName && wijkName[0]) {
    strncpy(e.wijkName, wijkName, sizeof(e.wijkName) - 1);
  }
  // Role comes from the neighbor advertisement when the relay knew it; otherwise
  // unknown (MESH_NODE) until the node's own beacon arrives. Stamping
  // MESH_WTW_GATEWAY here made every multi-hop repeater show up as a gateway.
  e.role          = role;
  e.hops          = hops;
  e.rssi          = rssi;
  e.lastSeenMs    = nowMs;
  e.responseCount = 1;
  e.valid         = true;
  return true;
}

bool WijkDirectory::resolveNextHop(const uint8_t targetWijkMac[6],
                                   uint8_t outNextHopMac[6],
                                   uint8_t* outHops) const {
  const UMWijkEntry* e = find(targetWijkMac);
  if (!e || umMacIsZero(e->nextHopMac)) return false;
  if (outNextHopMac) umMacCopy(outNextHopMac, e->nextHopMac);
  if (outHops) *outHops = e->hops;
  return true;
}

uint8_t WijkDirectory::fillNeighborAds(UMWijkNeighborAdv outAds[UM_BEACON_MAX_NEIGHBORS],
                                       const uint8_t excludeMac[6],
                                       uint8_t maxAdvertisedHops,
                                       uint8_t outRoles[UM_BEACON_MAX_NEIGHBORS]) const {
  if (!outAds) return 0;
  uint8_t count = 0;

  // Export lowest-hop neighbors first (1-hop direct neighbors, then 2-hop neighbors)
  for (uint8_t targetHop = 1; targetHop <= maxAdvertisedHops && count < UM_BEACON_MAX_NEIGHBORS; targetHop++) {
    for (size_t i = 0; i < _count && count < UM_BEACON_MAX_NEIGHBORS; i++) {
      const UMWijkEntry& e = _entries[i];
      if (!e.valid || e.hops != targetHop) continue;
      if (excludeMac && !umMacIsZero(excludeMac) && umMacEqual(e.wijkMac, excludeMac)) continue;

      memset(&outAds[count], 0, sizeof(UMWijkNeighborAdv));
      umMacCopy(outAds[count].wijkMac, e.wijkMac);
      outAds[count].hops = e.hops;
      strncpy(outAds[count].wijkName, e.wijkName, sizeof(outAds[count].wijkName) - 1);
      if (outRoles) outRoles[count] = e.role;   // carry the neighbor's role so route-learned nodes show it
      count++;
    }
  }
  return count;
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

void WijkDirectory::countByRole(size_t* wijks, size_t* repeaters) const {
  size_t w = 0, r = 0;
  for (size_t i = 0; i < _count; i++) {
    if (!_entries[i].valid) continue;
    if (_entries[i].role == MESH_WTW_REPEATER) r++;
    else w++;
  }
  if (wijks) *wijks = w;
  if (repeaters) *repeaters = r;
}

const UMWijkEntry* WijkDirectory::at(size_t index) const {
  if (index >= _count || !_entries[index].valid) return nullptr;
  return &_entries[index];
}
