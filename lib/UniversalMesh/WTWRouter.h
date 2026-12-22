#ifndef UM_WTW_ROUTER_H
#define UM_WTW_ROUTER_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"
#include "UMPacket.h"
#include "UMConfig.h"
#include "UMCrypto.h"
#include "SeenMessageCache.h"
#include "EmergencyGuard.h"
#include "PriorityPacketQueue.h"
#include "WijkDirectory.h"
#include "ClusterDirectory.h"

class DutyCycleTracker {
  public:
    static const uint32_t WINDOW_MS = 3600000UL;
    static const size_t   MAX_RECORDS = 256;

    explicit DutyCycleTracker(float limitPercent = UM_LORA_DUTY_CYCLE_PERCENT);

    void setLimitPercent(float limitPercent);
    float getLimitPercent() const { return _limitPercent; }
    uint32_t getHourlyBudgetMs() const;

    bool canTransmit(uint32_t nowMs, uint32_t estimatedAirtimeMs, bool isEmergency = false) const;
    void recordTransmission(uint32_t nowMs, uint32_t airtimeMs);
    uint32_t usedMsInWindow(uint32_t nowMs) const;
    uint32_t remainingMsInWindow(uint32_t nowMs) const;
    void clear();

    static uint32_t estimateAirtimeMs(size_t payloadBytes, uint8_t sf = 9, float bwKhz = 125.0f);

  private:
    struct Record {
      uint32_t timestampMs;
      uint32_t airtimeMs;
      bool     valid;
    };

    Record _records[MAX_RECORDS];
    size_t _writeIdx;
    float  _limitPercent;
};

/**
 * @brief Wijk-to-Wijk (WTW) gateway routing policy with MAC-based telephone-style
 *        prefix routing, loop prevention, 868 MHz duty-cycle enforcement, and
 *        433 MHz HAM_MODE security filtering.
 */
class WTWRouter {
  public:
    struct Stats {
      uint32_t forwardedToLoRa;
      uint32_t relayedLoRa;
      uint32_t injectedToMesh;
      uint32_t clusterBridged;
      uint32_t droppedLoopOrDup;
      uint32_t droppedPolicy;
      uint32_t droppedNotNextHop;
      uint32_t droppedDutyCycle;
      uint32_t droppedHopLimit;
    };

    WTWRouter();

    void begin(const UMNodeConfig& cfg, const uint8_t localWijkMac[6],
               const UMCryptoChannel& activeChannel,
               const WijkDirectory* wijkDir = nullptr,
               const ClusterDirectory* clusterDir = nullptr);
    void setWijkDirectory(const WijkDirectory* wijkDir) { _wijkDir = wijkDir; }
    void setClusterDirectory(const ClusterDirectory* clusterDir) { _clusterDir = clusterDir; }

    bool routeLocalToLoRa(const MeshPacketV2& pkt, uint32_t nowMs,
                          bool forceEscalation = false, bool isRoamingOpaque = false);
    bool routeLoRaToLocal(const MeshPacketV2& pkt, uint32_t nowMs, bool rxFromHam = false);

    PriorityPacketQueue& loraTxQueue() { return _loraTxQueue; }
    PriorityPacketQueue& meshInjectQueue() { return _meshInjectQueue; }
    DutyCycleTracker& dutyCycle() { return _dutyTracker; }
    const DutyCycleTracker& dutyCycle() const { return _dutyTracker; }
    const Stats& stats() const { return _stats; }
    const UMNodeConfig& config() const { return _cfg; }
    const uint8_t* localWijkMac() const { return _localWijkMac; }

  private:
    UMNodeConfig         _cfg;
    uint8_t              _localWijkMac[6];
    UMCryptoChannel      _activeChannel;
    UMCryptoChannel      _public1;
    UMCryptoChannel      _emergency112;
    const WijkDirectory*    _wijkDir;
    const ClusterDirectory* _clusterDir;
    SeenMessageCache        _seenCache;
    EmergencyGuard          _emergGuard;
    PriorityPacketQueue     _loraTxQueue;
    PriorityPacketQueue _meshInjectQueue;
    DutyCycleTracker    _dutyTracker;
    Stats               _stats;
};

#endif // UM_WTW_ROUTER_H
