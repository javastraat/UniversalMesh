#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "UMBuildConfig.h"
#include "UMPacket.h"
#include "SeenMessageCache.h"
#include "UMCrypto.h"
#include "UMAdmin.h"
#include "UMOta.h"
#include "PriorityPacketQueue.h"
#include "UMConfig.h"
#include "WTWRouter.h"
#include "CompanionProtocol.h"
#include "WijkDirectory.h"
#include "ClientDirectory.h"
#include "ClusterDirectory.h"
#include "EmergencyGuard.h"

static int gTestsRun = 0;
static int gTestsFailed = 0;

#define RUN_TEST(fn) do { \
  gTestsRun++; \
  printf("  [RUN ] %s\n", #fn); \
  if (!fn()) { \
    gTestsFailed++; \
    printf("  [FAIL] %s\n", #fn); \
  } else { \
    printf("  [PASS] %s\n", #fn); \
  } \
} while (0)

#define ASSERT_TRUE(cond) do { \
  if (!(cond)) { \
    printf("    Assertion failed at line %d: %s\n", __LINE__, #cond); \
    return false; \
  } \
} while (0)

#define ASSERT_EQ(a, b) do { \
  if ((a) != (b)) { \
    printf("    Assertion failed at line %d: %s (%ld) != %s (%ld)\n", \
           __LINE__, #a, (long)(a), #b, (long)(b)); \
    return false; \
  } \
} while (0)

static const uint8_t MAC_ZERO[6]  = {0, 0, 0, 0, 0, 0};
static const uint8_t MAC_BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static const uint8_t MAC_WIJK1[6] = {0x24, 0x0A, 0xC4, 0xF7, 0xD7, 0x4C};
static const uint8_t MAC_WIJK2[6] = {0x24, 0x0A, 0xC4, 0xF7, 0xD4, 0xC0};
static const uint8_t MAC_CLIENT[6] = {0xF0, 0xF5, 0xBD, 0x0A, 0x2C, 0x4C};

// ----------------------------------------------------------------------------
// 1. Packet v2 MAC header, bitfields, v1 separation & HAM callsign framing
// ----------------------------------------------------------------------------
static bool test_packet_v2_and_ham_framing() {
  // MAC helpers
  ASSERT_TRUE(umMacIsZero(MAC_ZERO));
  ASSERT_TRUE(!umMacIsZero(MAC_WIJK1));
  ASSERT_TRUE(umMacIsBroadcast(MAC_BCAST));
  ASSERT_TRUE(!umMacIsBroadcast(MAC_WIJK1));

  char macStr[18];
  umMacToString(MAC_WIJK1, macStr);
  ASSERT_EQ(strcmp(macStr, "24:0A:C4:F7:D7:4C"), 0);
  uint8_t parsed[6] = {0};
  ASSERT_TRUE(umParseMacString(macStr, parsed));
  ASSERT_TRUE(umMacEqual(parsed, MAC_WIJK1));

  // Packet wire size budget: 52B header + 188B payload = 240B <= 250B ESP-NOW
  // + 12B HAM header = 252B <= 255B LoRa FIFO
  ASSERT_EQ(UM_V2_HEADER_SIZE, 52u);
  ASSERT_EQ(UM_MAX_PAYLOAD_SIZE, 188u);
  ASSERT_EQ(sizeof(MeshPacketV2), 240u);
  ASSERT_TRUE(sizeof(MeshPacketV2) <= 250);
  ASSERT_TRUE(sizeof(UMHamHeader) + sizeof(MeshPacketV2) <= 255);
  ASSERT_TRUE(sizeof(UMWijkBeaconExtPayload) <= UM_MAX_PAYLOAD_SIZE);
  ASSERT_EQ(sizeof(MeshPacket), 220u);

  MeshPacketV2 pkt;
  umInitPacketV2(&pkt, 0xABCD, 0x12345678u, MAC_WIJK2, MAC_WIJK1, 3, UM_PAYLOAD_SENSOR_JSON, UM_FLAG_WTW_ROUTABLE, 4);

  ASSERT_EQ(umGetVersion(pkt.versionFlags), UM_PROTOCOL_VERSION_V2);
  ASSERT_EQ(umGetFlags(pkt.versionFlags), UM_FLAG_WTW_ROUTABLE);
  ASSERT_TRUE(umHasFlag(&pkt, UM_FLAG_WTW_ROUTABLE));
  ASSERT_TRUE(!umHasFlag(&pkt, UM_FLAG_PRIORITY_EMERGENCY));
  ASSERT_TRUE(umMacEqual(pkt.originWijkMac, MAC_WIJK2));
  ASSERT_TRUE(umMacEqual(pkt.targetWijkMac, MAC_WIJK1));

  umSetFlag(&pkt, UM_FLAG_PRIORITY_EMERGENCY);
  ASSERT_TRUE(umHasFlag(&pkt, UM_FLAG_PRIORITY_EMERGENCY));
  umClearFlag(&pkt, UM_FLAG_WTW_ROUTABLE);
  ASSERT_TRUE(!umHasFlag(&pkt, UM_FLAG_WTW_ROUTABLE));

  ASSERT_EQ(umGetHopCount(pkt.hops), 0);
  ASSERT_EQ(umGetMaxHops(pkt.hops), 3);
  ASSERT_TRUE(umCanRelayLoRa(&pkt));

  umIncrementHopCount(&pkt);
  umIncrementHopCount(&pkt);
  umIncrementHopCount(&pkt);
  ASSERT_EQ(umGetHopCount(pkt.hops), 3);
  ASSERT_TRUE(!umCanRelayLoRa(&pkt));

  const char* msg = "{\"t\":21.5}";
  memcpy(pkt.payload, msg, strlen(msg));
  pkt.payloadLen = (uint8_t)strlen(msg);

  size_t wireLen = umPacketV2WireSize(&pkt);
  ASSERT_EQ(wireLen, UM_V2_HEADER_SIZE + strlen(msg));
  ASSERT_TRUE(umIsValidPacketV2(reinterpret_cast<const uint8_t*>(&pkt), wireLen));
  ASSERT_TRUE(!umIsLegacyPacketV1(reinterpret_cast<const uint8_t*>(&pkt), wireLen));

  // Verify v1 legacy packet is distinct on byte 0
  MeshPacket legacy;
  memset(&legacy, 0, sizeof(legacy));
  legacy.type = MESH_TYPE_DATA;
  ASSERT_TRUE(umIsLegacyPacketV1(reinterpret_cast<const uint8_t*>(&legacy), sizeof(legacy)));
  ASSERT_TRUE(!umIsValidPacketV2(reinterpret_cast<const uint8_t*>(&legacy), sizeof(legacy)));

  // HAM 433 MHz frame encode / decode
  uint8_t hamBuf[255];
  size_t hamLen = umEncodeHamFrame("PD8JO", &pkt, hamBuf, sizeof(hamBuf));
  ASSERT_EQ(hamLen, sizeof(UMHamHeader) + wireLen);

  char decodedCallsign[16] = {0};
  MeshPacketV2 decodedPkt;
  ASSERT_TRUE(umDecodeHamFrame(hamBuf, hamLen, decodedCallsign, sizeof(decodedCallsign), &decodedPkt));
  ASSERT_EQ(strcmp(decodedCallsign, "PD8JO"), 0);
  ASSERT_EQ(decodedPkt.messageId, pkt.messageId);
  ASSERT_TRUE(umMacEqual(decodedPkt.originWijkMac, MAC_WIJK2));
  ASSERT_TRUE(umMacEqual(decodedPkt.targetWijkMac, MAC_WIJK1));
  ASSERT_EQ(decodedPkt.payloadLen, pkt.payloadLen);
  ASSERT_EQ(memcmp(decodedPkt.payload, pkt.payload, pkt.payloadLen), 0);
  return true;
}

// ----------------------------------------------------------------------------
// 2. SeenMessageCache ring buffer & expiration
// ----------------------------------------------------------------------------
static bool test_seen_message_cache() {
  SeenMessageCache cache(5000);
  ASSERT_TRUE(!cache.checkAndMark(100, UM_PAYLOAD_DATA, 1000));
  ASSERT_TRUE(cache.checkAndMark(100, UM_PAYLOAD_DATA, 2000));
  ASSERT_TRUE(!cache.checkAndMark(100, UM_PAYLOAD_ACK, 2000));
  ASSERT_TRUE(!cache.checkAndMark(100, UM_PAYLOAD_DATA, 6001));

  cache.clear();
  cache.setExpiryMs(0);
  for (uint32_t i = 1; i <= SeenMessageCache::CAPACITY + 5; i++) {
    ASSERT_TRUE(!cache.checkAndMark(i, UM_PAYLOAD_DATA, i * 10));
  }
  ASSERT_EQ(cache.count(), SeenMessageCache::CAPACITY);
  ASSERT_TRUE(!cache.isSeen(1, UM_PAYLOAD_DATA));
  ASSERT_TRUE(cache.isSeen(SeenMessageCache::CAPACITY + 5, UM_PAYLOAD_DATA));
  return true;
}

// ----------------------------------------------------------------------------
// 3. lowsecc Crypto (SHA-256 NIST vector, Key Derivation, AES-128-CTR, Ch 112)
// ----------------------------------------------------------------------------
static bool test_lowsecc_crypto_and_112() {
  const uint8_t abc[] = {'a', 'b', 'c'};
  const uint8_t expectedDigest[32] = {
    0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
    0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
  };
  uint8_t digest[32];
  UMCrypto::sha256(abc, 3, digest);
  ASSERT_EQ(memcmp(digest, expectedDigest, 32), 0);

  UMCryptoChannel chA1 = UMCrypto::createChannel("neighborhood-north", "salt-A");
  UMCryptoChannel chA2 = UMCrypto::createChannel("neighborhood-north", "salt-A");
  UMCryptoChannel chB  = UMCrypto::createChannel("neighborhood-south", "salt-B");

  ASSERT_TRUE(chA1.valid && chA2.valid && chB.valid);
  ASSERT_EQ(chA1.channelHash, chA2.channelHash);
  ASSERT_EQ(memcmp(chA1.key, chA2.key, 16), 0);
  ASSERT_TRUE(chA1.channelHash != chB.channelHash);
  ASSERT_TRUE(memcmp(chA1.key, chB.key, 16) != 0);

  const char* secretMsg = "SensorTemp=22.4C;Hum=51%;Battery=3.89V;MAC-Wijk";
  size_t msgLen = strlen(secretMsg);

  MeshPacketV2 pkt;
  umInitPacketV2(&pkt, chA1.channelHash, 998877u, MAC_WIJK2, MAC_WIJK1, 3, UM_PAYLOAD_SENSOR_JSON, UM_FLAG_WTW_ROUTABLE);
  umMacCopy(pkt.srcMac, MAC_CLIENT);

  ASSERT_TRUE(UMCrypto::encryptPacketPayload(chA1, &pkt, reinterpret_cast<const uint8_t*>(secretMsg), msgLen));
  ASSERT_EQ(pkt.payloadLen, msgLen);
  ASSERT_TRUE(memcmp(pkt.payload, secretMsg, msgLen) != 0);

  uint8_t wrongPlain[UM_MAX_PAYLOAD_SIZE];
  size_t wrongLen = 0;
  ASSERT_TRUE(!UMCrypto::decryptPacketPayload(chB, &pkt, wrongPlain, &wrongLen));

  uint8_t plain[UM_MAX_PAYLOAD_SIZE + 1];
  size_t plainLen = 0;
  ASSERT_TRUE(UMCrypto::decryptPacketPayload(chA2, &pkt, plain, &plainLen));
  plain[plainLen] = '\0';
  ASSERT_EQ(plainLen, msgLen);
  ASSERT_EQ(memcmp(plain, secretMsg, msgLen), 0);

  // Channel 112 auto-flags PRIORITY_EMERGENCY & WTW_ROUTABLE
  UMCryptoChannel ch112 = UMCrypto::createEmergency112Channel();
  ASSERT_TRUE(ch112.isEmergency);
  MeshPacketV2 emergPkt;
  umInitPacketV2(&emergPkt, 0, 555u, MAC_WIJK2, MAC_BCAST, 3, UM_PAYLOAD_EMERGENCY_TEXT);
  const char* sos = "FIRE AT SECTOR 4";
  ASSERT_TRUE(UMCrypto::encryptPacketPayload(ch112, &emergPkt, reinterpret_cast<const uint8_t*>(sos), strlen(sos)));
  ASSERT_TRUE(umHasFlag(&emergPkt, UM_FLAG_PRIORITY_EMERGENCY));
  ASSERT_TRUE(umHasFlag(&emergPkt, UM_FLAG_WTW_ROUTABLE));
  ASSERT_EQ(emergPkt.channelHash, ch112.channelHash);

  size_t decSosLen = 0;
  ASSERT_TRUE(UMCrypto::decryptPacketPayload(ch112, &emergPkt, plain, &decSosLen));
  ASSERT_EQ(decSosLen, strlen(sos));
  ASSERT_EQ(memcmp(plain, sos, strlen(sos)), 0);

  // Legacy v1 AES-128-CFB128 roundtrip
  const uint8_t legacyKey[16] = {'M','y','1','6','C','h','a','r','K','e','y','1','2','3','4','!'};
  const uint8_t legacyIv[16]  = {1,2,3,4,0,0,0,0,0,0,0,0,0,0,0,0};
  const char* legacyMsg = "{\"cpu_temp\":41.2,\"uptime_ms\":123}";
  uint8_t cfbEnc[64] = {0}, cfbDec[64] = {0};
  size_t lLen = strlen(legacyMsg);
  ASSERT_TRUE(UMCrypto::aes128Cfb128Crypt(legacyKey, legacyIv, true, reinterpret_cast<const uint8_t*>(legacyMsg), lLen, cfbEnc));
  ASSERT_TRUE(memcmp(cfbEnc, legacyMsg, lLen) != 0);
  ASSERT_TRUE(UMCrypto::aes128Cfb128Crypt(legacyKey, legacyIv, false, cfbEnc, lLen, cfbDec));
  ASSERT_EQ(memcmp(cfbDec, legacyMsg, lLen), 0);
  return true;
}

// ----------------------------------------------------------------------------
// 4. PriorityPacketQueue preemption & full-queue eviction
// ----------------------------------------------------------------------------
static bool test_priority_queue_preemption() {
  PriorityPacketQueue q;

  MeshPacketV2 n1, n2, e1, e2;
  umInitPacketV2(&n1, 1, 10, MAC_WIJK1, MAC_ZERO, 3, UM_PAYLOAD_DATA, UM_FLAG_NONE);
  umInitPacketV2(&n2, 1, 20, MAC_WIJK1, MAC_ZERO, 3, UM_PAYLOAD_DATA, UM_FLAG_NONE);
  umInitPacketV2(&e1, 2, 30, MAC_WIJK1, MAC_BCAST, 3, UM_PAYLOAD_EMERGENCY_TEXT, UM_FLAG_PRIORITY_EMERGENCY);
  umInitPacketV2(&e2, 2, 40, MAC_WIJK1, MAC_BCAST, 3, UM_PAYLOAD_BIOMETRIC_EMERGENCY, UM_FLAG_PRIORITY_EMERGENCY);

  ASSERT_TRUE(q.push(n1, 1));
  ASSERT_TRUE(q.push(n2, 2));
  ASSERT_TRUE(q.push(e1, 3));
  ASSERT_TRUE(q.push(e2, 4));
  ASSERT_EQ(q.emergencyCount(), 2u);

  PriorityPacketQueue::Item out;
  ASSERT_TRUE(q.pop(&out));
  ASSERT_EQ(out.packet.messageId, 30u);
  ASSERT_TRUE(q.pop(&out));
  ASSERT_EQ(out.packet.messageId, 40u);
  ASSERT_TRUE(q.pop(&out));
  ASSERT_EQ(out.packet.messageId, 10u);
  ASSERT_TRUE(q.pop(&out));
  ASSERT_EQ(out.packet.messageId, 20u);
  ASSERT_TRUE(q.empty());

  for (uint32_t i = 1; i <= PriorityPacketQueue::DEFAULT_CAPACITY; i++) {
    MeshPacketV2 np;
    umInitPacketV2(&np, 1, 1000 + i, MAC_WIJK1, MAC_ZERO, 3, UM_PAYLOAD_DATA, UM_FLAG_NONE);
    ASSERT_TRUE(q.push(np, i));
  }
  ASSERT_TRUE(q.full());
  ASSERT_TRUE(!q.push(n1, 999));
  ASSERT_TRUE(q.push(e1, 1000));
  ASSERT_TRUE(q.pop(&out));
  ASSERT_EQ(out.packet.messageId, 30u);
  ASSERT_TRUE(q.pop(&out));
  ASSERT_EQ(out.packet.messageId, 1002u);
  return true;
}

// ----------------------------------------------------------------------------
// 5. UMConfig NVS mock, 5-channel slots, Basic Auth & bounds sanitization
// ----------------------------------------------------------------------------
static bool test_um_config() {
  UMConfig::clearMockStorage();
  UMConfig cfg;
  ASSERT_TRUE(cfg.load());
  ASSERT_TRUE(!cfg.hasStoredConfig());
  ASSERT_EQ(strcmp(cfg.data().channel, UM_DEFAULT_CHANNEL), 0);

  UMNodeConfig custom;
  UMConfig::loadDefaults(custom);
  strcpy(custom.nodeName, "Wijk-Centraal");
  strcpy(custom.channel, "wijk-centraal");
  strcpy(custom.salt, "secret-salt-42");
  custom.maxLoRaHops = 99; // invalid -> clamped to 7
  strcpy(custom.callsign, "PD8JO");
  custom.hamEmergency112Relay = true;
  custom.latitude = 52.3676f;
  custom.longitude = 4.9041f;
  custom.channels[2].enabled = true;
  strcpy(custom.channels[2].channelId, "garden");
  strcpy(custom.channels[2].salt, "g-salt");
  strcpy(custom.channels[2].mqttEndpoint, "10.0.0.5:1883/home/garden");
  strcpy(custom.wifiSsid, "MyWijkWiFi");
  strcpy(custom.wifiPass, "SuperSecretWiFi");
  strcpy(custom.mqttBroker, "10.0.0.10");
  custom.mqttPort = 1884;

  ASSERT_TRUE(cfg.save(custom));
  ASSERT_TRUE(cfg.hasStoredConfig());

  UMConfig reloaded;
  ASSERT_TRUE(reloaded.load());
  ASSERT_TRUE(reloaded.hasStoredConfig());
  ASSERT_EQ(strcmp(reloaded.data().nodeName, "Wijk-Centraal"), 0);
  ASSERT_EQ(strcmp(reloaded.data().callsign, "PD8JO"), 0);
  ASSERT_EQ(reloaded.data().maxLoRaHops, 7);
  ASSERT_TRUE(reloaded.data().hamEmergency112Relay);
  ASSERT_EQ(strcmp(reloaded.data().webUser, "admin"), 0);
  ASSERT_EQ(strcmp(reloaded.data().webPass, "admin"), 0);
  ASSERT_EQ(strcmp(reloaded.data().wifiSsid, "MyWijkWiFi"), 0);
  ASSERT_EQ(strcmp(reloaded.data().wifiPass, "SuperSecretWiFi"), 0);
  ASSERT_EQ(strcmp(reloaded.data().mqttBroker, "10.0.0.10"), 0);
  ASSERT_EQ(reloaded.data().mqttPort, 1884);
  ASSERT_TRUE(reloaded.data().channels[0].enabled);
  ASSERT_EQ(strcmp(reloaded.data().channels[0].channelId, "1"), 0);
  ASSERT_TRUE(reloaded.data().channels[1].enabled);
  ASSERT_EQ(strcmp(reloaded.data().channels[1].channelId, "112"), 0);
  ASSERT_TRUE(reloaded.data().channels[2].enabled);
  ASSERT_EQ(strcmp(reloaded.data().channels[2].channelId, "garden"), 0);
  ASSERT_EQ(strcmp(reloaded.data().channels[2].mqttEndpoint, "10.0.0.5:1883/home/garden"), 0);
  ASSERT_TRUE(reloaded.data().latitude > 52.3f && reloaded.data().longitude > 4.9f);

  ASSERT_TRUE(reloaded.reset());
  ASSERT_TRUE(!reloaded.hasStoredConfig());
  return true;
}

// ----------------------------------------------------------------------------
// 6. WTWRouter: Telephone-style MAC Prefix Routing, 868 MHz Duty Cycle & 433 HAM
// ----------------------------------------------------------------------------
static bool test_wtw_router_868_and_433_ham() {
  UMCryptoChannel privCh = UMCrypto::createChannel("private-garden", "my-salt");
  UMCryptoChannel pub1   = UMCrypto::createPublic1Channel();
  UMCryptoChannel ch112  = UMCrypto::createEmergency112Channel();

  // --- A) 868 MHz ISM Gateway (Wijk 2) ---
  UMNodeConfig cfg868;
  UMConfig::loadDefaults(cfg868);
  cfg868.loraBand = 2; // 868 MHz
  cfg868.maxLoRaHops = 3;

  WTWRouter r868;
  r868.begin(cfg868, MAC_WIJK2, privCh);

  // Local-only call (no prefix = 00..00) MUST NOT hit LoRa
  MeshPacketV2 localOnly;
  umInitPacketV2(&localOnly, privCh.channelHash, 111, MAC_WIJK2, MAC_ZERO, 3, UM_PAYLOAD_DATA, UM_FLAG_NONE);
  ASSERT_TRUE(!r868.routeLocalToLoRa(localOnly, 1000, false));
  ASSERT_EQ(r868.stats().droppedPolicy, 1u);

  // Own-Wijk prefix (targetWijkMac == localWijkMac) MUST NOT hit LoRa
  MeshPacketV2 ownPrefix;
  umInitPacketV2(&ownPrefix, privCh.channelHash, 1111, MAC_WIJK2, MAC_WIJK2, 3, UM_PAYLOAD_DATA, UM_FLAG_WTW_ROUTABLE);
  ASSERT_TRUE(!r868.routeLocalToLoRa(ownPrefix, 1010, false));
  ASSERT_EQ(r868.stats().droppedPolicy, 2u);

  // Remote Wijk prefix (targetWijkMac == MAC_WIJK1) IS forwarded to LoRa!
  MeshPacketV2 remoteCall;
  umInitPacketV2(&remoteCall, privCh.channelHash, 112, MAC_WIJK2, MAC_WIJK1, 3, UM_PAYLOAD_DATA, UM_FLAG_WTW_ROUTABLE);
  ASSERT_TRUE(r868.routeLocalToLoRa(remoteCall, 1020, false));
  ASSERT_EQ(r868.stats().forwardedToLoRa, 1u);

  PriorityPacketQueue::Item qItem;
  ASSERT_TRUE(r868.loraTxQueue().pop(&qItem));
  ASSERT_EQ(umGetHopCount(qItem.packet.hops), 1);
  ASSERT_TRUE(umMacEqual(qItem.packet.targetWijkMac, MAC_WIJK1));

  // Duplicate messageId must be blocked
  ASSERT_TRUE(!r868.routeLocalToLoRa(remoteCall, 1050, false));
  ASSERT_EQ(r868.stats().droppedLoopOrDup, 1u);

  // Duty cycle exhaustion blocks normal remote call, but 112 Emergency uses reserve
  r868.dutyCycle().recordTransmission(2000, 35900);
  MeshPacketV2 normRoutable;
  umInitPacketV2(&normRoutable, privCh.channelHash, 113, MAC_WIJK2, MAC_WIJK1, 3, UM_PAYLOAD_DATA, UM_FLAG_WTW_ROUTABLE);
  ASSERT_TRUE(!r868.routeLocalToLoRa(normRoutable, 2100, false));
  ASSERT_EQ(r868.stats().droppedDutyCycle, 1u);

  MeshPacketV2 emerg112;
  umInitPacketV2(&emerg112, ch112.channelHash, 114, MAC_WIJK2, MAC_BCAST, 3, UM_PAYLOAD_EMERGENCY_TEXT);
  const char* helpText = "SOS Wijk2";
  UMCrypto::encryptPacketPayload(ch112, &emerg112, reinterpret_cast<const uint8_t*>(helpText), strlen(helpText));
  ASSERT_TRUE(r868.routeLocalToLoRa(emerg112, 2200, false));

  // Loop prevention on LoRa RX: own originWijkMac dropped; neighbor Wijk1 accepted
  MeshPacketV2 ownLoop = emerg112;
  ownLoop.messageId = 999;
  ASSERT_TRUE(!r868.routeLoRaToLocal(ownLoop, 3000));

  MeshPacketV2 neighborPkt = emerg112;
  umMacCopy(neighborPkt.originWijkMac, MAC_WIJK1);
  umMacCopy(neighborPkt.targetWijkMac, MAC_WIJK2);
  neighborPkt.messageId = 777;
  neighborPkt.hops = umMakeHops(1, 3);
  ASSERT_TRUE(r868.routeLoRaToLocal(neighborPkt, 3100));
  ASSERT_EQ(r868.stats().injectedToMesh, 1u);

  // --- B) 433 MHz HAM_MODE Strict Gateway Protection Rule ---
  UMNodeConfig cfg433;
  UMConfig::loadDefaults(cfg433);
  cfg433.loraBand = 1; // 433 MHz HAM_MODE
  strcpy(cfg433.callsign, "PD8JO");
  cfg433.hamEmergency112Relay = false;

  WTWRouter r433;
  r433.begin(cfg433, MAC_WIJK2, privCh);

  // Private encrypted lowsecc packet MUST BE BLOCKED on 433 MHz
  MeshPacketV2 privRoutable;
  umInitPacketV2(&privRoutable, privCh.channelHash, 201, MAC_WIJK2, MAC_WIJK1, 3, UM_PAYLOAD_DATA, UM_FLAG_WTW_ROUTABLE);
  ASSERT_TRUE(!r433.routeLocalToLoRa(privRoutable, 4000, true));

  // 112 Emergency blocked while hamEmergency112Relay == false
  MeshPacketV2 emergForHam;
  umInitPacketV2(&emergForHam, ch112.channelHash, 202, MAC_WIJK2, MAC_BCAST, 3, UM_PAYLOAD_EMERGENCY_TEXT);
  UMCrypto::encryptPacketPayload(ch112, &emergForHam, reinterpret_cast<const uint8_t*>(helpText), strlen(helpText));
  ASSERT_TRUE(!r433.routeLocalToLoRa(emergForHam, 4100, false));

  // When hamEmergency112Relay == true, 112 is DECRYPTED to plaintext before 433 MHz TX!
  cfg433.hamEmergency112Relay = true;
  r433.begin(cfg433, MAC_WIJK2, privCh);
  ASSERT_TRUE(!r433.routeLocalToLoRa(privRoutable, 4200, true));

  // Public Channel 1 with remote Wijk prefix IS decrypted to plaintext for 433 MHz HAM_MODE!
  MeshPacketV2 pub1Pkt;
  umInitPacketV2(&pub1Pkt, pub1.channelHash, 203, MAC_WIJK2, MAC_WIJK1, 3, UM_PAYLOAD_CHAT_TEXT, UM_FLAG_WTW_ROUTABLE);
  const char* pubText = "Public Ch1 HAM prefix test";
  UMCrypto::encryptPacketPayload(pub1, &pub1Pkt, reinterpret_cast<const uint8_t*>(pubText), strlen(pubText));
  ASSERT_TRUE(r433.routeLocalToLoRa(pub1Pkt, 4250, false));
  ASSERT_TRUE(r433.loraTxQueue().pop(&qItem));
  ASSERT_TRUE(umHasFlag(&qItem.packet, UM_FLAG_UNENCRYPTED_HAM));
  ASSERT_EQ(qItem.packet.payloadLen, strlen(pubText));
  ASSERT_EQ(memcmp(qItem.packet.payload, pubText, strlen(pubText)), 0);

  // Public Channel 1 LOCAL ONLY (00..00 prefix) MUST NOT cross 433 MHz LoRa!
  MeshPacketV2 pub1Local;
  umInitPacketV2(&pub1Local, pub1.channelHash, 204, MAC_WIJK2, MAC_ZERO, 3, UM_PAYLOAD_CHAT_TEXT, UM_FLAG_NONE);
  UMCrypto::encryptPacketPayload(pub1, &pub1Local, reinterpret_cast<const uint8_t*>(pubText), strlen(pubText));
  ASSERT_TRUE(!r433.routeLocalToLoRa(pub1Local, 4260, false));

  // 112 Emergency allowed and decrypted!
  ASSERT_TRUE(r433.routeLocalToLoRa(emergForHam, 4300, false));
  ASSERT_TRUE(r433.loraTxQueue().pop(&qItem));
  ASSERT_TRUE(umHasFlag(&qItem.packet, UM_FLAG_UNENCRYPTED_HAM));
  ASSERT_TRUE(umMacIsBroadcast(qItem.packet.targetWijkMac));
  ASSERT_EQ(qItem.packet.payloadLen, strlen(helpText));
  ASSERT_EQ(memcmp(qItem.packet.payload, helpText, strlen(helpText)), 0);
  return true;
}

// ----------------------------------------------------------------------------
// 7. Phase 5 Companion Codec & Biometric Emergency (0x10)
// ----------------------------------------------------------------------------
static bool test_companion_protocol() {
  UMBiometricEmergencyPayload bio;
  bio.eventType = UM_BIO_FALL_DETECTED;
  bio.heartRateBpm = 142;
  bio.confidencePct = 95;
  bio.reserved = 0;
  bio.latE7 = 523676000;
  bio.lonE7 = 49041000;
  bio.timestampUtc = 1796661600u;

  uint8_t frame[128];
  size_t frameLen = UMCompanionCodec::encodeFrame(
    UM_PAYLOAD_BIOMETRIC_EMERGENCY,
    UM_COMP_CH_EMERGENCY_112,
    reinterpret_cast<const uint8_t*>(&bio),
    sizeof(bio),
    frame,
    sizeof(frame)
  );
  ASSERT_EQ(frameLen, sizeof(UMCompanionFrameHeader) + sizeof(UMBiometricEmergencyPayload) + 2);

  UMCompanionFrameHeader hdr;
  uint8_t decoded[64];
  ASSERT_TRUE(UMCompanionCodec::decodeFrame(frame, frameLen, &hdr, decoded, sizeof(decoded)));
  ASSERT_EQ(hdr.sensorType, SENSOR_TYPE_BIOMETRIC_EMERGENCY);
  ASSERT_EQ(hdr.targetChannel, UM_COMP_CH_EMERGENCY_112);

  UMBiometricEmergencyPayload parsedBio;
  ASSERT_TRUE(UMCompanionCodec::validateBiometricPayload(decoded, hdr.payloadLen, &parsedBio));
  ASSERT_EQ(parsedBio.heartRateBpm, 142);
  ASSERT_EQ(parsedBio.latE7, 523676000);

  frame[frameLen - 1] ^= 0xFF;
  ASSERT_TRUE(!UMCompanionCodec::decodeFrame(frame, frameLen, &hdr, decoded, sizeof(decoded)));
  return true;
}

// ----------------------------------------------------------------------------
// 8. Public Channel 1 & MAC-Keyed WijkDirectory (5-minute discovery)
// ----------------------------------------------------------------------------
static bool test_public_channel_1_and_wijk_directory() {
  UMCryptoChannel pub1 = UMCrypto::createPublic1Channel();
  UMCryptoChannel ch112 = UMCrypto::createEmergency112Channel();
  ASSERT_TRUE(pub1.valid);
  ASSERT_TRUE(UMCrypto::isPublicChannelName(pub1.channelName));
  ASSERT_TRUE(!pub1.isEmergency);
  ASSERT_TRUE(pub1.channelHash != ch112.channelHash);

  WijkDirectory dir;
  ASSERT_EQ(dir.count(), 0u);

  UMWijkBeaconPayload b1 = {};
  umMacCopy(b1.wijkMac, MAC_WIJK1);
  strcpy(b1.wijkName, "Wijk-1");
  b1.latE7 = 523676000;
  b1.lonE7 = 49041000;
  b1.role = MESH_WTW_GATEWAY;
  b1.hops = 1;
  b1.clientCount = 3;

  ASSERT_TRUE(dir.upsert(b1, 1000));
  ASSERT_EQ(dir.count(), 1u);

  b1.clientCount = 5;
  ASSERT_TRUE(dir.upsert(b1, 301000));
  ASSERT_EQ(dir.count(), 1u);
  const UMWijkEntry* e1 = dir.find(MAC_WIJK1);
  ASSERT_TRUE(e1 != nullptr);
  ASSERT_EQ(e1->responseCount, 2u);
  ASSERT_EQ(e1->clientCount, 5);
  ASSERT_EQ(strcmp(e1->wijkName, "Wijk-1"), 0);
  ASSERT_TRUE(e1->latitude() > 52.36f && e1->latitude() < 52.37f);

  UMWijkBeaconPayload b2 = {};
  umMacCopy(b2.wijkMac, MAC_WIJK2);
  strcpy(b2.wijkName, "Wijk-2");
  b2.latE7 = 520907000;
  b2.lonE7 = 51214000;
  b2.role = MESH_WTW_GATEWAY;
  ASSERT_TRUE(dir.upsert(b2, 302000));
  ASSERT_EQ(dir.count(), 2u);
  ASSERT_TRUE(dir.find(MAC_WIJK2) != nullptr);
  return true;
}

// ----------------------------------------------------------------------------
// 9. ClientDirectory: Track Last 25 Active Clients with LRU Eviction
// ----------------------------------------------------------------------------
static bool test_client_directory_last_25() {
  ClientDirectory cdir;
  ASSERT_EQ(cdir.count(), 0u);

  // Reject zero and broadcast MACs
  ASSERT_TRUE(!cdir.upsert(MAC_ZERO, "zero", 100));
  ASSERT_TRUE(!cdir.upsert(MAC_BCAST, "bcast", 100));
  ASSERT_EQ(cdir.count(), 0u);

  // Fill up to 25 clients
  for (uint8_t i = 1; i <= UM_MAX_ACTIVE_CLIENTS; i++) {
    uint8_t cmac[6] = {0xAA, 0xBB, 0xCC, 0x00, 0x01, i};
    char nm[16];
    snprintf(nm, sizeof(nm), "Sensor-%u", (unsigned)i);
    ASSERT_TRUE(cdir.upsert(cmac, nm, (uint32_t)i * 1000u));
  }
  ASSERT_EQ(cdir.count(), 25u);

  // Updating client #1 refreshes lastSeenMs & increments msgCount without changing count
  uint8_t c1[6] = {0xAA, 0xBB, 0xCC, 0x00, 0x01, 1};
  ASSERT_TRUE(cdir.upsert(c1, nullptr, 99000u));
  ASSERT_EQ(cdir.count(), 25u);
  const UMClientEntry* e1 = cdir.find(c1);
  ASSERT_TRUE(e1 != nullptr);
  ASSERT_EQ(e1->msgCount, 2u);
  ASSERT_EQ(strcmp(e1->nodeName, "Sensor-1"), 0); // Name preserved when nullptr passed

  // Adding 26th client must evict the oldest (client #2 @ 2000ms), keeping #1 (@ 99000ms)!
  uint8_t c26[6] = {0xAA, 0xBB, 0xCC, 0x00, 0x01, 26};
  ASSERT_TRUE(cdir.upsert(c26, "Sensor-26", 100000u));
  ASSERT_EQ(cdir.count(), 25u);
  ASSERT_TRUE(cdir.find(c1) != nullptr);
  ASSERT_TRUE(cdir.find(c26) != nullptr);
  uint8_t c2[6] = {0xAA, 0xBB, 0xCC, 0x00, 0x01, 2};
  ASSERT_TRUE(cdir.find(c2) == nullptr);
  return true;
}

// ----------------------------------------------------------------------------
// 10. Distance-Vector 2-Hop Routing, Direct Delivery & Off-Path Silence
// ----------------------------------------------------------------------------
static bool test_distance_vector_2hop_and_next_hop_routing() {
  const uint8_t MAC_W1[6] = {0x24, 0x0A, 0xC4, 0x00, 0x00, 0x01};
  const uint8_t MAC_W2[6] = {0x24, 0x0A, 0xC4, 0x00, 0x00, 0x02};
  const uint8_t MAC_W3[6] = {0x24, 0x0A, 0xC4, 0x00, 0x00, 0x03};
  const uint8_t MAC_W4[6] = {0x24, 0x0A, 0xC4, 0x00, 0x00, 0x04};
  const uint8_t MAC_WX[6] = {0x24, 0x0A, 0xC4, 0x00, 0x00, 0x0A}; // Off-path neighbor of W1
  const uint8_t MAC_W99[6] = {0x24, 0x0A, 0xC4, 0x00, 0x00, 0x99}; // Unknown Wijk

  // Topology: WX <-> W1 <-> W2 <-> W3 <-> W4
  WijkDirectory dirW1, dirW2, dirW3, dirWX;

  // W2 knows direct W1(1h), W3(1h), and indirect W4(2h via W3)
  UMWijkBeaconPayload b3 = {};
  umMacCopy(b3.wijkMac, MAC_W3);
  strcpy(b3.wijkName, "Wijk-3");
  b3.hops = 1;
  ASSERT_TRUE(dirW2.upsert(b3, 1000, MAC_W3, -60));
  ASSERT_TRUE(dirW2.upsertIndirectRoute(MAC_W4, MAC_W3, 2, "Wijk-4", 1000, -60));

  // W2 exports its 1-hop & 2-hop neighbors into a beacon for W1
  UMWijkNeighborAdv ads[UM_BEACON_MAX_NEIGHBORS];
  uint8_t nAds = dirW2.fillNeighborAds(ads, MAC_W1, 2);
  ASSERT_EQ(nAds, 2);
  ASSERT_TRUE(umMacEqual(ads[0].wijkMac, MAC_W3)); // 1-hop comes first
  ASSERT_EQ(ads[0].hops, 1);
  ASSERT_TRUE(umMacEqual(ads[1].wijkMac, MAC_W4)); // 2-hop comes second
  ASSERT_EQ(ads[1].hops, 2);

  // W1 learns W2(1h direct), W3(2h via W2), W4(3h via W2)
  UMWijkBeaconPayload b2 = {};
  umMacCopy(b2.wijkMac, MAC_W2);
  strcpy(b2.wijkName, "Wijk-2");
  b2.hops = 1;
  ASSERT_TRUE(dirW1.upsert(b2, 2000, MAC_W2, -55));
  for (uint8_t i = 0; i < nAds; i++) {
    ASSERT_TRUE(dirW1.upsertIndirectRoute(ads[i].wijkMac, MAC_W2, (uint8_t)(ads[i].hops + 1), ads[i].wijkName, 2000, -55));
  }

  uint8_t nh[6] = {0};
  uint8_t hops = 0;
  ASSERT_TRUE(dirW1.resolveNextHop(MAC_W2, nh, &hops));
  ASSERT_TRUE(umMacEqual(nh, MAC_W2) && hops == 1);
  ASSERT_TRUE(dirW1.resolveNextHop(MAC_W3, nh, &hops));
  ASSERT_TRUE(umMacEqual(nh, MAC_W2) && hops == 2);
  ASSERT_TRUE(dirW1.resolveNextHop(MAC_W4, nh, &hops));
  ASSERT_TRUE(umMacEqual(nh, MAC_W2) && hops == 3);
  ASSERT_TRUE(!dirW1.resolveNextHop(MAC_W99, nh, &hops));

  // Worse 3-hop route for W2 must NOT overwrite fresh 1-hop route!
  ASSERT_TRUE(!dirW1.upsertIndirectRoute(MAC_W2, MAC_WX, 3, "Wijk-2", 3000, -80));
  ASSERT_TRUE(dirW1.resolveNextHop(MAC_W2, nh, &hops));
  ASSERT_TRUE(umMacEqual(nh, MAC_W2) && hops == 1);

  // --- Test WTWRouter Directed Multi-Hop Forwarding (W1 -> W2 -> W3) & Off-Path Silence (WX) ---
  UMCryptoChannel pub1 = UMCrypto::createPublic1Channel();
  UMNodeConfig cfg;
  UMConfig::loadDefaults(cfg);
  cfg.loraBand = 2; // 868 MHz ISM
  cfg.maxLoRaHops = 3;

  WTWRouter rW1, rW2, rW3, rWX;
  rW1.begin(cfg, MAC_W1, pub1, &dirW1);
  rW2.begin(cfg, MAC_W2, pub1, &dirW2);
  rW3.begin(cfg, MAC_W3, pub1, &dirW3);
  rWX.begin(cfg, MAC_WX, pub1, &dirWX);

  // W1 originates packet for W3 (2 hops away via W2)
  MeshPacketV2 pktToW3;
  umInitPacketV2(&pktToW3, pub1.channelHash, 5001, MAC_W1, MAC_W3, 3, UM_PAYLOAD_CHAT_TEXT, UM_FLAG_WTW_ROUTABLE);
  const char* msg = "Hello Wijk-3 via Wijk-2";
  UMCrypto::encryptPacketPayload(pub1, &pktToW3, reinterpret_cast<const uint8_t*>(msg), strlen(msg));
  ASSERT_TRUE(rW1.routeLocalToLoRa(pktToW3, 5000));

  PriorityPacketQueue::Item hop1;
  ASSERT_TRUE(rW1.loraTxQueue().pop(&hop1));
  ASSERT_TRUE(umMacEqual(hop1.packet.nextHopWijkMac, MAC_W2)); // Directed to W2!

  // Off-path WX hears hop1 over LoRa -> MUST stay silent (droppedNotNextHop)!
  ASSERT_TRUE(!rWX.routeLoRaToLocal(hop1.packet, 5010));
  ASSERT_EQ(rWX.stats().droppedNotNextHop, 1u);
  ASSERT_EQ(rWX.stats().relayedLoRa, 0u);

  // W2 hears hop1 over LoRa -> recognizes itself as nextHop, rewrites nextHop=W3 (direct!), and relays!
  ASSERT_TRUE(rW2.routeLoRaToLocal(hop1.packet, 5020));
  ASSERT_EQ(rW2.stats().injectedToMesh, 0u); // Not final destination
  ASSERT_EQ(rW2.stats().relayedLoRa, 1u);

  PriorityPacketQueue::Item hop2;
  ASSERT_TRUE(rW2.loraTxQueue().pop(&hop2));
  ASSERT_TRUE(umMacEqual(hop2.packet.nextHopWijkMac, MAC_W3)); // Direct delivery to W3!
  ASSERT_EQ(umGetHopCount(hop2.packet.hops), 2);

  // W3 receives hop2 -> delivers locally and stops relaying!
  ASSERT_TRUE(rW3.routeLoRaToLocal(hop2.packet, 5030));
  ASSERT_EQ(rW3.stats().injectedToMesh, 1u);
  ASSERT_EQ(rW3.stats().relayedLoRa, 0u);

  // --- Test Fallback Flood for Unknown Wijk (MAC_W99) ---
  MeshPacketV2 pktUnknown;
  umInitPacketV2(&pktUnknown, pub1.channelHash, 5002, MAC_W1, MAC_W99, 3, UM_PAYLOAD_CHAT_TEXT, UM_FLAG_WTW_ROUTABLE);
  UMCrypto::encryptPacketPayload(pub1, &pktUnknown, reinterpret_cast<const uint8_t*>(msg), strlen(msg));
  ASSERT_TRUE(rW1.routeLocalToLoRa(pktUnknown, 6000));

  PriorityPacketQueue::Item floodHop;
  ASSERT_TRUE(rW1.loraTxQueue().pop(&floodHop));
  ASSERT_TRUE(umMacIsBroadcast(floodHop.packet.nextHopWijkMac)); // Unknown -> FF..FF flood!

  // Both W2 and WX try to forward unknown Wijk up to maxHops!
  ASSERT_TRUE(rW2.routeLoRaToLocal(floodHop.packet, 6010));
  ASSERT_EQ(rW2.stats().relayedLoRa, 2u);
  ASSERT_TRUE(rWX.routeLoRaToLocal(floodHop.packet, 6010));
  ASSERT_EQ(rWX.stats().relayedLoRa, 1u);
  return true;
}

// ----------------------------------------------------------------------------
// 11. HMAC-SHA256 RFC 4231 Vector, Encrypt-then-MAC Tamper Rejection & bootCount
// ----------------------------------------------------------------------------
static bool test_hmac_sha256_and_mic_tamper() {
  // RFC 4231 Test Case 2: key = "Jefe", data = "what do ya want for nothing?"
  const uint8_t key[]  = {'J','e','f','e'};
  const uint8_t data[] = "what do ya want for nothing?";
  const uint8_t expected[32] = {
    0x5b,0xdc,0xc1,0x46,0xbf,0x60,0x75,0x4e,0x6a,0x04,0x24,0x26,0x08,0x95,0x75,0xc7,
    0x5a,0x00,0x3f,0x08,0x9d,0x27,0x39,0x83,0x9d,0xec,0x58,0xb9,0x64,0xec,0x38,0x43
  };
  uint8_t macOut[32] = {0};
  UMCrypto::hmacSha256(key, sizeof(key), data, sizeof(data) - 1, macOut);
  ASSERT_EQ(memcmp(macOut, expected, 32), 0);

  // Encrypt-then-MAC packet roundtrip
  UMCryptoChannel ch = UMCrypto::createChannel("private-868", "salt-x", "NetSecret-2026");
  ASSERT_TRUE(ch.valid);
  ASSERT_TRUE(memcmp(ch.key, ch.authKey, 16) != 0); // Encryption & auth keys MUST be distinct

  const char* msg = "868MHz Authenticated Payload";
  MeshPacketV2 pkt;
  umInitPacketV2(&pkt, ch.channelHash, 42u, MAC_WIJK1, MAC_WIJK2, 3,
                 UM_PAYLOAD_CHAT_TEXT, UM_FLAG_WTW_ROUTABLE, 4, MAC_WIJK2, 7);
  umMacCopy(pkt.srcMac, MAC_CLIENT);
  umMacCopy(pkt.destMac, MAC_BCAST);
  pkt.appId = 0x01;
  ASSERT_TRUE(UMCrypto::encryptPacketPayload(ch, &pkt, reinterpret_cast<const uint8_t*>(msg), strlen(msg)));
  ASSERT_TRUE(UMCrypto::verifyPacketMic(ch, &pkt));

  uint8_t plain[UM_MAX_PAYLOAD_SIZE + 1];
  size_t plainLen = 0;

  // 1) Mutating routing fields (nextHopWijkMac, hops, ttl) MUST STILL PASS MIC (multi-hop relays!)
  MeshPacketV2 relayed = pkt;
  umMacCopy(relayed.nextHopWijkMac, MAC_BCAST);
  umIncrementHopCount(&relayed);
  relayed.ttl = 2;
  ASSERT_TRUE(UMCrypto::verifyPacketMic(ch, &relayed));
  ASSERT_TRUE(UMCrypto::decryptPacketPayload(ch, &relayed, plain, &plainLen));
  ASSERT_EQ(plainLen, strlen(msg));
  ASSERT_EQ(memcmp(plain, msg, strlen(msg)), 0);

  // 2) Flipping 1 bit in ciphertext payload MUST be rejected!
  MeshPacketV2 badPayload = pkt;
  badPayload.payload[0] ^= 0x01;
  ASSERT_TRUE(!UMCrypto::verifyPacketMic(ch, &badPayload));
  ASSERT_TRUE(!UMCrypto::decryptPacketPayload(ch, &badPayload, plain, &plainLen));

  // 3) Flipping 1 bit in immutable header fields MUST be rejected!
  MeshPacketV2 badSrc = pkt;
  badSrc.srcMac[5] ^= 0x01;
  ASSERT_TRUE(!UMCrypto::verifyPacketMic(ch, &badSrc));

  MeshPacketV2 badTargetWijk = pkt;
  badTargetWijk.targetWijkMac[5] ^= 0x01;
  ASSERT_TRUE(!UMCrypto::verifyPacketMic(ch, &badTargetWijk));

  MeshPacketV2 badBoot = pkt;
  badBoot.bootCount ^= 0x0001;
  ASSERT_TRUE(!UMCrypto::verifyPacketMic(ch, &badBoot));

  MeshPacketV2 badMic = pkt;
  badMic.mic[7] ^= 0x80;
  ASSERT_TRUE(!UMCrypto::verifyPacketMic(ch, &badMic));

  // 4) Nonce freshness: different bootCount produces different ciphertext for identical messageId & plaintext
  MeshPacketV2 pktBoot8;
  umInitPacketV2(&pktBoot8, ch.channelHash, 42u, MAC_WIJK1, MAC_WIJK2, 3,
                 UM_PAYLOAD_CHAT_TEXT, UM_FLAG_WTW_ROUTABLE, 4, MAC_WIJK2, 8);
  umMacCopy(pktBoot8.srcMac, MAC_CLIENT);
  umMacCopy(pktBoot8.destMac, MAC_BCAST);
  pktBoot8.appId = 0x01;
  ASSERT_TRUE(UMCrypto::encryptPacketPayload(ch, &pktBoot8, reinterpret_cast<const uint8_t*>(msg), strlen(msg)));
  ASSERT_TRUE(memcmp(pkt.payload, pktBoot8.payload, strlen(msg)) != 0);
  return true;
}

// ----------------------------------------------------------------------------
// 12. Private Network Key Isolation, BootCount Persistence & LockStatusPage
// ----------------------------------------------------------------------------
static bool test_network_key_isolation_and_config_security() {
  UMCryptoChannel chDefault = UMCrypto::createChannel("garden", "salt");
  UMCryptoChannel chNetA    = UMCrypto::createChannel("garden", "salt", "SecretNetworkKey-Alpha");
  UMCryptoChannel chNetB    = UMCrypto::createChannel("garden", "salt", "SecretNetworkKey-Beta");

  ASSERT_TRUE(chDefault.channelHash != chNetA.channelHash);
  ASSERT_TRUE(chNetA.channelHash != chNetB.channelHash);
  ASSERT_TRUE(memcmp(chNetA.key, chNetB.key, 16) != 0);
  ASSERT_TRUE(memcmp(chNetA.authKey, chNetB.authKey, 16) != 0);

  // Verify UMConfig persists networkKey, lockStatusPage, and monotonic bootCount
  UMConfig::clearMockStorage();
  uint16_t b1 = UMConfig::incrementBootCount();
  uint16_t b2 = UMConfig::incrementBootCount();
  ASSERT_TRUE(b1 >= 1 && b2 == (uint16_t)(b1 + 1));

  UMConfig cfg;
  UMNodeConfig custom;
  UMConfig::loadDefaults(custom);
  strcpy(custom.networkKey, "MyPrivateMeshKey2026");
  custom.lockStatusPage = true;
  ASSERT_TRUE(cfg.save(custom));

  UMConfig reloaded;
  ASSERT_TRUE(reloaded.load());
  ASSERT_EQ(strcmp(reloaded.data().networkKey, "MyPrivateMeshKey2026"), 0);
  ASSERT_TRUE(reloaded.data().lockStatusPage);
  ASSERT_TRUE(reloaded.reset());
  return true;
}

// ----------------------------------------------------------------------------
// 13. Per-Sender SeenMessageCache & Malformed/Boundary Packet Fuzzing
// ----------------------------------------------------------------------------
static bool test_admin_command_sign_verify() {
  const uint8_t rpt[6] = {0xC8, 0x5E, 0x8A, 0xA1, 0x40, 0x21};
  const uint8_t other[6] = {0xC8, 0x5E, 0x8A, 0xA1, 0x40, 0x22};
  uint8_t key[UM_ADMIN_KEY_SIZE], wrong[UM_ADMIN_KEY_SIZE], again[UM_ADMIN_KEY_SIZE];
  umAdminKey("roof-secret", key);
  umAdminKey("roof-secreT", wrong);
  umAdminKey("roof-secret", again);
  ASSERT_TRUE(memcmp(key, again, sizeof key) == 0);   // same passphrase, same key on gateway and repeater
  ASSERT_TRUE(memcmp(key, wrong, sizeof key) != 0);
  ASSERT_EQ(sizeof(UMAdminPayload), 28u);

  UMAdminPayload p, out;
  umAdminSign(key, UM_ADMIN_OP_DFU_BLE, 1765900000UL, rpt, p);
  const uint8_t* raw = reinterpret_cast<const uint8_t*>(&p);
  ASSERT_TRUE(umAdminVerify(key, raw, sizeof p, rpt, out));
  ASSERT_EQ(out.op, UM_ADMIN_OP_DFU_BLE);
  ASSERT_EQ(out.counter, 1765900000UL);
  ASSERT_TRUE(!umAdminVerify(wrong, raw, sizeof p, rpt, out));     // wrong key
  ASSERT_TRUE(!umAdminVerify(key, raw, sizeof p, other, out));     // meant for another repeater
  ASSERT_TRUE(!umAdminVerify(key, raw, sizeof p - 1, rpt, out));   // truncated
  UMAdminPayload t = p;
  t.op = UM_ADMIN_OP_REBOOT;                                       // op changed in flight
  ASSERT_TRUE(!umAdminVerify(key, reinterpret_cast<const uint8_t*>(&t), sizeof t, rpt, out));
  t = p;
  t.counter++;                                                     // counter changed in flight
  ASSERT_TRUE(!umAdminVerify(key, reinterpret_cast<const uint8_t*>(&t), sizeof t, rpt, out));
  return true;
}

static bool test_seen_cache_srcmac_and_malformed_packets() {
  // Default 10-minute expiry & 128-entry capacity keyed on (messageId, payloadType, srcMac)
  SeenMessageCache cache;
  ASSERT_EQ(SeenMessageCache::CAPACITY, 128u);

  const uint8_t srcA[6] = {0xAA, 0x00, 0x00, 0x00, 0x00, 0x01};
  const uint8_t srcB[6] = {0xAA, 0x00, 0x00, 0x00, 0x00, 0x02};

  // Two distinct nodes using messageId=1 MUST NOT suppress each other!
  ASSERT_TRUE(!cache.checkAndMark(1, UM_PAYLOAD_DATA, srcA, 1000));
  ASSERT_TRUE(!cache.checkAndMark(1, UM_PAYLOAD_DATA, srcB, 1000));
  ASSERT_TRUE(cache.checkAndMark(1, UM_PAYLOAD_DATA, srcA, 5000));
  ASSERT_TRUE(cache.checkAndMark(1, UM_PAYLOAD_DATA, srcB, 5000));
  // Still seen at 9m 59s, expired after 10m (600,000 ms)
  ASSERT_TRUE(cache.isSeen(1, UM_PAYLOAD_DATA, srcA, 600999));
  ASSERT_TRUE(!cache.isSeen(1, UM_PAYLOAD_DATA, srcA, 601001));

  // A rebooted sender starts its message IDs at 1 again with the next boot count: not a duplicate
  SeenMessageCache boot;
  ASSERT_TRUE(!boot.checkAndMark(2, UM_PAYLOAD_DATA, srcA, 1000, 40));
  ASSERT_TRUE(boot.checkAndMark(2, UM_PAYLOAD_DATA, srcA, 2000, 40));    // same boot: duplicate
  ASSERT_TRUE(!boot.checkAndMark(2, UM_PAYLOAD_DATA, srcA, 3000, 41));   // after reboot: new packet
  ASSERT_TRUE(boot.isSeen(2, UM_PAYLOAD_DATA, srcA, 4000, 41));

  // Malformed / boundary packet checks
  uint8_t tiny[4] = {0x20, 0x00, 0x00, 0x00};
  ASSERT_TRUE(!umIsValidPacketV2(nullptr, 60));
  ASSERT_TRUE(!umIsValidPacketV2(tiny, sizeof(tiny)));

  MeshPacketV2 badLenPkt;
  umInitPacketV2(&badLenPkt, 0x1234, 1, MAC_WIJK1, MAC_WIJK2, 3, UM_PAYLOAD_DATA);
  badLenPkt.payloadLen = UM_MAX_PAYLOAD_SIZE + 1; // Out of bounds!
  ASSERT_TRUE(!umIsValidPacketV2(reinterpret_cast<const uint8_t*>(&badLenPkt), sizeof(badLenPkt)));

  // Truncated packet (payloadLen says 20, but only header bytes provided)
  badLenPkt.payloadLen = 20;
  ASSERT_TRUE(!umIsValidPacketV2(reinterpret_cast<const uint8_t*>(&badLenPkt), UM_V2_HEADER_SIZE));

  // Oversized / truncated HAM frame decode must fail safely
  MeshPacketV2 outPkt;
  char cs[16];
  ASSERT_TRUE(!umDecodeHamFrame(tiny, sizeof(tiny), cs, sizeof(cs), &outPkt));

  // Verify decrypt fails cleanly on oversized payloadLen
  UMCryptoChannel pub1 = UMCrypto::createPublic1Channel();
  badLenPkt.payloadLen = UM_MAX_PAYLOAD_SIZE + 5;
  uint8_t outBuf[UM_MAX_PAYLOAD_SIZE];
  size_t outLen = 0;
  ASSERT_TRUE(!UMCrypto::verifyPacketMic(pub1, &badLenPkt));
  ASSERT_TRUE(!UMCrypto::decryptPacketPayload(pub1, &badLenPkt, outBuf, &outLen));
  return true;
}

// ----------------------------------------------------------------------------
// 14. ESP-NOW Cluster Mode: 433 <-> 868 Cross-Band Bridging, HAM Safety & Config
// ----------------------------------------------------------------------------
static bool test_cluster_directory_and_cross_band_bridging() {
  ASSERT_TRUE(sizeof(UMClusterBeaconPayload) <= UM_MAX_PAYLOAD_SIZE);

  const uint8_t MAC_GW433[6]   = {0x24, 0x0A, 0xC4, 0x10, 0x04, 0x33};
  const uint8_t MAC_GW868[6]   = {0x24, 0x0A, 0xC4, 0x10, 0x08, 0x68};
  const uint8_t MAC_MQTT[6]    = {0x24, 0x0A, 0xC4, 0x10, 0x00, 0x01};
  const uint8_t MAC_REM433[6]  = {0x24, 0x0A, 0xC4, 0x99, 0x04, 0x33};
  const uint8_t MAC_REM868[6]  = {0x24, 0x0A, 0xC4, 0x99, 0x08, 0x68};

  // 1) ClusterDirectory upsert, queries & stale pruning
  ClusterDirectory cl433, cl868;
  UMClusterBeaconPayload b868 = {};
  umMacCopy(b868.peerMac, MAC_GW868);
  b868.role = MESH_WTW_GATEWAY;
  b868.loraBand = 2;
  b868.flags = UM_CLUSTER_FLAG_LORA_ACTIVE;
  strcpy(b868.clusterName, "home");
  strcpy(b868.nodeName, "GW-868");

  UMClusterBeaconPayload bMqtt = {};
  umMacCopy(bMqtt.peerMac, MAC_MQTT);
  bMqtt.role = MESH_COORDINATOR;
  bMqtt.loraBand = 0;
  bMqtt.flags = UM_CLUSTER_FLAG_MQTT_ONLINE;
  strcpy(bMqtt.clusterName, "home");
  strcpy(bMqtt.nodeName, "MQTT-Coord");

  ASSERT_TRUE(cl433.upsert(b868, 1000, -45));
  ASSERT_TRUE(cl433.upsert(bMqtt, 1000, -40));
  ASSERT_EQ(cl433.count(), 2u);
  ASSERT_TRUE(cl433.hasBand(2));
  ASSERT_TRUE(!cl433.hasBand(1));
  ASSERT_TRUE(cl433.hasMqttCoordinator());
  ASSERT_TRUE(cl433.hasLoRaGateway());

  UMClusterBeaconPayload b433 = {};
  umMacCopy(b433.peerMac, MAC_GW433);
  b433.role = MESH_WTW_GATEWAY;
  b433.loraBand = 1;
  b433.flags = UM_CLUSTER_FLAG_LORA_ACTIVE | UM_CLUSTER_FLAG_HAM_112;
  strcpy(b433.clusterName, "home");
  strcpy(b433.nodeName, "GW-433");
  ASSERT_TRUE(cl868.upsert(b433, 1000, -45));
  ASSERT_TRUE(cl868.upsert(bMqtt, 1000, -40));
  ASSERT_TRUE(cl868.hasBand(1));

  // 2) Route tables: GW-433 knows REM433 direct & REM868 via GW-868; GW-868 knows REM868 direct & REM433 via GW-433
  WijkDirectory dir433, dir868;
  UMWijkBeaconPayload wRem433 = {};
  umMacCopy(wRem433.wijkMac, MAC_REM433);
  strcpy(wRem433.wijkName, "Rem-433");
  wRem433.hops = 1;
  dir433.upsert(wRem433, 1000, MAC_REM433, -70);
  dir433.upsertIndirectRoute(MAC_REM868, MAC_GW868, 2, "Rem-868", 1000, -45);

  UMWijkBeaconPayload wRem868 = {};
  umMacCopy(wRem868.wijkMac, MAC_REM868);
  strcpy(wRem868.wijkName, "Rem-868");
  wRem868.hops = 1;
  dir868.upsert(wRem868, 1000, MAC_REM868, -65);
  dir868.upsertIndirectRoute(MAC_REM433, MAC_GW433, 2, "Rem-433", 1000, -45);

  UMCryptoChannel pub1 = UMCrypto::createPublic1Channel();
  UMCryptoChannel priv = UMCrypto::createChannel("private-ops", "salt-p", "SecretNet");

  UMNodeConfig cfg433, cfg868;
  UMConfig::loadDefaults(cfg433);
  cfg433.loraBand = 1;
  strcpy(cfg433.callsign, "PD8JO");
  cfg433.hamEmergency112Relay = true;
  cfg433.clusterMode = true;
  strcpy(cfg433.clusterName, "home");

  UMConfig::loadDefaults(cfg868);
  cfg868.loraBand = 2;
  cfg868.clusterMode = true;
  strcpy(cfg868.clusterName, "home");

  WTWRouter r433, r868;
  r433.begin(cfg433, MAC_GW433, pub1, &dir433, &cl433);
  r868.begin(cfg868, MAC_GW868, priv, &dir868, &cl868);

  // --- A) 433 MHz HAM -> ESP-NOW Cluster -> 868 MHz ISM ---
  MeshPacketV2 pkt433to868;
  umInitPacketV2(&pkt433to868, pub1.channelHash, 7001, MAC_REM433, MAC_REM868, 3,
                 UM_PAYLOAD_CHAT_TEXT, UM_FLAG_WTW_ROUTABLE | UM_FLAG_UNENCRYPTED_HAM, 4, MAC_GW433, 1);
  umMacCopy(pkt433to868.srcMac, MAC_CLIENT);
  const char* msg1 = "Cross-band 433->868 hello";
  memcpy(pkt433to868.payload, msg1, strlen(msg1));
  pkt433to868.payloadLen = (uint8_t)strlen(msg1);
  UMCrypto::computePacketMic(pub1, &pkt433to868, pkt433to868.mic);

  ASSERT_TRUE(r433.routeLoRaToLocal(pkt433to868, 2000, true));
  ASSERT_EQ(r433.stats().injectedToMesh, 1u);
  ASSERT_EQ(r433.stats().clusterBridged, 1u);
  ASSERT_EQ(r433.stats().relayedLoRa, 0u); // Did NOT waste 433 airtime; handed off to GW-868 over ESP-NOW!

  PriorityPacketQueue::Item bridgedEspNow;
  ASSERT_TRUE(r433.meshInjectQueue().pop(&bridgedEspNow));
  ASSERT_TRUE(!umHasFlag(&bridgedEspNow.packet, UM_FLAG_UNENCRYPTED_HAM)); // Re-encrypted for ESP-NOW & 868!
  ASSERT_TRUE(UMCrypto::verifyPacketMic(pub1, &bridgedEspNow.packet));

  // GW-868 picks it up from ESP-NOW and routes onto 868 MHz LoRa directly to MAC_REM868!
  ASSERT_TRUE(r868.routeLocalToLoRa(bridgedEspNow.packet, 2010, false));
  ASSERT_EQ(r868.stats().forwardedToLoRa, 1u);
  PriorityPacketQueue::Item out868;
  ASSERT_TRUE(r868.loraTxQueue().pop(&out868));
  ASSERT_TRUE(umMacEqual(out868.packet.nextHopWijkMac, MAC_REM868));

  // --- B) 868 MHz Private Channel -> ESP-NOW Cluster -> MUST BE BLOCKED on 433 MHz HAM! ---
  MeshPacketV2 priv868;
  umInitPacketV2(&priv868, priv.channelHash, 7002, MAC_REM868, MAC_REM433, 3,
                 UM_PAYLOAD_DATA, UM_FLAG_WTW_ROUTABLE, 4, MAC_GW868, 1);
  umMacCopy(priv868.srcMac, MAC_CLIENT);
  const char* secret = "TopSecret868Only";
  UMCrypto::encryptPacketPayload(priv, &priv868, reinterpret_cast<const uint8_t*>(secret), strlen(secret));

  ASSERT_TRUE(r868.routeLoRaToLocal(priv868, 3000, false));
  ASSERT_TRUE(r868.meshInjectQueue().pop(&bridgedEspNow));
  // GW-433 MUST reject private encrypted channel from 433 MHz HAM!
  ASSERT_TRUE(!r433.routeLocalToLoRa(bridgedEspNow.packet, 3010, false));

  // --- C) 868 MHz Public Ch 1 -> ESP-NOW Cluster -> 433 MHz HAM plaintext ---
  MeshPacketV2 pub868;
  umInitPacketV2(&pub868, pub1.channelHash, 7003, MAC_REM868, MAC_REM433, 3,
                 UM_PAYLOAD_CHAT_TEXT, UM_FLAG_WTW_ROUTABLE, 4, MAC_GW868, 1);
  umMacCopy(pub868.srcMac, MAC_CLIENT);
  const char* msg2 = "Cross-band 868->433 public";
  UMCrypto::encryptPacketPayload(pub1, &pub868, reinterpret_cast<const uint8_t*>(msg2), strlen(msg2));

  ASSERT_TRUE(r868.routeLoRaToLocal(pub868, 4000, false));
  ASSERT_TRUE(r868.meshInjectQueue().pop(&bridgedEspNow));
  ASSERT_TRUE(r433.routeLocalToLoRa(bridgedEspNow.packet, 4010, false));
  PriorityPacketQueue::Item out433;
  ASSERT_TRUE(r433.loraTxQueue().pop(&out433));
  ASSERT_TRUE(umHasFlag(&out433.packet, UM_FLAG_UNENCRYPTED_HAM));
  ASSERT_EQ(memcmp(out433.packet.payload, msg2, strlen(msg2)), 0);

  // --- D) Loop prevention: packet originating from cluster peer MAC_MQTT returning over LoRa is dropped! ---
  MeshPacketV2 echoFromCluster = pub868;
  umMacCopy(echoFromCluster.originWijkMac, MAC_MQTT);
  echoFromCluster.messageId = 7004;
  ASSERT_TRUE(!r868.routeLoRaToLocal(echoFromCluster, 5000, false));

  // --- E) Cluster Mode OFF disables transit bridging into local ESP-NOW ---
  cfg433.clusterMode = false;
  r433.begin(cfg433, MAC_GW433, pub1, &dir433, &cl433);
  pkt433to868.messageId = 7005;
  UMCrypto::computePacketMic(pub1, &pkt433to868, pkt433to868.mic);
  r433.routeLoRaToLocal(pkt433to868, 6000, true);
  ASSERT_EQ(r433.stats().injectedToMesh, 0u);
  ASSERT_EQ(r433.stats().clusterBridged, 0u);

  // --- F) Stale peer pruning & UMConfig persistence of clusterMode / clusterName / loraWtwEnabled ---
  cl433.pruneStale(200000, UM_CLUSTER_PEER_STALE_MS);
  ASSERT_EQ(cl433.count(), 0u);

  UMConfig::clearMockStorage();
  UMConfig cfgStore;
  UMNodeConfig c;
  UMConfig::loadDefaults(c);
  ASSERT_TRUE(c.clusterMode);
  ASSERT_EQ(strcmp(c.clusterName, "default"), 0);
  ASSERT_TRUE(c.loraWtwEnabled);
  c.clusterMode = false;
  strcpy(c.clusterName, "wijk-hub");
  c.loraWtwEnabled = false;
  c.standaloneCoordinator = true;
  ASSERT_TRUE(cfgStore.save(c));
  UMConfig reloaded;
  ASSERT_TRUE(reloaded.load());
  ASSERT_TRUE(!reloaded.data().clusterMode);
  ASSERT_EQ(strcmp(reloaded.data().clusterName, "wijk-hub"), 0);
  ASSERT_TRUE(!reloaded.data().loraWtwEnabled);
  ASSERT_TRUE(reloaded.data().standaloneCoordinator);
  ASSERT_TRUE(reloaded.reset());
  return true;
}

// ----------------------------------------------------------------------------
// 16. Channel 112 No-Repeat, Burst Cooldown & Anti-Flood Guard
// ----------------------------------------------------------------------------
// Neighbor roles ride in a trailing block, so a beacon from new firmware still parses on old firmware
// (19-byte entries, extra bytes ignored) and a beacon from old firmware still parses on new (role 0 = unknown).
static bool test_neighbor_roles_wire_compat() {
  ASSERT_EQ(sizeof(UMWijkNeighborAdv), (size_t)19);

  WijkDirectory dir;
  UMWijkBeaconPayload b = {};
  const uint8_t MAC_A[6] = {0x02, 0, 0, 0, 0, 0xA1};
  const uint8_t MAC_B[6] = {0x02, 0, 0, 0, 0, 0xB2};
  umMacCopy(b.wijkMac, MAC_A);
  strcpy(b.wijkName, "Rep-A");
  b.role = MESH_WTW_REPEATER;
  b.hops = 1;
  ASSERT_TRUE(dir.upsert(b, 1000, MAC_A, -60));
  ASSERT_TRUE(dir.upsertIndirectRoute(MAC_B, MAC_A, 2, "Gw-B", 1000, -60, MESH_WTW_GATEWAY));

  // New sender
  UMWijkBeaconExtPayload ext = {};
  uint8_t roles[UM_BEACON_MAX_NEIGHBORS];
  ext.neighborCount = dir.fillNeighborAds(ext.neighbors, nullptr, 2, roles);
  ASSERT_EQ(ext.neighborCount, 2);
  umPutNeighborRoles(reinterpret_cast<uint8_t*>(ext.neighbors), ext.neighborCount, roles);
  const uint8_t* wire = reinterpret_cast<const uint8_t*>(&ext);
  size_t len = umWijkBeaconExtWireSize(ext.neighborCount);
  ASSERT_EQ(len, sizeof(UMWijkBeaconPayload) + 1 + 2 * 19 + 2);

  // Old receiver: length check of 19-byte entries passes and every entry reads cleanly
  const uint8_t* ads = wire + sizeof(UMWijkBeaconPayload) + 1;
  ASSERT_TRUE(len >= sizeof(UMWijkBeaconPayload) + 1 + 2 * 19);
  UMWijkNeighborAdv a0, a1;
  memcpy(&a0, ads, 19);
  memcpy(&a1, ads + 19, 19);
  ASSERT_TRUE(umMacEqual(a0.wijkMac, MAC_A));
  ASSERT_TRUE(umMacEqual(a1.wijkMac, MAC_B));
  ASSERT_EQ(a1.hops, 2);
  ASSERT_TRUE(strcmp(a1.wijkName, "Gw-B") == 0);

  // New receiver reads the roles
  size_t avail = len - sizeof(UMWijkBeaconPayload) - 1;
  ASSERT_EQ(umNeighborRole(ads, avail, 2, 0), (uint8_t)MESH_WTW_REPEATER);
  ASSERT_EQ(umNeighborRole(ads, avail, 2, 1), (uint8_t)MESH_WTW_GATEWAY);

  // Old sender (no role block): new receiver gets 0 = unknown, entries unchanged
  ASSERT_EQ(umNeighborRole(ads, 2 * 19, 2, 0), (uint8_t)MESH_NODE);
  ASSERT_EQ(umNeighborRole(ads, 2 * 19, 2, 1), (uint8_t)MESH_NODE);

  // Cluster beacon: base size unchanged, roles after the entries
  ASSERT_EQ(umClusterBeaconWireSize(0), (size_t)49);
  ASSERT_EQ(umClusterBeaconWireSize(6), (size_t)(49 + 6 * 19 + 6));
  return true;
}

static bool test_emergency_112_no_repeat_and_anti_flood() {
  EmergencyGuard guard; // defaults: 60s content dedup, 10s sender cooldown, 6/min global cap
  const uint8_t senderA[6] = {0xAA, 0x11, 0x22, 0x33, 0x44, 0x01};
  const uint8_t senderB[6] = {0xAA, 0x11, 0x22, 0x33, 0x44, 0x02};
  const char* sos1 = "POWER OUTAGE SECTOR 4";
  const char* sos2 = "WATER MAIN BREAK";

  // 1) First 112 from senderA passes
  ASSERT_TRUE(guard.checkAndRecord(senderA, reinterpret_cast<const uint8_t*>(sos1), strlen(sos1), 10000));

  // 2) Immediate burst (even with different text) from senderA blocked by 10s cooldown
  ASSERT_TRUE(!guard.checkAndRecord(senderA, reinterpret_cast<const uint8_t*>(sos2), strlen(sos2), 15000));

  // 3) Same text from senderA after 10s cooldown STILL blocked by 60s content dedup!
  ASSERT_TRUE(!guard.checkAndRecord(senderA, reinterpret_cast<const uint8_t*>(sos1), strlen(sos1), 35000));

  // 4) Different text from senderA after 10s cooldown passes
  ASSERT_TRUE(guard.checkAndRecord(senderA, reinterpret_cast<const uint8_t*>(sos2), strlen(sos2), 21000));

  // 5) Same text from a DIFFERENT sender (senderB) passes independently
  ASSERT_TRUE(guard.checkAndRecord(senderB, reinterpret_cast<const uint8_t*>(sos1), strlen(sos1), 22000));

  // 6) Global flood cap (6/min across all senders): 3 used so far -> 3 more distinct senders pass, 7th blocked!
  for (uint8_t i = 3; i <= 5; i++) {
    uint8_t s[6] = {0xAA, 0x11, 0x22, 0x33, 0x44, i};
    ASSERT_TRUE(guard.checkAndRecord(s, reinterpret_cast<const uint8_t*>(sos1), strlen(sos1), 25000 + i * 100));
  }
  const uint8_t senderFlood[6] = {0xAA, 0x11, 0x22, 0x33, 0x44, 0x99};
  ASSERT_TRUE(!guard.checkAndRecord(senderFlood, reinterpret_cast<const uint8_t*>(sos1), strlen(sos1), 26000));

  // 7) After 60s window expires, senderA can send sos1 again cleanly
  ASSERT_TRUE(guard.checkAndRecord(senderA, reinterpret_cast<const uint8_t*>(sos1), strlen(sos1), 71000));

  // 8) Verify WTWRouter enforces anti-flood on repeated 112 bursts with fresh messageIds
  UMCryptoChannel ch112 = UMCrypto::createEmergency112Channel();
  UMNodeConfig cfg;
  UMConfig::loadDefaults(cfg);
  cfg.loraBand = 2;
  WTWRouter r;
  r.begin(cfg, MAC_WIJK1, ch112);

  MeshPacketV2 p1, p2;
  umInitPacketV2(&p1, ch112.channelHash, 9001, MAC_WIJK1, MAC_BCAST, 3, UM_PAYLOAD_EMERGENCY_TEXT);
  umMacCopy(p1.srcMac, senderA);
  UMCrypto::encryptPacketPayload(ch112, &p1, reinterpret_cast<const uint8_t*>(sos1), strlen(sos1));
  ASSERT_TRUE(r.routeLocalToLoRa(p1, 10000, false));

  // Second 112 with brand-new messageId 2 seconds later from same sender -> MUST be dropped!
  umInitPacketV2(&p2, ch112.channelHash, 9002, MAC_WIJK1, MAC_BCAST, 3, UM_PAYLOAD_EMERGENCY_TEXT);
  umMacCopy(p2.srcMac, senderA);
  UMCrypto::encryptPacketPayload(ch112, &p2, reinterpret_cast<const uint8_t*>(sos1), strlen(sos1));
  ASSERT_TRUE(!r.routeLocalToLoRa(p2, 12000, false));
  return true;
}

static bool test_mqtt_channel_binding_and_anti_abuse() {
  UMConfig::clearMockStorage();
  UMConfig cfgMgr;
  UMNodeConfig& cfg = cfgMgr.data();

  // 1) Default binds MQTT strictly to Slot 2 (Wijk / Home Channel ONLY) and blocks open channels & v1!
  ASSERT_EQ(cfg.mqttChannelSlot, UM_WIJK_CHANNEL_SLOT);
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(cfg, 0, UM_FLAG_NONE, false));
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(cfg, 1, UM_FLAG_PRIORITY_EMERGENCY, true));
  ASSERT_TRUE(!UMConfig::isMqttV1PublishAllowed(cfg));
  ASSERT_TRUE(cfg.allowRoaming);
  ASSERT_TRUE(!cfg.communityTelemetryOptIn);

  // Explicit unrestricted (-1) still allows legacy channels & v1 if user opts in
  UMNodeConfig legacy = cfg;
  legacy.mqttChannelSlot = -1;
  ASSERT_TRUE(UMConfig::isMqttV2PublishAllowed(legacy, 0, UM_FLAG_NONE, false));
  ASSERT_TRUE(UMConfig::isMqttV2PublishAllowed(legacy, 1, UM_FLAG_PRIORITY_EMERGENCY, true));
  ASSERT_TRUE(UMConfig::isMqttV1PublishAllowed(legacy));

  // 2) Sanitize never allows binding to open Public Ch 1 (0) or open 112 (1) or out-of-range -> clamps to Wijk Channel (2)
  cfg.mqttChannelSlot = 0;
  UMConfig::sanitize(cfg);
  ASSERT_EQ(cfg.mqttChannelSlot, UM_WIJK_CHANNEL_SLOT);
  cfg.mqttChannelSlot = 1;
  UMConfig::sanitize(cfg);
  ASSERT_EQ(cfg.mqttChannelSlot, UM_WIJK_CHANNEL_SLOT);
  cfg.mqttChannelSlot = 99;
  UMConfig::sanitize(cfg);
  ASSERT_EQ(cfg.mqttChannelSlot, UM_WIJK_CHANNEL_SLOT);

  // 3) Configure Slot 2 (Wijk / Home Channel) with its own key + 64-char HA password persistence
  cfg.mqttChannelSlot = UM_WIJK_CHANNEL_SLOT;
  cfg.channels[2].enabled = true;
  strncpy(cfg.channels[2].channelId, "ha_sensors", sizeof(cfg.channels[2].channelId) - 1);
  strncpy(cfg.channels[2].salt, "StrongHaSalt!2026", sizeof(cfg.channels[2].salt) - 1);
  strncpy(cfg.channels[2].key, "MyWijkOwnerSecretKey", sizeof(cfg.channels[2].key) - 1);
  const char* longHaPass = "ha_long_token_0123456789abcdef0123456789abcdef0123456789abcdefgh"; // 64 chars
  strncpy(cfg.mqttPass, longHaPass, sizeof(cfg.mqttPass) - 1);
  ASSERT_TRUE(cfgMgr.save());

  UMConfig loadedMgr;
  ASSERT_TRUE(loadedMgr.load());
  const UMNodeConfig& loaded = loadedMgr.data();
  ASSERT_EQ(loaded.mqttChannelSlot, UM_WIJK_CHANNEL_SLOT);
  ASSERT_EQ(strlen(loaded.mqttPass), 64U);
  ASSERT_TRUE(strcmp(loaded.mqttPass, longHaPass) == 0);
  ASSERT_TRUE(strcmp(loaded.channels[2].key, "MyWijkOwnerSecretKey") == 0);

  // 4) Bound policy: ONLY encrypted + authenticated Slot 2 (Wijk Channel) packets pass
  ASSERT_TRUE(UMConfig::isMqttV2PublishAllowed(loaded, 2, UM_FLAG_NONE, false));
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(loaded, 0, UM_FLAG_NONE, false));
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(loaded, 1, UM_FLAG_PRIORITY_EMERGENCY, true));
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(loaded, 3, UM_FLAG_NONE, false));
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(loaded, -1, UM_FLAG_NONE, false));
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(loaded, 2, UM_FLAG_UNENCRYPTED_HAM, false));
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(loaded, 2, UM_FLAG_PRIORITY_EMERGENCY, false));
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(loaded, 2, UM_FLAG_NONE, true));
  ASSERT_TRUE(!UMConfig::isMqttV1PublishAllowed(loaded));

  // 5) Missing secret material (empty key, empty salt, AND empty networkKey) -> fail closed!
  UMNodeConfig noSecret = loaded;
  noSecret.channels[2].key[0] = '\0';
  noSecret.channels[2].salt[0] = '\0';
  noSecret.networkKey[0] = '\0';
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(noSecret, 2, UM_FLAG_NONE, false));
  // Per-slot key alone is sufficient secret material -> ALLOWED
  strncpy(noSecret.channels[2].key, "OnlySlotKey", sizeof(noSecret.channels[2].key) - 1);
  ASSERT_TRUE(UMConfig::isMqttV2PublishAllowed(noSecret, 2, UM_FLAG_NONE, false));

  // 6) Disabled bound slot or standaloneCoordinator -> BLOCKED
  UMNodeConfig disabledSlot = loaded;
  disabledSlot.channels[2].enabled = false;
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(disabledSlot, 2, UM_FLAG_NONE, false));

  UMNodeConfig standalone = loaded;
  standalone.standaloneCoordinator = true;
  ASSERT_TRUE(!UMConfig::isMqttV2PublishAllowed(standalone, 2, UM_FLAG_NONE, false));
  return true;
}

