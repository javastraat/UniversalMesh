# Using UniversalMesh v2 as a Library in Your Own ESP32 Projects

UniversalMesh v2 (`lib/UniversalMesh` and `lib/UniversalMeshCoordinator`) is packaged as a standalone PlatformIO library (`library.json`) so you can embed it directly as the communication stack inside other firmware projects — such as **ESP32 smart displays**, **ham-radio hotspots**, **home sensors**, or **custom field terminals**.

This guide walks through:
1. Adding UniversalMesh to `platformio.ini` cleanly (without `config.h` collisions)
2. Core concepts: MAC-based addressing, channels, `ttl`, and Wijk registration
3. A **complete, copy-paste-ready ESP32 Smart Display example** receiving local updates, cross-Wijk LoRa updates, and full-screen `112` emergency alerts — with built-in Web-UI & wireless HTTP OTA.

---

## 1. Adding UniversalMesh to Your Project (`platformio.ini`)

Pin UniversalMesh to a release tag or commit SHA via `lib_deps`:

```ini
[env:esp32_display]
platform = espressif32
board = esp32dev                     ; or esp32-s3-devkitc-1 / esp32-c6-devkitc-1
framework = arduino
board_build.partitions = min_spiffs.csv ; Dual 1.9 MB OTA slots on 4 MB flash!

lib_deps =
    https://github.com/johestephan/UniversalMesh.git#v2.0.0-beta.2
    bblanchon/ArduinoJson @ ^7.0.4
    ; Add your display driver here (e.g. bodmer/TFT_eSPI, lovyan03/LovyanGFX, zinggjm/GxEPD2)

build_flags =
    -D UM_ROLE_SENSOR                ; Client/Node role (registers with local Wijk)
    -D UM_STRICT_WTW_LORA=1          ; Foreign-Wijk traffic only accepted via LoRa gateway
    -D UM_FEATURE_WEBCONFIG          ; Optional: built-in Web-UI + Basic Auth + HTTP OTA
    -D UM_NO_LEGACY_CONFIG_H         ; Prevents colliding with your project's own include/config.h!
    -D UM_DEBUG_MODE=1
```

### Avoiding `config.h` Collisions
`UMBuildConfig.h` automatically looks for user compile-time overrides in this order:
1. `um_config.h` (recommended for downstream projects)
2. `config.h` (legacy fallback, skipped if `-D UM_NO_LEGACY_CONFIG_H` is set)
3. Disabled completely if `-D UM_NO_USER_CONFIG` is set

If your display project already has `include/config.h`, pass `-D UM_NO_LEGACY_CONFIG_H` (or `-D UM_NO_USER_CONFIG`) and put any UniversalMesh compile-time defaults in `include/um_config.h`:

```cpp
// include/um_config.h (optional)
#pragma once
#define UM_DEFAULT_NODE_NAME     "Hallway-Display"
#define UM_DEFAULT_WIFI_CHANNEL  1
#define UM_DEFAULT_LATITUDE      52.3676f
#define UM_DEFAULT_LONGITUDE     4.9041f
#define UM_DEFAULT_WEB_USER      "admin"
#define UM_DEFAULT_WEB_PASS      "admin"
```

### Build Flags Reference

| Flag | Purpose |
| :--- | :--- |
| `-D UM_ROLE_SENSOR` | Client/Node role (auto-scans local Wijks, registers with home Wijk) |
| `-D UM_ROLE_COORDINATOR` | Local Wijk Coordinator (tracks last 25 active clients, MQTT bridge) |
| `-D UM_ROLE_WTW_GATEWAY` + `-D UM_PLUGIN_LORA_EX` | LoRaEx Wijk-to-Wijk Gateway (requires `jgromes/RadioLib @ ^7.1.0`) |
| `-D UM_FEATURE_WEBCONFIG` | Enables tabbed Web-UI (`/`, `/config`, `/status`, `/chat`, `/register_wijk`, `/ota`) |
| `-D UM_NO_OTA` | Disables `/ota` HTTP firmware upload handler inside `UMWebConfig` |
| `-D UM_NO_USER_CONFIG` | Disables all auto-inclusion of `um_config.h` / `config.h` |
| `-D UM_NO_LEGACY_CONFIG_H` | Skips `config.h` while still honoring `um_config.h` |
| `-D UM_FEATURE_DISPLAY` | Enables UniversalMesh's own status OLED/TFT driver (omit when your app owns the display!) |

