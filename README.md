![Imagined by a human, created by AI — Gemini & Antigravity](https://img.shields.io/badge/Imagined_by_a_human-Created_by_AI_(Gemini_%26_Antigravity)-4285F4?style=for-the-badge&logo=google-gemini&logoColor=white)

> *Imagined by a human, created by AI — built with **Gemini** & **Antigravity**.*

## Need a GUI, Fleet Console, Web Flasher, or Library Integration Guide?
* **PC / Docker Fleet Console (with OpenStreetMap, Config Sync & OTA Rollouts):** [tools/console/README.md](tools/console/README.md)
* **One-Click GitHub Web Flasher (Chrome / Edge USB):** https://johestephan.github.io/UniversalMesh/
* **Using UniversalMesh as a Library (with ESP32 Display Example):** [docs/USING_AS_LIBRARY.md](docs/USING_AS_LIBRARY.md)
* **More examples & GUI (LilyGO, ESP32, ESP8266, etc.):** https://github.com/javastraat/UniversalMesh-Gui

---

![UniversalMesh v2.0.0-beta.1 LoRaEx Hero](docs/images/universalmesh_v2_hero.jpg)

# UniversalMesh `v2.0.0-beta.5` — LoRaEx Edition

A lightweight, deterministic Layer-3 mesh networking protocol built on **ESP-NOW** and **LoRa (`LoRaEx`)** for ESP32 and ESP8266. UniversalMesh bridges local ultra-low-latency 2.4 GHz ESP-NOW neighborhood ("Wijk") meshes with MQTT brokers and long-range **strictly-LoRa Wijk-to-Wijk (`wtwgateway`) backbones**, featuring **MAC-based telephone-style prefix addressing**, **2-hop distance-vector next-hop routing**, **explicit client Wijk registration (last 25 active clients)**, **`lowsecc` 5-channel cryptographic isolation**, a high-priority **`112` Emergency Channel**, **5-minute Wijk Discovery with GPS coordinates**, and **433 MHz Amateur Radio (`HAM_MODE`)** compliance.

---

## 🏗 Architecture & Communication Flow

![UniversalMesh v2.0.0-beta.1 LoRaEx Architecture](docs/images/universalmesh_v2_architecture.jpg)

UniversalMesh separates the network into clean reusable libraries (`lib/UniversalMesh/` for the RF/routing/crypto/Web-UI stack and `lib/UniversalMeshCoordinator/` for the IT/MQTT/WTW gateway bridge) so the entire communication stack can be dropped directly into other firmware projects.

### Telephone-Style MAC Addressing & Prefix Dialing
Instead of manually assigning colliding numeric neighborhood IDs, every Wijk and Client uses its **6-byte hardware MAC address** as its globally unique canonical identifier:

| Role | Canonical ID | How It Works |
| :--- | :--- | :--- |
| **Wijk Coordinator / Gateway** | Coordinator MAC (`originWijkMac` / `targetWijkMac`) | Scales effortlessly to 2,000+ Wijks across the Netherlands and beyond with zero central registry. |
| **Sensor / Client Node** | Client MAC (`srcMac` / `destMac`) | Automatically registers with its local Wijk Coordinator (`0x23`/`0x24`). Coordinators track the **last 25 active clients** (`ClientDirectory`). |

Just like dialing a telephone number:
* **Local Wijk Call (no prefix, `targetWijkMac = 00:00:00:00:00:00`):** Stays strictly inside the local 2.4 GHz ESP-NOW mesh and **never** consumes LoRa airtime.
* **Wijk-to-Wijk Prefix Call (`targetWijkMac = <Remote Coordinator MAC>`):** Dialing a known Wijk prefix from the dropdown (or entering a manual target Wijk MAC) routes strictly over **LoRa** (`UM_STRICT_WTW_LORA=1`) — **direct delivery** for 1-hop Wijks, **directed next-hop forwarding** (`nextHopWijkMac`) for 2–3 hop Wijks (keeping off-path Wijks silent!), or **controlled fallback flood** for unknown Wijks. You can target either the whole Wijk (`destMac = FF:FF:FF:FF:FF:FF`) or a **specific client MAC** inside it!
* **Emergency `112` Broadcast (`targetWijkMac = FF:FF:FF:FF:FF:FF`):** Preempts all queues and **always broadcasts to every Wijk** over ESP-NOW and LoRa.

---

## 🚀 Key Features in `v2.0.0-beta.5`

* **Dedicated Wijk / Home Channel (Slot 3), Home-Channel MQTT Lock & Home Assistant Auto-Discovery:**
  * **Slot 3 — Wijk / Home Channel:** Dedicated owner channel with its own `(name, salt, key, mqttEndpoint)` isolated from shared Custom Slots 4–5. Sensors use it by default via `mesh.sendHome(...)`.
  * **Anti-Flood MQTT Channel Binding:** MQTT publishing defaults strictly to the encrypted + HMAC-authenticated **Wijk / Home Channel** (`mqttChannelSlot = 2`), blocking open Public `1`, `112`, unencrypted `433 MHz` HAM, and legacy v1 frames from polluting your broker. Supports 64-character Home Assistant MQTT usernames & passwords, exponential reconnect backoff (`5s -> 300s`), and opt-in **Standalone Coordinator (No MQTT)** mode.
  * **Automatic Home Assistant MQTT Discovery:** `UniversalMeshCoordinator` automatically publishes retained `homeassistant/sensor/.../config` discovery payloads (with inferred `device_class` & units like `°C`, `%`, `dBm`, `s`, `B`) for the Gateway and every authenticated JSON sensor reporting on your Wijk Channel.
* **Drop-in-the-Wild `868 MHz` Sensor Roaming (`ownerWijkMac`, `allowRoaming`):**
  * Configure a sensor with your **Home Wijk MAC (`ownerWijkMac`)** and **Wijk / Home Channel** key, then drop it anywhere near another `868 MHz` Coordinator.
  * With **`allowRoaming` ON** (default, toggleable by each Wijk owner in `/config`), foreign `868 MHz` Coordinators perform per-client rate-limited opaque encrypted passthrough (strictly disabled on `433 MHz` HAM) without ever decrypting the payload or touching their own MQTT/chat. Your Home Wijk decrypts, publishes to your MQTT, and tracks each roaming sensor's current visiting Wijk (`viaWijkMac`) for two-way replies and OTA triggers.
* **UniversalMesh OTA Protocol Stack (`UMOta.h`, `UMHttpOta.h` — Creator's Choice):**
  * Single-packet replay-protected `UM_PAYLOAD_OTA_CMD` (`0x2B`) + `UM_PAYLOAD_OTA_STATUS` (`0x2C`) over the authenticated **Wijk / Home Channel**, carrying `{ op, counter, hwTarget, fwSha256[32], url }` — works both locally and across `868 MHz` roaming Wijks.
  * Firmware creators keep full control via `mesh.setHardwareTarget(hwTarget, fwVersion)` + `mesh.onOtaRequest(cb)`, or opt into one-line SHA-256 verified Wi-Fi HTTP Pull OTA with ESP-IDF automatic rollback via `UMHttpOta::pullAndFlash()`.
* **PC / Docker / Node.js Fleet Console (`tools/console/`) with OpenStreetMap & Opt-In Community Telemetry:**
  * Auto-discovers Coordinators on LAN via mDNS (`_universalmesh._tcp`), manages configs via `GET/POST /api/config`, syncs Wijk Channel profiles, hosts `.bin` firmware with HMAC-signed download URLs, flashes Coordinators (`/ota`), and triggers Wijk-Channel Sensor OTA rollouts (`/api/mesh/ota`).
  * Built-in **Leaflet OpenStreetMap** topology map plotting managed & seen Wijks/Repeaters by GPS coordinates with live radio link lines and RSSI tooltips.
  * Protected by a `CONSOLE_SECRET` access key (5-attempt lockout, `HttpOnly` session cookie, AES-256-GCM encrypted stored Coordinator passwords) and styled with the **Verdant-Nocturne** UI (right-side collapsible menu + High Contrast visual-aid slider).
  * **Community Telemetry Overview (Opt-In, OFF by default):** Standardized non-private `um-wijk-overview-v1` JSON (`/api/telemetry/overview`) for future central map/database reporting — shares only Wijk metadata & neighbor links, never private payloads or keys.
* **SenseCAP Indicator D1L Touch Gateway & SenseCAP Solar P1 nRF52 Repeater (PR #8 & PR #9):**
  * **SenseCAP Indicator D1L (`sensecap_d1l_wtw_868`):** Standalone 4" 480×480 RGB touch gateway (Status grid, Wijks & ring-gauge telemetry, Chat with on-screen keyboard, 112 hold-to-send, Settings, `/screen.bmp` screenshot).
  * **SenseCAP Solar P1 (`sensecap_p1_repeater_868`):** Low-power nRF52840 + Wio-SX1262 solar LoRa-only WTW repeater (`MESH_WTW_REPEATER = 3`) with Wijk Status Pages (`0x27`/`0x28`) and HMAC-signed remote Reboot / BLE-DFU (`0x29`).
  * **SX1262 Full TX Power (`140 mA` OCP) + RX Boosted Gain** (SX1262 & LR1121) and **`bootCount`-aware `SeenMessageCache`** across all boards.
* **ESP-NOW Cluster Mode (433 MHz ↔ 868 MHz ↔ MQTT) & Local Coordinator Fallback (`ClusterDirectory`, `UMWebConfig`):**
  * **MQTT-First Architecture:** Goal #1 is reliable delivery of sensor and mesh data to Network MQTT. Dedicated ESP-NOW-only Coordinators (`esp_coordinator` / `esp_coordinator_c6`) bridge local 2.4 GHz ESP-NOW traffic to MQTT, and automatically join any co-located 433 MHz / 868 MHz LoRa gateways over ESP-NOW.
  * **Cross-Band & Multi-Gateway Clustering:** Co-located gateways with **Cluster Mode ON** (default) and matching **Cluster Name** (default `"default"`) discover each other every 30s (`0x2A`), exchange remote Wijk routes, and bridge 433 MHz ↔ 868 MHz ↔ MQTT over ESP-NOW (while strictly blocking private encrypted channels from 433 MHz HAM).
  * **Runtime Controls:** Disable **Cluster Mode** in `/config` for strict isolated Wijk operation, or disable **LoRa WTW Radio** on any LoRa board to fall back cleanly to a local ESP-NOW ↔ MQTT Coordinator.
* **Hardened `lowsecc` Security & Frozen v2 Wire Format (`UMCrypto`, `UMConfig`, `SECURITY.md`):**
  * **Encrypt-then-MAC (`HMAC-SHA256`):** Every `MeshPacketV2` carries an 8-byte truncated HMAC-SHA256 MIC (`mic[8]`) verified in constant time before deduplication or relaying, while keeping mutable routing fields (`nextHopWijkMac`, `hops`, `ttl`) outside the MAC so multi-hop 868 MHz LoRa relays preserve sender authenticity.
  * **Nonce Freshness & Private `networkKey`:** NVS-persisted monotonic `bootCount` prevents CTR keystream reuse across reboots; a user-configurable `networkKey` cryptographically isolates Custom Channels 2–4 (while Public Ch `1` and `112` stay explicitly open-by-design — see [SECURITY.md](SECURITY.md)).
  * **Flood, Replay & Concurrency Hardening:** 128-entry `(messageId, payloadType, srcMac)` deduplication cache (10-minute expiry), per-second non-emergency relay token bucket, and a FreeRTOS ESP-NOW RX queue eliminating Wi-Fi callback concurrency races.
  * **Hardened Web-UI & OTA:** Per-boot CSRF tokens (`X-UM-CSRF` / `X-UM-CLI: 1`), 5-attempt Basic Auth lockout (`429`), default-password warning banner, and optional Basic Auth protection for `/`, `/status`, and `/chat`.
* **Distance-Vector 2-Hop Routing (`WijkDirectory`, `WTWRouter`, `nextHopWijkMac`):**
  * Wijk Discovery beacons carry up to **6 neighbor advertisements (1-hop & 2-hop)** so every Wijk automatically learns direct 1-hop Wijks AND the next 2 hops (up to 3 hops total) with split-horizon loop prevention.
  * Every v2 packet carries a 6-byte `nextHopWijkMac`: known direct Wijks are delivered directly, multi-hop Wijks are forwarded hop-by-hop only by the designated next hop (saving 868 MHz 1% duty cycle and avoiding 433 MHz collisions), and unknown Wijks fall back to controlled flooding (`FF..FF`).
* **Explicit Client Wijk Scan & Registration (`ClientDirectory`, Last 25 Active Clients):**
  * Clients scan local ESP-NOW Wijks (`0x25`/`0x26`), display them in the Web-UI with a one-click **Register** button (or pin a `Preferred Home Wijk MAC` in NVS), and auto-register on boot when unpinned.
  * Coordinators reply (`0x23`/`0x24`) with their identity + known 1–3 hop Wijk routes and track the last **25 active clients** with LRU eviction.

* **Strict Wijk-to-Wijk LoRa Backbone (`LoRaEx` + `UM_STRICT_WTW_LORA=1`):**
  * `RadioLib`-powered **SX1262** / **LR1121** / **SX1276** (868 MHz ISM unified default: `869.556 MHz / 62.5 kHz / SF7 / CR 4/5 / sync 0x68` in the EU 10% duty-cycle sub-band, configurable via `UM_LORA_*`) and **SX1278** (433 MHz `HAM_MODE` @ `433.775 MHz / 125 kHz / SF9 / sync 0x12` with plaintext Callsign framing and strict private-channel block).
  * Decoupled FreeRTOS task (`UM_LoRaEx`) with thread-safe priority queues and 3x ESP-NOW retry escalation.
* **5-Channel `lowsecc` Architecture (SHA-256 + AES-128-CTR):**
  * **Slot 1 — Channel `1` (Default Public):** Open default public channel; the last received public message is displayed live on the Status page and OLED.
  * **Slot 2 — Channel `112` (Emergency):** System-wide emergency channel with `PRIORITY_EMERGENCY` queue preemption and all-Wijk broadcast.
  * **Slots 3–5 — 3 Custom Private Channels:** User-configurable `Channel ID`, `Salt`, and per-channel `MQTT Endpoint` (either a topic prefix or dedicated `host:port/topic` broker).
* **Periodic Wijk Discovery (Every 5 Minutes, with Lat/Lon):**
  * Gateways and Coordinators exchange `UM_PAYLOAD_WIJK_DISCOVERY_REQ` (`0x21`) / `RESP` (`0x22`) beacons carrying `wijkMac`, friendly `wijkName`, `latitude`/`longitude`, `clientCount`, `role`, and `hops`.
  * `WijkDirectory` dynamically populates the Web-UI's **Wijk Prefix dropdown** and is immediately shared with newly registered local clients.
* **Automatic Client Registration (`ClientDirectory`, Last 25 Active Clients):**
  * Clients (`MESH_NODE`) send `UM_PAYLOAD_CLIENT_REG_REQ` (`0x23`) on boot and every 60 seconds; Coordinators reply with `UM_PAYLOAD_CLIENT_REG_ACK` (`0x24`) + known Wijk prefixes and keep an LRU table of the last 25 active clients.
* **Zero-CDN Tabbed Web-UI with HTTP Basic Auth & Wireless HTTP OTA (`UMWebConfig`):**
  * **Tab 1 (`/` — Status & Chat):** Live radio/mesh/LoRa telemetry, Channel `1` last public message, Active Registered Clients table, Discovered Wijk Prefixes table, and a **Telephone-Style Prefix Chat Dialer** (select Channel, pick Wijk Prefix from discovered Wijks, optional Target Client MAC).
  * **Tab 2 (`/config`, `/save`, `/reset`, `/reboot`, `/ota`):** Protected by **HTTP Basic Authentication** (with 5-attempt lockout + CSRF token protection; change default `admin`/`admin` immediately!), configuring Private `networkKey`, optional Status/Chat auth lock, Wi-Fi & MQTT NVS overrides (zero-code Captive Portal setup for Web-Flashed devices!), Node/Wijk Name, Latitude/Longitude, HAM Callsign, 433 MHz 112 Relay, Wi-Fi channel, Max LoRa Hops, all 5 channels, admin credentials, and **streaming HTTP OTA firmware updates** (browser progress bar or `curl -u <user>:<pass> -H "X-UM-CLI: 1" -F firmware=@firmware.bin http://<ip>/ota`).
* **Built-In Status Display (`UMStatusDisplay`):**
  * Zero-external-dependency auto-probing driver for **I2C SSD1306 OLED** (TTGO LoRa32 V2.1, T-Beam, Heltec V2/V3) and **SPI ST7789 TFT** (TTGO T-Display), showing live Wijk short MAC, active client count, IP, TX/RX/FWD counters, LoRa band, `112` alert banners, and automatic screen sleep (`UM_DISPLAY_TIMEOUT_S = 60`, wake on BOOT/PRG button or new `112`).
* **Phase 5 Companion Protocol (`UM_PLUGIN_COMPANION`):**
  * CRC-16/CCITT binary framing, Nordic UART Service (NUS) UUIDs, and `UMBiometricEmergencyPayload` (`0x10`).
* **Full v1 Backward Compatibility:**
  * Legacy v1 `MeshPacket` (`0x12`–`0x18`, AES-128-CFB128) nodes and coordinators remain wire-compatible alongside v2 packets (`version` nibble `1` vs `2`).

---

## 📦 Packet Structure (`MeshPacketV2` — 52-Byte Header + 188-Byte Payload)

Every v2 packet fits within both the 250-byte ESP-NOW limit (**240 bytes**) and the 255-byte LoRa FIFO including the 12-byte HAM callsign header (**252 bytes**):

| Field | Size (bytes) | Description |
| :--- | :--- | :--- |
| `versionFlags` | 1 | Upper 4 bits: Version (`2`). Lower 4 bits: Flags (`PRIORITY_EMERGENCY`, `WTW_ROUTABLE`, `UNENCRYPTED_HAM`, `ACK_REQ`). |
| `channelHash` | 2 | Unencrypted 16-bit SHA-256 prefix hash for fast channel filtering. |
| `messageId` | 4 | Monotonic 32-bit sequence ID for deduplication (`SeenMessageCache`) & CTR nonce. |
| `bootCount` | 2 | NVS-persisted monotonic boot counter for AES-128-CTR nonce uniqueness across reboots. |
| `originWijkMac` | 6 | Originating Wijk Coordinator MAC (`00..00` if unregistered local client). |
| `targetWijkMac` | 6 | Final Destination Wijk Prefix MAC (`00..00` = local Wijk only, `FF..FF` = all Wijks / `112`). |
| `nextHopWijkMac` | 6 | Designated Next-Hop Wijk MAC over LoRa (`= targetWijkMac` for direct delivery, intermediate Wijk for 2–3 hops, `FF..FF` for flood/112). |
| `hops` | 1 | Upper 4 bits: `HopCount`. Lower 4 bits: `MaxHops` (1–7). |
| `payloadType` | 1 | `0x01` JSON, `0x03` Chat, `0x0F` Emergency Text, `0x10` Biometric 112, `0x21`/`0x22` Wijk Discovery (+2-hop neighbors), `0x23`/`0x24` Client Registration, `0x25`/`0x26` Local Wijk Scan, `0x27`/`0x28` Wijk Status Pages, `0x29` Signed Repeater Admin, `0x2A` Cluster Sync, `0x2B`/`0x2C` Wijk-Channel OTA Command & Status ACK. |
| `ttl` | 1 | Local ESP-NOW relay hop limit. |
| `srcMac` | 6 | Originating Client/Node hardware MAC. |
| `destMac` | 6 | Destination Client MAC (`FF..FF` = Coordinator / all clients in target Wijk). |
| `appId` | 1 | Application multiplexer (`0x01` Chat, `0x03` Telemetry, `0x10` Emergency). |
| `payloadLen` | 1 | Actual payload byte length (`<= 188`). |
| `mic` | 8 | Truncated 64-bit HMAC-SHA256 Message Integrity Code (Encrypt-then-MAC over immutable header + payload). |
| `payload` | 0–188 | AES-128-CTR ciphertext (or plaintext on 433 MHz `HAM_MODE` for Public Ch `1` / `112`). |

---

## 💻 Installation & Project Structure

1. Clone the repository.
2. Copy `include/secrets.example.h` to `include/secrets.h` and enter your Wi-Fi / MQTT credentials (`secrets.h` is gitignored).
3. Copy `include/config.example.h` to `include/config.h` to set compile-time defaults (`UM_DEFAULT_NODE_NAME`, `UM_DEFAULT_LATITUDE`, `UM_DEFAULT_LONGITUDE`, `UM_DEFAULT_CALLSIGN`, `UM_DEFAULT_HAM_112_RELAY`, `UM_DEFAULT_WEB_USER`/`PASS`).
4. Build and flash using the modular PlatformIO environments in `ini/`.

### Directory Layout
* `lib/UniversalMesh/` — Core HAL (`ITransport`, `EspNowTransport`), `UMPacket.h`, `SeenMessageCache`, `EmergencyGuard`, `UMCrypto`, `UMAdmin.h`, `UMOta.h`, `UMHttpOta.h`, `PriorityPacketQueue`, `UMConfig`, `UMWebConfig`, `UMStatusDisplay`, `UMD1LDisplay`, `WijkDirectory`, `ClientDirectory`, `ClusterDirectory`, `LoRaTransport`, `WTWRouter`, `LoRaTaskRunner`, `CompanionProtocol`.
* `lib/UniversalMeshCoordinator/` — MQTT/Wi-Fi + Wijk-Channel MQTT filter + Home Assistant MQTT Auto-Discovery + WTW LoRa gateway coordinator extension.
* `tools/console/` — PC / Docker / Node.js Fleet Console with OpenStreetMap topology viewer, mDNS discovery, Coordinator config sync, OTA manager, and opt-in Community Telemetry overview.
* `examples/gateways/wtw_gateway.cpp` — Wijk-to-Wijk LoRaEx Gateway (TTGO LoRa32 V2.1 / Heltec V2 & V3) with OLED & Web-UI.
* `examples/coordinators/coordinator_v2.cpp` — v2 ESP-NOW ↔ MQTT Coordinator with Web-UI & OLED/TFT.
* `examples/clients/client_web_chat.cpp` — ESP32 / ESP32-C6 Web Chat Client with auto Wijk registration & telephone prefix dialer.
* `examples/sensors/sensor_v2_lowsecc.cpp` — Deep-sleep v2 `lowsecc` telemetry sensor.
* `docs/announce_v2_beta.html` — Release announcement blog post (Medium copy/paste ready).
* `test/test_um_v2/` — Native C++ unit test suite (`pio test -e native`).

---

## 🛠 Build, Flash & Test

```bash
# Run native C++ unit tests (19 tests: Packet v2, lowsecc, Queue, Config, WTWRouter, Roaming, OTA, EmergencyGuard, Companion)
pio test -e native

# Start PC / Docker Fleet Console (OpenStreetMap + Config Sync + OTA Rollouts)
cd tools/console && docker compose up -d --build
# or locally with Node.js 18+:
cd tools/console && npm install && npm start

# TTGO LoRa32 V2.1 Wijk-to-Wijk Gateway (433 MHz HAM_MODE or 868 MHz ISM, OLED 21/22, Strict LoRa WTW)
pio run -e ttgo_wtw_433_ham -t upload
pio run -e ttgo_wtw_868 -t upload

# Heltec WiFi LoRa 32 V3 (868 MHz or 433 MHz SX1262 HAM_MODE) or V2 (433 MHz SX1278 HAM_MODE)
pio run -e heltec_wtw_868 -t upload
pio run -e heltec_v3_wtw_433_ham -t upload
pio run -e heltec_wtw_433_ham -t upload

# LilyGO T-ETH Elite + LR1121 shield (868 MHz ISM, 869.556 MHz / 62.5 kHz / SF7, sync word 0x68, 10 % sub-band)
pio run -e eth_elite_wtw_868_lr1121 -t upload

# Heltec WiFi LoRa 32 V4 (SX1262 + GC1109 or KCT8103L front end, detected at boot; same 868 settings as above)
pio run -e heltec_v4_wtw_868 -t upload

# SenseCAP Indicator D1L (SX1262 + 480x480 touch screen: status, Wijks, chat with 112, settings; same 868 settings)
pio run -e sensecap_d1l_wtw_868 -t upload

# ESP32-C6 / ESP32 Web Chat Client (registers with local Wijk, prefix-dials remote Wijks)
pio run -e esp_client_c6 -t upload
pio run -e esp_client -t upload

# SenseCAP Solar P1 (nRF52840 + Wio-SX1262, 868 MHz solar WTW repeater, outputs UF2)
pio run -e sensecap_p1_repeater_868

# Generic ESP32 / ESP32-C6 v2 Coordinator (ESP-NOW <-> MQTT + Cluster Mode) & Deep-Sleep Sensor
pio run -e esp_coordinator -t upload
pio run -e esp_coordinator_c6 -t upload
pio run -e esp_sensor -t upload

# Legacy v1 ESP32-C6 environments (backward-compatible)
pio run -e coordinator_c6 -t upload
pio run -e sensor_node_c6 -t upload
```

---

## ⚙️ Development Stack
* **Core Logic:** C++17 (Arduino / ESP-IDF 4.x, 5.x & 6.x compatible)
* **Tested Hardware:** TTGO LoRa32 V2.1 (433 MHz SX1278 + SSD1306 OLED), Heltec WiFi LoRa 32 V2/V3, ESP32-C6 (RISC-V)
* **LoRa Stack:** RadioLib 7.x
* **Bridge Protocol:** MQTT 3.1.1 via PubSubClient
* **Serialization:** ArduinoJson 7.x

## ⚖️ License
Licensed under the Apache License, Version 2.0.
