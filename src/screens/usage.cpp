#include "usage.h"
#include "layout.h"
#include "net/hub.h"
#include "ui/text.h"
#include "ui/theme.h"

namespace screens {

ui::Rect usageBackBtn; // set by renderUsage(): the bottom bar

// One gauge: a 270-degree ring open at the bottom, the percent inside it, the
// name and the renewal countdown under the opening (the big one, and all
// three standing) or beside the ring (the two small ones lying down). Panel
// geometry with it.
struct Gauge {
  int px, py, pw, ph;      // its panel
  int cx, cy, r, ir;       // ring
  int vw, vh;              // percent box (fits inside the hole)
  const GFXfont *vfont[2]; // percent font, largest first
  const char *name;
  int tx, ny, cdy;         // name / countdown: x (centre or left edge), centre lines
  uint8_t datum;           // C_BASELINE under the ring, L_BASELINE beside it
  bool longForm;           // "renova em 27 min" vs. "em 27 min"
  const GFXfont *cdFont;   // the countdown's
};
static const Gauge LAND[3] = { // the big one left, the two small ones right
    {4, 36, 156, 154, 82, 98, 53, 43, 76, 36, {&VT50, &VT25}, "Sessão 5h", 82, 150,
     172, C_BASELINE, true, &VT20},
    {166, 36, 150, 74, 200, 73, 23, 17, 32, 20, {&VT25, &VT20}, "Semana", 232, 54,
     82, L_BASELINE, false, &VT20},
    {166, 116, 150, 74, 200, 153, 23, 17, 32, 20, {&VT25, &VT20}, "Fable", 232, 134,
     162, L_BASELINE, false, &VT20},
};
static const Gauge PORT[3] = { // the big one on top, the two small ones under it
    {6, 34, 228, 136, 120, 90, 53, 43, 76, 36, {&VT50, &VT25}, "Sessão 5h", 120, 133,
     155, C_BASELINE, true, &VT25},
    {6, 176, 111, 94, 62, 210, 30, 23, 40, 22, {&VT25, &VT25}, "Semana", 62, 245, 261,
     C_BASELINE, false, &VT25},
    {123, 176, 111, 94, 178, 210, 30, 23, 40, 22, {&VT25, &VT25}, "Fable", 178, 245,
     261, C_BASELINE, false, &VT25},
};
static const Gauge *gauges() { return ui::landscape() ? LAND : PORT; }
static const int A0 = 45, SPAN = 270; // TFT_eSPI arcs: 0 = 6 o'clock, clockwise

static const net::Meter &meter(int i) {
  net::AppState &s = net::hub.state();
  return i == 0 ? s.useSession : i == 1 ? s.useWeek : s.useFable;
}

static uint16_t level(int pct) {
  return pct >= 90 ? C_NO : pct >= 70 ? C_AMBER : C_CORAL;
}

static void fmtReset(const net::Meter &m, bool longForm, char *b, size_t n) {
  if (m.pct < 0 || !m.resetAt) {
    snprintf(b, n, " ");
    return;
  }
  const char *pre = longForm ? "renova em" : "em";
  long left = (long)(int32_t)(m.resetAt - millis()) / 1000;
  if (left < 0)
    left = 0;
  if (left >= 86400)
    snprintf(b, n, "%s %ldd %ldh", pre, left / 86400, left % 86400 / 3600);
  else if (left >= 3600)
    snprintf(b, n, "%s %ldh%02ld", pre, left / 3600, left % 3600 / 60);
  else
    snprintf(b, n, "%s %ld min", pre, (left + 59) / 60);
}

static void drawGauge(TFT_eSPI &t, const Gauge &g, const net::Meter &m) {
  int pct = m.pct < 0 ? 0 : (m.pct > 100 ? 100 : m.pct);
  int mid = A0 + SPAN * pct / 100;
  // used part then the rest, side by side: no pixel painted twice (no flicker)
  if (mid > A0)
    t.drawArc(g.cx, g.cy, g.r, g.ir, A0, mid, level(pct), C_CARD, false);
  if (mid < A0 + SPAN)
    t.drawArc(g.cx, g.cy, g.r, g.ir, mid, A0 + SPAN, C_TRACK, C_CARD, false);
  char v[8] = "--";
  if (m.pct >= 0)
    snprintf(v, sizeof(v), "%d%%", m.pct);
  const GFXfont *vf = ui::fitFont(v, g.vw, g.vfont, 2);
  ui::blitText(g.cx - g.vw / 2, g.cy - g.vh / 2, g.vw, g.vh, v, g.cx,
               ui::capMid(vf, g.cy), vf, C_TEXT, C_CARD, C_BASELINE, g.vw);
  char cd[24];
  fmtReset(m, g.longForm, cd, sizeof(cd));
  bool under = g.datum == C_BASELINE;
  int cx0 = under ? g.px + 4 : g.tx, cw = under ? g.pw - 8 : g.px + g.pw - 4 - g.tx;
  ui::blitText(cx0, g.cdy - 11, cw, 22, cd, g.tx, ui::capMid(g.cdFont, g.cdy),
               g.cdFont, C_MUTED, C_CARD, g.datum, cw);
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
    drawHeader("Uso do Claude", age);
    for (int i = 0; i < 3; i++) {
      const Gauge &g = G[i];
      ui::drawPanel(t, g.px, g.py, g.pw, g.ph, 8, C_CARD, C_EDGE);
      ui::gtext(g.name, g.tx, ui::capMid(&Silk16, g.ny), &Silk16, C_TEXT, C_CARD,
                g.datum);
    }
    ui::drawButton(usageBackBtn, "< Voltar", C_BG);
  } else {
    ui::blitText(W - 110, 2, 102, 26, age, W - 10, 22, &VT25, C_MUTED, C_BG,
                 R_BASELINE, 100);
  }
  for (int i = 0; i < 3; i++)
    drawGauge(t, G[i], meter(i));
}

} // namespace screens
