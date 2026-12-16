// SenseCAP D1L screen: the Chat tab. One tab per channel (Public, 112, custom channels that are on), the
// messages of that channel, a "To" picker, the text field and the keyboard. 112 goes to all Wijks and always
// asks first: from the 112 tab, from the picker's 112 entry or by holding the red 112 button for 2 s.
#include "UMD1LDisplay.h"

#if defined(ESP32) && defined(UM_FEATURE_DISPLAY) && defined(UM_BOARD_SENSECAP_D1L)
#include "UMD1LUi.h"
#include "UniversalMesh.h"
#include "WijkDirectory.h"
#include "ClientDirectory.h"
#if defined(UM_FEATURE_WEBCONFIG)
  #include "UMWebConfig.h"
#endif

using namespace umd1lui;

namespace {
constexpr int CHAN_H = 44;          // channel tabs
constexpr int TO_ROW_H = 48;        // "To" row (keyboard closed)
constexpr int INPUT_H = 56;         // text field + Send
constexpr int PICK_ROW_H = 46;
constexpr int HOLD_W = 84;          // the red 112 button at the end of the "To" row
constexpr uint32_t HOLD_MS = 2000;
constexpr uint8_t SLOT_112 = 1;
}

// ---------------------------------------------------------------------------------------------------------
// Channels
// ---------------------------------------------------------------------------------------------------------

int UMD1LDisplay::channelSlots(uint8_t* slots, int max) const {
  int n = 0;
  for (int i = 0; i < UM_MAX_CHANNELS && n < max; i++) {
    if (i <= SLOT_112 || (_mesh && _mesh->channelAt(i).valid)) slots[n++] = (uint8_t)i;
  }
  return n;
}

const char* UMD1LDisplay::channelLabel(uint8_t slot) const {
  if (slot == 0) return "Public";
  if (slot == SLOT_112) return "112";
  return _mesh ? _mesh->channelAt(slot).channelName : "?";
}

static const char* channelName(const UniversalMesh* mesh, uint8_t slot) {
  if (slot == 0) return UM_CHANNEL_1_NAME;
  if (slot == SLOT_112) return UM_CHANNEL_112_NAME;
  return mesh ? mesh->channelAt(slot).channelName : UM_CHANNEL_1_NAME;
}

#if defined(UM_FEATURE_WEBCONFIG)
// Which tab a logged message belongs to
static uint8_t messageSlot(const UniversalMesh* mesh, const UMChatMessage* m) {
  if (m->emergency112 || strcmp(m->channelId, UM_CHANNEL_112_NAME) == 0) return SLOT_112;
  if (mesh) {
    for (int i = 2; i < UM_MAX_CHANNELS; i++) {
      const UMCryptoChannel& c = mesh->channelAt(i);
      if (c.valid && strcmp(c.channelName, m->channelId) == 0) return (uint8_t)i;
    }
  }
  return 0;
}
#endif

void UMD1LDisplay::checkNewChat() {
#if defined(UM_FEATURE_WEBCONFIG)
  if (!_chatLog || _chatLog->chatLastId() == _lastChatId) return;
  for (size_t i = 0; i < _chatLog->chatCount(); i++) {
    const UMChatMessage* m = _chatLog->chatAt(i);
    if (!m || m->id <= _lastChatId || m->outgoing) continue;
    uint8_t slot = messageSlot(_mesh, m);
    bool seen = _on && _page == PAGE_CHAT && _chan == slot && !_pickerOpen;
    if (!seen) _unreadMask |= (uint8_t)(1u << slot);
    wake();
  }
  _lastChatId = _chatLog->chatLastId();
  _uiVer++;
#endif
}

// ---------------------------------------------------------------------------------------------------------
// Targets ("To" picker)
// ---------------------------------------------------------------------------------------------------------

