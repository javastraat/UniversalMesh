#include "UMConfig.h"
#include "UMPacket.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#if defined(ESP32)
  #include <Preferences.h>
#endif

namespace {
#if !defined(ESP32)
  bool gMockHasData = false;
  UMNodeConfig gMockCfg;
  uint16_t gMockBootCount = 0;
#endif

  void safeCopyStr(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) {
      dst[0] = '\0';
      return;
    }
    strncpy(dst, src, cap - 1);
    dst[cap - 1] = '\0';
  }
}

UMConfig::UMConfig() : _storedInNvs(false) {
  loadDefaults(_cfg);
}

void UMConfig::loadDefaults(UMNodeConfig& cfg) {
  memset(&cfg, 0, sizeof(cfg));
  safeCopyStr(cfg.channel, sizeof(cfg.channel), UM_DEFAULT_CHANNEL);
  safeCopyStr(cfg.salt, sizeof(cfg.salt), UM_DEFAULT_SALT);
  safeCopyStr(cfg.nodeName, sizeof(cfg.nodeName), UM_DEFAULT_NODE_NAME);
  cfg.latitude = (float)UM_DEFAULT_LATITUDE;
  cfg.longitude = (float)UM_DEFAULT_LONGITUDE;
  safeCopyStr(cfg.callsign, sizeof(cfg.callsign), UM_DEFAULT_CALLSIGN);
  cfg.role = (uint8_t)UM_ACTIVE_ROLE;
  cfg.loraBand = (uint8_t)UM_ACTIVE_LORA_BAND;
  cfg.maxLoRaHops = (uint8_t)UM_DEFAULT_MAX_LORA_HOPS;
  cfg.wifiChannel = (uint8_t)UM_DEFAULT_WIFI_CHANNEL;
  cfg.hamEmergency112Relay = (UM_DEFAULT_HAM_112_RELAY != 0);
  cfg.clusterMode = (UM_DEFAULT_CLUSTER_MODE != 0);
  safeCopyStr(cfg.clusterName, sizeof(cfg.clusterName), UM_DEFAULT_CLUSTER_NAME);
  cfg.loraWtwEnabled = (UM_DEFAULT_LORA_WTW_ENABLED != 0);
  cfg.standaloneCoordinator = (UM_DEFAULT_STANDALONE_COORD != 0);
  cfg.allowRoaming = (UM_DEFAULT_ALLOW_ROAMING != 0);
  cfg.communityTelemetryOptIn = (UM_DEFAULT_COMMUNITY_TELEMETRY != 0);
  cfg.communityTelemetryUrl[0] = '\0';
  safeCopyStr(cfg.webUser, sizeof(cfg.webUser), UM_DEFAULT_WEB_USER);
  safeCopyStr(cfg.webPass, sizeof(cfg.webPass), UM_DEFAULT_WEB_PASS);
  cfg.networkKey[0] = '\0';
  cfg.adminKey[0] = '\0';
  cfg.lockStatusPage = false;
  cfg.wifiSsid[0]   = '\0';
  cfg.wifiPass[0]   = '\0';
  cfg.mqttBroker[0]   = '\0';
  cfg.mqttPort        = 1883;
  cfg.mqttUser[0]     = '\0';
  cfg.mqttPass[0]     = '\0';
  cfg.mqttChannelSlot = (int8_t)UM_DEFAULT_MQTT_CHANNEL_SLOT;

  // Slot 0: Default Public Channel "1"
  cfg.channels[0].enabled = true;
  safeCopyStr(cfg.channels[0].channelId, sizeof(cfg.channels[0].channelId), UM_CHANNEL_1_NAME);
  safeCopyStr(cfg.channels[0].salt, sizeof(cfg.channels[0].salt), UM_CHANNEL_1_SALT);
  safeCopyStr(cfg.channels[0].mqttEndpoint, sizeof(cfg.channels[0].mqttEndpoint), "mesh/public/1");

  // Slot 1: System Emergency Channel "112"
  cfg.channels[1].enabled = true;
  safeCopyStr(cfg.channels[1].channelId, sizeof(cfg.channels[1].channelId), UM_CHANNEL_112_NAME);
  safeCopyStr(cfg.channels[1].salt, sizeof(cfg.channels[1].salt), UM_CHANNEL_112_SALT);
  safeCopyStr(cfg.channels[1].mqttEndpoint, sizeof(cfg.channels[1].mqttEndpoint), "mesh/emergency/112");

  // Slot 2: Dedicated Wijk / Home Channel; Slots 3..4: Additional user-configurable channels
  for (int i = 2; i < UM_MAX_CHANNELS; i++) {
    cfg.channels[i].enabled = false;
    cfg.channels[i].channelId[0] = '\0';
    cfg.channels[i].salt[0] = '\0';
    cfg.channels[i].key[0] = '\0';
    cfg.channels[i].mqttEndpoint[0] = '\0';
  }

  if (strcmp(cfg.channel, UM_CHANNEL_1_NAME) != 0 && strcmp(cfg.channel, UM_CHANNEL_112_NAME) != 0) {
    cfg.channels[2].enabled = true;
    safeCopyStr(cfg.channels[2].channelId, sizeof(cfg.channels[2].channelId), cfg.channel);
    safeCopyStr(cfg.channels[2].salt, sizeof(cfg.channels[2].salt), cfg.salt);
    snprintf(cfg.channels[2].mqttEndpoint, sizeof(cfg.channels[2].mqttEndpoint), "mesh/v2/%s", cfg.channel);
  }

  cfg.configured = false;
  sanitize(cfg);
}

