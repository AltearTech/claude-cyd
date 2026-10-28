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

void segBar(TFT_eSPI &c, int x, int y, int w, int h, int total, int on,
            uint16_t col, int prevOn, int gap) {
  if (total <= 0)
    return;
  on = constrain(on, 0, total);
  int from = 0, to = total;
  if (prevOn >= 0) { // only the segments between the old count and the new
    prevOn = constrain(prevOn, 0, total);
    from = min(prevOn, on);
    to = max(prevOn, on);
  }
  for (int i = from; i < to; i++) {
    // spread the leftover pixels so the bar ends exactly at x + w
    int sx = x + i * (w + gap) / total;
    int ex = x + (i + 1) * (w + gap) / total - gap;
    c.fillRect(sx, y, ex - sx, h, i < on ? col : C_TRACK);
  }
}

// k/256 of the way from a 565 colour to white (to > 0) or black
static uint16_t mix565(uint16_t c, bool white, int k) {
  int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
  int R = white ? 31 : 0, G = white ? 63 : 0, B = white ? 31 : 0;
  r += (R - r) * k / 256;
  g += (G - g) * k / 256;
  b += (B - b) * k / 256;
  return (r << 11) | (g << 5) | b;
}

uint16_t agentColor(uint8_t idx, uint8_t d) {
  uint16_t c = AGENT_COL[idx % AGENT_COLORS];
  if (d == 0)
    return mix565(c, false, 154); // idle: 60% toward black
  return d == 1 ? c : mix565(c, true, d == 2 ? 115 : 179); // 45% / 70% toward white
}

int drawChip(TFT_eSPI &c, int x, int y, const char *label, uint16_t col,
             bool filled) {
  int w = textW(label, &Silk16) + 12;
  c.fillRect(x, y, w, CHIP_H, filled ? col : C_BG);
  if (!filled)
    c.drawRect(x, y, w, CHIP_H, col);
  gtextC(c, label, x + w / 2, capMid(&Silk16, y + CHIP_H / 2), &Silk16,
         filled ? C_BG : col, filled ? col : C_BG, C_BASELINE);
  return w;
}

void drawSignal(TFT_eSPI &c, int x, int y, bool up) {
  for (int i = 0; i < 4; i++) { // bars 2 px wide, 1 px apart, 2..8 px tall
    int h = 2 + 2 * i;
    c.fillRect(x + i * 3, y + 8 - h, 2, h, up ? C_OK : (i == 0 ? C_NO : C_TRACK));
  }
}

} // namespace ui
