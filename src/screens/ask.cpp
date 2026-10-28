#include "ask.h"
#include "layout.h"
#include "net/hub.h"
#include "ui/text.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace screens {

// Question text: the largest of these that shows it whole wins.
static const GFXfont *const Q_FONTS[] = {&VT25, &VT20, &VT18};
static const int Q_X = 10, Q_TOP = 62; // text column; first line's capitals
// the text column's width and the Terminal / OK bar's top (termBtn.y): set
// by renderAsk() for the orientation
static int Q_W = 300, BAR_Y = 196;
// an option's label: the largest that fits its half-width button
static const GFXfont *const OPT_FONTS[] = {&VT25, &VT20, &VT18};
static const int MAX_LINES = 64;

// page state, kept while the same question re-renders (multiSelect toggles)
static uint32_t shownAsk = 0;
static bool fullPage = false; // the question alone, before its options
static bool needFull = false; // it doesn't fit above its options
static int textPage = 0, textPages = 1;
// an approval's countdown row (y, set by renderAsk) and what it shows
static int cdY = 0, cdOn = -1, cdSec = -1;

static int capOf(const GFXfont *f) { return -f->glyph['A' - f->first].yOffset; }
static int descOf(const GFXfont *f) {
  const GFXglyph &g = f->glyph['g' - f->first];
  return g.height + g.yOffset;
}
// lines of f from Q_TOP (first line's capitals) to bot (last line's descenders)
static int linesIn(const GFXfont *f, int bot) {
  int room = bot - Q_TOP - capOf(f) - descOf(f);
  return room < 0 ? 0 : room / f->yAdvance + 1;
}

static int rangeW(const char *s, int a, int b, const GFXfont *f) {
  char buf[128];
  if (b - a >= (int)sizeof buf)
    return 9999;
  memcpy(buf, s + a, b - a);
  buf[b - a] = 0;
  return ui::textW(buf, f);
}

// Greedy word wrap at Q_W: start[] gets each line's first byte; returns the
// line count. Breaks only at spaces (never inside a UTF-8 accent); an overlong
// word gets a line alone and is clamped when drawn.
static int wrap(const char *s, const GFXfont *f, int *start) {
  int n = 0, len = strlen(s), i = 0;
  while (true) {
    while (i < len && s[i] == ' ')
      i++;
    if (i >= len || n == MAX_LINES)
      return n;
    start[n++] = i;
    int end = i;
    do {
      int k = end;
      while (k < len && s[k] == ' ')
        k++;
      while (k < len && s[k] != ' ')
        k++;
      if (end > i && rangeW(s, i, k, f) > Q_W)
        break;
      end = k;
    } while (end < len);
    i = end;
  }
}

// The largest question font whose wrap fits down to bot, else the smallest;
// its wrap is left in start[] / *n.
static const GFXfont *pickFont(const char *q, int bot, int *start, int *n) {
  for (const GFXfont *f : Q_FONTS) {
    *n = wrap(q, f, start);
    if (*n <= linesIn(f, bot))
      return f;
  }
  return Q_FONTS[2];
}

// Lines [from, to) of a wrap, one yAdvance apart from Q_TOP; with `more`, the
// last one runs on to the end of the text and is cut with "...".
static void drawLines(const String &q, const int *start, int n, int from,
                      int to, const GFXfont *f, bool more) {
  int y = Q_TOP + capOf(f);
  for (int l = from; l < to; l++, y += f->yAdvance) {
    int b = l + 1 < n && !(more && l == to - 1) ? start[l + 1] : q.length();
    String line = q.substring(start[l], b);
    line.trim();
    ui::gtextClamp(line.c_str(), Q_X, y, f, C_TEXT, C_BG, L_BASELINE, Q_W);
  }
}