void UMConfig::sanitize(UMNodeConfig& cfg) {
  cfg.channel[sizeof(cfg.channel) - 1] = '\0';
  cfg.salt[sizeof(cfg.salt) - 1] = '\0';
  cfg.nodeName[sizeof(cfg.nodeName) - 1] = '\0';
  cfg.preferredWijkMac[sizeof(cfg.preferredWijkMac) - 1] = '\0';
  cfg.ownerWijkMac[sizeof(cfg.ownerWijkMac) - 1] = '\0';
  cfg.callsign[sizeof(cfg.callsign) - 1] = '\0';
  cfg.communityTelemetryUrl[sizeof(cfg.communityTelemetryUrl) - 1] = '\0';
  cfg.clusterName[sizeof(cfg.clusterName) - 1] = '\0';
  if (cfg.clusterName[0] == '\0') {
    safeCopyStr(cfg.clusterName, sizeof(cfg.clusterName), UM_DEFAULT_CLUSTER_NAME);
  }
  cfg.webUser[sizeof(cfg.webUser) - 1] = '\0';
  cfg.webPass[sizeof(cfg.webPass) - 1] = '\0';
  cfg.networkKey[sizeof(cfg.networkKey) - 1] = '\0';
  cfg.adminKey[sizeof(cfg.adminKey) - 1] = '\0';
  cfg.wifiSsid[sizeof(cfg.wifiSsid) - 1] = '\0';
  cfg.wifiPass[sizeof(cfg.wifiPass) - 1] = '\0';
  cfg.mqttBroker[sizeof(cfg.mqttBroker) - 1] = '\0';
  cfg.mqttUser[sizeof(cfg.mqttUser) - 1] = '\0';
  cfg.mqttPass[sizeof(cfg.mqttPass) - 1] = '\0';
  if (cfg.mqttPort == 0) {
    cfg.mqttPort = 1883;
  }
  // Only Slot 2 (Wijk/Home Channel, default), Slots 3..4 (custom), or -1 (legacy unrestricted) are valid.
  // Never allow binding to open Public Ch 1 (slot 0) or open Emergency 112 (slot 1).
  if (cfg.mqttChannelSlot != -1 && (cfg.mqttChannelSlot < UM_WIJK_CHANNEL_SLOT || cfg.mqttChannelSlot >= UM_MAX_CHANNELS)) {
    cfg.mqttChannelSlot = (int8_t)UM_DEFAULT_MQTT_CHANNEL_SLOT;
  }

  if (cfg.channel[0] == '\0') {
    safeCopyStr(cfg.channel, sizeof(cfg.channel), UM_CHANNEL_1_NAME);
    safeCopyStr(cfg.salt, sizeof(cfg.salt), UM_CHANNEL_1_SALT);
  }
  if (cfg.nodeName[0] == '\0') {
    safeCopyStr(cfg.nodeName, sizeof(cfg.nodeName), UM_DEFAULT_NODE_NAME);
  }
  if (isnan(cfg.latitude) || cfg.latitude < -90.0f || cfg.latitude > 90.0f) {
    cfg.latitude = 0.0f;
  }
  if (isnan(cfg.longitude) || cfg.longitude < -180.0f || cfg.longitude > 180.0f) {
    cfg.longitude = 0.0f;
  }
  if (cfg.maxLoRaHops == 0) {
    cfg.maxLoRaHops = 1;
  } else if (cfg.maxLoRaHops > 7) {
    cfg.maxLoRaHops = 7;
  }
  if (cfg.wifiChannel < 1 || cfg.wifiChannel > 13) {
    cfg.wifiChannel = 1;
  }
  if (cfg.role > 2) {
    cfg.role = (uint8_t)UM_ACTIVE_ROLE;
  }
  if (cfg.loraBand > 2) {
    cfg.loraBand = (uint8_t)UM_ACTIVE_LORA_BAND;
  }
  if (cfg.webUser[0] == '\0') {
    safeCopyStr(cfg.webUser, sizeof(cfg.webUser), UM_DEFAULT_WEB_USER);
  }
  if (cfg.webPass[0] == '\0') {
    safeCopyStr(cfg.webPass, sizeof(cfg.webPass), UM_DEFAULT_WEB_PASS);
  }

  // Enforce fixed system channels in Slot 0 ("1") and Slot 1 ("112")
  cfg.channels[0].enabled = true;
  safeCopyStr(cfg.channels[0].channelId, sizeof(cfg.channels[0].channelId), UM_CHANNEL_1_NAME);
  safeCopyStr(cfg.channels[0].salt, sizeof(cfg.channels[0].salt), UM_CHANNEL_1_SALT);
  cfg.channels[0].mqttEndpoint[sizeof(cfg.channels[0].mqttEndpoint) - 1] = '\0';
  if (cfg.channels[0].mqttEndpoint[0] == '\0') {
    safeCopyStr(cfg.channels[0].mqttEndpoint, sizeof(cfg.channels[0].mqttEndpoint), "mesh/public/1");
  }

  cfg.channels[1].enabled = true;
  safeCopyStr(cfg.channels[1].channelId, sizeof(cfg.channels[1].channelId), UM_CHANNEL_112_NAME);
  safeCopyStr(cfg.channels[1].salt, sizeof(cfg.channels[1].salt), UM_CHANNEL_112_SALT);
  cfg.channels[1].mqttEndpoint[sizeof(cfg.channels[1].mqttEndpoint) - 1] = '\0';
  if (cfg.channels[1].mqttEndpoint[0] == '\0') {
    safeCopyStr(cfg.channels[1].mqttEndpoint, sizeof(cfg.channels[1].mqttEndpoint), "mesh/emergency/112");
  }

  for (int i = 2; i < UM_MAX_CHANNELS; i++) {
    cfg.channels[i].channelId[sizeof(cfg.channels[i].channelId) - 1] = '\0';
    cfg.channels[i].salt[sizeof(cfg.channels[i].salt) - 1] = '\0';
    cfg.channels[i].key[sizeof(cfg.channels[i].key) - 1] = '\0';
    cfg.channels[i].mqttEndpoint[sizeof(cfg.channels[i].mqttEndpoint) - 1] = '\0';
    if (cfg.channels[i].channelId[0] == '\0') {
      cfg.channels[i].enabled = false;
    }
  }
}

