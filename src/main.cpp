#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include "version.h"
#include "hal/display.h" // pulls in TFT_eSPI (GFX free fonts come with LOAD_GFXFF)
#include "hal/storage.h"
#include "hal/touch.h"
#include "hal/led.h"
#include "render/character.h"
#include "net/hub.h"
#include "net/usb_link.h"
#include "net/wifi_link.h"
#include "net/remote_link.h"
#include "app/ctx.h"
#include "app/activity.h"
#include "app/led_language.h"
#include "app/store.h"
#include "app/history.h"
#include "app/power.h"
#include "app/battery.h"
#include "app/pet.h"
#include "ui/theme.h"
#include "ui/text.h"
#include "ui/widgets.h"
#include "screens/layout.h"
#include "screens/home.h"
#include "screens/settings.h"
#include "screens/ask.h"
#include "screens/stats_panel.h"
#include "screens/deck.h"
#include "screens/subs.h"
#include "screens/usage.h"
#include "screens/connect.h"
#include "screens/pet.h"
#include "net/wifi_setup.h"

using namespace app;
using namespace ui;
using namespace screens;

static hal::Display display;
static hal::Storage storage;
static hal::Touch touch;
static hal::Led led;

// The two ways a host (the PC bridge) can reach the buddy. Both carry the
// same envelopes through net::hub; the bridge picks one (USB > WiFi by
// default). WiFi stays powered down until it's given credentials.
static net::UsbTransport usbLink;
static net::WifiTransport wifiLink(storage);
static net::RemoteTransport remoteLink(storage);

// transient animation window (triple-tap easter egg)
static uint32_t dizzyUntil = 0;
// transient hook-driven effect (attention/celebrate/heart), shown for a few sec
static uint32_t fxUntil = 0;
static String fxState;
// power / interaction
static uint32_t lastInteraction = 0;
// activity watchdog: millis of the most recent hook event (any /event POST).
// The running state is hook-driven, so if a turn is interrupted (Esc, a crash, a
// dropped packet) and its closing Stop never arrives, we'd otherwise sit on a
// WORKING clip forever. We fall back to calm once an activity goes silent past
// its plausible runtime. 0 = no event seen yet.
static uint32_t lastEventMs = 0;
static bool screenOn = true, forceRedraw = false, wasTouched = false, haveChar = false;
static bool dimmed = false; // pre-sleep backlight fade is in effect
// triple-tap detection: count taps that arrive in quick succession; any gap
// longer than TAP_GAP_MS restarts the count, so it's a real fast triple-tap.
static uint32_t lastTap = 0;
static int tapCount = 0;
// swipe detection: where the current contact started (screen coords), and
// whether it started on the home screen (a release after closing a menu must
// not read as a home-screen swipe or a pet)
static int16_t pressX = 0, pressY = 0;
static bool pressOnHome = false;
#define SWIPE_MIN_DX 60  // horizontal travel to count as a card swipe
#define SWIPE_MAX_DY 45  // keep it deliberate: mostly-horizontal only
#define SWIPE_MAX_MS 700 // a slow drag is not a swipe
#define TAP_GAP_MS 550 // window for counting a fast triple-tap (was 400)
#define LONG_PRESS_MS 650 // hold time to open Settings (was 900 -> snappier)
// Resistive panels briefly drop below the pressure floor mid-press; without a
// grace that reads as a release, so a held finger looks like a burst of fresh
// taps and the long-press timer never accumulates. Treat the panel as still
// touched for this long after the last solid contact (debounced release).
#define TOUCH_RELEASE_MS 80

// clip-switch sync signal: the busy verb rotates when the animation switches
static uint32_t lastLoops = 0;

// settings / stats screens (long-press to open settings)
static bool settingsOpen = false;
static bool statsOpen = false;
static bool deckOpen = true;       // agents page (Stream Deck style): the start screen
static bool deckShown = false;     // false: the deck repaints in full on its next pass
static int deckPage = 0;
static bool subsOpen = false;      // a tile's Subagentes (its project = the focus)
static bool subsShown = false;     // false: it repaints in full on its next pass
static bool runsOpen = false;      // a session's / subagent's Execuções, over Subagentes
static bool runsShown = false;
static String runsKey;             // which tile (screens::subsKey)
static bool usageOpen = false;     // plan usage gauges ("Métricas" on the deck)
static bool usageShown = false;    // false: it repaints in full on its next pass
static bool usageFromDeck = false; // back goes to the deck (else a project's home)
static bool usageTrends = false;   // showing Tendências, the page before the gauges
static bool usageMap = false;      // showing Atividade, between Tendências and the gauges
static bool replyOpen = false;     // Claude's last answer, from the your-turn screen
static bool petScreen = false;     // Claudinho, the virtual pet ("Claudinho" on the deck)
static bool askOpen = false;       // notice: a permission prompt / question in Claude
static uint32_t askShownAt = 0;    // for the auto-dismiss timeout
static bool connOpen = false;      // connection setup: WiFi on the CYD
static bool connShown = false;     // false: it repaints in full on its next pass
static bool connAuto = false;      // opened because nobody connected (not a tap)
static ConnView conn;
#define ASK_MS 600000UL // a notice nobody closed, and no event closed: gone after 10 min
static uint32_t pressStart = 0;
static bool longFired = false;

#define SCREEN_OFF_MS 30000UL
#define BUSY_OFF_MS 180000UL // while Claude works: longer leash, then sleep too
#define PRESLEEP_MS 8000UL // dim the backlight this long before the full cut-off
#define AUTO_SLEEP_MS 3600000UL // dark + no events this long -> deep sleep

// ---- enrichment state -------------------------------------------------------
// "Quiet" (Do Not Disturb): a single on/off Settings toggle. When on, the RGB
// LED is silenced and the screen never auto-wakes for a nudge/reaction (only a
// touch wakes it). Off = normal. dnd / brightness / intensity live in app::ctx
// (the settings screen renders them; the loop below writes them).
static bool ledSilenced() { return ctx.dnd; }
static bool autoWakeBlocked() { return ctx.dnd; }
// "Your turn" waiting nudge: when Claude hands the turn back and idles, the LED
// (and eventually the screen) escalate the longer you don't respond.
static uint32_t waitStart = 0;     // millis the current wait began (0 = none)
static uint32_t lastWaitId = 0;    // edge-detect a fresh wait from the hook
static uint32_t lastNudgeWake = 0; // throttle escalated screen wakes
// "Got it": the user can tap to dismiss the current "your turn" episode without
// going back to Claude. The device drops straight back to idle (LED off, calm
// home screen) and stops nudging. Bound to the wait episode: a fresh wait (new
// waitId) re-arms the full escalation.
static bool waitAcked = false;
// Rollover-safe deadline check: millis() wraps every ~49.7 days, and this is an
// always-plugged-in desk gadget, so absolute compares against a deadline would
// glitch once per wrap. Signed difference is correct across the wrap.
static inline bool timeBefore(uint32_t a, uint32_t b) {
  return (int32_t)(a - b) < 0;
}
static const char *stateName(uint32_t now) {
  net::AppState &s = net::hub.state();
  if (timeBefore(now, fxUntil))
    return fxState.c_str(); // transient hook effect (attention/celebrate/heart)
  if (timeBefore(now, dizzyUntil))
    return "dizzy";
  if (!s.linkUp) // no bridge attached = Claude isn't in use -> the buddy naps
    return "sleep";
  if (const net::Project *p = net::focusProject()) { // a tile's own sessions
    if (p->working)
      return p->clip.length() ? p->clip.c_str() : "busy";
    return p->waiting && !waitAcked ? "attention" : "idle";
  }
  if (s.running > 0)
    return s.act.length() ? s.act.c_str() : "busy"; // tool-specific clip, else carousel
  if (s.waiting && !waitAcked)
    return "attention"; // Claude handed the turn back -> sticky "your turn" nudge
  if (s.total > 0)
    return "idle"; // (acknowledged waits land here too: dark LED, calm home)
  return "sleep";
}

