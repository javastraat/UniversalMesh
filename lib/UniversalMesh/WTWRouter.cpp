#include "WTWRouter.h"
#include "LoRaTransport.h"   // UM_LORA_SF / UM_LORA_BW_KHZ when the LoRa plugin is built
#include <math.h>
#include <string.h>

// Duty-cycle estimates with the radio's real settings (the defaults are SF9 / 125 kHz)
#if defined(UM_LORA_SF) && defined(UM_LORA_BW_KHZ)
  #define UM_ROUTER_AIRTIME_MS(len) DutyCycleTracker::estimateAirtimeMs((len), UM_LORA_SF, UM_LORA_BW_KHZ)
#else
  #define UM_ROUTER_AIRTIME_MS(len) DutyCycleTracker::estimateAirtimeMs((len))
#endif

// ============================================================================
// DutyCycleTracker
// ============================================================================

DutyCycleTracker::DutyCycleTracker(float limitPercent)
  : _writeIdx(0), _limitPercent(limitPercent) {
  clear();
}

void DutyCycleTracker::setLimitPercent(float limitPercent) {
  if (limitPercent < 0.1f) limitPercent = 0.1f;
  if (limitPercent > 100.0f) limitPercent = 100.0f;
  _limitPercent = limitPercent;
}

uint32_t DutyCycleTracker::getHourlyBudgetMs() const {
  return (uint32_t)((float)WINDOW_MS * (_limitPercent / 100.0f));
}

void DutyCycleTracker::clear() {
  memset(_records, 0, sizeof(_records));
  _writeIdx = 0;
}

uint32_t DutyCycleTracker::usedMsInWindow(uint32_t nowMs) const {
  uint32_t total = 0;
  for (size_t i = 0; i < MAX_RECORDS; i++) {
    if (_records[i].valid) {
      uint32_t age = (uint32_t)(nowMs - _records[i].timestampMs);
      if (age < WINDOW_MS) {
        total += _records[i].airtimeMs;
      }
    }
  }
  return total;
}

uint32_t DutyCycleTracker::remainingMsInWindow(uint32_t nowMs) const {
  uint32_t budget = getHourlyBudgetMs();
  uint32_t used = usedMsInWindow(nowMs);
  return (used >= budget) ? 0 : (budget - used);
}

bool DutyCycleTracker::canTransmit(uint32_t nowMs, uint32_t estimatedAirtimeMs, bool isEmergency) const {
  uint32_t budget = getHourlyBudgetMs();
  if (isEmergency) {
    budget *= 2U;
  }
  uint32_t used = usedMsInWindow(nowMs);
  return (used + estimatedAirtimeMs) <= budget;
}

void DutyCycleTracker::recordTransmission(uint32_t nowMs, uint32_t airtimeMs) {
  _records[_writeIdx].timestampMs = nowMs;
  _records[_writeIdx].airtimeMs   = airtimeMs;
  _records[_writeIdx].valid       = true;
  _writeIdx = (_writeIdx + 1) % MAX_RECORDS;
}

uint32_t DutyCycleTracker::estimateAirtimeMs(size_t payloadBytes, uint8_t sf, float bwKhz) {
  if (sf < 7) sf = 7;
  if (sf > 12) sf = 12;
  if (bwKhz <= 0.0f) bwKhz = 125.0f;

  float tSymMs = (float)(1UL << sf) / bwKhz;
  float tPreambleMs = (8.0f + 4.25f) * tSymMs;

  int de = (tSymMs > 16.0f) ? 1 : 0;
  float num = 8.0f * (float)payloadBytes - 4.0f * (float)sf + 28.0f + 16.0f;
  float den = 4.0f * (float)(sf - 2 * de);
  float payloadSymb = 8.0f;
  if (num > 0.0f && den > 0.0f) {
    float blocks = ceilf(num / den);
    payloadSymb += blocks * 5.0f;
  }
  float totalMs = tPreambleMs + payloadSymb * tSymMs;
  return (uint32_t)ceilf(totalMs);
}

// ============================================================================
// WTWRouter (Telephone-Style MAC Prefix Routing)
// ============================================================================

WTWRouter::WTWRouter() : _wijkDir(nullptr), _clusterDir(nullptr) {
  UMConfig::loadDefaults(_cfg);
  umMacSetZero(_localWijkMac);
  _public1 = UMCrypto::createPublic1Channel();
  _emergency112 = UMCrypto::createEmergency112Channel();
  _activeChannel = _public1;
  memset(&_stats, 0, sizeof(_stats));
}