const char* UMConfig::effectiveChannelKey(const UMNodeConfig& cfg, int slot) {
  if (slot >= 2 && slot < UM_MAX_CHANNELS && cfg.channels[slot].key[0] != '\0') {
    return cfg.channels[slot].key;
  }
  if (cfg.networkKey[0] != '\0') {
    return cfg.networkKey;
  }
  return UM_LOWSECC_BASE_KEY;
}

bool UMConfig::isMqttV2PublishAllowed(const UMNodeConfig& cfg, int slot, uint8_t pktFlags, bool isEmergency112) {
  if (cfg.standaloneCoordinator) return false;
  if (cfg.mqttChannelSlot < 0) return true; // Unrestricted / legacy mode

  // Fail closed unless bound to a valid private Wijk/Custom Channel slot (2..4)
  if (cfg.mqttChannelSlot < UM_WIJK_CHANNEL_SLOT || cfg.mqttChannelSlot >= UM_MAX_CHANNELS) return false;
  if (slot != cfg.mqttChannelSlot) return false;
  if (isEmergency112 || (pktFlags & UM_FLAG_PRIORITY_EMERGENCY) != 0) return false;
  if ((pktFlags & UM_FLAG_UNENCRYPTED_HAM) != 0) return false;

  const UMChannelSlot& ch = cfg.channels[slot];
  if (!ch.enabled || ch.channelId[0] == '\0') return false;
  // Require real key material (channel key, channel salt, or private networkKey) when bound for anti-abuse
  if (ch.key[0] == '\0' && ch.salt[0] == '\0' && cfg.networkKey[0] == '\0') return false;
  return true;
}

