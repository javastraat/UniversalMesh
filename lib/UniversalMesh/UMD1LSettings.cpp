// SenseCAP D1L screen: the Settings tab. Screen brightness and timeout (NVS "umd1l", apply at once), and sub
// pages for the node's own config ("um_cfg", applies after a restart): Wijk name and position, the Wi-Fi
// network, mesh options (Wi-Fi channel, max LoRa hops, HAM 112 relay, custom channels on/off) and MQTT.
// An Info page has Restart and Setup mode (restarts with the setup access point on).
#include "UMD1LDisplay.h"

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
#include <WiFi.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include "UMD1LUi.h"
#include "UMConfig.h"
#include "UniversalMesh.h"

using namespace umd1lui;

namespace {
constexpr int ROW_H = 46;
constexpr int ROWS = 7;
enum Row { ROW_BRIGHT = 0, ROW_TIMEOUT, ROW_WIJK, ROW_WIFI, ROW_MESH, ROW_MQTT, ROW_INFO };
const char* const ROW_LABELS[ROWS] = { "Brightness", "Screen off after", "Wijk", "Wi-Fi", "Mesh", "MQTT",
                                       "Info" };
constexpr int SUB_TOP = 56;                                  // first row below the sub page title
constexpr int SROW_H = 44;                                   // rows on the sub pages
constexpr int MESH_ROWS = 3 + (UM_MAX_CHANNELS - 2);         // channel, hops, HAM 112, custom slots
constexpr int STEP_W = 52, STEP_VAL_W = 56;                  // [-] value [+]
const char* const BRIGHT_NAMES[4]  = { "Low", "Medium", "High", "Max" };
const char* const TIMEOUT_NAMES[4] = { "Never", "1 min", "5 min", "15 min" };
const uint8_t BRIGHT_LEVELS[4] = { 40, 100, 180, 255 };   // as UMD1LDisplay.cpp
constexpr int BACK_W = 96;                                   // "< Back" on the sub pages
}

void UMD1LDisplay::loadScreenSettings() {
  Preferences p;
  if (!p.begin("umd1l", true)) return;
  _brightStep = min<uint8_t>(p.getUChar("bright", 2), 3);
  _timeoutStep = min<uint8_t>(p.getUChar("tmo", 1), 3);
  p.end();
}

void UMD1LDisplay::saveScreenSettings() {
  Preferences p;
  if (!p.begin("umd1l", false)) return;
  p.putUChar("bright", _brightStep);
  p.putUChar("tmo", _timeoutStep);
  p.end();
}

// ---------------------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------------------

// One settings row: label left, value right, ">" when it opens a page
static void row(int y, int h, const char* label, const char* value, bool more, uint16_t valueColor = C_ACCENT) {
  card(12, y + 3, W - 24, h - 6);
  gCanvas->setTextDatum(textdatum_t::middle_left);
  gCanvas->setFont(&fonts::FreeSans12pt7b);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->drawString(label, 28, y + h / 2);
  gCanvas->setTextDatum(textdatum_t::middle_right);
  gCanvas->setFont(&fonts::FreeSansBold9pt7b);
  gCanvas->setTextColor(valueColor);
  gCanvas->drawString(value, W - (more ? 48 : 28), y + h / 2);
  if (more) {
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(">", W - 28, y + h / 2);
  }
}

// A row with [-] value [+] on the right
static void stepRow(int y, int h, const char* label, unsigned value) {
  card(12, y + 3, W - 24, h - 6);
  gCanvas->setTextDatum(textdatum_t::middle_left);
  gCanvas->setFont(&fonts::FreeSans12pt7b);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->drawString(label, 28, y + h / 2);
  int xPlus = W - 20 - STEP_W, xMinus = xPlus - STEP_VAL_W - STEP_W;
  button(xMinus, y + 7, STEP_W, h - 14, "-", C_LINE, C_TEXT);
  button(xPlus, y + 7, STEP_W, h - 14, "+", C_LINE, C_TEXT);
  char v[8];
  snprintf(v, sizeof v, "%u", value);
  gCanvas->setTextDatum(textdatum_t::middle_center);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(C_ACCENT);
  gCanvas->drawString(v, xMinus + STEP_W + STEP_VAL_W / 2, y + h / 2);
}