// whose numbers home shows ("" = every project); the odometers snap, not roll
static void setFocus(const String &name) {
  net::hub.state().focus = name;
  seedStats();
}

// tell the bridge which project's subagents to send ("" = none: it stops)
static void sendView(const String &proj) {
  JsonDocument d;
  d["t"] = "view";
  d["p"] = proj;
  char j[96];
  serializeJson(d, j, sizeof(j));
  net::hub.broadcast(j);
}

static void closeSubs() {
  if (subsOpen || runsOpen)
    sendView("");
  subsOpen = subsShown = runsOpen = runsShown = false;
}

// ---- connection setup (screens/connect.h): WiFi set up on the CYD itself
//      (or the USB cable); offered when nobody connects, or from the agents
//      page's header ----
static uint32_t connJoinAt = 0; // millis() the picked network was handed over

static void openConnect(bool automatic) {
  conn = ConnView();
  connOpen = true;
  connAuto = automatic;
  connShown = false;
}

static void closeConnect() {
  net::wifisetup::end();
  connOpen = false;
  setFocus("");
  usageOpen = false;
  deckOpen = true;
  deckShown = false; // back on the agents page, painted in full
}

// the pick goes where the USB "wifi" command goes: stored + joined
static void joinPicked(uint32_t now) {
  net::wifisetup::end();
  wifiLink.configure(conn.ssid.c_str(), conn.pass.c_str());
  conn.step = CONN_WIFI_JOIN;
  conn.wifiFailed = false;
  connJoinAt = now;
}

static void runConnect(uint32_t now, bool tap, int tx, int ty) {
  net::AppState &s = net::hub.state();
  ConnStep was = conn.step;
  bool full = false, part = false, bottom = tap && inRect(connBottomBtn, tx, ty);
  switch (conn.step) {
  case CONN_CHOOSE:
    if (connAuto && s.linkUp) { // the PC showed up after all
      closeConnect();
      return;
    }
    if (tap && inRect(connWifiBtn, tx, ty)) {
      net::wifisetup::scan();
      conn.scanning = true;
      conn.page = 0;
      conn.step = CONN_WIFI_LIST;
    } else if (bottom) {
      closeConnect();
      return;
    }
    break;
  case CONN_WIFI_LIST: {
    bool sc = net::wifisetup::scanning();
    if (sc != conn.scanning) {
      conn.scanning = sc;
      full = true;
    }
    if (bottom) {
      net::wifisetup::end();
      conn.step = CONN_CHOOSE;
      break;
    }
    if (sc || !tap)
      break;
    int rows = connListRows(), n = net::wifisetup::count();
    if (inRect(connMoreBtn, tx, ty)) {
      if ((conn.page + 1) * rows < n) {
        conn.page++;
      } else { // past the last screenful: look again
        conn.page = 0;
        net::wifisetup::scan();
        conn.scanning = true;
      }
      full = true;
    } else if (connNetAt(conn, tx, ty) >= 0) {
      const net::wifisetup::Net &w = net::wifisetup::net(connNetAt(conn, tx, ty));
      conn.ssid = w.ssid;
      conn.pass = "";
      conn.kb = 0;
      if (w.open)
        joinPicked(now);
      else
        conn.step = CONN_WIFI_PASS;
    }
    break;
  }
  case CONN_WIFI_PASS: {
    if (!tap)
      break;
    if (inRect(connBackBtn, tx, ty)) {
      conn.step = CONN_WIFI_LIST;
      break;
    }
    int k = connKeyAt(conn, tx, ty);
    if (k == KEY_SHIFT || k == KEY_MODE) {
      conn.kb = k == KEY_MODE ? (conn.kb == 2 ? 0 : 2) : (conn.kb == 1 ? 0 : 1);
      full = true;
    } else if (k == KEY_BACK) {
      part = conn.pass.length() > 0;
      if (part)
        conn.pass.remove(conn.pass.length() - 1);
    } else if (k == KEY_OK) {
      if (conn.pass.length())
        joinPicked(now);
    } else if (k && conn.pass.length() < 64) {
      conn.pass += (char)k;
      part = true;
      if (conn.kb == 1) { // a capital is one letter, like a phone's shift
        conn.kb = 0;
        full = true;
      }
    }
    break;
  }
  case CONN_WIFI_JOIN:
    if (s.wifi == "up") {
      conn.step = CONN_DONE;
      break;
    }
    if (!conn.wifiFailed && now - connJoinAt > 25000) {
      conn.wifiFailed = true; // still not in: wrong password, or out of reach
      part = true;
    }
    if (bottom) {
      conn.step = conn.wifiFailed && conn.pass.length() ? CONN_WIFI_PASS : CONN_CHOOSE;
      conn.wifiFailed = false;
    }
    break;
  case CONN_DONE:
    if (bottom) {
      closeConnect();
      return;
    }
    break;
  }
  full |= !connShown || conn.step != was;
  if (full || part) {
    renderConnect(conn, full);
    connShown = true;
  }
}

// ---- Claudinho's clock (s): the PC's time once it came; before that the time
//      he was saved at, carried on by the uptime (unplugged, he only pauses) ----
static uint32_t petBase = 0;
static uint32_t petSec() {
  return net::hub.state().clockOk ? (uint32_t)time(nullptr) : petBase + millis() / 1000;
}
static int petHour() { // local, -1 before the PC's time
  const net::AppState &s = net::hub.state();
  if (!s.clockOk)
    return -1;
  long d = ((long)(time(nullptr) + s.tzOff) % 86400 + 86400) % 86400;
  return d / 3600;
}
// shortcut: a whole blob every 10 min (he changes every minute), forced at the
// natural pauses; NVS wear-levels it
static void petSave(bool force) {
  static uint32_t at = 0;
  if (!force && millis() - at < 600000UL)
    return;
  at = millis();
  storage.putBytes("pet", &app::pet, sizeof app::pet);
}

static const char *stateName(uint32_t now);
// back from the pet: Clawd's clip is the screen's again
static void closePet(uint32_t now) {
  petScreen = false;
  petSave(true);
  if (haveChar)
    render::character.setState(stateName(now));
}

static int effectiveBright(); // ambient-light section below

