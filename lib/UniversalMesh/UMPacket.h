#ifndef UM_PACKET_H
#define UM_PACKET_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

// --- PROTOCOL VERSIONS ---
#define UM_PROTOCOL_VERSION_V1 1
#define UM_PROTOCOL_VERSION_V2 2

// --- V1 LEGACY OPCODES (preserved for backward compatibility) ---
#define MESH_TYPE_PING          0x12
#define MESH_TYPE_PONG          0x13
#define MESH_TYPE_ACK           0x14
#define MESH_TYPE_DATA          0x15
#define MESH_TYPE_KEY_REQ       0x16
#define MESH_TYPE_SECURE_DATA   0x17
#define MESH_TYPE_PARANOID_DATA 0x18

// --- V2 PAYLOAD TYPES ---
#define UM_PAYLOAD_SENSOR_JSON          0x01
#define UM_PAYLOAD_SENSOR_BINARY        0x02
#define UM_PAYLOAD_CHAT_TEXT            0x03
#define UM_PAYLOAD_EMERGENCY_TEXT       0x0F
#define UM_PAYLOAD_BIOMETRIC_EMERGENCY  0x10  // Phase 5: Mobile/Biometric Emergency
#define SENSOR_TYPE_BIOMETRIC_EMERGENCY UM_PAYLOAD_BIOMETRIC_EMERGENCY
#define UM_PAYLOAD_PING                 MESH_TYPE_PING
#define UM_PAYLOAD_PONG                 MESH_TYPE_PONG
#define UM_PAYLOAD_ACK                  MESH_TYPE_ACK
#define UM_PAYLOAD_DATA                 MESH_TYPE_DATA
#define UM_PAYLOAD_KEY_REQ              MESH_TYPE_KEY_REQ
#define UM_PAYLOAD_SECURE_DATA          MESH_TYPE_SECURE_DATA
#define UM_PAYLOAD_PARANOID_DATA        MESH_TYPE_PARANOID_DATA
#define UM_PAYLOAD_HAM_BEACON           0x20
#define UM_PAYLOAD_WIJK_DISCOVERY_REQ   0x21
#define UM_PAYLOAD_WIJK_DISCOVERY_RESP  0x22
#define UM_PAYLOAD_CLIENT_REG_REQ       0x23
#define UM_PAYLOAD_CLIENT_REG_ACK       0x24
#define UM_PAYLOAD_LOCAL_WIJK_SCAN      0x25
#define UM_PAYLOAD_LOCAL_WIJK_ANNOUNCE  0x26
// Wijk status page: a Wijk asks another Wijk (targetWijkMac) for its page; the answer is up to UM_MAX_PAYLOAD_SIZE
// characters of plain text (lines split by '\n'), sent back to the asker's Wijk. Both on the Public channel.
// The request's payload is one byte, the page number (0 = the main page).
#define UM_PAYLOAD_WIJK_PAGE_REQ        0x27
#define UM_PAYLOAD_WIJK_PAGE_RESP       0x28
// Wijk admin command: a signed command to one Wijk (targetWijkMac), today reboot or Bluetooth update mode on a WTW
// repeater. Public channel; the payload is a UMAdminPayload signed with the admin key (UMAdmin.h).
#define UM_PAYLOAD_WIJK_ADMIN           0x29
// ESP-NOW Cluster peer discovery & cross-band route sharing (local ESP-NOW only)
#define UM_PAYLOAD_CLUSTER_SYNC         0x2A
// UniversalMesh OTA Protocol Stack (authenticated Wijk / Home Channel Slot 2 only)
#define UM_PAYLOAD_OTA_CMD              0x2B
#define UM_PAYLOAD_OTA_STATUS           0x2C

// --- V2 HEADER FLAGS (4-bit mask) ---
#define UM_FLAG_NONE               0x00
#define UM_FLAG_PRIORITY_EMERGENCY 0x01
#define UM_FLAG_WTW_ROUTABLE       0x02
#define UM_FLAG_UNENCRYPTED_HAM    0x04
#define UM_FLAG_ACK_REQ            0x08

