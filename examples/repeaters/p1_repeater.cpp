// WTW repeater for the SenseCAP Solar P1 (nRF52840 + SX1262): a LoRa-only Wijk without clients that carries WTW traffic
// between Wijks that cannot hear each other (roof, mast). It runs the same WTWRouter as the WTW gateways:
//   - every LoRa packet goes through WTWRouter::routeLoRaToLocal(), which relays it when it is meant for another Wijk
//     (directed next hop when a route is known, otherwise controlled flood; Max LoRa hops, duty cycle, duplicates);
//   - it takes part in Wijk discovery like a gateway: a beacon 5-11 s after start and every 5 minutes, an answer to a
//     discovery request, and it learns direct and 2..3-hop routes from the beacons it hears. So the other Wijks see it
//     in their Wijk list and route "via" it.
//   - it answers a Wijk status page request (UM_PAYLOAD_WIJK_PAGE_REQ) with a short text page: name, uptime, battery,
//     counters, duty cycle and the Wijks it hears (the D1L and the web page show it with "Status").
//   - it takes signed admin commands (UM_PAYLOAD_WIJK_ADMIN, UMAdmin.h) from a Wijk's web page: reboot, or restart
//     into the bootloader's Bluetooth update mode, so a repeater on a roof can be updated without fetching it. Only
//     with an admin key set ("set adminkey ..."), the same passphrase as in the sending Wijk's Config; it confirms
//     with a status page ("... accepted") before it acts.
// It needs no secret keys for relaying: that reads only the packet header, and the discovery beacons use the built-in
// Public channel. Packets addressed to all Wijks (public chat, 112) are relayed but not shown: the repeater has no
// users.
//
// Settings (name, position, max hops) live in /repeater.cfg on the internal flash and are changed over the USB serial
// port: type "help" in a terminal (115200 baud). The build flags UM_REPEATER_NAME / _LAT / _LON / _MAX_HOPS are the
// defaults for a new board. The boot counter (part of the encryption nonce, must never repeat) is kept there too.
#include <Arduino.h>
#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include <math.h>
#include "LoRaTransport.h"
#include "WTWRouter.h"
#include "WijkDirectory.h"
#include "UMConfig.h"
#include "UMCrypto.h"
#include "UMPacket.h"
#include "UMAdmin.h"
#include <Adafruit_TinyUSB.h>   // after RadioLib: it warns about USB CDC debug output (RadioLib debug is off)

using namespace Adafruit_LittleFS_Namespace;

#ifndef UM_REPEATER_NAME
  #define UM_REPEATER_NAME "Repeater-P1"
#endif
#ifndef UM_REPEATER_LAT
  #define UM_REPEATER_LAT 0.0f
#endif
#ifndef UM_REPEATER_LON
  #define UM_REPEATER_LON 0.0f
#endif
#ifndef UM_REPEATER_MAX_HOPS
  #define UM_REPEATER_MAX_HOPS 3
#endif