static bool test_wijk_channel_key_and_roaming_passthrough() {
  // 1) Per-slot Wijk Channel key isolates Slot 2 from Slot 3 even with identical channelId + salt
  UMNodeConfig cfgA;
  UMConfig::loadDefaults(cfgA);
  cfgA.loraBand = 2; // 868 MHz
  cfgA.channels[2].enabled = true;
  strncpy(cfgA.channels[2].channelId, "my-wijk", sizeof(cfgA.channels[2].channelId) - 1);
  strncpy(cfgA.channels[2].salt, "salt-2026", sizeof(cfgA.channels[2].salt) - 1);
  strncpy(cfgA.channels[2].key, "OwnerWijkKeyA", sizeof(cfgA.channels[2].key) - 1);
  cfgA.channels[3].enabled = true;
  strncpy(cfgA.channels[3].channelId, "my-wijk", sizeof(cfgA.channels[3].channelId) - 1);
  strncpy(cfgA.channels[3].salt, "salt-2026", sizeof(cfgA.channels[3].salt) - 1);
  strncpy(cfgA.channels[3].key, "SharedNeighborKey", sizeof(cfgA.channels[3].key) - 1);

  UMCryptoChannel chHomeA = UMCrypto::createChannel(cfgA.channels[2].channelId, cfgA.channels[2].salt,
                                                    UMConfig::effectiveChannelKey(cfgA, 2));
  UMCryptoChannel chShared = UMCrypto::createChannel(cfgA.channels[3].channelId, cfgA.channels[3].salt,
                                                     UMConfig::effectiveChannelKey(cfgA, 3));
  ASSERT_TRUE(chHomeA.channelHash != chShared.channelHash);
  ASSERT_TRUE(memcmp(chHomeA.key, chShared.key, 16) != 0);

  // 2) Roaming sensor owned by Wijk 1 physically dropped in Wijk 2 (868 MHz, allowRoaming=true)
  const uint8_t sensorMac[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x42};
  ClientDirectory wijk2Clients;
  // Unregistered MAC cannot roam
  ASSERT_TRUE(!wijk2Clients.allowRoamingTx(sensorMac, 10000));
  ASSERT_TRUE(wijk2Clients.upsert(sensorMac, "WildSensor-1", 9000));
  ASSERT_TRUE(wijk2Clients.isLocalClient(sensorMac));
  // Rate limit: first passes, immediate burst within 1000ms blocked, after 1500ms passes
  ASSERT_TRUE(wijk2Clients.allowRoamingTx(sensorMac, 10000));
  ASSERT_TRUE(!wijk2Clients.allowRoamingTx(sensorMac, 10500));
  ASSERT_TRUE(wijk2Clients.allowRoamingTx(sensorMac, 11500));

  // Build sensor packet encrypted with Wijk 1's Wijk Channel key (origin = Wijk 2, target = Wijk 1)
  MeshPacketV2 roamPkt;
  umInitPacketV2(&roamPkt, chHomeA.channelHash, 777, MAC_WIJK2, MAC_WIJK1, 3,
                 UM_PAYLOAD_SENSOR_JSON, UM_FLAG_WTW_ROUTABLE, 4);
  umMacCopy(roamPkt.srcMac, sensorMac);
  umMacSetBroadcast(roamPkt.destMac);
  const char* telemetry = "{\"t\":21.4,\"h\":53}";
  ASSERT_TRUE(UMCrypto::encryptPacketPayload(chHomeA, &roamPkt,
                                             reinterpret_cast<const uint8_t*>(telemetry), strlen(telemetry)));

  // Wijk 2 (868 MHz, allowRoaming=true) does NOT know chHomeA, yet forwards opaque packet to Wijk 1
  UMNodeConfig cfgB;
  UMConfig::loadDefaults(cfgB);
  cfgB.loraBand = 2;
  cfgB.allowRoaming = true;
  WTWRouter wijk2Router;
  wijk2Router.begin(cfgB, MAC_WIJK2, UMCrypto::createPublic1Channel());
  ASSERT_TRUE(wijk2Router.routeLocalToLoRa(roamPkt, 20000, false, true));

  PriorityPacketQueue::Item loraOut;
  ASSERT_TRUE(wijk2Router.loraTxQueue().pop(&loraOut));
  ASSERT_EQ(umGetHopCount(loraOut.packet.hops), 1);

  // Wijk 1 receives over LoRa and verifies HMAC-SHA256 MIC + AES-128 decryption intact!
  uint8_t plain[UM_MAX_PAYLOAD_SIZE + 1] = {0};
  size_t plainLen = 0;
  ASSERT_TRUE(UMCrypto::decryptPacketPayload(chHomeA, &loraOut.packet, plain, &plainLen));
  plain[plainLen] = '\0';
  ASSERT_TRUE(strcmp(reinterpret_cast<const char*>(plain), telemetry) == 0);

  // Wijk 1 records the sensor as roaming via Wijk 2
  ClientDirectory wijk1Clients;
  ASSERT_TRUE(wijk1Clients.upsert(sensorMac, nullptr, 20500, MAC_WIJK2, true));
  const UMClientEntry* rec = wijk1Clients.find(sensorMac);
  ASSERT_TRUE(rec != nullptr);
  ASSERT_TRUE(rec->isRoaming);
  ASSERT_TRUE(umMacEqual(rec->viaWijkMac, MAC_WIJK2));
  ASSERT_TRUE(!wijk1Clients.isLocalClient(sensorMac));

  // Wijk 2 blocks roaming if allowRoaming == false OR if running on 433 MHz HAM!
  cfgB.allowRoaming = false;
  wijk2Router.begin(cfgB, MAC_WIJK2, UMCrypto::createPublic1Channel());
  ASSERT_TRUE(!wijk2Router.routeLocalToLoRa(roamPkt, 30000, false, true));

  cfgB.allowRoaming = true;
  cfgB.loraBand = 1; // 433 MHz HAM -> MUST NEVER pass opaque encrypted roaming frames!
  strncpy(cfgB.callsign, "PD2EMC", sizeof(cfgB.callsign) - 1);
  wijk2Router.begin(cfgB, MAC_WIJK2, UMCrypto::createPublic1Channel());
  ASSERT_TRUE(!wijk2Router.routeLocalToLoRa(roamPkt, 40000, false, true));
  return true;
}