// -1 = the minus button, +1 = plus, 0 = elsewhere
static int stepHit(int x) {
  int xPlus = W - 20 - STEP_W, xMinus = xPlus - STEP_VAL_W - STEP_W;
  if (x >= xPlus - 6 && x < xPlus + STEP_W + 6) return 1;
  if (x >= xMinus - 6 && x < xMinus + STEP_W + 6) return -1;
  return 0;
}

void UMD1LDisplay::subTitle(int y0, const char* title) {
  button(12, y0 + 8, BACK_W, 36, "< Back", C_LINE, C_TEXT);
  gCanvas->setTextDatum(textdatum_t::middle_left);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->drawString(title, BACK_W + 28, y0 + 26);
  if (noticeShown() && _edit == EDIT_NONE) {
    gCanvas->setTextDatum(textdatum_t::middle_right);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(C_GREEN);
    gCanvas->drawString(_notice, W - 16, y0 + 26);
  }
}

void UMD1LDisplay::drawSettingsPage(int y0, int y1) {
  if (_edit != EDIT_NONE) drawEditor(y0);
  else if (_sub == SUB_WIJK) drawWijkPage(y0, y1);
  else if (_sub == SUB_WIFI) drawWifiPage(y0, y1);
  else if (_sub == SUB_MESH) drawMeshPage(y0, y1);
  else if (_sub == SUB_MQTT) drawMqttPage(y0, y1);
  else if (_sub == SUB_INFO) drawInfoPage(y0, y1);
  else drawSettingsList(y0, y1);
}

void UMD1LDisplay::drawSettingsList(int y0, int y1) {
  char value[40];
  int y = y0 + 6;
  for (int r = 0; r < ROWS && y + ROW_H <= y1; r++, y += ROW_H) {
    value[0] = '\0';
    bool more = true;
    switch (r) {
      case ROW_BRIGHT:  snprintf(value, sizeof value, "%s", BRIGHT_NAMES[_brightStep]); more = false; break;
      case ROW_TIMEOUT: snprintf(value, sizeof value, "%s", TIMEOUT_NAMES[_timeoutStep]); more = false; break;
      case ROW_WIJK:
        snprintf(value, sizeof value, "%s", _config ? _config->data().nodeName : (_mesh ? _mesh->nodeName() : ""));
        break;
      case ROW_WIFI:
        snprintf(value, sizeof value, "%s", (_config && _config->data().wifiSsid[0]) ? _config->data().wifiSsid
                                            : WiFi.SSID().c_str());
        break;
      case ROW_MESH:
        if (_config) snprintf(value, sizeof value, "ch %u, %u hops", (unsigned)_config->data().wifiChannel,
                              (unsigned)_config->data().maxLoRaHops);
        break;
      case ROW_MQTT:
        snprintf(value, sizeof value, "%s", (_config && _config->data().mqttBroker[0]) ? _config->data().mqttBroker
                                            : "not set");
        break;
      case ROW_INFO:    break;
    }
    row(y, ROW_H, ROW_LABELS[r], value, more);
  }
  if (noticeShown()) {
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(C_GREEN);
    gCanvas->drawString(_notice, W / 2, y1 - 6);
  }
}

void UMD1LDisplay::drawWifiPage(int y0, int y1) {
  subTitle(y0, "Wi-Fi");
  button(W - 12 - 120, y0 + 8, 120, 36, _scanning ? "..." : "Scan", C_ACCENT);
  int y = y0 + 56;
  gCanvas->setTextDatum(textdatum_t::top_left);
  gCanvas->setFont(&fonts::FreeSans9pt7b);
  gCanvas->setTextColor(C_SOFT);
  char line[72];
  snprintf(line, sizeof line, "Now: %s", WiFi.status() == WL_CONNECTED ? WiFi.SSID().c_str() : "not connected");
  gCanvas->drawString(line, 16, y);
  y += 24;
  if (_scanning) {
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->drawString("Scanning...", W / 2, y + 60);
    return;
  }
  if (_netCount == 0) {
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->drawString("Tap Scan to look for networks", W / 2, y + 60);
    return;
  }
  for (int i = 0; i < _netCount && y + ROW_H <= y1; i++, y += ROW_H) {
    card(12, y + 3, W - 24, ROW_H - 6);
    gCanvas->setTextDatum(textdatum_t::middle_left);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(_nets[i].ssid, 28, y + ROW_H / 2);
    gCanvas->setTextDatum(textdatum_t::middle_right);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    snprintf(line, sizeof line, "%s  %d dBm", _nets[i].open ? "open" : "", _nets[i].rssi);
    gCanvas->drawString(line, W - 28, y + ROW_H / 2);
  }
}

