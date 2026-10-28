#include "remote_link.h"
#include "remote_ca.h"
#include "ota.h"
#include <WiFi.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <time.h>

namespace net {

#define REMOTE_SILENT_MS 75000UL // nothing heard this long (the bridge pings
                                 // every ~30 s): the link is dead, dial again
#define REMOTE_BACKOFF_MAX 60000UL
#define DIAL_TIMEOUT_S 10
// TLS checks the certificate's dates and the board has no clock: until SNTP
// sets it (it boots in 1970) every certificate reads "not yet valid"
#define CLOCK_VALID 1735689600L // 2025-01-01

static bool clockSet() {
  static bool asked = false;
  if (time(nullptr) > CLOCK_VALID)
    return true;
  if (!asked) { // UTC is enough: only the certificate dates need it
    configTime(0, 0, "pool.ntp.org", "time.cloudflare.com", "time.google.com");
    asked = true;
  }
  return false;
}

void RemoteTransport::begin() {
  char url[128];
  if (store_.getStr("rurl", url, sizeof(url)) && url[0])
    configured_ = parse(url);
  setRemote(configured_ ? "connecting" : "off");
}

void RemoteTransport::configure(const char *url) {
  if (phase_ == DIALING)
    return; // the dial task owns the socket: the PC resends after it
  if (c_)
    c_->stop();
  phase_ = IDLE;
  if (!url || !url[0]) {
    store_.remove("rurl");
    configured_ = false;
    setRemote("off");
    Serial.println("[remote] off");
    return;
  }
  if (strlen(url) >= 128 || !parse(url)) {
    Serial.println("[remote] rejected address");
    return;
  }
  store_.putStr("rurl", url);
  configured_ = true;
  nextTry_ = 0;
  backoff_ = 2000;
  setRemote("connecting");
  Serial.printf("[remote] %s://%s:%u%s\n", secure_ ? "wss" : "ws", host_, port_, path_);
}

// "wss://host[:port][/path]", "ws://..." or a bare host (wss, 443, /device)
bool RemoteTransport::parse(const char *url) {
  const char *p = url;
  secure_ = true;
  if (!strncmp(p, "wss://", 6)) {
    p += 6;
  } else if (!strncmp(p, "ws://", 5)) {
    p += 5;
    secure_ = false;
  }
  port_ = secure_ ? 443 : 80;
  const char *slash = strchr(p, '/'), *colon = strchr(p, ':');
  const char *end = slash ? slash : p + strlen(p);
  if (colon && colon < end) {
    port_ = (uint16_t)atoi(colon + 1);
    end = colon;
  }
  size_t n = end - p;
  if (!n || n >= sizeof(host_) || !port_)
    return false;
  memcpy(host_, p, n);
  host_[n] = 0;
  strlcpy(path_, slash && slash[1] ? slash : "/device", sizeof(path_));
  return true;
}

void RemoteTransport::setRemote(const char *st) {
  AppState &s = hub.state();
  if (s.remote == st)
    return;
  s.remote = st;
  s.netSeq++;
  s.dirty = true;
}

void RemoteTransport::dialTask(void *self) {
  RemoteTransport *r = static_cast<RemoteTransport *>(self);
  r->phase_ = r->dial() ? DIALED : FAILED;
  vTaskDelete(nullptr);
}

bool RemoteTransport::dial() {
  if (secure_) {
    tls_.setCACert(REMOTE_CA_PEM);
    tls_.setHandshakeTimeout(DIAL_TIMEOUT_S);
    c_ = &tls_;
  } else {
    c_ = &plain_;
  }
  if (!c_->connect(host_, port_)) {
    int e = secure_ ? tls_.lastError(nullptr, 0) : 0;
    snprintf(err_, sizeof(err_), "%s %d", secure_ ? "tls" : "tcp", e);
    return false;
  }
  // the upgrade: a fresh random key; the TLS certificate already proved the
  // server, so the status line is enough
  uint8_t raw[16];
  esp_fill_random(raw, sizeof(raw));
  unsigned char key[32];
  size_t kn = 0;
  mbedtls_base64_encode(key, sizeof(key), &kn, raw, sizeof(raw));
  key[kn] = 0;
  char req[256];
  int n = snprintf(req, sizeof(req),
                   "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\n"
                   "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
                   "Sec-WebSocket-Version: 13\r\n\r\n",
                   path_, host_, key);
  if (n <= 0 || n >= (int)sizeof(req) || c_->write((const uint8_t *)req, n) != (size_t)n) {
    strlcpy(err_, "write", sizeof(err_));
    return false;
  }
  strlcpy(err_, "upgrade", sizeof(err_)); // cleared once the auth frame is out
  char line[96];
  size_t ln = 0;
  bool status = false, first = true;
  uint32_t t0 = millis();
  while (millis() - t0 < DIAL_TIMEOUT_S * 1000UL) {
    if (!c_->available()) {
      if (!c_->connected())
        return false;
      delay(5);
      continue;
    }
    char ch = (char)c_->read();
    if (ch != '\n') {
      if (ch != '\r' && ln < sizeof(line) - 1)
        line[ln++] = ch;
      continue;
    }
    line[ln] = 0;
    if (first) {
      status = strstr(line, " 101") != nullptr;
      first = false;
    } else if (!ln) { // the blank line: headers done
      if (!status)
        return false;
      char auth[96];
      int an = snprintf(auth, sizeof(auth), "{\"t\":\"auth\",\"tok\":\"%s\"}",
                        hub.state().token.c_str());
      bool ok = an > 0 && an < (int)sizeof(auth) && sendFrame(1, (const uint8_t *)auth, an);
      if (ok)
        err_[0] = 0;
      return ok;
    }
    ln = 0;
  }
  return false;
}

// one client frame: FIN + op, masked (RFC 6455 requires it from a client)
bool RemoteTransport::sendFrame(uint8_t op, const uint8_t *data, size_t len) {
  if (!c_ || len > ENVELOPE_MAX + 256)
    return false;
  uint8_t head[8], mask[4];
  size_t h = 0;
  head[h++] = 0x80 | op;
  if (len < 126) {
    head[h++] = 0x80 | len;
  } else {
    head[h++] = 0x80 | 126;
    head[h++] = len >> 8;
    head[h++] = len & 0xFF;
  }
  esp_fill_random(mask, 4);
  memcpy(head + h, mask, 4);
  h += 4;
  static uint8_t buf[ENVELOPE_MAX + 264];
  memcpy(buf, head, h);
  for (size_t i = 0; i < len; i++)
    buf[h + i] = data[i] ^ mask[i & 3];
  return c_->write(buf, h + len) == h + len;
}

// whole server frames out of rx_ (unmasked): text -> the hub, ping -> pong,
// close -> drop
void RemoteTransport::readFrames() {
  while (c_->available() && rxN_ < sizeof(rx_)) {
    int got = c_->read(rx_ + rxN_, sizeof(rx_) - rxN_);
    if (got <= 0)
      break;
    rxN_ += got;
    lastRx_ = millis();
  }
  while (rxN_ >= 2) {
    uint8_t op = rx_[0] & 0x0F;
    size_t len = rx_[1] & 0x7F, h = 2;
    if (len == 126) {
      if (rxN_ < 4)
        return;
      len = (rx_[2] << 8) | rx_[3];
      h = 4;
    } else if (len == 127 || (rx_[1] & 0x80) || len > ENVELOPE_MAX) {
      drop(millis()); // not what our bridge sends
      return;
    }
    if (rxN_ < h + len)
      return; // the rest is still on its way
    if (op == 1)
      submit((const char *)rx_ + h, len, SRC_REMOTE);
    else if (op == 9)
      sendFrame(10, rx_ + h, len);
    else if (op == 8) {
      drop(millis());
      return;
    }
    memmove(rx_, rx_ + h + len, rxN_ - h - len);
    rxN_ -= h + len;
  }
}

void RemoteTransport::drop(uint32_t now) {
  if (c_)
    c_->stop();
  rxN_ = 0;
  lastSeen_ = 0;
  phase_ = IDLE;
  nextTry_ = now + backoff_;
  backoff_ = min<uint32_t>(backoff_ * 2, REMOTE_BACKOFF_MAX);
  if (configured_)
    setRemote("connecting");
}

void RemoteTransport::loop(uint32_t now) {
  if (!configured_ || phase_ == DIALING)
    return;
  if (WiFi.status() != WL_CONNECTED) {
    if (phase_ == ONLINE)
      drop(now);
    return;
  }
  if (phase_ == FAILED) {
    hub.state().remoteErr = err_;
    Serial.printf("[remote] dial failed: %s (next in %lu s)\n", err_, backoff_ / 1000);
    drop(now);
    return;
  }
  if (phase_ == DIALED) { // the task is done: the loop owns the socket now
    phase_ = ONLINE;
    rxN_ = 0;
    lastRx_ = now;
    backoff_ = 2000;
    hub.state().remoteErr = "";
    Serial.println("[remote] online");
    return;
  }
  if (phase_ == IDLE) {
    if ((int32_t)(now - nextTry_) < 0)
      return;
    if (secure_ && !clockSet()) {
      hub.state().remoteErr = "hora";
      return;
    }
    phase_ = DIALING; // mbedTLS wants a deep stack
    if (xTaskCreatePinnedToCore(dialTask, "rdial", 12288, this, 1, nullptr, 0) != pdPASS) {
      phase_ = FAILED;
    }
    return;
  }
  // ONLINE
  if (nParts_) {
    runUpdate(now);
    return;
  }
  if (!c_->connected() || now - lastRx_ > REMOTE_SILENT_MS) {
    drop(now);
    return;
  }
  readFrames();
  setRemote(up(now) ? "up" : "linked"); // linked: TLS + token in, no hello yet
}

void RemoteTransport::requestUpdate(JsonVariant d) {
  nParts_ = 0;
  for (JsonVariant p : d["parts"].as<JsonArray>()) {
    const char *f = p["f"] | "", *md5 = p["md5"] | "";
    size_t n = p["n"] | 0;
    bool fs = !strcmp(p["p"] | "", "fs");
    // only our two images, by name: the file names travel into a URL
    if (nParts_ >= 2 || !n || strlen(md5) != 32 ||
        (strcmp(f, "firmware.bin") && strcmp(f, "littlefs.bin")))
      continue;
    Part &q = parts_[nParts_++];
    q.fs = fs;
    strlcpy(q.file, f, sizeof(q.file));
    q.size = n;
    strlcpy(q.md5, md5, sizeof(q.md5));
  }
}

// one image over HTTPS from the server (the WebSocket is closed: one TLS
// session at a time fits the heap), written as it arrives
bool RemoteTransport::fetchPart(bool fs, const char *file, size_t size, const char *md5) {
  if (!c_->connect(host_, port_))
    return false;
  char req[256];
  int n = snprintf(req, sizeof(req),
                   "GET /fw/%s HTTP/1.1\r\nHost: %s\r\nX-Buddy-Token: %s\r\n"
                   "Connection: close\r\n\r\n",
                   file, host_, hub.state().token.c_str());
  bool ok = n > 0 && n < (int)sizeof(req) && c_->write((const uint8_t *)req, n) == (size_t)n;
  // the status line and the headers; the body must be exactly `size` bytes
  char line[96];
  size_t ln = 0, length = 0;
  bool status = false, first = true, body = false;
  for (uint32_t t0 = millis(); ok && !body && millis() - t0 < DIAL_TIMEOUT_S * 1000UL;) {
    if (!c_->available()) {
      if (!c_->connected())
        break;
      delay(5);
      continue;
    }
    char ch = (char)c_->read();
    if (ch != '\n') {
      if (ch != '\r' && ln < sizeof(line) - 1)
        line[ln++] = ch;
      continue;
    }
    line[ln] = 0;
    if (first)
      status = strstr(line, " 200") != nullptr;
    else if (!strncasecmp(line, "Content-Length:", 15))
      length = strtoul(line + 15, nullptr, 10);
    else if (!ln)
      body = true;
    first = false;
    ln = 0;
  }
  ok = ok && body && status && length == size && ota::writePart(*c_, fs, size, md5, progress_);
  c_->stop();
  return ok;
}

void RemoteTransport::runUpdate(uint32_t now) {
  int n = nParts_;
  nParts_ = 0;
  if (c_)
    c_->stop(); // the WebSocket goes: the download needs its TLS memory
  phase_ = IDLE;
  rxN_ = 0;
  lastSeen_ = 0;
  bool wrote = false, failed = false;
  for (int i = 0; i < n && !failed; i++) {
    const Part &p = parts_[i];
    if (ota::holds(p.fs, p.size, p.md5))
      continue; // e.g. the character pack didn't change
    if (fetchPart(p.fs, p.file, p.size, p.md5))
      wrote = true;
    else
      failed = true; // the old image stays; the server offers it again later
  }
  progress_(nullptr, -1);
  Serial.printf("[remote] update: %s\n", failed ? "failed" : wrote ? "written" : "nothing new");
  if (wrote && !failed)
    hub.state().restartReq = true;
  nextTry_ = now; // back online right away (or after the restart)
}

bool RemoteTransport::up(uint32_t now) const {
  return phase_ == ONLINE && lastSeen_ != 0 && now - lastSeen_ < STREAM_UP_MS;
}

void RemoteTransport::send(const char *json) {
  if (phase_ == ONLINE && !sendFrame(1, (const uint8_t *)json, strlen(json)))
    drop(millis());
}

} // namespace net
