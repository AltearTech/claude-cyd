#pragma once
#include <Arduino.h>
#include <TFT_eSPI.h>
#include "ui/theme.h"

namespace screens {

// Home = one agent's screen (the project a tile on the agents page picked;
// with none picked, every project together): a top bar with the way back,
// the state in Claude orange, Clawd, a line with sessions / subagents, then
// two cards -- today's tokens next to the last 7 days, and actions / turns /
// time. On "sua vez" the cards give way to the Entendi button. The numbers
// are animated (eased) copies of the live values, so they roll like an
// odometer instead of snapping.

// Full repaint of the home chrome (everything but Clawd's region). A full
// repaint flashes, so callers reserve it for real layout changes.
void renderStatic(const char *st);

// The top bar alone: "< project", the battery and the link mark (Tendências
// shares it).
void renderTopBar();

// Update ONLY the state label and the link mark in place (no flash).
void renderStatusBar(const char *st);

// Repaint ONLY the state label (so rotating the busy verb doesn't flicker
// anything else).
void renderHeadline(const char *st);

// The sessions / subagents line under Clawd (repaint it when the queue or
// the project list moves).
void renderQueue();

// Top-bar battery glyph (software gauge) with the charge in % on its left
// when a cell is fitted. renderBattery draws unconditionally
// (full repaints); renderBatteryIfChanged repaints only when the % or the
// cable state moved, so the loop can call it cheaply.
void renderBattery();
void renderBatteryIfChanged();

// Seed the odometer counters from the (restored) live values at boot, so they
// read true at once instead of rolling up from zero on the first frame.
void seedStats();

// Roll the counters toward their live targets and re-tick the session timer;
// repaints only cells whose text changed, and the 7-day bars when today
// moves. Call every loop.
void rollStats(uint32_t now, const char *st);

// Advance the rotating busy verb / idle line (the caller repaints the label).
void rotateVerb();
void rotateIdle();

} // namespace screens
