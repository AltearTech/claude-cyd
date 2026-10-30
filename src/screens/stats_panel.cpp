#include "stats_panel.h"
#include "layout.h"
#include "app/ctx.h"
#include "app/battery.h"
#include "net/hub.h"
#include "ui/text.h"
#include "ui/theme.h"
#include "version.h"

namespace screens {

void renderStats(bool full) {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  int W = t.width();
  bool land = ui::landscape();
  if (full) {
    t.fillScreen(C_BG);
    drawHeader("Estatísticas", "");
    if (land)
      t.drawFastVLine(W / 2, CONTENT_Y + 2, 150, C_LINE);
    const GFXfont *hf = land ? &VT20 : &VT25;
    ui::gtext("toque para fechar", W / 2, ui::capMid(hf, land ? 214 : 311), hf,
              C_MUTED, C_BG, C_BASELINE);
  }
  // The label on the left, the value right-aligned to the column edge in the
  // room the label leaves. Lying down: two columns of 7 rows at a 22 px pitch
  // (38..192) in VT20 (labels up to 12 letters left, 9 right); standing: one
  // column of 14 rows at a 19 px pitch (37..303) in VT25.
  static const int LX[2] = {10, 168}, LR[2] = {152, 310}, LV[2] = {108, 244};
  static const int PX[2] = {10, 10}, PR[2] = {230, 230}, PV[2] = {104, 104};
  const int *COL_X = land ? LX : PX, *COL_R = land ? LR : PR, *VAL_X = land ? LV : PV;
  const GFXfont *f = land ? &VT20 : &VT25;
  int col = 0, top = CONTENT_Y + (land ? 2 : 1), y = top, dy = land ? 22 : 19;
  int base = land ? 10 : 13; // capitals are 11 / 14 px: the row's baseline
  bool first = true;
  char b[24];
  auto row = [&](const char *k, const String &v) {
    if (land && y > top + 6 * dy) { // next column
      col = 1;
      y = top;
    }
    // Sprite-blit the value cell so a live refresh swaps the number in one
    // pass instead of flashing the cleared band; the label goes on after it.
    // y = the row's capital top
    int vw = COL_R[col] - VAL_X[col];
    ui::blitText(VAL_X[col], y - (land ? 2 : 0), vw, land ? 20 : 19, v.c_str(),
                 COL_R[col], y + base, f, first ? C_CORAL : C_TEXT, C_BG, R_BASELINE,
                 vw);
    ui::gtext(k, COL_X[col], y + base, f, C_MUTED, C_BG, L_BASELINE);
    // a dotted leader from the label to the value, redrawn after each blit
    // (the cell repaint clears the dots inside it)
    int from = COL_X[col] + ui::textW(k, f) + 4;
    int to = COL_R[col] - min(ui::textW(v.c_str(), f), vw) - 4;
    for (int x = from; x < to; x += 4)
      t.fillRect(x, y + base - 1, 2, 1, C_EDGE);
    first = false;
    y += dy;
  };
  ui::fmtTok(s.tokens, b, sizeof(b));
  row("Tokens hoje", String(b));
  ui::fmtTok(s.tokensAll, b, sizeof(b));
  row("Tokens total", String(b));
  // Rough $ estimate (blended rate; the device only sees totals, so it's a
  // ballpark, hence the "~"). Tune COST_PER_MTOK to your usual model mix.
  const double COST_PER_MTOK = 6.0;
  // whole dollars: the column has room for 5 letters
  snprintf(b, sizeof(b), "~$%.0f", (double)s.tokens / 1e6 * COST_PER_MTOK);
  row("Custo hoje", String(b));
  snprintf(b, sizeof(b), "~$%.0f", (double)s.tokensAll / 1e6 * COST_PER_MTOK);
  row("Custo total", String(b));
  row("Ações", String(s.tools));
  row("Sessões", String(s.sessions));
  row("Turnos", String(s.turns));
  ui::fmtDur(app::ctx.sessionStart ? (millis() - app::ctx.sessionStart) : 0, b,
             sizeof(b));
  row("Sessão", String(b));
  if (!app::battery::hasBattery())
    snprintf(b, sizeof(b), "no cabo");
  else if (app::battery::charging())
    snprintf(b, sizeof(b), "carregando ~%d%%", app::battery::percent());
  else if (app::battery::onCable())
    snprintf(b, sizeof(b), "USB ~%d%%", app::battery::percent()); // charging
  else
    snprintf(b, sizeof(b), "~%d%% %.0fh", app::battery::percent(),
             app::battery::hoursLeft(true, app::ctx.brightPct));
  row("Bateria", String(b)); // estimate: the "~" says so
  row("Projeto", s.project.length() ? s.project : String("-"));
  snprintf(b, sizeof(b), "%lu min", (unsigned long)(millis() / 60000UL));
  row("Ligado há", String(b));
  snprintf(b, sizeof(b), "%u KB", (unsigned)(ESP.getFreeHeap() / 1024));
  row("RAM livre", String(b));
  // which transport(s) carry the bridge right now: USB / WiFi (or both)
  row("Conexão", s.linkUp ? s.links : String("sem PC"));
  row("Versão", String(FW_VERSION));
}

} // namespace screens
