#pragma once
#include <Arduino.h>
#include <TFT_eSPI.h>
#include "theme.h"

namespace ui {

struct Rect {
  int x, y, w, h;
};

bool inRect(const Rect &r, int x, int y);

// A rounded button with a 1 px rim and a Silkscreen label: the main action is
// orange with black text, a secondary one black with a grey rim.
void drawButton(const Rect &r, const char *label, uint16_t fill,
                uint16_t fg = C_TEXT, uint16_t edge = C_BTN);

// A rounded card with a 1 px rim. Safe on a sprite passed as TFT_eSPI&: it
// only uses the virtual fill/line primitives.
void drawPanel(TFT_eSPI &c, int x, int y, int w, int h, int r, uint16_t fill,
               uint16_t edge);

// Clawd as pixel art, 12 x 7 cells of `scale` px (same virtual-only rule).
void drawMascot(TFT_eSPI &c, int x, int y, int scale, uint16_t col);

// A row of `total` segments, `gap` px apart, the first `on` lit in `col` and
// the rest C_TRACK (LED-style gauge). prevOn >= 0 repaints only the segments
// that changed since that count, so a live gauge never flickers.
void segBar(TFT_eSPI &c, int x, int y, int w, int h, int total, int on,
            uint16_t col, int prevOn = -1, int gap = 2);

// An agent's colour (AGENT_COL[idx]) for its demand d (1 = its first session;
// 2, 3+ lighter), or dimmed for an idle agent (d = 0).
uint16_t agentColor(uint8_t idx, uint8_t d);

// A state chip: a Silkscreen label in a `col` box, black on `col` (filled)
// or `col` on black (outlined). x/y = its top-left; returns its width.
constexpr int CHIP_H = 18;
int drawChip(TFT_eSPI &c, int x, int y, const char *label, uint16_t col,
             bool filled);

// The link mark: four signal bars (11 x 8 px) in C_OK while a PC is
// attached, one red bar when not.
void drawSignal(TFT_eSPI &c, int x, int y, bool up);

} // namespace ui
