#ifndef UM_CLUSTER_DIRECTORY_H
#define UM_CLUSTER_DIRECTORY_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"
#include "UMPacket.h"

struct UMClusterPeerEntry {
  bool     valid;
  uint8_t  peerMac[6];
  uint8_t  role;           // MeshRole (1=Coordinator, 2=WTW Gateway)
  uint8_t  loraBand;       // 0=ESP-NOW/MQTT only, 1=433 MHz HAM, 2=868 MHz ISM
  bool     loraWtwActive;
  bool     mqttConnected;
  bool     ham112Enabled;
  uint8_t  clientCount;
  char     nodeName[20];
  int16_t  rssi;
  uint32_t lastSeenMs;
  uint32_t beaconCount;
};

/**
 * @brief Tracks co-located Coordinators & LoRa Gateways participating in the same
 *        local 2.4 GHz ESP-NOW Cluster (matching clusterName). Enables transparent
 *        cross-band bridging (433 MHz <-> 868 MHz), same-band North/South relay,
 *        and ESP-NOW <-> Network MQTT Coordinator delivery.
 */
class ClusterDirectory {
  public:
    static const size_t CAPACITY = UM_MAX_CLUSTER_PEERS;

    ClusterDirectory();

    void clear();

    bool upsert(const UMClusterBeaconPayload& beacon, uint32_t nowMs, int16_t rssi = 0);
    void pruneStale(uint32_t nowMs, uint32_t maxAgeMs = UM_CLUSTER_PEER_STALE_MS);

    const UMClusterPeerEntry* find(const uint8_t peerMac[6]) const;
    size_t count() const { return _count; }
    const UMClusterPeerEntry* at(size_t index) const;

    bool hasBand(uint8_t loraBand) const;
    bool hasMqttCoordinator() const;
    bool hasLoRaGateway() const;

  private:
    UMClusterPeerEntry _entries[CAPACITY];
    size_t             _count;
};

#endif // UM_CLUSTER_DIRECTORY_H
