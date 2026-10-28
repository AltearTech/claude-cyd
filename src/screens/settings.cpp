#include "settings.h"
#include "layout.h"
#include "app/ctx.h"
#include "net/hub.h"
#include "ui/text.h"
#include "ui/theme.h"

namespace screens {

// a settings cell (half the width): the label on top, its value under it,
// a ">" on the right when it opens something
static void drawRow(const ui::Rect &r, const char *label, const char *value,
                    uint16_t valueCol, bool opens = false) {
  TFT_eSPI &t = ui::tft();
  ui::drawPanel(t, r.x, r.y, r.w, r.h, 8, C_CARD, C_EDGE);
  ui::gtext(label, r.x + 12, ui::capMid(&VT25, r.y + 15), &VT25, C_TEXT, C_CARD,
            L_BASELINE);
  ui::gtext(value, r.x + 12, ui::capMid(&VT20, r.y + 34), &VT20, valueCol, C_CARD,
            L_BASELINE);
  if (opens) // on the value's line: "Estatísticas" fills the top one
    ui::gtext(">", r.x + r.w - 12, ui::capMid(&VT25, r.y + 34), &VT25, C_MUTED,
              C_CARD, R_BASELINE);
}

// a full-width settings row (standing): the label on the left, its value
// (or ">") on the right
static void drawLine(const ui::Rect &r, const char *label, const char *value,
                     uint16_t valueCol) {
  TFT_eSPI &t = ui::tft();
  ui::drawPanel(t, r.x, r.y, r.w, r.h, 8, C_CARD, C_EDGE);
  int base = ui::capMid(&VT25, r.y + r.h / 2);
  ui::gtext(label, r.x + 12, base, &VT25, C_TEXT, C_CARD, L_BASELINE);
  ui::gtext(value, r.x + r.w - 12, base, &VT25, valueCol, C_CARD, R_BASELINE);
}

void renderSettings() {
  TFT_eSPI &t = ui::tft();
  int W = t.width();
  t.fillScreen(C_BG);
  drawHeader("Ajustes", "");
  char bri[12];
  if (app::ctx.autoDim)
    snprintf(bri, sizeof(bri), "auto");
  else
    snprintf(bri, sizeof(bri), "%d%%", app::ctx.brightPct);
  // NOTE: no Battery row on purpose -- the gauge is fully automatic (top-bar
  // glyph + Stats panel show it) and a tappable row was too easy to fat-finger.
  const char *quiet = app::ctx.dnd ? "ligado" : "desligado";
  uint16_t quietCol = app::ctx.dnd ? C_CORAL : C_MUTED;
  bool land = ui::landscape();
  if (land) { // half-width cells of a 2 x 3 grid
    drawRow(setBtns[2], "Silêncio", quiet, quietCol);
    drawRow(setBtns[3], "Brilho", bri, C_MUTED);
    drawRow(setBtns[1], "Estatísticas", "ver números", C_MUTED, true);
    drawRow(setBtns[4], "Toque", "recalibrar", C_MUTED, true);
  } else { // full-width rows
    drawLine(setBtns[2], "Silêncio", quiet, quietCol);
    drawLine(setBtns[3], "Brilho", bri, C_MUTED);
    drawLine(setBtns[1], "Estatísticas", ">", C_MUTED);
    drawLine(setBtns[4], "Recalibrar toque", ">", C_MUTED);
  }
  ui::drawButton(setBtns[0], "Desligar", C_BG, C_NO, C_NO);
  ui::drawButton(setBtns[5], "Fechar", C_BG);
  // One info line under the rows: where WiFi stands while it is on (its
  // address is what a bridge on another PC needs), else the pairing secret
  // for ~/.claude/buddy.json ("token " + 16 hex digits = 220 px in VT25).
  const net::AppState &s = net::hub.state();
  char info[40];
  if (s.wifi == "up")
    snprintf(info, sizeof(info), "WiFi %s", s.ip.c_str());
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