bool UMConfig::isMqttV1PublishAllowed(const UMNodeConfig& cfg) {
  if (cfg.standaloneCoordinator) return false;
  return cfg.mqttChannelSlot < 0;
}

bool UMConfig::load() {
  loadDefaults(_cfg);
  _storedInNvs = false;

#if defined(ESP32)
  Preferences prefs;
  if (!prefs.begin("um_cfg", false)) {
    return false;
  }
  bool hasCfg = prefs.isKey("cfg_ok") ? prefs.getBool("cfg_ok", false) : false;
  if (!hasCfg) {
    prefs.end();
    return true;
  }

  auto getStr = [&](const char* key, const char* defVal, char* dst, size_t cap) {
    if (prefs.isKey(key)) {
      String v = prefs.getString(key, defVal);
      safeCopyStr(dst, cap, v.c_str());
    } else {
      safeCopyStr(dst, cap, defVal);
    }
  };

  getStr("channel", UM_DEFAULT_CHANNEL, _cfg.channel, sizeof(_cfg.channel));
  getStr("salt", UM_DEFAULT_SALT, _cfg.salt, sizeof(_cfg.salt));
  getStr("nname", UM_DEFAULT_NODE_NAME, _cfg.nodeName, sizeof(_cfg.nodeName));
  getStr("pwijk", "", _cfg.preferredWijkMac, sizeof(_cfg.preferredWijkMac));
  getStr("owijk", "", _cfg.ownerWijkMac, sizeof(_cfg.ownerWijkMac));
  getStr("callsign", UM_DEFAULT_CALLSIGN, _cfg.callsign, sizeof(_cfg.callsign));
  getStr("wuser", UM_DEFAULT_WEB_USER, _cfg.webUser, sizeof(_cfg.webUser));
  getStr("wpass", UM_DEFAULT_WEB_PASS, _cfg.webPass, sizeof(_cfg.webPass));
  getStr("netkey", "", _cfg.networkKey, sizeof(_cfg.networkKey));
  getStr("admkey", "", _cfg.adminKey, sizeof(_cfg.adminKey));
  _cfg.lockStatusPage = prefs.isKey("lockst") ? prefs.getBool("lockst", false) : false;
  getStr("wssid", "", _cfg.wifiSsid, sizeof(_cfg.wifiSsid));
  getStr("wpassw", "", _cfg.wifiPass, sizeof(_cfg.wifiPass));
  getStr("mqhost", "", _cfg.mqttBroker, sizeof(_cfg.mqttBroker));
  getStr("mquser", "", _cfg.mqttUser, sizeof(_cfg.mqttUser));
  getStr("mqpass", "", _cfg.mqttPass, sizeof(_cfg.mqttPass));
  _cfg.mqttPort        = prefs.isKey("mqport") ? prefs.getUShort("mqport", 1883) : 1883;
  _cfg.mqttChannelSlot = prefs.isKey("mq_ch")  ? prefs.getChar("mq_ch", (int8_t)UM_DEFAULT_MQTT_CHANNEL_SLOT) : (int8_t)UM_DEFAULT_MQTT_CHANNEL_SLOT;

  _cfg.latitude             = prefs.isKey("lat")      ? prefs.getFloat("lat", (float)UM_DEFAULT_LATITUDE) : (float)UM_DEFAULT_LATITUDE;
  _cfg.longitude            = prefs.isKey("lon")      ? prefs.getFloat("lon", (float)UM_DEFAULT_LONGITUDE) : (float)UM_DEFAULT_LONGITUDE;
  // Role and LoRa band always match the compiled firmware hardware capabilities
  _cfg.role                 = (uint8_t)UM_ACTIVE_ROLE;
  _cfg.loraBand             = (uint8_t)UM_ACTIVE_LORA_BAND;
  _cfg.maxLoRaHops          = prefs.isKey("max_hops") ? prefs.getUChar("max_hops", (uint8_t)UM_DEFAULT_MAX_LORA_HOPS) : (uint8_t)UM_DEFAULT_MAX_LORA_HOPS;
  _cfg.wifiChannel          = prefs.isKey("wifi_ch")  ? prefs.getUChar("wifi_ch", (uint8_t)UM_DEFAULT_WIFI_CHANNEL) : (uint8_t)UM_DEFAULT_WIFI_CHANNEL;
  _cfg.hamEmergency112Relay = prefs.isKey("ham_112")  ? prefs.getBool("ham_112", UM_DEFAULT_HAM_112_RELAY != 0) : (UM_DEFAULT_HAM_112_RELAY != 0);
  _cfg.clusterMode          = prefs.isKey("cl_en")    ? prefs.getBool("cl_en", UM_DEFAULT_CLUSTER_MODE != 0) : (UM_DEFAULT_CLUSTER_MODE != 0);
  getStr("cl_nm", UM_DEFAULT_CLUSTER_NAME, _cfg.clusterName, sizeof(_cfg.clusterName));
  _cfg.loraWtwEnabled       = prefs.isKey("lora_en")  ? prefs.getBool("lora_en", UM_DEFAULT_LORA_WTW_ENABLED != 0) : (UM_DEFAULT_LORA_WTW_ENABLED != 0);
  _cfg.standaloneCoordinator = prefs.isKey("no_mqtt") ? prefs.getBool("no_mqtt", UM_DEFAULT_STANDALONE_COORD != 0) : (UM_DEFAULT_STANDALONE_COORD != 0);
  _cfg.allowRoaming          = prefs.isKey("roam_en") ? prefs.getBool("roam_en", UM_DEFAULT_ALLOW_ROAMING != 0) : (UM_DEFAULT_ALLOW_ROAMING != 0);
  _cfg.communityTelemetryOptIn = prefs.isKey("ctel_en") ? prefs.getBool("ctel_en", UM_DEFAULT_COMMUNITY_TELEMETRY != 0) : (UM_DEFAULT_COMMUNITY_TELEMETRY != 0);
  getStr("ctel_url", "", _cfg.communityTelemetryUrl, sizeof(_cfg.communityTelemetryUrl));

  for (int i = 0; i < UM_MAX_CHANNELS; i++) {
    char kEn[10], kId[10], kSl[10], kKy[10], kMq[10];
    snprintf(kEn, sizeof(kEn), "c%d_en", i);
    snprintf(kId, sizeof(kId), "c%d_id", i);
    snprintf(kSl, sizeof(kSl), "c%d_sl", i);
    snprintf(kKy, sizeof(kKy), "c%d_ky", i);
    snprintf(kMq, sizeof(kMq), "c%d_mq", i);
    if (i >= 2) {
      if (prefs.isKey(kEn)) _cfg.channels[i].enabled = prefs.getBool(kEn, _cfg.channels[i].enabled);
      if (prefs.isKey(kId)) getStr(kId, _cfg.channels[i].channelId, _cfg.channels[i].channelId, sizeof(_cfg.channels[i].channelId));
      if (prefs.isKey(kSl)) getStr(kSl, _cfg.channels[i].salt, _cfg.channels[i].salt, sizeof(_cfg.channels[i].salt));
      if (prefs.isKey(kKy)) getStr(kKy, _cfg.channels[i].key, _cfg.channels[i].key, sizeof(_cfg.channels[i].key));
    }
    if (prefs.isKey(kMq)) getStr(kMq, _cfg.channels[i].mqttEndpoint, _cfg.channels[i].mqttEndpoint, sizeof(_cfg.channels[i].mqttEndpoint));
  }

  _cfg.configured = true;
  _storedInNvs    = true;
  prefs.end();

  sanitize(_cfg);
  return true;
#else
  if (gMockHasData) {
    _cfg = gMockCfg;
    _cfg.configured = true;
    _storedInNvs = true;
    sanitize(_cfg);
  }
  return true;
#endif
}

