#include "UMCrypto.h"
#include <string.h>

#if defined(ESP32) && __has_include(<mbedtls/sha256.h>) && __has_include(<mbedtls/aes.h>)
  #define UM_USE_MBEDTLS 1
  #include <mbedtls/sha256.h>
  #include <mbedtls/aes.h>
  #include <mbedtls/version.h>
#else
  #define UM_USE_MBEDTLS 0
// ============================================================================
// Portable FIPS 180-4 SHA-256 & FIPS 197 AES-128-CTR (for native tests / ESP8266)
// ============================================================================
namespace {

inline uint32_t rotr32(uint32_t x, uint32_t n) {
  return (x >> n) | (x << (32 - n));
}

void portableSha256(const uint8_t* data, size_t len, uint8_t out[32]) {
  static const uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
  };

  uint32_t state[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
  };

  uint8_t block[64];
  size_t blockIdx = 0;

  auto compress = [&](const uint8_t* blk) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
      w[i] = ((uint32_t)blk[i * 4] << 24) |
             ((uint32_t)blk[i * 4 + 1] << 16) |
             ((uint32_t)blk[i * 4 + 2] << 8) |
             ((uint32_t)blk[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; i++) {
      uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      uint32_t ch = (e & f) ^ ((~e) & g);
      uint32_t temp1 = h + S1 + ch + K[i] + w[i];
      uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t temp2 = S0 + maj;
      h = g; g = f; f = e; e = d + temp1;
      d = c; c = b; b = a; a = temp1 + temp2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
  };

  for (size_t i = 0; i < len; i++) {
    block[blockIdx++] = data[i];
    if (blockIdx == 64) {
      compress(block);
      blockIdx = 0;
    }
  }

  block[blockIdx++] = 0x80;
  if (blockIdx > 56) {
    while (blockIdx < 64) block[blockIdx++] = 0x00;
    compress(block);
    blockIdx = 0;
  }
  while (blockIdx < 56) block[blockIdx++] = 0x00;

  uint64_t bitLen = (uint64_t)len * 8ULL;
  for (int i = 0; i < 8; i++) {
    block[56 + i] = (uint8_t)((bitLen >> (56 - i * 8)) & 0xFF);
  }
  compress(block);

  for (int i = 0; i < 8; i++) {
    out[i * 4 + 0] = (uint8_t)((state[i] >> 24) & 0xFF);
    out[i * 4 + 1] = (uint8_t)((state[i] >> 16) & 0xFF);
    out[i * 4 + 2] = (uint8_t)((state[i] >> 8) & 0xFF);
    out[i * 4 + 3] = (uint8_t)(state[i] & 0xFF);
  }
}

uint8_t gfMul2(uint8_t x) {
  return (uint8_t)((x << 1) ^ (((x >> 7) & 1) * 0x1b));
}

void aes128EncryptBlock(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
  static const uint8_t SBOX[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
  };
  static const uint8_t RCON[10] = {0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};

  uint8_t rk[176];
  memcpy(rk, key, 16);
  for (int i = 16, r = 0; i < 176; i += 4) {
    uint8_t t[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};
    if (i % 16 == 0) {
      uint8_t tmp = t[0];
      t[0] = SBOX[t[1]] ^ RCON[r++];
      t[1] = SBOX[t[2]];
      t[2] = SBOX[t[3]];
      t[3] = SBOX[tmp];
    }
    for (int j = 0; j < 4; j++) {
      rk[i + j] = rk[i - 16 + j] ^ t[j];
    }
  }

  uint8_t s[16];
  for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];

