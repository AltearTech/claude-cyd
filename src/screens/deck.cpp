#include "deck.h"
#include "home.h"
#include "layout.h"
#include "net/hub.h"
#include "ui/text.h"
#include "ui/theme.h"

namespace screens {

ui::Rect deckHomeBtn, deckNextBtn; // set by deckLayout()

// the grid under the header, above the bottom bar: 3 x 2 tiles of 100 x 74
// lying down, 2 x 3 of 113 x 74 standing
static int TILE_W = 100, COLS = 3;
static const int TILE_H = 74, GRID_X = 4, GAP_X = 6, GAP_Y = 6;
static void deckLayout() {
  int W = ui::tft().width(), barY = ui::tft().height() - 44;
  bool land = ui::landscape();
  TILE_W = land ? 100 : 113;
  COLS = land ? 3 : 2;
  deckHomeBtn = {GRID_X, barY, W - 2 * GRID_X, 40};
  int nw = (W - 2 * GRID_X - GAP_X) / 2; // "Próx" takes the right half
  deckNextBtn = {W - GRID_X - nw, barY, nw, 40};
}
// Clawd in a tile: 24 x 14 in its top-left corner, his subagents beside him
static const int S = 2, MASCOT_Y = 6;
static int mascotX(const net::Project &) { return 7; }
// the animated box around a hopping Clawd (tile coords, see animateDeck): it
// must stay above the name's capitals (y 27)
static const int BOX_W = 32, BOX_H = 20;
static const int BOB[4] = {0, -2, -3, -2};

static bool live(const net::Project &p) { return p.working || p.waiting; }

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

// The activity bar along a tile's foot (tile coords x, y): three orange
// segments sweeping along while it works (frame f), all amber while it waits
// for you, dark when idle.
static const int BAR_Y = 62, BAR_H = 4, BAR_SEGS = 8;
static void drawActBar(TFT_eSPI &c, int x, int y, const net::Project &p, uint32_t f) {
  int w = TILE_W - 14, gap = 2;
  for (int i = 0; i < BAR_SEGS; i++) {
    bool lit = (i - (int)(f % BAR_SEGS) + BAR_SEGS) % BAR_SEGS < 3;
    uint16_t col = p.working ? (lit ? C_CORAL : C_TRACK) : p.waiting ? C_AMBER : C_TRACK;
    int sx = x + i * (w + gap) / BAR_SEGS, ex = x + (i + 1) * (w + gap) / BAR_SEGS - gap;
    c.fillRect(sx, y, ex - sx, BAR_H, col);
  }
}

// One tile into its sprite: a rim in orange while the agent works, amber while
// it waits for you, Clawd (orange / grey), its subagents as small Clawds
// beside him, the project name, what it is doing and the activity bar. The
// sprite may hold only a band of the tile, starting at tile row `oy` (drawing
// outside it is clipped).
static void drawTile(TFT_eSprite &c, const net::Project &p, int oy) {
  bool on = live(p);
  c.fillSprite(C_BG);
  ui::drawPanel(c, 0, -oy, TILE_W, TILE_H, 8, C_CARD,
                p.working ? C_CORAL : p.waiting ? C_AMBER : C_EDGE);
  int mx = mascotX(p);
  ui::drawMascot(c, mx, MASCOT_Y - oy, S, on ? C_CORAL : C_IDLE);
  for (int a = 0; a < p.agents && a < 2; a++) // up to two small subagents
    ui::drawMascot(c, mx + 30 + a * 14, MASCOT_Y + 7 - oy, 1, on ? C_CORAL : C_IDLE);
  if (p.waiting && !p.working)
    drawBubble(c, TILE_W - 20, 4 - oy, true);
  else if (p.sessions > 1) { // the session count in the top-right corner
    char k[8];
    snprintf(k, sizeof(k), "×%u", (unsigned)p.sessions);
    ui::gtextC(c, k, TILE_W - 7, 18 - oy, &VT20, C_MUTED, C_CARD, R_BASELINE);
  }
  int tw = TILE_W - 14; // the text column: 10 / 12 letters of VT20, 12 / 14 of VT18
  // left-aligned by baseline: the name (capitals 27..38), then the activity
  // (capitals 44..54); descenders end above the bar at 62
  ui::gtextC(c, fitName(p.name, tw, &VT20).c_str(), 7, 38 - oy, &VT20,
             on ? C_TEXT : C_NAME_IDLE, C_CARD, L_BASELINE);
  uint16_t col = p.working ? C_CORAL : (p.waiting ? C_AMBER : C_MUTED);
  ui::gtextClampC(c, p.act.c_str(), 7, 54 - oy, &VT18, col, C_CARD, L_BASELINE, tw);
  drawActBar(c, 7, BAR_Y - oy, p, 0);
}

// "Métricas" with a bar-chart icon; "Próx" with the page counter after it
static void drawBottomBar(TFT_eSPI &t, int page, int pages) {
  t.fillRect(0, deckHomeBtn.y - 4, t.width(), t.height() - deckHomeBtn.y + 4, C_BG);
  bool hasNext = pages > 1;
  deckHomeBtn.w = hasNext ? deckNextBtn.w : t.width() - 2 * GRID_X;
  const ui::Rect &h = deckHomeBtn;
  ui::drawButton(h, "", C_BG);
  int lw = ui::textW("Métricas", &Silk16), x = h.x + (h.w - lw - 16) / 2, cy = h.y + h.h / 2;
  for (int b = 0; b < 3; b++) // three bars, 3 px wide, 4 / 7 / 10 px tall
    t.fillRect(x + b * 4, cy + 5 - (4 + 3 * b), 3, 4 + 3 * b, C_CORAL);
  ui::gtext("Métricas", x + 16, ui::capMid(&Silk16, cy), &Silk16, C_TEXT, C_BG, L_BASELINE);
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
    ui::drawMascot(t, (W - 72) / 2, 56 + dy, 6, C_IDLE);
    t.fillRect(W / 2 - 26, 102 + dy, 52, 3, C_LINE); // his shadow
    ui::gtext("z", W / 2 + 40, 62 + dy, &Silk16, C_DIM, C_BG, L_BASELINE);
    ui::gtext("z", W / 2 + 52, 50 + dy, &Silk16, C_DIM, C_BG, L_BASELINE);
    ui::gtext("Nenhum agente", W / 2, ui::capMid(&Silk16, 132 + dy), &Silk16,
              C_NAME_IDLE, C_BG, C_BASELINE);
    ui::gtext("abra o Claude Code", W / 2, ui::capMid(&VT25, 160 + dy), &VT25,
              C_MUTED, C_BG, C_BASELINE);
    return;
  }
  TFT_eSprite spr(&t); // the concrete type: its own pushImage/fill, not the screen's
  spr.setColorDepth(16);
  int band = 0;
  for (int i = 0; i < DECK_PER_PAGE; i++) {
    int k = page * DECK_PER_PAGE + i, x, y;
    tileXY(i, x, y);
    String sig;
    if (k < s.projN) {
      const net::Project &p = s.proj[k];
      sig = p.name + '\n' + p.act + '\n' + p.sessions + '\n' + min((int)p.agents, 2) +
            '\n' + p.working + '\n' + p.waiting;
    }
    if (sig == shownSig[i])
      continue;
    shownSig[i] = sig;
    if (k >= s.projN) {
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
      drawTile(spr, s.proj[k], oy);
      spr.pushSprite(x, y + oy, 0, 0, TILE_W, min(band, TILE_H - oy));
    }
  }
  if (band >= 9)
    spr.deleteSprite();
}

