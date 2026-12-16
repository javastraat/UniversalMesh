// SenseCAP D1L screen: the Wijks tab's taps and the detail page of one Wijk. Tapping a row opens it: the full
// Wijk MAC, the route (direct or via which Wijk), role and LoRa band, signal, clients, position, distance and
// direction from this Wijk, discovery answers and last seen, with "Chat to this Wijk" and "Status". Status asks that
// Wijk for its status page over LoRa (UniversalMesh::requestWijkPage) and shows the answer when it arrives.
// A WTW repeater also gets "Reboot" and "DFU": after the confirm screen a signed admin command goes out
// (UniversalMesh::sendWijkAdmin, needs the admin key from the web Config) and the page view shows the repeater's
// confirmation ("... accepted"), which comes back as a status page.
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
constexpr int ADM_H = 40;      // the repeater's Reboot / DFU row
constexpr int RPT_ITEM_H = 24; // lines a bit closer on a repeater's page, to make room for that row

const char* roleName(uint8_t r) {
  switch (r) {
    case 0:  return "Client";
    case 1:  return "Coordinator";
    case 2:  return "WTW gateway";
    case 3:  return "WTW repeater";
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

// The status page of _wijkSel: the last answer (if any) and whether an ask is still open
static void drawPageText(const char* text, int y, int yMax) {
  gCanvas->setTextDatum(textdatum_t::top_left);
  gCanvas->setFont(&fonts::FreeSans9pt7b);
  gCanvas->setTextColor(C_TEXT);
  char line[UM_MAX_PAYLOAD_SIZE + 1], wrapped[4][72];
  const char* p = text;
  while (*p && y + 22 <= yMax) {
    const char* nl = strchr(p, '\n');
    size_t len = nl ? (size_t)(nl - p) : strlen(p);
    if (len > UM_MAX_PAYLOAD_SIZE) len = UM_MAX_PAYLOAD_SIZE;
    memcpy(line, p, len);
    line[len] = '\0';
    int n = len ? wrapText(line, W - 48, wrapped, 4) : 0;
    for (int i = 0; i < n && y + 22 <= yMax; i++, y += 22) gCanvas->drawString(wrapped[i], 24, y);
    if (!n) y += 10;   // an empty line: a small gap
    p += len;
    if (*p == '\n') p++;
  }
}

void UMD1LDisplay::drawWijkDetail(int y0, int y1) {
  const UMWijkEntry* e = _mesh ? _mesh->wijkDirectory().find(_wijkSel) : nullptr;
  char mac[18], v[64];
  umMacToString(_wijkSel, mac);

  button(12, y0 + 8, BACK_W, 36, "< Back", C_LINE, C_TEXT);
  gCanvas->setTextDatum(textdatum_t::middle_left);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(C_TEXT);
  const char* title = (e && e->wijkName[0]) ? e->wijkName : "Wijk";
  gCanvas->drawString(title, BACK_W + 28, y0 + 26);
  bool rpt = e && e->valid && e->role == MESH_WTW_REPEATER;   // no chat to a repeater: nobody reads it there
  if (rpt) repeaterIcon(BACK_W + 28 + gCanvas->textWidth(title) + 8, y0 + 17, C_ACCENT);

  if (_wijkPageView) {
    int by = y1 - BTN_H - 8, bw = (W - 36) / 2;
    uint32_t age = 0;
    const char* page = _mesh ? _mesh->wijkPage(_wijkSel, &age) : nullptr;
    uint32_t sinceAsk = millis() - _pageAskMs;
    bool fresh = page && _pageAskMs && age <= sinceAsk;   // arrived after the last ask
    bool waiting = _pageAskMs && !fresh && sinceAsk < 20000;
    card(12, y0 + 52, W - 24, by - y0 - 60);
    if (page) drawPageText(page, y0 + 62, by - 34);
    char status[48];
    if (waiting) snprintf(status, sizeof status, _adminOp ? "Sent, waiting for confirmation..." : "Asking over LoRa...");
    else if (_adminOp && !fresh) snprintf(status, sizeof status, "No confirmation: out of range?");
    else if (!page) snprintf(status, sizeof status, "No answer: out of range?");
    else {
      char a[16];
      ageText(age, a, sizeof a);
      snprintf(status, sizeof status, "%s%s ago", fresh || !_pageAskMs ? "Received " : "No new answer; page from ", a);
    }
    gCanvas->setTextDatum(textdatum_t::middle_left);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(waiting ? C_ACCENT : (page ? C_SOFT : C_ORANGE));
    gCanvas->drawString(status, 24, page ? by - 20 : y0 + 120);
    if (rpt) {
      button(12, by, W - 24, BTN_H, waiting ? "..." : "Ask again", C_LINE, C_TEXT);
    } else {
      button(12, by, bw, BTN_H, "Chat to this Wijk", C_ACCENT);
      button(24 + bw, by, bw, BTN_H, waiting ? "..." : "Ask again", C_LINE, C_TEXT);
    }
    return;
  }

  if (!e || !e->valid) {
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString("This Wijk is no longer in the list", W / 2, y0 + 120);
    return;
  }

  int by = y1 - BTN_H - 8;
  int ay = by - ADM_H - 8;                         // the repeater's admin row, above Chat / Page
  int ih = rpt ? RPT_ITEM_H : ITEM_H;
  int y = y0 + 56;
  auto item = [&](const char* k, const char* val, uint16_t color = C_TEXT) {
    if (y + ih > (rpt ? ay : by) - 4) return;      // the 112 banner leaves less room
    gCanvas->setTextDatum(textdatum_t::middle_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(k, 20, y + ih / 2);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(color);
    gCanvas->drawString(val, 140, y + ih / 2);
    y += ih;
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

  if (!rpt) {                                       // a repeater has no clients
    snprintf(v, sizeof v, "%u", (unsigned)e->clientCount);
    item("Clients", v);
  }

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

  if (!rpt) {
    snprintf(v, sizeof v, "%lu", (unsigned long)e->responseCount);
    item("Answers", v);
  }

  ageText(millis() - e->lastSeenMs, v, sizeof v);
  strncat(v, " ago", sizeof v - strlen(v) - 1);
  item("Last seen", v);

  int bw = (W - 36) / 2;
  if (rpt) {
    button(12, by, W - 24, BTN_H, "Status", C_LINE, C_TEXT);
  } else {
    button(12, by, bw, BTN_H, "Chat to this Wijk", C_ACCENT);
    button(24 + bw, by, bw, BTN_H, "Status", C_LINE, C_TEXT);
  }
  if (rpt) {
    bool key = _mesh && _mesh->hasAdminKey();
    button(12, ay, bw, ADM_H, "Reboot", C_LINE, key ? C_TEXT : C_SOFT);
    button(24 + bw, ay, bw, ADM_H, "DFU (Bluetooth)", C_LINE, key ? C_ORANGE : C_SOFT);
  }
  if (noticeShown()) {
    gCanvas->setTextDatum(textdatum_t::middle_right);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(C_GREEN);
    gCanvas->drawString(_notice, W - 16, y0 + 26);
  }
}

void UMD1LDisplay::sendRepeaterAdmin(uint8_t op) {
  if (!_mesh) return;
  UniversalMesh::AdminSendResult r = _mesh->sendWijkAdmin(_wijkSel, op);
  if (r != UniversalMesh::ADMIN_SENT) {
    notice(r == UniversalMesh::ADMIN_NO_KEY    ? "No admin key (web Config)"
           : r == UniversalMesh::ADMIN_NO_TIME ? "Clock not set yet (NTP)"
                                               : "Not sent (duty cycle?)");
    return;
  }
  _adminOp = op;                                   // the confirmation comes back as a status page
  _wijkPageView = true;
  _pageAskMs = millis();
}

void UMD1LDisplay::wijksTap(int x, int y) {
  int y1 = H - TABS_H;
  auto discover = [&]() {
    // as the web page's Discover / Refresh: ask the neighbour Wijks to answer
    bool ok = _mesh && _mesh->triggerWijkDiscovery();
    notice(ok ? "Discovery sent" : "Discovery failed");
  };

  if (_wijkOpen) {
    if (inside(x, y, 12, _y0 + 8, BACK_W, 36)) {
      if (_wijkPageView) _wijkPageView = false;
      else _wijkOpen = false;
      _adminOp = 0;
      return;
    }
    int by = y1 - BTN_H - 8, bw = (W - 36) / 2;
    const UMWijkEntry* sel = _mesh ? _mesh->wijkDirectory().find(_wijkSel) : nullptr;
    int ay = by - ADM_H - 8;
    if (!_wijkPageView && sel && sel->valid && sel->role == MESH_WTW_REPEATER &&
        (inside(x, y, 12, ay, bw, ADM_H) || inside(x, y, 24 + bw, ay, bw, ADM_H))) {
      if (!_mesh->hasAdminKey()) {
        notice("Set the admin key (web)");
        return;
      }
      _confirm = inside(x, y, 12, ay, bw, ADM_H) ? CONFIRM_RPT_REBOOT : CONFIRM_RPT_DFU;
      return;
    }
    bool selRpt = sel && sel->valid && sel->role == MESH_WTW_REPEATER;
    if (inside(x, y, 24 + bw, by, bw, BTN_H) || (selRpt && inside(x, y, 12, by, W - 24, BTN_H))) {   // Status / Ask again
      if (_wijkPageView && _pageAskMs && millis() - _pageAskMs < 20000) return;   // still waiting
      _adminOp = 0;
      bool ok = _mesh && _mesh->requestWijkPage(_wijkSel);
      _wijkPageView = true;
      _pageAskMs = ok ? millis() : 0;
      if (!ok) notice("Could not send");
      return;
    }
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
      _wijkPageView = false;
      _pageAskMs = 0;
      _adminOp = 0;
      return;
    }
    row++;
  }
}

#endif