  for (int round = 1; round <= 10; round++) {
    for (int i = 0; i < 16; i++) s[i] = SBOX[s[i]];
    // ShiftRows (column-major state)
    uint8_t tmp;
    tmp = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = tmp;
    tmp = s[2]; s[2] = s[10]; s[10] = tmp;
    tmp = s[6]; s[6] = s[14]; s[14] = tmp;
    tmp = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = tmp;

    if (round < 10) {
      for (int c = 0; c < 4; c++) {
        uint8_t* col = &s[c * 4];
        uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
        uint8_t t = a0 ^ a1 ^ a2 ^ a3;
        col[0] ^= t ^ gfMul2(a0 ^ a1);
        col[1] ^= t ^ gfMul2(a1 ^ a2);
        col[2] ^= t ^ gfMul2(a2 ^ a3);
        col[3] ^= t ^ gfMul2(a3 ^ a0);
      }
    }
    for (int i = 0; i < 16; i++) s[i] ^= rk[round * 16 + i];
  }
  memcpy(out, s, 16);
}

} // namespace
#endif

void UMCrypto::sha256(const uint8_t* data, size_t len, uint8_t outDigest[32]) {
  if (!outDigest) return;
#if UM_USE_MBEDTLS
  #if defined(MBEDTLS_VERSION_NUMBER) && (MBEDTLS_VERSION_NUMBER >= 0x03000000)
    mbedtls_sha256(data, len, outDigest, 0);
  #else
    mbedtls_sha256_ret(data, len, outDigest, 0);
  #endif
#else
  portableSha256(data, len, outDigest);
#endif
}

uint16_t UMCrypto::computeChannelHash(const char* channelName, const char* salt, const char* baseKey) {
  const char* ch = channelName ? channelName : "";
  const char* sl = salt ? salt : "";
  size_t chLen = strlen(ch);
  size_t slLen = strlen(sl);

  uint8_t buf[192];
  size_t pos = 0;
  auto appendBytes = [&](const char* s, size_t n) {
    for (size_t i = 0; i < n && pos < sizeof(buf); i++) {
      buf[pos++] = (uint8_t)s[i];
    }
  };
  appendBytes(ch, chLen);
  appendBytes(":", 1);
  appendBytes(sl, slLen);
  if (baseKey && baseKey[0] && strcmp(baseKey, UM_LOWSECC_BASE_KEY) != 0) {
    appendBytes(":", 1);
    appendBytes(baseKey, strlen(baseKey));
  }

  uint8_t digest[32];
  sha256(buf, pos, digest);
  uint16_t hash = (uint16_t)(((uint16_t)digest[0] << 8) | (uint16_t)digest[1]);
  return (hash == 0) ? 0x0001 : hash;
}

void UMCrypto::hmacSha256(const uint8_t* key, size_t keyLen,
                          const uint8_t* data, size_t dataLen,
                          uint8_t outMac[32]) {
  uint8_t kBlock[64];
  memset(kBlock, 0, sizeof(kBlock));
  if (key && keyLen > 0) {
    if (keyLen > 64) {
      sha256(key, keyLen, kBlock);
    } else {
      memcpy(kBlock, key, keyLen);
    }
  }

  uint8_t innerPad[64];
  uint8_t outerPad[64];
  for (int i = 0; i < 64; i++) {
    innerPad[i] = kBlock[i] ^ 0x36;
    outerPad[i] = kBlock[i] ^ 0x5C;
  }

  uint8_t innerDigest[32];
  if (dataLen <= 320) {
    uint8_t buf[64 + 320];
    memcpy(buf, innerPad, 64);
    if (data && dataLen > 0) memcpy(buf + 64, data, dataLen);
    sha256(buf, 64 + dataLen, innerDigest);
  } else {
    uint8_t* buf = new uint8_t[64 + dataLen];
    memcpy(buf, innerPad, 64);
    if (data && dataLen > 0) memcpy(buf + 64, data, dataLen);
    sha256(buf, 64 + dataLen, innerDigest);
    delete[] buf;
  }

  uint8_t outerBuf[64 + 32];
  memcpy(outerBuf, outerPad, 64);
  memcpy(outerBuf + 64, innerDigest, 32);
  sha256(outerBuf, sizeof(outerBuf), outMac);
}

