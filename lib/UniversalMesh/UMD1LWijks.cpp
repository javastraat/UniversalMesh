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
constexpr int RELOAD_W = 52;   // the status page's reload button, right in the title row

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

// A status page read into numbers, for the gauge view. The repeater (examples/repeaters/p1_repeater.cpp,
// buildPage) and the Wijks (UniversalMesh::buildOwnPage) send it as text; anything else (an admin
// confirmation, a format we do not know) stays plain text.
struct PageInfo {
  bool repeater;
  uint32_t upSec;
  bool hasBat;
  unsigned mv, pct;
  unsigned long rx, tx, relayed;        // repeater: LoRa; Wijk: LoRa (when hasLora)
  bool hasLora;
  unsigned duty;
  unsigned clients, wijks;
  int repeaters;                        // -1: an older Wijk that sends "Wijks known" (repeaters counted in)
  unsigned long meshRx, meshTx;
  char role[24];
  bool hasExtra;                        // repeater: the "duty-drop ... v..." line; Wijk: the "boot ..." line (newer firmware)
  bool hasDutyDrop;                     // Wijk: "duty-drop N" (with LoRa, newer firmware)
  unsigned long dutyDrop, txFail;
  unsigned boots;
  unsigned long heapK;                  // Wijk: free heap in KB (0 = not sent)
  char version[20];
  int heardN;
  char heardName[6][20];
  int heardRssi[6];
};

static bool nextLine(const char*& p, char* out, size_t max) {
  if (!*p) return false;
  const char* nl = strchr(p, '\n');
  size_t len = nl ? (size_t)(nl - p) : strlen(p);
  size_t n = len < max - 1 ? len : max - 1;
  memcpy(out, p, n);
  out[n] = '\0';
  p += len;
  if (*p == '\n') p++;
  return true;
}

static uint32_t upFrom(unsigned long d, unsigned long h, unsigned long m) { return (uint32_t)((d * 24 + h) * 60 + m) * 60; }