> **Tip for Display Projects:** Do **not** define `-D UM_FEATURE_DISPLAY` when your own application drives the screen with TFT_eSPI / LovyanGFX / LVGL / GxEPD2 — that keeps UniversalMesh's built-in display driver completely out of your SPI/I2C bus.

---

## 2. How Communication Works (Mental Model)

UniversalMesh uses **telephone-style MAC addressing**:
- **Client ID** = your ESP32's hardware MAC (`mesh.localMac()`).
- **Wijk ID (Prefix)** = the local Coordinator/Gateway's hardware MAC (`mesh.homeWijkMac()`).
- On boot, your display node automatically scans local ESP-NOW Wijks (`0x25`/`0x26`), registers with its home Wijk (`0x23`/`0x24`), and learns all **1–3 hop remote Wijk prefixes** from the Coordinator!

### Sending Messages with `sendV2Dial(...)`

```cpp
bool ok = mesh.sendV2Dial(
    channelId,        // "1" (Public), "112" (Emergency), or custom slot name e.g. "displays"
    targetWijkMac,    // nullptr / 00..00 = local Wijk only; <RemoteWijkMAC> = LoRa WTW; FF..FF = all Wijks
    targetClientMac,  // nullptr / FF..FF = all clients + Coordinator; <ClientMAC> = specific display
    payloadType,      // UM_PAYLOAD_SENSOR_JSON (0x01), UM_PAYLOAD_CHAT_TEXT (0x03), UM_PAYLOAD_EMERGENCY_TEXT (0x0F)
    appId,            // Your application multiplexer byte (e.g. 0x20 for Display messages!)
    payloadBytes,     // Up to 200 bytes (JSON, UTF-8 text, or packed binary struct)
    payloadLen,
    false,            // unencryptedHam (keep false; 433 MHz gateways handle HAM plaintext policy)
    ttl               // Local ESP-NOW relay hops: 4 = multi-hop mesh, 0 = single-hop (no relay)
);
```

### Choosing `ttl`
- **`ttl = 4` (default):** Powered nodes in the local Wijk relay the packet up to 4 ESP-NOW hops to reach displays far from the Coordinator.
- **`ttl = 0`:** Single-hop delivery (received by everyone in direct ESP-NOW range, relayed by nobody). Ideal for high-rate streams (e.g. live audio/telemetry) where rebroadcasts waste airtime.

### Choosing `appId` & Channels
Use **`appId`** to separate display traffic from chat or sensor telemetry, and use **channels** to separate public, emergency, and private traffic:
- **Channel `"1"` (Public):** Open neighborhood messages (e.g. community announcements, weather).
- **Channel `"112"` (Emergency):** Always preempts queues and broadcasts to all Wijks — ideal for a **full-screen red emergency banner** on every display!
- **Custom Channel (e.g. `"displays"` + shared salt):** Encrypted via `lowsecc` (AES-128-CTR) so only your displays and Coordinator/MQTT bridge can read/write private dashboard tiles.

---

## 3. Complete Example: ESP32 Smart Display Node

Below is a minimal, production-style skeleton for an **ESP32 Display Node** (works with TFT_eSPI, LovyanGFX, LVGL, or E-Paper — just plug your draw calls into `renderScreen()` and `renderEmergencyScreen()`).

### Display JSON Payload Convention (`appId = 0x20`, <= 200 bytes)
Any sender (another ESP32, a remote Wijk over LoRa, or Home Assistant via MQTT) can update either **one specific display** (by its Client MAC) or **every display in a Wijk** (`destMac = FF:FF:FF:FF:FF:FF`):

```json
{"title":"Living Room","body":"21.4 C | Solar +1.8 kW","icon":"sun","beep":0}
```

### `src/main.cpp`