bool UMCrypto::deriveChannelKey(const char* channelName, const char* salt,
                                uint8_t outKey[16], const char* baseKey,
                                uint8_t outAuthKey[16]) {
  if (!outKey) return false;
  const char* bk = (baseKey && baseKey[0]) ? baseKey : UM_LOWSECC_BASE_KEY;
  const char* ch = channelName ? channelName : "";
  const char* sl = salt ? salt : "";

  uint8_t buf[192];
  size_t pos = 0;
  auto appendStr = [&](const char* s) {
    size_t n = strlen(s);
    for (size_t i = 0; i < n && pos < sizeof(buf); i++) {
      buf[pos++] = (uint8_t)s[i];
    }
  };
  appendStr(bk);
  appendStr("|");
  appendStr(ch);
  appendStr("|");
  appendStr(sl);

  uint8_t digest[32];
  sha256(buf, pos, digest);
  memcpy(outKey, digest, 16);
  if (outAuthKey) {
    memcpy(outAuthKey, digest + 16, 16);
  }
  return true;
}

bool UMCrypto::isPublicChannelName(const char* channelName) {
  if (!channelName) return false;
  return strcmp(channelName, UM_CHANNEL_1_NAME) == 0;
}

bool UMCrypto::isEmergencyChannelName(const char* channelName) {
  if (!channelName) return false;
  return strcmp(channelName, UM_CHANNEL_112_NAME) == 0;
}

UMCryptoChannel UMCrypto::createChannel(const char* channelName, const char* salt, const char* baseKey) {
  UMCryptoChannel ch;
  memset(&ch, 0, sizeof(ch));

  const char* name = (channelName && channelName[0]) ? channelName : UM_DEFAULT_CHANNEL;
  const char* usedSalt = salt ? salt : "";

  if (isEmergencyChannelName(name) && (!salt || salt[0] == '\0')) {
    usedSalt = UM_CHANNEL_112_SALT;
  } else if (isPublicChannelName(name) && (!salt || salt[0] == '\0')) {
    usedSalt = UM_CHANNEL_1_SALT;
  }

  strncpy(ch.channelName, name, sizeof(ch.channelName) - 1);
  strncpy(ch.salt, usedSalt, sizeof(ch.salt) - 1);
  ch.isEmergency = isEmergencyChannelName(ch.channelName);
  ch.channelHash = computeChannelHash(ch.channelName, ch.salt, baseKey);
  ch.valid = deriveChannelKey(ch.channelName, ch.salt, ch.key, baseKey, ch.authKey);
  return ch;
}

UMCryptoChannel UMCrypto::createPublic1Channel(const char* baseKey) {
  return createChannel(UM_CHANNEL_1_NAME, UM_CHANNEL_1_SALT, baseKey);
}

UMCryptoChannel UMCrypto::createEmergency112Channel(const char* baseKey) {
  return createChannel(UM_CHANNEL_112_NAME, UM_CHANNEL_112_SALT, baseKey);
}

void UMCrypto::buildNonce(const MeshPacketV2* pkt, uint8_t outNonce[16]) {
  memset(outNonce, 0, 16);
  if (!pkt) return;
  // 16-byte CTR nonce: bootCount(2) || messageId(4) || srcMac(6) || channelHash(2) || ctr(2)
  outNonce[0]  = (uint8_t)(pkt->bootCount & 0xFF);
  outNonce[1]  = (uint8_t)((pkt->bootCount >> 8) & 0xFF);
  outNonce[2]  = (uint8_t)(pkt->messageId & 0xFF);
  outNonce[3]  = (uint8_t)((pkt->messageId >> 8) & 0xFF);
  outNonce[4]  = (uint8_t)((pkt->messageId >> 16) & 0xFF);
  outNonce[5]  = (uint8_t)((pkt->messageId >> 24) & 0xFF);
  memcpy(&outNonce[6], pkt->srcMac, 6);
  outNonce[12] = (uint8_t)(pkt->channelHash & 0xFF);
  outNonce[13] = (uint8_t)((pkt->channelHash >> 8) & 0xFF);
  // bytes 14..15 remain 0x00, 0x00 as 16-bit big-endian block counter
}

