#ifndef UM_USER_CONFIG_H
#define UM_USER_CONFIG_H

// ============================================================================
// UniversalMesh v2.0.0 — Compile-Time Node & Gateway Configuration
// Copy this file to `include/um_config.h` (recommended) or `include/config.h`
// and adjust values before flashing.
// Downstream firmware projects with their own `config.h` can define
// `-D UM_NO_USER_CONFIG` (skip all auto-include) or `-D UM_NO_LEGACY_CONFIG_H`.
// Values saved in NVS via the Config Tab take precedence until "Reset Defaults".
// Note: Wijk ID = Coordinator hardware MAC; Client ID = Sensor/Client hardware MAC.
// ============================================================================

// --- Default Primary Channel ("1" = Public Default, "112" = Emergency Broadcast) ---
#ifndef UM_DEFAULT_CHANNEL
  #define UM_DEFAULT_CHANNEL "1"
#endif

#ifndef UM_DEFAULT_SALT
  #define UM_DEFAULT_SALT "UM-PUBLIC-1-V2"
#endif

// --- Friendly Node / Wijk Label (MAC address is always the canonical ID) ---
#ifndef UM_DEFAULT_NODE_NAME
  #define UM_DEFAULT_NODE_NAME "UniversalMesh"
#endif

// --- Geographic Location (included in Wijk Discovery beacons & Config Tab) ---
#ifndef UM_DEFAULT_LATITUDE
  #define UM_DEFAULT_LATITUDE 52.3676f
#endif

#ifndef UM_DEFAULT_LONGITUDE
  #define UM_DEFAULT_LONGITUDE 4.9041f
#endif

// --- Web-UI Config Tab HTTP Basic Authentication ---
#ifndef UM_DEFAULT_WEB_USER
  #define UM_DEFAULT_WEB_USER "admin"
#endif

#ifndef UM_DEFAULT_WEB_PASS
  #define UM_DEFAULT_WEB_PASS "admin"
#endif

// --- Local Wi-Fi / ESP-NOW Fallback Channel (1..13) ---
#ifndef UM_DEFAULT_WIFI_CHANNEL
  #define UM_DEFAULT_WIFI_CHANNEL 1
#endif

// --- Wijk Discovery Interval (default: 5 minutes = 300000 ms) ---
#ifndef UM_WIJK_DISCOVERY_INTERVAL_MS
  #define UM_WIJK_DISCOVERY_INTERVAL_MS 300000UL
#endif

// --- LoRaEx / Wijk-to-Wijk Gateway Defaults ---
#ifndef UM_DEFAULT_MAX_LORA_HOPS
  #define UM_DEFAULT_MAX_LORA_HOPS 3
#endif

// Amateur radio callsign (required for 433 MHz HAM_MODE)
#ifndef UM_DEFAULT_CALLSIGN
  #define UM_DEFAULT_CALLSIGN "N0CALL"
#endif

// Allow plaintext 112 emergency relay on 433 MHz HAM_MODE (0 = disabled, 1 = enabled)
#ifndef UM_DEFAULT_HAM_112_RELAY
  #define UM_DEFAULT_HAM_112_RELAY 0
#endif

#endif // UM_USER_CONFIG_H