void WTWRouter::begin(const UMNodeConfig& cfg, const uint8_t localWijkMac[6],
                      const UMCryptoChannel& activeChannel,
                      const WijkDirectory* wijkDir,
                      const ClusterDirectory* clusterDir) {
  _cfg = cfg;
  UMConfig::sanitize(_cfg);
  umMacCopy(_localWijkMac, localWijkMac);
  _activeChannel = activeChannel;
  _wijkDir = wijkDir;
  _clusterDir = clusterDir;
  _public1 = UMCrypto::createPublic1Channel();
  _emergency112 = UMCrypto::createEmergency112Channel();
  _seenCache.clear();
  _emergGuard.clear();
  _loraTxQueue.clear();
  _meshInjectQueue.clear();
  _dutyTracker.clear();
  memset(&_stats, 0, sizeof(_stats));
}

bool WTWRouter::routeLocalToLoRa(const MeshPacketV2& pkt, uint32_t nowMs, bool forceEscalation) {
  if (umGetVersion(pkt.versionFlags) != UM_PROTOCOL_VERSION_V2) {
    _stats.droppedPolicy++;
    return false;
  }

  if (_seenCache.isSeen(pkt.messageId, pkt.payloadType, pkt.srcMac, nowMs, pkt.bootCount)) {
    _stats.droppedLoopOrDup++;
    return false;
  }

  if (!umCanRelayLoRa(&pkt)) {
    _stats.droppedHopLimit++;
    return false;
  }

  bool isEmergency = umHasFlag(&pkt, UM_FLAG_PRIORITY_EMERGENCY) ||
                     (pkt.channelHash == _emergency112.channelHash);
  bool hasRemotePrefix = !umMacIsZero(pkt.targetWijkMac) &&
                         !umMacEqual(pkt.targetWijkMac, _localWijkMac);
  bool isRoutable = isEmergency || hasRemotePrefix || forceEscalation || umHasFlag(&pkt, UM_FLAG_WTW_ROUTABLE);

  // Local-only calls (no Wijk prefix = 00:00:00:00:00:00 and not forced/emergency) stay local on ESP-NOW!
  if (!isEmergency && !forceEscalation && umMacIsZero(pkt.targetWijkMac)) {
    _stats.droppedPolicy++;
    return false;
  }
  if (!isEmergency && !forceEscalation && umMacEqual(pkt.targetWijkMac, _localWijkMac)) {
    _stats.droppedPolicy++;
    return false;
  }

  // Cluster Mode: if targetWijkMac is a co-located ESP-NOW cluster peer, keep it on ESP-NOW!
  bool clusterActive = _cfg.clusterMode && (_clusterDir != nullptr);
  if (clusterActive && !isEmergency && !forceEscalation &&
      !umMacIsBroadcast(pkt.targetWijkMac) &&
      _clusterDir->find(pkt.targetWijkMac) != nullptr) {
    _stats.droppedPolicy++;
    return false;
  }

  MeshPacketV2 outPkt = pkt;
  if (isEmergency) {
    umSetFlag(&outPkt, UM_FLAG_PRIORITY_EMERGENCY);
    umSetFlag(&outPkt, UM_FLAG_WTW_ROUTABLE);
    umMacSetBroadcast(outPkt.targetWijkMac);  // 112 ALWAYS broadcasts to all Wijks
    umMacSetBroadcast(outPkt.nextHopWijkMac); // All Wijks relay 112
  } else if (forceEscalation || hasRemotePrefix) {
    umSetFlag(&outPkt, UM_FLAG_WTW_ROUTABLE);
    // Low-traffic interactive queries (status page, admin) flood instead of taking the single
    // directed next hop: they are rare and rate-limited, so the extra airtime is cheap, and it
    // means a dropped relay at one node no longer silently kills the whole round trip - any Wijk
    // that can hear the target directly (even one not on the "known" route) delivers it anyway.
    bool isInteractiveQuery = outPkt.payloadType == UM_PAYLOAD_WIJK_PAGE_REQ ||
                              outPkt.payloadType == UM_PAYLOAD_WIJK_PAGE_RESP ||
                              outPkt.payloadType == UM_PAYLOAD_WIJK_ADMIN;
    // Distance-Vector next-hop lookup:
    // - Direct 1-hop Wijk -> nextHop = targetWijkMac (direct delivery)
    // - Known 2..3-hop Wijk -> nextHop = route.nextHopMac (directed forwarding)
    // - Cluster peer owns the route (e.g. other LoRa band) -> let that cluster peer transmit!
    // - Unknown Wijk / Broadcast / interactive query -> nextHop = FF:FF:FF:FF:FF:FF (controlled flood)
    uint8_t resolvedNextHop[6];
    if (!isInteractiveQuery && !umMacIsBroadcast(outPkt.targetWijkMac) &&
        _wijkDir && _wijkDir->resolveNextHop(outPkt.targetWijkMac, resolvedNextHop)) {
      if (clusterActive && _clusterDir->find(resolvedNextHop) != nullptr) {
        _stats.droppedNotNextHop++;
        return false;
      }
      umMacCopy(outPkt.nextHopWijkMac, resolvedNextHop);
    } else {
      umMacSetBroadcast(outPkt.nextHopWijkMac);
    }
  }

  bool hamMode = (_cfg.loraBand == 1);
  if (hamMode) {
    // 433 MHz HAM_MODE Protection Rule:
    // NEVER leak private encrypted lowsecc channels onto 70cm amateur radio bands.
    bool alreadyUnencryptedHam = umHasFlag(&outPkt, UM_FLAG_UNENCRYPTED_HAM);
    bool isPublic1 = (outPkt.channelHash == _public1.channelHash);

    if (alreadyUnencryptedHam) {
      // Allowed: explicitly unencrypted amateur radio frame (verify MIC if public/112)
      const UMCryptoChannel* ch = isPublic1 ? &_public1 : (isEmergency ? &_emergency112 : nullptr);
      if (ch && !UMCrypto::verifyPacketMic(*ch, &outPkt)) {
        _stats.droppedPolicy++;
        return false;
      }
    } else if (isPublic1 && isRoutable) {
      uint8_t plain[UM_MAX_PAYLOAD_SIZE];
      size_t plainLen = 0;
      if (!UMCrypto::decryptPacketPayload(_public1, &outPkt, plain, &plainLen)) {
        _stats.droppedPolicy++;
        return false;
      }
      if (plainLen > 0) memcpy(outPkt.payload, plain, plainLen);
      outPkt.payloadLen = (uint8_t)plainLen;
      umSetFlag(&outPkt, UM_FLAG_UNENCRYPTED_HAM);
      if (umMacIsZero(outPkt.originWijkMac)) {
        umMacCopy(outPkt.originWijkMac, _localWijkMac);
      }
      UMCrypto::computePacketMic(_public1, &outPkt, outPkt.mic);
    } else if (isEmergency && _cfg.hamEmergency112Relay &&
               outPkt.channelHash == _emergency112.channelHash) {
      uint8_t plain[UM_MAX_PAYLOAD_SIZE];
      size_t plainLen = 0;
      if (!UMCrypto::decryptPacketPayload(_emergency112, &outPkt, plain, &plainLen)) {
        _stats.droppedPolicy++;
        return false;
      }
      if (plainLen > 0) memcpy(outPkt.payload, plain, plainLen);
      outPkt.payloadLen = (uint8_t)plainLen;
      umSetFlag(&outPkt, UM_FLAG_UNENCRYPTED_HAM);
      if (umMacIsZero(outPkt.originWijkMac)) {
        umMacCopy(outPkt.originWijkMac, _localWijkMac);
      }
      UMCrypto::computePacketMic(_emergency112, &outPkt, outPkt.mic);
    } else {
      _stats.droppedPolicy++;
      return false;
    }

    if (_cfg.callsign[0] == '\0') {
      _stats.droppedPolicy++;
      return false;
    }
  } else {
    // 868 MHz ISM mode
    if (!isEmergency && !isRoutable) {
      _stats.droppedPolicy++;
      return false;
    }
    uint32_t estAirtime = UM_ROUTER_AIRTIME_MS(umPacketV2WireSize(&outPkt));
    if (!_dutyTracker.canTransmit(nowMs, estAirtime, isEmergency)) {
      _stats.droppedDutyCycle++;
      return false;
    }
  }

  if (isEmergency) {
    const uint8_t* emergSrc = umMacIsZero(outPkt.srcMac) ? outPkt.originWijkMac : outPkt.srcMac;
    const uint8_t* contentPtr = umHasFlag(&outPkt, UM_FLAG_UNENCRYPTED_HAM) ? outPkt.payload : nullptr;
    size_t contentLen = umHasFlag(&outPkt, UM_FLAG_UNENCRYPTED_HAM) ? outPkt.payloadLen : 0;
    if (!_emergGuard.checkAndRecord(emergSrc, contentPtr, contentLen, nowMs)) {
      _stats.droppedPolicy++;
      return false;
    }
  }

  _seenCache.markSeen(pkt.messageId, pkt.payloadType, pkt.srcMac, nowMs, pkt.bootCount);
  umIncrementHopCount(&outPkt);

  if (!_loraTxQueue.push(outPkt, nowMs, false, hamMode)) {
    _stats.droppedPolicy++;
    return false;
  }

  _stats.forwardedToLoRa++;
  return true;
}

