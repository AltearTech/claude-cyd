#include "settings.h"
#include "layout.h"
#include "app/ctx.h"
#include "net/hub.h"
#include "ui/text.h"
#include "ui/theme.h"

namespace screens {

// ---- pixel icons: 7 x 7 cells of 2 px, as {x, y, w, h} runs ----
struct Run { int8_t x, y, w, h; };
static const Run QUIET[] = {{0, 2, 1, 3}, {1, 1, 1, 5}, {2, 0, 1, 7}, {4, 2, 1, 1},
                            {6, 2, 1, 1}, {5, 3, 1, 1}, {4, 4, 1, 1}, {6, 4, 1, 1}};
static const Run SUN[] = {{2, 2, 3, 3}, {3, 0, 1, 1}, {3, 6, 1, 1}, {0, 3, 1, 1},
                          {6, 3, 1, 1}, {1, 1, 1, 1}, {5, 1, 1, 1}, {1, 5, 1, 1},
                          {5, 5, 1, 1}};
static const Run BARS[] = {{0, 4, 1, 3}, {3, 2, 1, 5}, {6, 0, 1, 7}};
static const Run AIM[] = {{3, 0, 1, 2}, {3, 5, 1, 2}, {0, 3, 2, 1}, {5, 3, 2, 1},
                          {3, 3, 1, 1}};
static const Run POWER[] = {{3, 0, 1, 3}, {1, 2, 1, 3}, {5, 2, 1, 3}, {2, 5, 3, 1},
                            {2, 1, 1, 1}, {4, 1, 1, 1}};
struct Icon { const Run *r; int n; };
#define ICON(a) Icon{a, (int)(sizeof(a) / sizeof(a[0]))}
static void drawIcon(Icon ic, int x, int y, uint16_t col) {
  for (int i = 0; i < ic.n; i++)
    ui::tft().fillRect(x + ic.r[i].x * 2, y + ic.r[i].y * 2, ic.r[i].w * 2, ic.r[i].h * 2,
                       col);
}

// Brilho's options in a row, the one in use in orange (VT18 tokens 6 px apart)
static const char *const BRI[4] = {"100", "70", "40", "auto"};
static int brightIdx() {
  if (app::ctx.autoDim)
    return 3;
  return app::ctx.brightPct >= 100 ? 0 : app::ctx.brightPct >= 70 ? 1 : 2;
}
static void drawBriOptions(int x, int base, uint8_t datum) {
  int w = 0;
  for (int i = 0; i < 4; i++)
    w += ui::textW(BRI[i], &VT18) + (i ? 6 : 0);
  if (datum == R_BASELINE)
    x -= w;
  for (int i = 0; i < 4; i++) {
    bool on = i == brightIdx();
    ui::gtext(BRI[i], x, base, &VT18, on ? C_CORAL : C_MUTED, C_CARD, L_BASELINE);
    x += ui::textW(BRI[i], &VT18) + 6;
  }
}

// a settings cell (half the width): its icon, the label on top, the value
// (or Brilho's options) under it
static void drawRow(const ui::Rect &r, Icon ic, uint16_t icCol, const char *label,
                    const char *value, uint16_t valueCol, bool bri = false) {
  TFT_eSPI &t = ui::tft();
  ui::drawPanel(t, r.x, r.y, r.w, r.h, 8, C_CARD, C_EDGE);
  drawIcon(ic, r.x + 10, r.y + (r.h - 14) / 2, icCol);
  int tx = r.x + 32;
  ui::gtext(label, tx, ui::capMid(&VT20, r.y + 15), &VT20, C_TEXT, C_CARD, L_BASELINE);
  if (bri)
    drawBriOptions(tx, ui::capMid(&VT18, r.y + 34), L_BASELINE);
  else
    ui::gtext(value, tx, ui::capMid(&VT18, r.y + 34), &VT18, valueCol, C_CARD,
              L_BASELINE);
}

// a full-width settings row (standing): icon and label on the left, its
// value (or ">", or Brilho's options) on the right
static void drawLine(const ui::Rect &r, Icon ic, uint16_t icCol, const char *label,
                     const char *value, uint16_t valueCol, bool bri = false) {
  TFT_eSPI &t = ui::tft();
  ui::drawPanel(t, r.x, r.y, r.w, r.h, 8, C_CARD, C_EDGE);
  drawIcon(ic, r.x + 10, r.y + (r.h - 14) / 2, icCol);
  int base = ui::capMid(&VT25, r.y + r.h / 2);
  ui::gtext(label, r.x + 32, base, &VT25, C_TEXT, C_CARD, L_BASELINE);
  if (bri)
    drawBriOptions(r.x + r.w - 10, ui::capMid(&VT18, r.y + r.h / 2), R_BASELINE);
  else
    ui::gtext(value, r.x + r.w - 12, base, &VT25, valueCol, C_CARD, R_BASELINE);
}

void renderSettings() {
  TFT_eSPI &t = ui::tft();
  int W = t.width();
  t.fillScreen(C_BG);
  drawHeader("Ajustes", "");
  // NOTE: no Battery row on purpose -- the gauge is fully automatic (top-bar
  // glyph + Stats panel show it) and a tappable row was too easy to fat-finger.
  const char *quiet = app::ctx.dnd ? "ligado" : "desligado";
  uint16_t quietCol = app::ctx.dnd ? C_CORAL : C_MUTED;
  bool land = ui::landscape();
  uint16_t quietIc = app::ctx.dnd ? C_NO : C_MUTED;
  if (land) { // half-width cells of a 2 x 3 grid
    drawRow(setBtns[2], ICON(QUIET), quietIc, "Silêncio", quiet, quietCol);
    drawRow(setBtns[3], ICON(SUN), C_CORAL, "Brilho", "", C_MUTED, true);
    drawRow(setBtns[1], ICON(BARS), C_TEXT, "Estatísticas", "ver números", C_MUTED);
    drawRow(setBtns[4], ICON(AIM), C_TEXT, "Recalibrar", "o toque", C_MUTED);
  } else { // full-width rows
    drawLine(setBtns[2], ICON(QUIET), quietIc, "Silêncio", quiet, quietCol);
    drawLine(setBtns[3], ICON(SUN), C_CORAL, "Brilho", "", C_MUTED, true);
    drawLine(setBtns[1], ICON(BARS), C_TEXT, "Estatísticas", ">", C_MUTED);
    drawLine(setBtns[4], ICON(AIM), C_TEXT, "Recalibrar toque", ">", C_MUTED);
  }
  ui::drawButton(setBtns[0], "Desligar", C_BG, C_NO, C_NO);
  { // the power icon left of the label
    const ui::Rect &r = setBtns[0];
    int lw = ui::textW("Desligar", &Silk16);
    drawIcon(ICON(POWER), r.x + (r.w - lw) / 2 - 22, r.y + (r.h - 14) / 2, C_NO);
  }
  ui::drawButton(setBtns[5], "Fechar", C_BG);
  // One info line under the rows: where WiFi stands while it is on (its
  // address is what a bridge on another PC needs), else the pairing secret
  // for ~/.claude/buddy.json ("token " + 16 hex digits = 220 px in VT25).
  const net::AppState &s = net::hub.state();
  char info[48];
  const char *rem = s.remote == "up" ? " · remoto ok"
                    : s.remote == "off" ? "" : " · remoto...";
  if (s.wifi == "up")
    snprintf(info, sizeof(info), "%s %s%s", s.ssid.length() ? s.ssid.c_str() : "WiFi",
             s.ip.c_str(), rem);
  else if (s.wifi == "connecting")
    snprintf(info, sizeof(info), "WiFi conectando...");
  else
    snprintf(info, sizeof(info), "token %s", s.token.c_str());
  int cy = land ? 216 : 302;
  ui::gtextClamp(info, W / 2, ui::capMid(&VT25, cy), &VT25, C_MUTED, C_BG, C_BASELINE,
                 W - 16);
  if (s.wifi == "up") // a green dot before it: linked
    t.fillRect(W / 2 - min(ui::textW(info, &VT25), W - 16) / 2 - 10, cy - 3, 6, 6, C_OK);
}

} // namespace screens
