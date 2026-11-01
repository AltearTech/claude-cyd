#include "battery.h"
#include <esp_system.h>
#include <sys/time.h>

namespace app {
namespace battery {

// ---- draw model: battery-side mA at 3.7 V nominal, boost efficiency folded
// in (I_batt ~= I_5V x 5.0 / (3.7 x 0.85)). First-guess numbers -- tune with a
// USB power meter if the estimate drifts; within +-20% is the bar.
static const float CAPACITY_MAH = 2000.0f;
static const float USABLE_FRACTION = 0.85f; // don't count the cell's last gasp
static const float MA_BASE = 90.0f;  // board + ESP32, screen dark. First
                                     // guess (the WiFi build measured ~143);
                                     // the death-anchored capacity calibration
                                     // absorbs the error over cycles.
static const float MA_WIFI = 53.0f; // WiFi joined on top of BLE: the WiFi
                                    // build measured ~143 vs the 90 above
static const float MA_BL_FULL = 95.0f;      // backlight's own draw at 100%
static const float MA_SLEEP = 10.0f;        // deep sleep incl. boost idle draw
static const float MA_CHARGE = 500.0f;      // a cell charging from the cable (guess)
static const float USABLE_MAH = CAPACITY_MAH * USABLE_FRACTION;
static const int CHG_PIN = 35;     // P3; a 100k/100k divider gives ~2.5 V on a charger
static const int CHG_ADC_ON = 1500; // of 4095 (~1.2 V): well clear of 0 and 2.5 V
// mode 3: the cell's B+ on IO35 through two equal resistors (>= 10k: they
// drain the cell all the time), the charger's 5 V divider moved to IO22
static const int CHG3_PIN = 22;
static int g_mv = 0; // mode 3: the cell's voltage (mV), smoothed; 0 = no reading yet
static int g_mode = 0;         // NVS "batt": 0 none, 1 a cell, 2 a cell + the IO35 wire
static bool g_hasBatt = false; // a cell is fitted (the PC says so)
static bool g_onUsb = false;   // the USB data link is up
static bool g_charger = false; // IO35 sees the charger's 5 V

static hal::Storage *g_store = nullptr;
static float g_used = 0;      // mAh consumed since the last "charged" mark
static float g_savedUsed = 0; // last value mirrored to NVS
static float g_usable = USABLE_MAH; // learned real capacity (see begin())
static uint32_t g_lastTick = 0;

// Deep-sleep gap: gettimeofday() is restored from the RTC clock across deep
// sleep, and RTC_DATA_ATTR survives it too -- stamp the moment we go down and
// charge the gap at the sleep rate on the next boot. A real power loss clears
// RTC memory (magic mismatch) and resets the clock, so a stale stamp can only
// under-count, never explode.
#define SLEEP_MAGIC 0xB417C0DE
RTC_DATA_ATTR static uint32_t g_sleepMagic = 0;
RTC_DATA_ATTR static uint32_t g_sleepAtSec = 0;

static uint32_t nowSec() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (uint32_t)tv.tv_sec;
}

static bool g_wifi = false; // the WiFi radio is on (joining or joined)

static int readMv() { return (int)analogReadMilliVolts(CHG_PIN) * 2; } // the divider halves it
static void startMode() {
  if (g_mode == 3) {
    pinMode(CHG3_PIN, INPUT_PULLDOWN); // no charger wired = LOW, not floating
    g_mv = readMv();
  }
}

// a resting Li-ion cell's voltage -> charge (%); under the board's load it
// reads a little low, which errs on the safe side
static int mvToPct(int mv) {
  static const int MV[] = {3400, 3550, 3650, 3700, 3750, 3800, 3850, 3920, 4000, 4100, 4180};
  if (mv <= MV[0])
    return 0;
  for (int i = 1; i < 11; i++)
    if (mv < MV[i])
      return (i - 1) * 10 + (mv - MV[i - 1]) * 10 / (MV[i] - MV[i - 1]);
  return 100;
}

void setWifi(bool on) { g_wifi = on; }

void setMode(int mode) {
  if (mode == g_mode)
    return;
  if (!g_hasBatt && mode)
    g_used = 0; // it lived on the cable until now: take the cell as charged
  g_mode = mode;
  g_hasBatt = mode != 0;
  startMode();
  if (g_store)
    g_store->putInt("batt", mode);
  saveIfChanged(true);
}
int mode() { return g_mode; }
bool hasBattery() { return g_hasBatt; }
void setOnUsb(bool on) {
  g_onUsb = on;
  // without the wire IO35 floats (no internal pull-down): read it only in mode 2
  g_charger = g_mode == 2 ? analogRead(CHG_PIN) > CHG_ADC_ON
                          : g_mode == 3 && digitalRead(CHG3_PIN) == HIGH;
}
bool onCable() { return !g_hasBatt || g_onUsb; }
bool charging() { return g_hasBatt && g_charger && !g_onUsb; }

static float drawMa(bool screenOn, int brightPct) {
  float base = MA_BASE + (g_wifi ? MA_WIFI : 0.0f);
  return screenOn ? base + MA_BL_FULL * brightPct / 100.0f : base;
}

void begin(hal::Storage &storage) {
  g_store = &storage;
  g_mode = storage.getInt("batt", 0);
  g_hasBatt = g_mode != 0;
  startMode();
  int cap = storage.getInt("bcap", 0); // learned capacity, mAh x 10
  g_usable = cap > 0 ? cap / 10.0f : USABLE_MAH;
  g_used = storage.getInt("bused", 0) / 10.0f; // stored as mAh x 10
  g_savedUsed = g_used;
  if (g_sleepMagic == SLEEP_MAGIC && nowSec() >= g_sleepAtSec) {
    uint32_t slept = nowSec() - g_sleepAtSec;
    if (slept < 30UL * 24 * 3600) // sanity: clock restarted = no charge
      g_used += MA_SLEEP * slept / 3600.0f;
  }
  g_sleepMagic = 0;
  // Auto-calibration from a real death: when the cell actually runs dry the
  // boost output sags and the ESP32 dies by BROWNOUT -- at that instant the
  // true charge was 0, so the mAh the gauge had counted IS this cell's real
  // usable capacity at the modeled rates. Blend it in (50/50 EMA) so every
  // genuine flat-battery event tunes the model. Guard: only learn from a
  // substantially discharged gauge, so a wall-power glitch or a fresh-cell
  // hiccup can't shrink the capacity estimate.
  if (g_hasBatt && esp_reset_reason() == ESP_RST_BROWNOUT &&
      g_used > 0.4f * g_usable) { // no cell: a brownout is the cable's fault
    g_usable = g_usable * 0.5f + g_used * 0.5f;
    if (g_usable < 200.0f)
      g_usable = 200.0f; // sanity floor
    storage.putInt("bcap", (int)(g_usable * 10));
    storage.putInt("bdied", 1); // remember: this cycle ended flat
    g_used = g_usable;          // it died empty: read 0%
    saveIfChanged(true);
    Serial.printf("[batt] brownout death -> learned usable=%.0f mAh\n",
                  g_usable);
  } else if (esp_reset_reason() != ESP_RST_BROWNOUT &&
             storage.getInt("bdied", 0) != 0) {
    // First clean boot after a flat-battery death: the only way the board is
    // alive again is that the human charged it -- start a fresh full tank.
    // (There is deliberately NO manual "charged" control: it was too easy to
    // fat-finger. Charging mid-cycle stays invisible, so the honest habit is
    // run-until-it-dies -> charge -> power on.)
    storage.putInt("bdied", 0);
    g_used = 0;
    saveIfChanged(true);
    Serial.println("[batt] boot after flat death -> assuming freshly charged");
  }
  if (g_used > 2.0f * g_usable) // loose cap: overrun is calibration signal
    g_used = 2.0f * g_usable;
  Serial.printf("[batt] restored used=%.1f mAh of %.0f (%d%%)\n", g_used,
                g_usable, percent());
}

void tick(uint32_t now, bool screenOn, int brightPct) {
  if (g_lastTick == 0) {
    g_lastTick = now;
    return;
  }
  if (now - g_lastTick < 10000) // 10 s cadence is plenty for a gauge
    return;
  uint32_t dt = now - g_lastTick;
  g_lastTick = now;
  if (g_mode == 3)
    g_mv += (readMv() - g_mv) / 4; // ~40 s smoothing: a load step doesn't jump the %
  if (!g_hasBatt)
    return; // no cell: nothing to count
  if (g_onUsb || g_charger) { // the cable / charger powers the board and charges the cell
    g_used -= MA_CHARGE * dt / 3600000.0f;
    if (g_used < 0)
      g_used = 0;
    saveIfChanged(false);
    return;
  }
  g_used += drawMa(screenOn, brightPct) * dt / 3600000.0f;
  // deliberately allowed to overrun g_usable (up to 2x): if the model was
  // pessimistic the overrun is exactly what brownout learning needs to see
  if (g_used > 2.0f * g_usable)
    g_used = 2.0f * g_usable;
  saveIfChanged(false);
}

int percent() {
  if (measured())
    return mvToPct(g_mv);
  int p = (int)(100.0f * (1.0f - g_used / g_usable) + 0.5f);
  return p < 0 ? 0 : (p > 100 ? 100 : p);
}

// under 3 V is no cell on IO35 (a loose or missing wire): the estimate stays
bool measured() { return g_mode == 3 && g_mv >= 3000; }

float hoursLeft(bool screenOn, int brightPct) {
  if (measured())
    return g_usable * percent() / 100.0f / drawMa(screenOn, brightPct);
  float left = (g_usable - g_used) / drawMa(screenOn, brightPct);
  return left > 0 ? left : 0;
}

void noteDeepSleep() {
  g_sleepAtSec = nowSec();
  g_sleepMagic = SLEEP_MAGIC;
  saveIfChanged(true);
}

void saveIfChanged(bool force) {
  if (!g_store)
    return;
  int cur = (int)(g_used * 10);
  if (cur == (int)(g_savedUsed * 10))
    return; // no-op write: spare the flash even when forced
  float delta = g_used - g_savedUsed;
  if (delta < 0)
    delta = -delta;
  if (!force && delta < 5.0f)
    return; // ~2-3 min of runtime per write -> NVS-friendly
  g_store->putInt("bused", cur);
  g_savedUsed = g_used;
}

} // namespace battery
} // namespace app
