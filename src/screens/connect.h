#pragma once
#include "ui/widgets.h"

namespace screens {

// Connection setup, for when no PC answers (or from the agents page header):
// WiFi, set up from the phone through a QR code (or the USB cable); then a
// "connected" screen. main.cpp drives the steps.
enum ConnStep : uint8_t {
  CONN_CHOOSE,
  CONN_WIFI_QR,
  CONN_WIFI_PHONE,
  CONN_DONE
};
struct ConnView {
  ConnStep step = CONN_CHOOSE;
  bool wifiFailed = false; // CONN_WIFI_PHONE: the network refused the CYD
};

// full = the whole screen (a step change); else only what moves
void renderConnect(const ConnView &v, bool full);
extern ui::Rect connWifiBtn, connBottomBtn;

// The whole screen while the PC writes an update over WiFi (net/ota.h):
// what ("firmware" / "personagem") and how far; pct < 0 = done (the next
// call starts over).
void renderUpdating(const char *what, int pct);

} // namespace screens