static bool test_ota_protocol_stack_and_replay_guard() {
  const char* hexSha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  uint8_t digest[UM_OTA_SHA256_SIZE];
  ASSERT_TRUE(umOtaParseHexSha256(hexSha, digest));
  ASSERT_TRUE(umOtaHasSha256(digest));

  char roundTrip[65];
  umOtaFormatSha256Hex(digest, roundTrip);
  ASSERT_TRUE(strcmp(roundTrip, hexSha) == 0);

  UMOtaCmdPayload cmd;
  umOtaBuildCmd(cmd, UM_OTA_OP_PULL_HTTP, 1735000100UL, "esp32s3-display",
                "http://10.209.22.50:8090/fw/abc123.bin", digest);

  // Verify it fits inside a single encrypted MeshPacketV2 on Wijk Channel
  UMCryptoChannel wijkCh = UMCrypto::createChannel("home", "salt123", "OwnerKey99");
  MeshPacketV2 pkt;
  umInitPacketV2(&pkt, wijkCh.channelHash, 1001, MAC_WIJK1, MAC_WIJK2, 3, UM_PAYLOAD_OTA_CMD, UM_FLAG_WTW_ROUTABLE, 4);
  ASSERT_TRUE(UMCrypto::encryptPacketPayload(wijkCh, &pkt, reinterpret_cast<const uint8_t*>(&cmd), sizeof(cmd)));
  ASSERT_TRUE(umPacketV2WireSize(&pkt) <= 240);

  uint8_t dec[UM_MAX_PAYLOAD_SIZE];
  size_t decLen = 0;
  ASSERT_TRUE(UMCrypto::decryptPacketPayload(wijkCh, &pkt, dec, &decLen));
  ASSERT_EQ(decLen, sizeof(UMOtaCmdPayload));

  // Validate command: matching board passes, wrong board rejected, replay rejected
  UMOtaCmdPayload parsed;
  const char* reason = nullptr;
  ASSERT_TRUE(umOtaValidateCmd(dec, decLen, 1735000000UL, "esp32s3-display", parsed, &reason));
  ASSERT_TRUE(strcmp(parsed.url, "http://10.209.22.50:8090/fw/abc123.bin") == 0);
  ASSERT_TRUE(!umOtaValidateCmd(dec, decLen, 1735000100UL, "esp32s3-display", parsed, &reason));
  ASSERT_TRUE(strcmp(reason, "replay_counter") == 0);
  ASSERT_TRUE(!umOtaValidateCmd(dec, decLen, 1735000000UL, "esp32c6-sensor", parsed, &reason));
  ASSERT_TRUE(strcmp(reason, "hw_mismatch") == 0);

  // Status ACK tracking on ClientDirectory
  ClientDirectory dir;
  const uint8_t sensorMac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x05};
  ASSERT_TRUE(dir.recordOtaStatus(sensorMac, UM_OTA_STATE_OK, "esp32s3-display", "2.1.0", "rebooting", 5000));
  const UMClientEntry* e = dir.find(sensorMac);
  ASSERT_TRUE(e != nullptr && e->hasOtaInfo);
  ASSERT_EQ(e->otaState, UM_OTA_STATE_OK);
  ASSERT_TRUE(strcmp(e->fwVersion, "2.1.0") == 0);
  return true;
}

