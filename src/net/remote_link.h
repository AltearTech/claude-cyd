#pragma once
#include "hub.h"
#include "stream.h"
#include "hal/storage.h"
#include <ArduinoJson.h>
#include <WiFiClientSecure.h>

namespace net {

// Internet link: the board dials OUT to the bridge on the remote server --
// wss://<host>/device through a Cloudflare Tunnel -- since nothing can dial
// in to a board on a phone's hotspot (the carrier's NAT). TLS is checked
// against the roots in remote_ca.h; the first frame proves the token
// ({"t":"auth","tok":...}), then the usual envelopes / messages flow, one
// per WebSocket text frame. The address lives in NVS "rurl", set by a
// "remote" envelope; "ws://" (no TLS) is for testing on a LAN only.
//
// The TLS handshake blocks for a second or two, so it runs on a task of its
// own while the loop keeps drawing; the loop owns the socket afterwards.
class RemoteTransport : public Transport {
public:
  explicit RemoteTransport(hal::Storage &s) : store_(s) {}
  Src src() const override { return SRC_REMOTE; }
  const char *name() const override { return "Remoto"; }
  void begin() override;
  void loop(uint32_t now) override;
  bool up(uint32_t now) const override;
  void send(const char *json) override;
  void seen(uint32_t now) override { lastSeen_ = now ? now : 1; }
  void bye() override { lastSeen_ = 0; }

  void configure(const char *url); // persist ("" = off) and reconnect
  // an "update" envelope from the server: {"parts": [{"p": "fs"|"app",
  // "f": file, "n": size, "md5": hex}, ...]}. Done on the next loop pass:
  // the link closes, each part the board lacks comes over HTTPS from
  // /fw/<file> (token header), then restartReq.
  void requestUpdate(JsonVariant d);
  void setOtaProgress(void (*fn)(const char *what, int pct)) { progress_ = fn; }

private:
  enum Phase : uint8_t { IDLE, DIALING, DIALED, FAILED, ONLINE };
  bool parse(const char *url); // -> host_ / port_ / path_ / tls_
  static void dialTask(void *self);
  bool dial(); // on dialTask: TCP + TLS, the upgrade, the auth frame
  bool sendFrame(uint8_t op, const uint8_t *data, size_t len);
  void readFrames();
  void drop(uint32_t now); // close and schedule the next attempt
  void setRemote(const char *st);
  void runUpdate(uint32_t now);
  bool fetchPart(bool fs, const char *file, size_t size, const char *md5);

  hal::Storage &store_;
  WiFiClientSecure tls_;
  WiFiClient plain_;
  Client *c_ = nullptr; // the one in use
  char host_[64] = "", path_[48] = "/device";
  uint16_t port_ = 443;
  bool secure_ = true, configured_ = false;
  volatile Phase phase_ = IDLE;
  uint32_t nextTry_ = 0, backoff_ = 2000, lastRx_ = 0, lastSeen_ = 0;
  char err_[24] = ""; // why the last dial failed ("rerr" in the info)
  struct Part { bool fs; char file[16]; size_t size; char md5[33]; };
  Part parts_[2];
  int nParts_ = 0; // > 0: an update waits for the next loop pass
  void (*progress_)(const char *what, int pct) = [](const char *, int) {};
  uint8_t rx_[ENVELOPE_MAX + 16];
  size_t rxN_ = 0;
};

} // namespace net
