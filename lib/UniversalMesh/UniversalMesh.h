#ifndef UNIVERSAL_MESH_H
#define UNIVERSAL_MESH_H

#if defined(ARDUINO)

#include <Arduino.h>
#include "UMBuildConfig.h"
#include "UMPacket.h"
#include "ITransport.h"
#include "EspNowTransport.h"
#include "SeenMessageCache.h"
#include "EmergencyGuard.h"
#include "UMCrypto.h"
#include "UMAdmin.h"
#include "UMOta.h"
#include "PriorityPacketQueue.h"
#include "UMConfig.h"
#include "WijkDirectory.h"
#include "ClientDirectory.h"
#include "ClusterDirectory.h"

#if defined(ESP32)
  #include <freertos/FreeRTOS.h>
  #include <freertos/queue.h>
#endif

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
  #include "LoRaTransport.h"
  #include "WTWRouter.h"
  #include "LoRaTask.h"
#endif

// Live telemetry/forwarding counters for status displays, Web-UI & diagnostics
struct UMMeshStats {
  uint32_t rxPackets;
  uint32_t txPackets;
  uint32_t forwardedMesh;
  uint32_t emergency112;
  uint32_t loraTxPackets;
  uint32_t loraRxPackets;
  uint32_t clusterBridged;
  uint32_t roamingForwarded;
  int16_t  lastLoRaRssi;
  char     lastLoRaCallsign[16];
  char     lastEvent[32];
  char     lastPublicMsg[128];
  char     lastPublicFrom[28];
};

// Callback signatures
typedef void (*MeshReceiveCallback)(MeshPacket* packet, uint8_t* senderMac);
typedef void (*MeshReceiveV2Callback)(const MeshPacketV2* packet, const uint8_t* decryptedPayload, size_t decryptedLen, bool isEmergency112, const uint8_t* senderMac);
typedef void (*MeshOtaRequestCallback)(const UMOtaCmdPayload* cmd, const uint8_t originWijkMac[6]);
typedef void (*MeshOtaStatusCallback)(const uint8_t sensorMac[6], const UMOtaStatusPayload* status, const uint8_t originWijkMac[6]);

class UniversalMesh {
  public:
    UniversalMesh();

    // Initialize ESP-NOW mesh on a specific Wi-Fi channel with a role
    bool begin(uint8_t channel, MeshRole role = MESH_NODE);

    // --- V1 Legacy Security & Send API (kept for backward compatibility) ---
    void setNetworkKey(const char* key);
    bool send(uint8_t destMac[6], uint8_t type, uint8_t appId, const uint8_t* payload, uint8_t len, uint8_t ttl = 4, bool encrypt = false);
    bool send(uint8_t destMac[6], uint8_t type, uint8_t appId, String payload, uint8_t ttl = 4, bool encrypt = false);
    bool sendToCoordinator(uint8_t appId, uint8_t* payload, uint8_t len);
    bool sendToCoordinator(uint8_t appId, String payload);
    bool sendSecureToCoordinator(uint8_t appId, String payload);

    // --- V2 5-Channel lowsecc, Public Channel 1, Emergency 112 & Telephone Prefix API ---
    void configureChannel(const char* channelName, const char* salt,
                          uint8_t maxLoRaHops = UM_DEFAULT_MAX_LORA_HOPS);
    void configureFromConfig(const UMNodeConfig& cfg);
    void setLocation(float latitude, float longitude);
    void setNodeName(const char* name);

    /**
     * @brief Telephone-style send API:
     *        - targetWijkMac == nullptr or 00:00:00:00:00:00 (or == homeWijkMac):
     *          LOCAL Wijk call (ESP-NOW only, does NOT cross LoRa).
     *        - targetWijkMac == <Remote Coordinator MAC>:
     *          Prefix-dialed Wijk-to-Wijk call (routed over LoRa to that Wijk).
     *        - targetWijkMac == FF:FF:FF:FF:FF:FF (or channelId == "112"):
     *          All-Wijk broadcast (112 is ALWAYS priority emergency to all Wijks).
     *        - targetClientMac == nullptr / 00..00 / FF..FF:
     *          Addressed to Coordinator / all clients in target Wijk.
     *        - targetClientMac == <Client MAC>:
     *          Addressed to a specific sensor/client inside target Wijk.
     */
    bool sendV2Dial(const char* channelId,
                    const uint8_t targetWijkMac[6],
                    const uint8_t targetClientMac[6],
                    uint8_t payloadType, uint8_t appId,
                    const uint8_t* payload, size_t len,
                    bool unencryptedHam = false, uint8_t ttl = 4);

