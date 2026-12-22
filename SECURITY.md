# Security Policy

## Supported Versions

| Version | Supported | Notes |
| :--- | :---: | :--- |
| `2.0.0-beta.3+` | Yes | Freeze of `MeshPacketV2` wire format with 8-byte HMAC-SHA256 MIC, NVS `bootCount` nonce hardening, private `networkKey`, and Web-UI CSRF/lockout protections. |
| `2.0.0-beta.1` / `beta.2` | No | Pre-hardening beta wire format without packet MIC. Upgrade all nodes in a Wijk together. |
| `1.x` (Legacy ESP-NOW) | Legacy only | Wire-compatible for existing sensor deployments; no new security features planned. |

---

## Trust Model & Security Architecture

UniversalMesh is designed for community resilient meshes running across **2.4 GHz ESP-NOW** and **LoRa (`868 MHz ISM` / `433 MHz Amateur Radio`)**. Understanding what is intentionally public versus cryptographically protected is essential before deploying:

### 1. Public Channels (`Channel 1` & `Channel 112`) — Open by Design
* **Channel `1` (Public)** and **Channel `112` (Emergency)** use well-known public channel derivation keys so any UniversalMesh node or Wijk gateway can interoperate out of the box and relay emergency alerts across neighborhoods without pre-shared key distribution.
* **Do not treat Channel `1` or `112` as confidential.** On `868 MHz ISM`, packets are encrypted and integrity-checked with the public channel key/MIC to prevent accidental corruption; on `433 MHz HAM_MODE`, payloads are transmitted in **plaintext with an amateur callsign header** to comply with international amateur radio regulations prohibiting encryption.

### 2. Private Custom Channels (Slots 2–4) — `lowsecc` + Private `networkKey`
* Custom channels derive **separate 128-bit encryption (`key`) and authentication (`authKey`) keys** via SHA-256 over `networkKey + channelId + salt`.
* **Always set a unique `networkKey`** (via `/config` -> *Private Network Key* or `UM_DEFAULT_NETWORK_KEY`) for private groups so channel hashes, AES-128-CTR keystreams, and HMAC-SHA256 tags are isolated from other deployments.
* **Encrypt-then-MAC (`MeshPacketV2`):** Every v2 packet carries an **8-byte truncated HMAC-SHA256 MIC (`mic[8]`)** authenticated over the immutable packet header (`versionFlags` minus HAM bit, `channelHash`, `messageId`, `bootCount`, `originWijkMac`, `targetWijkMac`, `payloadType`, `srcMac`, `destMac`, `appId`, `payloadLen`) and the payload. Mutable per-hop routing fields (`nextHopWijkMac`, `hops`, `ttl`) are excluded so multi-hop `868 MHz` LoRa relays preserve end-to-end sender authenticity.
* **Nonce Freshness:** Each node persists a monotonic `uint16_t bootCount` in NVS (incremented on every boot) combined with a monotonic 32-bit `messageId`, `srcMac`, and `channelHash` inside the 16-byte AES-128-CTR nonce to prevent keystream reuse across reboots.
* **Strict `433 MHz HAM_MODE` Isolation:** Private custom channels are **never** transmitted over `433 MHz` amateur radio links (`WTWRouter` blocks them unconditionally). Full encrypted private Wijk-to-Wijk routing operates on `868 MHz ISM`.

### 3. Replay, Flood & Resource Protections
* **Verify Before State Mutation:** `UniversalMesh::handleV2Receive()` verifies a known channel hash and valid HMAC-SHA256 MIC **before** recording into `SeenMessageCache`, updating `ClientDirectory`/`WijkDirectory`, or relaying packets.
* **Per-Sender Deduplication:** `SeenMessageCache` tracks 128 entries keyed by `(messageId, payloadType, srcMac)` with a 10-minute expiry (`UM_SEEN_CACHE_EXPIRY_MS`).
* **Relay Rate Limiting & `112` No-Repeat / Anti-Flood Guard (`EmergencyGuard`):**
  * Non-emergency ESP-NOW relays are capped via a per-second token bucket (`UM_RELAY_MAX_PER_SEC = 20`).
  * Leaf devices (`MESH_NODE` — LCD displays, sensors, clients) **never repeat `112` messages** by default (`UM_NODE_RELAY_112 = 0`), and Coordinators/Gateways inject `112` into local ESP-NOW with `ttl = 0` so displays receive each alert once without broadcast storms.
  * `EmergencyGuard` enforces **60-second identical-content deduplication per sender** (even across fresh `messageId`s), a **10-second per-sender cooldown**, and a **6 messages/minute global cap** across both ESP-NOW (`UniversalMesh`) and LoRa (`WTWRouter`).
* **Thread-Safe RX Queuing:** ESP-NOW Wi-Fi receive callbacks enqueue raw frames onto a bounded FreeRTOS queue (`UM_ESPNOW_RX_QUEUE_DEPTH = 24`) drained on the main loop task.
* **MQTT Single-Channel Binding (`mqttChannelSlot`):** Coordinators and Gateways can bind MQTT ingestion to a single private Custom Channel (Slots 3–5 in `/config` -> *Wi-Fi & MQTT* or `Settings -> MQTT` on D1L). When bound, **only** AES-128-CTR encrypted and HMAC-SHA256 authenticated v2 frames on that enabled slot (requiring a non-empty Salt or Private Network Key) are published to the MQTT broker (e.g., Home Assistant), while open Public `1`, `112`, unencrypted `433 MHz` HAM frames, and legacy v1 packets are blocked from polluting or flooding MQTT storage.

### 4. Web-UI & OTA Administration (`UMWebConfig`)
* `/config`, `/save`, `/reset`, `/reboot`, and `/ota` require **HTTP Basic Auth** and enforce a **per-boot random CSRF token** (`csrf` form field or `X-UM-CSRF` header; CLI/curl automation may pass `-H "X-UM-CLI: 1"`).
* **Auth Failure Lockout:** 5 consecutive failed Basic Auth attempts trigger a 30-second HTTP `429 Too Many Requests` lockout.
* **Change Default Credentials Immediately:** Freshly flashed devices default to `admin` / `admin` and display a prominent warning banner in `/config` until changed.
* **Optional Full Lockout:** Enable *"Require Basic Auth for Status, Chat & JSON API"* (`lockStatusPage`) in `/config` when deploying on shared or untrusted Wi-Fi networks.
* **Transport Notice:** The embedded ESP32 web server runs over plain HTTP for local LAN / Captive Portal management. Keep management interfaces on trusted local networks or behind a VPN/reverse proxy with TLS, and **never** expose port 80 of a node directly to the public internet.

---

## Reporting a Vulnerability

If you discover a security vulnerability in UniversalMesh:

1. **Please do NOT open a public GitHub Issue** with exploit details before a fix is available.
2. Use **GitHub Private Vulnerability Reporting** (*Security -> Advisories -> Report a vulnerability*) on the repository, or contact the maintainer privately via GitHub (`@johestephan`).
3. Include a clear description, affected version/environment, reproduction steps (or a native unit test under `test/test_um_v2/`), and impact assessment.

We aim to acknowledge reports within 7 days and coordinate a fix and advisory release promptly.
