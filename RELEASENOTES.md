# UniversalMesh Release Notes

## v2.0.0-beta.5 — SenseCAP Indicator D1L Touch Gateway, SenseCAP Solar P1 nRF52 Repeater, Wijk Status/Admin & SX1262 Full Power Fix

> Includes **PR #8** and **PR #9** contributed by PD2EMC (`javastraat`), cleanly integrated with `beta.4` ESP-NOW Cluster Mode. To stay 100% wire-compatible with deployed Solar P1 repeaters, Wijk Status & Admin keep opcodes `0x27`/`0x28`/`0x29` and local-only `UM_PAYLOAD_CLUSTER_SYNC` moved to **`0x2A`**.

### Highlights
* **SenseCAP Indicator D1L 868 MHz WTW Gateway (PR #8 — `sensecap_d1l_wtw_868`):**
  * ESP32-S3 + SX1262 over TCA9535 I2C expander RadioLib HAL with recursive I2C mutex + ST7701 4" 480×480 RGB touch panel.
  * Full touch UI: 3×4 status tile grid, Known Wijks & detail screen with ring gauges for battery/duty cycle, multi-channel Chat with To picker & on-screen keyboard, 112 hold-to-send confirmation, Settings, boot progress bar, and GitHub Pages Web Flasher target.
* **SenseCAP Solar P1 nRF52840 WTW Repeater (PR #9 — `sensecap_p1_repeater_868`):**
  * First non-ESP32 board (`nRF52840 + Wio-SX1262`, `MESH_WTW_REPEATER = 3`): low-power solar LoRa-only Wijk repeater reusing `WTWRouter` (header-only, no channel keys needed), serial CLI, battery calibration, LED auto-off, and UF2 post-build script.
* **Wijk Status Pages (`0x27`/`0x28`) & Signed Remote Admin (`0x29`, `UMAdmin.h`):**
  * Query any remote Wijk or Repeater for live plain-text telemetry (uptime, battery, duty cycle, duty drops, boot count, free heap, firmware version, heard Wijks) from Web-UI or D1L touch screen.
  * Remote **Reboot** and **Bluetooth DFU** for roof-mounted repeaters, signed with 16-byte HMAC-SHA256 + flash-persisted monotonic NTP replay counter and protected by HTTP Basic Auth + CSRF.
* **Two Critical Core Fixes (All Boards):**
  * **SX1262 Full TX Power (`setCurrentLimit(140)`) & RX Boosted Gain (SX1262 + LR1121):** Fixes RadioLib's default 60 mA SX1262 OCP limit that starved 22 dBm transmissions, recovering ~15–20 dB of real-world link budget.
  * **`SeenMessageCache` `bootCount` Keying:** Includes `pkt.bootCount` in deduplication tuples so rebooted nodes (restarting `messageId` at `1`) are never dropped as duplicates.
* **Channel `112` No-Repeat & Anti-Flood Protection (`EmergencyGuard`, `UniversalMesh`, `WTWRouter`):**
  * Leaf devices (`MESH_NODE` — LCD displays, sensors, clients) **no longer repeat `112` emergency messages** (`UM_NODE_RELAY_112 = 0` default), and Coordinators/Gateways deliver `112` into local ESP-NOW with `ttl = 0`, preventing display storms and bursts.
  * Added `EmergencyGuard` across both `UniversalMesh` and `WTWRouter` (including the nRF52 Solar P1 repeater): **60-second identical-content deduplication per sender** (even with new `messageId`s), **10-second per-sender cooldown**, and **6/minute global flood cap**.
* **Sensors-First Automatic Repeater Mode, MQTT Backoff & Standalone Coordinator Option (`UniversalMeshCoordinator`, `UniversalMesh`, `UMWebConfig`, `UMD1LSettings`):**
  * **Priority 1 = `Sensor -> Wijk -> Coordinator -> Channel -> MQTT`:** Any LoRa board with **no MQTT broker configured** (and Standalone Coordinator OFF) automatically starts in **`MESH_WTW_REPEATER` (`role = 3`)** mode — relaying LoRa WTW + ESP-NOW Cluster Mode without trapping local sensor registrations.
  * **MQTT Exponential Backoff (`5s -> 300s`):** If MQTT *is* configured but the broker is temporarily unreachable (or Wi-Fi is offline at boot), the node keeps acting as a full Coordinator/Gateway accepting and relaying all messages while retrying MQTT with exponential backoff and a `2s` socket timeout.
  * **Standalone Coordinator (No MQTT) Opt-In (`standaloneCoordinator` / `-D UM_DEFAULT_STANDALONE_COORD=1`):** For chat/hotspot/community gateways that will never run an MQTT broker, enabling **Standalone Coordinator (No MQTT)** in `/config` (or D1L `Settings -> MQTT -> No-MQTT Coord`) skips MQTT setup completely while acting as a full Wijk Coordinator/Gateway (accepting clients, chat, LCD displays, and hotspots).
* **Web-UI Enhancements:**
  * Role, RSSI Signal, and Haversine Distance + compass bearing in Known Wijk Routes, repeater mast icon & chat-target filtering, and `GET /screen.bmp` screenshot endpoint (behind Basic Auth).
  * Co-located ESP-NOW Cluster peers can also relay `WIJK_PAGE` / `WIJK_ADMIN` frames through a LoRa gateway peer.
* **Tests:** Native C++ unit test suite expanded to **15/15 passing** (adds `bootCount` deduplication and `UMAdmin` HMAC sign/verify/tamper tests alongside Cluster Mode and security tests).

---

## v2.0.0-beta.4 — ESP-NOW Cluster Mode (433 ↔ 868 ↔ MQTT Bridging), LR1121 / Heltec V4 & Unified 868 MHz

> **100% wire-compatible with `v2.0.0-beta.3`!** `MeshPacketV2` stays on the frozen 52B header + 188B payload layout; Cluster Sync uses new payload type `0x27` (`UM_PAYLOAD_CLUSTER_SYNC`) over local ESP-NOW only.

### Highlights
* **ESP-NOW Cluster Mode & Cross-Band Bridging (`ClusterDirectory`, `UniversalMesh`, `WTWRouter`):**
  * Co-located Coordinators and LoRa Gateways with **Cluster Mode ON** (default) and a matching **Cluster Name** (default `"default"`) automatically discover each other every 30s via `UM_PAYLOAD_CLUSTER_SYNC` (`0x27`) over local 2.4 GHz ESP-NOW and share their transport capabilities (`433 MHz HAM`, `868 MHz ISM`, `ESP-NOW/MQTT`) plus known remote Wijk routes.
  * **433 MHz ↔ 868 MHz Cross-Band Bridging:** A 433 MHz HAM gateway and an 868 MHz ISM gateway sitting in ESP-NOW range transparently relay transit traffic across bands (re-encrypting 433 MHz HAM frames into `lowsecc` + HMAC-SHA256 for ESP-NOW/868, while **strictly blocking** private encrypted 868 MHz channels from ever leaking onto 433 MHz amateur radio).
  * **MQTT-First Coordinator Delivery:** Dedicated ESP-NOW-only MQTT Coordinators (`esp_coordinator` & new `esp_coordinator_c6`) participate directly in the cluster, receiving both local sensor telemetry and incoming 433/868 MHz LoRa traffic over ESP-NOW for reliable Network MQTT delivery (Goal #1), even when LoRa gateways have no Wi-Fi/MQTT configured.
  * **Runtime Disable & Local Coordinator Fallback (`UMConfig`, `UMWebConfig`):**
    * Toggle **Cluster Mode** OFF in `/config` to restore strict isolated Wijk mode (e.g., for LoRa bench testing or keeping neighboring Wijks separate).
    * Toggle **LoRa WTW Radio** OFF in `/config` on any LoRa board to fall back cleanly to a local ESP-NOW ↔ MQTT Coordinator.
    * Live **ESP-NOW Cluster Peers** table + `clusterBridged` counter added to the Status page & `/status` JSON.
* **LR1121 & Heltec V4 Support (PR #7 by PD2EMC) + Unified 868 MHz Profile:**
  * Added `eth_elite_wtw_868_lr1121` (LilyGO T-ETH Elite + LR1121 shield) and `heltec_v4_wtw_868` (SX1262 + auto-detected GC1109 / KCT8103L PA front end), `UM_LORA_SYNC_WORD`, and SF/BW-aware airtime estimation.
  * Aligned all 868 MHz WTW gateways (`heltec_v4_wtw_868`, `eth_elite_wtw_868_lr1121`, `heltec_wtw_868`, `ttgo_wtw_868`) onto the unified EU 10% sub-band default (`869.556 MHz / 62.5 kHz / SF7 / CR 4/5 / sync 0x68 / 10%`) and bumped `DutyCycleTracker::MAX_RECORDS` to `256`.
  * Added `heltec_v4_wtw_868`, `eth_elite_wtw_868_lr1121`, and `esp_coordinator_c6` to the GitHub Pages Web Flasher.
* **Tests:** Native C++ suite expanded to **14/14 passing** (`test_cluster_directory_and_cross_band_bridging` verifies 433 ↔ 868 bridging, strict 433 HAM private-channel blocking, cluster loop prevention, cluster-off isolation, and NVS persistence).

---

## v2.0.0-beta.3 — Security & Wire-Format Hardening (HMAC-SHA256 MIC, `bootCount`, `networkKey` & Web-UI CSRF/Lockout)

> **Wire-Format Note:** `v2.0.0-beta.3` freezes the `MeshPacketV2` binary layout at **52-byte header + 188-byte max payload = 240 bytes** (`<= 250B` ESP-NOW; `+ 12B` HAM header = **252 bytes** `<= 255B` LoRa FIFO) to carry `bootCount` (2B) and an 8-byte truncated HMAC-SHA256 `mic[8]`. Upgrade all v2 nodes in a Wijk together; legacy v1 nodes (`MeshPacket` = 220B) remain unaffected.

### Security & Stability Highlights
* **Encrypt-then-MAC Message Integrity (`UMPacket.h`, `UMCrypto`):**
  * Split SHA-256 channel derivation into a 128-bit encryption key (`key[16]`) and a distinct 128-bit authentication key (`authKey[16]`).
  * Every `MeshPacketV2` now includes an **8-byte truncated HMAC-SHA256 MIC (`mic[8]`)** covering immutable header fields + payload while excluding mutable routing fields (`nextHopWijkMac`, `hops`, `ttl`) so multi-hop 868 MHz relays preserve end-to-end sender authenticity.
  * Constant-time MIC verification rejects forged or corrupted packets **before** touching `SeenMessageCache`, routing directories, or relaying.
* **Nonce Freshness Across Reboots (`UMConfig`, `UniversalMesh`):**
  * Added an NVS-persisted monotonic `uint16_t bootCount` (incremented on every boot) + monotonic 32-bit `messageId` folded into the 16-byte AES-128-CTR nonce.
* **Private Network Key for Custom Channels (`UMConfig`, `UMCrypto`, `UMWebConfig`):**
  * Added NVS-persisted `networkKey` (configurable in `/config` or via `UM_DEFAULT_NETWORK_KEY`) to cryptographically isolate Custom Channels 2–4 from default public deployments. Public Channels `1` and `112` remain explicitly open-by-design.
* **Replay, Flood & Concurrency Hardening (`SeenMessageCache`, `UniversalMesh`, `WTWRouter`):**
  * Expanded `SeenMessageCache` to **128 entries** keyed on `(messageId, payloadType, srcMac[6])` with a **10-minute default expiry** (`UM_SEEN_CACHE_EXPIRY_MS`).
  * Added a per-second token-bucket relay cap (`UM_RELAY_MAX_PER_SEC = 20`, bypassed for `112` emergencies).
  * Moved ESP-NOW RX callback processing onto a dedicated FreeRTOS queue (`UM_ESPNOW_RX_QUEUE_DEPTH = 24`) drained in `UniversalMesh::update()`, eliminating cross-core/Wi-Fi-task race conditions under high-rate traffic (such as DMR).
  * Fixed unaligned `UMWijkNeighborAdv` pointer casts using `memcpy` and replaced `sprintf` with `snprintf` in `UniversalMeshCoordinator`.
* **Web-UI & OTA Hardening (`UMWebConfig`):**
  * Added per-boot random CSRF token enforcement on `/save`, `/reset`, `/reboot`, and `/ota` (with `X-UM-CLI: 1` header support for `curl` automation).
  * Added Basic Auth failure backoff (**5 failed attempts -> 30-second HTTP `429` lockout**).
  * Added a prominent red warning banner in `/config` when default `admin`/`admin` credentials are active, removed hardcoded `admin:admin` from the OTA curl hint, and added an optional `lockStatusPage` toggle to protect `/`, `/status`, and `/chat` behind Basic Auth.
* **Documentation & Tests:**
  * Added [`SECURITY.md`](SECURITY.md) documenting the trust model (Public Ch 1/112 vs Private `networkKey`, 868 MHz ISM vs 433 MHz HAM) and vulnerability disclosure policy.
  * Expanded native C++ test suite to **13/13 passing**, including RFC 4231 HMAC-SHA256 vector verification, payload/header tamper rejection, multi-hop relay survival, `bootCount` nonce uniqueness, `networkKey` isolation, per-`srcMac` deduplication, and malformed packet fuzz checks.

---

## v2.0.0-beta.2 — Distance-Vector 2-Hop Routing, Next-Hop Forwarding & Explicit Client Wijk Registration

### Highlights
* **2-Hop Neighbor Sharing & Next-Hop Directed LoRa Forwarding (`UMPacket.h`, `WijkDirectory`, `WTWRouter`):**
  * Added 6-byte `nextHopWijkMac` to `MeshPacketV2` (42-byte header + 200-byte payload = 242B <= 250B ESP-NOW, + 12B HAM header = 254B <= 255B LoRa FIFO).
  * Extended Wijk Discovery beacons (`UMWijkBeaconExtPayload`) advertise up to 6 known neighbor Wijks (1-hop & 2-hop), building a 1–3 hop distance-vector routing table with split-horizon loop prevention and 12-minute stale route refresh.
  * `WTWRouter` resolves `nextHopWijkMac` per hop: **direct delivery** for 1-hop known Wijks, **directed next-hop relay** for 2–3 hop Wijks (off-path Wijks stay silent, tracked via `droppedNotNextHop`), and **controlled fallback flood** (`FF..FF`) for unknown Wijks and `112` emergencies.
* **Explicit Local Wijk Scan & Client Registration (`UniversalMesh`, `UMConfig`, `UMWebConfig`):**
  * Added `UM_PAYLOAD_LOCAL_WIJK_SCAN` (`0x25`) & `UM_PAYLOAD_LOCAL_WIJK_ANNOUNCE` (`0x26`) so clients discover all local ESP-NOW Wijks without binding prematurely.
  * Added `registerWithWijk(wijkMac)`, `POST /register_wijk`, and NVS-persisted `preferredWijkMac` so clients can choose/switch their registered Wijk from the Web-UI or `/config` (with automatic registration when unpinned).
  * Enhanced the Telephone Prefix Chat Dialer with hop/via route labels (e.g., `2h via F7:D4:C0`) and a **Custom Wijk MAC (Manual)** option to send to any undiscovered Wijk.
* **Tests:** Expanded native test suite to **10/10 passing** (`test_distance_vector_2hop_and_next_hop_routing` verifies 4-Wijk multi-hop forwarding, off-path silence, and unknown-Wijk fallback flood).

---

## v2.0.0-beta.1 — UniversalMesh-LoRaEx (MAC Prefix Dialing, Client Registry, 5 Channels, Strict LoRa WTW & `112`)

### Highlights
* **Telephone-Style MAC Addressing & Prefix Dialing (`UMPacket.h`, `UniversalMesh`, `WTWRouter`):**
  * **Wijk ID = Coordinator MAC** (`originWijkMac[6]` / `targetWijkMac[6]`), eliminating manual numeric ID collisions and scaling past 2,000+ neighborhoods automatically.
  * **Client ID = Sensor/Client MAC** (`srcMac[6]` / `destMac[6]`).
  * **Local vs Remote Prefix Routing:** Zero prefix (`00:00:00:00:00:00`) keeps communication strictly inside the local 2.4 GHz ESP-NOW Wijk mesh; dialing a remote Wijk MAC prefix routes strictly over LoRa (`UM_STRICT_WTW_LORA=1`) to that Wijk or a specific client inside it; `112` always broadcasts to all Wijks (`FF:FF:FF:FF:FF:FF`).
* **Client Registration & Last-25 Active Client Directory (`ClientDirectory`):**
  * Clients (`MESH_NODE`) automatically register with their local Wijk Coordinator via `UM_PAYLOAD_CLIENT_REG_REQ` (`0x23`) / `ACK` (`0x24`).
  * Coordinators/Gateways track the last **25 active clients** (`UM_MAX_ACTIVE_CLIENTS = 25`) with LRU eviction and immediately push known remote Wijk prefixes to newly registered clients.
* **5-Channel Architecture, Public Channel `1` & `112` All-Wijk Broadcast (`UMConfig`, `UMCrypto`):**
  * Slot 1: Fixed Public Channel `1` (default public channel; last message shown on Status page & OLED).
  * Slot 2: Fixed Emergency Channel `112` (`PRIORITY_EMERGENCY` queue preemption, always broadcast to every Wijk).
  * Slots 3–5: Three user-configurable private `lowsecc` channels (`Channel ID`, `Salt`, and per-channel `MQTT Endpoint` supporting topic prefixes or custom `host:port/topic` brokers).
* **Periodic Wijk Discovery (5-Minute Beacon with Lat/Lon, `WijkDirectory`):**
  * Gateways/Coordinators broadcast `UM_PAYLOAD_WIJK_DISCOVERY_REQ` (`0x21`) / `RESP` (`0x22`) every 5 minutes (plus initial boot discovery and manual trigger), exchanging Coordinator MAC, friendly name, GPS coordinates (`lat`/`lon`), active client count, role, and hops.
* **Tabbed Zero-CDN Web-UI with HTTP Basic Auth (`UMWebConfig`):**
  * Tab 1 (`/`): Live Node/LoRa/Mesh status, Channel `1` last public message, Active Registered Clients table (up to 25), Discovered Wijk Prefixes table, and a **Telephone-Style Prefix Chat Dialer** with dynamic Wijk prefix dropdown + optional Target Client MAC datalist.
  * Tab 2 (`/config`, `/save`, `/reset`, `/reboot`): Protected by HTTP Basic Auth (default `admin` / `admin`) for NVS settings including Node/Wijk Name, Lat/Lon, HAM Callsign, 433 MHz 112 Relay, Wi-Fi channel, Max LoRa Hops, 5 channels, and admin password.
* **LoRaEx Strict Wijk-to-Wijk Gateway (`LoRaTransport`, `LoRaTaskRunner`, `WTWRouter`):**
  * `RadioLib` SX1262 (868 MHz ISM, 1% hourly `DutyCycleTracker` with 2x reserve for `112`) and SX1278 (433 MHz `HAM_MODE` @ 433.775 MHz SF9 BW125 with plaintext Callsign header and strict private-channel filter).
  * Dedicated FreeRTOS task (`UM_LoRaEx`) + 3x ESP-NOW MAC-ACK retry escalation.
* **Built-In Status Display (`UMStatusDisplay`) & Companion Protocol (`CompanionProtocol`):**
  * Auto-probing zero-dependency I2C SSD1306 OLED (TTGO LoRa32 V2.1, T-Beam, Heltec V2/V3) & ST7789 SPI TFT (TTGO T-Display) displaying short Wijk MAC, active client count, IP, TX/RX/FWD counters, and `112` banners.
  * Phase 5 CRC-16 framed binary protocol & `UMBiometricEmergencyPayload` (`0x10`).
* **PlatformIO Environments & Native Tests:** Added `ttgo_wtw_433_ham`, `ttgo_wtw_868`, `heltec_wtw_868`, `heltec_wtw_433_ham`, `esp_client_c6`, `esp_client`, `esp_coordinator`, `esp_sensor`, and `native` unit tests (9/9 passing via `pio test -e native`).

### Migration Notes (v1.x -> v2.0.0-beta.1)
* Legacy v1 `MeshPacket` nodes and coordinators (`coordinator_c6`, `coordinator_secure_c6`, `sensor_node_c6`, `sensor_node_secure_c6`) remain wire-compatible (`version` nibble `1` vs `2`).
* All v2 features live inside `lib/UniversalMesh/` and `lib/UniversalMeshCoordinator/` and are toggled via `-D UM_*` build flags.

---

## v1.0.0
* Initial UniversalMesh ESP-NOW <-> MQTT Coordinator and Deep-Sleep Sensor Node release.