static bool parsePage(const char* text, PageInfo& pi) {
  memset(&pi, 0, sizeof pi);
  pi.repeaters = -1;
  char l[UM_MAX_PAYLOAD_SIZE + 1];
  const char* p = text;
  unsigned long d, h, m;
  if (!nextLine(p, l, sizeof l)) return false;
  static const char RPT[] = " (WTW repeater)";
  size_t n1 = strlen(l), nr = sizeof RPT - 1;
  pi.repeater = n1 > nr && strcmp(l + n1 - nr, RPT) == 0;
  if (pi.repeater) {
    // up 0d 00:35, bat 4007 mV 85% | up 0d 00:35, no battery
    if (!nextLine(p, l, sizeof l) || sscanf(l, "up %lud %lu:%lu", &d, &h, &m) != 3) return false;
    pi.upSec = upFrom(d, h, m);
    const char* b = strstr(l, "bat ");
    pi.hasBat = b && sscanf(b, "bat %u mV %u%%", &pi.mv, &pi.pct) == 2;
    if (!nextLine(p, l, sizeof l) || sscanf(l, "rx %lu tx %lu relayed %lu", &pi.rx, &pi.tx, &pi.relayed) != 3) return false;
    if (!nextLine(p, l, sizeof l) || sscanf(l, "duty %u%%", &pi.duty) != 1) return false;
    pi.hasLora = true;
    snprintf(pi.role, sizeof pi.role, "WTW repeater");
    bool more = nextLine(p, l, sizeof l);
    // duty-drop 0 fail 0 boot 7 v2.0.0-beta.3 (newer repeaters; older ones go straight to "heard:")
    if (more && sscanf(l, "duty-drop %lu fail %lu boot %u v%19s", &pi.dutyDrop, &pi.txFail, &pi.boots, pi.version) >= 3) {
      pi.hasExtra = true;
      more = nextLine(p, l, sizeof l);
    }
    // heard: Wijk-3 -39, Wijk-D1L -51 | heard: none
    if (more && strncmp(l, "heard:", 6) == 0) {
      char* q = l + 6;
      while (*q && pi.heardN < 6) {
        char* comma = strchr(q, ',');
        if (comma) *comma = '\0';
        while (*q == ' ') q++;
        char* sp = strrchr(q, ' ');
        if (sp && sp != q && strcmp(q, "none") != 0) {
          *sp = '\0';
          snprintf(pi.heardName[pi.heardN], sizeof pi.heardName[0], "%s", q);
          pi.heardRssi[pi.heardN] = atoi(sp + 1);
          pi.heardN++;
        }
        if (!comma) break;
        q = comma + 1;
      }
    }
    return true;
  }
  // Wijk: WTW gateway, up 0d 00:11
  if (!nextLine(p, l, sizeof l)) return false;
  const char* up = strstr(l, ", up ");
  if (!up || sscanf(up, ", up %lud %lu:%lu", &d, &h, &m) != 3) return false;
  pi.upSec = upFrom(d, h, m);
  size_t rl = (size_t)(up - l) < sizeof pi.role - 1 ? (size_t)(up - l) : sizeof pi.role - 1;
  memcpy(pi.role, l, rl);
  pi.role[rl] = '\0';
  // clients 2, Wijks 1, repeaters 1 | clients 2, Wijks known 2 (older)
  if (!nextLine(p, l, sizeof l)) return false;
  unsigned r;
  if (sscanf(l, "clients %u, Wijks %u, repeaters %u", &pi.clients, &pi.wijks, &r) == 3) pi.repeaters = (int)r;
  else if (sscanf(l, "clients %u, Wijks known %u", &pi.clients, &pi.wijks) != 2) return false;
  if (!nextLine(p, l, sizeof l) || sscanf(l, "mesh rx %lu tx %lu", &pi.meshRx, &pi.meshTx) != 2) return false;
  // then, each optional: LoRa rx .. tx .. relayed .. / duty N% / duty-drop N / boot N heap Nk vX (or boot N vX)
  bool loraLine = false, dutyLine = false;
  while (nextLine(p, l, sizeof l)) {
    if (sscanf(l, "LoRa rx %lu tx %lu relayed %lu", &pi.rx, &pi.tx, &pi.relayed) == 3) loraLine = true;
    else if (sscanf(l, "duty-drop %lu", &pi.dutyDrop) == 1) pi.hasDutyDrop = true;
    else if (sscanf(l, "duty %u%%", &pi.duty) == 1) dutyLine = true;
    else if (sscanf(l, "boot %u heap %luk v%19s", &pi.boots, &pi.heapK, pi.version) == 3 ||
             sscanf(l, "boot %u v%19s", &pi.boots, pi.version) == 2) pi.hasExtra = true;
  }
  pi.hasLora = loraLine && dutyLine;
  return true;
}

static uint16_t dutyColour(unsigned pct) { return pct < 50 ? C_GREEN : pct < 80 ? C_ORANGE : C_RED; }