bool UMConfig::save(const UMNodeConfig& cfg) {
  _cfg = cfg;
  return save();
}

bool UMConfig::save() {
  sanitize(_cfg);
  _cfg.configured = true;

#if defined(ESP32)
  Preferences prefs;
  if (!prefs.begin("um_cfg", false)) {
    return false;
  }
  prefs.putString("channel", _cfg.channel);
  prefs.putString("salt", _cfg.salt);
  prefs.putString("nname", _cfg.nodeName);
  prefs.putString("pwijk", _cfg.preferredWijkMac);
  prefs.putString("owijk", _cfg.ownerWijkMac);
  prefs.putString("callsign", _cfg.callsign);
  prefs.putString("wuser", _cfg.webUser);
  prefs.putString("wpass", _cfg.webPass);
  prefs.putString("netkey", _cfg.networkKey);
  prefs.putString("admkey", _cfg.adminKey);
  prefs.putBool("lockst", _cfg.lockStatusPage);
  prefs.putString("wssid", _cfg.wifiSsid);
  prefs.putString("wpassw", _cfg.wifiPass);
  prefs.putString("mqhost", _cfg.mqttBroker);
  prefs.putUShort("mqport", _cfg.mqttPort);
  prefs.putString("mquser", _cfg.mqttUser);
  prefs.putString("mqpass", _cfg.mqttPass);
  prefs.putChar("mq_ch", _cfg.mqttChannelSlot);
  prefs.putFloat("lat", _cfg.latitude);
  prefs.putFloat("lon", _cfg.longitude);
  prefs.putUChar("role", _cfg.role);
  prefs.putUChar("lora_band", _cfg.loraBand);
  prefs.putUChar("max_hops", _cfg.maxLoRaHops);
  prefs.putUChar("wifi_ch", _cfg.wifiChannel);
  prefs.putBool("ham_112", _cfg.hamEmergency112Relay);
  prefs.putBool("cl_en", _cfg.clusterMode);
  prefs.putString("cl_nm", _cfg.clusterName);
  prefs.putBool("lora_en", _cfg.loraWtwEnabled);
  prefs.putBool("no_mqtt", _cfg.standaloneCoordinator);
  prefs.putBool("roam_en", _cfg.allowRoaming);
  prefs.putBool("ctel_en", _cfg.communityTelemetryOptIn);
  prefs.putString("ctel_url", _cfg.communityTelemetryUrl);

  for (int i = 0; i < UM_MAX_CHANNELS; i++) {
    char kEn[10], kId[10], kSl[10], kKy[10], kMq[10];
    snprintf(kEn, sizeof(kEn), "c%d_en", i);
    snprintf(kId, sizeof(kId), "c%d_id", i);
    snprintf(kSl, sizeof(kSl), "c%d_sl", i);
    snprintf(kKy, sizeof(kKy), "c%d_ky", i);
    snprintf(kMq, sizeof(kMq), "c%d_mq", i);
    prefs.putBool(kEn, _cfg.channels[i].enabled);
    prefs.putString(kId, _cfg.channels[i].channelId);
    prefs.putString(kSl, _cfg.channels[i].salt);
    if (i >= 2) prefs.putString(kKy, _cfg.channels[i].key);
    prefs.putString(kMq, _cfg.channels[i].mqttEndpoint);
  }

  prefs.putBool("cfg_ok", true);
  prefs.end();
  _storedInNvs = true;
  return true;
#else
  gMockCfg = _cfg;
  gMockHasData = true;
  _storedInNvs = true;
  return true;
#endif
}

bool UMConfig::reset() {
#if defined(ESP32)
  Preferences prefs;
  if (prefs.begin("um_cfg", false)) {
    prefs.clear();
    prefs.end();
  }
#else
  gMockHasData = false;
  memset(&gMockCfg, 0, sizeof(gMockCfg));
#endif
  _storedInNvs = false;
  loadDefaults(_cfg);
  return true;
}

bool UMConfig::hasStoredConfig() const {
  return _storedInNvs;
}

uint16_t UMConfig::incrementBootCount() {
#if defined(ESP32)
  Preferences prefs;
  if (!prefs.begin("um_boot", false)) {
    return 1;
  }
  uint16_t cnt = prefs.getUShort("cnt", 0);
  cnt++;
  if (cnt == 0) cnt = 1;
  prefs.putUShort("cnt", cnt);
  prefs.end();
  return cnt;
#else
  gMockBootCount++;
  if (gMockBootCount == 0) gMockBootCount = 1;
  return gMockBootCount;
#endif
}

#if !defined(ESP32)
void UMConfig::clearMockStorage() {
  gMockHasData = false;
  gMockBootCount = 0;
  memset(&gMockCfg, 0, sizeof(gMockCfg));
}
#endif