    /**
     * @brief Send encrypted+authenticated data on the dedicated Wijk / Home Channel (Slot 2)
     *        directly home to ownerWijkMac (locally when at home, or automatically via 868 MHz
     *        roaming passthrough when dropped in a foreign Wijk!).
     */
    bool sendHome(uint8_t payloadType, uint8_t appId, const uint8_t* payload, size_t len, uint8_t ttl = 4);
    bool sendHome(uint8_t payloadType, uint8_t appId, const String& payload, uint8_t ttl = 4);

    /**
     * @brief Coordinator/Gateway phone-call helper: address a specific sensor by MAC.
     *        Automatically resolves the sensor's current serving Wijk when it is roaming!
     */
    bool sendToSensor(const uint8_t sensorMac[6], uint8_t payloadType, uint8_t appId,
                      const uint8_t* payload, size_t len, const char* channelId = nullptr, uint8_t ttl = 4);

    void setOwnerWijkMac(const uint8_t wijkMac[6]);
    const uint8_t* ownerWijkMac() const { return _ownerWijkMac; }
    bool allowRoaming() const { return _allowRoaming; }

    // --- OTA Protocol Stack (authenticated Wijk / Home Channel Slot 2 only) ---
    void setHardwareTarget(const char* hwTarget, const char* fwVersion = UM_VERSION);
    void onOtaRequest(MeshOtaRequestCallback cb) { _otaRequestCallback = cb; }
    void onOtaStatus(MeshOtaStatusCallback cb) { _otaStatusCallback = cb; }

    /**
     * @brief Coordinator/Gateway: send a signed OTA command over the Wijk/Home Channel (Slot 2)
     *        to a specific sensor (including roaming sensors via their last-seen Wijk!) or broadcast.
     */
    bool sendOtaCommand(const uint8_t targetSensorMac[6], uint8_t op,
                        const char* hwTarget, const char* url,
                        const char* fwSha256Hex = nullptr,
                        const uint8_t targetWijkMacOverride[6] = nullptr);

    /**
     * @brief Sensor/Client: report firmware version or OTA state back home over the Wijk Channel.
     */
    bool sendOtaStatus(uint8_t state, uint32_t counter = 0, const char* detail = nullptr);

    bool sendV2OnChannel(const char* channelId, const uint8_t destMac[6],
                         uint8_t payloadType, uint8_t appId,
                         const uint8_t* payload, size_t len,
                         bool wtwRoutable = false, bool unencryptedHam = false, uint8_t ttl = 4);

    bool sendV2(const uint8_t destMac[6], uint8_t payloadType, uint8_t appId,
                const uint8_t* payload, size_t len,
                bool emergency112 = false, bool wtwRoutable = false,
                bool unencryptedHam = false, uint8_t ttl = 4);

    bool sendEmergency112(uint8_t payloadType, const uint8_t* payload, size_t len, uint8_t appId = 0x10);
    bool sendEmergency112(const char* text, uint8_t payloadType = UM_PAYLOAD_EMERGENCY_TEXT);

    /**
     * @brief Send v2 packet to local Coordinator using 3x ESP-NOW MAC-ACK retry.
     *        If all 3 attempts fail (UNREACHABLE_LOCAL) and LoRaEx is active,
     *        escalates the packet to the WTW LoRa gateway queue.
     */
    bool sendV2ToCoordinator(uint8_t appId, const uint8_t* payload, size_t len,
                             bool wtwRoutable = false, bool emergency112 = false,
                             uint8_t payloadType = UM_PAYLOAD_SENSOR_JSON);

    bool decryptV2(const MeshPacketV2* pkt, uint8_t* outPlaintext, size_t* outLen,
                   bool* outIs112 = nullptr, int* outChannelSlot = nullptr) const;

    int findChannelSlotByHash(uint16_t channelHash) const;
    int findChannelSlotByName(const char* channelId) const;
    const UMCryptoChannel& channelAt(int slot) const;

    const UMCryptoChannel& public1Channel() const { return _channels[0]; }
    const UMCryptoChannel& emergency112Channel() const { return _channels[1]; }
    const UMCryptoChannel& activeChannel() const { return _activeChannel; }

