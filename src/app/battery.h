#pragma once
#include <Arduino.h>
#include "hal/storage.h"

namespace app {
namespace battery {

// Software fuel gauge (docs/battery-gauge-spec.md): integrates a state-based
// draw model. An estimate, not a reading -- the cell sits behind a dumb boost
// module with no data path. Fully automatic, death-anchored cycle: a real
// flat-battery brownout calibrates the capacity AND marks the cycle end; the
// next clean boot means the human charged it, so the tank refills to 100%.
// There is deliberately no manual "charged" control (too easy to fat-finger).

// The CYD can't read its cell, nor tell a charger from a battery; two things
// it does know: whether a cell is fitted at all (NVS "batt", set by the PC:
// 0 = none, the default) and whether the USB data link is up (then the cable
// powers the board and charges the cell). No cell, or on the cable: the top
// bar shows "USB" instead of a level, and the gauge counts up while charging.
// "batt" 2: a cell AND the charger's 5 V wired to IO35 through a 100k/100k
// divider (docs/INSTALACAO.md) -- a dumb charger then reads as charging too.
// "batt" 3: the cell itself on IO35 (B+ through two equal resistors) and the
// charger's divider on IO22 -- the % is then read from the cell's voltage.

void begin(hal::Storage &storage); // restore used-mAh; learn/refill on boot
void tick(uint32_t now, bool screenOn, int brightPct); // integrate, ~10 s
void setWifi(bool on); // the WiFi radio is on: add its draw to the model
void setMode(int mode); // NVS "batt" from the PC: 0 none, 1 cell, 2 cell + IO35,
                        // 3 cell read on IO35 + charger on IO22
int mode();
bool hasBattery();
void setOnUsb(bool on); // the USB data link is up
bool onCable();         // no cell, or the USB link is up: show "USB"
bool charging();        // a charger on IO35 (mode 2) and no USB link
int percent();                                         // 0..100
bool measured(); // the % is read from the cell (mode 3), not estimated
float hoursLeft(bool screenOn, int brightPct);         // at the present draw
void noteDeepSleep();  // stamp the RTC clock; call just before deep sleep
void saveIfChanged(bool force); // NVS write, throttled by a 5 mAh delta

} // namespace battery
} // namespace app
