#include "subs.h"
#include "deck.h"
#include "home.h"
#include "layout.h"
#include "net/hub.h"
#include "ui/text.h"
#include "ui/theme.h"

namespace screens {

ui::Rect subsPanelBtn, runsOpenBtn;

static void bottomBtn(ui::Rect &r) {
  TFT_eSPI &t = ui::tft();
  r = {4, t.height() - 44, t.width() - 8, 40};
}

// "< title" in the agent's colour, a grey note after it, the battery and the
// link mark on the right; the note repaints alone (flicker-free) when !full
static void drawHead(const String &title, uint16_t col, const char *note, bool full) {
  TFT_eSPI &t = ui::tft();
  int W = t.width(), rx = W - 102; // up to the battery and its %
  String s = String("< ") + title;
  int tw = min(ui::textW(s.c_str(), &VT25), rx - 80);
  if (full) {
    t.fillRect(0, 0, W, HEAD_H, C_BG);
    ui::gtextClamp(s.c_str(), 8, 22, &VT25, col, C_BG, L_BASELINE, tw);
    t.drawFastHLine(8, HEAD_H, W - 16, C_LINE);
    renderBattery();
  }
  int nx = 8 + tw + 10;
  ui::blitText(nx, 4, rx - nx, 24, note, nx, 22, &VT20, C_MUTED, C_BG, L_BASELINE, rx - nx);
  t.fillRect(W - 24, 11, 12, 10, C_BG);
  ui::drawSignal(t, W - 24, 12, net::hub.state().linkUp);
}

static uint16_t tileCol(const net::SubTile &st) {
  return ui::agentColor(net::hub.state().subsColor, st.demand);
}

// ---- Subagentes ----
static int subViews(TileView *v) {
  net::AppState &s = net::hub.state();
  for (int i = 0; i < s.subsN; i++) {
    const net::SubTile &st = s.subs[i];
    TileView &o = v[i];
    o = TileView();
    o.name = st.name;
    o.act = st.act;
    o.col = tileCol(st);
    o.dim = ui::agentColor(s.subsColor, 0);
    o.working = st.working;
    o.waiting = st.waiting;
    o.corner = String(st.demand);
    o.chip = true;
    if (st.main) { // its subagents as small Clawds, as on the agents page
      int k = 0;
      for (int j = 0; j < s.subsN; j++)
        k += !s.subs[j].main && s.subs[j].demand == st.demand;
      o.mini = min(k, 2);
      o.more = k > 2 ? k - 2 : 0;
    }
  }
  return s.subsN;
}

void renderSubs(const String &proj, bool full) {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  static String shownSig[DECK_PER_PAGE];
  bool ready = s.subsProj == proj;
  int subN = 0;
  for (int i = 0; ready && i < s.subsN; i++)
    subN += !s.subs[i].main;
  char note[20];
  if (!ready)
    snprintf(note, sizeof(note), "...");
  else
    snprintf(note, sizeof(note), subN == 1 ? "1 subagente" : subN ? "%d subagentes"
                                                                  : "sem subagentes", subN);
  if (full) {
    t.fillScreen(C_BG);
    bottomBtn(subsPanelBtn);
    ui::drawButton(subsPanelBtn, "Painel", C_BG);
    for (String &g : shownSig)
      g = "-";
  }
  drawHead(proj, ui::agentColor(ready ? s.subsColor : 0, 1), note, full);
  if (!ready) { // the bridge hasn't answered the "view" yet
    if (full)
      ui::gtext("carregando", t.width() / 2, ui::capMid(&VT25, 110), &VT25, C_MUTED, C_BG,
                C_BASELINE);
    return;
  }
  if (shownSig[0] == "-") // wipe the "carregando" line and the gaps once
    t.fillRect(0, CONTENT_Y, t.width(), subsPanelBtn.y - 4 - CONTENT_Y, C_BG);
  TileView v[DECK_PER_PAGE];
  paintTiles(v, subViews(v), shownSig);
}

void animateSubs(uint32_t now) {
  static TileView v[DECK_PER_PAGE];
  static int n = 0;
  static uint32_t seq = 0xFFFFFFFF;
  if (net::hub.state().subsSeq != seq) {
    seq = net::hub.state().subsSeq;
    n = subViews(v);
  }
  animateTiles(v, n, now);
}

int subsTileAt(int x, int y) { return tileAt(net::hub.state().subsN, x, y); }

String subsKey(int idx) {
  const net::SubTile &t = net::hub.state().subs[idx];
  // a session's activity changes with every tool: it is known by its demand
  return t.main ? String("m") + t.demand : String("s") + t.demand + t.name + '\n' + t.act;
}

int subsFind(const String &key) {
  for (int i = 0; i < net::hub.state().subsN; i++)
    if (subsKey(i) == key)
      return i;
  return -1;
}

// ---- Execuções ----
static void fmtAge(uint32_t ms, char *b, size_t n) {
  uint32_t s = ms / 1000;
  if (s < 60)
    snprintf(b, n, "%lus", (unsigned long)s);
  else if (s < 3600)
    snprintf(b, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
  else
    snprintf(b, n, "%luh", (unsigned long)(s / 3600));
}

static const int MASCOT_X = 10, MASCOT_Y = 42, TEXT_X = 70, BAR_Y = 82, LIST_Y = 96;
static int rowH() { // five rows between the list's top and the button
  return min(24, (ui::tft().height() - 48 - LIST_Y) / net::MAX_RUNS);
}

// one tool call: status mark, tool, what it worked on, its age (the running
// one in the tile's colour); drawn on a row-sized sprite, or in place
static void drawRow(TFT_eSPI &c, int oy, const net::Run *r, uint16_t col, uint32_t now) {
  int W = ui::tft().width(), h = rowH(), cy = oy + h / 2;
  c.fillRect(0, oy, W, h, C_BG);
  if (!r)
    return;
  if (r->st == 0)
    c.fillRect(10, cy - 4, 8, 8, col);
  else if (r->st == 1) { // a check
    c.drawLine(10, cy, 13, cy + 3, C_OK);
    c.drawLine(13, cy + 3, 18, cy - 3, C_OK);
    c.drawLine(10, cy + 1, 13, cy + 4, C_OK);
    c.drawLine(13, cy + 4, 18, cy - 2, C_OK);
  } else { // a cross
    c.drawLine(10, cy - 4, 17, cy + 3, C_NO);
    c.drawLine(17, cy - 4, 10, cy + 3, C_NO);
    c.drawLine(11, cy - 4, 18, cy + 3, C_NO);
    c.drawLine(18, cy - 4, 11, cy + 3, C_NO);
  }
  char age[10];
  fmtAge(now - r->at, age, sizeof(age));
  int base = ui::capMid(&VT20, cy);
  ui::gtextClampC(c, r->tool.c_str(), 26, base, &VT20, r->st == 0 ? col : C_TEXT, C_BG,
                  L_BASELINE, 56);
  ui::gtextC(c, age, W - 10, base, &VT20,
             r->st == 0 ? col : r->st == 2 ? C_NO : C_MUTED, C_BG, R_BASELINE);
  ui::gtextClampC(c, r->arg.c_str(), 88, base, &VT20, r->st == 0 ? C_TEXT : C_MUTED, C_BG,
                  L_BASELINE, W - 88 - 52);
}

static void drawRuns(const net::SubTile &st, uint16_t col, uint32_t now) {
  TFT_eSPI &t = ui::tft();
  int h = rowH();
  TFT_eSprite spr(&t);
  spr.setColorDepth(16);
  bool ok = spr.createSprite(t.width(), h);
  for (int i = 0; i < net::MAX_RUNS; i++) {
    const net::Run *r = i < st.runN ? &st.runs[i] : nullptr;
    if (ok) {
      drawRow(spr, 0, r, col, now);
      spr.pushSprite(0, LIST_Y + i * h);
    } else {
      drawRow(t, LIST_Y + i * h, r, col, now); // low heap: in place (may flicker)
    }
  }
  if (ok)
    spr.deleteSprite();
}

static void drawRunBar(const net::SubTile &st, uint16_t col, uint32_t f) {
  int x = TEXT_X, w = ui::tft().width() - 10 - x, segs = 12, gap = 2;
  for (int i = 0; i < segs; i++) {
    bool lit = (i - (int)(f % segs) + segs) % segs < 4;
    uint16_t c = st.working ? (lit ? col : C_TRACK) : st.waiting ? C_AMBER : C_TRACK;
    int sx = x + i * (w + gap) / segs, ex = x + (i + 1) * (w + gap) / segs - gap;
    ui::tft().fillRect(sx, BAR_Y, ex - sx, 4, c);
  }
}

void renderRuns(int idx, bool full) {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  if (idx < 0 || idx >= s.subsN)
    return;
  const net::SubTile &st = s.subs[idx];
  uint16_t col = tileCol(st);
  uint32_t now = millis();
  int W = t.width();
  char note[40];
  snprintf(note, sizeof(note), "%s · %u", s.subsProj.c_str(), (unsigned)st.demand);
  if (full) {
    t.fillScreen(C_BG);
    bottomBtn(runsOpenBtn);
    ui::drawButton(runsOpenBtn, "Abrir no PC", C_BG);
    ui::drawMascot(t, MASCOT_X, MASCOT_Y, 4, st.working || st.waiting
                                                 ? col
                                                 : ui::agentColor(s.subsColor, 0));
    t.drawFastHLine(8, LIST_Y - 6, W - 16, C_LINE);
  }
  drawHead(st.main ? String("principal") : st.name, col, note, full);
  // the task, then its state, tool calls and time
  ui::blitText(TEXT_X, 40, W - TEXT_X - 8, 20, st.act.length() ? st.act.c_str() : "-",
               TEXT_X, ui::capMid(&VT25, 50), &VT25, C_TEXT, C_BG, L_BASELINE,
               W - TEXT_X - 8);
  char line[48], dur[10];
  fmtAge(now - st.start, dur, sizeof(dur));
  snprintf(line, sizeof(line), "%s  %u %s  %s",
           st.working ? "trabalhando" : st.waiting ? "sua vez" : "ocioso",
           (unsigned)st.tools, st.tools == 1 ? "ação" : "ações", dur);
  ui::blitText(TEXT_X, 62, W - TEXT_X - 8, 16, line, TEXT_X, ui::capMid(&VT20, 70), &VT20,
               st.working ? col : st.waiting ? C_AMBER : C_MUTED, C_BG, L_BASELINE,
               W - TEXT_X - 8);
  drawRunBar(st, col, 0);
  drawRuns(st, col, now);
}

void animateRuns(int idx, uint32_t now) {
  net::AppState &s = net::hub.state();
  if (idx < 0 || idx >= s.subsN || !s.subs[idx].working)
    return;
  static uint32_t shown = 0;
  uint32_t f = now / 130;
  if (f != shown) {
    shown = f;
    drawRunBar(s.subs[idx], tileCol(s.subs[idx]), f);
  }
}

} // namespace screens