bool WTWRouter::routeLoRaToLocal(const MeshPacketV2& pkt, uint32_t nowMs, bool rxFromHam) {
  if (umGetVersion(pkt.versionFlags) != UM_PROTOCOL_VERSION_V2) {
    _stats.droppedPolicy++;
    return false;
  }

  // Loop prevention: drop packets originating from our own Wijk or co-located Cluster Peers returning over LoRa
  bool clusterActive = _cfg.clusterMode && (_clusterDir != nullptr);
  if (!umMacIsZero(_localWijkMac) && umMacEqual(pkt.originWijkMac, _localWijkMac)) {
    _stats.droppedLoopOrDup++;
    return false;
  }
  if (clusterActive && !umMacIsZero(pkt.originWijkMac) &&
      _clusterDir->find(pkt.originWijkMac) != nullptr) {
    _stats.droppedLoopOrDup++;
    return false;
  }

  if (_seenCache.isSeen(pkt.messageId, pkt.payloadType, pkt.srcMac, nowMs, pkt.bootCount)) {
    _stats.droppedLoopOrDup++;
    return false;
  }

  if (umGetHopCount(pkt.hops) > _cfg.maxLoRaHops) {
    _stats.droppedHopLimit++;
    return false;
  }

  bool isEmergency = umHasFlag(&pkt, UM_FLAG_PRIORITY_EMERGENCY) ||
                     (pkt.channelHash == _emergency112.channelHash);

  // Verify HAM plaintext MIC before marking seen or accepting/relaying
  if (rxFromHam && umHasFlag(&pkt, UM_FLAG_UNENCRYPTED_HAM)) {
    const UMCryptoChannel* hamCh = nullptr;
    if (pkt.channelHash == _emergency112.channelHash || isEmergency) {
      hamCh = &_emergency112;
    } else if (pkt.channelHash == _public1.channelHash) {
      hamCh = &_public1;
    }
    if (hamCh && !UMCrypto::verifyPacketMic(*hamCh, &pkt)) {
      _stats.droppedPolicy++;
      return false;
    }
  }

  if (isEmergency) {
    const uint8_t* emergSrc = umMacIsZero(pkt.srcMac) ? pkt.originWijkMac : pkt.srcMac;
    const uint8_t* contentPtr = umHasFlag(&pkt, UM_FLAG_UNENCRYPTED_HAM) ? pkt.payload : nullptr;
    size_t contentLen = umHasFlag(&pkt, UM_FLAG_UNENCRYPTED_HAM) ? pkt.payloadLen : 0;
    if (!_emergGuard.checkAndRecord(emergSrc, contentPtr, contentLen, nowMs)) {
      _stats.droppedPolicy++;
      return false;
    }
  }

  _seenCache.markSeen(pkt.messageId, pkt.payloadType, pkt.srcMac, nowMs, pkt.bootCount);
  bool forMyClusterPeer = clusterActive && !umMacIsZero(pkt.targetWijkMac) &&
                          !umMacIsBroadcast(pkt.targetWijkMac) &&
                          (_clusterDir->find(pkt.targetWijkMac) != nullptr);
  bool forMyWijk = isEmergency ||
                   umMacIsBroadcast(pkt.targetWijkMac) ||
                   umMacIsZero(pkt.targetWijkMac) ||
                   umMacEqual(pkt.targetWijkMac, _localWijkMac) ||
                   forMyClusterPeer;

  // Multi-hop LoRa relay & ESP-NOW Cluster cross-band bridging decision
  bool wantsRelay = !umMacEqual(pkt.targetWijkMac, _localWijkMac) &&
                    !forMyClusterPeer &&
                    umCanRelayLoRa(&pkt) &&
                    (isEmergency || umHasFlag(&pkt, UM_FLAG_WTW_ROUTABLE));
  // Interactive queries (status page, admin) always flood: see routeLocalToLoRa for why.
  bool isInteractiveQuery = pkt.payloadType == UM_PAYLOAD_WIJK_PAGE_REQ ||
                            pkt.payloadType == UM_PAYLOAD_WIJK_PAGE_RESP ||
                            pkt.payloadType == UM_PAYLOAD_WIJK_ADMIN;
  bool addressedToOtherHop = !isEmergency && !isInteractiveQuery &&
                             !umMacIsZero(pkt.nextHopWijkMac) &&
                             !umMacIsBroadcast(pkt.nextHopWijkMac) &&
                             !umMacEqual(pkt.nextHopWijkMac, _localWijkMac);

  // Check if next hop for a transit packet is a co-located ESP-NOW Cluster Peer (e.g. 433 <-> 868 bridge!)
  uint8_t resolvedNextHop[6];
  umMacSetBroadcast(resolvedNextHop);
  bool nextHopIsClusterPeer = false;
  if (wantsRelay && !addressedToOtherHop && !isEmergency && !isInteractiveQuery && !umMacIsBroadcast(pkt.targetWijkMac) &&
      _wijkDir && _wijkDir->resolveNextHop(pkt.targetWijkMac, resolvedNextHop)) {
    nextHopIsClusterPeer = clusterActive && (_clusterDir->find(resolvedNextHop) != nullptr);
  }

  // Bridge transit packets onto local ESP-NOW when Cluster Mode is active and cluster peers exist
  bool clusterHasPeers = clusterActive && (_clusterDir->count() > 0);
  bool bridgeViaCluster = clusterHasPeers && wantsRelay && !addressedToOtherHop;

  bool injectToLocalEspNow = forMyWijk || bridgeViaCluster;
  if (injectToLocalEspNow) {
    MeshPacketV2 localPkt = pkt;
    if (rxFromHam && umHasFlag(&localPkt, UM_FLAG_UNENCRYPTED_HAM)) {
      const UMCryptoChannel* targetCh = nullptr;
      if (localPkt.channelHash == _emergency112.channelHash || umHasFlag(&localPkt, UM_FLAG_PRIORITY_EMERGENCY)) {
        targetCh = &_emergency112;
      } else if (localPkt.channelHash == _public1.channelHash) {
        targetCh = &_public1;
      }
      if (targetCh && localPkt.payloadLen <= UM_MAX_PAYLOAD_SIZE) {
        uint8_t plain[UM_MAX_PAYLOAD_SIZE];
        size_t plainLen = localPkt.payloadLen;
        if (plainLen > 0) memcpy(plain, localPkt.payload, plainLen);
        umClearFlag(&localPkt, UM_FLAG_UNENCRYPTED_HAM);
        UMCrypto::encryptPacketPayload(*targetCh, &localPkt, plain, plainLen);
      }
    }

    if (!_meshInjectQueue.push(localPkt, nowMs, true, rxFromHam)) {
      _stats.droppedPolicy++;
      return false;
    }
    _stats.injectedToMesh++;
    if (bridgeViaCluster || forMyClusterPeer) {
      _stats.clusterBridged++;
    }
  }

  bool shouldRelayLoRa = false;
  if (wantsRelay) {
    if (addressedToOtherHop) {
      _stats.droppedNotNextHop++;
    } else if (nextHopIsClusterPeer) {
      // Handed off over ESP-NOW to the cluster peer that owns the next hop (e.g. 433 -> 868);
      // do not waste airtime re-transmitting on this LoRa band.
      shouldRelayLoRa = true;
    } else {
      bool hamMode = (_cfg.loraBand == 1);
      bool allowRelay = true;
      if (hamMode && !umHasFlag(&pkt, UM_FLAG_UNENCRYPTED_HAM)) {
        allowRelay = false;
      }
      if (!hamMode) {
        uint32_t estAirtime = UM_ROUTER_AIRTIME_MS(umPacketV2WireSize(&pkt));
        if (!_dutyTracker.canTransmit(nowMs, estAirtime, isEmergency)) {
          allowRelay = false;
        }
      }
      if (allowRelay) {
        MeshPacketV2 relayPkt = pkt;
        umIncrementHopCount(&relayPkt);
        if (!isEmergency && !umMacIsBroadcast(relayPkt.targetWijkMac) &&
            !umMacIsBroadcast(resolvedNextHop)) {
          umMacCopy(relayPkt.nextHopWijkMac, resolvedNextHop);
        } else {
          umMacSetBroadcast(relayPkt.nextHopWijkMac);
        }
        if (_loraTxQueue.push(relayPkt, nowMs, true, hamMode)) {
          _stats.relayedLoRa++;
          shouldRelayLoRa = true;
        }
      }
    }
  }

  return injectToLocalEspNow || shouldRelayLoRa;
}
