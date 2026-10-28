#include "wifi_link.h"
#include <ESPmDNS.h>
#include <lwip/sockets.h>

namespace net {

// A client that sends nothing this long is dropped (the bridge pings ~30 s).
#define CLIENT_IDLE_MS 150000UL

// a join that hasn't landed this long scans again (maybe another network is
// in range now: home -> the phone's hotspot)
#define JOIN_RETRY_MS 20000UL

static void keys(int i, char *ssidKey, char *passKey) {
  // slot 0 keeps the original key names, so a stored network survives updates
  snprintf(ssidKey, 8, i ? "wssid%d" : "wssid", i);
  snprintf(passKey, 8, i ? "wpass%d" : "wpass", i);
}

int WifiTransport::load(Net *nets) {
  int n = 0;
  for (int i = 0; i < WIFI_NETS; i++) {
    char ks[8], kp[8];
    keys(i, ks, kp);
    if (!store_.getStr(ks, nets[n].ssid, sizeof(nets[n].ssid)) || !nets[n].ssid[0])
      continue;
    if (!store_.getStr(kp, nets[n].pass, sizeof(nets[n].pass)))
      nets[n].pass[0] = 0; // open network
    n++;
  }
  return n;
}

void WifiTransport::save(const Net *nets, int n) {
  for (int i = 0; i < WIFI_NETS; i++) {
    char ks[8], kp[8];
    keys(i, ks, kp);
    if (i < n) {
      store_.putStr(ks, nets[i].ssid);
      store_.putStr(kp, nets[i].pass);
    } else {
      store_.remove(ks);
      store_.remove(kp);
    }
  }
}

void WifiTransport::begin() {
  Net nets[WIFI_NETS];
  if (load(nets))
    start(); // never configured: the radio stays off
}

void WifiTransport::configure(const char *ssid, const char *pass) {
  if (!ssid || !ssid[0] || strlen(ssid) > 32 || !pass || strlen(pass) > 64) {
    Serial.println("[wifi] rejected credentials (ssid 1-32, pass <= 64 chars)");
    return;
  }
  // the new one first; the same name again just takes the new password; the
  // oldest falls off past WIFI_NETS
  Net nets[WIFI_NETS + 1];
  int n = load(nets + 1);
  strlcpy(nets[0].ssid, ssid, sizeof(nets[0].ssid));
  strlcpy(nets[0].pass, pass, sizeof(nets[0].pass));
  int k = 1;
  for (int i = 1; i <= n; i++)
    if (strcmp(nets[i].ssid, ssid) != 0)
      nets[k++] = nets[i];
  save(nets, min(k, WIFI_NETS));
  stop();
  start();
}

void WifiTransport::off() {
  save(nullptr, 0);
  stop();
  Serial.println("[wifi] off, credentials forgotten");
}

void WifiTransport::start() {
  WiFi.persistent(false); // our NVS keys are the one copy of the credentials
  WiFi.setHostname(WIFI_HOSTNAME);
  WiFi.mode(WIFI_STA);    // modem sleep stays on (required next to BLE)
  WiFi.setAutoReconnect(true);
  WiFi.disconnect(false); // a scan can't run while a join is in flight
  WiFi.scanNetworks(true); // async: scanDone() picks the network
  scanning_ = true;
  joinAt_ = millis();
  setState(JOINING);
}

void WifiTransport::scanDone(int found) {
  Net nets[WIFI_NETS];
  int n = load(nets), best = -1, bestRssi = -1000;
  for (int i = 0; i < found; i++)
    for (int k = 0; k < n; k++)
      if (WiFi.SSID(i) == nets[k].ssid && WiFi.RSSI(i) > bestRssi) {
        best = k;
        bestRssi = WiFi.RSSI(i);
      }
  WiFi.scanDelete();
  scanning_ = false;
  joinAt_ = millis();
  if (!n)
    return;
  // none seen (a hidden network, or out of range): try the newest anyway
  const Net &pick = nets[best >= 0 ? best : 0];
  WiFi.begin(pick.ssid, pick.pass);
  Serial.printf("[wifi] joining '%s' (%d known, rssi %d)\n", pick.ssid, n,
                best >= 0 ? bestRssi : 0);
}

void WifiTransport::stop() {
  if (state_ == OFF)
    return;
  dropClients();
  if (state_ == ONLINE) {
    server_.end();
    otaServer_.end();
    MDNS.end();
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  setState(OFF);
}

void WifiTransport::setState(State st) {
  state_ = st;
  AppState &s = hub.state();
  s.wifi = st == ONLINE ? "up" : (st == JOINING ? "connecting" : "off");
  s.ip = st == ONLINE ? WiFi.localIP().toString() : String();
  s.ssid = st == ONLINE ? WiFi.SSID() : String();
  s.netSeq++;
  s.dirty = true;
  hub.sendInfo(nullptr); // attached hosts learn the new state / our address
}

void WifiTransport::dropClients() {
  for (int i = 0; i < MAX_CLIENTS; i++)
    if (clients_[i])
      clients_[i].stop();
  clientCount_ = 0;
  lastSeen_ = 0;
}

void WifiTransport::loop(uint32_t now) {
  if (state_ == OFF)
    return;
  if (scanning_) { // a scan for known networks is running
    int found = WiFi.scanComplete();
    if (found >= 0 || found == WIFI_SCAN_FAILED)
      scanDone(found < 0 ? 0 : found);
    return;
  }
  bool linked = WiFi.status() == WL_CONNECTED;
  if (!linked && state_ == JOINING && now - joinAt_ > JOIN_RETRY_MS) {
    start(); // not landing: scan again, another known network may be here
    return;
  }
  if (linked && state_ != ONLINE) {
    server_.begin();
    server_.setNoDelay(true);
    if (ota::available())
      otaServer_.begin();
    if (MDNS.begin(WIFI_HOSTNAME))
      MDNS.addService("claude-buddy", "tcp", WIFI_LINK_PORT);
    Serial.printf("[wifi] online at %s (%s.local:%d)\n",
                  WiFi.localIP().toString().c_str(), WIFI_HOSTNAME,
                  WIFI_LINK_PORT);
    setState(ONLINE);
  } else if (!linked && state_ == ONLINE) {
    dropClients(); // auto-reconnect keeps trying; serve again once back
    server_.end();
    otaServer_.end();
    MDNS.end();
    joinAt_ = now; // auto-reconnect gets JOIN_RETRY_MS before a fresh scan
    setState(JOINING);
  }
  if (state_ != ONLINE)
    return;

  WiFiClient update = otaServer_.available(); // the PC sending a new image
  if (update && ota::serve(update, hub.state().token, otaProgress_))
    hub.state().restartReq = true;

  WiFiClient fresh = server_.available(); // (ESP32 core: accept())
  if (fresh) {
    int slot = -1;
    for (int i = 0; i < MAX_CLIENTS && slot < 0; i++)
      if (!clients_[i])
        slot = i;
    if (slot < 0) {
      fresh.stop(); // full: the newcomer retries later
    } else {
      clients_[slot] = fresh;
      rx_[slot] = LineReader();
      clientAt_[slot] = now;
    }
  }

  int count = 0;
  for (int i = 0; i < MAX_CLIENTS; i++) {
    WiFiClient &c = clients_[i];
    // read what's buffered BEFORE the liveness check: a peer that sent "bye"
    // and closed still has that line waiting
    for (int budget = 1024; budget > 0 && c.available() > 0; budget--) {
      clientAt_[i] = now;
      if (rx_[i].feed(c.read()))
        submit(rx_[i].buf(), rx_[i].len(), SRC_WIFI);
    }
    if (!c)
      continue;
    if (now - clientAt_[i] > CLIENT_IDLE_MS) {
      c.stop();
      continue;
    }
    count++;
  }
  clientCount_ = count;
}

bool WifiTransport::up(uint32_t now) const {
  return state_ == ONLINE && clientCount_ > 0 && lastSeen_ != 0 &&
         now - lastSeen_ < STREAM_UP_MS;
}

void WifiTransport::send(const char *json) {
  char line[336]; // the info message is the longest (hub.cpp)
  int n = snprintf(line, sizeof(line), LINK_LINE_PREFIX "%s\n", json);
  if (n <= 0 || n >= (int)sizeof(line))
    return;
  // Never block the loop task on a peer: WiFiClient::write() retries a
  // non-writable socket for up to ~10 s (select() 1 s x 10), freezing touch
  // and rendering while e.g. a sleeping laptop stops ACKing. Send without
  // waiting; a client that can't take a whole line at once is stalled (and
  // a partial line is garbage anyway) -- drop it, its bridge reconnects.
  for (int i = 0; i < MAX_CLIENTS; i++) {
    if (!clients_[i])
      continue;
    int fd = clients_[i].fd();
    if (fd < 0 || lwip_send(fd, line, n, MSG_DONTWAIT) != n)
      clients_[i].stop();
  }
}

} // namespace net
