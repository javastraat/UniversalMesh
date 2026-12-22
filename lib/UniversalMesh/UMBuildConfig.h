#ifndef UM_BUILD_CONFIG_H
#define UM_BUILD_CONFIG_H

// Load user compile-time configuration if present (see include/config.example.h).
// Prefers library-specific "um_config.h" to avoid colliding with downstream projects' "config.h".
// Define UM_NO_USER_CONFIG to disable auto-include entirely, or UM_NO_LEGACY_CONFIG_H to skip "config.h".
#if !defined(UM_NO_USER_CONFIG) && defined(__has_include)
  #if __has_include("um_config.h")
    #include "um_config.h"
  #elif !defined(UM_NO_LEGACY_CONFIG_H) && __has_include("config.h")
    #include "config.h"
  #endif
#endif

// --- VERSION ---
#define UM_VERSION "2.0.0-beta.5"
#define UM_VERSION_MAJOR 2
#define UM_VERSION_MINOR 0
#define UM_VERSION_PATCH 0

// --- DEBUG MACROS ---
#ifndef UM_DEBUG_MODE
  #define UM_DEBUG_MODE 1
#endif

#if UM_DEBUG_MODE && defined(ARDUINO)
  #define UM_DEBUG_PRINT(...)   Serial.print(__VA_ARGS__)
  #define UM_DEBUG_PRINTLN(...) Serial.println(__VA_ARGS__)
  #define UM_DEBUG_PRINTF(...)  Serial.printf(__VA_ARGS__)
#else
  #define UM_DEBUG_PRINT(...)
  #define UM_DEBUG_PRINTLN(...)
  #define UM_DEBUG_PRINTF(...)
#endif

// --- ROLE SELECTION ---
#if defined(UM_ROLE_WTW_GATEWAY)
  #define UM_ACTIVE_ROLE 2
#elif defined(UM_ROLE_COORDINATOR)
  #define UM_ACTIVE_ROLE 1
#else
  #ifndef UM_ROLE_SENSOR
    #define UM_ROLE_SENSOR
  #endif
  #define UM_ACTIVE_ROLE 0
#endif

// --- LORA BAND SELECTION ---
#if defined(UM_LORA_BAND_433)
  #define UM_ACTIVE_LORA_BAND 1
  #define UM_HAM_MODE 1
#elif defined(UM_LORA_BAND_868)
  #define UM_ACTIVE_LORA_BAND 2
  #define UM_HAM_MODE 0
#else
  #define UM_ACTIVE_LORA_BAND 0
  #define UM_HAM_MODE 0
#endif

// Strict Wijk-to-Wijk over LoRa: blocks direct foreign-Wijk ESP-NOW (hopCount==0)
#ifndef UM_STRICT_WTW_LORA
  #if defined(UM_PLUGIN_LORA_EX)
    #define UM_STRICT_WTW_LORA 1
  #else
    #define UM_STRICT_WTW_LORA 0
  #endif
#endif

// --- SYSTEM CHANNELS (5-channel architecture: 1 public + 112 emergency + Slot 2 Wijk/Home + 2 custom) ---
#define UM_MAX_CHANNELS       5
#define UM_WIJK_CHANNEL_SLOT  2
#define UM_CHANNEL_1_NAME     "1"
#define UM_CHANNEL_1_SALT     "UM-PUBLIC-1-V2"
#define UM_CHANNEL_112_NAME   "112"
#define UM_CHANNEL_112_SALT   "UM-EMERGENCY-112-V2"

// --- COMPILE-TIME PROVISIONING DEFAULTS ---
#ifndef UM_DEFAULT_CHANNEL
  #define UM_DEFAULT_CHANNEL UM_CHANNEL_1_NAME
#endif

#ifndef UM_DEFAULT_SALT
  #define UM_DEFAULT_SALT UM_CHANNEL_1_SALT
#endif

