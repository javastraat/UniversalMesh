# UniversalMesh Release Notes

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