void UMD1LDisplay::drawWijkPage(int y0, int y1) {
  subTitle(y0, "Wijk");
  if (!_config) return;
  const UMNodeConfig& c = _config->data();
  char v[40];
  int y = y0 + SUB_TOP;
  row(y, SROW_H, "Name", c.nodeName, false);
  snprintf(v, sizeof v, "%.5f", c.latitude);
  row(y += SROW_H, SROW_H, "Latitude", v, false);
  snprintf(v, sizeof v, "%.5f", c.longitude);
  row(y += SROW_H, SROW_H, "Longitude", v, false);
  (void)y1;
}

void UMD1LDisplay::drawMeshPage(int y0, int y1) {
  subTitle(y0, "Mesh");
  if (!_config) return;
  const UMNodeConfig& c = _config->data();
  int y = y0 + SUB_TOP;
  stepRow(y, SROW_H, "Wi-Fi / ESP-NOW ch", c.wifiChannel);
  if ((y += SROW_H) + SROW_H <= y1) stepRow(y, SROW_H, "Max LoRa hops", c.maxLoRaHops);
  if ((y += SROW_H) + SROW_H <= y1)
    row(y, SROW_H, "HAM 112 relay (433)", c.hamEmergency112Relay ? "On" : "Off", false,
        c.hamEmergency112Relay ? C_GREEN : C_SOFT);
  for (int i = 2; i < UM_MAX_CHANNELS && (y += SROW_H) + SROW_H <= y1; i++) {
    char label[40];
    const UMChannelSlot& ch = c.channels[i];
    if (ch.channelId[0]) {
      snprintf(label, sizeof label, "Channel %s", ch.channelId);
      row(y, SROW_H, label, ch.enabled ? "On" : "Off", false, ch.enabled ? C_GREEN : C_SOFT);
    } else {
      snprintf(label, sizeof label, "Channel slot %d", i + 1);
      row(y, SROW_H, label, "set up on the web", false, C_SOFT);
    }
  }
}

void UMD1LDisplay::drawMqttPage(int y0, int y1) {
  subTitle(y0, "MQTT");
  if (!_config) return;
  const UMNodeConfig& c = _config->data();
  char v[12];
  int y = y0 + SUB_TOP;
  row(y, SROW_H, "Broker", c.mqttBroker[0] ? c.mqttBroker : "not set", false);
  snprintf(v, sizeof v, "%u", (unsigned)c.mqttPort);
  row(y += SROW_H, SROW_H, "Port", v, false);
  row(y += SROW_H, SROW_H, "User", c.mqttUser[0] ? c.mqttUser : "-", false);
  row(y += SROW_H, SROW_H, "Password", c.mqttPass[0] ? "set" : "-", false);
  row(y += SROW_H, SROW_H, "No-MQTT Coord", c.standaloneCoordinator ? "ON" : "OFF", false);
  char chBind[32];
  uint16_t chColor = C_ACCENT;
  if (c.mqttChannelSlot >= UM_WIJK_CHANNEL_SLOT && c.mqttChannelSlot < UM_MAX_CHANNELS) {
    const UMChannelSlot& s = c.channels[c.mqttChannelSlot];
    bool ready = s.enabled && s.channelId[0] && (s.key[0] || s.salt[0] || c.networkKey[0]);
    if (c.mqttChannelSlot == UM_WIJK_CHANNEL_SLOT) {
      snprintf(chBind, sizeof chBind, "Home (%s)", s.channelId[0] ? s.channelId : "unset");
    } else {
      snprintf(chBind, sizeof chBind, "Slot %d (%s)", (int)c.mqttChannelSlot + 1,
               s.channelId[0] ? s.channelId : "unset");
    }
    chColor = ready ? C_GREEN : C_ORANGE;
  } else {
    snprintf(chBind, sizeof chBind, "All channels");
  }
  row(y += SROW_H, SROW_H, "Channel filter", chBind, false, chColor);
  gCanvas->setTextDatum(textdatum_t::top_left);
  gCanvas->setFont(&fonts::FreeSans9pt7b);
  gCanvas->setTextColor(C_SOFT);
  if (y + SROW_H + 24 <= y1) gCanvas->drawString("An empty password keeps the old one.", 16, y + SROW_H + 6);
}

