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

// Clawd sits top left (top centre standing, render::layoutRegion); beside him
// (under him standing) the text column: the state chip, the verb big, the
// sessions line and the ritmo pips. Under both, the two cards side by side
// (stacked standing): "Hoje" with today's tokens and the 7-day bars, and
// ações / turnos / tempo. On your turn the column says why and Entendi takes
// the cards' place.
struct Geo {
  int colX, colW;   // the text column: left edge (its centre standing), width
  bool centre;      // standing: the column is centred under Clawd
  int chipY;        // the state chip's top
  int verbCy, subCy, pipY; // verb / sessions capital centres, ritmo row top
  int msgCy[3];     // your turn: the message lines' centres (0 = unused)
  ui::Rect c1;      // "Hoje": the number + the 7-day bars
  int lblCy;        // its labels' centre line
  ui::Rect tok;     // the number's cell...
  int tokX, tokCy, tokMax; // ... its x, capital centre and width
  ui::Rect bars;
  int barStep, barW;
  ui::Rect c2;      // ações / turnos / tempo
  bool rows;        // as three rows (lying down) or three columns (standing)
  int cell[3];      // row centre lines, or column centres
  int c2LblCy, c2ValCy; // columns: the labels' and values' centre lines
};
static const Geo LAND = {126, 190, false, 38, 72, 100, 112, {64, 88, 112},
                         {4, 126, 154, 110}, 140, {8, 158, 98, 44}, 14, 180, 92,
                         {108, 164, 44, 60}, 6, 4,
                         {162, 126, 154, 110}, true, {144, 180, 216}, 0, 0};
static const Geo PORT = {120, 228, true, 126, 162, 188, 198, {164, 190, 0},
                         {4, 208, 232, 56}, 220, {8, 230, 150, 32}, 14, 246, 140,
                         {168, 222, 60, 36}, 9, 6,
                         {4, 268, 232, 48}, false, {43, 120, 197}, 280, 302};
static const Geo &G() { return landscape() ? LAND : PORT; }
static int colLeft() { return G().centre ? G().colX - G().colW / 2 : G().colX; }
static bool yourTurn = false; // set by renderStatic: the column holds a message
                              // (your turn, or asleep)
static bool cardsOn = false;  // ... and the cards are under it (not on your turn)
static const char *const LBL[3] = {"ações", "turnos", "tempo"}; // the second card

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

// charging on a dumb charger (IO35): the fill climbs from the level to full
static const uint32_t CHG_STEP_MS = 400;
static const int CHG_STEPS = 5;
static int chargeFrame() { return (millis() / CHG_STEP_MS) % CHG_STEPS; }

static void drawBatteryGlyph() {
  TFT_eSPI &t = tft();
  bool cable = app::battery::onCable(), chg = app::battery::charging();
  int pct = app::battery::percent();
  uint16_t col = chg ? C_OK : cable ? C_MUTED : pct >= 20 ? C_MUTED : (pct >= 10 ? C_AMBER : C_NO);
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
  if (chg)
    fw += (w - 4 - fw) * chargeFrame() / (CHG_STEPS - 1);
  if (fw > 0)
    t.fillRect(x + 2, y + 2, fw, h - 4, col);
}

// the glyph, and the charge in % on its left whenever a cell is fitted (on
// the cable too: it reads as charging); room for "100%" (BATT_TEXT_W)
static const int BATT_TEXT_W = 38;
void renderBattery() {
  drawBatteryGlyph();
  int x = tft().width() - 58;
  char b[8] = "";
  if (app::battery::hasBattery())
    snprintf(b, sizeof(b), "%d%%", app::battery::percent());
  blitText(x - 4 - BATT_TEXT_W, 6, BATT_TEXT_W, 20, b, x - 4, capMid(&VT20, 15), &VT20,
           C_MUTED, C_BG, R_BASELINE, BATT_TEXT_W);
}

