#pragma once
#include <Arduino.h>
#include <ArduinoJson.h> // JsonVariant: the update hook

namespace net {

// One tile of the projects page: a project's live sessions, consolidated --
// also what home shows once the tile is tapped.
struct Project {
  String name, act;  // project (cwd basename) and its newest activity label
  String clip;       // its working session's mascot clip ("" = busy carousel)
  uint8_t sessions = 0, working = 0, agents = 0;
  bool waiting = false;     // handed the turn back, nothing running
  long tokens = 0;          // its sessions' tokens today
  long long tokensAll = 0;  // ... over their lifetimes
  int tools = 0, turns = 0; // ... today
  uint32_t start = 0;       // millis() its oldest live session began
  uint8_t color = 0;        // its colour (AGENT_COL index), kept while it's listed
};

// One tile of the subagents screen ("subs" envelope): a session of the open
// project or one of its subagents, with its latest tool calls.
struct Run {
  String tool, arg;   // "Bash", "pytest -q"
  uint8_t st = 0;     // 0 running, 1 ok, 2 error
  uint32_t at = 0;    // millis() it began
};
constexpr int MAX_RUNS = 5, MAX_SUBS = 6;
struct SubTile {
  String name, act;   // "principal" / the subagent's type; activity / description
  uint8_t demand = 1; // which session (1 = the oldest) it belongs to
  bool main = false;  // the session itself (not a subagent)
  bool working = false, waiting = false;
  uint16_t tools = 0; // tool calls so far
  uint32_t start = 0; // millis() it began
  Run runs[MAX_RUNS]; // newest first
  uint8_t runN = 0;
};
constexpr int MAX_PROJECTS = 12; // two pages of six tiles

// One plan-usage meter, as Claude's /usage shows it: share used, and when it
// renews.
struct Meter {
  int pct = -1;         // 0..100; -1 = not reported
  uint32_t resetAt = 0; // millis() it renews; 0 = unknown
};
constexpr int MAX_QUEUE = 6;     // run-queue lines kept (home shows 3)

// Shared app state, written ONLY by Hub::loop() (which drains the ingress
// queue on the Arduino loop task) and read by the renderer. Single-threaded,
// no locking -- transport callbacks on other tasks never touch this struct,
// they only enqueue.
struct AppState {
  bool linkUp = false;     // a host (the PC bridge) is attached on any transport
  String links;            // which ones, e.g. "USB", "WiFi", "USB+WiFi"; "" = none
  String wifi = "off";     // WiFi transport: "off" / "connecting" / "up"
  String ip;               // WiFi address while "up"
  String ssid;             // the network it is on while "up"
  String remote = "off";   // internet link: "off" / "connecting" / "linked"
                           // (dialed, the server not talking yet) / "up"
  String remoteErr;        // why the last dial failed (diagnostics)
  uint32_t netSeq = 0;     // bumps when links / WiFi change (screens repaint)
  uint32_t loopMax = 0;    // slowest loop pass (ms) since the last info message
  uint8_t rot = 1;         // screen orientation in use: 1 lying down, 0 standing,
                           // 3 / 2 the same upside down (TFT rotation)
  int8_t rotReq = -1;      // an "orient" envelope's pick, for main.cpp to apply
  uint8_t batt = 0;        // NVS "batt": 0 cable only, 1 a cell, 2 a cell + IO35 charger
                           // wire, 3 a cell measured on IO35 + the charger on IO22
  int8_t battReq = -1;     // a "batt" envelope's pick, for main.cpp to apply
  bool restartReq = false; // a WiFi update was written: main.cpp restarts into it
  String token; // shared secret; envelopes must carry it as "tok"
  // latest session snapshot from the hook
  int total = 0, running = 0;
  String msg;
  String project;          // current project (cwd basename)
  String date;             // PC-local "YYYY-MM-DD" from the hook; keys the
                           // on-device usage-history ring (device has no clock)
  long tokens = 0;         // tokens used today
  long long tokensAll = 0; // tokens used all-time (64-bit: won't wrap past ~2.1B)
  int tools = 0;           // tool calls today
  int turns = 0;           // assistant turns today
  int sessions = 0;        // sessions today
  // sticky per-activity clip while running (typing/building/thinking/juggling…)
  // chosen by the hook from the live tool; empty -> the random busy carousel.
  String act;
  // bumps on every hook event, so the renderer can switch the running clip in
  // lock-step with Claude's actions (not just a free-running timer).
  uint32_t actSeq = 0;
  // transient hook-driven effect (attention/celebrate/heart/error/notification);
  // fxId bumps once per effect event so the renderer edge-triggers a short anim.
  String fx;
  String fxLbl;            // its own chip word ("PUSH FEITO", "TESTES OK"); "" = the state's
  uint32_t fxId = 0;
  // Claude is waiting on the user (turn done / a notification with no follow-up).
  // Sticky until Claude resumes; the renderer escalates a nudge the longer it's
  // set. waitId bumps each time a fresh wait begins so the nudge timer restarts.
  bool waiting = false;
  uint32_t waitId = 0;
  // session intensity inputs from the hook: tool calls in the last ~minute and
  // the number of active subagents. Drive the calm/busy/intense tier.
  int burst = 0;
  int agents = 0;
  // run queue for the home panel: up to MAX_QUEUE lines built by the hook, each
  // "<kind>|<text>" (s = a session at work, i = an idle session, a = a running
  // subagent). queueSeq bumps whenever the list changes, so it repaints once.
  String queue[MAX_QUEUE];
  uint8_t queueN = 0;
  uint32_t queueSeq = 0;
  // projects page (Stream Deck style), busiest first, from the hook's "pj";
  // projSeq bumps whenever the list changes.
  Project proj[MAX_PROJECTS];
  uint8_t projN = 0;
  uint32_t projSeq = 0;
  // the project a tile tap picked: home then shows only it ("" = every one).
  // Set by the UI, never by the hub.
  String focus;
  // plan usage limits (the bridge's "usage" envelope): the 5-hour session, the
  // week (all models) and the week's Fable share. usageAt = millis() the last
  // one arrived (0 = never); usageSeq bumps on each.
  Meter useSession, useWeek, useFable;
  uint32_t usageAt = 0, usageSeq = 0;
  // the subagents screen of subsProj ("subs" envelope, sent after a "view"
  // message names it); subsTotal = tiles it has in all; subsSeq bumps on each
  SubTile subs[MAX_SUBS];
  uint8_t subsN = 0, subsTotal = 0, subsColor = 0;
  String subsProj;
  uint32_t subsSeq = 0;
  // optional daily token budget (from buddy.json); 0 = unset -> no budget gauge.
  long budget = 0;
  // A notice of what Claude is asking (an "ask" envelope from the
  // PermissionRequest / AskUserQuestion hooks). Answered in Claude, which shows
  // it too; it closes when a later event shows Claude moved on (askDone).
  String askTool;          // the tool asking permission (or AskUserQuestion)
  String askCmd;           // its command / file / URL, one line ("" = not sent)
  uint32_t askId = 0;      // bumps on each ask
  uint32_t askDone = 0;    // the askId Claude has moved past
  long long askTs = 0;     // host timestamp (ms) of the ask
  String askQ;             // question text; "" = a permission prompt
  String askHead;          // header chip (+ step, e.g. "Deploy 1/2")
  String askProj;          // project asking (its folder name)
  String askOpt[4];        // option labels, to read
  uint8_t askOptN = 0;
  uint16_t askStuck = 0;   // > 0: not an ask -- askTool has run this many minutes
                           // (the bridge's watch); it closes on that project's next
                           // tool result
  // Claude's last answer (the hook's Stop, "reply" envelope), to read on the
  // your-turn screen; replyId bumps on each
  String replyProj, replyTxt;
  uint32_t replyId = 0;
  // the PC's clock ("clock" envelope): the board's time is set from it;
  // tzOff = the PC's offset from UTC (s); clockOk once one arrived
  long tzOff = 0;
  bool clockOk = false;
  // host timestamp (ms) of the last APPLIED event. Async hooks can deliver out
  // of order, so we drop any event older than this -> a late PostToolUse can't
  // re-assert "running" after the Stop that already ended the turn.
  long long lastTs = 0;
  bool dirty = true;       // renderer should repaint
};

// Where an envelope came from. Index into the hub's transport list order.
enum Src : uint8_t { SRC_USB = 0, SRC_BLE = 1, SRC_WIFI = 2, SRC_REMOTE = 3, SRC_COUNT = 4 };

// One way for a host to reach the device. Every transport carries the same
// messages -- host->device envelopes {"k":kind,"tok":token,"d":{...}} and
// device->host JSON objects {"t":"info"|"open"|"view",...} -- only the framing
// differs (a line per message on the USB serial and WiFi TCP streams, one
// message per GATT write / notify on BLE). See docs/DESIGN.md §3.
class Transport {
public:
  virtual ~Transport() {}
  virtual Src src() const = 0;
  virtual const char *name() const = 0; // "USB" / "BLE" / "WiFi"
  virtual void begin() = 0;
  virtual void loop(uint32_t now) = 0;   // Arduino loop task
  virtual bool up(uint32_t now) const = 0; // a host is attached right now
  virtual void send(const char *json) = 0; // device->host message
  // an authenticated envelope arrived (liveness for connectionless links)
  virtual void seen(uint32_t now) {}
  virtual void bye() {} // the host said it's leaving
};

// Hand one raw envelope to the hub. Safe from any task (NimBLE callbacks run
// on the NimBLE host task): the bytes are copied into a queue and parsed on
// the loop task. Returns false if dropped (queue full / oversized / no heap).
bool submit(const char *data, size_t len, Src src);

// The envelope hub: owns AppState, authenticates and dispatches envelopes
// from every transport, and fans device->host messages out to the links.
class Hub {
public:
  void setToken(const String &t); // call before begin()
  void add(Transport *t);         // register a transport before begin()
  void begin();                   // begin every registered transport
  void loop();                    // pump transports, apply envelopes, push out
  AppState &state();
  void broadcast(const char *json);  // to every transport that's up
  void sendInfo(Transport *to);      // device info (link/WiFi/IP); null = all
  // WiFi control lives behind the hub so any transport's envelope can reach it
  void setWifiHooks(void (*set)(const char *ssid, const char *pass),
                    void (*off)());
  // the internet link's address ("remote" envelope: {"url"} or {"off"})
  void setRemoteHook(void (*set)(const char *url));
  // an "update" envelope from the internet link (net/remote_link.h)
  void setUpdateHook(void (*update)(JsonVariant d));
};

extern Hub hub;

// the focused project's tile data; null when none is picked (or it left the list)
const Project *focusProject();

} // namespace net
