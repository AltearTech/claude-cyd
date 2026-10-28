#include "home.h"
#include "layout.h"
#include "app/ctx.h"
#include "app/activity.h"
#include "app/battery.h"
#include "app/history.h"
#include "net/hub.h"
#include "render/character.h"
#include "ui/text.h"
#include "ui/theme.h"
#include "ui/widgets.h"

using namespace app;
using namespace ui;

namespace screens {

// Lying down, the left column holds the state label, Clawd, the sessions line
// and the ações / turnos / tempo card, the right column the "Hoje" card with
// today's tokens and the 7-day bars (or, on your turn, the message + Entendi).
// Standing, the two cards stack under Clawd at the full width.
struct Geo {
  int colW;                                // Clawd's column (all of it standing)
  ui::Rect c1;                             // "Hoje": the number + the 7-day bars
  ui::Rect tok;                            // the number's cell...
  int tokX, tokBase, tokMax;               // ... its x, baseline and width
  ui::Rect bars;
  int barStep, barW;
  ui::Rect c2;                             // ações / turnos / tempo
  int cellX[3], cellHalf, valY, valBase;   // column centres, value cells
  int lblCy;                               // the labels' capital centre line
  const GFXfont *lbl, *sub;                // labels' font, the sessions line's
};
static const Geo LAND = {166, {168, 36, 148, 200}, {172, 60, 140, 48}, 176, 98, 134,
                         {178, 128, 128, 92}, 19, 14, {4, 172, 158, 64},
                         {30, 83, 136}, 25, 200, 219, 188, &VT20, &VT20};
static const Geo PORT = {240, {6, 184, 228, 68}, {12, 206, 132, 44}, 14, 240, 130,
                         {148, 208, 74, 36}, 11, 8, {6, 258, 228, 56},
                         {44, 120, 196}, 36, 282, 299, 270, &Silk16, &VT25};
static const Geo &G() { return landscape() ? LAND : PORT; }
static int subY() { return render::REG_Y + render::REG_H; } // the sessions line

// rotating "busy" verb / idle line indices, advanced by the loop's sync signals
static int verbIdx = 0;
static int idleIdx = 0;

// Animated (eased) copies of the live counters, so a value rolls toward its new
// total like an odometer instead of snapping.
static long long dToday = 0;
static int dTools = 0, dTurns = 0;
static uint32_t lastDurSec = 0xFFFFFFFF;

static bool tickToward(long long &d, long long target) {
  if (d == target) return false;
  long long step = (target - d) / 4; // ease-out roll
  if (step == 0) step = target > d ? 1 : -1;
  d += step;
  return true;
}
static bool tickTowardI(int &d, int target) {
  if (d == target) return false;
  int step = (target - d) / 4;
  if (step == 0) step = target > d ? 1 : -1;
  d += step;
  return true;
}

// The numbers shown: the project a tile picked on the agents page, else all.
struct Nums {
  long long tok;
  int tools, turns, sess, agents;
  uint32_t start; // millis() the timed session began; 0 = none
};
static Nums nums() {
  net::AppState &s = net::hub.state();
  if (const net::Project *p = net::focusProject())
    return {p->tokens, p->tools, p->turns, p->sessions, p->agents, p->start};
  return {s.tokens, s.tools, s.turns, s.sessions, s.agents, ctx.sessionStart};
}

static bool needsYou(const char *st) {
  return !strcmp(st, "attention") || !strcmp(st, "notification");
}

// The state label: while busy, the device-rotated whimsy verb (synced to the
// animation); a tool-specific activity gets its own verb; idle a gently
// rotating line; everything else its state word.
static const char *labelText(const char *st) {
  if (!strcmp(st, "busy"))
    return WHIMSY[verbIdx];
  if (isWork(st))
    return actVerb(st);
  if (!strcmp(st, "idle"))
    return IDLE_MSGS[idleIdx];
  return stateLabel(st);
}

// ---- top bar: the way back (project name), battery, link mark ----
// "USB" in a 3x5 pixel font, one row per byte (bit 2 = left column)
static const uint8_t USB_GLYPHS[3][5] = {
    {5, 5, 5, 5, 7}, {7, 4, 7, 1, 7}, {6, 5, 6, 5, 6}};

void renderBattery() {
  TFT_eSPI &t = tft();
  bool cable = app::battery::onCable();
  int pct = app::battery::percent();
  uint16_t col = cable ? C_MUTED : pct >= 20 ? C_MUTED : (pct >= 10 ? C_AMBER : C_NO);
  int x = tft().width() - 58, y = 10, w = 20, h = 11;
  t.fillRect(x, y, w + 3, h, C_BG); // the cell, nub included
  t.drawRect(x, y, w, h, col);
  t.fillRect(x + w, y + 3, 2, h - 6, col); // nub
  if (cable) { // on the cable (or no cell): the level means nothing, say USB
    for (int g = 0; g < 3; g++)
      for (int r = 0; r < 5; r++)
        for (int c = 0; c < 3; c++)
          if (USB_GLYPHS[g][r] & (4 >> c))
            t.drawPixel(x + 4 + g * 4 + c, y + 3 + r, C_TEXT);
    return;
  }
  int fw = (w - 4) * pct / 100;
  if (fw > 0)
    t.fillRect(x + 2, y + 2, fw, h - 4, col);
}

void renderBatteryIfChanged() {
  static int lastKey = -1;
  int pct = app::battery::percent();
  int key = app::battery::onCable()
                ? -2
                : (pct / 5) * 10 + (pct >= 20 ? 0 : (pct >= 10 ? 1 : 2));
  if (key == lastKey)
    return;
  lastKey = key;
  renderBattery();
}

// signal bars: green while a bridge is attached, one red bar when not
static void drawLink(TFT_eSPI &t, bool up) {
  int x = t.width() - 24;
  t.fillRect(x, 11, 12, 10, C_BG);
  drawSignal(t, x, 12, up);
}

static void drawTopBar() {
  TFT_eSPI &t = tft();
  net::AppState &s = net::hub.state();
  t.fillRect(0, 0, t.width(), HEAD_H, C_BG);
  String name = String("< ") + (s.focus.length() ? s.focus : String("Claude"));
  gtextClamp(name.c_str(), 8, 22, &VT25, C_TEXT, C_BG, L_BASELINE,
             t.width() - 76); // up to the battery
  renderBattery();
  drawLink(t, s.linkUp);
}

void renderHeadline(const char *st) {
  int w = G().colW - 8;
  blitText(4, HEAD_H + 4, w, 20, labelText(st), G().colW / 2,
           capMid(&Silk16, HEAD_H + 14), &Silk16, stateColor(st), C_BG,
           C_BASELINE, w);
}

void renderStatusBar(const char *st) {
  renderHeadline(st);
  drawLink(tft(), net::hub.state().linkUp);
}

void renderQueue() {
  Nums n = nums();
  char b[40];
  int k = snprintf(b, sizeof(b), "%d %s", n.sess, n.sess == 1 ? "sessão" : "sessões");
  if (n.agents > 0 && k < (int)sizeof(b))
    snprintf(b + k, sizeof(b) - k, " · %d subag.", n.agents);
  const Geo &g = G();
  blitText(4, subY() + 1, g.colW - 8, 22, b, g.colW / 2, capMid(g.sub, subY() + 10),
           g.sub, C_MUTED, C_BG, C_BASELINE, g.colW - 8);
}

// ---- the two cards ----
struct StatText {
  char tok[12], nt[8], nu[8], dur[14];
};
static void formatStats(StatText &o) {
  fmtTok(dToday, o.tok, sizeof(o.tok));
  snprintf(o.nt, sizeof(o.nt), "%d", dTools);
  snprintf(o.nu, sizeof(o.nu), "%d", dTurns);
  uint32_t start = nums().start;
  fmtDur(start ? (millis() - start) : 0, o.dur, sizeof(o.dur));
}
static StatText prevStats; // last-drawn text per cell: repaint only what changed

static void drawValues(bool force) {
  StatText v;
  formatStats(v);
  const StatText &p = prevStats;
  const Geo &g = G();
  if (force || strcmp(v.tok, p.tok))
    blitText(g.tok.x, g.tok.y, g.tok.w, g.tok.h, v.tok, g.tokX, g.tokBase, &VT50,
             C_TEXT, C_CARD, L_BASELINE, g.tokMax);
  const char *cell[3] = {v.nt, v.nu, v.dur}, *was[3] = {p.nt, p.nu, p.dur};
  for (int i = 0; i < 3; i++)
    if (force || strcmp(cell[i], was[i]))
      blitText(g.cellX[i] - g.cellHalf, g.valY, 2 * g.cellHalf, 24, cell[i], g.cellX[i],
               g.valBase, &VT25, C_TEXT, C_CARD, C_BASELINE, 2 * g.cellHalf);
  prevStats = v;
}

// The last 7 days of tokens (the per-day ring is for all projects), today in
// the right-most slot, each bar scaled to the busiest day; a day with no
// record is a stub in the track colour. Swipe left for 14 (renderTrends).
template <class Canvas> static void plotBars(Canvas &c, int ox, int oy) {
  int n;
  const DayStat *days = historyDays(n);
  int show = n < 7 ? n : 7;
  const DayStat *win = days + (n - show);
  long mx = 1;
  for (int i = 0; i < show; i++)
    if (win[i].tokens > mx)
      mx = win[i].tokens;
  const Geo &g = G();
  for (int slot = 0; slot < 7; slot++) {
    int x = ox + slot * g.barStep, i = slot - (7 - show);
    int h = i >= 0 ? (int)((long long)win[i].tokens * g.bars.h / mx) : 0;
    if (i >= 0 && win[i].tokens > 0 && h < 2)
      h = 2; // a used day never vanishes
    if (h > 0) // today orange, the days before it grey
      c.fillRect(x, oy + g.bars.h - h, g.barW, h, i == show - 1 ? C_CORAL : C_IDLE);
    else
      c.fillRect(x, oy + g.bars.h - 2, g.barW, 2, C_TRACK);
  }
}
static void drawBars() {
  TFT_eSPI &t = tft();
  const ui::Rect &b = G().bars;
  TFT_eSprite spr(&t); // concrete type: its own fill, never the screen's
  spr.setColorDepth(16);
  if (spr.createSprite(b.w, b.h)) {
    spr.fillSprite(C_CARD);
    plotBars(spr, 0, 0);
    spr.pushSprite(b.x, b.y);
    spr.deleteSprite();
  } else { // low heap: draw in place (may flicker)
    t.fillRect(b.x, b.y, b.w, b.h, C_CARD);
    plotBars(t, b.x, b.y);
  }
}

static void drawCards() {
  TFT_eSPI &t = tft();
  const Geo &g = G();
  const ui::Rect &c1 = g.c1, &c2 = g.c2;
  drawPanel(t, c1.x, c1.y, c1.w, c1.h, 8, C_CARD, C_EDGE);
  gtext("Hoje", c1.x + 10, c1.y + 17, &Silk16, C_MUTED, C_CARD, L_BASELINE);
  gtext("7 dias", c1.x + c1.w - 10, c1.y + 17, &Silk16, C_DIM, C_CARD, R_BASELINE);
  drawPanel(t, c2.x, c2.y, c2.w, c2.h, 8, C_CARD, C_EDGE);
  t.drawFastVLine((g.cellX[0] + g.cellX[1]) / 2, c2.y + 8, c2.h - 16, C_EDGE);
  t.drawFastVLine((g.cellX[1] + g.cellX[2]) / 2, c2.y + 8, c2.h - 16, C_EDGE);
  static const char *const LBL[3] = {"ações", "turnos", "tempo"};
  for (int i = 0; i < 3; i++) // 6 letters of VT20 fit a 52 px cell; Silkscreen 76
    gtext(LBL[i], g.cellX[i], capMid(g.lbl, g.lblCy), g.lbl, C_MUTED, C_CARD,
          C_BASELINE);
  drawValues(true);
  drawBars();
}

void renderStatic(const char *st) {
  TFT_eSPI &t = tft();
  int W = t.width(), H = t.height(), colW = G().colW, sub = subY();
  drawTopBar();
  t.fillRect(0, HEAD_H, colW, render::REG_Y - HEAD_H, C_BG); // Clawd's region is his own
  renderHeadline(st);
  t.fillRect(0, sub, colW, H - sub, C_BG);
  t.fillRect(colW, HEAD_H, W - colW, H - HEAD_H, C_BG); // the right column (lying down)
  renderQueue();
  if (needsYou(st)) { // your turn: the cards give way to the acknowledge button
    bool done = !strcmp(st, "attention"); // finished, vs. asking (Notification)
    if (landscape()) { // three lines over Entendi, in the right column
      static const char *const DONE[3] = {"o Claude", "terminou e", "espera você"};
      static const char *const ASK[3] = {"o Claude", "precisa", "de você"};
      for (int i = 0; i < 3; i++)
        gtext((done ? DONE : ASK)[i], G().c1.x + 6, capMid(&VT25, 62 + i * 26), &VT25,
              i == 2 ? C_AMBER : C_TEXT, C_BG, L_BASELINE);
    } else {
      gtext(done ? "o Claude terminou" : "o Claude precisa", W / 2,
            capMid(&VT25, 196), &VT25, C_TEXT, C_BG, C_BASELINE);
      gtext(done ? "e espera você" : "de você", W / 2, capMid(&VT25, 220), &VT25,
            C_AMBER, C_BG, C_BASELINE);
    }
    drawButton(ackBtn, "Entendi", C_CORAL, C_BG, C_CORAL);
    return;
  }
  drawCards();
}

void seedStats() {
  Nums n = nums();
  dToday = n.tok;
  dTools = n.tools;
  dTurns = n.turns;
}

void rollStats(uint32_t now, const char *st) {
  static uint32_t lastRoll = 0;
  if (now - lastRoll <= 40)
    return;
  lastRoll = now;
  Nums n = nums();
  bool ch = false;
  ch |= tickToward(dToday, n.tok);
  ch |= tickTowardI(dTools, n.tools);
  ch |= tickTowardI(dTurns, n.turns);
  uint32_t durSec = n.start ? (now - n.start) / 1000 : 0;
  if (durSec != lastDurSec) {
    lastDurSec = durSec;
    ch = true;
  }
  if (needsYou(st)) // no cards on the your-turn screen
    return;
  if (ch)
    drawValues(false);
  // the bars follow today's total, at most once a second
  static uint32_t lastBars = 0;
  static long shownToday = -1;
  int nd;
  const DayStat *days = historyDays(nd);
  long today = nd > 0 ? days[nd - 1].tokens : 0;
  if (today != shownToday && now - lastBars > 1000) {
    lastBars = now;
    shownToday = today;
    drawBars();
  }
}

void rotateVerb() { verbIdx = (verbIdx + 1) % N_WHIMSY; }

void rotateIdle() { idleIdx = (idleIdx + 1) % N_IDLE; }

} // namespace screens