namespace {
constexpr uint32_t STATUS_EVERY_MS = 60000;
constexpr uint32_t LEDS_AUTO_OFF_MS = 10UL * 60UL * 1000UL;   // blue = receive, white = send: on for 10 min after start
constexpr uint32_t MIN_RESP_GAP_MS = 5000;   // at most one discovery answer per 5 s (air time)
const uint8_t BROADCAST[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

LoRaTransport   lora;
WTWRouter       router;
WijkDirectory   wijks;
UMCryptoChannel publicCh;
uint8_t         myMac[6];
uint16_t        bootCount = 0;
uint32_t        msgSeq = 0;
uint32_t        beginMs = 0, lastBeaconMs = 0, lastRespMs = 0, lastPageMs = 0, rxLedOff = 0;
bool            firstBeaconSent = false;
bool            fsOk = false;
uint8_t         ledMode = 0;   // 0 = auto (on for the first 10 minutes), 1 = on, 2 = off ("leds"; not stored)

bool ledsOn() {
  return ledMode == 1 || (ledMode == 0 && millis() < LEDS_AUTO_OFF_MS);
}

struct Settings {
  char    name[20];   // as UMWijkBeaconPayload::wijkName
  float   lat, lon;
  uint8_t hops;       // Max LoRa hops (1..7)
} cfgNow;
// Admin key (/um_admin, apart from repeater.cfg so "config" never shows it) and the last command counter taken:
// a command must carry a higher one, so a recorded command cannot be played again (also not after a restart)
struct AdminState {
  uint8_t  key[UM_ADMIN_KEY_SIZE];
  uint8_t  hasKey;
  uint32_t lastCounter;
} admin = {};
uint8_t  adminPendingOp = 0;   // accepted, carried out once the confirmation is on the air
uint32_t adminPendingMs = 0;
// A status page / admin confirmation waiting to go out. The answer waits a moment: other Wijks that heard the request
// relay it right away, and an answer sent at the same time collides with that relay at the asker (the relay is often
// the stronger signal there) while the relaying Wijk, busy sending, cannot pick up the answer either.
struct PendingPage {
  bool     active;
  uint32_t dueMs;
  uint8_t  to[6];
  char     text[UM_MAX_PAYLOAD_SIZE + 1];
  size_t   len;
} pendingPage = {};
uint8_t hopsRunning = UM_REPEATER_MAX_HOPS;   // the router got this at start; a change applies after a restart

struct Counters {
  uint32_t rx, rxUm, tx, txFail, beaconsIn, beaconsOut, forAll, pagesOut;
} cnt = {};

// --- board -------------------------------------------------------------------------------------------------------

// 6 bytes from FICR DEVICEADDR, as a BLE static random address (top two bits set): stable per chip
void makeNodeId(uint8_t out[6]) {
  uint32_t lo = NRF_FICR->DEVICEADDR[0], hi = NRF_FICR->DEVICEADDR[1];
  out[0] = (uint8_t)((hi >> 8) & 0xFF) | 0xC0;
  out[1] = (uint8_t)(hi & 0xFF);
  out[2] = (uint8_t)(lo >> 24);
  out[3] = (uint8_t)(lo >> 16);
  out[4] = (uint8_t)(lo >> 8);
  out[5] = (uint8_t)lo;
}

// Battery behind a 1M / 512k divider on P0.31, switched on by VBAT_ENABLE low; 12 bits against the internal 3.0 V
// reference, times (1000k + 512k) / 512k = 2.953. Reads about 1.7 % low on a measured P1: calibrate with batcal.
// 0 = no battery connected.
uint32_t batteryMvRaw() {
  analogReference(AR_INTERNAL_3_0);
  analogReadResolution(12);
  digitalWrite(VBAT_ENABLE, LOW);
  delay(10);   // let the divider settle
  uint32_t raw = 0;
  for (int i = 0; i < 8; i++) raw += analogRead(BATTERY_PIN);
  digitalWrite(VBAT_ENABLE, HIGH);
  uint32_t mv = (uint32_t)((raw / 8) * (3.0f * 2.953f * 1000.0f) / 4096.0f);
  return mv < 2500 ? 0 : mv;   // far below any Li-ion cell: nothing connected
}

// --- battery calibration (batcal; /batcal on the internal flash, kept by "reset": it belongs to the hardware) ---------
// factor = the pack's real voltage (a meter, or a full pack's known voltage) / this board's own reading at the same
// moment, as x10000. Only 0.9 .. 1.1: further off means a typo or the wrong probe point rather than ADC error.
// "later": a board on USB charges and reads high, and the command line needs USB. So the board remembers the job, waits
// until it has run 10 minutes on its own battery (USB unplugged; plugging in again restarts the wait), averages the last
// minute of readings and then calibrates itself. The job survives a restart.
constexpr uint16_t BATTERY_FULL_MV = 4160;       // a full 4x18650 pack in a P1, measured
constexpr uint32_t CAL_SETTLE_MS = 10 * 60000UL;
constexpr uint32_t CAL_AVERAGE_MS = 60000;
constexpr uint16_t OCV[11] = { 4150, 4050, 3950, 3850, 3750, 3650, 3550, 3450, 3350, 3250, 3150 };   // 100 .. 0 %

struct BatCal {
  uint16_t factor = 10000;    // 10000 = no calibration
  uint16_t pendMv = 0;        // a "later" job: the target voltage; 0 = none
  uint16_t refusedMv = 0;     // the last "later" job's reading when it was more than 10 % off
  bool     onBattery = false; // the "later" wait is running
  uint32_t since = 0, sum = 0, lastPoll = 0;
  uint16_t samples = 0;
} batCal;

uint16_t calFactor(uint32_t realMv, uint32_t ownMv) {
  if (!realMv || !ownMv) return 0;
  uint32_t f = (realMv * 10000u + ownMv / 2) / ownMv;
  return f < 9000 || f > 11000 ? 0 : (uint16_t)f;
}

uint32_t batteryMv() {
  uint32_t mv = batteryMvRaw();
  if (!mv || batCal.factor == 10000) return mv;
  return (mv * batCal.factor + 5000) / 10000;
}

uint8_t batteryPercent(uint32_t mv) {   // 255 = no battery
  if (!mv) return 255;
  if (mv >= OCV[0]) return 100;
  if (mv <= OCV[10]) return 0;
  int i = 1;
  while (mv < OCV[i]) i++;
  return (uint8_t)((10 - i) * 10 + (mv - OCV[i]) * 10 / (OCV[i - 1] - OCV[i]));
}

void saveBatCal() {
  if (!fsOk) return;
  InternalFS.remove("/batcal");
  File f(InternalFS);
  if (!f.open("/batcal", FILE_O_WRITE)) return;
  char buf[64];
  int n = snprintf(buf, sizeof buf, "bcal=%u\npend=%u\nbref=%u\n", (unsigned)batCal.factor, (unsigned)batCal.pendMv,
                   (unsigned)batCal.refusedMv);
  if (n > 0) f.write((const uint8_t*)buf, (size_t)n);
  f.close();
}

void loadBatCal() {
  if (!fsOk) return;
  File f(InternalFS);
  if (!f.open("/batcal", FILE_O_READ)) return;
  char buf[64];
  int n = f.read(buf, sizeof buf - 1);
  f.close();
  if (n <= 0) return;
  buf[n] = '\0';
  for (char* line = strtok(buf, "\n"); line; line = strtok(nullptr, "\n")) {
    unsigned v = 0;
    if (sscanf(line, "bcal=%u", &v) == 1 && v >= 9000 && v <= 11000) batCal.factor = (uint16_t)v;
    else if (sscanf(line, "pend=%u", &v) == 1 && v >= 2500 && v <= 4500) batCal.pendMv = (uint16_t)v;
    else if (sscanf(line, "bref=%u", &v) == 1) batCal.refusedMv = (uint16_t)v;
  }
}

// The "later" job, every 5 s from loop(): wait on battery, average the last minute, then calibrate
void batCalTick(uint32_t now) {
  if (!batCal.pendMv || now - batCal.lastPoll < 5000) return;
  batCal.lastPoll = now;
  if (TinyUSBDevice.mounted()) {   // on USB: the wait and its readings start over
    batCal.onBattery = false;
    batCal.sum = batCal.samples = 0;
    return;
  }
  if (!batCal.onBattery) {
    batCal.onBattery = true;
    batCal.since = now;
    return;
  }
  uint32_t waited = now - batCal.since;
  if (waited >= CAL_SETTLE_MS - CAL_AVERAGE_MS) {
    uint32_t mv = batteryMvRaw();
    if (mv) {
      batCal.sum += mv;
      batCal.samples++;
    }
  }
  if (waited < CAL_SETTLE_MS) return;
  uint32_t own = batCal.samples ? (batCal.sum + batCal.samples / 2) / batCal.samples : batteryMvRaw();
  uint16_t f = calFactor(batCal.pendMv, own);
  if (f) {
    batCal.factor = f;
    batCal.refusedMv = 0;
  } else {
    batCal.refusedMv = (uint16_t)own;
  }
  batCal.pendMv = 0;
  batCal.onBattery = false;
  batCal.sum = batCal.samples = 0;
  saveBatCal();   // nobody may be watching the serial port now: "batcal" shows the result later
}

// The boot counter goes into every packet's encryption nonce: it has to grow across restarts
uint16_t nextBootCount() {
  uint16_t n = 0;
  if (!fsOk) return (uint16_t)(NRF_FICR->DEVICEADDR[0] ^ millis());
  File f(InternalFS);
  if (f.open("/um_boot", FILE_O_READ)) {
    f.read(&n, sizeof n);
    f.close();
  }
  n++;
  InternalFS.remove("/um_boot");
  if (f.open("/um_boot", FILE_O_WRITE)) {
    f.write((const uint8_t*)&n, sizeof n);
    f.close();
  }
  return n;
}

// --- admin key ------------------------------------------------------------------------------------------------------

void loadAdmin() {
  memset(&admin, 0, sizeof admin);
  if (!fsOk) return;
  File f(InternalFS);
  if (!f.open("/um_admin", FILE_O_READ)) return;
  if (f.read(&admin, sizeof admin) != (int)sizeof admin) memset(&admin, 0, sizeof admin);
  f.close();
}

bool saveAdmin() {
  if (!fsOk) return false;
  InternalFS.remove("/um_admin");
  File f(InternalFS);
  if (!f.open("/um_admin", FILE_O_WRITE)) return false;
  bool ok = f.write((const uint8_t*)&admin, sizeof admin) == sizeof admin;
  f.close();
  return ok;
}

// --- settings (/repeater.cfg: key=value lines) ------------------------------------------------------------------------

void settingsDefaults(Settings& c) {
  memset(&c, 0, sizeof c);
  strncpy(c.name, UM_REPEATER_NAME, sizeof c.name - 1);
  c.lat = UM_REPEATER_LAT;
  c.lon = UM_REPEATER_LON;
  c.hops = UM_REPEATER_MAX_HOPS;
}

bool validName(const char* v) {
  size_t n = strlen(v);
  if (n == 0 || n >= sizeof(Settings::name)) return false;
  for (size_t i = 0; i < n; i++)
    if (v[i] < 0x20 || v[i] > 0x7E) return false;
  return true;
}

// one "key=value"; false when the key is unknown or the value out of range
bool applySetting(Settings& c, const char* key, const char* val) {
  char* end = nullptr;
  if (!strcmp(key, "name")) {
    if (!validName(val)) return false;
    memset(c.name, 0, sizeof c.name);
    strncpy(c.name, val, sizeof c.name - 1);
  } else if (!strcmp(key, "lat") || !strcmp(key, "lon")) {
    float v = strtof(val, &end);
    float lim = key[1] == 'a' ? 90.0f : 180.0f;
    if (end == val || *end != '\0' || v < -lim || v > lim) return false;
    (key[1] == 'a' ? c.lat : c.lon) = v;
  } else if (!strcmp(key, "hops")) {
    long v = strtol(val, &end, 10);
    if (end == val || *end != '\0' || v < 1 || v > 7) return false;
    c.hops = (uint8_t)v;
  } else {
    return false;
  }
  return true;
}

void loadSettings() {
  settingsDefaults(cfgNow);
  if (!fsOk) return;
  File f(InternalFS);
  if (!f.open("/repeater.cfg", FILE_O_READ)) return;
  char line[64];
  while (f.available()) {
    size_t n = 0;
    while (f.available() && n < sizeof line - 1) {
      char ch = (char)f.read();
      if (ch == '\n') break;
      if (ch != '\r') line[n++] = ch;
    }
    line[n] = '\0';
    char* eq = strchr(line, '=');
    if (!eq) continue;
    *eq = '\0';
    if (!applySetting(cfgNow, line, eq + 1)) Serial.printf("[CFG] ignored bad line '%s'\n", line);
  }
  f.close();
}

bool saveSettings() {
  if (!fsOk) return false;
  InternalFS.remove("/repeater.cfg");
  File f(InternalFS);
  if (!f.open("/repeater.cfg", FILE_O_WRITE)) return false;
  char buf[160];
  int n = snprintf(buf, sizeof buf, "name=%s\nlat=%.6f\nlon=%.6f\nhops=%u\n", cfgNow.name, cfgNow.lat, cfgNow.lon,
                   (unsigned)cfgNow.hops);
  bool ok = n > 0 && f.write((const uint8_t*)buf, (size_t)n) == (size_t)n;
  f.close();
  return ok;
}

void printSettings() {
  Serial.printf("  name  %s\n  lat   %.6f\n  lon   %.6f\n  hops  %u", cfgNow.name, cfgNow.lat, cfgNow.lon,
                (unsigned)cfgNow.hops);
  if (cfgNow.hops != hopsRunning) Serial.printf("  (running with %u until a restart)", (unsigned)hopsRunning);
  Serial.printf("\n  admin %s\n", admin.hasKey ? "key set (reboot / dfu over LoRa)" : "no key (remote reboot / dfu off)");
}

// Unique per boot (boot counter in the top half), so other Wijks' duplicate filters never mistake a new packet
// after a restart for an old one
uint32_t nextMessageId() {
  if (++msgSeq == 0) msgSeq = 1;
  return ((uint32_t)bootCount << 16) | (msgSeq & 0xFFFF);
}

// --- discovery (as UniversalMesh::sendWijkBeacon / handleWijkDiscoveryPacket on the gateways) -----------------------

bool sendBeacon(uint8_t type) {
  UMWijkBeaconExtPayload ext;
  memset(&ext, 0, sizeof ext);
  umMacCopy(ext.base.wijkMac, myMac);
  ext.base.latE7 = (int32_t)lroundf(cfgNow.lat * 1e7f);
  ext.base.lonE7 = (int32_t)lroundf(cfgNow.lon * 1e7f);
  ext.base.role = MESH_WTW_REPEATER;     // shown as "WTW repeater"; it forwards like a WTW gateway, no clients
  ext.base.loraBand = 2;                 // 868 MHz ISM
  ext.base.clientCount = 0;
  ext.base.uptimeSec = millis() / 1000UL;
  strncpy(ext.base.wijkName, cfgNow.name, sizeof ext.base.wijkName - 1);
  uint8_t roles[UM_BEACON_MAX_NEIGHBORS];
  ext.neighborCount = wijks.fillNeighborAds(ext.neighbors, myMac, 2, roles);
  umPutNeighborRoles(reinterpret_cast<uint8_t*>(ext.neighbors), ext.neighborCount, roles);

  MeshPacketV2 pkt;
  umInitPacketV2(&pkt, publicCh.channelHash, nextMessageId(), myMac, BROADCAST, hopsRunning, type,
                 UM_FLAG_WTW_ROUTABLE, 4, BROADCAST, bootCount);
  umMacCopy(pkt.srcMac, myMac);
  umMacCopy(pkt.destMac, BROADCAST);
  pkt.appId = 0x00;
  if (!UMCrypto::encryptPacketPayload(publicCh, &pkt, reinterpret_cast<const uint8_t*>(&ext),
                                      umWijkBeaconExtWireSize(ext.neighborCount))) {
    return false;
  }
  bool ok = router.routeLocalToLoRa(pkt, millis(), true);
  if (ok) cnt.beaconsOut++;
  Serial.printf("[DISC] %s beacon %s (%u neighbours advertised)\n",
                type == UM_PAYLOAD_WIJK_DISCOVERY_REQ ? "request" : "answer", ok ? "queued" : "NOT queued (duty cycle?)",
                (unsigned)ext.neighborCount);
  return ok;
}

void handleBeacon(const MeshPacketV2& pkt, const uint8_t* payload, size_t len, int16_t rssi) {
  if (len < sizeof(UMWijkBeaconPayload)) return;
  UMWijkBeaconPayload beacon;
  memcpy(&beacon, payload, sizeof beacon);
  if (umMacIsZero(beacon.wijkMac) || umMacEqual(beacon.wijkMac, myMac)) return;
  cnt.beaconsIn++;

  uint8_t pktHops = umGetHopCount(pkt.hops);
  if (pktHops > 0) beacon.hops = pktHops;
  if (beacon.hops == 0) beacon.hops = 1;

  // relayed beacon: the Wijk that passed it on is the next hop towards its sender
  const uint8_t* via = beacon.wijkMac;
  if (!umMacIsZero(pkt.nextHopWijkMac) && !umMacIsBroadcast(pkt.nextHopWijkMac)) via = pkt.nextHopWijkMac;

  uint32_t now = millis();
  wijks.upsert(beacon, now, via, rssi);

  // 2..3-hop routes from the neighbours the sender advertises
  if (len >= sizeof(UMWijkBeaconPayload) + 1) {
    uint8_t n = payload[sizeof(UMWijkBeaconPayload)];
    if (n > UM_BEACON_MAX_NEIGHBORS) n = UM_BEACON_MAX_NEIGHBORS;
    if (len >= sizeof(UMWijkBeaconPayload) + 1 + (size_t)n * sizeof(UMWijkNeighborAdv)) {
      const uint8_t* ads = payload + sizeof(UMWijkBeaconPayload) + 1;
      for (uint8_t i = 0; i < n; i++) {
        UMWijkNeighborAdv adv;
        memcpy(&adv, ads + (size_t)i * sizeof adv, sizeof adv);
        if (umMacIsZero(adv.wijkMac) || umMacIsBroadcast(adv.wijkMac) || umMacEqual(adv.wijkMac, myMac)) continue;
        uint8_t total = (uint8_t)(beacon.hops + (adv.hops == 0 ? 1 : adv.hops));
        if (total <= UM_MAX_ROUTE_HOPS) {
          char name[13];
          memcpy(name, adv.wijkName, 12);
          name[12] = '\0';
          wijks.upsertIndirectRoute(adv.wijkMac, via, total, name, now, rssi,
                                    umNeighborRole(ads, len - (size_t)(ads - payload), n, i));
        }
      }
    }
  }

  char mac[18];
  umMacToString(beacon.wijkMac, mac);
  Serial.printf("[DISC] %s from %s '%s' hops=%u rssi=%d\n",
                pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ ? "request" : "answer", mac, beacon.wijkName,
                (unsigned)beacon.hops, rssi);

  if (pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ && now - lastRespMs >= MIN_RESP_GAP_MS) {
    lastRespMs = now;
    sendBeacon(UM_PAYLOAD_WIJK_DISCOVERY_RESP);
  }
}

// --- status page (answer to UM_PAYLOAD_WIJK_PAGE_REQ) -----------------------------------------------------------------

// Up to UM_MAX_PAYLOAD_SIZE characters; the list of Wijks heard is cut off when it does not fit
size_t buildPage(char* out, size_t max) {
  uint32_t now = millis(), up = now / 1000UL;
  uint32_t mv = batteryMv();
  uint8_t pct = batteryPercent(mv);
  char bat[24];
  if (pct == 255) snprintf(bat, sizeof bat, "no battery");
  else snprintf(bat, sizeof bat, "bat %lu mV %u%%", (unsigned long)mv, (unsigned)pct);
  const WTWRouter::Stats& st = router.stats();
  const DutyCycleTracker& d = router.dutyCycle();
  uint32_t budget = d.getHourlyBudgetMs();
  unsigned duty = budget ? (unsigned)(d.usedMsInWindow(now) * 100UL / budget) : 0;
  // "duty-drop" (packets refused for the airtime budget), TX failures, boot count and firmware: the D1L shows them
  // as a row of tiles; a D1L from before this line shows the page without its heard list
  int n = snprintf(out, max, "%s (WTW repeater)\nup %lud %02lu:%02lu, %s\nrx %lu tx %lu relayed %lu\nduty %u%%\n"
                   "duty-drop %lu fail %lu boot %u v%s\nheard:",
                   cfgNow.name, (unsigned long)(up / 86400UL), (unsigned long)(up / 3600UL % 24UL),
                   (unsigned long)(up / 60UL % 60UL), bat, (unsigned long)cnt.rxUm, (unsigned long)cnt.tx,
                   (unsigned long)st.relayedLoRa, duty, (unsigned long)st.droppedDutyCycle, (unsigned long)cnt.txFail,
                   (unsigned)bootCount, UM_VERSION);
  if (n < 0) return 0;
  size_t len = (size_t)n < max ? (size_t)n : max - 1;
  bool any = false;
  for (size_t i = 0; i < wijks.count(); i++) {
    const UMWijkEntry* e = wijks.at(i);
    if (!e || !e->valid || e->hops > 1) continue;   // the Wijks it hears directly
    char item[40];
    char mac[9];
    umMacToShortString(e->wijkMac, mac);
    int k = snprintf(item, sizeof item, "%s %s %d", any ? "," : "", e->wijkName[0] ? e->wijkName : mac, e->rssi);
    if (k <= 0 || len + (size_t)k >= max) break;
    memcpy(out + len, item, (size_t)k);
    len += (size_t)k;
    out[len] = '\0';
    any = true;
  }
  if (!any && len + 5 < max) {
    memcpy(out + len, " none", 6);
    len += 5;
  }
  return len;
}

// A status page (or an admin confirmation) to the Wijk `to`
bool sendPageText(const uint8_t to[6], const char* text, size_t len) {
  if (len > UM_MAX_PAYLOAD_SIZE) len = UM_MAX_PAYLOAD_SIZE;
  MeshPacketV2 pkt;
  umInitPacketV2(&pkt, publicCh.channelHash, nextMessageId(), myMac, to, hopsRunning,
                 UM_PAYLOAD_WIJK_PAGE_RESP, UM_FLAG_WTW_ROUTABLE, 4, nullptr, bootCount);
  umMacCopy(pkt.srcMac, myMac);
  umMacCopy(pkt.destMac, BROADCAST);
  if (!UMCrypto::encryptPacketPayload(publicCh, &pkt, reinterpret_cast<const uint8_t*>(text), len)) return false;
  bool ok = router.routeLocalToLoRa(pkt, millis(), true);
  if (ok) cnt.pagesOut++;
  return ok;
}

// Hold an answer for 300..700 ms (see PendingPage); a newer one replaces one still waiting
void queuePage(const uint8_t to[6], const char* text, size_t len) {
  if (len > UM_MAX_PAYLOAD_SIZE) len = UM_MAX_PAYLOAD_SIZE;
  umMacCopy(pendingPage.to, to);
  memcpy(pendingPage.text, text, len);
  pendingPage.text[len] = '\0';
  pendingPage.len = len;
  pendingPage.dueMs = millis() + 300UL + (uint32_t)(micros() % 400UL);
  pendingPage.active = true;
}

void pageTick(uint32_t now) {
  if (!pendingPage.active || (int32_t)(now - pendingPage.dueMs) < 0) return;
  pendingPage.active = false;
  bool ok = sendPageText(pendingPage.to, pendingPage.text, pendingPage.len);
  char to[18];
  umMacToString(pendingPage.to, to);
  Serial.printf("[PAGE] answer to %s: %s (%u bytes)\n", to, ok ? "queued" : "NOT queued (duty cycle?)",
                (unsigned)pendingPage.len);
}

void answerPage(const MeshPacketV2& req) {
  uint32_t now = millis();
  if (!umMacEqual(req.targetWijkMac, myMac) || umMacIsZero(req.originWijkMac)) return;
  if (lastPageMs && now - lastPageMs < 10000UL) return;   // at most one page per 10 s (air time)
  lastPageMs = now;
  char page[UM_MAX_PAYLOAD_SIZE + 1];
  size_t len = buildPage(page, sizeof page);
  queuePage(req.originWijkMac, page, len);
  char from[18];
  umMacToString(req.originWijkMac, from);
  Serial.printf("[PAGE] asked by %s\n", from);
}

// A signed admin command: check key, target and counter, confirm with a page, then act (loop: adminTick)
void handleAdmin(const MeshPacketV2& pkt, const uint8_t* plain, size_t len) {
  char from[18];
  umMacToString(pkt.originWijkMac, from);
  if (!umMacEqual(pkt.targetWijkMac, myMac) || umMacIsZero(pkt.originWijkMac)) return;
  UMAdminPayload cmd;
  if (!admin.hasKey) {
    Serial.printf("[ADMIN] command from %s ignored: no admin key set\n", from);
    return;
  }
  if (!umAdminVerify(admin.key, plain, len, myMac, cmd)) {
    Serial.printf("[ADMIN] command from %s refused: wrong key or malformed\n", from);
    return;
  }
  if (cmd.counter <= admin.lastCounter) {
    Serial.printf("[ADMIN] %s from %s refused: old command (replay?)\n", umAdminOpName(cmd.op), from);
    return;
  }
  if (cmd.op != UM_ADMIN_OP_REBOOT && cmd.op != UM_ADMIN_OP_DFU_BLE) {
    Serial.printf("[ADMIN] unknown op %u from %s\n", (unsigned)cmd.op, from);
    return;
  }
  admin.lastCounter = cmd.counter;
  if (!saveAdmin()) {   // never act on a command that could be played again after the restart
    Serial.println("[ADMIN] refused: could not store the counter");
    return;
  }
  char msg[96];
  int n = snprintf(msg, sizeof msg, cmd.op == UM_ADMIN_OP_DFU_BLE
                                        ? "%s: dfu accepted\nrestarting into Bluetooth update mode (advertises SCAP_DFU)"
                                        : "%s: reboot accepted\nrestarting",
                   cfgNow.name);
  if (n > 0) queuePage(pkt.originWijkMac, msg, (size_t)n);
  Serial.printf("[ADMIN] %s from %s accepted\n", umAdminOpName(cmd.op), from);
  adminPendingOp = cmd.op;
  adminPendingMs = millis();
}

// Act on an accepted command once the confirmation went out (TX queue empty), at the latest after 10 s
void adminTick(uint32_t now) {
  if (!adminPendingOp) return;
  uint32_t waited = now - adminPendingMs;
  if (waited < 1000 || ((pendingPage.active || router.loraTxQueue().size() > 0) && waited < 10000)) return;
  uint8_t op = adminPendingOp;
  adminPendingOp = 0;
  Serial.println(op == UM_ADMIN_OP_DFU_BLE ? "[ADMIN] entering Bluetooth update mode" : "[ADMIN] restarting");
  Serial.flush();
  delay(200);
  if (op == UM_ADMIN_OP_DFU_BLE) enterOTADfu();
  else NVIC_SystemReset();
}

// Packets the router hands to "this Wijk": discovery and page requests are used, the rest (chat or 112 to all Wijks)
// only counted
void handleForThisWijk(const MeshPacketV2& pkt) {
  if (pkt.payloadType == UM_PAYLOAD_WIJK_PAGE_REQ && pkt.channelHash == publicCh.channelHash) {
    uint8_t plain[UM_MAX_PAYLOAD_SIZE];
    size_t len = 0;
    if (UMCrypto::decryptPacketPayload(publicCh, &pkt, plain, &len)) answerPage(pkt);   // checks the MIC first
    return;
  }
  if (pkt.payloadType == UM_PAYLOAD_WIJK_ADMIN && pkt.channelHash == publicCh.channelHash) {
    uint8_t plain[UM_MAX_PAYLOAD_SIZE];
    size_t len = 0;
    if (UMCrypto::decryptPacketPayload(publicCh, &pkt, plain, &len)) handleAdmin(pkt, plain, len);
    return;
  }
  bool disc = pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_REQ || pkt.payloadType == UM_PAYLOAD_WIJK_DISCOVERY_RESP;
  if (!disc || pkt.channelHash != publicCh.channelHash) {
    cnt.forAll++;
    return;
  }
  uint8_t plain[UM_MAX_PAYLOAD_SIZE];
  size_t len = 0;
  if (!UMCrypto::decryptPacketPayload(publicCh, &pkt, plain, &len)) {   // checks the MIC first
    Serial.println("[DISC] beacon failed its check, ignored");
    return;
  }
  handleBeacon(pkt, plain, len, lora.getLastRssi());
}

// --- LoRa --------------------------------------------------------------------------------------------------------

void onLoRa(const uint8_t* data, size_t len, const uint8_t*, int16_t rssi, void*) {
  cnt.rx++;
  if (ledsOn()) digitalWrite(LED_BLUE, HIGH);
  rxLedOff = millis() + 60;
  if (!umIsValidPacketV2(data, len)) return;   // not ours (other LoRa networks on the band)
  cnt.rxUm++;
  MeshPacketV2 pkt;
  memset(&pkt, 0, sizeof pkt);
  memcpy(&pkt, data, len > sizeof pkt ? sizeof pkt : len);
  char origin[18], target[18];
  umMacToString(pkt.originWijkMac, origin);
  umMacToString(pkt.targetWijkMac, target);
  Serial.printf("[RX] id=%lu type=0x%02X %s -> %s hops=%u/%u rssi=%d\n", (unsigned long)pkt.messageId,
                pkt.payloadType, origin, target, (unsigned)umGetHopCount(pkt.hops),
                (unsigned)umGetMaxHops(pkt.hops), rssi);
  router.routeLoRaToLocal(pkt, millis());
}

void sendQueued() {
  PriorityPacketQueue::Item item;
  if (!router.loraTxQueue().pop(&item)) return;
  size_t len = umPacketV2WireSize(&item.packet);
  if (len == 0 || len > lora.getMaxPayloadSize()) return;
  if (ledsOn()) digitalWrite(LED_WHITE, HIGH);
  bool ok = lora.sendPacket(reinterpret_cast<const uint8_t*>(&item.packet), len);
  digitalWrite(LED_WHITE, LOW);
  if (!ok) {
    cnt.txFail++;
    return;
  }
  cnt.tx++;
  uint32_t airtime = lora.getLastTxAirtimeMs();
  router.dutyCycle().recordTransmission(millis(), airtime);
  Serial.printf("[TX] id=%lu type=0x%02X len=%u airtime=%lums\n", (unsigned long)item.packet.messageId,
                item.packet.payloadType, (unsigned)len, (unsigned long)airtime);
}

void printStatus(uint32_t now) {
  uint32_t mv = batteryMv();
  uint8_t p = batteryPercent(mv);
  char pct[8];
  if (p == 255) snprintf(pct, sizeof pct, "none");
  else snprintf(pct, sizeof pct, "%u%%", (unsigned)p);
  const WTWRouter::Stats& s = router.stats();
  const DutyCycleTracker& d = router.dutyCycle();
  Serial.printf("[STAT] up %lus  rx %lu (UM %lu)  tx %lu (fail %lu)  relayed %lu  beacons in %lu out %lu  "
                "to-all %lu  dropped: dup %lu hops %lu not-next %lu duty %lu policy %lu  duty %lu/%lu ms  bat %lu mV (%s)\n",
                (unsigned long)(now / 1000), (unsigned long)cnt.rx, (unsigned long)cnt.rxUm, (unsigned long)cnt.tx,
                (unsigned long)cnt.txFail, (unsigned long)s.relayedLoRa, (unsigned long)cnt.beaconsIn,
                (unsigned long)cnt.beaconsOut, (unsigned long)cnt.forAll, (unsigned long)s.droppedLoopOrDup,
                (unsigned long)s.droppedHopLimit, (unsigned long)s.droppedNotNextHop,
                (unsigned long)s.droppedDutyCycle, (unsigned long)s.droppedPolicy,
                (unsigned long)d.usedMsInWindow(now), (unsigned long)d.getHourlyBudgetMs(), (unsigned long)mv, pct);
}

void printWijks(uint32_t now) {
  if (wijks.count() == 0) Serial.println("       no Wijks heard yet");
  for (size_t i = 0; i < wijks.count(); i++) {
    const UMWijkEntry* e = wijks.at(i);
    if (!e || !e->valid) continue;
    char mac[18], via[18];
    umMacToString(e->wijkMac, mac);
    umMacToString(e->nextHopMac, via);
    Serial.printf("       Wijk %s '%s' hops=%u via %s rssi=%d seen %lus ago\n", mac, e->wijkName, (unsigned)e->hops,
                  e->hops <= 1 ? "direct" : via, e->rssi, (unsigned long)((now - e->lastSeenMs) / 1000));
  }
}
// --- serial command line (USB, 115200 baud) ------------------------------------------------------------------------

void printHelp() {
  Serial.println(
      "Commands:\n"
      "  help                 this list\n"
      "  config               show the settings\n"
      "  set name <text>      Wijk name (1-19 characters)\n"
      "  set lat <deg>        latitude  (-90 .. 90)\n"
      "  set lon <deg>        longitude (-180 .. 180)\n"
      "  set pos <lat> <lon>  both at once\n"
      "  set hops <1-7>       Max LoRa hops (applies after a restart)\n"
      "  set adminkey <text>  passphrase for reboot / dfu over LoRa (same as the Wijk's Admin Key); - = off\n"
      "  status               counters, duty cycle, battery\n"
      "  batcal               battery calibration: show\n"
      "  batcal <mV>          calibrate now to the pack's real voltage (a meter; charger off a few minutes)\n"
      "  batcal full          calibrate now to a full pack (4160 mV)\n"
      "  batcal <mV|full> later  calibrate by itself after 10 min on its own battery (unplug USB)\n"
      "  batcal off           back to the board's own formula\n"
      "  wijks                the Wijks this repeater knows\n"
      "  page                 the status page other Wijks get on request\n"
      "  discover             send a discovery beacon now\n"
      "  reset                settings back to the defaults\n"
      "  reboot               restart\n"
      "  leds <on|off|auto>   receive / send LEDs; auto = on for 10 minutes after a start (the default)\n"
      "  update               restart into USB update mode (a drive appears: copy firmware.uf2 onto it)");
}

void cmdSet(char* args) {
  char* key = strtok(args, " ");
  char* val = key ? strtok(nullptr, "") : nullptr;
  while (val && *val == ' ') val++;
  if (!key || !val || !*val) {
    Serial.println("usage: set <name|lat|lon|pos|hops|adminkey> <value>");
    return;
  }
  for (char* p = key; *p; p++) *p = (char)tolower(*p);
  if (!strcmp(key, "adminkey")) {
    size_t n = strlen(val);
    while (n && val[n - 1] == ' ') val[--n] = '\0';
    if (!strcmp(val, "-")) {
      memset(admin.key, 0, sizeof admin.key);
      admin.hasKey = 0;
    } else if (n < 6 || n > 32) {
      Serial.println("not changed: the admin key is 6..32 characters (- to turn it off)");
      return;
    } else {
      umAdminKey(val, admin.key);
      admin.hasKey = 1;
    }
    Serial.println(saveAdmin() ? (admin.hasKey ? "admin key saved" : "admin key removed: remote reboot / dfu off")
                               : "NOT saved (file system), kept until restart");
    return;
  }
  Settings next = cfgNow;
  bool ok;
  if (!strcmp(key, "pos")) {
    char* a = strtok(val, " ");
    char* b = a ? strtok(nullptr, " ") : nullptr;
    ok = a && b && applySetting(next, "lat", a) && applySetting(next, "lon", b);
  } else {
    ok = applySetting(next, key, val);
  }
  if (!ok) {
    Serial.println("not changed: unknown setting or value out of range (see help)");
    return;
  }
  cfgNow = next;
  Serial.println(saveSettings() ? "saved" : "NOT saved (file system), kept until restart");
  if (!strcmp(key, "hops")) Serial.println("max hops applies after a restart (reboot)");
  else Serial.println("in the next beacon (or type discover)");
}

void cmdBatcal(char* args) {
  char* a = strtok(args, " ");
  char* b = a ? strtok(nullptr, " ") : nullptr;
  if (a) for (char* p = a; *p; p++) *p = (char)tolower(*p);
  if (b) for (char* p = b; *p; p++) *p = (char)tolower(*p);
  uint32_t own = batteryMvRaw();
  if (!a) {
    Serial.printf("  factor %u.%04u  raw %lu mV  calibrated %lu mV  full %u mV\n", batCal.factor / 10000,
                  batCal.factor % 10000, (unsigned long)own, (unsigned long)batteryMv(), (unsigned)BATTERY_FULL_MV);
    if (batCal.pendMv)
      Serial.printf("  later: %u mV waits (unplug USB; 10 min on its own battery)\n", (unsigned)batCal.pendMv);
    if (batCal.refusedMv)
      Serial.printf("  last later job refused: the reading %u mV was more than 10%% off\n", (unsigned)batCal.refusedMv);
    return;
  }
  if (!strcmp(a, "off")) {
    batCal.factor = 10000;
    batCal.pendMv = batCal.refusedMv = 0;
    batCal.onBattery = false;
    saveBatCal();
    Serial.println("calibration off (the board's own formula)");
    return;
  }
  long real = !strcmp(a, "full") ? (long)BATTERY_FULL_MV : strtol(a, nullptr, 10);
  if (real < 2500 || real > 4500) {
    Serial.println("batcal <mV>: a single cell's voltage, 2500-4500 mV (or full)");
    return;
  }
  if (b && !strcmp(b, "later")) {
    batCal.pendMv = (uint16_t)real;
    batCal.refusedMv = 0;
    batCal.onBattery = false;
    batCal.sum = batCal.samples = 0;
    saveBatCal();
    Serial.printf("later: %ld mV. Unplug USB (also from a charger): after 10 min on its own battery it calibrates\n",
                  real);
    return;
  }
  if (b) {
    Serial.println("usage: batcal <mV|full> [later]");
    return;
  }
  if (!own) {
    Serial.println("no battery reading");
    return;
  }
  uint16_t f = calFactor((uint32_t)real, own);
  if (!f) {
    Serial.printf("%ld mV is more than 10%% off the reading %lu mV: check the meter or the probe point\n", real,
                  (unsigned long)own);
    return;
  }
  batCal.factor = f;
  saveBatCal();
  Serial.printf("factor %u.%04u: %lu mV now reads %lu mV\n", f / 10000, f % 10000, (unsigned long)own,
                (unsigned long)batteryMv());
}

void runCommand(char* line) {
  while (*line == ' ') line++;
  char* args = strchr(line, ' ');
  if (args) *args++ = '\0';
  else args = line + strlen(line);
  for (char* p = line; *p; p++) *p = (char)tolower(*p);
  uint32_t now = millis();
  if (!*line) return;
  if (!strcmp(line, "help") || !strcmp(line, "?")) printHelp();
  else if (!strcmp(line, "config")) printSettings();
  else if (!strcmp(line, "set")) cmdSet(args);
  else if (!strcmp(line, "status")) printStatus(now);
  else if (!strcmp(line, "wijks")) printWijks(now);
  else if (!strcmp(line, "batcal")) cmdBatcal(args);
  else if (!strcmp(line, "page")) {
    char page[UM_MAX_PAYLOAD_SIZE + 1];
    size_t len = buildPage(page, sizeof page);
    Serial.printf("%s\n(%u of %u bytes)\n", page, (unsigned)len, (unsigned)UM_MAX_PAYLOAD_SIZE);
  }
  else if (!strcmp(line, "discover")) sendBeacon(UM_PAYLOAD_WIJK_DISCOVERY_REQ);
  else if (!strcmp(line, "leds")) {
    for (char* p = args; *p; p++) *p = (char)tolower(*p);
    if (!strcmp(args, "on")) ledMode = 1;
    else if (!strcmp(args, "off")) ledMode = 2;
    else if (!strcmp(args, "auto")) ledMode = 0;
    else if (*args) Serial.println("usage: leds <on|off|auto>");
    Serial.printf("leds %s, now %s\n", ledMode == 1 ? "on" : ledMode == 2 ? "off" : "auto (10 min after start)",
                  ledsOn() ? "on" : "off");
  }
  else if (!strcmp(line, "reset")) {
    settingsDefaults(cfgNow);
    Serial.println(saveSettings() ? "settings back to the defaults" : "NOT saved (file system)");
    printSettings();
  } else if (!strcmp(line, "reboot")) {
    Serial.println("restarting");
    Serial.flush();
    delay(100);
    NVIC_SystemReset();
  } else if (!strcmp(line, "update")) {
    Serial.println("restarting into USB update mode: copy firmware.uf2 onto the drive that appears");
    Serial.flush();
    delay(100);
    enterUf2Dfu();
  } else {
    Serial.printf("unknown command '%s' (type help)\n", line);
  }
}

// Collect a line from USB serial, echo it (terminals usually do not), run it on Enter
void pollSerial() {
  static char line[96];
  static size_t n = 0;
  while (Serial.available()) {
    char ch = (char)Serial.read();
    if (ch == '\r' || ch == '\n') {
      if (n == 0) continue;
      Serial.println();
      line[n] = '\0';
      n = 0;
      runCommand(line);
      Serial.print("> ");
    } else if (ch == 8 || ch == 127) {
      if (n > 0) {
        n--;
        Serial.print("\b \b");
      }
    } else if (ch >= 0x20 && ch < 0x7F && n < sizeof line - 1) {
      line[n++] = ch;
      Serial.print(ch);
    }
  }
}
}  // namespace

void setup() {
  // Power: the P1 has the inductor for the nRF52's DC-DC converter, more efficient than the internal LDO (set the
  // register directly: no SoftDevice running). Between loop passes delay() lets FreeRTOS's tickless idle sleep the
  // CPU until the next tick or an interrupt; the radio keeps listening, a repeater must hear every packet.
  NRF_POWER->DCDCEN = 1;
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);   // USB serial: give a terminal a moment
  pinMode(LED_BLUE, OUTPUT);
  pinMode(LED_WHITE, OUTPUT);
  digitalWrite(LED_BLUE, LOW);
  digitalWrite(LED_WHITE, LOW);

