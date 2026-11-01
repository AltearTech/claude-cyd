#include "hub.h"
#include <MD5Builder.h>
#include <esp_flash.h>
#include "ota.h"    // "ota" in the info: this board takes updates over WiFi
#include "stream.h" // ENVELOPE_MAX
#include "version.h"
#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <sys/time.h>

namespace net {

Hub hub;
static AppState g_state;
static String g_token;

const Project *focusProject() {
  const AppState &s = g_state;
  for (int i = 0; s.focus.length() && i < s.projN; i++)
    if (s.proj[i].name == s.focus)
      return &s.proj[i];
  return nullptr;
}

// Every transport hands raw envelopes over through this queue as heap copies;
// they're parsed + applied in Hub::loop() on the Arduino loop task -- the
// "single-threaded AppState" contract, whichever task the bytes arrived on.
#define Q_DEPTH 12
struct Msg {
  char *raw;
  Src src;
};
static QueueHandle_t g_q = nullptr;

static Transport *g_tr[SRC_COUNT] = {};
static void (*g_wifiSet)(const char *, const char *) = nullptr;
static void (*g_remoteSet)(const char *) = nullptr;
static void (*g_updateSet)(JsonVariant) = nullptr;
static void (*g_wifiOff)() = nullptr;

bool submit(const char *data, size_t len, Src src) {
  if (!g_q || len == 0 || len > ENVELOPE_MAX)
    return false;
  char *copy = (char *)malloc(len + 1);
  if (!copy)
    return false;
  memcpy(copy, data, len);
  copy[len] = 0;
  Msg m = {copy, src};
  if (xQueueSend(g_q, &m, 0) != pdTRUE) {
    free(copy); // queue full: drop (snapshot semantics; the next event heals)
    return false;
  }
  return true;
}

static void applyEvent(JsonVariant d) {
  AppState &s = g_state;
  // Drop out-of-order arrivals (async hooks can reorder): an event stamped older
  // than the last one we applied must not clobber newer state -- this is what
  // kept "running" pinned after a turn ended (a late PostToolUse landing after
  // Stop). Events without a ts (older hooks) are always applied.
  long long ts = d["ts"] | (long long)0;
  if (ts != 0 && ts < s.lastTs)
    return;
  if (ts > s.lastTs)
    s.lastTs = ts;
  // Claude moved past the notice on screen: the answer was given there. Not on
  // a Notification (Claude reminding about that same prompt), the asking
  // call's own PreToolUse (its async hook races the ask), nor another tool
  // finishing alongside it (parallel calls).
  const char *ev = d["ev"] | "";
  bool same = s.askTool == (const char *)(d["tl"] | "");
  if (s.askStuck) { // a long-running tool: its project's next result or turn end
    if (ts > s.askTs && s.askProj == (const char *)(d["project"] | "") &&
        (!strcmp(ev, "PostToolUse") || !strcmp(ev, "PostToolUseFailure") ||
         !strcmp(ev, "Stop") || !strcmp(ev, "SessionEnd")))
      s.askDone = s.askId;
  } else if (ts > s.askTs && strcmp(ev, "Notification") &&
             !(same && !strcmp(ev, "PreToolUse")) && !(!same && !strcmp(ev, "PostToolUse"))) {
    s.askDone = s.askId;
  }
  s.total = d["total"] | s.total;
  s.running = d["running"] | 0;
  if (d["msg"].is<const char *>())
    s.msg = (const char *)d["msg"];
  if (d["project"].is<const char *>())
    s.project = (const char *)d["project"];
  if (d["date"].is<const char *>())
    s.date = (const char *)d["date"];
  s.tokens = d["tokens"] | s.tokens;
  s.tokensAll = d["tokensAll"] | (long long)s.tokensAll;
  s.tools = d["tools"] | s.tools;
  s.turns = d["turns"] | s.turns;
  s.sessions = d["sessions"] | s.sessions;
  // sticky per-activity clip name (typing/building/...) for the running state.
  if (d["act"].is<const char *>())
    s.act = (const char *)d["act"];
  // optional transient effect (attention/celebrate/heart): bump fxId so the
  // renderer fires it exactly once.
  if (d["fx"].is<const char *>()) {
    s.fx = (const char *)d["fx"];
    s.fxLbl = (const char *)(d["fxl"] | "");
    if (s.fx.length())
      s.fxId++;
  }
  // "Claude is waiting on you" sticky + intensity inputs. Every event sends
  // these explicitly (default 0/false), so e.g. a tool starting clears waiting.
  bool wasWaiting = s.waiting;
  s.waiting = d["waiting"] | false;
  if (s.waiting && !wasWaiting)
    s.waitId++; // a fresh wait began -> restart the escalating nudge timer
  s.burst = d["burst"] | 0;
  s.agents = d["agents"] | 0;
  // run queue (sessions + subagents), only when the hook sends one
  if (d["q"].is<JsonArray>()) {
    String nq[MAX_QUEUE];
    uint8_t n = 0;
    for (JsonVariant v : d["q"].as<JsonArray>())
      if (n < MAX_QUEUE)
        nq[n++] = (const char *)(v | "");
    bool same = n == s.queueN;
    for (uint8_t i = 0; same && i < n; i++)
      same = nq[i] == s.queue[i];
    if (!same) {
      for (uint8_t i = 0; i < MAX_QUEUE; i++)
        s.queue[i] = i < n ? nq[i] : String();
      s.queueN = n;
      s.queueSeq++;
    }
  }
  // projects page: [[name, sessions, working, agents, activity, tokens today,
  // tokens lifetime, tools, turns, clip, waiting, age s], ...]
  if (d["pj"].is<JsonArray>()) {
    uint8_t n = 0;
    bool same = true;
    for (JsonVariant v : d["pj"].as<JsonArray>()) {
      if (n >= MAX_PROJECTS)
        break;
      JsonArray e = v.as<JsonArray>();
      Project p;
      p.name = (const char *)(e[0] | "");
      p.sessions = e[1] | 0;
      p.working = e[2] | 0;
      p.agents = e[3] | 0;
      p.act = (const char *)(e[4] | "");
      p.tokens = e[5] | 0L;
      p.tokensAll = e[6] | (long long)0;
      p.tools = e[7] | 0;
      p.turns = e[8] | 0;
      p.clip = (const char *)(e[9] | "");
      p.waiting = (e[10] | 0) != 0;
      p.start = millis() - (uint32_t)(e[11] | 0) * 1000UL;
      p.color = e[12] | 0;
      Project &o = s.proj[n++];
      // only what a tile draws repaints the page; the rest just rides along
      if (o.name != p.name || o.act != p.act || o.sessions != p.sessions ||
          o.working != p.working || o.agents != p.agents || o.color != p.color)
        same = false;
      o = p;
    }
    if (n != s.projN)
      same = false;
    s.projN = n;
    if (!same)
      s.projSeq++;
  }
  if (d["budget"].is<long>() || d["budget"].is<int>())
    s.budget = d["budget"] | s.budget; // sticky once provided
  s.actSeq++; // every event ticks this -> renderer switches clip in lock-step
  s.dirty = true;
}

// "subs" envelope -> the open project's subagents screen:
// {"p","c","n","t":[[kind m/s, demand, name, act, working, waiting, tools, age s,
// [[tool, target, state, age s], ...]], ...]}
static void applySubs(JsonVariant d) {
  AppState &s = g_state;
  uint32_t now = millis();
  s.subsProj = (const char *)(d["p"] | "");
  s.subsColor = d["c"] | 0;
  s.subsTotal = d["n"] | 0;
  uint8_t n = 0;
  for (JsonVariant v : d["t"].as<JsonArray>()) {
    if (n >= MAX_SUBS)
      break;
    JsonArray e = v.as<JsonArray>();
    SubTile &t = s.subs[n++];
    t.main = !strcmp(e[0] | "", "m");
    t.demand = e[1] | 1;
    t.name = (const char *)(e[2] | "");
    t.act = (const char *)(e[3] | "");
    t.working = (e[4] | 0) != 0;
    t.waiting = (e[5] | 0) != 0;
    t.tools = e[6] | 0;
    t.start = now - (uint32_t)(e[7] | 0) * 1000UL;
    t.runN = 0;
    for (JsonVariant rv : e[8].as<JsonArray>()) {
      if (t.runN >= MAX_RUNS)
        break;
      JsonArray r = rv.as<JsonArray>();
      Run &o = t.runs[t.runN++];
      o.tool = (const char *)(r[0] | "");
      o.arg = (const char *)(r[1] | "");
      o.st = r[2] | 0;
      o.at = now - (uint32_t)(r[3] | 0) * 1000UL;
    }
  }
  s.subsN = n;
  s.subsSeq++;
  s.dirty = true;
}

// "ask" envelope -> a notice of the permission prompt (or, with "q", the
// question and its options) Claude is showing
static void applyAsk(JsonVariant d) {
  g_state.askTool = (const char *)(d["tool"] | "this tool");
  g_state.askTs = d["ts"] | (long long)0;
  g_state.askCmd = (const char *)(d["c"] | "");
  g_state.askQ = (const char *)(d["q"] | "");
  g_state.askHead = (const char *)(d["h"] | "");
  g_state.askProj = (const char *)(d["p"] | "");
  g_state.askStuck = d["m"] | 0;
  g_state.askOptN = 0;
  for (JsonVariant o : d["o"].as<JsonArray>())
    if (g_state.askOptN < 4)
      g_state.askOpt[g_state.askOptN++] = (const char *)(o | "");
  g_state.askId++;
  g_state.dirty = true;
}

// "reply" envelope: {"p": project, "t": Claude's last answer, screen-safe}
static void applyReply(JsonVariant d) {
  g_state.replyProj = (const char *)(d["p"] | "");
  g_state.replyTxt = (const char *)(d["t"] | "");
  g_state.replyId++;
}

// "clock" envelope: {"t": the PC's Unix time (s), "z": its UTC offset (s)}
static void applyClock(JsonVariant d) {
  long long t = d["t"] | (long long)0;
  if (t < 1700000000LL)
    return; // no (or a nonsense) time
  struct timeval tv = {(time_t)t, 0};
  settimeofday(&tv, nullptr);
  g_state.tzOff = d["z"] | 0L;
  g_state.clockOk = true;
}

// "usage" envelope (the bridge polls the plan limits): {"s": [pct, seconds to
// reset], "w": [...], "f": [...]}; a missing meter reads as not reported.
static void applyUsage(JsonVariant d) {
  uint32_t now = millis();
  auto meter = [&](const char *k, Meter &m) {
    JsonArray a = d[k].as<JsonArray>();
    m.pct = a.isNull() ? -1 : (int)(a[0] | -1);
    long secs = a.isNull() ? -1L : (long)(a[1] | -1L);
    m.resetAt = secs >= 0 ? now + (uint32_t)secs * 1000UL : 0;
  };
  meter("s", g_state.useSession);
  meter("w", g_state.useWeek);
  meter("f", g_state.useFable);
  g_state.usageAt = now ? now : 1;
  g_state.usageSeq++;
}

// "wifi" envelope: {"ssid","pass"} stores credentials and (re)connects;
// {"off":true} forgets them and powers the radio down. Credentials are only
// taken over USB -- the WiFi link itself is unencrypted, so a password must
// never ride it; turning WiFi off is harmless from any link.
static void applyWifi(JsonVariant d, Src src) {
  if (d["off"] | false) {
    if (g_wifiOff)
      g_wifiOff();
  } else if (src == SRC_USB && d["ssid"].is<const char *>()) {
    if (g_wifiSet)
      g_wifiSet((const char *)d["ssid"], (const char *)(d["pass"] | ""));
  } else {
    Serial.println("[hub] wifi credentials ignored: USB only");
  }
}

void Hub::setToken(const String &t) {
  g_token = t;
  g_state.token = t;
}

void Hub::add(Transport *t) {
  if (t && t->src() < SRC_COUNT)
    g_tr[t->src()] = t;
}

void Hub::setRemoteHook(void (*set)(const char *)) { g_remoteSet = set; }
void Hub::setUpdateHook(void (*update)(JsonVariant)) { g_updateSet = update; }

void Hub::setWifiHooks(void (*set)(const char *, const char *), void (*off)()) {
  g_wifiSet = set;
  g_wifiOff = off;
}

// the partition table this board holds: the first 8 hex digits of the MD5
// of its 0xC00 bytes at 0x8000, as the PC computes it from partitions.bin --
// an update moving the character pack (another table) needs the cable
static char g_pt[9] = "";
static void readLayout() {
  static uint8_t tab[0xC00];
  if (esp_flash_read(nullptr, tab, 0x8000, sizeof(tab)) != ESP_OK)
    return;
  MD5Builder md5;
  md5.begin();
  md5.add(tab, sizeof(tab));
  md5.calculate();
  strlcpy(g_pt, md5.toString().c_str(), sizeof(g_pt));
}

void Hub::begin() {
  readLayout();
  if (!g_q)
    g_q = xQueueCreate(Q_DEPTH, sizeof(Msg));
  for (Transport *t : g_tr)
    if (t)
      t->begin();
  g_state.dirty = true;
}

void Hub::broadcast(const char *json) {
  uint32_t now = millis();
  for (Transport *t : g_tr)
    if (t && t->up(now))
      t->send(json);
}

void Hub::sendInfo(Transport *to) {
  // heap / maxa: free heap and its largest block, so `buddy_bridge.py status`
  // shows when the radios leave the screen short of sprite memory; lmax: the
  // slowest loop pass since the last info (touch is read once per pass);
  // ver / mac: the PC companion offers an update to an older board, and finds
  // this board's USB port by its MAC (as esptool prints it); ota: it can send
  // that update over WiFi instead
  uint64_t m = ESP.getEfuseMac(); // byte 0 of the MAC in the low byte
  char mac[18];
  snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x", (unsigned)(m & 0xFF),
           (unsigned)(m >> 8 & 0xFF), (unsigned)(m >> 16 & 0xFF),
           (unsigned)(m >> 24 & 0xFF), (unsigned)(m >> 32 & 0xFF),
           (unsigned)(m >> 40 & 0xFF));
  char j[320]; // the WiFi link frames a line in 336 B with its 7 B prefix
  snprintf(j, sizeof(j),
           "{\"t\":\"info\",\"name\":\"claude-cyd\",\"ver\":\"%s\",\"mac\":\"%s\","
           "\"rot\":%u,\"batt\":%u,\"ota\":%u,\"links\":\"%s\",\"wifi\":\"%s\","
           "\"ip\":\"%s\",\"rem\":\"%s\",\"rerr\":\"%s\",\"pt\":\"%s\",\"heap\":%u,\"maxa\":%u,\"lmax\":%u}",
           FW_VERSION, mac, (unsigned)g_state.rot, (unsigned)g_state.batt,
           (unsigned)ota::available(), g_state.links.c_str(),
           g_state.wifi.c_str(), g_state.ip.c_str(), g_state.remote.c_str(),
           g_state.remoteErr.c_str(), g_pt, (unsigned)ESP.getFreeHeap(),
           (unsigned)ESP.getMaxAllocHeap(), (unsigned)g_state.loopMax);
  g_state.loopMax = 0;
  if (to)
    to->send(j);
  else
    broadcast(j);
}

