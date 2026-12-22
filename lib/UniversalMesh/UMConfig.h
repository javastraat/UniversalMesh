#ifndef UM_CONFIG_H
#define UM_CONFIG_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"

/**
 * @brief Single channel configuration slot.
 *        Slot 0 = Public Channel "1" (always enabled)
 *        Slot 1 = Emergency Channel "112" (always enabled, broadcast to all Wijks)
 *        Slot 2 = Dedicated Wijk / Home Channel (owner's default sensor & MQTT channel: name + salt + key)
 *        Slots 3..4 = Additional user-configurable / shared lowsecc channels.
 */
struct UMChannelSlot {
  bool enabled;
  char channelId[24];
  char salt[32];
  char key[33];          // Per-channel private key (Slots 2..4; empty falls back to networkKey / default)
  char mqttEndpoint[64]; // Optional topic prefix (e.g. "mesh/home") or "host:port/topic"
};

/**
 * @brief Persistent node & gateway configuration stored in ESP32 NVS.
 *        Canonical Wijk ID is the Coordinator's 6-byte hardware MAC address;
 *        Canonical Client ID is the Node's 6-byte hardware MAC address.
 */
struct UMNodeConfig {
  char          channel[32];          // Active primary channel (default "1")
  char          salt[32];             // Active primary channel salt
  char          nodeName[24];         // Friendly human-readable label for this Wijk or Client
  char          preferredWijkMac[18]; // Client only: optional pinned local serving Wijk MAC ("AA:BB:CC:DD:EE:FF" or "")
  char          ownerWijkMac[18];     // Client only: Home Wijk MAC where Wijk-Channel data routes even while roaming
  float         latitude;             // WGS84 latitude (-90..90)
  float         longitude;            // WGS84 longitude (-180..180)
  char          callsign[16];         // Amateur radio callsign (433 MHz HAM_MODE)
  uint8_t       role;                 // 0=Client/Sensor, 1=Coordinator, 2=WTW Gateway
  uint8_t       loraBand;             // 0=None, 1=433 MHz (HAM), 2=868 MHz (ISM)
  uint8_t       maxLoRaHops;          // Max LoRa hops (default 3)
  uint8_t       wifiChannel;          // Preferred ESP-NOW / Wi-Fi channel (1..13)
  bool          hamEmergency112Relay; // Allow decrypted 112 relay on 433 MHz HAM band
  bool          clusterMode;          // Enable ESP-NOW Cluster Mode (433 <-> 868 <-> MQTT bridging)
  char          clusterName[16];      // Cluster group name (default "default"); peers must match
  bool          loraWtwEnabled;       // Enable LoRa WTW radio; false = fall back to local ESP-NOW/MQTT coordinator
  bool          standaloneCoordinator;// Skip MQTT setup and still run as full Coordinator/Gateway (chat/hotspots without MQTT)
  bool          allowRoaming;         // Allow opaque 868 MHz roaming passthrough for visiting sensors (default true)
  bool          communityTelemetryOptIn; // Opt-in reporting of non-private Wijk overview metadata (default false)
  char          communityTelemetryUrl[96]; // Optional central telemetry collector URL (blank = disabled)
  char          webUser[24];          // HTTP Basic Auth username (default "admin")
  char          webPass[24];          // HTTP Basic Auth password (default "admin")
  char          networkKey[33];       // Per-network secret for Custom Channels 2..4 (NVS)
  char          adminKey[33];         // Passphrase for signed admin commands to WTW repeaters (NVS, empty = off)
  bool          lockStatusPage;       // Require Basic Auth on /, /status, /chat, /discover
  char          wifiSsid[33];         // Optional NVS Wi-Fi SSID (overrides secrets.h; enables Web-Flasher setup)
  char          wifiPass[65];         // Optional NVS Wi-Fi password
  char          mqttBroker[64];       // Optional NVS MQTT broker host/IP
  uint16_t      mqttPort;             // Optional NVS MQTT broker port (default 1883)
  char          mqttUser[65];         // Optional NVS MQTT username (up to 64 chars)
  char          mqttPass[65];         // Optional NVS MQTT password (up to 64 chars)
  int8_t        mqttChannelSlot;      // -1 = All channels (legacy), 2..4 = Bind MQTT strictly to Custom Slot 3..5 (encrypted + auth only)
  UMChannelSlot channels[UM_MAX_CHANNELS];
  bool          configured;           // True when explicitly persisted in NVS
};

class UMConfig {
  public:
    UMConfig();

    static void loadDefaults(UMNodeConfig& cfg);
    static void sanitize(UMNodeConfig& cfg);

    /**
     * @brief Resolve effective base key for channel slot (Slot 2..4):
     *        per-slot key -> cfg.networkKey -> UM_LOWSECC_BASE_KEY.
     */
    static const char* effectiveChannelKey(const UMNodeConfig& cfg, int slot);

    /**
     * @brief Check whether a decrypted+MIC-verified v2 packet is allowed to be published to MQTT.
     *        Defaults to Slot 2 (Wijk/Home Channel only): ONLY encrypted + HMAC-authenticated packets
     *        on the bound enabled slot (with a non-empty key, salt, or networkKey) are allowed;
     *        Public Ch 1, Emergency 112, unencrypted HAM, and other channels are blocked from MQTT.
     */
    static bool isMqttV2PublishAllowed(const UMNodeConfig& cfg, int slot, uint8_t pktFlags, bool isEmergency112);

    /**
     * @brief Check whether legacy v1 packets may be published to MQTT (blocked whenever bound to a v2 channel).
     */
    static bool isMqttV1PublishAllowed(const UMNodeConfig& cfg);

    bool load();
    bool save();
    bool save(const UMNodeConfig& cfg);
    bool reset();
    bool hasStoredConfig() const;

    /**
     * @brief Atomically increment and persist a 16-bit boot counter in NVS
     *        for AES-128-CTR nonce uniqueness across reboots.
     */
    static uint16_t incrementBootCount();

    UMNodeConfig& data() { return _cfg; }
    const UMNodeConfig& data() const { return _cfg; }

#if !defined(ESP32)
    static void clearMockStorage();
#endif

  private:
    UMNodeConfig _cfg;
    bool         _storedInNvs;
};

#endif // UM_CONFIG_H
