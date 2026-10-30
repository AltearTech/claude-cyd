#pragma once
#include "ui/widgets.h"

namespace screens {

// Connection setup, for when no PC answers (or from the agents page header):
// WiFi, set up on the CYD itself -- pick a network from the list, type its
// password on the touch keyboard -- (or the USB cable); then a "connected"
// screen. main.cpp drives the steps.
enum ConnStep : uint8_t {
  CONN_CHOOSE,
  CONN_WIFI_LIST,
  CONN_WIFI_PASS,
  CONN_WIFI_JOIN,
  CONN_DONE
};
struct ConnView {
  ConnStep step = CONN_CHOOSE;
  bool scanning = false;   // CONN_WIFI_LIST: the scan still runs
  int page = 0;            // CONN_WIFI_LIST: which screenful of networks
  String ssid, pass;       // the network picked, the password typed so far
  uint8_t kb = 0;          // keyboard: 0 lower case, 1 capitals (one letter), 2 symbols
  bool wifiFailed = false; // CONN_WIFI_JOIN: the network refused the CYD
};

// keyboard keys that aren't a character (connKeyAt returns these, a printable
// character, or 0 for a miss)
enum { KEY_SHIFT = 1, KEY_MODE, KEY_BACK, KEY_OK };

// full = the whole screen (a step change); else only what moves: the
// password field while typing
void renderConnect(const ConnView &v, bool full);
extern ui::Rect connWifiBtn, connBottomBtn, connMoreBtn, connBackBtn;
int connListRows();                              // networks per screenful
int connNetAt(const ConnView &v, int x, int y);  // the network tapped, -1 none
int connKeyAt(const ConnView &v, int x, int y);

// The whole screen while the PC writes an update over WiFi (net/ota.h):
// what ("firmware" / "personagem") and how far; pct < 0 = done (the next
// call starts over).
void renderUpdating(const char *what, int pct);

} // namespace screens