// The gauge view of a status page between y and yMax (the cards, no buttons)
static void drawPageInfo(const PageInfo& pi, int y, int yMax) {
  const bool extra = pi.repeater && pi.hasExtra;   // a repeater's second row of small tiles: the rows get lower
  const int gap = 8, x0 = 12, tw = (W - 2 * x0 - 2 * gap) / 3, sh = pi.repeater ? (extra ? 36 : 40) : 50;
  auto tx = [&](int col) { return x0 + col * (tw + gap); };
  char v[24], sub[24];
  // the top row takes what the small rows leave, up to 104
  int smallRows = pi.repeater ? (extra ? 2 : 1) : 3;
  int heardMin = pi.repeater ? 54 : 0;
  const int ghMax = extra ? 88 : pi.repeater ? 96 : 104;   // a repeater: room for the heard list
  int gh = yMax - y - smallRows * (sh + gap) - (heardMin ? heardMin + gap : 0);
  if (gh > ghMax) gh = ghMax;
  if (gh < 70) {                                   // the 112 banner: drop the heard list first
    heardMin = 0;
    gh = yMax - y - smallRows * (sh + gap);
    if (gh > 104) gh = 104;
  }

  // top row
  if (pi.repeater) {
    if (pi.hasBat) {
      snprintf(v, sizeof v, "%u%%", pi.pct);
      snprintf(sub, sizeof sub, "%.2f V", pi.mv / 1000.0f);
      gaugeCard(tx(0), y, tw, gh, "Battery", pi.pct / 100.0f, pi.pct >= 50 ? C_GREEN : pi.pct >= 20 ? C_ORANGE : C_RED, v, sub);
    } else {
      gaugeCard(tx(0), y, tw, gh, "Battery", 0, C_SOFT, "-", "no battery");
    }
  } else {
    snprintf(v, sizeof v, "%u", pi.clients);
    if (pi.version[0]) snprintf(sub, sizeof sub, "v%s", pi.version);   // the Wijk's firmware, in the room under it
    bigTile(tx(0), y, tw, gh, "Clients", v, pi.version[0] ? sub : nullptr);
  }
  if (pi.hasLora) {
    snprintf(v, sizeof v, "%u%%", pi.duty);
    gaugeCard(tx(1), y, tw, gh, "Duty", pi.duty / 100.0f, dutyColour(pi.duty), v, nullptr);
  } else {
    gaugeCard(tx(1), y, tw, gh, "Duty", 0, C_SOFT, "-", "no LoRa");
  }
  uptimeText(pi.upSec, v, sizeof v);
  uint32_t mins = pi.upSec / 60;                   // under it the exact uptime
  snprintf(sub, sizeof sub, "%lud %02lu:%02lu", (unsigned long)(mins / 1440), (unsigned long)(mins / 60 % 24),
           (unsigned long)(mins % 60));
  bigTile(tx(2), y, tw, gh, "Uptime", v, sub);
  if (!pi.repeater && pi.hasExtra) {               // a Wijk: boot count (#72) right on the title line
    char b[16];
    snprintf(b, sizeof b, "#%u", pi.boots);
    gCanvas->setTextDatum(textdatum_t::top_right);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(b, tx(2) + tw - 12, y + 8);
  }
  y += gh + gap;

  // counters keep growing: from 100000 on as 332k / 12M, so title and value fit one tile
  auto num = [](unsigned long n, char* out, size_t m) {
    if (n < 100000UL) snprintf(out, m, "%lu", n);
    else if (n < 10000000UL) snprintf(out, m, "%luk", n / 1000UL);
    else snprintf(out, m, "%luM", n / 1000000UL);
  };
  if (pi.repeater) {
    num(pi.rx, v, sizeof v);      smallTile(tx(0), y, tw, sh, "RX", v);
    num(pi.tx, v, sizeof v);      smallTile(tx(1), y, tw, sh, "TX", v);
    num(pi.relayed, v, sizeof v); smallTile(tx(2), y, tw, sh, "RLY", v);
    y += sh + gap;
    if (extra) {
      num(pi.dutyDrop, v, sizeof v); smallTile(tx(0), y, tw, sh, "Duty drop", v, pi.dutyDrop ? C_RED : C_TEXT);
      num(pi.txFail, v, sizeof v);   smallTile(tx(1), y, tw, sh, "TX fail", v, pi.txFail ? C_ORANGE : C_TEXT);
      num(pi.boots, v, sizeof v);    smallTile(tx(2), y, tw, sh, "Boots", v);
      y += sh + gap;
    }
    if (!heardMin) return;
    // the Wijks it hears directly: two columns, name + signal bars + dBm
    int hh = yMax - y;
    card(x0, y, W - 2 * x0, hh);
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString("Heard", x0 + 12, y + 6);
    if (pi.version[0]) {                           // the repeater's firmware
      snprintf(v, sizeof v, "v%s", pi.version);
      gCanvas->setTextDatum(textdatum_t::top_right);
      gCanvas->drawString(v, W - x0 - 12, y + 6);
      gCanvas->setTextDatum(textdatum_t::top_left);
    }
    if (!pi.heardN) {
      gCanvas->setTextDatum(textdatum_t::top_left);
      gCanvas->drawString("nothing directly", x0 + 80, y + 6);
      return;
    }
    const int rowH = extra ? 22 : 24, right = W - x0 - 12;
    int rows = (hh - 30) / rowH;
    if (rows < 1) rows = 1;
    for (int i = 0; i < pi.heardN && i < rows; i++) {
      int cy = y + 30 + i * rowH + rowH / 2;
      snprintf(v, sizeof v, "%d dBm", pi.heardRssi[i]);
      gCanvas->setTextDatum(textdatum_t::middle_right);
      gCanvas->setFont(&fonts::FreeSans9pt7b);
      gCanvas->setTextColor(rssiColour(pi.heardRssi[i]));
      gCanvas->drawString(v, right, cy);
      signalBars(right - gCanvas->textWidth(v) - 8 - 16, cy + 7, pi.heardRssi[i]);
      gCanvas->setTextDatum(textdatum_t::middle_left);
      gCanvas->setFont(&fonts::FreeSansBold9pt7b);
      gCanvas->setTextColor(C_TEXT);
      gCanvas->drawString(pi.heardName[i], x0 + 12, cy);
    }
    if (pi.heardN > rows) {
      snprintf(v, sizeof v, "+%d more", pi.heardN - rows);
      gCanvas->setTextDatum(textdatum_t::top_left);
      gCanvas->setFont(&fonts::FreeSans9pt7b);
      gCanvas->setTextColor(C_SOFT);
      gCanvas->drawString(v, x0 + 70, y + 6);
    }
    return;
  }

  // Wijk: Wijks / Repeaters / RLY, M-RX / M-TX / Heap (mesh), L-RX / L-TX / Duty drop (LoRa)
  // ("-" for what an older Wijk or one without LoRa does not send)
  auto dash = [&](int col, const char* title) { smallTile(tx(col), y, tw, sh, title, "-", C_SOFT); };
  num(pi.wijks, v, sizeof v);
  smallTile(tx(0), y, tw, sh, pi.repeaters < 0 ? "Known" : "Wijks", v);
  if (pi.repeaters < 0) dash(1, "Repeaters");
  else { num((unsigned long)pi.repeaters, v, sizeof v); smallTile(tx(1), y, tw, sh, "Repeaters", v); }
  if (pi.hasLora) { num(pi.relayed, v, sizeof v); smallTile(tx(2), y, tw, sh, "RLY", v); }
  else dash(2, "RLY");
  y += sh + gap;
  num(pi.meshRx, v, sizeof v); smallTile(tx(0), y, tw, sh, "M-RX", v);
  num(pi.meshTx, v, sizeof v); smallTile(tx(1), y, tw, sh, "M-TX", v);
  if (pi.heapK) {
    snprintf(v, sizeof v, "%luk", pi.heapK);
    smallTile(tx(2), y, tw, sh, "Heap", v, pi.heapK < 40 ? C_ORANGE : C_TEXT);
  } else dash(2, "Heap");
  y += sh + gap;
  if (pi.hasLora) {
    num(pi.rx, v, sizeof v); smallTile(tx(0), y, tw, sh, "L-RX", v);
    num(pi.tx, v, sizeof v); smallTile(tx(1), y, tw, sh, "L-TX", v);
  } else {
    dash(0, "L-RX");
    dash(1, "L-TX");
  }
  if (pi.hasLora && pi.hasDutyDrop) {
    num(pi.dutyDrop, v, sizeof v);
    smallTile(tx(2), y, tw, sh, "Duty drop", v, pi.dutyDrop ? C_RED : C_TEXT);
  } else dash(2, "Duty drop");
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
    // title row: < Back, name (+ repeater icon), the answer's age and a reload button on the right;
    // tiles down to the tabs (Chat to this Wijk is on the detail page, one "< Back" away)
    int bottom = y1 - 8;                           // no buttons: Chat is on the detail page
    uint32_t age = 0;
    const char* page = _mesh ? _mesh->wijkPage(_wijkSel, &age) : nullptr;
    uint32_t sinceAsk = millis() - _pageAskMs;
    bool fresh = page && _pageAskMs && age <= sinceAsk;   // arrived after the last ask
    bool waiting = _pageAskMs && !fresh && sinceAsk < 20000;
    char status[24];
    uint16_t sc = C_SOFT;
    if (waiting) { snprintf(status, sizeof status, _adminOp ? "waiting..." : "asking..."); sc = C_ACCENT; }
    else if (_adminOp && !fresh) { snprintf(status, sizeof status, "no reply"); sc = C_ORANGE; }
    else if (!page) { snprintf(status, sizeof status, "no answer"); sc = C_ORANGE; }
    else {
      ageText(age, status, sizeof status);
      strncat(status, " ago", sizeof status - strlen(status) - 1);
      if (_pageAskMs && !fresh) sc = C_ORANGE;     // asked again, no new answer: this one is older
    }
    int rx = W - 12 - RELOAD_W;
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    int sx = rx - 10 - gCanvas->textWidth(status) - 8;   // where the age text starts (less a gap)
    gCanvas->setFont(&fonts::FreeSansBold12pt7b);
    int nameEnd = BACK_W + 28 + gCanvas->textWidth(title) + (rpt ? 30 : 0);
    if (nameEnd > sx) {                            // a long name: cut it off with "..."
      gCanvas->fillRect(sx - 30, y0 + 6, rx - sx + 30, 40, C_PAGE);
      gCanvas->setTextDatum(textdatum_t::middle_right);
      gCanvas->setTextColor(C_SOFT);
      gCanvas->drawString("...", sx - 2, y0 + 26);
    }
    reloadButton(rx, y0 + 8, RELOAD_W, 36, waiting);
    gCanvas->setTextDatum(textdatum_t::middle_right);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(sc);
    gCanvas->drawString(status, rx - 10, y0 + 26);

    PageInfo pi;
    bool parsed = page && parsePage(page, pi);
    if (parsed) {
      drawPageInfo(pi, y0 + 52, bottom);
    } else {
      card(12, y0 + 52, W - 24, bottom - y0 - 52);
      if (page) {
        drawPageText(page, y0 + 62, bottom - 8);
      } else {
        gCanvas->setTextDatum(textdatum_t::middle_center);
        gCanvas->setFont(&fonts::FreeSans12pt7b);
        gCanvas->setTextColor(waiting ? C_ACCENT : C_SOFT);
        gCanvas->drawString(waiting ? (_adminOp ? "Sent, waiting for confirmation..." : "Asking over LoRa...")
                                    : "No answer: out of range?", W / 2, (y0 + 52 + bottom) / 2);
      }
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
    bool askTap = _wijkPageView ? inside(x, y, W - 12 - RELOAD_W - 8, _y0, RELOAD_W + 20, 52)        // reload
                                : (inside(x, y, 24 + bw, by, bw, BTN_H) || (selRpt && inside(x, y, 12, by, W - 24, BTN_H)));
    if (askTap) {                                   // Status / reload
      if (_wijkPageView && _pageAskMs && millis() - _pageAskMs < 20000) return;   // still waiting
      _adminOp = 0;
      bool ok = _mesh && _mesh->requestWijkPage(_wijkSel);
      _wijkPageView = true;
      _pageAskMs = ok ? millis() : 0;
      if (!ok) notice("Could not send");
      return;
    }
    if (_wijkPageView) return;                      // the status page has no other buttons
    if (inside(x, y, 12, by, bw, BTN_H)) {          // Chat to this Wijk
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