// The whole question, in the largest font that holds it; past what the
// smallest holds it pages (tap the text). Terminal / Opções below.
static void renderFull(TFT_eSPI &t, const String &q, int *start) {
  int n, W = t.width();
  const GFXfont *f = pickFont(q.c_str(), BAR_Y - 6, start, &n);
  int fit = linesIn(f, BAR_Y - 6);
  textPages = 1;
  if (n > fit) {
    fit--; // the last row says how to page
    textPages = (n + fit - 1) / fit;
  }
  if (textPage >= textPages)
    textPage = 0;
  int from = textPage * fit;
  drawLines(q, start, n, from, min(n, from + fit), f, false);
  if (textPages > 1) {
    char hint[40];
    snprintf(hint, sizeof hint, "(%d/%d) toque para %s", textPage + 1, textPages,
             textPage + 1 < textPages ? "seguir" : "voltar");
    ui::gtext(hint, W - Q_X, Q_TOP + capOf(f) + fit * f->yAdvance, f, C_MUTED,
              C_BG, R_BASELINE);
  }
  termBtn.w = okBtn.w;
  ui::drawButton(termBtn, "Terminal", C_BG);
  ui::drawButton(okBtn, "Opções", C_CORAL, C_BG, C_CORAL);
}

// AskUserQuestion: header, the asking project, the question, up to four
// numbered options stacked on the Terminal (+ OK) bar (a picked one,
// multiSelect, turns orange). A question that doesn't fit above its options
// opens on renderFull; here it then shows cut, and a tap on it goes back.
static void renderQuestion(TFT_eSPI &t, net::AppState &s) {
  int W = t.width(), start[MAX_LINES], n;
  // the options sit on the bar: lying down a 2 x 2 grid (two options take one
  // row), standing a stack of full-width rows
  bool grid = ui::landscape();
  int rows = grid ? (s.askOptN + 1) / 2 : s.askOptN, step = grid ? 48 : 44;
  int optTop = BAR_Y - 6 - (rows * step - 4);
  for (int i = 0; i < 4; i++)
    optBtns[i].y = optTop + (grid ? i / 2 : i) * step;
  const GFXfont *f = pickFont(s.askQ.c_str(), optTop - 4, start, &n);
  int fit = linesIn(f, optTop - 4);
  needFull = n > fit;
  if (s.askId != shownAsk) {
    shownAsk = s.askId;
    fullPage = needFull;
    textPage = 0;
  }
  drawHeader("Pergunta", s.askHead.c_str());
  ui::gtextClamp(s.askProj.c_str(), Q_X, ui::capMid(&VT25, 45), &VT25, C_CORAL,
                 C_BG, L_BASELINE, Q_W);
  if (fullPage) {
    renderFull(t, s.askQ, start);
    return;
  }
  drawLines(s.askQ, start, n, 0, min(n, fit), f, needFull);
  for (int i = 0; i < s.askOptN; i++) {
    // black card, its number in a square badge; a picked one (multiSelect)
    // gets an orange rim and badge
    const ui::Rect &r = optBtns[i];
    bool picked = (s.pick >> i) & 1;
    uint16_t rim = picked ? C_CORAL : C_EDGE;
    t.fillRoundRect(r.x, r.y, r.w, r.h, 8, C_CARD);
    t.drawRoundRect(r.x, r.y, r.w, r.h, 8, rim);
    if (picked)
      t.drawRoundRect(r.x + 1, r.y + 1, r.w - 2, r.h - 2, 7, rim);
    int b = 20, bx = r.x + 8, by = r.y + (r.h - b) / 2;
    t.fillRect(bx, by, b, b, picked ? C_CORAL : C_TRACK);
    char n[2] = {(char)('1' + i), 0};
    ui::gtext(n, bx + b / 2, ui::capMid(&Silk16, by + b / 2), &Silk16,
              picked ? C_BG : C_TEXT, picked ? C_CORAL : C_TRACK, C_BASELINE);
    const char *lbl = s.askOpt[i].c_str();
    int lx = bx + b + 8, lw = r.x + r.w - 6 - lx;
    const GFXfont *lf = ui::fitFont(lbl, lw, OPT_FONTS, 3);
    ui::gtextClamp(lbl, lx, ui::capMid(lf, r.y + r.h / 2), lf, C_TEXT, C_CARD,
                   L_BASELINE, lw);
  }
  termBtn.w = s.askMulti ? okBtn.w : W - 2 * termBtn.x; // the whole bar alone
  ui::drawButton(termBtn, "Terminal", C_BG);
  if (s.askMulti)
    ui::drawButton(okBtn, "OK", C_CORAL, C_BG, C_CORAL);
}

