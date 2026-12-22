#ifndef UNIVERSAL_MESH_COORDINATOR_H
#define UNIVERSAL_MESH_COORDINATOR_H

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "UniversalMesh.h"

class UniversalMeshCoordinator {
  public:
    UniversalMeshCoordinator();

    // Standard v1/v2 Coordinator + MQTT bridge startup
    bool begin(uint8_t channel, const char* mqttBroker, uint16_t mqttPort,
               const char* clientId = "MeshBridge",
               const char* mqttUser = "", const char* mqttPass = "");

    // Configure lowsecc v2 channel & Wijk settings
    void configureChannel(const char* channelName, const char* salt,
                          uint8_t maxLoRaHops = UM_DEFAULT_MAX_LORA_HOPS);
    void configureFromConfig(const UMNodeConfig& cfg);

#if defined(ESP32) && defined(UM_PLUGIN_LORA_EX)
    // Start as Wijk-to-Wijk LoRa Gateway (MQTT broker optional: pass nullptr for standalone LoRa<->ESP-NOW bridge)
    bool beginGateway(const UMNodeConfig& cfg,
                      const char* mqttBroker = nullptr, uint16_t mqttPort = 1883,
                      const char* clientId = "UM-WTW-Gateway",
                      const char* mqttUser = "", const char* mqttPass = "");
#endif

    void setNetworkKey(const char* key);
    void update();
    void onV2Message(MeshReceiveV2Callback cb) { _v2Observer = cb; }

    UniversalMesh& mesh() { return _mesh; }
    bool isMqttConnected() { return _mqttEnabled && _mqtt.connected(); }
    bool isMqttEnabled() const { return _mqttEnabled; }
    uint32_t forwardedMqtt() const { return _forwardedMqtt; }
    uint32_t blockedMqtt() const { return _blockedMqtt; }
    const char* lastMqttStatus() const { return _lastMqttStatus; }

  private:
    UniversalMesh _mesh;
    UMNodeConfig  _cfg;
    WiFiClient    _wifiClient;
    PubSubClient  _mqtt;

    uint8_t _publicKey[32];
    uint8_t _meshKey[16];
    bool    _meshKeySet;
    bool    _mqttEnabled;
    uint32_t _forwardedMqtt;
    uint32_t _blockedMqtt;
    char     _lastMqttStatus[32];

    String bytesToHex(const uint8_t* data, uint8_t len);
    bool decryptPayload(MeshPacket* packet, uint8_t* output, uint8_t* outputLen);
    void injectTimestamp(String& payload);
    bool publishToChannelEndpoint(int slot, const char* macStr, uint8_t appId,
                                  const char* fallbackTopic, const char* payload,
                                  String* outPublishedTopic = nullptr);
    void publishHaDiscoveryIfNeeded(const char* macStr, const char* stateTopic, const char* jsonPayload);
    void clearHaDiscoveryCache();

    static const size_t HA_DISC_CACHE_SIZE = 24;
    struct HaDiscEntry {
      char macStr[13];
      uint32_t fieldHash;
      bool valid;
    };
    HaDiscEntry _haDiscCache[HA_DISC_CACHE_SIZE];
    size_t      _haDiscWriteIdx;

    String   _brokerIp;
    uint16_t _brokerPort;
    String   _clientId;
    String   _mqttUser;
    String   _mqttPass;

    unsigned long _lastMqttReconnect;
    unsigned long _mqttBackoffMs;
    bool          _mqttFirstAttemptDone;

    void reconnectMQTT();

    static UniversalMeshCoordinator* _instance;
    MeshReceiveV2Callback _v2Observer;
    static void meshCallbackWrapper(MeshPacket* packet, uint8_t* senderMac);
    static void meshV2CallbackWrapper(const MeshPacketV2* packet, const uint8_t* decryptedPayload,
                                      size_t decryptedLen, bool isEmergency112, const uint8_t* senderMac);
    void handleMeshMessage(MeshPacket* packet, uint8_t* senderMac);
    void handleMeshV2Message(const MeshPacketV2* packet, const uint8_t* decryptedPayload,
                             size_t decryptedLen, bool isEmergency112, const uint8_t* senderMac);
};

#endif