int deckTileAt(int page, int x, int y) {
  for (int i = 0; i < DECK_PER_PAGE; i++) {
    int k = page * DECK_PER_PAGE + i, tx, ty;
    tileXY(i, tx, ty);
    if (k < net::hub.state().projN && x >= tx && x < tx + TILE_W && y >= ty &&
        y < ty + TILE_H)
      return k;
  }
  return -1;
}

void animateDeck(int page, uint32_t now) {
  static uint32_t shown = 0;
  uint32_t f = now / 130; // ~8 fps
  if (f == shown)
    return;
  shown = f;
  TFT_eSPI &t = ui::tft();
  static TFT_eSprite box(&t); // BOX_W x BOX_H, kept for the deck's lifetime
  if (!box.created() && !box.createSprite(BOX_W, BOX_H))
    return;
  net::AppState &s = net::hub.state();
  for (int i = 0; i < DECK_PER_PAGE; i++) {
    int k = page * DECK_PER_PAGE + i, x, y;
    if (k >= s.projN)
      break;
    const net::Project &p = s.proj[k];
    tileXY(i, x, y);
    int mx = mascotX(p);
    if (p.working) { // Clawd hops in place, the bar sweeps
      box.fillSprite(C_CARD);
      ui::drawMascot(box, 4, MASCOT_Y - 2 + BOB[f % 4], S, C_CORAL);
      box.pushSprite(x + mx - 4, y + 2);
      drawActBar(t, x + 8, y + BAR_Y, p, f); // each segment painted once: no flicker
    } else if (p.waiting && f % 4 == 0) { // the "!" blinks about once a second
      drawBubble(t, x + TILE_W - 20, y + 4, (f / 4) % 2 == 0);
    }
  }
}

} // namespace screens