void renderAsk() {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  int W = t.width();
  Q_W = W - 2 * Q_X;
  BAR_Y = termBtn.y;
  t.fillScreen(C_BG);
  if (s.askQ.length()) {
    renderQuestion(t, s);
    return;
  }
  // the request: the tool big, then what it would run in a terminal box, then
  // the countdown (tickAsk) over the answers
  drawHeader("Permitir?", s.project.c_str(), C_MUTED, C_AMBER);
  ui::gtext("o Claude quer executar", Q_X, ui::capMid(&VT20, 44), &VT20, C_MUTED, C_BG,
            L_BASELINE);
  ui::gtextClamp(s.askTool.c_str(), Q_X - 2, ui::capMid(&VT50, 72), &VT50, C_TEXT, C_BG,
                 L_BASELINE, Q_W);
  if (s.askCmd.length()) {
    const GFXfont *f = &VT20;
    int start[MAX_LINES], bx = 6, by = 92, tx = bx + 22;
    Q_W = W - bx - 8 - tx; // wrap() measures against Q_W
    int n = wrap(s.askCmd.c_str(), f, start);
    int show = min(n, ui::landscape() ? 2 : 3);
    ui::drawPanel(t, bx, by, W - 2 * bx, 10 + show * f->yAdvance, 6, C_CARD, C_EDGE);
    int y = by + 5 + capOf(f);
    ui::gtext("$", bx + 8, y, f, C_CORAL, C_CARD, L_BASELINE);
    for (int l = 0; l < show; l++, y += f->yAdvance) {
      // the last line shown runs on to the end and is cut with "..."
      int b = l + 1 < n && l + 1 < show ? start[l + 1] : s.askCmd.length();
      String line = s.askCmd.substring(start[l], b);
      line.trim();
      ui::gtextClamp(line.c_str(), tx, y, f, C_TEXT, C_CARD, L_BASELINE, Q_W);
    }
    Q_W = W - 2 * Q_X;
  }
  cdY = approveBtn.y - 16;
  cdOn = cdSec = -1; // the next tickAsk draws the whole bar
  ui::drawButton(denyBtn, "Negar", C_BG, C_NO, C_NO);
  ui::drawButton(approveBtn, "Permitir", C_CORAL, C_BG, C_CORAL);
}

void tickAsk(uint32_t elapsed, uint32_t total) {
  TFT_eSPI &t = ui::tft();
  int W = t.width(), segs = total / 1000; // one segment per second
  int left = elapsed >= total ? 0 : (total - elapsed + 999) / 1000;
  if (left == cdOn)
    return;
  ui::segBar(t, Q_X, cdY, W - Q_X - 46, 6, segs, left, C_AMBER, cdOn);
  cdOn = left;
  if (left != cdSec) {
    cdSec = left;
    char b[8];
    snprintf(b, sizeof b, "%d s", left);
    ui::blitText(W - 40, cdY - 7, 36, 20, b, W - Q_X, ui::capMid(&VT18, cdY + 3), &VT18,
                 C_MUTED, C_BG, R_BASELINE, 36);
  }
}

bool askPageTap(int x, int y) {
  if (!net::hub.state().askQ.length())
    return false;
  if (fullPage) {
    if (ui::inRect(termBtn, x, y))
      return false; // Terminal: the caller hands the question back
    if (ui::inRect(okBtn, x, y))
      fullPage = false;
    else if (textPages > 1 && y < BAR_Y)
      textPage = (textPage + 1) % textPages;
    else
      return true; // nothing there, but the hidden options mustn't take it
    renderAsk();
    return true;
  }
  if (needFull && y > HEAD_H && y < optBtns[0].y - 2) {
    fullPage = true;
    textPage = 0;
    renderAsk();
    return true;
  }
  return false;
}

} // namespace screens