bool UMCrypto::computePacketMic(const UMCryptoChannel& channel, const MeshPacketV2* pkt,
                                uint8_t outMic[UM_MIC_SIZE]) {
  if (!channel.valid || !pkt || !outMic) return false;
  if (pkt->payloadLen > UM_MAX_PAYLOAD_SIZE) return false;

  // Authenticate ONLY immutable header fields + payload (mutable nextHopWijkMac, hops, ttl excluded)
  uint8_t buf[36 + UM_MAX_PAYLOAD_SIZE];
  size_t pos = 0;
  buf[pos++] = pkt->versionFlags;
  buf[pos++] = (uint8_t)(pkt->channelHash & 0xFF);
  buf[pos++] = (uint8_t)((pkt->channelHash >> 8) & 0xFF);
  buf[pos++] = (uint8_t)(pkt->bootCount & 0xFF);
  buf[pos++] = (uint8_t)((pkt->bootCount >> 8) & 0xFF);
  buf[pos++] = (uint8_t)(pkt->messageId & 0xFF);
  buf[pos++] = (uint8_t)((pkt->messageId >> 8) & 0xFF);
  buf[pos++] = (uint8_t)((pkt->messageId >> 16) & 0xFF);
  buf[pos++] = (uint8_t)((pkt->messageId >> 24) & 0xFF);
  memcpy(buf + pos, pkt->originWijkMac, 6); pos += 6;
  memcpy(buf + pos, pkt->targetWijkMac, 6); pos += 6;
  buf[pos++] = pkt->payloadType;
  memcpy(buf + pos, pkt->srcMac, 6);        pos += 6;
  memcpy(buf + pos, pkt->destMac, 6);       pos += 6;
  buf[pos++] = pkt->appId;
  buf[pos++] = pkt->payloadLen;
  if (pkt->payloadLen > 0) {
    memcpy(buf + pos, pkt->payload, pkt->payloadLen);
    pos += pkt->payloadLen;
  }

  uint8_t fullMac[32];
  hmacSha256(channel.authKey, sizeof(channel.authKey), buf, pos, fullMac);
  memcpy(outMic, fullMac, UM_MIC_SIZE);
  return true;
}

bool UMCrypto::verifyPacketMic(const UMCryptoChannel& channel, const MeshPacketV2* pkt) {
  if (!channel.valid || !pkt) return false;
  if (pkt->channelHash != channel.channelHash) return false;
  if (pkt->payloadLen > UM_MAX_PAYLOAD_SIZE) return false;

  uint8_t expected[UM_MIC_SIZE];
  if (!computePacketMic(channel, pkt, expected)) return false;

  uint8_t diff = 0;
  for (size_t i = 0; i < UM_MIC_SIZE; i++) {
    diff |= (uint8_t)(expected[i] ^ pkt->mic[i]);
  }
  return diff == 0;
}

bool UMCrypto::aes128CtrCrypt(const uint8_t key[16], const uint8_t nonceCounter[16],
                              const uint8_t* input, size_t len, uint8_t* output) {
  if (!key || !nonceCounter || !output) return false;
  if (len == 0) return true;
  if (!input) return false;

#if UM_USE_MBEDTLS
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  if (mbedtls_aes_setkey_enc(&aes, key, 128) != 0) {
    mbedtls_aes_free(&aes);
    return false;
  }
  uint8_t nc[16];
  uint8_t streamBlock[16] = {0};
  size_t ncOff = 0;
  memcpy(nc, nonceCounter, 16);
  int rc = mbedtls_aes_crypt_ctr(&aes, len, &ncOff, nc, streamBlock, input, output);
  mbedtls_aes_free(&aes);
  return rc == 0;
#else
  uint8_t counter[16];
  uint8_t keystream[16];
  memcpy(counter, nonceCounter, 16);
  size_t offset = 0;

  while (offset < len) {
    aes128EncryptBlock(key, counter, keystream);
    size_t chunk = (len - offset < 16) ? (len - offset) : 16;
    for (size_t i = 0; i < chunk; i++) {
      output[offset + i] = input[offset + i] ^ keystream[i];
    }
    offset += chunk;
    // Increment big-endian counter (matches mbedtls_aes_crypt_ctr)
    for (int i = 15; i >= 0; i--) {
      if (++counter[i] != 0) break;
    }
  }
  return true;
#endif
}