// This Wijk, each Wijk heard (all of it; not WTW repeaters: no users there, and they relay without being
// addressed), each client registered here, and 112 to all Wijks
int UMD1LDisplay::buildTargets(Target* out, int max) const {
  int n = 0;
  char mac[9];
  Target& local = out[n++];
  memset(&local, 0, sizeof local);
  memset(local.client, 0xFF, 6);
  snprintf(local.label, sizeof local.label, "This Wijk (local)");
  if (_mesh) {
    const WijkDirectory& wd = _mesh->wijkDirectory();
    for (size_t i = 0; i < wd.count() && n < max - 1; i++) {
      const UMWijkEntry* e = wd.at(i);
      if (!e || !e->valid || e->role == MESH_WTW_REPEATER) continue;
      Target& t = out[n++];
      memset(&t, 0, sizeof t);
      memcpy(t.wijk, e->wijkMac, 6);
      memset(t.client, 0xFF, 6);
      shortMac(e->wijkMac, mac);
      snprintf(t.label, sizeof t.label, "Wijk %s (%s)", e->wijkName[0] ? e->wijkName : mac, mac);
    }
    const ClientDirectory& cd = _mesh->clientDirectory();
    for (size_t i = 0; i < cd.count() && n < max - 1; i++) {
      const UMClientEntry* c = cd.at(i);
      if (!c || !c->valid) continue;
      Target& t = out[n++];
      memset(&t, 0, sizeof t);
      memcpy(t.client, c->clientMac, 6);
      shortMac(c->clientMac, mac);
      snprintf(t.label, sizeof t.label, "%s (%s) here", c->nodeName[0] ? c->nodeName : "Client", mac);
    }
  }
  Target& e = out[n++];
  memset(&e, 0xFF, sizeof e.wijk + sizeof e.client);
  snprintf(e.label, sizeof e.label, "112 EMERGENCY - all Wijks");
  e.emergency = true;
  return n;
}

void UMD1LDisplay::drawPicker(int y0, int y1) {
  gCanvas->fillRect(0, y0, W, y1 - y0, C_PAGE);
  gCanvas->setTextDatum(textdatum_t::top_left);
  gCanvas->setFont(&fonts::FreeSansBold12pt7b);
  gCanvas->setTextColor(C_TEXT);
  gCanvas->drawString("Send to", 24, y0 + 12);
  Target list[MAX_TARGETS];
  int n = buildTargets(list, MAX_TARGETS);
  int y = y0 + 44;
  for (int i = 0; i < n && y + PICK_ROW_H <= y1; i++, y += PICK_ROW_H) {
    bool sel = !list[i].emergency && memcmp(list[i].wijk, _target.wijk, 6) == 0 &&
               memcmp(list[i].client, _target.client, 6) == 0;
    uint16_t bg = list[i].emergency ? C_DARKRED : sel ? C_ACCENT : C_CARD;
    gCanvas->fillRoundRect(12, y + 3, W - 24, PICK_ROW_H - 6, 10, bg);
    gCanvas->setTextDatum(textdatum_t::middle_left);
    gCanvas->setFont(list[i].emergency ? &fonts::FreeSansBold12pt7b : &fonts::FreeSans12pt7b);
    gCanvas->setTextColor(list[i].emergency || sel ? C_WHITE : C_TEXT);
    gCanvas->drawString(list[i].label, 28, y + PICK_ROW_H / 2);
  }
}

// ---------------------------------------------------------------------------------------------------------
// Chat page
// ---------------------------------------------------------------------------------------------------------