```cpp
#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include "UniversalMesh.h"
#include "UMConfig.h"
#include "UMWebConfig.h"

// Application ID dedicated to display updates (0x00..0xFF)
static constexpr uint8_t APP_ID_DISPLAY = 0x20;
static constexpr uint8_t APP_ID_BUTTON  = 0x21;

UniversalMesh mesh;
UMConfig      umConfig;
UMWebConfig   webConfig;

// --- Replace these two functions with your TFT_eSPI / LovyanGFX / LVGL / E-Paper code ---
static void renderScreen(const char* channel, const char* fromMac, const char* title, const char* body) {
  Serial.printf("[DISPLAY] [%s from %s] %s: %s\n", channel, fromMac, title, body);
  // tft.fillScreen(TFT_BLACK);
  // tft.drawString(title, 10, 10, 4);
  // tft.drawString(body,  10, 50, 2);
}

static void renderEmergency112(const char* fromMac, const char* alertText) {
  Serial.printf("[DISPLAY] !!! 112 EMERGENCY from %s: %s !!!\n", fromMac, alertText);
  // tft.fillScreen(TFT_RED);
  // tft.setTextColor(TFT_WHITE, TFT_RED);
  // tft.drawString("112 EMERGENCY", 10, 10, 4);
  // tft.drawString(alertText, 10, 60, 2);
}

// --- Incoming UniversalMesh v2 Packet Handler ---
static void onMeshV2Message(const MeshPacketV2* pkt,
                            const uint8_t* payload,
                            size_t len,
                            bool isEmergency112,
                            const uint8_t* senderMac) {
  (void)senderMac;
  if (!pkt || !payload || len == 0) return;

  char fromMac[18];
  umMacToString(pkt->srcMac, fromMac);

  char text[UM_MAX_PAYLOAD_SIZE + 1];
  size_t n = (len > UM_MAX_PAYLOAD_SIZE) ? UM_MAX_PAYLOAD_SIZE : len;
  memcpy(text, payload, n);
  text[n] = '\0';

  // 1. Always give Channel 112 highest visual priority
  // 1. Always prioritize Emergency 112 alerts (guaranteed non-repeating & anti-flood protected:
  //    leaf displays never re-broadcast 112, identical content is deduped for 60s per sender,
  //    and bursts are rate-limited to 1/10s per sender and 6/min globally)
  if (isEmergency112 || umHasFlag(pkt, UM_FLAG_PRIORITY_EMERGENCY)) {
    renderEmergency112(fromMac, text);
    return;
  }

  int slot = mesh.findChannelSlotByHash(pkt->channelHash);
  const char* chName = (slot >= 0) ? mesh.channelAt(slot).channelName : "?";

  // 2. Handle structured Display JSON payloads (appId == 0x20)
  if (pkt->appId == APP_ID_DISPLAY) {
    JsonDocument doc;
    if (deserializeJson(doc, text) == DeserializationError::Ok) {
      const char* title = doc["title"] | "Notice";
      const char* body  = doc["body"]  | text;
      renderScreen(chName, fromMac, title, body);
      return;
    }
  }

  // 3. Fallback: show plain Channel 1 public / chat messages on the display
  if (slot == 0 || pkt->payloadType == UM_PAYLOAD_CHAT_TEXT) {
    renderScreen(chName, fromMac, "Mesh Message", text);
  }
}

// --- Example: Send a Button Press / Ack Back to the Local Wijk (or a Remote Wijk!) ---
static void sendButtonAck(const char* buttonName, const uint8_t remoteWijkMac[6] = nullptr) {
  JsonDocument doc;
  doc["display"] = umConfig.data().nodeName;
  doc["btn"]     = buttonName;
  doc["uptime"]  = millis() / 1000UL;

  String json;
  serializeJson(doc, json);

  // remoteWijkMac == nullptr -> Local Wijk only (ESP-NOW)
  // remoteWijkMac == <Coordinator MAC> -> Routed over LoRa to that remote Wijk!
  uint8_t bcastClient[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  mesh.sendV2Dial("displays", remoteWijkMac, bcastClient,
                  UM_PAYLOAD_SENSOR_JSON, APP_ID_BUTTON,
                  reinterpret_cast<const uint8_t*>(json.c_str()), json.length(),
                  false, 4);
}

// --- Wire UMWebConfig Status & Explicit Wijk Picker (gives you Web-UI + OTA for free!) ---
static char gMyMac[18] = {0};
static char gHomeWijk[18] = {0};

static void fillStatus(UMWebStatusSnapshot* out) {
  const UMMeshStats& ms = mesh.stats();
  umMacToString(mesh.localMac(), gMyMac);
  umMacToString(mesh.homeWijkMac(), gHomeWijk);
  out->wifiConnected     = (WiFi.status() == WL_CONNECTED);
  out->wifiChannel       = mesh.wifiChannel();
  out->myMacStr          = gMyMac;
  out->homeWijkMacStr    = gHomeWijk;
  out->homeWijkName      = mesh.homeWijkName();
  out->registered        = mesh.isRegisteredWithWijk();
  out->rxCount           = ms.rxPackets;
  out->txCount           = ms.txPackets;
  out->emergency112Count = ms.emergency112;
  out->lastEvent         = ms.lastEvent;
  out->lastPublicMsg     = ms.lastPublicMsg;
  out->lastPublicFrom    = ms.lastPublicFrom;
}

static bool handleRegisterWijk(const uint8_t wijkMac[6], bool savePreferred) {
  if (savePreferred) {
    UMNodeConfig next = umConfig.data();
    if (wijkMac && !umMacIsZero(wijkMac) && !umMacIsBroadcast(wijkMac)) {
      umMacToString(wijkMac, next.preferredWijkMac);
    } else {
      next.preferredWijkMac[0] = '\0';
    }
    umConfig.save(next);
  }
  return mesh.registerWithWijk(wijkMac);
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  // 1. Load persistent NVS config (Wi-Fi, Name, Preferred Wijk, 5 Channels, Basic Auth)
  umConfig.load();

  // Optional: pre-enable Slot 2 ("displays") on first boot before user customizes via /config
  if (!umConfig.hasStoredConfig()) {
    umConfig.data().channels[2].enabled = true;
    strncpy(umConfig.data().channels[2].channelId, "displays", sizeof(umConfig.data().channels[2].channelId) - 1);
    strncpy(umConfig.data().channels[2].salt, "my-display-salt", sizeof(umConfig.data().channels[2].salt) - 1);
  }

  // 2. Connect Wi-Fi (or start 60s Captive Portal if Wi-Fi is not configured yet)
  webConfig.setStatusProvider(fillStatus);
  webConfig.setWijkDirectory(&mesh.wijkDirectory());
  webConfig.setLocalWijkDirectory(&mesh.localWijkDirectory());
  webConfig.setRegisterWijkHandler(handleRegisterWijk);

  if (umConfig.data().wifiSsid[0] != '\0') {
    UniversalMesh::connectWiFiOnChannel(umConfig.data().wifiSsid, umConfig.data().wifiPass,
                                        umConfig.data().wifiChannel, 12000);
  } else {
    webConfig.begin(umConfig, UM_WEBCONFIG_AUTO_TIMEOUT_MS);
    while (webConfig.isActive()) {
      webConfig.update();
      delay(10);
    }
  }

  uint8_t ch = (WiFi.status() == WL_CONNECTED) ? WiFi.channel() : umConfig.data().wifiChannel;

  // 3. Start UniversalMesh v2 (automatically scans local Wijks & registers on boot!)
  mesh.configureFromConfig(umConfig.data());
  mesh.begin(ch, MESH_NODE);
  mesh.onReceiveV2(onMeshV2Message);

  // 4. Start LAN Web-UI + Basic Auth Config + Wireless HTTP OTA (/ota)
  webConfig.setLocalMac(mesh.localMac());
  if (WiFi.status() == WL_CONNECTED) {
    webConfig.beginStation(umConfig);
  }

  renderScreen("1", "BOOT", umConfig.data().nodeName, "Waiting for mesh updates...");
}

void loop() {
  mesh.update();
  webConfig.update();
  // Poll touch / hardware buttons here and call sendButtonAck("OK");
}
```