// Screen on: back to full CPU speed and light the backlight. Every wake path
// (touch, BOOT key, fx/ask events, fresh work, nudge) goes through here; each
// call site still sets its own gesture/redraw bookkeeping.
static void wakeScreen() {
  screenOn = true;
  setCpuFrequencyMhz(240);
  display.backlight(true);
}

static void handleSettingsTap(int x, int y) {
  for (int i = 0; i < 6; i++) {
    if (!inRect(setBtns[i], x, y))
      continue;
    if (i == 0) { // power off -> deep sleep (tap screen / RST to wake)
      powerOff(display, touch, led, storage); // does not return
    } else if (i == 1) { // open the stats panel
      settingsOpen = false;
      statsOpen = true;
      renderStats(true);
    } else if (i == 2) { // toggle Quiet / Do Not Disturb (persisted)
      ctx.dnd = !ctx.dnd;
      storage.putInt("dnd", ctx.dnd ? 1 : 0);
      if (ctx.dnd)
        led.off(); // apply the LED silence immediately
      renderSettings();
    } else if (i == 3) { // cycle 100 -> 70 -> 40 -> auto (LDR night-dim)
      if (ctx.autoDim) {
        ctx.autoDim = false;
        ctx.brightPct = 100;
      } else if (ctx.brightPct > 70) {
        ctx.brightPct = 70;
      } else if (ctx.brightPct > 40) {
        ctx.brightPct = 40;
      } else {
        ctx.autoDim = true;
        ctx.brightPct = 100;
      }
      display.setBrightness(effectiveBright());
      display.backlight(true); // apply immediately
      storage.putInt("bright", ctx.brightPct);
      storage.putInt("adim", ctx.autoDim ? 1 : 0);
      renderSettings();
    } else if (i == 4) { // recalibrate touch (shows visible targets)
      settingsOpen = false;
      touch.calibrate(display);
      forceRedraw = true;
    } else { // close (i == 5)
      settingsOpen = false;
      forceRedraw = true;
    }
    return;
  }
}

// ---- ambient light: the CYD's onboard photo-transistor (GPIO34, ADC1). Its
// pull-up wins in the dark (reading rises toward 4095) and light pulls the pin
// low. Coarse, but plenty to tell "lights on" from "lights out". When
// "Brightness: auto" is selected, a dark room caps the backlight at a night
// level (and softens the LED) so the buddy doesn't glare from the desk;
// hysteresis + a ~3 s EMA keep a waved hand or a screen flicker from toggling.
#define LDR_PIN 34
#define LDR_DARK 3000 // EMA above this = the room went dark
#define LDR_LIT 2200  // must fall back below this to count as lit again
#define NIGHT_PCT 25  // backlight cap while dark
// low battery (on the cell, no charger): the backlight -- the biggest draw --
// is capped, and the screen goes dark after LOW_SCREEN_MS without a touch
#define LOW_BATT_PCT 20
#define LOW_BRIGHT_PCT 40
#define LOW_SCREEN_MS 120000UL
static bool lowBattery() {
  return !battery::onCable() && !battery::charging() && battery::percent() <= LOW_BATT_PCT;
}
static bool roomDark = false;
static int effectiveBright() {
  int b = (ctx.autoDim && roomDark && ctx.brightPct > NIGHT_PCT) ? NIGHT_PCT : ctx.brightPct;
  return lowBattery() && b > LOW_BRIGHT_PCT ? LOW_BRIGHT_PCT : b;
}
static void pollAmbient(uint32_t now) {
  static uint32_t lastSample = 0;
  static int ema = -1;
  if (now - lastSample < 500)
    return;
  lastSample = now;
  int v = analogRead(LDR_PIN);
  ema = (ema < 0) ? v : ema + (v - ema) / 6; // ~3 s time constant at 2 Hz
  bool dark = roomDark ? (ema > LDR_LIT) : (ema > LDR_DARK); // hysteresis
  if (dark == roomDark)
    return;
  roomDark = dark;
  Serial.printf("[ldr] ema=%d -> %s\n", ema, dark ? "dark" : "lit");
  led.setBrightness(dark && ctx.autoDim ? 5 : 10);
  display.setBrightness(effectiveBright()); // future wakes use the new level
  if (screenOn && !dimmed)
    display.glideTo(effectiveBright()); // and a lit screen eases to it now
}

// ---- BOOT button (GPIO0): the board's spare physical key. A short press wakes
// the screen or acknowledges a "your turn" nudge (same as tapping "Got it");
// holding it toggles Quiet with a one-blink LED cue (red = quiet on, green =
// back to normal). Handy when tapping the resistive panel is inconvenient.
#define BTN_PIN 0
#define BTN_DEBOUNCE_MS 30
static void pollBootButton(uint32_t now) {
  static bool raw = false, held = false, fired = false;
  static uint32_t edgeAt = 0, downAt = 0;
  bool r = digitalRead(BTN_PIN) == LOW;
  if (r != raw) {
    raw = r;
    edgeAt = now;
  }
  if (now - edgeAt < BTN_DEBOUNCE_MS)
    return; // still bouncing
  if (raw == held) {
    // stable, unchanged; a hold past the long-press point toggles Quiet once
    if (held && !fired && now - downAt >= LONG_PRESS_MS) {
      fired = true;
      ctx.dnd = !ctx.dnd;
      storage.putInt("dnd", ctx.dnd ? 1 : 0);
      led.set(ctx.dnd, !ctx.dnd, false); // cue: red = quiet on, green = off
      delay(120);
      led.off(); // the next driveLed tick repaints the proper state
      if (settingsOpen)
        renderSettings(); // refresh the Quiet row if it's on screen
      lastInteraction = now;
    }
    return;
  }
  held = raw;
  if (held) {
    downAt = now;
    fired = false;
    return;
  }
  if (fired)
    return; // this release ends the long-press; no short action too
  lastInteraction = now;
  if (!screenOn) { // short press: wake ...
    wakeScreen();
    forceRedraw = true;
  } else if (net::hub.state().waiting && !waitAcked) { // ... or "Got it"
    waitAcked = true;
    forceRedraw = true;
  }
}

// ---- software battery gauge: integrate the draw model and repaint the
// top-bar glyph when its bucket moves. The device deliberately runs until the
// cell actually dies (the brownout is the gauge's calibration + cycle-end
// signal; the module's protection board guards the cell) -- so near the end
// we just checkpoint everything more often to shrink the loss window.
// The PC asked for a restart (orientation, a WiFi update): a cold boot, so the
// counters go to NVS first.
static void restartNow() {
  saveStatsIfChanged(storage, true);
  historySaveIfChanged(storage, true);
  battery::saveIfChanged(true);
  petSave(true);
  delay(300); // let the answer leave
  ESP.restart();
}

// The screen while the PC sends an update over WiFi; the old screen comes back
// if nothing was written.
static void otaProgress(const char *what, int pct) {
  if (!screenOn)
    wakeScreen();
  renderUpdating(what, pct);
  if (pct < 0)
    forceRedraw = true;
}

