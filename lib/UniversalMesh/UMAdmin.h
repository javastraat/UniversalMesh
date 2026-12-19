#ifndef UM_ADMIN_H
#define UM_ADMIN_H

// Admin commands to a Wijk over the mesh (UM_PAYLOAD_WIJK_ADMIN).
//
// The packet itself travels on the Public channel, whose key everybody has, so the command inside carries its own
// signature: HMAC-SHA256 with the admin key, a secret the owner sets on the sender and on the target.
// Against replays the command carries a counter that must be higher than the last one the target took. Senders use
// their Unix time (gateways keep NTP time), so several senders can share one admin key and the target needs no clock.

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "UMCrypto.h"

#define UM_ADMIN_VERSION     1
#define UM_ADMIN_OP_REBOOT   1   // restart the firmware
#define UM_ADMIN_OP_DFU_BLE  2   // restart into the bootloader's Bluetooth update mode
#define UM_ADMIN_TAG_SIZE    16
#define UM_ADMIN_KEY_SIZE    32
#define UM_ADMIN_MIN_TIME    1700000000UL   // a sender's clock below this is not set: refuse to send

typedef struct __attribute__((packed)) {
  uint8_t  version;                  // UM_ADMIN_VERSION
  uint8_t  op;                       // UM_ADMIN_OP_*
  uint32_t counter;                  // must rise per target: the sender's Unix time
  uint8_t  target[6];                // the Wijk the command is for (also in the header, signed here)
  uint8_t  tag[UM_ADMIN_TAG_SIZE];   // HMAC-SHA256(admin key, all bytes above), first 16 bytes
} UMAdminPayload;

// The admin key from the passphrase the owner types (sender and target must use the same passphrase)
inline void umAdminKey(const char* passphrase, uint8_t key[UM_ADMIN_KEY_SIZE]) {
  static const char kPrefix[] = "UM-ADMIN-v1:";
  uint8_t buf[sizeof(kPrefix) - 1 + 64];
  size_t pl = sizeof(kPrefix) - 1, n = passphrase ? strnlen(passphrase, 64) : 0;
  memcpy(buf, kPrefix, pl);
  if (n) memcpy(buf + pl, passphrase, n);
  UMCrypto::sha256(buf, pl + n, key);
  memset(buf, 0, sizeof buf);
}

inline void umAdminTag(const uint8_t key[UM_ADMIN_KEY_SIZE], const UMAdminPayload& p, uint8_t out[UM_ADMIN_TAG_SIZE]) {
  uint8_t mac[32];
  UMCrypto::hmacSha256(key, UM_ADMIN_KEY_SIZE, reinterpret_cast<const uint8_t*>(&p),
                       offsetof(UMAdminPayload, tag), mac);
  memcpy(out, mac, UM_ADMIN_TAG_SIZE);
}

inline void umAdminSign(const uint8_t key[UM_ADMIN_KEY_SIZE], uint8_t op, uint32_t counter, const uint8_t target[6],
                        UMAdminPayload& p) {
  memset(&p, 0, sizeof p);
  p.version = UM_ADMIN_VERSION;
  p.op = op;
  p.counter = counter;
  memcpy(p.target, target, 6);
  umAdminTag(key, p, p.tag);
}

// True when the payload is a well-formed command for `me`, signed with `key`. The counter check is the caller's.
inline bool umAdminVerify(const uint8_t key[UM_ADMIN_KEY_SIZE], const uint8_t* data, size_t len, const uint8_t me[6],
                          UMAdminPayload& out) {
  if (!data || len != sizeof(UMAdminPayload)) return false;
  memcpy(&out, data, sizeof out);
  if (out.version != UM_ADMIN_VERSION || memcmp(out.target, me, 6) != 0) return false;
  uint8_t want[UM_ADMIN_TAG_SIZE];
  umAdminTag(key, out, want);
  uint8_t diff = 0;
  for (size_t i = 0; i < UM_ADMIN_TAG_SIZE; i++) diff |= (uint8_t)(want[i] ^ out.tag[i]);   // constant time
  return diff == 0;
}

inline const char* umAdminOpName(uint8_t op) {
  return op == UM_ADMIN_OP_REBOOT ? "reboot" : op == UM_ADMIN_OP_DFU_BLE ? "dfu" : "?";
}

#endif  // UM_ADMIN_H
