#include "wifi_setup.h"
#include "hub.h"
#include <DNSServer.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>

namespace net {
namespace wifisetup {

static DNSServer *g_dns = nullptr;
static WebServer *g_web = nullptr;
static void (*g_onCreds)(const char *, const char *) = nullptr;
static char g_name[20], g_pass[9];
static String g_chosen, g_pendSsid, g_pendPass, g_options;
static uint32_t g_pendAt = 0; // millis() a network was submitted; 0 = none

static String esc(const String &s) {
  String o;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') o += "&amp;";
    else if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '"') o += "&quot;";
    else o += c;
  }
  return o;
}

static const char PAGE_HEAD[] PROGMEM =
    "<!doctype html><html lang=\"pt-BR\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>Claude CYD</title><style>"
    "body{margin:0;background:#000;color:#f5f5f5;font:18px/1.4 system-ui,sans-serif}"
    "main{max-width:420px;margin:0 auto;padding:24px}"
    "h1{color:#e67541;font-size:22px;margin:0 0 6px}p{color:#9a9a9a;margin:0 0 16px}"
    "label{display:block;margin:16px 0 6px}"
    "select,input{width:100%;box-sizing:border-box;font:inherit;padding:12px;"
    "border-radius:8px;border:1px solid #666;background:#0d0d0d;color:#f5f5f5}"
    "button{margin-top:24px;width:100%;padding:14px;border:0;border-radius:8px;"
    "background:#e67541;color:#000;font:inherit;font-weight:700}"
    ".e{color:#ff6b6b}</style></head><body><main><h1>Claude CYD</h1>";

static void sendForm(const char *err) {
  String b = FPSTR(PAGE_HEAD);
  b += "<p>Escolha a rede WiFi de casa. A CYD vai se ligar a ela e o PC a "
       "encontra pela rede.</p>";
  if (err)
    b += String("<p class=\"e\">") + err + "</p>";
  b += "<form method=\"post\" action=\"/save\"><label for=\"s\">Rede</label>"
       "<select id=\"s\" name=\"s\">";
  b += g_options;
  b += "<option value=\"\">outra (digite abaixo)</option></select>"
       "<label for=\"o\">Outra rede</label><input id=\"o\" name=\"o\" "
       "autocomplete=\"off\" placeholder=\"nome da rede\">"
       "<label for=\"p\">Senha</label><input id=\"p\" name=\"p\" "
       "type=\"password\" autocomplete=\"off\">"
       "<button type=\"submit\">Conectar</button></form></main></body></html>";
  g_web->send(200, "text/html; charset=utf-8", b);
}

static void handleSave() {
  String ssid = g_web->arg("o");
  ssid.trim();
  if (!ssid.length())
    ssid = g_web->arg("s");
  String pass = g_web->arg("p");
  if (!ssid.length() || ssid.length() > 32 || pass.length() > 64) {
    sendForm("Escolha uma rede (até 32 letras) e uma senha de até 64.");
    return;
  }
  String b = FPSTR(PAGE_HEAD);
  b += "<p>A CYD está se ligando a <b>" + esc(ssid) +
       "</b>. Confira a tela dela. Seu celular já pode voltar à rede de "
       "sempre.</p></main></body></html>";
  g_web->send(200, "text/html; charset=utf-8", b);
  g_pendSsid = ssid;
  g_pendPass = pass;
  g_pendAt = millis() ? millis() : 1; // handed over in loop(), after the reply
}

// Every other address (the phones' "is there internet?" probes included)
// goes to the form: that is what makes the page pop up on its own.
static void handleRedirect() {
  g_web->sendHeader("Location", "http://192.168.4.1/", true);
  g_web->send(302, "text/plain", "");
}

static void scan() {
  int n = WiFi.scanNetworks(); // ~2 s, once, before the phone shows up
  g_options = "";
  for (int i = 0; i < n && i < 20; i++) {
    String s = esc(WiFi.SSID(i));
    if (s.length() && g_options.indexOf(">" + s + "<") < 0)
      g_options += "<option>" + s + "</option>";
  }
  WiFi.scanDelete();
}

static void teardown() {
  if (g_web) {
    g_web->stop();
    delete g_web;
    g_web = nullptr;
  }
  if (g_dns) {
    g_dns->stop();
    delete g_dns;
    g_dns = nullptr;
  }
  WiFi.softAPdisconnect(true);
}

bool begin(void (*onCreds)(const char *, const char *)) {
  end();
  g_onCreds = onCreds;
  g_chosen = "";
  uint64_t mac = ESP.getEfuseMac();
  snprintf(g_name, sizeof(g_name), "Claude-CYD-%02X%02X",
           (unsigned)((mac >> 32) & 0xFF), (unsigned)((mac >> 40) & 0xFF));
  static const char ABC[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"; // no 0/O, 1/I
  for (int i = 0; i < 8; i++)
    g_pass[i] = ABC[esp_random() % 32];
  g_pass[8] = 0;
  WiFi.mode(WIFI_AP_STA);
  // a station still retrying a saved network hops channels and the phone
  // can't join this AP: park it while the portal is up (end() resumes it)
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false);
  WiFi.setSleep(false); // modem sleep delays the AP's beacons and handshakes
  scan();
  if (!WiFi.softAP(g_name, g_pass, 6)) {
    end();
    return false;
  }
  g_dns = new DNSServer();
  g_dns->start(53, "*", WiFi.softAPIP());
  g_web = new WebServer(80);
  g_web->on("/", HTTP_GET, [] { sendForm(nullptr); });
  g_web->on("/save", HTTP_POST, handleSave);
  g_web->onNotFound(handleRedirect);
  g_web->begin();
  Serial.printf("[wifi-setup] %s up at %s\n", g_name,
                WiFi.softAPIP().toString().c_str());
  return true;
}

void loop() {
  if (!g_web)
    return;
  g_dns->processNextRequest();
  g_web->handleClient();
  // give the phone its "connecting" page before this network goes away
  if (g_pendAt && millis() - g_pendAt > 1500) {
    g_pendAt = 0;
    g_chosen = g_pendSsid;
    teardown();
    if (g_onCreds)
      g_onCreds(g_pendSsid.c_str(), g_pendPass.c_str());
    g_pendPass = "";
  }
}

void end() {
  bool was = g_web != nullptr || WiFi.getMode() == WIFI_AP_STA;
  teardown();
  g_pendAt = 0;
  if (!was)
    return;
  // back to what the WiFi transport had before, its saved network resumed
  if (hub.state().wifi == "off") {
    WiFi.mode(WIFI_OFF);
  } else {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(true);
    WiFi.setAutoReconnect(true);
    WiFi.reconnect();
  }
}

bool active() { return g_web != nullptr; }
const char *apName() { return g_name; }
const char *apPass() { return g_pass; }
String qrPayload() {
  return String("WIFI:T:WPA;S:") + g_name + ";P:" + g_pass + ";;";
}
bool phoneJoined() { return g_web && WiFi.softAPgetStationNum() > 0; }
const String &chosen() { return g_chosen; }

} // namespace wifisetup
} // namespace net
