#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include "UniversalMesh.h"
#include "UMConfig.h"
#if defined(UM_FEATURE_WEBCONFIG)
  #include "UMWebConfig.h"
#endif

#ifndef NODE_NAME
  #define NODE_NAME "UM-Sensor-V2"
#endif

#define APP_ID_TELEMETRY 0x03
#define SLEEP_SECONDS    30

UniversalMesh mesh;
UMConfig      umConfig;
#if defined(UM_FEATURE_WEBCONFIG)
UMWebConfig   webConfig;
#endif

RTC_DATA_ATTR uint8_t rtcCoordinatorMac[6] = {0};
RTC_DATA_ATTR uint8_t rtcChannel = 0;
RTC_DATA_ATTR bool    rtcIsConfigured = false;

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== UniversalMesh v" UM_VERSION " lowsecc Sensor ===");

  umConfig.load();

#if defined(UM_FEATURE_WEBCONFIG)
  // Hold BOOT (GPIO0) for 3s or start automatically for 60s when NVS is empty
  if (webConfig.startIfNeeded(umConfig)) {
    while (webConfig.isActive()) {
      webConfig.update();
      delay(5);
    }
  }
#endif

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();

  mesh.configureFromConfig(umConfig.data());

  if (!rtcIsConfigured || rtcChannel == 0) {
    mesh.begin(umConfig.data().wifiChannel, MESH_NODE);
    rtcChannel = mesh.findCoordinatorChannel(NODE_NAME);
    if (rtcChannel > 0) {
      mesh.getCoordinatorMac(rtcCoordinatorMac);
      rtcIsConfigured = true;
    } else {
      rtcChannel = umConfig.data().wifiChannel;
    }
  }

  mesh.begin(rtcChannel, MESH_NODE);
  if (rtcIsConfigured) {
    mesh.setCoordinatorMac(rtcCoordinatorMac);
  }

  JsonDocument doc;
  doc["node"] = umConfig.data().nodeName;
  doc["temp"] = temperatureRead();
  doc["uptime_ms"] = millis();

  String jsonOutput;
  serializeJson(doc, jsonOutput);

  bool ok = mesh.sendV2ToCoordinator(
    APP_ID_TELEMETRY,
    reinterpret_cast<const uint8_t*>(jsonOutput.c_str()),
    jsonOutput.length(),
    true,  // WTW routable if local coordinator unreachable
    false  // Not emergency 112
  );
  Serial.printf("[TX] lowsecc v2 telemetry -> %s\n", ok ? "OK" : "FAILED");

  mesh.update();
  delay(30);
  esp_sleep_enable_timer_wakeup(SLEEP_SECONDS * 1000000ULL);
  esp_deep_sleep_start();
}

void loop() {}