void Hub::loop() {
  uint32_t now = millis();
  for (Transport *t : g_tr)
    if (t)
      t->loop(now);

  // drain queued envelopes (parsed HERE, on the loop task)
  Msg m;
  while (g_q && xQueueReceive(g_q, &m, 0) == pdTRUE) {
    JsonDocument env;
    bool ok = deserializeJson(env, m.raw) == DeserializationError::Ok;
    free(m.raw);
    if (!ok)
      continue;
    // (plain strcmp: the 16-char token is past String's SSO, so building a
    // temporary String here cost a malloc/free per event)
    if (g_token.length() &&
        strcmp((const char *)(env["tok"] | ""), g_token.c_str()) != 0)
      continue; // bad/missing token: drop silently
    Transport *from = m.src < SRC_COUNT ? g_tr[m.src] : nullptr;
    if (from)
      from->seen(now);
    const char *kind = env["k"] | "";
    if (!strcmp(kind, "event")) {
      applyEvent(env["d"]);
    } else if (!strcmp(kind, "ask")) {
      applyAsk(env["d"]);
    } else if (!strcmp(kind, "reply")) {
      applyReply(env["d"]);
    } else if (!strcmp(kind, "clock")) {
      applyClock(env["d"]);
    } else if (!strcmp(kind, "usage")) {
      applyUsage(env["d"]);
    } else if (!strcmp(kind, "subs")) {
      applySubs(env["d"]);
    } else if (!strcmp(kind, "hello")) {
      if (from)
        sendInfo(from); // who we are + where WiFi stands
    } else if (!strcmp(kind, "bye")) {
      if (from)
        from->bye(); // the bridge is exiting: don't wait out the idle window
    } else if (!strcmp(kind, "wifi")) {
      applyWifi(env["d"], m.src);
      // always answer (a state change also broadcasts on its own): the
      // bridge waits for this even when nothing changed, e.g. already off
      sendInfo(nullptr);
    } else if (!strcmp(kind, "remote")) {
      // {"url": "wss://host/device"} or {"off": true}, from any link: where
      // the board dials the server over the internet (net/remote_link.h)
      if (g_remoteSet)
        g_remoteSet((env["d"]["off"] | false) ? "" : (const char *)(env["d"]["url"] | ""));
      sendInfo(nullptr);
    } else if (!strcmp(kind, "update")) {
      // the server's newer images, to fetch over HTTPS: only from the
      // internet link (on the LAN the PC pushes them, net/ota.h)
      if (m.src == SRC_REMOTE && g_updateSet)
        g_updateSet(env["d"]);
    } else if (!strcmp(kind, "orient")) {
      // {"rot": 0..3} from any link (1 lying down, 0 standing, 3 / 2 upside
      // down): main.cpp saves it, answers and restarts
      int r = env["d"]["rot"] | -1;
      if (r >= 0 && r <= 3)
        g_state.rotReq = r;
    } else if (!strcmp(kind, "batt")) {
      // {"batt": 0 | 1 | 2 | 3}: no cell, a cell, a cell + the charger wire on
      // IO35, a cell read on IO35 + the charger on IO22; main.cpp saves it
      int b = env["d"]["batt"] | -1;
      if (b >= 0 && b <= 3)
        g_state.battReq = b;
    } else if (!strcmp(kind, "ping")) {
      if (from) // liveness (seen() above); the reply keeps heap / lmax fresh
        sendInfo(from);
    }
  }

  // which links have a host attached (drives the link dot + "sleep" state);
  // built on the stack -- this runs every loop
  char links[20] = "";
  for (Transport *t : g_tr) {
    if (t && t->up(now)) {
      if (links[0])
        strlcat(links, "+", sizeof(links));
      strlcat(links, t->name(), sizeof(links));
    }
  }
  if (strcmp(links, g_state.links.c_str()) != 0) {
    g_state.links = links;
    g_state.linkUp = links[0] != 0;
    g_state.netSeq++;
    g_state.dirty = true;
  }
}

AppState &Hub::state() { return g_state; }

} // namespace net
