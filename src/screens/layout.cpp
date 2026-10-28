#include "layout.h"
#include "ui/text.h"
#include "ui/theme.h"

namespace screens {

ui::Rect denyBtn, approveBtn;
ui::Rect optBtns[4], termBtn, okBtn;
ui::Rect ackBtn;
ui::Rect setBtns[6];

void computeButtons(TFT_eSPI &t) {
  int W = t.width(), H = t.height();
  int m = 6, half = (W - 3 * m) / 2; // 151 px columns lying down, 111 standing
  termBtn = {m, H - 40 - 4, half, 40};
  okBtn = {m + half + m, termBtn.y, half, 40};
  if (ui::landscape()) {
    denyBtn = {m, H - 50 - 4, half, 50};
    approveBtn = {m + half + m, denyBtn.y, half, 50};
    // a 2 x 2 grid of 44 px options, 4 px apart, ending at 190 above the 40 px
    // Terminal / OK bar; ask.cpp moves a single row down
    for (int i = 0; i < 4; i++)
      optBtns[i] = {m + (i % 2) * (half + m), 98 + (i / 2) * 48, half, 44};
    // a 2 x 3 grid, by action index (see layout.h): Quiet | Brightness on
    // top, Stats | Recalibrate, then Power off | Close at the bottom
    static const int ROW_OF[6] = {2, 1, 0, 0, 1, 2}, COL_OF[6] = {0, 0, 0, 1, 1, 1};
    for (int i = 0; i < 6; i++)
      setBtns[i] = {m + COL_OF[i] * (half + m), CONTENT_Y + ROW_OF[i] * 54, half, 48};
    ackBtn = {m, H - 48 - 4, W - 2 * m, 48}; // the whole width, at the bottom
    return;
  }
  // full width, Permitir on top and the bigger one, Negar at the very bottom
  denyBtn = {m, H - 44 - 6, W - 2 * m, 44};
  approveBtn = {m, denyBtn.y - 4 - 48, W - 2 * m, 48};
  // full-width options of 40 px, 4 px apart, ending at 270 above the bar;
  // ask.cpp moves them down when a question has fewer
  for (int i = 0; i < 4; i++)
    optBtns[i] = {m, 98 + i * 44, W - 2 * m, 40};
  // rows on screen, by action index (see layout.h): Quiet and Brightness on
  // top, Power off near the bottom, away from where a thumb lands first
  static const int ROW_OF[6] = {4, 2, 0, 1, 3, 5};
  for (int i = 0; i < 6; i++)
    setBtns[i] = {m, CONTENT_Y + ROW_OF[i] * 42, W - 2 * m, 40};
  ackBtn = {m, H - 50 - 6, W - 2 * m, 50};
}

void drawHeader(const char *title, const char *note, uint16_t noteCol,
                uint16_t titleCol) {
  TFT_eSPI &t = ui::tft();
  int W = t.width();
  t.fillRect(0, 0, W, HEAD_H, C_BG);
  ui::gtext(title, 10, 20, &Silk16, titleCol, C_BG, L_BASELINE);
  if (note && *note) // whatever the title leaves, with a gap
    ui::gtextClamp(note, W - 10, 22, &VT25, noteCol, C_BG, R_BASELINE,
                   W - 30 - ui::textW(title, &Silk16));
  t.drawFastHLine(8, HEAD_H, W - 16, C_LINE);
}

} // namespace screens
