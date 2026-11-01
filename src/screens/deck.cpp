#include "deck.h"
#include "home.h"
#include "layout.h"
#include "net/hub.h"
#include "pet.h"
#include "ui/text.h"
#include "ui/theme.h"
#include <time.h>

namespace screens {

ui::Rect deckHomeBtn, deckPetBtn, deckNextBtn; // set by deckLayout() + drawBottomBar()

// the grid under the header, above the bottom bar: 3 x 2 tiles of 100 x 74
// lying down, 2 x 3 of 113 x 74 standing
static int TILE_W = 100, COLS = 3;
static const int TILE_H = 74, GRID_X = 4, GAP_X = 6, GAP_Y = 6;
static void deckLayout() {
  int W = ui::tft().width(), barY = ui::tft().height() - 44;
  bool land = ui::landscape();
  TILE_W = land ? 100 : 113;
  COLS = land ? 3 : 2;
  deckHomeBtn = {GRID_X, barY, W - 2 * GRID_X, 40}; // widths: drawBottomBar()
  deckPetBtn = deckNextBtn = deckHomeBtn;
}
// Clawd in a tile: 24 x 14 in its top-left corner, his subagents beside him
static const int S = 2, MASCOT_Y = 6;
static const int MASCOT_X = 7;
// the animated box around a hopping Clawd (tile coords, see animateDeck): it
// must stay above the name's capitals (y 27)
static const int BOX_W = 32, BOX_H = 20;
static const int BOB[4] = {0, -2, -3, -2};

int deckPages() {
  int n = net::hub.state().projN;
  return n == 0 ? 1 : (n + DECK_PER_PAGE - 1) / DECK_PER_PAGE;
}

static void tileXY(int i, int &x, int &y) {
  x = GRID_X + (i % COLS) * (TILE_W + GAP_X);
  y = CONTENT_Y + (i / COLS) * (TILE_H + GAP_Y);
}

// A name that doesn't fit keeps its head and tail ("clau...-cyd"), which
// tells projects apart better than a cut end; cuts land on UTF-8 boundaries.
static String fitName(const String &s, int maxW, const GFXfont *f) {
  if (ui::textW(s.c_str(), f) <= maxW)
    return s;
  int n = s.length();
  for (int keep = n - 1; keep > 1; keep--) {
    int head = (keep + 1) / 2, tail = keep - head;
    while (head > 0 && (s[head] & 0xC0) == 0x80)
      head--;
    int from = n - tail;
    while (from < n && (s[from] & 0xC0) == 0x80)
      from++;
    String t = s.substring(0, head) + "..." + s.substring(from);
    if (ui::textW(t.c_str(), f) <= maxW)
      return t;
  }
  return "...";
}

// the "!" bubble of an agent waiting for you; drawn or erased (blinking)
static void drawBubble(TFT_eSPI &c, int x, int y, bool on) {
  c.fillRoundRect(x, y, 14, 14, 3, on ? C_AMBER : C_CARD);
  if (on)
    ui::gtextC(c, "!", x + 7, ui::capMid(&Silk16, y + 7), &Silk16, C_BG, C_AMBER,
               C_BASELINE);
}

// The activity bar along a tile's foot (tile coords x, y): three segments in
// the tile's colour sweeping along while it works (frame f), all amber while
// it waits for you, dark when idle.
static const int BAR_Y = 62, BAR_H = 4, BAR_SEGS = 8;
static void drawActBar(TFT_eSPI &c, int x, int y, const TileView &v, uint32_t f) {
  int w = TILE_W - 14, gap = 2;
  for (int i = 0; i < BAR_SEGS; i++) {
    bool lit = (i - (int)(f % BAR_SEGS) + BAR_SEGS) % BAR_SEGS < 3;
    uint16_t col = v.working ? (lit ? v.col : C_TRACK) : v.waiting ? C_AMBER : C_TRACK;
    int sx = x + i * (w + gap) / BAR_SEGS, ex = x + (i + 1) * (w + gap) / BAR_SEGS - gap;
    c.fillRect(sx, y, ex - sx, BAR_H, col);
  }
}

// One tile into its sprite: a rim in its colour while it works, amber while it
// waits for you, Clawd in its colour (dimmed when idle), small Clawds for its
// subagents, the corner (sessions, or the demand's number chip), the name,
// what it is doing and the activity bar. The sprite may hold only a band of
// the tile, starting at tile row `oy` (drawing outside it is clipped).
static void drawTile(TFT_eSprite &c, const TileView &v, int oy) {
  bool on = v.working || v.waiting;
  uint16_t body = on ? v.col : v.dim;
  c.fillSprite(C_BG);
  ui::drawPanel(c, 0, -oy, TILE_W, TILE_H, 8, C_CARD,
                v.working ? v.col : v.waiting ? C_AMBER : C_EDGE);
  int mx = MASCOT_X;
  ui::drawMascot(c, mx, MASCOT_Y - oy, S, body);
  for (int a = 0; a < v.mini && a < 2; a++) // up to two small subagents
    ui::drawMascot(c, mx + 30 + a * 14, MASCOT_Y + 7 - oy, 1, body);
  if (v.more) {
    char m[6];
    snprintf(m, sizeof(m), "+%u", (unsigned)v.more);
    ui::gtextC(c, m, mx + 58, MASCOT_Y + 14 - oy, &VT18, body, C_CARD, L_BASELINE);
  }
  if (v.waiting && !v.working)
    drawBubble(c, TILE_W - 20, 4 - oy, true);
  else if (v.chip && v.corner.length()) { // the demand's number, on its colour
    c.fillRoundRect(TILE_W - 20, 4 - oy, 14, 14, 3, body);
    ui::gtextC(c, v.corner.c_str(), TILE_W - 13, ui::capMid(&Silk16, 11 - oy), &Silk16,
               C_BG, body, C_BASELINE);
  } else if (v.corner.length()) // the session count
    ui::gtextC(c, v.corner.c_str(), TILE_W - 7, 18 - oy, &VT20, C_MUTED, C_CARD, R_BASELINE);
  int tw = TILE_W - 14; // the text column: 10 / 12 letters of VT20, 12 / 14 of VT18
  // left-aligned by baseline: the name (capitals 27..38), then the activity
  // (capitals 44..54); descenders end above the bar at 62
  ui::gtextC(c, fitName(v.name, tw, &VT20).c_str(), 7, 38 - oy, &VT20,
             on ? C_TEXT : C_NAME_IDLE, C_CARD, L_BASELINE);
  uint16_t col = v.working ? v.col : (v.waiting ? C_AMBER : C_MUTED);
  ui::gtextClampC(c, v.act.c_str(), 7, 54 - oy, &VT18, col, C_CARD, L_BASELINE, tw);
  drawActBar(c, 7, BAR_Y - oy, v, 0);
}

static String tileSig(const TileView &v) {
  return v.name + '\n' + v.act + '\n' + v.corner + '\n' + v.mini + '\n' + v.more + '\n' +
         v.working + v.waiting + '\n' + v.col;
}

void paintTiles(const TileView *v, int n, String *shownSig) {
  TFT_eSPI &t = ui::tft();
  if (!deckHomeBtn.w)
    deckLayout();
  TFT_eSprite spr(&t); // the concrete type: its own pushImage/fill, not the screen's
  spr.setColorDepth(16);
  int band = 0;
  for (int i = 0; i < DECK_PER_PAGE; i++) {
    int x, y;
    tileXY(i, x, y);
    String sig = i < n ? tileSig(v[i]) : String();
    if (sig == shownSig[i])
      continue;
    shownSig[i] = sig;
    if (i >= n) {
      t.fillRect(x, y, TILE_W, TILE_H, C_BG); // empty slot
      continue;
    }
    // A whole tile is 17 KB; short of such a block, bands of 1/2, 1/4 of it
    // (each still one pass, no flicker). shortcut: below a 9-row band the
    // tile skips this refresh.
    if (!band) {
      band = TILE_H;
      while (band >= 9 && !spr.createSprite(TILE_W, band))
        band /= 2;
    }
    if (band < 9) {
      shownSig[i] = "-"; // retried on the next refresh
      continue;
    }
    for (int oy = 0; oy < TILE_H; oy += band) {
      drawTile(spr, v[i], oy);
      spr.pushSprite(x, y + oy, 0, 0, TILE_W, min(band, TILE_H - oy));
    }
  }
  if (band >= 9)
    spr.deleteSprite();
}

int tileAt(int n, int x, int y) {
  for (int i = 0; i < n && i < DECK_PER_PAGE; i++) {
    int tx, ty;
    tileXY(i, tx, ty);
    if (x >= tx && x < tx + TILE_W && y >= ty && y < ty + TILE_H)
      return i;
  }
  return -1;
}

void animateTiles(const TileView *v, int n, uint32_t now) {
  static uint32_t shown = 0;
  uint32_t f = now / 130; // ~8 fps
  if (f == shown)
    return;
  shown = f;
  TFT_eSPI &t = ui::tft();
  static TFT_eSprite box(&t); // BOX_W x BOX_H, kept for the screen's lifetime
  if (!box.created() && !box.createSprite(BOX_W, BOX_H))
    return;
  for (int i = 0; i < n && i < DECK_PER_PAGE; i++) {
    int x, y;
    tileXY(i, x, y);
    if (v[i].working) { // Clawd hops in place, the bar sweeps
      box.fillSprite(C_CARD);
      ui::drawMascot(box, 4, MASCOT_Y - 2 + BOB[f % 4], S, v[i].col);
      box.pushSprite(x + MASCOT_X - 4, y + 2);
      drawActBar(t, x + 7, y + BAR_Y, v[i], f); // each segment painted once: no flicker
    } else if (v[i].waiting && f % 4 == 0) { // the "!" blinks about once a second
      drawBubble(t, x + TILE_W - 20, y + 4, (f / 4) % 2 == 0);
    }
  }
}

// a project as the agents page shows it
static TileView projView(const net::Project &p) {
  TileView v;
  v.name = p.name;
  v.act = p.act;
  v.col = ui::agentColor(p.color, 1);
  v.dim = ui::agentColor(p.color, 0);
  v.working = p.working;
  v.waiting = p.waiting;
  v.mini = min((int)p.agents, 2);
  v.more = p.agents > 2 ? p.agents - 2 : 0;
  if (p.sessions > 1)
    v.corner = String("×") + p.sessions;
  return v;
}
static int pageViews(int page, TileView *v) {
  net::AppState &s = net::hub.state();
  int n = 0;
  for (int k = page * DECK_PER_PAGE; k < s.projN && n < DECK_PER_PAGE; k++)
    v[n++] = projView(s.proj[k]);
  return n;
}

// a bar button's label after its icon (iw px wide, drawn by the caller at the
// returned x): Silkscreen when both fit, else the narrower VT20 and no icon
static int barLabel(const ui::Rect &r, const char *label, int iw) {
  int cy = r.y + r.h / 2, lw = ui::textW(label, &Silk16);
  if (lw + iw + 12 <= r.w) {
    int x = r.x + (r.w - lw - iw) / 2;
    ui::gtext(label, x + iw, ui::capMid(&Silk16, cy), &Silk16, C_TEXT, C_BG, L_BASELINE);
    return x;
  }
  ui::gtextClamp(label, r.x + r.w / 2, ui::capMid(&VT20, cy), &VT20, C_TEXT, C_BG, C_BASELINE,
                 r.w - 8);
  return -1;
}

// "Métricas" with a bar-chart icon, "Claudinho" with his face (amber, with a
// dot, while he needs you), and past one page "Próx" with the page counter
static void drawBottomBar(TFT_eSPI &t, int page, int pages) {
  t.fillRect(0, deckHomeBtn.y - 4, t.width(), t.height() - deckHomeBtn.y + 4, C_BG);
  bool hasNext = pages > 1;
  int nb = hasNext ? 3 : 2, bw = (t.width() - 2 * GRID_X - GAP_X * (nb - 1)) / nb;
  deckHomeBtn.w = deckPetBtn.w = bw;
  deckPetBtn.x = GRID_X + bw + GAP_X;
  deckNextBtn.x = GRID_X + 2 * (bw + GAP_X);
  (hasNext ? deckNextBtn : deckPetBtn).w = t.width() - GRID_X - (hasNext ? deckNextBtn : deckPetBtn).x;
  const ui::Rect &h = deckHomeBtn;
  ui::drawButton(h, "", C_BG);
  int x = barLabel(h, "Métricas", 16), cy = h.y + h.h / 2;
  for (int b = 0; x >= 0 && b < 3; b++) // three bars, 3 px wide, 4 / 7 / 10 px tall
    t.fillRect(x + b * 4, cy + 5 - (4 + 3 * b), 3, 4 + 3 * b, C_CORAL);
  const ui::Rect &p = deckPetBtn;
  bool need = screens::petAlertWord() != nullptr;
  ui::drawButton(p, "", C_BG, C_TEXT, need ? C_AMBER : C_BTN);
  x = barLabel(p, "Claudinho", 30);
  if (x >= 0)
    ui::drawMascot(t, x, cy - 7, 2, C_CORAL);
  if (need)
    t.fillCircle(p.x + p.w - 9, p.y + 8, 4, C_AMBER);
  if (!hasNext)
    return;
  const ui::Rect &n = deckNextBtn;
  ui::drawButton(n, "", C_BG);
  char pg[8];
  snprintf(pg, sizeof(pg), "%d/%d", page + 1, pages);
  int pw = ui::textW("Próx", &Silk16), qw = ui::textW(pg, &VT20);
  int nx = n.x + (n.w - pw - 8 - qw) / 2;
  ui::gtext("Próx", nx, ui::capMid(&Silk16, n.y + n.h / 2), &Silk16, C_TEXT, C_BG, L_BASELINE);
  ui::gtext(pg, nx + pw + 8, ui::capMid(&VT20, n.y + n.h / 2), &VT20, C_MUTED, C_BG,
            L_BASELINE);
}

// the header: the title, the count (or "sem PC") right after it, and the
// battery + link mark on the right as on a project's top bar
static void drawDeckHeader(TFT_eSPI &t, const char *note, uint16_t noteCol, bool full) {
  int nx = 10 + ui::textW("Agentes", &Silk16) + 10;
  if (full) {
    t.fillRect(0, 0, t.width(), HEAD_H, C_BG);
    ui::gtext("Agentes", 10, 20, &Silk16, C_CORAL, C_BG, L_BASELINE);
    t.drawFastHLine(8, HEAD_H, t.width() - 16, C_LINE);
  }
  int rx = t.width() - 102; // up to the battery and its %
  ui::blitText(nx, 4, rx - nx, 24, note, nx, 22, &VT20, noteCol, C_BG, L_BASELINE, rx - nx);
  renderBattery();
  t.fillRect(t.width() - 24, 11, 12, 10, C_BG);
  ui::drawSignal(t, t.width() - 24, 12, net::hub.state().linkUp);
}

// The resting screen's clock, under the sleeping Clawd: the PC's local time
// (the bridge's "clock" envelope) and the date. false = no time yet. Repaints
// only when the minute moved, unless full.
static bool drawClock(bool full) {
  static int shownMin = -1;
  const net::AppState &s = net::hub.state();
  if (!s.clockOk)
    return false;
  time_t now = time(nullptr) + s.tzOff;
  struct tm tm;
  gmtime_r(&now, &tm);
  int key = tm.tm_hour * 60 + tm.tm_min;
  if (!full && key == shownMin)
    return true;
  shownMin = key;
  static const char *const WD[7] = {"dom", "seg", "ter", "qua", "qui", "sex", "sáb"};
  static const char *const MO[12] = {"jan", "fev", "mar", "abr", "mai", "jun",
                                     "jul", "ago", "set", "out", "nov", "dez"};
  char hm[6], day[40];
  snprintf(hm, sizeof hm, "%02d:%02d", tm.tm_hour, tm.tm_min);
  snprintf(day, sizeof day, "%s, %d %s - nenhum agente", WD[tm.tm_wday], tm.tm_mday,
           MO[tm.tm_mon]);
  int W = ui::tft().width(), dy = ui::landscape() ? 0 : 40;
  ui::blitText(W / 2 - 80, 112 + dy, 160, 44, hm, W / 2, ui::capMid(&VT50, 136 + dy), &VT50,
               C_TEXT, C_BG, C_BASELINE, 160);
  ui::blitText(10, 160 + dy, W - 20, 24, day, W / 2, ui::capMid(&VT20, 172 + dy), &VT20,
               C_MUTED, C_BG, C_BASELINE, W - 20);
  return true;
}

void tickDeckClock() {
  if (net::hub.state().projN == 0)
    drawClock(false);
}

void renderDeck(int page, bool full) {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  int W = t.width(), pages = deckPages();
  if (!deckHomeBtn.w)
    deckLayout();
  // the header's right side: "sem PC" in orange while no bridge is attached
  // (tapping the header opens the connection setup), else pages / count
  char note[16];
  if (!s.linkUp)
    snprintf(note, sizeof(note), "sem PC");
  else
    snprintf(note, sizeof(note), "%u %s", (unsigned)s.projN,
             s.projN == 1 ? "ativo" : "ativos");
  uint16_t noteCol = s.linkUp ? C_MUTED : C_NO;
  if (full) {
    t.fillScreen(C_BG);
    drawBottomBar(t, page, pages);
  }
  drawDeckHeader(t, note, noteCol, full);
  static int shownPages = 0;
  if (!full && pages != shownPages)
    drawBottomBar(t, page, pages); // "Próx" comes and goes with page 2
  shownPages = pages;
  // the empty picture spans the gaps between tiles, which a tile refresh never
  // paints: wipe it once when the first project arrives
  static bool shownEmpty = false;
  if (!full && shownEmpty && s.projN > 0)
    t.fillRect(0, CONTENT_Y, W, deckHomeBtn.y - 4 - CONTENT_Y, C_BG);
  shownEmpty = s.projN == 0;

  // The project list changes on nearly every hook event (token counts, ages),
  // but a tile shows only a few fields: repaint just the tiles whose picture
  // changes -- redrawing all six on each event kept the loop (and so the
  // touch) busy while Claude worked. "-" = repaint whatever comes.
  static String shownSig[DECK_PER_PAGE];
  static int shownSigPage = -1;
  if (full || page != shownSigPage || s.projN == 0)
    for (String &g : shownSig)
      g = "-";
  shownSigPage = page;

  if (s.projN == 0) {
    int dy = ui::landscape() ? 0 : 40; // standing has 80 px more to centre in
    t.fillRect(0, CONTENT_Y, W, deckHomeBtn.y - 6 - CONTENT_Y, C_BG);
    // Claudinho naps by the clock -- or wakes up, in a balloon, to ask for
    // what he needs (screens/pet.h)
    const char *need = screens::petAlertWord();
    ui::drawMascot(t, (W - 72) / 2, 56 + dy, 6, need ? C_CORAL : C_IDLE);
    t.fillRect(W / 2 - 26, 102 + dy, 52, 3, C_LINE); // his shadow
    if (need) {
      int bw = ui::textW(need, &Silk16) + 14;
      t.fillRoundRect(W / 2 + 30, 36 + dy, bw, 20, 6, C_TEXT);
      ui::gtext(need, W / 2 + 37, ui::capMid(&Silk16, 46 + dy), &Silk16, C_BG, C_TEXT, L_BASELINE);
    } else {
      ui::gtext("z", W / 2 + 40, 62 + dy, &Silk16, C_DIM, C_BG, L_BASELINE);
      ui::gtext("z", W / 2 + 52, 50 + dy, &Silk16, C_DIM, C_BG, L_BASELINE);
    }
    if (!drawClock(true)) {
      ui::gtext("Nenhum agente", W / 2, ui::capMid(&Silk16, 132 + dy), &Silk16,
                C_NAME_IDLE, C_BG, C_BASELINE);
      ui::gtext("abra o Claude Code", W / 2, ui::capMid(&VT25, 160 + dy), &VT25,
                C_MUTED, C_BG, C_BASELINE);
    }
    return;
  }
  TileView v[DECK_PER_PAGE];
  int n = pageViews(page, v);
  paintTiles(v, n, shownSig);
}

int deckTileAt(int page, int x, int y) {
  TileView v[DECK_PER_PAGE];
  int i = tileAt(pageViews(page, v), x, y);
  return i < 0 ? -1 : page * DECK_PER_PAGE + i;
}

void animateDeck(int page, uint32_t now) {
  static TileView v[DECK_PER_PAGE];
  static int n = 0;
  static uint32_t seq = 0xFFFFFFFF;
  static int shownPage = -1;
  if (net::hub.state().projSeq != seq || page != shownPage) { // rebuilt on change only
    seq = net::hub.state().projSeq;
    shownPage = page;
    n = pageViews(page, v);
  }
  animateTiles(v, n, now);
}

} // namespace screens