// --- LIMITS ---
#define UM_V1_MAX_PAYLOAD_SIZE 200
#define UM_MAX_PAYLOAD_SIZE    188  // 52B v2 header + 188B payload = 240B (<=250B ESP-NOW; +12B HAM = 252B <=255B LoRa)
#define UM_MIC_SIZE            8    // 64-bit truncated HMAC-SHA256 integrity tag
#define UM_HAM_CALLSIGN_MAX    12
#define UM_V2_HEADER_SIZE      (sizeof(MeshPacketV2) - UM_MAX_PAYLOAD_SIZE)

// --- ROLES ---
enum MeshRole {
  MESH_NODE = 0,
  MESH_COORDINATOR = 1,
  MESH_WTW_GATEWAY = 2,
  MESH_WTW_REPEATER = 3   // LoRa-only Wijk without clients that carries WTW traffic (announced in beacons only)
};

// --- MAC ADDRESS HELPERS (Wijk ID = Coordinator MAC, Client ID = Node MAC) ---
inline bool umMacIsZero(const uint8_t mac[6]) {
  if (!mac) return true;
  return (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0;
}

inline bool umMacIsBroadcast(const uint8_t mac[6]) {
  if (!mac) return false;
  return (mac[0] & mac[1] & mac[2] & mac[3] & mac[4] & mac[5]) == 0xFF;
}

inline bool umMacEqual(const uint8_t a[6], const uint8_t b[6]) {
  if (!a || !b) return false;
  return memcmp(a, b, 6) == 0;
}

inline void umMacCopy(uint8_t dst[6], const uint8_t src[6]) {
  if (!dst) return;
  if (!src) {
    memset(dst, 0, 6);
  } else {
    memcpy(dst, src, 6);
  }
}

inline void umMacSetZero(uint8_t mac[6]) {
  if (mac) memset(mac, 0, 6);
}

inline void umMacSetBroadcast(uint8_t mac[6]) {
  if (mac) memset(mac, 0xFF, 6);
}

inline void umMacToString(const uint8_t mac[6], char out[18]) {
  if (!out) return;
  if (!mac) {
    snprintf(out, 18, "00:00:00:00:00:00");
    return;
  }
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

inline void umMacToShortString(const uint8_t mac[6], char out[9]) {
  if (!out) return;
  if (!mac) {
    snprintf(out, 9, "00:00:00");
    return;
  }
  snprintf(out, 9, "%02X:%02X:%02X", mac[3], mac[4], mac[5]);
}

inline bool umParseMacString(const char* str, uint8_t out[6]) {
  if (!str || !out) return false;
  unsigned int b[6] = {0};
  if (sscanf(str, "%2x:%2x:%2x:%2x:%2x:%2x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6 ||
      sscanf(str, "%2x%2x%2x%2x%2x%2x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6) {
    for (int i = 0; i < 6; i++) out[i] = (uint8_t)(b[i] & 0xFF);
    return true;
  }
  return false;
}

// --- V1 LEGACY PACKET (220 bytes, preserved for wire compatibility) ---
struct __attribute__((packed)) MeshPacket {
  uint8_t  type;
  uint8_t  ttl;
  uint32_t msgId;
  uint8_t  destMac[6];
  uint8_t  srcMac[6];
  uint8_t  appId;
  uint8_t  payloadLen;
  uint8_t  payload[UM_V1_MAX_PAYLOAD_SIZE];
};

// --- V2 PACKET HEADER & WIRE FORMAT (52-byte header + up to 188-byte payload = 240 bytes) ---
// Fits ESP-NOW (<=250B) and LoRa FIFO with 12B HAM Callsign header (252B <= 255B).
// Authenticated via 8-byte truncated HMAC-SHA256 `mic` over immutable header fields + payload.
// Mutable routing fields (`nextHopWijkMac`, `hops`, `ttl`) are excluded from `mic` so intermediate
// 868 MHz Wijk gateways can forward hop-by-hop without re-encrypting private channels.
struct __attribute__((packed)) MeshPacketV2 {
  uint8_t  versionFlags;      // Upper 4 bits: Version (2), Lower 4 bits: Flags
  uint16_t channelHash;       // 2-byte unencrypted hash for fast channel filtering
  uint16_t bootCount;         // 2-byte monotonic NVS boot counter (nonce hardening across reboots)
  uint32_t messageId;         // 4-byte monotonic sequence ID for deduplication & nonce
  uint8_t  originWijkMac[6];  // 6-byte Origin Wijk Coordinator MAC
  uint8_t  targetWijkMac[6];  // 6-byte Final Destination Wijk prefix MAC
  uint8_t  nextHopWijkMac[6]; // 6-byte Next-Hop Wijk MAC (FF..FF = flood/broadcast) [mutable]
  uint8_t  hops;              // Upper 4 bits: HopCount, Lower 4 bits: MaxHops [mutable]
  uint8_t  payloadType;       // 1-byte payload type
  uint8_t  ttl;               // 1-byte local ESP-NOW hop limit [mutable]
  uint8_t  srcMac[6];         // 6-byte source Client/Node MAC
  uint8_t  destMac[6];        // 6-byte destination Client MAC (FF..FF = broadcast/coordinator)
  uint8_t  appId;             // 1-byte application ID
  uint8_t  payloadLen;        // 1-byte actual payload length (<= 188)
  uint8_t  mic[UM_MIC_SIZE];  // 8-byte truncated HMAC-SHA256 message integrity & auth tag
  uint8_t  payload[UM_MAX_PAYLOAD_SIZE];
};

// --- V2 BITFIELD HELPERS ---
inline uint8_t umGetVersion(uint8_t versionFlags) {
  return (uint8_t)((versionFlags >> 4) & 0x0F);
}

inline uint8_t umGetFlags(uint8_t versionFlags) {
  return (uint8_t)(versionFlags & 0x0F);
}

inline uint8_t umMakeVersionFlags(uint8_t version, uint8_t flags) {
  return (uint8_t)(((version & 0x0F) << 4) | (flags & 0x0F));
}

inline void umSetFlag(MeshPacketV2* pkt, uint8_t flag) {
  if (!pkt) return;
  pkt->versionFlags = umMakeVersionFlags(umGetVersion(pkt->versionFlags), umGetFlags(pkt->versionFlags) | flag);
}

inline void umClearFlag(MeshPacketV2* pkt, uint8_t flag) {
  if (!pkt) return;
  pkt->versionFlags = umMakeVersionFlags(umGetVersion(pkt->versionFlags), umGetFlags(pkt->versionFlags) & (uint8_t)(~flag));
}

inline bool umHasFlag(const MeshPacketV2* pkt, uint8_t flag) {
  if (!pkt) return false;
  return (umGetFlags(pkt->versionFlags) & flag) != 0;
}

inline uint8_t umGetHopCount(uint8_t hops) {
  return (uint8_t)((hops >> 4) & 0x0F);
}

inline uint8_t umGetMaxHops(uint8_t hops) {
  return (uint8_t)(hops & 0x0F);
}

inline uint8_t umMakeHops(uint8_t hopCount, uint8_t maxHops) {
  return (uint8_t)(((hopCount & 0x0F) << 4) | (maxHops & 0x0F));
}

inline bool umCanRelayLoRa(const MeshPacketV2* pkt) {
  if (!pkt) return false;
  return umGetHopCount(pkt->hops) < umGetMaxHops(pkt->hops);
}

inline void umIncrementHopCount(MeshPacketV2* pkt) {
  if (!pkt) return;
  uint8_t hc = umGetHopCount(pkt->hops);
  uint8_t mh = umGetMaxHops(pkt->hops);
  if (hc < 0x0F) hc++;
  pkt->hops = umMakeHops(hc, mh);
}

inline void umInitPacketV2(MeshPacketV2* pkt, uint16_t channelHash, uint32_t messageId,
                           const uint8_t originWijkMac[6], const uint8_t targetWijkMac[6],
                           uint8_t maxHops, uint8_t payloadType,
                           uint8_t flags = UM_FLAG_NONE, uint8_t ttl = 4,
                           const uint8_t nextHopWijkMac[6] = nullptr,
                           uint16_t bootCount = 0) {
  if (!pkt) return;
  memset(pkt, 0, sizeof(MeshPacketV2));
  pkt->versionFlags = umMakeVersionFlags(UM_PROTOCOL_VERSION_V2, flags);
  pkt->channelHash  = channelHash;
  pkt->bootCount    = bootCount;
  pkt->messageId    = messageId;
  umMacCopy(pkt->originWijkMac, originWijkMac);
  umMacCopy(pkt->targetWijkMac, targetWijkMac);
  if (nextHopWijkMac) {
    umMacCopy(pkt->nextHopWijkMac, nextHopWijkMac);
  } else {
    umMacSetBroadcast(pkt->nextHopWijkMac); // Default: broadcast/flood unless router resolves next hop
  }
  pkt->hops         = umMakeHops(0, maxHops);
  pkt->payloadType  = payloadType;
  pkt->ttl          = ttl;
}

inline size_t umPacketV2WireSize(const MeshPacketV2* pkt) {
  if (!pkt) return 0;
  uint8_t len = (pkt->payloadLen > UM_MAX_PAYLOAD_SIZE) ? UM_MAX_PAYLOAD_SIZE : pkt->payloadLen;
  return UM_V2_HEADER_SIZE + (size_t)len;
}

inline bool umIsValidPacketV2(const uint8_t* data, size_t len) {
  if (!data || len < UM_V2_HEADER_SIZE) return false;
  if (umGetVersion(data[0]) != UM_PROTOCOL_VERSION_V2) return false;
  const MeshPacketV2* pkt = reinterpret_cast<const MeshPacketV2*>(data);
  if (pkt->payloadLen > UM_MAX_PAYLOAD_SIZE) return false;
  return len >= (UM_V2_HEADER_SIZE + (size_t)pkt->payloadLen);
}

inline bool umIsLegacyPacketV1(const uint8_t* data, size_t len) {
  if (!data || len < sizeof(MeshPacket)) return false;
  return umGetVersion(data[0]) == UM_PROTOCOL_VERSION_V1;
}

// --- WIJK DISCOVERY BEACON PAYLOAD (42-byte base + optional 2-hop neighbor table) ---
#define UM_BEACON_MAX_NEIGHBORS 6

struct __attribute__((packed)) UMWijkNeighborAdv {
  uint8_t wijkMac[6];    // Reachable neighbor Wijk MAC
  uint8_t hops;          // Hop count from advertising Wijk (1 = direct, 2 = 2nd hop)
  char    wijkName[12];  // Short friendly label
};

// The neighbors' roles (MeshRole, 0 = unknown) travel as a block of neighborCount bytes right after the last
// UMWijkNeighborAdv, not inside it. Firmware from before this block only checks that the payload is long enough
// for its entries and ignores what follows, so old and new nodes keep reading each other's neighbor lists.
inline void umPutNeighborRoles(uint8_t* adBase, uint8_t count, const uint8_t roles[UM_BEACON_MAX_NEIGHBORS]) {
  if (count > UM_BEACON_MAX_NEIGHBORS) count = UM_BEACON_MAX_NEIGHBORS;
  memcpy(adBase + (size_t)count * sizeof(UMWijkNeighborAdv), roles, count);
}

// Role of advertised neighbor i, or 0 (unknown) when the sender's firmware does not send the role block.
// avail = payload bytes from adBase to the end of the payload.
inline uint8_t umNeighborRole(const uint8_t* adBase, size_t avail, uint8_t count, uint8_t i) {
  size_t rolesAt = (size_t)count * sizeof(UMWijkNeighborAdv);
  if (i >= count || avail < rolesAt + count) return 0;
  return adBase[rolesAt + i];
}

struct __attribute__((packed)) UMWijkBeaconPayload {
  uint8_t  wijkMac[6];   // Coordinator MAC = canonical Wijk ID
  int32_t  latE7;        // Latitude * 1e7
  int32_t  lonE7;        // Longitude * 1e7
  uint8_t  role;         // MeshRole
  uint8_t  loraBand;     // 0=none, 1=433, 2=868
  uint8_t  hops;         // Hops traversed
  uint8_t  clientCount;  // Active clients registered in this Wijk
  uint32_t uptimeSec;
  char     wijkName[20]; // Friendly optional name (e.g. "Wijk-1")
};

// Extended beacon with up to 6 advertised neighbors and their roles (43 + 6*19 + 6 = 163 bytes <= 200B payload)
struct __attribute__((packed)) UMWijkBeaconExtPayload {
  UMWijkBeaconPayload base;
  uint8_t             neighborCount;
  UMWijkNeighborAdv   neighbors[UM_BEACON_MAX_NEIGHBORS];
  uint8_t             roleRoom[UM_BEACON_MAX_NEIGHBORS];  // room for the role block (umPutNeighborRoles)
};

inline size_t umWijkBeaconExtWireSize(uint8_t neighborCount) {
  if (neighborCount > UM_BEACON_MAX_NEIGHBORS) neighborCount = UM_BEACON_MAX_NEIGHBORS;
  return sizeof(UMWijkBeaconPayload) + 1 + (size_t)neighborCount * (sizeof(UMWijkNeighborAdv) + 1);
}

// --- CLIENT REGISTRATION PAYLOAD (30 bytes) ---
struct __attribute__((packed)) UMClientRegPayload {
  uint8_t clientMac[6];
  char    nodeName[24];
};

// --- ESP-NOW CLUSTER SYNC BEACON (49B base + up to 6*19B neighbors + 6B roles = 169B <= 188B payload) ---
#define UM_CLUSTER_FLAG_LORA_ACTIVE 0x01
#define UM_CLUSTER_FLAG_MQTT_ONLINE 0x02
#define UM_CLUSTER_FLAG_HAM_112     0x04

struct __attribute__((packed)) UMClusterBeaconPayload {
  uint8_t           peerMac[6];      // Coordinator / Gateway MAC
  uint8_t           role;            // MeshRole (1=Coordinator, 2=WTW Gateway)
  uint8_t           loraBand;        // 0=ESP-NOW/MQTT only, 1=433 MHz HAM, 2=868 MHz ISM
  uint8_t           flags;           // UM_CLUSTER_FLAG_*
  uint8_t           clientCount;     // Active local clients on this peer
  uint16_t          clusterHash;     // 16-bit hash of clusterName
  char              clusterName[16]; // Null-terminated cluster group name (default "default")
  char              nodeName[20];    // Friendly peer name
  uint8_t           neighborCount;   // Advertised remote Wijks reachable via this cluster peer
  UMWijkNeighborAdv neighbors[UM_BEACON_MAX_NEIGHBORS];
  uint8_t           roleRoom[UM_BEACON_MAX_NEIGHBORS];  // room for the role block (umPutNeighborRoles)
};

inline size_t umClusterBeaconWireSize(uint8_t neighborCount) {
  if (neighborCount > UM_BEACON_MAX_NEIGHBORS) neighborCount = UM_BEACON_MAX_NEIGHBORS;
  return offsetof(UMClusterBeaconPayload, neighbors) + (size_t)neighborCount * (sizeof(UMWijkNeighborAdv) + 1);
}

// --- HAM 433 MHz FRAME HELPER ---
struct __attribute__((packed)) UMHamHeader {
  char callsign[UM_HAM_CALLSIGN_MAX];
};

inline size_t umEncodeHamFrame(const char* callsign, const MeshPacketV2* pkt,
                               uint8_t* outBuf, size_t outMaxLen) {
  if (!pkt || !outBuf) return 0;
  size_t pktLen = umPacketV2WireSize(pkt);
  size_t total = sizeof(UMHamHeader) + pktLen;
  if (total > outMaxLen) return 0;

  UMHamHeader hdr;
  memset(&hdr, 0, sizeof(hdr));
  if (callsign) {
    strncpy(hdr.callsign, callsign, UM_HAM_CALLSIGN_MAX - 1);
  }
  memcpy(outBuf, &hdr, sizeof(hdr));
  memcpy(outBuf + sizeof(hdr), pkt, pktLen);
  return total;
}

inline bool umDecodeHamFrame(const uint8_t* inBuf, size_t inLen,
                             char* outCallsign, size_t callsignCap,
                             MeshPacketV2* outPkt) {
  if (!inBuf || !outPkt || inLen < sizeof(UMHamHeader) + UM_V2_HEADER_SIZE) return false;
  const UMHamHeader* hdr = reinterpret_cast<const UMHamHeader*>(inBuf);
  if (outCallsign && callsignCap > 0) {
    size_t copyLen = (callsignCap - 1 < UM_HAM_CALLSIGN_MAX) ? (callsignCap - 1) : (UM_HAM_CALLSIGN_MAX - 1);
    memcpy(outCallsign, hdr->callsign, copyLen);
    outCallsign[copyLen] = '\0';
  }
  const uint8_t* pktBytes = inBuf + sizeof(UMHamHeader);
  size_t pktLen = inLen - sizeof(UMHamHeader);
  if (!umIsValidPacketV2(pktBytes, pktLen)) return false;
  memset(outPkt, 0, sizeof(MeshPacketV2));
  memcpy(outPkt, pktBytes, pktLen > sizeof(MeshPacketV2) ? sizeof(MeshPacketV2) : pktLen);
  return true;
}

#endif // UM_PACKET_H
