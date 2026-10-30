#pragma once
#include <Arduino.h>

namespace net {
namespace wifisetup {

// On-device WiFi setup: the CYD lists the networks around it on its own
// screen and the password is typed on the touch keyboard (screens/connect).
// The pick goes to the WiFi transport's configure() -- the same thing the
// USB "wifi" command does. This module only runs the scan.
struct Net {
  String ssid;
  int rssi;
  bool open; // no password
};

void scan();     // start a scan in the background (parks a retrying join)
bool scanning(); // poll every loop: true while it runs, then nets() are fresh
int count();
const Net &net(int i); // strongest first
void end();      // the radio back to what the WiFi transport had
bool active();

} // namespace wifisetup
} // namespace net