    // --- Client Registration, Local Wijk Scan & Periodic Wijk Discovery (with 2-hop routes) ---
    bool scanLocalWijks();
    bool registerWithLocalWijk();
    bool registerWithWijk(const uint8_t wijkMac[6]);
    void setPreferredWijkMac(const uint8_t wijkMac[6]);
    const uint8_t* preferredWijkMac() const { return _preferredWijkMac; }
    bool triggerWijkDiscovery();
    const WijkDirectory& wijkDirectory() const { return _wijkDir; }
    const WijkDirectory& localWijkDirectory() const { return _localWijkDir; }
    const ClientDirectory& clientDirectory() const { return _clientDir; }
    const ClusterDirectory& clusterDirectory() const { return _clusterDir; }
    bool triggerClusterSync();
    bool isClusterModeEnabled() const { return _clusterMode; }
    const char* clusterName() const { return _clusterName; }
    bool isLoRaWtwEnabled() const { return _loraWtwEnabled; }
    void setMqttOnline(bool online) { _mqttOnline = online; }
    void setEmergencyRelayEnabled(bool enabled) { _relayEmergency112 = enabled; }
    bool isEmergencyRelayEnabled() const { return _relayEmergency112; }
    float latitude() const { return _latitude; }
    float longitude() const { return _longitude; }

    // --- Wijk status page: a short text page (name, uptime, counters, ...) a Coordinator / WTW Gateway / relay sends
    //     on request. requestWijkPage() asks a remote Wijk; the answer arrives later over LoRa (wijkPage()). ---
    bool requestWijkPage(const uint8_t wijkMac[6]);
    // The last page received from this Wijk, or nullptr; *ageMs = how long ago it arrived
    const char* wijkPage(const uint8_t wijkMac[6], uint32_t* ageMs = nullptr) const;
    uint32_t pageVersion() const { return _pageVersion; }   // grows with every page received

    // --- Admin commands to a Wijk (today: reboot / Bluetooth update mode on a WTW repeater), signed with the admin
    //     key from the config. The target confirms with a status page (wijkPage()). ---
    enum AdminSendResult { ADMIN_SENT = 0, ADMIN_NO_KEY, ADMIN_NO_TIME, ADMIN_BAD_TARGET, ADMIN_SEND_FAILED };
    AdminSendResult sendWijkAdmin(const uint8_t wijkMac[6], uint8_t op);
    bool hasAdminKey() const { return _hasAdminKey; }

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
    bool enableLoRaEx(const UMNodeConfig& cfg);
    WTWRouter& wtwRouter() { return _wtwRouter; }
    bool isLoRaExActive() const { return _loraActive; }
#endif

    // Channel Sweeper: Hunts for the Coordinator across Wi-Fi channels 1..13
    uint8_t findCoordinatorChannel(const char* nodeName = nullptr);

#if defined(ESP32)
    /**
     * @brief Connect Wi-Fi STA preferring an AP matching preferredChannel (1..13)
     *        so all ESP-NOW nodes/coordinators on a multi-AP SSID share the same RF channel.
     */
    static bool connectWiFiOnChannel(const char* ssid, const char* pass,
                                     uint8_t preferredChannel, uint32_t timeoutMs = 15000);
#endif

    // RTC Memory Helpers
    void setCoordinatorMac(uint8_t* mac);
    void getCoordinatorMac(uint8_t* mac);
    bool isCoordinatorFound();

    // Register callbacks
    void onReceive(MeshReceiveCallback callback);
    void onReceiveV2(MeshReceiveV2Callback callback);

    // Process TX priority queue, LoRaEx injections, client registration & Wijk discovery
    void update();

    EspNowTransport& transport() { return _espNow; }
    const UMMeshStats& stats() const { return _stats; }
    const uint8_t* localMac() const { return _myMac; }
    const uint8_t* homeWijkMac() const { return _homeWijkMac; }
    const char* nodeName() const { return _nodeName; }
    const char* homeWijkName() const { return _homeWijkName; }
    bool isRegisteredWithWijk() const { return _registeredWithWijk; }
    MeshRole role() const { return _role; }
    uint8_t wifiChannel() const { return _espNow.getChannel(); }

  private:
    EspNowTransport       _espNow;
    SeenMessageCache      _seenCache;
    EmergencyGuard        _emergGuard;
    PriorityPacketQueue   _txQueue;
    UMCryptoChannel       _channels[UM_MAX_CHANNELS]; // 0="1", 1="112", 2..4=custom
    UMCryptoChannel       _activeChannel;
    WijkDirectory         _wijkDir;
    WijkDirectory         _localWijkDir;
    ClientDirectory       _clientDir;
    ClusterDirectory      _clusterDir;
    bool                  _clusterMode;
    char                  _clusterName[16];
    bool                  _loraWtwEnabled;
    bool                  _allowRoaming;
    bool                  _ham112Relay;
    bool                  _relayEmergency112;
    bool                  _mqttOnline;
    uint8_t               _homeWijkMac[6];
    uint8_t               _preferredWijkMac[6];
    uint8_t               _ownerWijkMac[6];
    char                  _nodeName[24];
    char                  _homeWijkName[20];
    bool                  _registeredWithWijk;
    bool                  _initialLocalScanDone;
    uint8_t               _maxLoRaHops;
    uint8_t               _loraBand;
    float                 _latitude;
    float                 _longitude;
    UMMeshStats           _stats;

