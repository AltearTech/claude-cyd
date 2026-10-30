#include "wifi_setup.h"
#include "hub.h"
#include <WiFi.h>

namespace net {
namespace wifisetup {

static const int MAX_NETS = 24;
static Net g_nets[MAX_NETS];
static int g_count = 0;
static bool g_active = false, g_scanning = false;

void scan() {
  if (!g_active) {
    g_active = true;
    if (WiFi.getMode() == WIFI_OFF)
      WiFi.mode(WIFI_STA);
    // a station still retrying a saved network hops channels and the scan
    // comes back empty: park it while the list is up (end() resumes it)
    if (WiFi.status() != WL_CONNECTED) {
      WiFi.setAutoReconnect(false);
      WiFi.disconnect(false);
    }
  }
  WiFi.scanDelete();
  g_scanning = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING; // ~2 s
}

bool scanning() {
  if (!g_scanning)
    return false;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING)
    return true;
  g_scanning = false;
  g_count = 0;
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (!s.length())
      continue; // hidden network: no name to show
    int rssi = WiFi.RSSI(i), at = -1;
    for (int j = 0; j < g_count && at < 0; j++)
      if (g_nets[j].ssid == s)
        at = j; // the same network from several access points
    if (at >= 0) {
      if (rssi <= g_nets[at].rssi)
        continue;
      for (int j = at; j < g_count - 1; j++) // re-placed below by its new rssi
        g_nets[j] = g_nets[j + 1];
      g_count--;
    }
    if (g_count == MAX_NETS && rssi <= g_nets[g_count - 1].rssi)
      continue;
    int k = g_count < MAX_NETS ? g_count++ : g_count - 1;
    for (; k > 0 && g_nets[k - 1].rssi < rssi; k--) // strongest first
      g_nets[k] = g_nets[k - 1];
    g_nets[k] = {s, rssi, WiFi.encryptionType(i) == WIFI_AUTH_OPEN};
  }
  WiFi.scanDelete();
  return false;
}

int count() { return g_count; }
const Net &net(int i) { return g_nets[i]; }
bool active() { return g_active; }

void end() {
  if (!g_active)
    return;
  g_active = g_scanning = false;
  WiFi.scanDelete();
  // back to what the WiFi transport had before, its saved network resumed
  if (hub.state().wifi == "off") {
    WiFi.mode(WIFI_OFF);
  } else {
    WiFi.setAutoReconnect(true);
    if (WiFi.status() != WL_CONNECTED)
      WiFi.reconnect();
  }
}

} // namespace wifisetup
} // namespace net