static void pollBattery(uint32_t now) {
  battery::setWifi(net::hub.state().wifi != "off"); // joined or still joining
  // a USB host means USB power; a dumb charger (no data) only via IO35 (mode 2)
  battery::setOnUsb(net::hub.state().links.indexOf("USB") >= 0);
  battery::tick(now, screenOn, effectiveBright());
  if (screenOn && !settingsOpen && !statsOpen && !askOpen && !usageOpen && !connOpen && !petScreen)
    renderBatteryIfChanged(); // home, Agentes, Subagentes, Execuções: same top-bar cell
  static bool wasLow = false;
  if (lowBattery() != wasLow) { // into / out of the economy: the backlight follows
    wasLow = !wasLow;
    display.setBrightness(effectiveBright());
    if (screenOn && !dimmed)
      display.glideTo(effectiveBright());
  }
  // a measured cell this low: shut down cleanly instead of browning out
  if (battery::measured() && !battery::onCable() && !battery::charging() &&
      battery::percent() <= 2)
    powerOff(display, touch, led, storage, "Bateria fraca"); // does not return
  static uint32_t lastLowSave = 0;
  if (!battery::onCable() && battery::percent() <= 3 &&
      now - lastLowSave > 60000) {
    lastLowSave = now; // imminent brownout: keep the counters fresh in NVS
    saveStatsIfChanged(storage, true);
    historySaveIfChanged(storage, true);
    battery::saveIfChanged(true);
  }
}

void setup() {
  // USB is also a host link: a whole ~400 B envelope must fit the RX buffer
  // while the loop is busy (a card slide blocks ~250 ms). Set before begin().
  Serial.setRxBufferSize(2048); // room for one 1.5 KB envelope + slack
  Serial.begin(115200);
  delay(200);
  Serial.println("\n[CYD Buddy] v" FW_VERSION " USB / WiFi + official Clawd character");

  // the orientation the PC picked ("orient" envelope -> NVS "rot"): 1 lying
  // down (the default), 0 standing, 3 / 2 the same upside down; every layout
  // follows the panel's size
  storage.begin();
  int rot = storage.getInt("rot", 1);
  if (rot < 0 || rot > 3)
    rot = 1;
  net::hub.state().rot = rot;
  display.begin(rot);
  ui::begin(display);
  render::layoutRegion(ui::landscape());
  touch.begin(display, storage);
  led.begin();
  pinMode(BTN_PIN, INPUT_PULLUP); // BOOT key doubles as a runtime button
  computeButtons(display.tft());

  // restore persisted prefs (Quiet/DND + backlight brightness); migrate the old
  // 3-level "quiet" key (>=1 -> on) for anyone upgrading.
  ctx.dnd = storage.getInt("dnd", storage.getInt("quiet", 0) >= 1 ? 1 : 0) != 0;
  ctx.brightPct = storage.getInt("bright", 100);
  ctx.autoDim = storage.getInt("adim", 0) != 0;
  display.setBrightness(effectiveBright());
  display.backlight(true);

  net::hub.setToken(loadOrCreateToken(storage));
  // also shown at the bottom of Settings; the serial copy is for a first
  // setup over USB (pio device monitor)
  Serial.printf("[hub] token=%s\n", net::hub.state().token.c_str());

  // restore the last stats snapshot so a replug shows the previous numbers
  // immediately (the next hook event re-asserts the authoritative totals).
  restoreStats(storage);
  historyRestore(storage);
  battery::begin(storage); // software fuel gauge (docs/battery-gauge-spec.md)
  // Claudinho: as he was saved, or a new egg on a made-up clock (moved onto
  // the PC's time when it comes, app::petRebase)
  if (!storage.getBytes("pet", &app::pet, sizeof app::pet) || app::pet.magic != app::PET_MAGIC)
    app::petReset(1000);
  app::petSeed(esp_random());
  petBase = app::pet.t;
  net::hub.state().batt = battery::mode();
  // seed the odometer counters from the restored values so they read true at
  // once instead of rolling up from zero on the first frame after the bridge
  // connects.
  seedStats();

  // The character's 72 KB sprite is the largest single allocation, so it goes
  // first; the WiFi radio (when configured) takes its heap after.
  haveChar = render::character.begin(display, "/clawd");
  Serial.printf("char=%d\n", haveChar);

  net::hub.add(&usbLink);
  net::hub.add(&wifiLink);
  net::hub.add(&remoteLink);
  net::hub.setRemoteHook([](const char *url) { remoteLink.configure(url); });
  net::hub.setUpdateHook([](JsonVariant d) { remoteLink.requestUpdate(d); });
  remoteLink.setOtaProgress(otaProgress);
  net::hub.setWifiHooks(
      [](const char *ssid, const char *pass) { wifiLink.configure(ssid, pass); },
      [] { wifiLink.off(); });
  wifiLink.setOtaProgress(otaProgress);
  net::hub.begin(); // WiFi joins if it has credentials

  display.tft().fillScreen(TFT_BLACK);
  renderStatic(stateName(millis()));
  if (haveChar)
    render::character.setState(stateName(millis()));
  lastInteraction = millis();
}

