// SenseCAP D1L screen: the Wijks tab's taps and the detail page of one Wijk. Tapping a row opens it: the full
// Wijk MAC, the route (direct or via which Wijk), role and LoRa band, signal, clients, position, distance and
// direction from this Wijk, discovery answers and last seen, with "Chat to this Wijk" and "Discover".
#include "UMD1LDisplay.h"

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
#include <math.h>
#include "UMD1LUi.h"
#include "UMConfig.h"
#include "UniversalMesh.h"
#include "WijkDirectory.h"

using namespace umd1lui;

namespace {
constexpr int BACK_W = 96;
constexpr int ITEM_H = 27;
constexpr int BTN_H = 50;

const char* roleName(uint8_t r) {
  switch (r) {
    case 0:  return "Client";
    case 1:  return "Coordinator";
    case 2:  return "WTW gateway";
    default: return "?";
  }
}

const char* bandName(uint8_t b) {
  switch (b) {
    case 1:  return "433 MHz (HAM)";
    case 2:  return "868 MHz (ISM)";
    default: return "none";
  }
}

bool hasPosition(float lat, float lon) { return !(lat == 0.0f && lon == 0.0f); }

// Great-circle distance (km) and initial bearing (degrees) from a to b
void distBearing(float lat1, float lon1, float lat2, float lon2, float* km, float* deg) {
  const float R = 6371.0f, rad = (float)M_PI / 180.0f;
  float p1 = lat1 * rad, p2 = lat2 * rad, dp = (lat2 - lat1) * rad, dl = (lon2 - lon1) * rad;
  float a = sinf(dp / 2) * sinf(dp / 2) + cosf(p1) * cosf(p2) * sinf(dl / 2) * sinf(dl / 2);
  *km = 2 * R * atan2f(sqrtf(a), sqrtf(1 - a));
  float b = atan2f(sinf(dl) * cosf(p2), cosf(p1) * sinf(p2) - sinf(p1) * cosf(p2) * cosf(dl)) / rad;
  *deg = fmodf(b + 360.0f, 360.0f);
}

const char* compass(float deg) {
  static const char* const P[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
  return P[(int)((deg + 22.5f) / 45.0f) % 8];
}
}  // namespace

void UMD1LDisplay::drawWijkDetail(int y0, int y1) {
  const UMWijkEntry* e = _mesh ? _mesh->wijkDirectory().find(_wijkSel) : nullptr;
  char mac[18], v[64];
  umMacToString(_wijkSel, mac);

  button(12, y0 + 8, BACK_W, 36, "< Back", C_LINE, C_TEXT);
  gCanvas->setTextDatum(textdatum_t::middle_left);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->drawString((e && e->wijkName[0]) ? e->wijkName : "Wijk", BACK_W + 28, y0 + 26);

  if (!e || !e->valid) {
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString("This Wijk is no longer in the list", W / 2, y0 + 120);
    return;
  }

  int by = y1 - BTN_H - 8;
  int y = y0 + 56;
  auto item = [&](const char* k, const char* val, uint16_t color = C_TEXT) {
    if (y + ITEM_H > by - 4) return;               // the 112 banner leaves less room
    gCanvas->setTextDatum(textdatum_t::middle_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(k, 20, y + ITEM_H / 2);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(color);
    gCanvas->drawString(val, 140, y + ITEM_H / 2);
    y += ITEM_H;
  };

  item("Wijk MAC", mac);

  if (e->hops <= 1 || memcmp(e->nextHopMac, e->wijkMac, 6) == 0) {
    snprintf(v, sizeof v, "Direct (%u hop)", (unsigned)(e->hops ? e->hops : 1));
  } else {
    const UMWijkEntry* via = _mesh->wijkDirectory().find(e->nextHopMac);
    char hop[9];
    shortMac(e->nextHopMac, hop);
    snprintf(v, sizeof v, "via %s (%u hops)", (via && via->wijkName[0]) ? via->wijkName : hop, (unsigned)e->hops);
  }
  item("Route", v, e->hops <= 1 ? C_GREEN : C_ORANGE);

  snprintf(v, sizeof v, "%s, LoRa %s", roleName(e->role), bandName(e->loraBand));
  item("Role", v);

  if (e->rssi != 0) snprintf(v, sizeof v, "%d dBm", e->rssi);
  else snprintf(v, sizeof v, "-");
  item("Signal", v);

  snprintf(v, sizeof v, "%u", (unsigned)e->clientCount);
  item("Clients", v);

  float lat = e->latitude(), lon = e->longitude();
  if (hasPosition(lat, lon)) snprintf(v, sizeof v, "%.5f, %.5f", lat, lon);
  else snprintf(v, sizeof v, "not set");
  item("Position", v);

  float myLat = _config ? _config->data().latitude : 0, myLon = _config ? _config->data().longitude : 0;
  if (!hasPosition(lat, lon)) {
    snprintf(v, sizeof v, "-");
  } else if (!hasPosition(myLat, myLon)) {
    snprintf(v, sizeof v, "set this Wijk's position in Settings");
  } else {
    float km, deg;
    distBearing(myLat, myLon, lat, lon, &km, &deg);
    if (km < 1.0f) snprintf(v, sizeof v, "%d m %s (%d deg)", (int)(km * 1000 + 0.5f), compass(deg), (int)(deg + 0.5f));
    else snprintf(v, sizeof v, "%.1f km %s (%d deg)", km, compass(deg), (int)(deg + 0.5f));
  }
  item("Distance", v, C_ACCENT);

  snprintf(v, sizeof v, "%lu", (unsigned long)e->responseCount);
  item("Answers", v);

  ageText(millis() - e->lastSeenMs, v, sizeof v);
  strncat(v, " ago", sizeof v - strlen(v) - 1);
  item("Last seen", v);

  int bw = (W - 36) / 2;
  button(12, by, bw, BTN_H, "Chat to this Wijk", C_ACCENT);
  button(24 + bw, by, bw, BTN_H, "Discover", C_LINE, C_TEXT);
  if (noticeShown()) {
    gCanvas->setTextDatum(textdatum_t::middle_right);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(C_GREEN);
    gCanvas->drawString(_notice, W - 16, y0 + 26);
  }
}

void UMD1LDisplay::wijksTap(int x, int y) {
  int y1 = H - TABS_H;
  auto discover = [&]() {
    // as the web page's Discover / Refresh: ask the neighbour Wijks to answer
    bool ok = _mesh && _mesh->triggerWijkDiscovery();
    notice(ok ? "Discovery sent" : "Discovery failed");
  };

  if (_wijkOpen) {
    if (inside(x, y, 12, _y0 + 8, BACK_W, 36)) { _wijkOpen = false; return; }
    int by = y1 - BTN_H - 8, bw = (W - 36) / 2;
    if (inside(x, y, 24 + bw, by, bw, BTN_H)) { discover(); return; }
    if (inside(x, y, 12, by, bw, BTN_H)) {
      const UMWijkEntry* e = _mesh ? _mesh->wijkDirectory().find(_wijkSel) : nullptr;
      if (!e || !e->valid) return;
      // the same target as the picker's entry for this Wijk
      char m[9];
      shortMac(e->wijkMac, m);
      memset(&_target, 0, sizeof _target);
      memcpy(_target.wijk, e->wijkMac, 6);
      memset(_target.client, 0xFF, 6);
      snprintf(_target.label, sizeof _target.label, "Wijk %s (%s)", e->wijkName[0] ? e->wijkName : m, m);
      if (_chan == 1) _chan = 0;                    // not the 112 tab: that one goes to everybody
      openPage(PAGE_CHAT);
    }
    return;
  }

  if (inside(x, y, W - 12 - DISC_W, _y0 + 6, DISC_W, 38)) { discover(); return; }

  // a row: the same walk as drawWijksPage (invalid entries take no row)
  int top = _y0 + WLIST_TOP;
  if (y < top || !_mesh) return;
  int want = (y - top) / WROW_H, row = 0;
  const WijkDirectory& wd = _mesh->wijkDirectory();
  for (size_t i = 0; i < wd.count(); i++) {
    const UMWijkEntry* e = wd.at(i);
    if (!e || !e->valid) continue;
    if (top + (row + 1) * WROW_H > y1 - 8) return;   // below the last row that fits
    if (row == want) {
      memcpy(_wijkSel, e->wijkMac, 6);
      _wijkOpen = true;
      return;
    }
    row++;
  }
}

#endif