void UMD1LDisplay::drawChannelTabs(int y) {
  uint8_t slots[UM_MAX_CHANNELS];
  int n = channelSlots(slots, UM_MAX_CHANNELS);
  int tw = (W - 16) / n;
  gCanvas->fillRect(0, y, W, CHAN_H, C_PAGE);
  for (int i = 0; i < n; i++) {
    uint8_t slot = slots[i];
    bool active = (slot == _chan), is112 = (slot == SLOT_112);
    int x = 8 + i * tw;
    uint16_t bg = active ? (is112 ? C_RED : C_ACCENT) : C_CARD;
    gCanvas->fillRoundRect(x + 3, y + 6, tw - 6, CHAN_H - 10, 14, bg);
    if (!active) gCanvas->drawRoundRect(x + 3, y + 6, tw - 6, CHAN_H - 10, 14, is112 ? C_RED : C_LINE);
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSansBold9pt7b);
    gCanvas->setTextColor(active ? C_WHITE : (is112 ? C_RED : C_TEXT));
    gCanvas->drawString(channelLabel(slot), x + tw / 2, y + CHAN_H / 2 + 1);
    if (_unreadMask & (1u << slot)) gCanvas->fillCircle(x + tw - 14, y + 12, 5, is112 ? C_RED : C_ACCENT);
  }
}

bool UMD1LDisplay::holdingOn112(uint32_t now, uint8_t* progress) const {
  if (!_touchDown || _holdFired || _swallowTouch || _page != PAGE_CHAT || _pickerOpen) return false;
  if (_edit != EDIT_NONE || _confirm != CONFIRM_NONE || _chan == SLOT_112) return false;
  int top = _y0 + CHAN_H;
  if (!inside(_touchX, _touchY, W - 12 - HOLD_W, top, HOLD_W, TO_ROW_H)) return false;
  int32_t d = (int32_t)(now - _touchDownMs);
  uint32_t held = d > 0 ? (uint32_t)d : 0;   // never wraps when the touch is newer than now
  *progress = (uint8_t)(held >= HOLD_MS ? 10 : held * 10 / HOLD_MS);
  return true;
}