---

## 4. Pushing Wireless OTA Updates to Your Displays

Because `UMWebConfig` includes built-in **HTTP Basic Auth OTA** (`/ota`), once your display is mounted on a wall you never need to plug in USB again:

- **Via Browser:** Open `http://<display-ip>/config` (default `admin` / `admin`), scroll to **Firmware Update (OTA)**, pick `.pio/build/esp32_display/firmware.bin`, and click **Upload .bin**.
- **Via CLI / CI script:**
  ```bash
  curl -u admin:admin -F "firmware=@.pio/build/esp32_display/firmware.bin" http://<display-ip>/ota
  ```

---

## 5. Offline / No-Wi-Fi Battery Displays (ESP-NOW Only)

If your display runs on battery (e.g. an E-Paper board) and doesn't need Wi-Fi or a Web-UI:
1. Omit `-D UM_FEATURE_WEBCONFIG` from `build_flags`.
2. Call `mesh.findCoordinatorChannel()` once on first boot, store the channel in `RTC_DATA_ATTR`, and call `mesh.begin(rtcChannel, MESH_NODE)`.
3. Set `mesh.setNodeName("EInk-Kitchen")`, `mesh.setLocation(52.3676f, 4.9041f)`, and `mesh.configureChannel("displays", "my-display-salt")` before `begin()`.
4. Call `mesh.registerWithLocalWijk()` (or `mesh.update()`) to register with the local Wijk, listen during a wake window, and go back to deep sleep!