bool UMCrypto::aes128Cfb128Crypt(const uint8_t key[16], const uint8_t ivIn[16],
                                 bool encrypt, const uint8_t* input, size_t len, uint8_t* output) {
  if (!key || !ivIn || !output) return false;
  if (len == 0) return true;
  if (!input) return false;

#if UM_USE_MBEDTLS
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  if (mbedtls_aes_setkey_enc(&aes, key, 128) != 0) {
    mbedtls_aes_free(&aes);
    return false;
  }
  uint8_t iv[16];
  memcpy(iv, ivIn, 16);
  size_t ivOff = 0;
  int rc = mbedtls_aes_crypt_cfb128(&aes, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT,
                                    len, &ivOff, iv, input, output);
  mbedtls_aes_free(&aes);
  return rc == 0;
#else
  uint8_t iv[16];
  memcpy(iv, ivIn, 16);
  size_t ivOff = 0;
  uint8_t keystream[16];

  for (size_t i = 0; i < len; i++) {
    if (ivOff == 0) {
      aes128EncryptBlock(key, iv, keystream);
    }
    uint8_t inByte = input[i];
    uint8_t outByte = inByte ^ keystream[ivOff];
    output[i] = outByte;
    iv[ivOff] = encrypt ? outByte : inByte;
    ivOff = (ivOff + 1) & 0x0F;
  }
  return true;
#endif
}

bool UMCrypto::encryptPacketPayload(const UMCryptoChannel& channel, MeshPacketV2* pkt,
                                    const uint8_t* plaintext, size_t len) {
  if (!channel.valid || !pkt) return false;
  if (len > UM_MAX_PAYLOAD_SIZE) len = UM_MAX_PAYLOAD_SIZE;

  pkt->channelHash = channel.channelHash;
  if (channel.isEmergency) {
    umSetFlag(pkt, UM_FLAG_PRIORITY_EMERGENCY);
    umSetFlag(pkt, UM_FLAG_WTW_ROUTABLE);
  }

  pkt->payloadLen = (uint8_t)len;
  if (len > 0 && plaintext) {
    if (umHasFlag(pkt, UM_FLAG_UNENCRYPTED_HAM)) {
      memcpy(pkt->payload, plaintext, len);
    } else {
      uint8_t nonce[16];
      buildNonce(pkt, nonce);
      if (!aes128CtrCrypt(channel.key, nonce, plaintext, len, pkt->payload)) {
        return false;
      }
    }
  }

  return computePacketMic(channel, pkt, pkt->mic);
}

bool UMCrypto::decryptPacketPayload(const UMCryptoChannel& channel, const MeshPacketV2* pkt,
                                    uint8_t* outPlaintext, size_t* outLen) {
  if (!channel.valid || !pkt || !outPlaintext) return false;
  if (pkt->channelHash != channel.channelHash) return false;
  if (pkt->payloadLen > UM_MAX_PAYLOAD_SIZE) return false;

  if (!verifyPacketMic(channel, pkt)) {
    return false;
  }

  size_t len = pkt->payloadLen;
  if (outLen) *outLen = len;
  if (len == 0) return true;

  if (umHasFlag(pkt, UM_FLAG_UNENCRYPTED_HAM)) {
    memcpy(outPlaintext, pkt->payload, len);
    return true;
  }

  uint8_t nonce[16];
  buildNonce(pkt, nonce);
  return aes128CtrCrypt(channel.key, nonce, pkt->payload, len, outPlaintext);
}