  makeNodeId(myMac);
  fsOk = InternalFS.begin();
  bootCount = nextBootCount();
  loadSettings();
  loadAdmin();
  loadBatCal();
  hopsRunning = cfgNow.hops;
  publicCh = UMCrypto::createPublic1Channel();

  UMNodeConfig cfg;
  UMConfig::loadDefaults(cfg);
  cfg.role = MESH_WTW_GATEWAY;   // the router's settings: forwards like a gateway (the beacons say repeater)
  cfg.loraBand = 2;
  cfg.maxLoRaHops = hopsRunning;
  cfg.latitude = cfgNow.lat;
  cfg.longitude = cfgNow.lon;
  strncpy(cfg.nodeName, cfgNow.name, sizeof cfg.nodeName - 1);
  router.begin(cfg, myMac, publicCh, &wijks);

  char id[18];
  umMacToString(myMac, id);
  Serial.printf("\nUniversalMesh WTW repeater '%s' - SenseCAP Solar P1\nWijk ID %s, boot %u, max hops %u, battery %lu mV%s\n"
                "Type help for the settings.\n",
                cfgNow.name, id, (unsigned)bootCount, (unsigned)hopsRunning, (unsigned long)batteryMv(),
                fsOk ? "" : "\n[CFG] internal file system NOT available: settings are the defaults");

