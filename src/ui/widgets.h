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

} // namespace ui