void UMD1LDisplay::drawInfoPage(int y0, int y1) {
  subTitle(y0, "Info");
  char mac[18] = "?", line[64];
  if (_mesh) umMacToString(_mesh->localMac(), mac);
  uint32_t up = millis() / 1000;
  struct Item { const char* k; char v[48]; } items[7];
  int n = 0;
  auto add = [&](const char* k, const char* fmt, auto... args) {
    items[n].k = k;
    snprintf(items[n].v, sizeof items[n].v, fmt, args...);
    n++;
  };
  add("Firmware", "v%s", UM_VERSION);
  add("Board", "%s", "SenseCAP Indicator D1L");
  add("Wijk MAC", "%s", mac);
  add("IP", "%s", WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "-");
  add("Wi-Fi", "%s  ch %u  %d dBm", WiFi.status() == WL_CONNECTED ? WiFi.SSID().c_str() : "-",
      (unsigned)WiFi.channel(), (int)WiFi.RSSI());
  add("Uptime", "%lud %02lu:%02lu", (unsigned long)(up / 86400), (unsigned long)(up / 3600 % 24),
      (unsigned long)(up / 60 % 60));
  add("Free RAM", "%u KB  (PSRAM %u KB)", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
  int y = y0 + 56;
  for (int i = 0; i < n; i++, y += 30) {
    gCanvas->setTextDatum(textdatum_t::middle_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(items[i].k, 20, y + 12);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(C_TEXT);
    gCanvas->drawString(items[i].v, 130, y + 12);
  }
  (void)line;
  int by = y1 - 60, bw = (W - 36) / 2;
  button(12, by, bw, 50, "Restart", C_LINE, C_TEXT);
  button(24 + bw, by, bw, 50, "Setup mode", C_ORANGE);
}

void UMD1LDisplay::drawEditor(int y0) {
  char title[64];
  switch (_edit) {
    case EDIT_NAME:     snprintf(title, sizeof title, "Wijk name"); break;
    case EDIT_LAT:      snprintf(title, sizeof title, "Latitude (-90 .. 90)"); break;
    case EDIT_LON:      snprintf(title, sizeof title, "Longitude (-180 .. 180)"); break;
    case EDIT_WIFIPASS: snprintf(title, sizeof title, "Password for %s", _pickedSsid); break;
    case EDIT_MQTTHOST: snprintf(title, sizeof title, "MQTT broker (host or IP)"); break;
    case EDIT_MQTTPORT: snprintf(title, sizeof title, "MQTT port (1 .. 65535)"); break;
    case EDIT_MQTTUSER: snprintf(title, sizeof title, "MQTT user"); break;
    case EDIT_MQTTPASS: snprintf(title, sizeof title, "MQTT password"); break;
    default:            title[0] = '\0';
  }
  gCanvas->setTextDatum(textdatum_t::top_left);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->drawString(title, 16, y0 + 10);
  drawField(12, y0 + 42, W - 24, 52, _editBuf, nullptr, true);
  int by = y0 + 104, bw = (W - 36) / 2;
  if (by + 44 <= KB_Y) {
    button(12, by, bw, 44, "Cancel", C_LINE, C_TEXT);
    button(24 + bw, by, bw, 44, "Save", C_ACCENT);
  }
  if (noticeShown()) {
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(C_ORANGE);
    gCanvas->drawString(_notice, 16, y0 + 154);
  }
}

// ---------------------------------------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------------------------------------

void UMD1LDisplay::settingsTap(int x, int y) {
  int y1 = H - TABS_H;
  if (_sub != SUB_NONE && inside(x, y, 12, _y0 + 8, BACK_W, 36)) {
    _sub = SUB_NONE;
    return;
  }
  if (_sub == SUB_WIFI) {
    if (inside(x, y, W - 12 - 120, _y0 + 8, 120, 36)) {
      if (!_scanning) {
        WiFi.scanNetworks(true);   // async; settingsTick() collects the result
        _scanning = true;
        _netCount = 0;
      }
      return;
    }
    int row = (y - (_y0 + 80)) / ROW_H;
    if (!_scanning && y >= _y0 + 80 && row >= 0 && row < _netCount) {
      snprintf(_pickedSsid, sizeof _pickedSsid, "%s", _nets[row].ssid);
      if (_nets[row].open) {
        _editBuf[0] = '\0';
        _edit = EDIT_WIFIPASS;
        commitEdit();              // no password: save and ask to restart
      } else {
        startEdit(EDIT_WIFIPASS);
      }
    }
    return;
  }
  if (_sub == SUB_WIJK || _sub == SUB_MQTT || _sub == SUB_MESH) {
    if (y < _y0 + SUB_TOP) return;
    int r = (y - (_y0 + SUB_TOP)) / SROW_H;
    if (_sub == SUB_WIJK) {
      static const Edit E[] = { EDIT_NAME, EDIT_LAT, EDIT_LON };
      if (r < 3) startEdit(E[r]);
      return;
    }
    if (_sub == SUB_MQTT) {
      static const Edit E[] = { EDIT_MQTTHOST, EDIT_MQTTPORT, EDIT_MQTTUSER, EDIT_MQTTPASS };
      if (r < 4) startEdit(E[r]);
      else if (r == 4 && _config) {
        _config->data().standaloneCoordinator = !_config->data().standaloneCoordinator;
        saveConfig();
      } else if (r == 5 && _config) {
        int8_t cur = _config->data().mqttChannelSlot;
        if (cur < 2) cur = 2;
        else if (cur + 1 < UM_MAX_CHANNELS) cur++;
        else cur = -1;
        _config->data().mqttChannelSlot = cur;
        saveConfig();
      }
      return;
    }
    if (!_config || r >= MESH_ROWS) return;
    UMNodeConfig& c = _config->data();
    if (r == 0 || r == 1) {
      int d = stepHit(x);
      if (!d) return;
      uint8_t& v = (r == 0) ? c.wifiChannel : c.maxLoRaHops;
      int lo = 1, hi = (r == 0) ? 13 : 7;
      int nv = constrain((int)v + d, lo, hi);
      if (nv == v) return;
      v = (uint8_t)nv;
    } else if (r == 2) {
      c.hamEmergency112Relay = !c.hamEmergency112Relay;
    } else {
      UMChannelSlot& ch = c.channels[r - 1];   // rows 3.. = slots 2..
      if (!ch.channelId[0]) { notice("Set it up on the web page"); return; }
      ch.enabled = !ch.enabled;
    }
    saveConfig();
    return;
  }
  if (_sub == SUB_INFO) {
    int by = y1 - 60, bw = (W - 36) / 2;
    if (inside(x, y, 12, by, bw, 50)) _confirm = CONFIRM_RESTART;
    else if (inside(x, y, 24 + bw, by, bw, 50)) _confirm = CONFIRM_SETUPAP;
    return;
  }
  int row = (y - (_y0 + 6)) / ROW_H;
  if (y < _y0 + 6 || row < 0 || row >= ROWS) return;
  switch (row) {
    case ROW_BRIGHT:
      _brightStep = (_brightStep + 1) % 4;
      backlight(BRIGHT_LEVELS[_brightStep]);
      saveScreenSettings();
      break;
    case ROW_TIMEOUT:
      _timeoutStep = (_timeoutStep + 1) % 4;
      saveScreenSettings();
      break;
    case ROW_WIJK: _sub = SUB_WIJK; break;
    case ROW_MESH: _sub = SUB_MESH; break;
    case ROW_MQTT: _sub = SUB_MQTT; break;
    case ROW_WIFI:
      _sub = SUB_WIFI;
      if (!_scanning && _netCount == 0) {
        WiFi.scanNetworks(true);
        _scanning = true;
      }
      break;
    case ROW_INFO: _sub = SUB_INFO; break;
  }
}

void UMD1LDisplay::editorTap(int x, int y) {
  int by = _y0 + 104, bw = (W - 36) / 2;
  if (inside(x, y, 12, by, bw, 44)) _edit = EDIT_NONE;   // Cancel
  else if (inside(x, y, 24 + bw, by, bw, 44)) commitEdit();
}

void UMD1LDisplay::commitEdit() {
  if (!_config) {
    notice("No configuration");
    _edit = EDIT_NONE;
    return;
  }
  UMNodeConfig& c = _config->data();
  switch (_edit) {
    case EDIT_NAME:
      if (!_editBuf[0]) { notice("The name is empty"); return; }
      snprintf(c.nodeName, sizeof c.nodeName, "%s", _editBuf);
      break;
    case EDIT_LAT:
    case EDIT_LON: {
      char* end = nullptr;
      float v = strtof(_editBuf, &end);
      float lim = (_edit == EDIT_LAT) ? 90.0f : 180.0f;
      if (end == _editBuf || *end != '\0' || v < -lim || v > lim) { notice("Not a valid number"); return; }
      if (_edit == EDIT_LAT) c.latitude = v;
      else c.longitude = v;
      break;
    }
    case EDIT_WIFIPASS:
      snprintf(c.wifiSsid, sizeof c.wifiSsid, "%s", _pickedSsid);
      snprintf(c.wifiPass, sizeof c.wifiPass, "%s", _editBuf);
      break;
    case EDIT_MQTTHOST:
      if (strchr(_editBuf, ' ')) { notice("No spaces in a host name"); return; }
      snprintf(c.mqttBroker, sizeof c.mqttBroker, "%s", _editBuf);
      break;
    case EDIT_MQTTPORT: {
      char* end = nullptr;
      long v = strtol(_editBuf, &end, 10);
      if (end == _editBuf || *end != '\0' || v < 1 || v > 65535) { notice("Not a valid port"); return; }
      c.mqttPort = (uint16_t)v;
      break;
    }
    case EDIT_MQTTUSER:
      snprintf(c.mqttUser, sizeof c.mqttUser, "%s", _editBuf);
      break;
    case EDIT_MQTTPASS:
      if (!_editBuf[0]) {                    // as on the web page: empty keeps the stored password
        _edit = EDIT_NONE;
        notice("Password unchanged");
        return;
      }
      snprintf(c.mqttPass, sizeof c.mqttPass, "%s", _editBuf);
      break;
    default:
      _edit = EDIT_NONE;
      return;
  }
  bool wifi = (_edit == EDIT_WIFIPASS);
  bool ok = _config->save();
  _edit = EDIT_NONE;
  _editBuf[0] = '\0';
  if (!ok) { notice("Could not save"); return; }
  if (wifi) {
    _sub = SUB_NONE;
    _confirm = CONFIRM_RESTART;
  } else {
    notice("Saved - after restart");
  }
}

// A toggle or stepper on the Mesh page changed the config
void UMD1LDisplay::saveConfig() {
  if (!_config) return;
  notice(_config->save() ? "Saved - after restart" : "Could not save");
}

// Collect a finished Wi-Fi scan: the strongest network per name
void UMD1LDisplay::settingsTick() {
  if (!_scanning) return;
  int r = WiFi.scanComplete();
  if (r == WIFI_SCAN_RUNNING) return;
  _scanning = false;
  _netCount = 0;
  for (int i = 0; i < r; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid.length() == 0) continue;
    int8_t rssi = (int8_t)WiFi.RSSI(i);
    int found = -1;
    for (int k = 0; k < _netCount; k++) if (ssid == _nets[k].ssid) found = k;
    if (found >= 0) {
      if (rssi > _nets[found].rssi) _nets[found].rssi = rssi;
      continue;
    }
    int slot = _netCount;
    if (_netCount == MAX_NETS) {                    // full: replace the weakest if this one is stronger
      slot = 0;
      for (int k = 1; k < _netCount; k++) if (_nets[k].rssi < _nets[slot].rssi) slot = k;
      if (rssi <= _nets[slot].rssi) continue;
    } else {
      _netCount++;
    }
    snprintf(_nets[slot].ssid, sizeof _nets[slot].ssid, "%s", ssid.c_str());
    _nets[slot].rssi = rssi;
    _nets[slot].open = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN);
  }
  // strongest first
  for (int a = 0; a < _netCount; a++)
    for (int b = a + 1; b < _netCount; b++)
      if (_nets[b].rssi > _nets[a].rssi) { WifiNet t = _nets[a]; _nets[a] = _nets[b]; _nets[b] = t; }
  if (r > 0) WiFi.scanDelete();
  _uiVer++;
}

void UMD1LDisplay::doConfirmed(Confirm c) {
  if (c == CONFIRM_RPT_REBOOT || c == CONFIRM_RPT_DFU) {
    sendRepeaterAdmin(c == CONFIRM_RPT_DFU ? UM_ADMIN_OP_DFU_BLE : UM_ADMIN_OP_REBOOT);
    return;
  }
  if (c == CONFIRM_SETUPAP) {
    Preferences p;
    if (p.begin("umd1l", false)) {
      p.putUChar("setupap", 1);   // UMD1LDisplay::takeSetupApRequest() at the next start
      p.end();
    }
  }
  if (c == CONFIRM_RESTART || c == CONFIRM_SETUPAP) {
    UM_DEBUG_PRINTLN("[D1L] Restart from the screen");
    delay(200);
    ESP.restart();
  }
}

#endif
