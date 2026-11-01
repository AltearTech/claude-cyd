#include "usage.h"
#include "layout.h"
#include "app/history.h"
#include "home.h"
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

// ---- Tendências ----
// "YYYY-MM-DD" -> its weekday's letter (D S T Q Q S S, Sunday first), by
// Sakamoto's method; "" for a malformed date.
static const char *dayLetter(const char *d) {
  static const char *const L[7] = {"D", "S", "T", "Q", "Q", "S", "S"};
  static const int T[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  if (strlen(d) < 10 || d[4] != '-' || d[7] != '-')
    return "";
  // atoi, not sscanf: scanf would cost ~28 KB of flash for this one parse
  int y = atoi(d), m = atoi(d + 5), day = atoi(d + 8);
  if (m < 1 || m > 12)
    return "";
  if (m < 3)
    y--;
  return L[(y + y / 4 - y / 100 + y / 400 + T[m - 1] + day) % 7];
}

void renderTrends() {
  TFT_eSPI &t = ui::tft();
  int W = t.width(), H = t.height();
  bool land = ui::landscape();
  usageBackBtn = {0, 0, W, HEAD_H}; // the header goes back
  t.fillScreen(C_BG);
  renderTopBar(); // "< project", battery, link: the project's own page
  int cx = 4, cy = 34, cw = W - 8, ch = H - cy - 4;
  ui::drawPanel(t, cx, cy, cw, ch, 8, C_CARD, C_EDGE);
  ui::gtext("14 dias", cx + 10, ui::capMid(&Silk16, cy + 13), &Silk16, C_MUTED, C_CARD,
            L_BASELINE);
  ui::gtext("tokens/dia", cx + cw - 10, ui::capMid(&VT18, cy + 13), &VT18, C_MUTED, C_CARD,
            R_BASELINE);
  // the last 14 records, oldest left; shortcut: a slot per day the PC
  // reported, so days the device slept through leave no gap
  int n;
  const app::DayStat *days = app::historyDays(n);
  int show = n < 14 ? n : 14;
  const app::DayStat *win = days + (n - show);
  long mx = 1, week = 0;
  int weekN = 0;
  for (int i = 0; i < show; i++) {
    mx = max(mx, win[i].tokens);
    if (i >= show - 7) {
      week += win[i].tokens;
      weekN++;
    }
  }
  int bx = cx + 10, bw = cw - 20, gap = 4;
  int barTop = cy + 28, barH = land ? 88 : 132, base = barTop + barH;
  for (int slot = 0; slot < 14; slot++) {
    int i = slot - (14 - show); // the newest record lands in the last slot
    int sx = bx + slot * (bw + gap) / 14, ex = bx + (slot + 1) * (bw + gap) / 14 - gap;
    long v = i >= 0 ? win[i].tokens : 0;
    int h = (int)((long long)v * barH / mx);
    if (v > 0 && h < 2)
      h = 2; // a used day never vanishes
    bool today = i == show - 1;
    if (h > 0)
      t.fillRect(sx, base - h, ex - sx, h, today ? C_CORAL : C_IDLE);
    if (i >= 0)
      ui::gtext(dayLetter(win[i].date), (sx + ex) / 2, ui::capMid(&VT18, base + 12), &VT18,
                today ? C_CORAL : C_MUTED, C_CARD, C_BASELINE);
  }
  t.drawFastHLine(bx, base, bw, C_EDGE);
  char v[3][12];
  ui::fmtTok(week, v[0], sizeof(v[0]));
  ui::fmtTok(weekN ? week / weekN : 0, v[1], sizeof(v[1]));
  ui::fmtTok(show ? win[show - 1].tokens : 0, v[2], sizeof(v[2]));
  static const char *const K[3] = {"7 dias", "Média", "Hoje"};
  int top = base + 26;
  t.drawFastHLine(bx, top - 4, bw, C_LINE);
  for (int k = 0; k < 3; k++) {
    uint16_t col = k == 2 ? C_CORAL : C_TEXT;
    if (land) { // three columns: label over value
      int x = bx + k * bw / 3;
      ui::gtext(K[k], x, ui::capMid(&Silk16, top + 10), &Silk16, C_MUTED, C_CARD,
                L_BASELINE);
      ui::gtext(v[k], x, ui::capMid(&VT25, top + 32), &VT25, col, C_CARD, L_BASELINE);
    } else { // three rows: label left, value right
      int y = top + 12 + k * 26;
      ui::gtext(K[k], bx, ui::capMid(&Silk16, y), &Silk16, C_MUTED, C_CARD, L_BASELINE);
      ui::gtext(v[k], bx + bw, ui::capMid(&VT25, y), &VT25, col, C_CARD, R_BASELINE);
    }
  }
}

// ---- Atividade: a GitHub-style grid of the days in the history ring ----
// "YYYY-MM-DD" -> days since 1970-01-01 (Hinnant's days_from_civil); -1 bad
static long dayNum(const char *d) {
  if (strlen(d) < 10 || d[4] != '-' || d[7] != '-')
    return -1;
  int y = atoi(d), m = atoi(d + 5), day = atoi(d + 8);
  if (m < 1 || m > 12 || day < 1 || day > 31)
    return -1;
  y -= m <= 2;
  long era = y / 400, yoe = y - era * 400;
  long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  return era * 146097 + (yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}

// a in RGB565 moved k/256 of the way to b
static uint16_t mix565(uint16_t a, uint16_t b, int k) {
  int r = (a >> 11) + (((b >> 11) - (a >> 11)) * k >> 8);
  int g = (a >> 5 & 63) + (((b >> 5 & 63) - (a >> 5 & 63)) * k >> 8);
  int bl = (a & 31) + (((b & 31) - (a & 31)) * k >> 8);
  return r << 11 | g << 5 | bl;
}

void renderMap() {
  TFT_eSPI &t = ui::tft();
  int W = t.width(), H = t.height();
  bool land = ui::landscape();
  usageBackBtn = {0, 0, W, HEAD_H}; // the header goes back, as on Tendências
  t.fillScreen(C_BG);
  renderTopBar();
  int cx = 4, cy = 34, cw = W - 8, ch = H - cy - 4;
  ui::drawPanel(t, cx, cy, cw, ch, 8, C_CARD, C_EDGE);
  ui::gtext("Atividade", cx + 10, ui::capMid(&Silk16, cy + 13), &Silk16, C_MUTED, C_CARD,
            L_BASELINE);
  ui::gtext("5 semanas", cx + cw - 10, ui::capMid(&VT18, cy + 13), &VT18, C_MUTED, C_CARD,
            R_BASELINE);
  int n;
  const app::DayStat *days = app::historyDays(n);
  long today = n ? dayNum(days[n - 1].date) : -1;
  long mx = 1, total = 0, best = 0;
  int active = 0;
  for (int i = 0; i < n; i++) {
    mx = max(mx, days[i].tokens);
    if (dayNum(days[i].date) > today - 35) {
      total += days[i].tokens;
      active += days[i].tokens > 0;
      best = max(best, days[i].tokens);
    }
  }
  // weeks are columns (this week on the right), weekdays rows, Sunday on top
  const int WEEKS = 5, cell = land ? 20 : 24, step = cell + 3;
  int gx = cx + 30, gy = cy + 28;
  static const char *const L[7] = {"D", "S", "T", "Q", "Q", "S", "S"};
  for (int r = 0; r < 7; r++)
    ui::gtext(L[r], cx + 12, ui::capMid(&VT18, gy + r * step + cell / 2), &VT18, C_MUTED,
              C_CARD, L_BASELINE);
  long sunday = today < 0 ? 0 : today - (today + 4) % 7; // 1970-01-01 was a Thursday
  for (int c = 0; c < WEEKS; c++)
    for (int r = 0; r < 7; r++) {
      long dn = sunday - (WEEKS - 1 - c) * 7 + r;
      if (today >= 0 && dn > today)
        continue; // the rest of this week
      long v = 0;
      for (int i = 0; i < n; i++)
        if (dayNum(days[i].date) == dn)
          v = days[i].tokens;
      // four shades over the busiest day; none = the track colour
      int lvl = v <= 0 ? 0 : (int)min(4LL, 1 + (long long)v * 4 / (mx + 1));
      static const int K[5] = {0, 90, 150, 205, 256};
      uint16_t col = mix565(C_TRACK, C_CORAL, K[lvl]);
      t.fillRoundRect(gx + c * step, gy + r * step, cell, cell, 3, col);
      if (dn == today)
        t.drawRoundRect(gx + c * step - 1, gy + r * step - 1, cell + 2, cell + 2, 4, C_TEXT);
    }
  char v[3][12];
  ui::fmtTok(total, v[0], sizeof(v[0]));
  snprintf(v[1], sizeof(v[1]), "%d", active);
  ui::fmtTok(best, v[2], sizeof(v[2]));
  static const char *const K[3] = {"tokens", "dias ativos", "maior dia"};
  for (int k = 0; k < 3; k++) {
    uint16_t col = k == 0 ? C_CORAL : C_TEXT;
    if (land) { // a column to the right of the grid: label over value
      int x = gx + WEEKS * step + 14, y = gy + 8 + k * 56;
      ui::gtext(K[k], x, ui::capMid(&Silk16, y), &Silk16, C_MUTED, C_CARD, L_BASELINE);
      ui::gtext(v[k], x, ui::capMid(&VT25, y + 22), &VT25, col, C_CARD, L_BASELINE);
    } else { // three columns under it
      int x = cx + 10 + k * (cw - 20) / 3, y = gy + 7 * step + 12;
      ui::gtext(K[k], x, ui::capMid(&VT18, y), &VT18, C_MUTED, C_CARD, L_BASELINE);
      ui::gtext(v[k], x, ui::capMid(&VT25, y + 22), &VT25, col, C_CARD, L_BASELINE);
    }
  }
}

} // namespace screens