#ifndef UM_DEFAULT_NODE_NAME
  #if defined(UM_ROLE_WTW_GATEWAY)
    #define UM_DEFAULT_NODE_NAME "Wijk-GW"
  #elif defined(UM_ROLE_COORDINATOR)
    #define UM_DEFAULT_NODE_NAME "Wijk-Coord"
  #else
    #define UM_DEFAULT_NODE_NAME "UM-Client"
  #endif
#endif

#ifndef UM_DEFAULT_LATITUDE
  #define UM_DEFAULT_LATITUDE 0.0f
#endif

#ifndef UM_DEFAULT_LONGITUDE
  #define UM_DEFAULT_LONGITUDE 0.0f
#endif

#ifndef UM_DEFAULT_CALLSIGN
  #define UM_DEFAULT_CALLSIGN "N0CALL"
#endif

#ifndef UM_DEFAULT_HAM_112_RELAY
  #define UM_DEFAULT_HAM_112_RELAY 0
#endif

#ifndef UM_DEFAULT_CLUSTER_MODE
  #define UM_DEFAULT_CLUSTER_MODE 1
#endif

#ifndef UM_DEFAULT_CLUSTER_NAME
  #define UM_DEFAULT_CLUSTER_NAME "default"
#endif

#ifndef UM_DEFAULT_LORA_WTW_ENABLED
  #define UM_DEFAULT_LORA_WTW_ENABLED 1
#endif

// Opt-in standalone coordinator mode (no MQTT broker needed; skips MQTT and still accepts local clients/chat/hotspots)
#ifndef UM_DEFAULT_STANDALONE_COORD
  #define UM_DEFAULT_STANDALONE_COORD 0
#endif

// MQTT Channel Binding: default 2 = Wijk/Home Channel only (AES-128 + HMAC-SHA256 only); -1 = Legacy unrestricted
#ifndef UM_DEFAULT_MQTT_CHANNEL_SLOT
  #define UM_DEFAULT_MQTT_CHANNEL_SLOT UM_WIJK_CHANNEL_SLOT
#endif

// Roaming passthrough on 868 MHz Coordinators/Gateways (default ON; Wijk owner can disable in /config)
#ifndef UM_DEFAULT_ALLOW_ROAMING
  #define UM_DEFAULT_ALLOW_ROAMING 1
#endif

#ifndef UM_ROAMING_MIN_INTERVAL_MS
  #define UM_ROAMING_MIN_INTERVAL_MS 1000UL
#endif

#ifndef UM_ROAMING_MAX_PER_MIN
  #define UM_ROAMING_MAX_PER_MIN 12
#endif

// Opt-in reporting of non-private Wijk overview metadata to a future central telemetry DB (strictly OFF by default)
#ifndef UM_DEFAULT_COMMUNITY_TELEMETRY
  #define UM_DEFAULT_COMMUNITY_TELEMETRY 0
#endif

#ifndef UM_DEFAULT_MAX_LORA_HOPS
  #define UM_DEFAULT_MAX_LORA_HOPS 3
#endif

#ifndef UM_DEFAULT_WIFI_CHANNEL
  #define UM_DEFAULT_WIFI_CHANNEL 1
#endif

#ifndef UM_DEFAULT_WEB_USER
  #define UM_DEFAULT_WEB_USER "admin"
#endif

#ifndef UM_DEFAULT_WEB_PASS
  #define UM_DEFAULT_WEB_PASS "admin"
#endif

#ifndef UM_LOWSECC_BASE_KEY
  #define UM_LOWSECC_BASE_KEY "UniversalMeshLowSeccV2"
#endif

// --- ROUTING / DISCOVERY / REGISTRATION / SECURITY DEFAULTS ---
#ifndef UM_ESPNOW_MAX_RETRIES
  #define UM_ESPNOW_MAX_RETRIES 3
#endif