void UMD1LDisplay::drawChatPage(int y0, int y1) {
  const int x0 = 12;
  bool typing = (_edit == EDIT_CHAT);
  bool is112 = (_chan == SLOT_112);
  drawChannelTabs(y0);
  int top = y0 + CHAN_H;
  int inputTop = typing ? KB_Y - INPUT_H : y1 - INPUT_H;
  int msgTop = typing ? top : top + TO_ROW_H;

  // "To" row
  if (!typing) {
    int cy = top + TO_ROW_H / 2;
    if (is112) {
      card(x0, top + 4, W - 2 * x0, TO_ROW_H - 8, C_DARKRED, C_RED);
      gCanvas->setTextDatum(textdatum_t::middle_left);
      gCanvas->setFont(&fonts::FreeSansBold12pt7b);
      gCanvas->setTextColor(C_WHITE);
      gCanvas->drawString("To EVERYONE - all Wijks", x0 + 14, cy);
    } else {
      int w = W - 2 * x0 - HOLD_W - 8;
      card(x0, top + 4, w, TO_ROW_H - 8);
      gCanvas->setTextDatum(textdatum_t::middle_left);
      gCanvas->setFont(&fonts::FreeSans9pt7b);
      gCanvas->setTextColor(C_SOFT);
      gCanvas->drawString("To", x0 + 12, cy);
      gCanvas->setClipRect(x0 + 40, top + 4, w - 52, TO_ROW_H - 8);
      gCanvas->setFont(&fonts::FreeSansBold9pt7b);
      gCanvas->setTextColor(C_TEXT);
      gCanvas->drawString(_target.label, x0 + 40, cy);
      gCanvas->clearClipRect();
      // the red 112 button: hold 2 s
      int bx = W - x0 - HOLD_W;
      uint8_t progress = 0;
      bool holding = holdingOn112(millis(), &progress);
      gCanvas->fillRoundRect(bx, top + 4, HOLD_W, TO_ROW_H - 8, 10, holding ? C_DARKRED : C_CARD);
      if (holding) gCanvas->fillRoundRect(bx, top + 4, HOLD_W * progress / 10, TO_ROW_H - 8, 10, C_RED);
      gCanvas->drawRoundRect(bx, top + 4, HOLD_W, TO_ROW_H - 8, 10, C_RED);
      gCanvas->setTextDatum(textdatum_t::middle_center);
      gCanvas->setFont(&fonts::FreeSansBold12pt7b);
      gCanvas->setTextColor(holding ? C_WHITE : C_RED);
      gCanvas->drawString("112", bx + HOLD_W / 2, cy - 6);
      gCanvas->setFont(&fonts::Font0);
      gCanvas->drawString("hold 2 s", bx + HOLD_W / 2, cy + 13);
    }
  }

  // Messages of this channel, newest at the bottom
  gCanvas->setClipRect(0, msgTop, W, inputTop - msgTop);
  int shown = 0;
#if defined(UM_FEATURE_WEBCONFIG)
  size_t count = _chatLog ? _chatLog->chatCount() : 0;
  int y = inputTop - 8;
  uint32_t nowSec = millis() / 1000UL;
  for (size_t k = count; k-- > 0 && y > msgTop;) {
    const UMChatMessage* m = _chatLog->chatAt(k);
    if (!m || messageSlot(_mesh, m) != _chan) continue;
    shown++;
    char lines[4][72];
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    int n = wrapText(m->text, 330, lines, 4);
    int textW = 0;
    for (int i = 0; i < n; i++) textW = max(textW, (int)gCanvas->textWidth(lines[i]));

    char meta[64], age[8], who[24];
    ageText((nowSec - m->uptimeSec) * 1000UL, age, sizeof age);
    if (m->outgoing) {
      snprintf(meta, sizeof meta, "you  -  %s", age);
    } else {
      // sender: the end of its MAC, and the name of its Wijk if known
      const char* sm = m->sender;
      size_t sl = strlen(sm);
      snprintf(who, sizeof who, "%s", sl > 8 ? sm + sl - 8 : sm);
      const char* wijkName = nullptr;
      uint8_t ow[6];
      if (_mesh && m->originWijk[0] && umParseMacString(m->originWijk, ow)) {
        const UMWijkEntry* e = _mesh->wijkDirectory().find(ow);
        if (e && e->wijkName[0]) wijkName = e->wijkName;
      }
      if (wijkName) snprintf(meta, sizeof meta, "%s  -  %s  -  %s", who, wijkName, age);
      else snprintf(meta, sizeof meta, "%s  -  %s", who, age);
    }
    gCanvas->setFont(&fonts::FreeSans9pt7b);
    textW = max(textW, (int)gCanvas->textWidth(meta));

    int bw = textW + 28, bh = 30 + n * 26;
    int bx = m->outgoing ? W - x0 - bw : x0;
    int by = y - bh;
    bool red = m->emergency112 || is112;
    uint16_t bg = red ? (m->outgoing ? C_RED : C_DARKRED) : m->outgoing ? C_ACCENT : C_CARD;
    gCanvas->fillRoundRect(bx, by, bw, bh, 12, bg);
    if (!m->outgoing) gCanvas->drawRoundRect(bx, by, bw, bh, 12, red ? C_RED : C_LINE);
    gCanvas->setTextDatum(textdatum_t::top_left);
    gCanvas->setTextColor(m->outgoing || red ? C_ONBLUE : C_SOFT);
    gCanvas->drawString(meta, bx + 14, by + 8);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(m->outgoing || red ? C_WHITE : C_TEXT);
    for (int i = 0; i < n; i++) gCanvas->drawString(lines[i], bx + 14, by + 30 + i * 26);
    y = by - 8;
  }
#endif
  if (shown == 0) {
    gCanvas->setTextDatum(textdatum_t::middle_center);
    gCanvas->setFont(&fonts::FreeSans12pt7b);
    gCanvas->setTextColor(C_SOFT);
    gCanvas->drawString(is112 ? "No 112 messages" : "No messages yet", W / 2, (msgTop + inputTop) / 2);
  }
  gCanvas->clearClipRect();

  // Text field + Send
  gCanvas->fillRect(0, inputTop, W, INPUT_H, C_CARD);
  gCanvas->drawFastHLine(0, inputTop, W, C_LINE);
  char placeholder[64];
  if (noticeShown()) snprintf(placeholder, sizeof placeholder, "%s", _notice);
  else if (typing) snprintf(placeholder, sizeof placeholder, "To %s", is112 ? "EVERYONE (112)" : _target.label);
  else snprintf(placeholder, sizeof placeholder, is112 ? "Type the 112 message" : "Type a message");
  drawField(x0, inputTop + 8, W - 2 * x0 - 100, INPUT_H - 16, _chatText, placeholder, typing);
  button(W - x0 - 88, inputTop + 8, 88, INPUT_H - 16, is112 ? "112" : "Send",
         _chatText[0] ? (is112 ? C_RED : C_ACCENT) : C_LINE);
}

