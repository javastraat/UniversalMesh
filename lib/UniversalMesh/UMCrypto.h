#ifndef UM_CRYPTO_H
#define UM_CRYPTO_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"
#include "UMPacket.h"

/**
 * @brief Represents a derived lowsecc cryptographic channel.
 */
struct UMCryptoChannel {
  char     channelName[32];
  char     salt[32];
  uint16_t channelHash;
  uint8_t  key[16];      // AES-128-CTR encryption key (SHA-256 bytes 0..15)
  uint8_t  authKey[16];  // HMAC-SHA256 authentication key (SHA-256 bytes 16..31)
  bool     isEmergency;
  bool     valid;
};

/**
 * @brief lowsecc cryptographic module: SHA-256 key derivation,
 *        2-byte ChannelHash computation, AES-128-CTR payload cipher,
 *        and preconfigured 112 emergency channel support.
 */
class UMCrypto {
  public:
    /**
     * @brief Compute SHA-256 digest of input bytes.
     */
    static void sha256(const uint8_t* data, size_t len, uint8_t outDigest[32]);

    /**
     * @brief Compute RFC 2104 HMAC-SHA256 digest.
     */
    static void hmacSha256(const uint8_t* key, size_t keyLen,
                           const uint8_t* data, size_t dataLen,
                           uint8_t outMac[32]);

    /**
     * @brief Compute 8-byte truncated HMAC-SHA256 MIC over immutable v2 header fields + payload.
     */
    static bool computePacketMic(const UMCryptoChannel& channel, const MeshPacketV2* pkt,
                                 uint8_t outMic[UM_MIC_SIZE]);

    /**
     * @brief Constant-time verification of pkt->mic against channel.authKey.
     */
    static bool verifyPacketMic(const UMCryptoChannel& channel, const MeshPacketV2* pkt);

    /**
     * @brief Compute deterministic 2-byte ChannelHash from channelName + salt (+ optional custom baseKey).
     *        Guaranteed non-zero (0x0000 maps to 0x0001).
     */
    static uint16_t computeChannelHash(const char* channelName, const char* salt,
                                       const char* baseKey = nullptr);

    /**
     * @brief Derive 128-bit symmetric channel key from baseKey + channelName + salt via SHA-256.
     */
    static bool deriveChannelKey(const char* channelName, const char* salt,
                                 uint8_t outKey[16],
                                 const char* baseKey = UM_LOWSECC_BASE_KEY,
                                 uint8_t outAuthKey[16] = nullptr);

    /**
     * @brief Build a complete UMCryptoChannel object (hash + derived key + emergency detection).
     */
    static UMCryptoChannel createChannel(const char* channelName, const char* salt,
                                         const char* baseKey = UM_LOWSECC_BASE_KEY);

    /**
     * @brief Return the predefined system public channel "1".
     */
    static UMCryptoChannel createPublic1Channel(const char* baseKey = UM_LOWSECC_BASE_KEY);

    /**
     * @brief Return the predefined system emergency channel "112".
     */
    static UMCryptoChannel createEmergency112Channel(const char* baseKey = UM_LOWSECC_BASE_KEY);

    /**
     * @brief Returns true if channelName equals "1".
     */
    static bool isPublicChannelName(const char* channelName);

    /**
     * @brief Returns true if channelName equals "112".
     */
    static bool isEmergencyChannelName(const char* channelName);

    /**
     * @brief Build 16-byte AES-128-CTR nonce/counter block from packet header fields.
     */
    static void buildNonce(const MeshPacketV2* pkt, uint8_t outNonce[16]);

    /**
     * @brief Low-level AES-128-CTR stream cipher (symmetric encrypt/decrypt).
     */
    static bool aes128CtrCrypt(const uint8_t key[16], const uint8_t nonceCounter[16],
                               const uint8_t* input, size_t len, uint8_t* output);

    /**
     * @brief Legacy v1 AES-128-CFB128 cipher for backward compatibility across all SDKs.
     */
    static bool aes128Cfb128Crypt(const uint8_t key[16], const uint8_t ivIn[16],
                                  bool encrypt, const uint8_t* input, size_t len, uint8_t* output);

    /**
     * @brief Encrypt plaintext into pkt->payload using AES-128-CTR and update pkt->payloadLen.
     *        If channel.isEmergency is true, automatically sets UM_FLAG_PRIORITY_EMERGENCY.
     */
    static bool encryptPacketPayload(const UMCryptoChannel& channel, MeshPacketV2* pkt,
                                     const uint8_t* plaintext, size_t len);

    /**
     * @brief Decrypt pkt->payload into outPlaintext using AES-128-CTR.
     */
    static bool decryptPacketPayload(const UMCryptoChannel& channel, const MeshPacketV2* pkt,
                                     uint8_t* outPlaintext, size_t* outLen);
};

#endif // UM_CRYPTO_H
