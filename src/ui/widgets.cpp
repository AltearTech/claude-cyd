#include "widgets.h"
#include "text.h"
#include "theme.h"

namespace ui {

bool inRect(const Rect &r, int x, int y) {
  return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

void drawButton(const Rect &r, const char *label, uint16_t fill, uint16_t fg,
                uint16_t edge) {
  TFT_eSPI &t = tft();
  t.fillRoundRect(r.x, r.y, r.w, r.h, 8, fill);
  t.drawRoundRect(r.x, r.y, r.w, r.h, 8, edge);
  gtextClamp(label, r.x + r.w / 2, capMid(&Silk16, r.y + r.h / 2), &Silk16, fg,
             fill, C_BASELINE, r.w - 12);
}

void drawPanel(TFT_eSPI &c, int x, int y, int w, int h, int r, uint16_t fill,
               uint16_t edge) {
  c.fillRoundRect(x, y, w, h, r, fill);
  c.drawRoundRect(x, y, w, h, r, edge);
}

void drawMascot(TFT_eSPI &c, int x, int y, int scale, uint16_t col) {
  // Clawd as 12 x 7 pixels ('#' = body; the gaps on row 1 are its eyes)
  static const char *const ROWS[7] = {
      "..########..", "..#.####.#..", "############", "############",
      "..########..", "..#.#..#.#..", "..#.#..#.#.."};
  for (int r = 0; r < 7; r++)
    for (int i = 0; i < 12; i++)
      if (ROWS[r][i] == '#')
        c.fillRect(x + i * scale, y + r * scale, scale, scale, col);
}

} // namespace ui
