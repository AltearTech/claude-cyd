#pragma once
#include <WiFi.h>

namespace net {
namespace ota {

#define WIFI_OTA_PORT 8789

// Firmware / character updates over WiFi from the PC companion, no cable.
// The PC connects to WIFI_OTA_PORT and, for each part, sends one line
//   {"tok":"<token>","part":"app"|"fs","size":N,"md5":"<32 hex>"}
// The board answers "same" (it already holds exactly that: skip), "go" (send
// the N bytes) or "err <why>"; after the bytes, "ok" or "err <why>". More
// parts may follow on the same connection, then the PC closes it. The token
// gates it, like the envelopes. Blocks the loop for the whole transfer.

bool available(); // the partition table has a second app slot to write

// Serves one connection. progress(what, pct) as each part moves, and
// (nullptr, -1) once at the end if it drew anything. True when something was
// written: the caller restarts into it.
bool serve(WiFiClient &c, const String &token,
           void (*progress)(const char *what, int pct));

// The pieces the internet link (remote_link.cpp) uses for the same job: is
// that part already on the board (md5 of its first `size` bytes), and write
// `size` bytes read from `c` into it, checked against `md5`.
bool holds(bool fs, size_t size, const char *md5);
bool writePart(Client &c, bool fs, size_t size, const char *md5,
               void (*progress)(const char *what, int pct));

} // namespace ota
} // namespace net
