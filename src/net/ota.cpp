#include "ota.h"
#include <ArduinoJson.h>
#include <MD5Builder.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

namespace net {
namespace ota {

static const uint32_t STALL_MS = 15000; // the PC went quiet: give up, keep the old image
static uint8_t buf[4096];              // one flash sector: reads and writes

bool available() { return esp_ota_get_next_update_partition(nullptr) != nullptr; }

// md5 of the first `size` bytes of `p` ("" if it can't be read)
static String md5Of(const esp_partition_t *p, size_t size) {
  if (!p || size > p->size)
    return String();
  MD5Builder md5;
  md5.begin();
  for (size_t at = 0; at < size; at += sizeof(buf)) {
    size_t n = size - at < sizeof(buf) ? size - at : sizeof(buf);
    if (esp_partition_read(p, at, buf, n) != ESP_OK)
      return String();
    md5.add(buf, n);
  }
  md5.calculate();
  return md5.toString();
}

// one '\n'-terminated line into out; false on a stall or a closed peer
static bool readLine(WiFiClient &c, char *out, size_t cap) {
  size_t n = 0;
  for (uint32_t t0 = millis(); millis() - t0 < STALL_MS;) {
    int b = c.read();
    if (b < 0) {
      if (!c.connected())
        return false;
      delay(1);
      continue;
    }
    if (b == '\n') {
      out[n] = 0;
      return n > 0;
    }
    if (n < cap - 1)
      out[n++] = (char)b;
  }
  return false;
}

static const esp_partition_t *current(bool fs) {
  return fs ? esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                       ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr)
            : esp_ota_get_running_partition();
}

bool holds(bool fs, size_t size, const char *md5) {
  return md5Of(current(fs), size).equalsIgnoreCase(md5);
}

// `size` bytes from c into the part, md5 checked by Update.end(); false (and
// the old image kept) on a stall, a short read or a mismatch
bool writePart(Client &c, bool fs, size_t size, const char *md5,
               void (*progress)(const char *what, int pct)) {
  const char *what = fs ? "personagem" : "firmware";
  progress(what, 0);
  if (!Update.begin(size, fs ? U_SPIFFS : U_FLASH) || !Update.setMD5(md5)) {
    Serial.printf("[ota] %s: %s\n", what, Update.errorString());
    Update.abort();
    return false;
  }
  size_t got = 0;
  int shown = 0;
  for (uint32_t t0 = millis(); got < size && millis() - t0 < STALL_MS;) {
    int n = c.read(buf, size - got < sizeof(buf) ? size - got : sizeof(buf));
    if (n <= 0) {
      if (!c.connected())
        break;
      delay(1);
      continue;
    }
    if (Update.write(buf, n) != (size_t)n)
      break;
    got += n;
    t0 = millis();
    int pct = (int)(got * 100 / size);
    if (pct != shown)
      progress(what, shown = pct);
  }
  if (got < size || !Update.end(true)) { // md5 checked here
    Serial.printf("[ota] %s: %s\n", what, got < size ? "short" : Update.errorString());
    Update.abort();
    return false;
  }
  Serial.printf("[ota] %s written (%u bytes)\n", what, (unsigned)size);
  return true;
}

bool serve(WiFiClient &c, const String &token,
           void (*progress)(const char *what, int pct)) {
  bool wrote = false, drew = false;
  char line[200];
  while (readLine(c, line, sizeof(line))) {
    JsonDocument h;
    if (deserializeJson(h, line) != DeserializationError::Ok ||
        !token.length() || strcmp(h["tok"] | "", token.c_str()) != 0) {
      c.print("err token\n");
      break;
    }
    bool fs = !strcmp(h["part"] | "", "fs");
    size_t size = h["size"] | 0;
    const char *md5 = h["md5"] | "";
    if ((!fs && strcmp(h["part"] | "", "app")) || !size || strlen(md5) != 32) {
      c.print("err header\n");
      break;
    }
    if (holds(fs, size, md5)) {
      c.print("same\n");
      continue;
    }
    drew = true;
    c.print("go\n");
    if (!writePart(c, fs, size, md5, progress)) {
      c.print("err write\n");
      break;
    }
    wrote = true;
    c.print("ok\n");
  }
  c.stop();
  if (drew)
    progress(nullptr, -1);
  return wrote;
}

} // namespace ota
} // namespace net