int main() {
  printf("=== UniversalMesh v%s Native Unit Tests ===\n", UM_VERSION);

  RUN_TEST(test_packet_v2_and_ham_framing);
  RUN_TEST(test_seen_message_cache);
  RUN_TEST(test_lowsecc_crypto_and_112);
  RUN_TEST(test_priority_queue_preemption);
  RUN_TEST(test_um_config);
  RUN_TEST(test_wtw_router_868_and_433_ham);
  RUN_TEST(test_companion_protocol);
  RUN_TEST(test_public_channel_1_and_wijk_directory);
  RUN_TEST(test_client_directory_last_25);
  RUN_TEST(test_distance_vector_2hop_and_next_hop_routing);
  RUN_TEST(test_hmac_sha256_and_mic_tamper);
  RUN_TEST(test_network_key_isolation_and_config_security);
  RUN_TEST(test_seen_cache_srcmac_and_malformed_packets);
  RUN_TEST(test_cluster_directory_and_cross_band_bridging);
  RUN_TEST(test_admin_command_sign_verify);
  RUN_TEST(test_emergency_112_no_repeat_and_anti_flood);
  RUN_TEST(test_mqtt_channel_binding_and_anti_abuse);
  RUN_TEST(test_wijk_channel_key_and_roaming_passthrough);
  RUN_TEST(test_ota_protocol_stack_and_replay_guard);
  RUN_TEST(test_neighbor_roles_wire_compat);

  printf("\nResult: %d/%d tests passed.\n", gTestsRun - gTestsFailed, gTestsRun);
  return (gTestsFailed == 0) ? 0 : 1;
}
