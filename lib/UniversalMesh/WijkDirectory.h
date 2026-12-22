#ifndef UM_WIJK_DIRECTORY_H
#define UM_WIJK_DIRECTORY_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"
#include "UMPacket.h"

struct UMWijkEntry {
  uint8_t  wijkMac[6];    // Destination Wijk Coordinator MAC = canonical Wijk ID / Prefix
  uint8_t  nextHopMac[6]; // Immediate next-hop Wijk MAC (= wijkMac for 1-hop direct)
  char     wijkName[20];  // Optional friendly name
  int32_t  latE7;
  int32_t  lonE7;
  uint8_t  role;
  uint8_t  loraBand;
  uint8_t  hops;          // 0 = local ESP-NOW, 1 = direct LoRa, 2..3 = multi-hop via nextHopMac
  uint8_t  clientCount;
  int16_t  rssi;
  uint32_t lastSeenMs;
  uint32_t responseCount;
  bool     valid;

  float latitude() const  { return (float)latE7 / 1e7f; }
  float longitude() const { return (float)lonE7 / 1e7f; }
};

/**
 * @brief Distance-Vector Wijk routing & discovery table keyed by Coordinator MAC.
 *        Tracks direct (1-hop) neighbors AND indirect (2-hop / 3-hop) Wijks learned
 *        via neighbor advertisements inside Wijk Discovery beacons.
 */
class WijkDirectory {
  public:
    static const size_t   CAPACITY = UM_MAX_KNOWN_WIJKS;
    static const uint32_t ROUTE_STALE_MS = 720000UL; // 12 minutes (> 2 discovery intervals)

    WijkDirectory();

    bool upsert(const UMWijkBeaconPayload& beacon, uint32_t nowMs,
                const uint8_t nextHopMac[6] = nullptr, int16_t rssi = 0);

    bool upsertIndirectRoute(const uint8_t destWijkMac[6],
                             const uint8_t viaWijkMac[6],
                             uint8_t hops,
                             const char* wijkName,
                             uint32_t nowMs,
                             int16_t rssi = 0,
                             uint8_t role = MESH_NODE);

    bool resolveNextHop(const uint8_t targetWijkMac[6],
                        uint8_t outNextHopMac[6],
                        uint8_t* outHops = nullptr) const;

    uint8_t fillNeighborAds(UMWijkNeighborAdv outAds[UM_BEACON_MAX_NEIGHBORS],
                            const uint8_t excludeMac[6] = nullptr,
                            uint8_t maxAdvertisedHops = 2,
                            uint8_t outRoles[UM_BEACON_MAX_NEIGHBORS] = nullptr) const;

    const UMWijkEntry* find(const uint8_t wijkMac[6]) const;
    const UMWijkEntry* at(size_t index) const;

    size_t count() const { return _count; }
    // Valid entries split by role: WTW repeaters apart from the Wijks with clients (either pointer may be null)
    void countByRole(size_t* wijks, size_t* repeaters) const;
    void clear();

  private:
    UMWijkEntry _entries[CAPACITY];
    size_t      _count;

    size_t allocateSlot(uint32_t nowMs);
};

#endif // UM_WIJK_DIRECTORY_H