void renderBatteryIfChanged() {
  static int lastKey = -1;
  int pct = app::battery::percent();
  int key = (app::battery::onCable() ? 1000 : 0) + (app::battery::hasBattery() ? pct : -1) +
            (app::battery::charging() ? 2000 + 200 * chargeFrame() : 0);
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

void renderTopBar() {
  TFT_eSPI &t = tft();
  net::AppState &s = net::hub.state();
  t.fillRect(0, 0, t.width(), HEAD_H, C_BG);
  String name = String("< ") + (s.focus.length() ? s.focus : String("Claude"));
  gtextClamp(name.c_str(), 8, 22, &VT25, C_TEXT, C_BG, L_BASELINE,
             t.width() - 80 - BATT_TEXT_W); // up to the battery's %
  renderBattery();
  drawLink(t, s.linkUp);
  t.drawFastHLine(8, HEAD_H, t.width() - 16, C_LINE);
}

// the chip on screen: repainted only when its word or colour moves (the
// verb under it rotates every few seconds)
static String chipShown;
static uint16_t chipCol = 0;
static int pipsShown = -1;

// the verb under the chip: the busy whimsy / the tool's verb / the idle line;
// other states have just their chip
static const char *verbText(const char *st) {
  return !strcmp(st, "busy") || isWork(st) || !strcmp(st, "idle") ? labelText(st) : "";
}

void renderHeadline(const char *st) {
  TFT_eSPI &t = tft();
  const Geo &g = G();
  const char *chip = stateLabel(st);
  const net::AppState &s = net::hub.state();
  if (s.fxLbl.length() && s.fx == st) // a reaction with its own word ("PUSH FEITO")
    chip = s.fxLbl.c_str();
  uint16_t col = stateColor(st);
  if (chipShown != chip || chipCol != col) {
    chipShown = chip;
    chipCol = col;
    t.fillRect(colLeft(), g.chipY, g.colW, CHIP_H, C_BG);
    int w = textW(chip, &Silk16) + 12;
    drawChip(t, g.centre ? g.colX - w / 2 : g.colX, g.chipY, chip, col, true);
  }
  if (yourTurn)
    return; // the column holds the message
  static const GFXfont *const VERB[] = {&VT50, &VT25, &VT20};
  const char *v = verbText(st);
  const GFXfont *f = fitFont(v, g.colW, VERB, 3);
  // its box starts under the chip: wiping from verbCy - 22 ate the chip's foot
  int top = g.chipY + CHIP_H + 2;
  blitText(colLeft(), top, g.colW, g.verbCy + 22 - top, v, g.colX, capMid(f, g.verbCy), f,
           col, C_BG, g.centre ? C_BASELINE : L_BASELINE, g.colW);
}

void renderStatusBar(const char *st) {
  renderHeadline(st);
  drawLink(tft(), net::hub.state().linkUp);
}

// ritmo: five squares lit by the hook's tool calls in the last minute.
// shortcut: 1 + burst / 3 (burst 12+ lights all five), retune if it reads off
static void drawPips(bool force) {
  if (yourTurn)
    return;
  int burst = net::hub.state().burst;
  int lit = burst <= 0 ? 0 : min(5, 1 + burst / 3);
  if (!force && lit == pipsShown)
    return;
  pipsShown = lit;
  const Geo &g = G();
  int w = 5 * 8 + 4 * 4, x = g.centre ? g.colX - w / 2 : g.colX;
  for (int i = 0; i < 5; i++)
    tft().fillRect(x + i * 12, g.pipY, 8, 8, i < lit ? C_CORAL : C_TRACK);
}

void renderQueue() {
  if (yourTurn)
    return;
  Nums n = nums();
  char b[40];
  int k = snprintf(b, sizeof(b), "%d %s", n.sess, n.sess == 1 ? "sessão" : "sessões");
  if (n.agents > 0 && k < (int)sizeof(b))
    snprintf(b + k, sizeof(b) - k, " · %d subag.", n.agents);
  const Geo &g = G();
  blitText(colLeft(), g.subCy - 11, g.colW, 22, b, g.colX, capMid(&VT20, g.subCy), &VT20,
           C_TEXT, C_BG, g.centre ? C_BASELINE : L_BASELINE, g.colW);
  drawPips(false);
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
  if (force || strcmp(v.tok, p.tok)) {
    static const GFXfont *const TOK[] = {&VT50, &VT25};
    const GFXfont *f = fitFont(v.tok, g.tokMax, TOK, 2);
    blitText(g.tok.x, g.tok.y, g.tok.w, g.tok.h, v.tok, g.tokX, capMid(f, g.tokCy), f,
             C_TEXT, C_CARD, L_BASELINE, g.tokMax);
  }
  const char *cell[3] = {v.nt, v.nu, v.dur}, *was[3] = {p.nt, p.nu, p.dur};
  const ui::Rect &c2 = g.c2;
  for (int i = 0; i < 3; i++) {
    if (!force && !strcmp(cell[i], was[i]))
      continue;
    if (g.rows) { // right-aligned on its row, past its label (never over it)
      int rx = c2.x + c2.w - 10, w = c2.w - 28 - textW(LBL[i], &Silk16);
      blitText(rx - w, g.cell[i] - 12, w, 24, cell[i], rx, capMid(&VT25, g.cell[i]), &VT25,
               C_TEXT, C_CARD, R_BASELINE, w);
    } else { // centred under its label
      int w = c2.w / 3 - 8;
      blitText(g.cell[i] - w / 2, g.c2ValCy - 12, w, 24, cell[i], g.cell[i],
               capMid(&VT25, g.c2ValCy), &VT25, C_TEXT, C_CARD, C_BASELINE, w);
    }
  }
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
  gtext("Hoje", c1.x + 10, capMid(&Silk16, g.lblCy), &Silk16, C_MUTED, C_CARD, L_BASELINE);
  gtext("7 dias", c1.x + c1.w - 10, capMid(&Silk16, g.lblCy), &Silk16, C_DIM, C_CARD,
        R_BASELINE);
  drawPanel(t, c2.x, c2.y, c2.w, c2.h, 8, C_CARD, C_EDGE);
  for (int i = 0; i < 3; i++) {
    if (g.rows) { // label left on its row, a divider under all but the last
      gtext(LBL[i], c2.x + 10, capMid(&Silk16, g.cell[i]), &Silk16, C_MUTED, C_CARD,
            L_BASELINE);
      if (i < 2)
        t.drawFastHLine(c2.x + 8, (g.cell[i] + g.cell[i + 1]) / 2, c2.w - 16, C_LINE);
    } else { // label over its value, dividers between the columns
      gtext(LBL[i], g.cell[i], capMid(&Silk16, g.c2LblCy), &Silk16, C_MUTED, C_CARD,
            C_BASELINE);
      if (i < 2)
        t.drawFastVLine((g.cell[i] + g.cell[i + 1]) / 2, c2.y + 8, c2.h - 16, C_LINE);
    }
  }
  drawValues(true);
  drawBars();
}

// black out everything under the top bar but Clawd's region (his own)
static void clearAroundClawd() {
  TFT_eSPI &t = tft();
  int W = t.width(), H = t.height();
  int x = render::REG_X, y = render::REG_Y, w = render::REG_W, h = render::REG_H;
  t.fillRect(0, HEAD_H + 1, W, y - HEAD_H - 1, C_BG);
  t.fillRect(0, y, x, h, C_BG);
  t.fillRect(x + w, y, W - x - w, h, C_BG);
  t.fillRect(0, y + h, W, H - y - h, C_BG);
}

void renderStatic(const char *st) {
  TFT_eSPI &t = tft();
  const Geo &g = G();
  renderTopBar();
  clearAroundClawd();
  replyBtn.w = 0; // only the your-turn screen has it
  bool asleep = !strcmp(st, "sleep");
  yourTurn = needsYou(st) || asleep;
  cardsOn = !needsYou(st);
  chipShown = ""; // the chip and the pips in full
  pipsShown = -1;
  renderHeadline(st);
  if (asleep) { // nobody at the PC: the column says so, today's numbers stay
    static const char *const L[3] = {"o Claude", "não está", "em uso"};
    static const char *const P[3] = {"o Claude não está", "em uso", ""};
    const char *const *m = landscape() ? L : P;
    for (int i = 0; i < 3 && g.msgCy[i]; i++)
      gtext(m[i], g.colX, capMid(&VT25, g.msgCy[i]), &VT25, C_MUTED, C_BG,
            g.centre ? C_BASELINE : L_BASELINE);
    drawCards();
    return;
  }
  if (yourTurn) { // the column says why; Entendi takes the cards' place
    bool done = !strcmp(st, "attention"); // finished, vs. asking (Notification)
    static const char *const DONE_L[3] = {"o Claude", "terminou e", "espera você"};
    static const char *const ASK_L[3] = {"o Claude", "precisa", "de você"};
    static const char *const DONE_P[3] = {"o Claude terminou", "e espera você", ""};
    static const char *const ASK_P[3] = {"o Claude precisa", "de você", ""};
    const char *const *m = landscape() ? (done ? DONE_L : ASK_L) : (done ? DONE_P : ASK_P);
    for (int i = 0; i < 3 && g.msgCy[i]; i++) {
      bool last = i == 2 || !g.msgCy[i + 1];
      gtext(m[i], g.colX, capMid(&VT25, g.msgCy[i]), &VT25, last ? C_AMBER : C_TEXT, C_BG,
            g.centre ? C_BASELINE : L_BASELINE);
    }
    // Claude's answer to read, when it came for what this screen shows
    net::AppState &ns = net::hub.state();
    int full = t.width() - 2 * ackBtn.x;
    ackBtn.w = full;
    if (ns.replyTxt.length() && (!ns.focus.length() || ns.focus == ns.replyProj)) {
      ackBtn.w = (full - 6) / 2;
      replyBtn = {ackBtn.x + ackBtn.w + 6, ackBtn.y, full - ackBtn.w - 6, ackBtn.h};
      drawButton(replyBtn, "Resposta", C_BG);
    }
    drawButton(ackBtn, "Entendi", C_CORAL, C_BG, C_CORAL);
    return;
  }
  renderQueue();
  drawPips(true);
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
  if (!cardsOn || needsYou(st)) // no cards on the your-turn screen
    return;
  drawPips(false);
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
