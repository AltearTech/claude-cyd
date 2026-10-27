#pragma once
#include <Arduino.h>

namespace net {
namespace wifisetup {

// Phone-based WiFi setup. The CYD opens its own network (Claude-CYD-XXXX,
// WPA2, a fresh password each time); the phone joins it from a QR code and a
// captive page lists the networks around. The one picked, with its password,
// goes to `onCreds` -- the WiFi transport's configure(), the same thing the
// USB "wifi" command does -- which drops this network and joins that one.
bool begin(void (*onCreds)(const char *ssid, const char *pass));
void loop(); // serve DNS / HTTP and hand over a submitted network; every loop
void end();  // close the setup network (cancel)
bool active();

const char *apName();
const char *apPass();
String qrPayload(); // "WIFI:T:WPA;S:<name>;P:<pass>;;"
bool phoneJoined();
const String &chosen(); // the network the phone sent ("" = none yet)

} // namespace wifisetup
} // namespace net