  lora.onReceive(onLoRa);
  if (!lora.begin()) Serial.println("[LORA] start FAILED");
  beginMs = millis();
}

void loop() {
  pollSerial();
  lora.update();   // receive: onLoRa() -> router (relay decision, TX queue, "for this Wijk" queue)

  PriorityPacketQueue::Item item;
  while (router.meshInjectQueue().pop(&item)) handleForThisWijk(item.packet);

  sendQueued();

  uint32_t now = millis();
  // discovery: first beacon 5..11 s after start (spread by ID, as the gateways), then every 5 minutes
  uint32_t firstDelay = 5000UL + (uint32_t)(myMac[5] % 8) * 750UL;
  if (!firstBeaconSent && now - beginMs >= firstDelay) {
    firstBeaconSent = true;
    lastBeaconMs = now;
    sendBeacon(UM_PAYLOAD_WIJK_DISCOVERY_REQ);
  } else if (firstBeaconSent && now - lastBeaconMs >= UM_WIJK_DISCOVERY_INTERVAL_MS) {
    lastBeaconMs = now;
    sendBeacon(UM_PAYLOAD_WIJK_DISCOVERY_REQ);
  }

  pageTick(now);
  batCalTick(now);
  adminTick(now);
  if (rxLedOff && (int32_t)(now - rxLedOff) >= 0) {
    rxLedOff = 0;
    digitalWrite(LED_BLUE, LOW);
  }
  static uint32_t lastStatus = 0;
  if (now - lastStatus >= STATUS_EVERY_MS) {
    lastStatus = now;
    printStatus(now);
    printWijks(now);
  }
  delay(2);   // lets FreeRTOS idle (and the CPU sleep) between polls
}