    uint8_t               _myMac[6];
    uint8_t               _broadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    MeshReceiveCallback    _userCallback;
    MeshReceiveV2Callback  _userV2Callback;
    MeshOtaRequestCallback _otaRequestCallback;
    MeshOtaStatusCallback  _otaStatusCallback;
    char                   _hwTarget[UM_OTA_TARGET_MAX];
    char                   _fwVersion[UM_OTA_FWVER_MAX];
    uint32_t               _lastOtaCounter;
    uint32_t               _otaTxCounter;

    MeshRole              _role;
    static uint8_t        _coordinatorMac[6];
    volatile bool         _pongReceived;
    bool                  _coordinatorFound;
    unsigned long         _lastDiscoveryPing;
    unsigned long         _beginMs;
    unsigned long         _lastWijkDiscoveryMs;
    unsigned long         _lastClusterSyncMs;
    unsigned long         _lastClientRegMs;
    unsigned long         _lastTxDrainMs;
    bool                  _initialWijkDiscoveryDone;
    bool                  _initialClusterSyncDone;
    uint8_t               _meshKey[16];
    bool                  _meshKeySet;
    uint16_t              _bootCount;
    uint32_t              _msgSeq;
    uint32_t              _relayWindowStartMs;
    uint16_t              _relayCountInWindow;

#if defined(ESP32)
    struct UMEspNowRxFrame {
      uint8_t  senderMac[6];
      int16_t  rssi;
      uint16_t len;
      uint8_t  data[256];
    };
    QueueHandle_t         _rxQueue;
#endif

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
    LoRaTransport         _loraTransport;
    WTWRouter             _wtwRouter;
    LoRaTaskRunner        _loraTask;
    bool                  _loraActive;
#endif

    static void transportRecvWrapper(const uint8_t* data, size_t len, const uint8_t* senderMac, int16_t rssi, void* ctx);
#if defined(ESP32)
    void drainRxQueue();
#endif
    void handleTransportReceive(const uint8_t* mac, const uint8_t* data, size_t len, int16_t rssi);
    void handleLegacyV1Receive(const uint8_t* mac, const uint8_t* data, size_t len);
    void handleV2Receive(const uint8_t* mac, const uint8_t* data, size_t len, int16_t rssi);
    void handleWijkDiscoveryPacket(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, int16_t rssi);
    void handleWijkPagePacket(const MeshPacketV2* pkt, const uint8_t* payload, size_t len);
    size_t buildOwnPage(char* out, size_t max) const;

    // Wijk status pages received (the last few Wijks asked)
    struct UMPageEntry {
      uint8_t  wijkMac[6];
      uint32_t receivedMs;
      bool     valid;
      char     text[UM_MAX_PAYLOAD_SIZE + 1];
    };
    static const int UM_PAGE_CACHE = 4;
    UMPageEntry _pages[UM_PAGE_CACHE];
    uint32_t    _pageVersion;
    uint32_t    _lastPageAnswerMs;
    // Our page answer waits 300..700 ms: Wijks that heard the request relay it right away, and an answer sent at
    // the same moment collides with that relay at the asker
    uint8_t     _pendingPageTo[6];
    uint32_t    _pendingPageDueMs;
    bool        _pendingPage;
    uint8_t     _adminKey[UM_ADMIN_KEY_SIZE];
    bool        _hasAdminKey;
    uint32_t    _lastAdminCounter;
    void handleClientRegReq(const MeshPacketV2* pkt, const uint8_t* payload, size_t len);
    void handleClientRegAck(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, int16_t rssi);
    void handleLocalWijkScan(const MeshPacketV2* pkt);
    void handleLocalWijkAnnounce(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, int16_t rssi);
    void handleClusterSync(const MeshPacketV2* pkt, const uint8_t* payload, size_t len, int16_t rssi);
    void handleOtaCommandPacket(const MeshPacketV2* pkt, int chSlot, const uint8_t* payload, size_t len);
    void handleOtaStatusPacket(const MeshPacketV2* pkt, int chSlot, const uint8_t* payload, size_t len);
    bool sendClusterBeacon();
    void shareKnownWijksWithLocalClient(const uint8_t clientMac[6]);
    void recordPublicChannelMessage(const char* fromLabel, const uint8_t* payload, size_t len);
    bool sendWijkBeacon(uint8_t payloadType);
    uint32_t nextMessageId();
};

#endif // ARDUINO
#endif