void loop() {
  uint32_t now = millis();
  static uint32_t passAt = 0; // a slow pass is a stretch where taps go unread
  if (passAt && now - passAt > net::hub.state().loopMax)
    net::hub.state().loopMax = now - passAt;
  passAt = now;
  net::hub.loop();
  net::AppState &s = net::hub.state();
  display.tick(now); // step any backlight glide (pre-sleep fade, auto-dim)
  pollAmbient(now);  // ambient-light night-dim ("Brightness: auto")
  pollBattery(now);  // battery gauge tick + glyph + low-battery guard

  // Mirror the latest counters to NVS (throttled + only-on-change) so an unplug
  // restores them on the next boot. Runs before any early return below so it
  // still ticks while the screen is asleep or a menu/panel is open.
  saveStatsIfChanged(storage, false);
  historyNote(s.date, s.tokens); // per-day ring for the trends card
  historySaveIfChanged(storage, false);

  // ---- Claudinho lives on whatever screen is up ----
  uint32_t psec = petSec();
  int phour = petHour();
  if (s.clockOk && app::pet.t < 1600000000u) // still on the made-up clock
    app::petRebase(psec);
  if (petService(now, psec, phour) && deckOpen)
    deckShown = false; // his bubble / the button's dot changed
  petSave(false);
  // a day closed inside the plan's 5-hour limit is worth a biscuit.
  // shortcut: tracked in RAM, so a restart that day forgoes it
  static String limDay;
  static int limMax = -1;
  static long limTok = 0;
  if (s.date.length() == 10 && s.date != limDay) {
    if (limDay.length() && limTok > 0 && limMax >= 0 && limMax < 100)
      petSay(app::petDayInLimit(limDay.c_str()), now);
    limDay = s.date;
    limMax = -1;
  }
  if (s.useSession.pct > limMax)
    limMax = s.useSession.pct;
  limTok = s.tokens;

  // ---- the PC picked a screen orientation ("orient"): keep it, say so, and
  //      restart into it (every layout is chosen at boot) ----
  if (s.rotReq >= 0) {
    int r = s.rotReq;
    s.rotReq = -1;
    bool change = r != s.rot;
    storage.putInt("rot", r);
    s.rot = r;
    net::hub.sendInfo(nullptr);
    if (change)
      restartNow();
  }
  if (s.restartReq) // a WiFi update was written (net/ota.cpp)
    restartNow();
  // ---- the PC says whether a cell is fitted ("batt"): kept in NVS ----
  if (s.battReq >= 0) {
    battery::setMode(s.battReq);
    s.batt = s.battReq;
    s.battReq = -1;
    net::hub.sendInfo(nullptr);
  }

  // ---- transient hook effect (attention/celebrate/heart): edge-trigger once
  //      per event; wakes the screen so a "needs you" / "done" isn't missed ----
  static uint32_t lastFxId = 0;
  if (s.fxId != lastFxId) {
    lastFxId = s.fxId;
    bool needsYou = s.fx == "attention" || s.fx == "notification";
    // Claudinho reacts to the work: a commit earns a biscuit, tests cheer or worry him
    if (s.fxLbl == "COMMIT")
      petSay(app::petCommit(), now);
    else if (s.fxLbl == "TESTES OK" || s.fxLbl == "TESTE FALHOU")
      petSay(app::petTests(s.fxLbl == "TESTES OK", psec), now);
    if (needsYou && !connOpen && (deckOpen || usageOpen || petScreen || s.focus.length())) {
      // Claude needs you: to that project's home, where the alert is
      if (petScreen)
        closePet(now);
      deckOpen = deckShown = usageOpen = false;
      closeSubs();
      setFocus(s.project);
      lastInteraction = now;
    }
    if (!s.focus.length() || s.project == s.focus) { // not another project's
      fxState = s.fx;
      fxUntil = now + (s.fx == "attention" ? 5000UL : 3000UL);
      forceRedraw = true;
    }
    if (!screenOn && !autoWakeBlocked()) { // DND: react silently, don't wake
      wakeScreen();
      lastInteraction = now;
      wasTouched = true; // this wake isn't a tap
      pressStart = now;
      longFired = true;  // don't let a coincident touch fire a long-press
    }
  }

  // ---- Claude is asking (permission or a question): show the notice and wake
  //      the screen; the answer is given in Claude
  static uint32_t lastAskId = 0;
  if (s.askId != lastAskId) {
    lastAskId = s.askId;
    askOpen = true;
    replyOpen = false;
    askShownAt = now;
    // the deck / usage page come back after it
    settingsOpen = statsOpen = deckShown = usageShown = connShown = false;
    subsShown = runsShown = false;
    if (!screenOn)
      wakeScreen();
    lastInteraction = now;
    wasTouched = true;
    pressStart = now;
    longFired = true;
    renderAsk();
  }

  // ---- Claude's answer came: the your-turn screen gets its "Resposta" button
  static uint32_t lastReplyId = 0;
  if (s.replyId != lastReplyId) {
    lastReplyId = s.replyId;
    forceRedraw = true;
  }

  // ---- "your turn" waiting nudge: stamp when a fresh wait began (waitId edge),
  //      so the LED and (past a threshold) the screen escalate the longer the
  //      turn sits with you. Cleared the moment Claude resumes. ----
  if (s.waitId != lastWaitId) {
    lastWaitId = s.waitId;
    waitStart = now;
    waitAcked = false; // a fresh "your turn" re-arms the full nudge
  }
  if (!s.waiting)
    waitStart = 0;

  // ---- activity watchdog: stamp the time of every hook event (actSeq bumps on
  //      each /event). If we're "running" but the current activity has gone quiet
  //      longer than it could plausibly still be working, the closing event never
  //      came (interrupted turn / crash / lost packet) -> abandon it so we fall
  //      back to calm. The next real event re-arms running cleanly. ----
  static uint32_t lastEventSeq = 0;
  if (s.actSeq != lastEventSeq) {
    lastEventSeq = s.actSeq;
    lastEventMs = now;
    if (phour >= 0 && phour < 5) // working past midnight: an achievement
      app::petLateNight();
  }
  if (s.running > 0 && lastEventMs &&
      now - lastEventMs > actTimeout(s.act.length() ? s.act.c_str() : "busy")) {
    s.running = 0; // stale activity: stop pretending Claude is still working
    s.act = "";
    s.dirty = true;
  }

  // Track the session's start (total 0->1 edge) every loop -- even while asleep,
  // so a session that begins during sleep stamps the real start, not wake time.
  static int prevTotal = 0;
  if (s.total > 0 && prevTotal == 0)
    ctx.sessionStart = now;
  else if (s.total == 0)
    ctx.sessionStart = 0;
  prevTotal = s.total;
  // three hours into a session, Claudinho suggests a break (again hourly)
  static uint32_t breakAt = 0;
  if (ctx.sessionStart && now - ctx.sessionStart > 3 * 3600000UL &&
      (!breakAt || now - breakAt > 3600000UL)) {
    breakAt = now;
    petSay(app::MSG_BREAK, now);
  }

  pollBootButton(now); // physical key: works with the screen on or off

  // low battery: the screen goes dark sooner (a touch or Claude wakes it)
  if (screenOn && lowBattery() && !askOpen && now - lastInteraction > LOW_SCREEN_MS) {
    screenOn = false;
    display.backlight(false);
    setCpuFrequencyMhz(80); // WiFi's floor; wakeScreen() restores 240
  }

  // While asleep, skip the full (filtered) touch read -- the wake check below
  // uses the lighter rawPressed(), so this drops a second SPI touch transaction
  // from every idle loop.
  int16_t tx = 0, ty = 0;
  bool tRaw = screenOn ? touch.read(tx, ty) : false;
  // Release debounce: ride through a brief mid-press pressure dropout (reusing the
  // last solid coords) so a hold stays ONE continuous contact -- fixes long-press
  // not registering and stops a single tap splitting into several.
  static uint32_t lastContactMs = 0;
  static int16_t heldX = 0, heldY = 0;
  if (tRaw) { lastContactMs = now; heldX = tx; heldY = ty; }
  bool t = tRaw;
  if (screenOn && !tRaw && lastContactMs && now - lastContactMs < TOUCH_RELEASE_MS) {
    t = true;
    tx = heldX;
    ty = heldY;
  }

  // ---- asleep: a touch, Claude STARTING work, or an escalated "your turn"
  //      nudge wakes us (once per wait, unless DND); else stay dark ----
  // Wake-on-work is EDGE-triggered (idle -> working), not level: the screen
  // now sleeps during long work sessions too (BUSY_OFF_MS), and a level test
  // would relight it the moment it dozed off.
  static int prevRunning = 0;
  bool runStarted = s.running > 0 && prevRunning == 0;
  prevRunning = s.running;
  if (!screenOn) {
    bool nudgeWake = s.waiting && !autoWakeBlocked() && !waitAcked && waitStart &&
                     (now - waitStart > 45000) &&
                     timeBefore(lastNudgeWake, waitStart);
    if (touch.rawPressed() || runStarted || nudgeWake) {
      if (nudgeWake)
        lastNudgeWake = now; // fire the screen-wake just once per wait episode
      wakeScreen();
      lastInteraction = now;
      forceRedraw = true;
      wasTouched = true; // consume this contact, don't fire a tap
      pressStart = now;  // reset the hold timer so the held wake-touch isn't
      longFired = true;  // mistaken for a long-press (was popping open Settings)
    } else {
      led.off(); // screen is dark -> keep the LED off too (no RGB while asleep)
      wasTouched = false;
      // auto deep sleep: a long stretch with no touch AND no hook activity
      // means there is nothing to dashboard -- stop burning ~100 mA on a dark
      // idle loop and drop to ~10 mA deep sleep (tap to wake). A deep-sleeping
      // board can't be woken over BLE, so the leash is long: any Claude event
      // inside the hour still lights the screen the moment work starts.
      bool noTouch = now - lastInteraction > AUTO_SLEEP_MS;
      bool noEvents = lastEventMs == 0 ? now > AUTO_SLEEP_MS
                                       : now - lastEventMs > AUTO_SLEEP_MS;
      if (noTouch && noEvents)
        powerOff(display, touch, led, storage, "Sono automático"); // does not return
      // idle throttle: ~25 Hz is plenty to catch a tap or an incoming event,
      // and runs the (otherwise idle) loop body 4x less often than before
      delay(40);
      return;
    }
  }

  // ---- edge-detected tap ----
  bool tap = t && !wasTouched;
  if (tap) {
    pressStart = now;
    longFired = false;
    pressX = tx; // remember where the contact began, for swipe/pet detection
    pressY = ty;
    pressOnHome = !(settingsOpen || statsOpen || askOpen || replyOpen);
  }

  // ---- a full-screen mode left idle past the timeout closes back to home,
  //      so the backlight still powers down if the user walks away from it ----
  if ((settingsOpen || statsOpen) && now - lastInteraction > SCREEN_OFF_MS) {
    settingsOpen = statsOpen = false;
    forceRedraw = true;
  }
  // ---- the agents page is the start screen: the all-projects home left
  //      alone drifts back, a picked project's home stays until its sessions
  //      leave the list ----
  if (!deckOpen && !usageOpen && !connOpen && !settingsOpen && !statsOpen &&
      !askOpen && !replyOpen && !subsOpen && !runsOpen && !petScreen && !t &&
      (s.focus.length() ? !net::focusProject()
                        : now - lastInteraction > SCREEN_OFF_MS)) {
    setFocus("");
    deckOpen = true;
  }

  // ---- the notice: "Entendi" closes it, and so does Claude moving on (the
  //      answer was given there); a long question's own pages take their taps ----
  if (askOpen) {
    if (tap && askPageTap(tx, ty)) {
      lastInteraction = now;
    } else if ((tap && inRect(termBtn, tx, ty)) || s.askDone == s.askId ||
               now - askShownAt > ASK_MS) {
      askOpen = false;
      forceRedraw = true;
      lastInteraction = now;
    }
    wasTouched = t;
    delay(5);
    return;
  }

  // ---- Claude's last answer: a tap on the text pages it, Voltar (or a long
  //      stretch untouched) goes back to the your-turn screen ----
  if (replyOpen) {
    if (tap) {
      lastInteraction = now;
      if (!replyTap(tx, ty)) {
        replyOpen = false;
        forceRedraw = true;
      }
    } else if (now - lastInteraction > 4 * SCREEN_OFF_MS) {
      replyOpen = false;
      forceRedraw = true;
    }
    wasTouched = t;
    delay(5);
    return;
  }

  // ---- settings menu mode ----
  if (settingsOpen) {
    if (tap) {
      lastInteraction = now;
      handleSettingsTap(tx, ty);
    }
    wasTouched = t;
    // repaint on request, or when WiFi / the links moved (the WiFi line shows
    // "connecting..." until the address arrives)
    static uint32_t shownNet = 0;
    if (settingsOpen && (forceRedraw || s.netSeq != shownNet)) {
      forceRedraw = false;
      shownNet = s.netSeq;
      renderSettings();
    }
    delay(5);
    return;
  }

  // ---- stats panel mode (tap anywhere to close; live-refresh values ~1s) ----
  if (statsOpen) {
    if (tap) {
      statsOpen = false;
      forceRedraw = true;
      lastInteraction = now;
    } else {
      static uint32_t lastStatsRefresh = 0;
      if (now - lastStatsRefresh > 1000) {
        lastStatsRefresh = now;
        renderStats(false); // redraw only the value cells (session timer, heap…)
      }
    }
    wasTouched = t;
    delay(5);
    return;
  }

  // ---- nobody connected in the first 30 s after boot: offer Bluetooth / WiFi
  //      (once; later the agents page's header opens it) ----
  static bool everLinked = false, offered = false;
  everLinked |= s.linkUp;
  if (!everLinked && !offered && now > 30000 && !connOpen) {
    offered = true;
    openConnect(true);
  }
  if (connOpen) {
    runConnect(now, tap, tx, ty);
    if (tap)
      lastInteraction = now;
    wasTouched = t;
    delay(5);
    return;
  }

  // ---- Claudinho: his pages take every touch (a hold is a long pet, not
  //      Settings); leaving goes back to the agents page ----
  if (petScreen) {
    if (tap)
      lastInteraction = now;
    PetInput in = {tap, !t && wasTouched, t ? tx : heldX, t ? ty : heldY, pressX, pressY, pressStart};
    bool full = forceRedraw;
    forceRedraw = false;
    if (!petLoop(now, psec, phour, in, full)) {
      closePet(now);
      deckOpen = true; // deckShown is false: painted in full
    }
    wasTouched = t;
    delay(5);
    return;
  }

  // ---- long-press (hold) opens Settings, from the agents and usage pages too
  //      (their blocks below return early). The release then lands in
  //      Settings, so it can't also pick a tile or count as a swipe. ----
  if (t && !longFired && now - pressStart > LONG_PRESS_MS) {
    longFired = true;
    settingsOpen = true;
    deckShown = usageShown = subsShown = runsShown = false; // in full when Settings closes
    lastInteraction = now;
    wasTouched = t;
    renderSettings();
    delay(5);
    return;
  }

  // ---- agents page (Stream Deck style): a tile opens home for that project
  //      alone; "Métricas" or a leftward swipe opens the plan usage gauges;
  //      "Próxima" or a rightward swipe turns the page. Repaints only the
  //      tiles when the project list changes. ----
  if (deckOpen) {
    static uint32_t shownProj = 0;
    static bool shownLink = false;
    int pages = deckPages();
    if (deckPage >= pages)
      deckPage = 0;
    if (!deckShown) {
      deckShown = true;
      renderDeck(deckPage, true);
      shownProj = s.projSeq;
      shownLink = s.linkUp;
    }
    if (tap && ty < HEAD_H) { // the header ("sem PC" when alone): connect
      openConnect(false);
      lastInteraction = now;
      wasTouched = t;
      delay(5);
      return;
    }
    bool closeDeck = false, turn = false;
    int picked = -1;
    if (tap && inRect(deckPetBtn, tx, ty)) { // Claudinho
      deckOpen = deckShown = false;
      petScreen = true;
      petOpen();
      lastInteraction = now;
      wasTouched = t;
      delay(5);
      return;
    }
    if (tap && inRect(deckHomeBtn, tx, ty))
      closeDeck = true;
    else if (tap && pages > 1 && inRect(deckNextBtn, tx, ty))
      turn = true;
    else if (!t && wasTouched) { // release: swipe, or a still tap on a tile?
      int dx = heldX - pressX, dy = heldY - pressY;
      if (abs(dx) >= SWIPE_MIN_DX && abs(dy) <= SWIPE_MAX_DY &&
          now - pressStart < SWIPE_MAX_MS) {
        if (dx < 0)
          closeDeck = true;
        else if (pages > 1)
          turn = true;
      } else if (abs(dx) < 20 && abs(dy) < 20) { // resistive taps drift a bit
        picked = deckTileAt(deckPage, pressX, pressY);
      }
    }
    if (tap)
      lastInteraction = now;
    if (picked >= 0) { // its sessions and subagents (the bridge sends them)
      setFocus(s.proj[picked].name);
      sendView(s.proj[picked].name);
      deckOpen = deckShown = false;
      subsOpen = true; // painted in full on the next pass
    } else if (closeDeck) {
      deckOpen = deckShown = usageShown = usageTrends = usageMap = false;
      usageOpen = usageFromDeck = true; // painted in full on the next pass
    } else if (turn) {
      deckPage = (deckPage + 1) % pages;
      renderDeck(deckPage, true);
      shownProj = s.projSeq;
    } else if (s.projSeq != shownProj || s.linkUp != shownLink) {
      shownProj = s.projSeq;
      shownLink = s.linkUp; // the header's "sem PC" comes and goes
      renderDeck(deckPage, false);
    }
    if (deckOpen) {
      animateDeck(deckPage, now); // working tiles: Clawd hops, the bar sweeps
      tickDeckClock();            // no agents: the clock follows the minute
    }
    wasTouched = t;
    delay(5);
    return;
  }

  // ---- Subagentes (a tile of the agents page) and, over it, Execuções (a
  //      tile of Subagentes). The header or a rightward swipe goes back one
  //      level; "Painel" opens the project's home, "Abrir no PC" its session
  //      in the Claude app. A tile that ends goes back to Subagentes, a
  //      project that leaves the list back to the agents page. ----
  if (subsOpen || runsOpen) {
    static uint32_t shownSeq = 0, painted = 0;
    static bool shownLink = false;
    bool released = !t && wasTouched && !longFired;
    int dx = heldX - pressX, dy = heldY - pressY;
    bool back = (tap && ty < HEAD_H) ||
                (released && dx >= SWIPE_MIN_DX && abs(dy) <= SWIPE_MAX_DY &&
                 now - pressStart < SWIPE_MAX_MS);
    bool still = released && abs(dx) < 20 && abs(dy) < 20;
    if (tap)
      lastInteraction = now;
    if (s.linkUp && !shownLink) // a new link: the bridge forgot what we show
      sendView(s.focus);
    shownLink = s.linkUp;
    if (!net::focusProject()) { // the project left the list
      closeSubs();
      setFocus("");
      deckOpen = true;
    } else if (runsOpen) {
      int idx = s.subsProj == s.focus ? subsFind(runsKey) : -1;
      if (back || idx < 0) {
        runsOpen = runsShown = false;
        subsShown = false; // Subagentes, in full on the next pass
      } else if (tap && inRect(runsOpenBtn, tx, ty)) {
        JsonDocument d; // the PC brings that project's session to the front
        d["t"] = "open";
        d["p"] = s.focus;
        char j[96];
        serializeJson(d, j, sizeof(j));
        net::hub.broadcast(j);
      } else if (!runsShown) {
        renderRuns(idx, true);
        runsShown = true;
        shownSeq = s.subsSeq;
        painted = now;
      } else if (s.subsSeq != shownSeq || now - painted >= 1000) { // the ages tick
        renderRuns(idx, false);
        shownSeq = s.subsSeq;
        painted = now;
      }
      if (runsOpen)
        animateRuns(idx, now);
    } else {
      int picked = still ? subsTileAt(pressX, pressY) : -1;
      if (back) {
        closeSubs();
        setFocus("");
        deckOpen = true; // painted in full on the next pass
      } else if (tap && inRect(subsPanelBtn, tx, ty)) {
        closeSubs(); // the project's home (the focus stays)
        forceRedraw = true;
      } else if (picked >= 0 && s.subsProj == s.focus) {
        runsKey = subsKey(picked);
        runsOpen = true;
        runsShown = false;
      } else if (!subsShown) {
        renderSubs(s.focus, true);
        subsShown = true;
        shownSeq = s.subsSeq;
      } else if (s.subsSeq != shownSeq) {
        renderSubs(s.focus, false);
        shownSeq = s.subsSeq;
      }
      if (subsOpen && !runsOpen && subsShown)
        animateSubs(now);
    }
    wasTouched = t;
    delay(5);
    return;
  }

  // ---- plan usage page: "< Voltar" or a rightward swipe goes back where it
  //      came from (the deck, or a project's trends card). Repaints on new
  //      numbers, and every 30 s for the countdowns. ----
  if (usageOpen) {
    static uint32_t shownSeq = 0, painted = 0;
    bool back = tap && inRect(usageBackBtn, tx, ty), next = false;
    if (!t && wasTouched) {
      int dx = heldX - pressX, dy = heldY - pressY;
      bool swipe = abs(dx) >= SWIPE_MIN_DX && abs(dy) <= SWIPE_MAX_DY &&
                   now - pressStart < SWIPE_MAX_MS;
      back |= swipe && dx > 0;
      next = swipe && dx < 0 && (usageTrends || usageMap); // -> Atividade -> the gauges
    }
    if (tap)
      lastInteraction = now;
    if (back) {
      usageOpen = false;
      if (usageFromDeck)
        deckOpen = true; // deckShown is false: repainted in full
      else
        forceRedraw = true;
    } else if (next) {
      usageMap = usageTrends; // Tendências -> Atividade -> the gauges
      usageTrends = usageShown = false;
    } else if (usageTrends || usageMap) {
      if (!usageShown)
        usageTrends ? renderTrends() : renderMap();
      usageShown = true;
    } else if (!usageShown || s.usageSeq != shownSeq || now - painted > 30000) {
      renderUsage(!usageShown);
      usageShown = true;
      shownSeq = s.usageSeq;
      painted = now;
    }
    wasTouched = t;
    delay(5);
    return;
  }

  // ---- release gestures on the home screen: a mostly-horizontal swipe goes
  //      back to the agents page (finger right) or on to Tendências, then the
  //      plan usage page (finger left); a still tap on Clawd is a pet ----
  if (!t && wasTouched && !longFired && pressOnHome) {
    int dx = heldX - pressX, dy = heldY - pressY;
    if (abs(dx) >= SWIPE_MIN_DX && abs(dy) <= SWIPE_MAX_DY &&
        now - pressStart < SWIPE_MAX_MS) {
      if (dx > 0) {
        setFocus("");
        deckOpen = true; // painted in full on the next pass
        deckPage = 0;
      } else { // Tendências first, then (another left swipe) the gauges
        usageOpen = usageTrends = true;
        usageMap = false;
        usageShown = usageFromDeck = false;
      }
      tapCount = 0; // the swipe's touch-down shouldn't count toward dizzy
      lastInteraction = now;
    } else if (abs(dx) < 12 && abs(dy) < 12 && !timeBefore(now, dizzyUntil) &&
               pressY >= render::REG_Y &&
               pressY < render::REG_Y + render::REG_H &&
               pressX >= render::REG_X && pressX < render::REG_X + render::REG_W) {
      // petting Clawd: a clean tap on the character answers with a brief heart
      // (a triple-tap's dizzy outranks it; skipped while dizzy is playing)
      fxState = "heart";
      s.fxLbl = ""; // a pet's heart says OLÁ, not a commit's word
      fxUntil = now + 1800;
    }
  }

  // ---- the top bar (and the state label over Clawd) goes back to the
  //      agents page ----
  if (tap && (ty < HEAD_H ||
              (ty < render::REG_Y && tx < render::REG_X + render::REG_W))) {
    setFocus("");
    deckOpen = true;
    lastInteraction = now;
    wasTouched = t;
    delay(5);
    return;
  }

  // ---- "Resposta" on the your-turn screen: Claude's last answer, to read
  if (tap && inRect(replyBtn, tx, ty)) {
    const char *tst = stateName(now);
    if (!strcmp(tst, "attention") || !strcmp(tst, "notification")) {
      replyOpen = true;
      lastInteraction = now;
      renderReply();
      wasTouched = t;
      delay(5);
      return;
    }
  }

  // ---- "Got it": tap the pill on the needs-you screen to acknowledge this
  //      episode (calm the LED, stop further nudges) without replying to Claude
  if (tap && !waitAcked && inRect(ackBtn, tx, ty)) {
    const char *tst = stateName(now);
    if (!strcmp(tst, "attention") || !strcmp(tst, "notification")) {
      waitAcked = true;
      lastInteraction = now;
      forceRedraw = true; // repaint: drop the pill, settle to the calm indicator
      wasTouched = t;
      delay(5);
      return; // consume the tap (don't also count it toward the dizzy triple-tap)
    }
  }

  // ---- normal tap: a real triple-tap (3 quick taps) -> dizzy easter egg ----
  if (tap) {
    lastInteraction = now;
    tapCount = (now - lastTap < TAP_GAP_MS) ? tapCount + 1 : 1;
    lastTap = now;
    if (tapCount >= 3) {
      dizzyUntil = now + 2200;
      tapCount = 0;
      fxUntil = 0; // dizzy must not stay masked behind a just-fired pet heart
    }
  }
  wasTouched = t;

  const char *st = stateName(now);

  // The screen stays on: this build is a USB-powered desk dashboard, so the
  // auto screen-off (and the pre-sleep dim + auto deep sleep it led to) is gone.
  // Settings -> Power off still turns it off by hand.
  if (!screenOn) {
    delay(8);
    return;
  }

  // ---- render: FULL card only on a real state change / forced redraw (a full
  //      fillRect repaint flashes, so we never do it for routine data updates).
  //      A data-only change (new event, same state) just refreshes the headline
  //      in place; the stat cells + budget bar roll on their own below. ----
  // Repaint policy: a FULL renderStatic() blanks the top bar + whole card, which
  // flashes -- acceptable when the layout actually changes (to/from the cardless
  // needs-you screen) or on a forced redraw (wake, closing a panel), but NOT for a
  // routine state change like idle<->working. Those keep the same card, so update
  // only what differs (status dot+label, headline) in place via sprites: no blank
  // frame, no flash.
  static String last = "?";
  auto cardLayout = [](const char *s) { // your turn and asleep have no cards
    return strcmp(s, "attention") && strcmp(s, "notification") && strcmp(s, "sleep");
  };
  bool firstDraw = (last == "?");
  bool layoutChanged = firstDraw || (cardLayout(last.c_str()) != cardLayout(st));
  if (forceRedraw || layoutChanged) {
    forceRedraw = false;
    s.dirty = false;
    renderStatic(st); // genuine layout change / forced -> full repaint
  } else if (last != st) {
    s.dirty = false; // same card layout, just a state change -> in-place update
    renderStatusBar(st);
    renderHeadline(st);
  } else if (s.dirty) {
    s.dirty = false;
    if (cardLayout(st))
      renderHeadline(st); // data-only change -> headline in place, no flash
  }
  if (last != st && haveChar) { // sync the mascot clip on any state change
    render::character.setState(st);
    lastLoops = render::character.loops(); // sync so it ticks on next switch
  }
  last = st;
  if (haveChar)
    render::character.update();

  // ---- sessions / subagents line: repaint only when the queue or the project
  //      list (a picked project's counts) moved ----
  static uint32_t lastQueueSeq = 0, lastProjSeq = 0;
  if (s.queueSeq != lastQueueSeq || s.projSeq != lastProjSeq) {
    lastQueueSeq = s.queueSeq;
    lastProjSeq = s.projSeq;
    renderQueue();
  }

  // ---- session-intensity tier -> clip speed/tint ----
  int tier = isWork(st) ? intensityTier(s.burst, s.agents) : 0;
  if (tier != ctx.intensity) {
    ctx.intensity = tier;
    if (haveChar) {
      render::character.setSpeed(tier >= 2 ? 122 : (tier == 1 ? 110 : 100));
      render::character.setTint(tier >= 2 ? 2 : 1);
    }
  }

  // ---- bind clip switching to Claude Code: each new tool event nudges the
  //      running animation to another clip (throttled so a burst of fast calls
  //      doesn't strobe). Long single calls still rotate on the dwell timer. ----
  static uint32_t lastActSeq = 0;
  static uint32_t lastEvSwitch = 0;
  if (s.actSeq != lastActSeq) {
    lastActSeq = s.actSeq;
    if (haveChar && isWork(st) && now - lastEvSwitch > 2500) {
      lastEvSwitch = now;
      render::character.nextClip();
      lastLoops = render::character.loops();
    }
  }

  // ---- rotate the busy verb when the clip switches (same logic as the
  //      animation); repaint ONLY the headline so the stats grid never flickers
  if (!strcmp(st, "busy")) {
    uint32_t lc = haveChar ? render::character.loops() : (now / 2200);
    if (lc != lastLoops) {
      lastLoops = lc;
      rotateVerb();
      renderHeadline(st);
    }
  }

  // ---- idle micro-behaviour: gently rotate the standing-by line ----
  if (!strcmp(st, "idle")) {
    static uint32_t lastIdleRot = 0;
    if (now - lastIdleRot > 9000) {
      lastIdleRot = now;
      rotateIdle();
      renderHeadline(st);
    }
  }

  static uint32_t ledT = 0;
  if (now - ledT > 33) { // 30 Hz: smooth breathing envelopes (was 10 Hz)
    ledT = now;
    driveLed(led, st, now, ctx.intensity, waitStart, ledSilenced());
  }

  // ---- roll the stat counters toward their live targets (odometer feel);
  //      also re-tick the session timer once a second ----
  rollStats(now, st);
  delay(2);
}
