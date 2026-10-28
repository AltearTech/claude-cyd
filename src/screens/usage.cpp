#include "usage.h"
#include "layout.h"
#include "net/hub.h"
#include "ui/text.h"
#include "ui/theme.h"

namespace screens {

ui::Rect usageBackBtn; // set by renderUsage(): the bottom bar

// One meter in its card: the name and the percent, a segmented bar, and the
// renewal countdown. The big one (the 5-hour session) shows the percent in
// VT50 with "renova em" on the right; the small ones keep name and percent on
// one row and put the countdown -- or "perto do limite" -- under the bar.
struct Gauge {
  int px, py, pw, ph; // its card
  int rowY;           // the name's centre line (and the small ones' percent)
  int valY;           // the big percent's centre line (big only)
  int barY, barH, segs;
  int noteY;          // the countdown's centre line (small: under the bar)
  const char *name;
  bool big;
};
static const Gauge LAND[3] = { // the big one on top, the two small ones side by side
    {4, 34, 312, 86, 47, 78, 102, 10, 20, 0, "Sessão 5h", true},
    {4, 124, 154, 68, 138, 0, 152, 6, 10, 176, "Semana", false},
    {162, 124, 154, 68, 138, 0, 152, 6, 10, 176, "Fable", false},
};
static const Gauge PORT[3] = { // all three stacked
    {6, 34, 228, 100, 48, 86, 116, 10, 20, 0, "Sessão 5h", true},
    {6, 138, 228, 64, 152, 0, 166, 6, 10, 188, "Semana", false},
    {6, 206, 228, 64, 220, 0, 234, 6, 10, 256, "Fable", false},
};
static const Gauge *gauges() { return ui::landscape() ? LAND : PORT; }
static int shownOn[3] = {-1, -1, -1}; // lit segments on screen (-1: draw all)

static const net::Meter &meter(int i) {
  net::AppState &s = net::hub.state();
  return i == 0 ? s.useSession : i == 1 ? s.useWeek : s.useFable;
}

static uint16_t level(int pct) {
  return pct >= 90 ? C_NO : pct >= 70 ? C_AMBER : C_CORAL;
}

// time to the reset: "4d 2h" / "1h47" / "27 min", after `pre` ("" for none)
static void fmtReset(const net::Meter &m, const char *pre, char *b, size_t n) {
  if (m.pct < 0 || !m.resetAt) {
    snprintf(b, n, " ");
    return;
  }
  long left = (long)(int32_t)(m.resetAt - millis()) / 1000;
  if (left < 0)
    left = 0;
  if (left >= 86400)
    snprintf(b, n, "%s%ldd %ldh", pre, left / 86400, left % 86400 / 3600);
  else if (left >= 3600)
    snprintf(b, n, "%s%ldh%02ld", pre, left / 3600, left % 3600 / 60);
  else
    snprintf(b, n, "%s%ld min", pre, (left + 59) / 60);
}

static void drawGauge(TFT_eSPI &t, int i, const Gauge &g, const net::Meter &m) {
  int pct = m.pct < 0 ? 0 : (m.pct > 100 ? 100 : m.pct);
  bool near = m.pct >= 70;
  uint16_t col = level(pct);
  // the card's rim follows a small meter's level (redrawn in place: no flicker)
  t.drawRoundRect(g.px, g.py, g.pw, g.ph, 8, !g.big && near ? col : C_EDGE);
  int bx = g.px + 10, bw = g.pw - 20;
  int on = (pct * g.segs + 50) / 100;
  ui::segBar(t, bx, g.barY, bw, g.barH, g.segs, on, col, shownOn[i]);
  shownOn[i] = on;
  char v[8] = "--";
  if (m.pct >= 0)
    snprintf(v, sizeof(v), "%d%%", m.pct);
  char cd[24];
  if (g.big) {
    ui::blitText(bx, g.valY - 20, 120, 40, v, bx, ui::capMid(&VT50, g.valY), &VT50, C_TEXT,
                 C_CARD, L_BASELINE, 120);
    fmtReset(m, "", cd, sizeof(cd));
    int rx = g.px + g.pw - 10;
    ui::blitText(rx - 100, g.valY - 10, 100, 22, cd, rx, ui::capMid(&VT25, g.valY), &VT25,
                 C_TEXT, C_CARD, R_BASELINE, 100);
    return;
  }
  int rx = g.px + g.pw - 10;
  ui::blitText(rx - 60, g.rowY - 10, 60, 22, v, rx, ui::capMid(&VT25, g.rowY), &VT25,
               near ? col : C_TEXT, C_CARD, R_BASELINE, 60);
  if (near)
    snprintf(cd, sizeof(cd), "perto do limite");
  else
    fmtReset(m, "renova em ", cd, sizeof(cd));
  ui::blitText(bx, g.noteY - 9, bw, 18, cd, bx, ui::capMid(&VT18, g.noteY), &VT18,
               near ? col : C_MUTED, C_CARD, L_BASELINE, bw);
}

void renderUsage(bool full) {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  int W = t.width();
  const Gauge *G = gauges();
  usageBackBtn = {6, t.height() - 44, W - 12, 40};
  // how fresh the numbers are (the PC asks for them every few minutes)
  char age[16];
  uint32_t min = (millis() - s.usageAt) / 60000;
  if (!s.usageAt)
    snprintf(age, sizeof(age), "sem dados");
  else if (min == 0)
    snprintf(age, sizeof(age), "agora");
  else
    snprintf(age, sizeof(age), "há %lu min", (unsigned long)min);
  if (full) {
    t.fillScreen(C_BG);
    drawHeader(ui::landscape() ? "Uso do Claude" : "Uso", age);
    for (int i = 0; i < 3; i++) {
      const Gauge &g = G[i];
      ui::drawPanel(t, g.px, g.py, g.pw, g.ph, 8, C_CARD, C_EDGE);
      ui::gtext(g.name, g.px + 10, ui::capMid(&Silk16, g.rowY), &Silk16, C_MUTED, C_CARD,
                L_BASELINE);
      if (g.big)
        ui::gtext("renova em", g.px + g.pw - 10, ui::capMid(&VT18, g.rowY), &VT18,
                  C_MUTED, C_CARD, R_BASELINE);
      shownOn[i] = -1; // the bar in full
    }
    ui::drawButton(usageBackBtn, "< Voltar", C_BG);
  } else {
    ui::blitText(W - 110, 2, 102, 26, age, W - 10, 22, &VT25, C_MUTED, C_BG,
                 R_BASELINE, 100);
  }
  for (int i = 0; i < 3; i++)
    drawGauge(t, i, G[i], meter(i));
}

} // namespace screens