void UMD1LDisplay::chatTap(int x, int y) {
  bool typing = (_edit == EDIT_CHAT);
  int y1 = H - TABS_H;

  if (_pickerOpen) {
    Target list[MAX_TARGETS];
    int n = buildTargets(list, MAX_TARGETS);
    int row = (y - (_y0 + 44)) / PICK_ROW_H;
    if (y >= _y0 + 44 && row >= 0 && row < n) {
      if (list[row].emergency) {
        _chan = SLOT_112;
        _unreadMask &= ~(1u << SLOT_112);
      } else {
        _target = list[row];
      }
    }
    _pickerOpen = false;                            // a tap anywhere else cancels
    return;
  }

  if (y >= _y0 && y < _y0 + CHAN_H) {               // channel tabs
    uint8_t slots[UM_MAX_CHANNELS];
    int n = channelSlots(slots, UM_MAX_CHANNELS);
    int i = (x - 8) * n / (W - 16);
    if (i >= 0 && i < n) {
      _chan = slots[i];
      _unreadMask &= ~(1u << _chan);
    }
    return;
  }

  int inputTop = typing ? KB_Y - INPUT_H : y1 - INPUT_H;
  if (y >= inputTop && y < inputTop + INPUT_H) {
    if (x >= W - 100) sendChat(false);              // Send
    else if (!typing) startEdit(EDIT_CHAT);         // the text field
    return;
  }
  if (typing) {                                     // a tap above the field closes the keyboard
    _edit = EDIT_NONE;
    return;
  }
  int top = _y0 + CHAN_H;
  if (y >= top && y < top + TO_ROW_H && _chan != SLOT_112) {
    if (x >= W - 12 - HOLD_W) notice("Hold 112 for 2 s");
    else _pickerOpen = true;
  }
}

void UMD1LDisplay::chatHold(int x, int y) {
  int top = _y0 + CHAN_H;
  if (_edit != EDIT_NONE || _chan == SLOT_112) return;
  if (!inside(x, y, W - 12 - HOLD_W, top, HOLD_W, TO_ROW_H)) return;
  _chan = SLOT_112;
  _unreadMask &= ~(1u << SLOT_112);
  if (_chatText[0]) {
    _confirm = CONFIRM_112;
  } else {
    startEdit(EDIT_CHAT);
    notice("Type the 112 message, then OK");
  }
}

void UMD1LDisplay::sendChat(bool confirmed) {
  if (!_chatText[0]) {
    if (_edit != EDIT_CHAT) startEdit(EDIT_CHAT);
    return;
  }
  bool emergency = (_chan == SLOT_112);
  if (emergency && !confirmed) {                    // 112 always asks first
    _confirm = CONFIRM_112;
    return;
  }
  uint8_t wijk[6], client[6];
  if (emergency) {
    memset(wijk, 0xFF, 6);
    memset(client, 0xFF, 6);
  } else {
    memcpy(wijk, _target.wijk, 6);
    memcpy(client, _target.client, 6);
  }
  bool ok = _chatSend ? _chatSend(channelName(_mesh, _chan), wijk, client, _chatText, emergency) : false;
  notice(ok ? (emergency ? "112 sent to all Wijks" : "Sent") : "Not sent");
  if (ok) {
    _chatText[0] = '\0';
    _edit = EDIT_NONE;
  }
}

#endif