#ifndef UM_SEEN_CACHE_SIZE
  #define UM_SEEN_CACHE_SIZE 128
#endif

#ifndef UM_SEEN_CACHE_EXPIRY_MS
  #define UM_SEEN_CACHE_EXPIRY_MS 600000UL  // 10-minute replay window
#endif

#ifndef UM_RELAY_MAX_PER_SEC
  #define UM_RELAY_MAX_PER_SEC 20           // Token-bucket cap on normal ESP-NOW relays
#endif

// --- CHANNEL 112 NO-REPEAT & ANTI-FLOOD DEFAULTS ---
// Leaf devices (LCD displays, sensors, clients) do NOT repeat 112 by default so displays never burst/flood.
#ifndef UM_NODE_RELAY_112
  #define UM_NODE_RELAY_112 0
#endif

#ifndef UM_112_DEDUP_WINDOW_MS
  #define UM_112_DEDUP_WINDOW_MS 60000UL    // Suppress identical 112 content from same sender for 60s
#endif

#ifndef UM_112_SENDER_COOLDOWN_MS
  #define UM_112_SENDER_COOLDOWN_MS 10000UL // Min 10s between distinct 112 messages from the same sender
#endif

#ifndef UM_112_MAX_PER_MIN
  #define UM_112_MAX_PER_MIN 6              // Global cap: max 6 distinct 112 messages/minute per node
#endif

#ifndef UM_ESPNOW_RX_QUEUE_DEPTH
  #define UM_ESPNOW_RX_QUEUE_DEPTH 24       // Thread-safe Wi-Fi RX -> loop() queue depth
#endif

#ifndef UM_MAX_KNOWN_WIJKS
  #define UM_MAX_KNOWN_WIJKS 32
#endif

#ifndef UM_MAX_LOCAL_WIJKS
  #define UM_MAX_LOCAL_WIJKS 8
#endif

#ifndef UM_MAX_ROUTE_HOPS
  #define UM_MAX_ROUTE_HOPS 3
#endif

#ifndef UM_MAX_ACTIVE_CLIENTS
  #define UM_MAX_ACTIVE_CLIENTS 25
#endif

#ifndef UM_MAX_CLUSTER_PEERS
  #define UM_MAX_CLUSTER_PEERS 8
#endif

#ifndef UM_CLUSTER_BEACON_INTERVAL_MS
  #define UM_CLUSTER_BEACON_INTERVAL_MS 30000UL   // 30 seconds
#endif

#ifndef UM_CLUSTER_PEER_STALE_MS
  #define UM_CLUSTER_PEER_STALE_MS 180000UL       // 3 minutes
#endif

#ifndef UM_WIJK_DISCOVERY_INTERVAL_MS
  #define UM_WIJK_DISCOVERY_INTERVAL_MS 300000UL  // 5 minutes
#endif

#ifndef UM_CLIENT_REG_INTERVAL_MS
  #define UM_CLIENT_REG_INTERVAL_MS 60000UL       // 60 seconds
#endif

#ifndef UM_LORA_DUTY_CYCLE_PERCENT
  #if defined(UM_LORA_BAND_868)
    #define UM_LORA_DUTY_CYCLE_PERCENT 10.0f // EU 869.4-869.65 MHz h1.6 sub-band (10%, 500 mW ERP)
  #else
    #define UM_LORA_DUTY_CYCLE_PERCENT 1.0f
  #endif
#endif

#ifndef UM_WEBCONFIG_BTN_PIN
  #define UM_WEBCONFIG_BTN_PIN 0
#endif

#ifndef UM_WEBCONFIG_HOLD_MS
  #define UM_WEBCONFIG_HOLD_MS 3000
#endif

#ifndef UM_WEBCONFIG_AUTO_TIMEOUT_MS
  #define UM_WEBCONFIG_AUTO_TIMEOUT_MS 60000
#endif

#endif // UM_BUILD_CONFIG_H
