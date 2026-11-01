#include "ask.h"
#include "layout.h"
#include "net/hub.h"
#include "ui/text.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace screens {

// Question text: the largest of these that shows it whole wins.
static const GFXfont *const Q_FONTS[] = {&VT25, &VT20, &VT18};
static const int Q_X = 10; // text column
static int Q_TOP = 62;     // its first line's capitals (the reply page starts higher)
// the text column's width and the Entendi bar's top (termBtn.y): set by
// renderAsk() for the orientation
static int Q_W = 300, BAR_Y = 196;
// an option's label: the largest that fits its half-width button
static const GFXfont *const OPT_FONTS[] = {&VT25, &VT20, &VT18};
static const int MAX_LINES = 64;

// page state, kept while the same question re-renders
static uint32_t shownAsk = 0;
static bool fullPage = false; // the question alone, before its options
static bool needFull = false; // it doesn't fit above its options
static int textPage = 0, textPages = 1;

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
// smallest holds it pages (tap the text). Entendi / Opções below.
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
  ui::drawButton(termBtn, "Entendi", C_BG);
  ui::drawButton(okBtn, "Opções", C_CORAL, C_BG, C_CORAL);
}

// AskUserQuestion: header, the asking project, the question, up to four
// numbered options to read (the answer is given in Claude) over the Entendi
// bar. A question that doesn't fit above its options opens on renderFull;
// here it then shows cut, and a tap on it goes back.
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
  String who = s.askProj.length() ? s.askProj + " - responda no Claude"
                                  : String("responda no Claude");
  ui::gtextClamp(who.c_str(), Q_X, ui::capMid(&VT25, 45), &VT25, C_CORAL, C_BG,
                 L_BASELINE, Q_W);
  if (fullPage) {
    renderFull(t, s.askQ, start);
    return;
  }
  drawLines(s.askQ, start, n, 0, min(n, fit), f, needFull);
  for (int i = 0; i < s.askOptN; i++) {
    // black card, its number in a square badge (to read, not a button)
    const ui::Rect &r = optBtns[i];
    ui::drawPanel(t, r.x, r.y, r.w, r.h, 8, C_CARD, C_EDGE);
    int b = 20, bx = r.x + 8, by = r.y + (r.h - b) / 2;
    t.fillRect(bx, by, b, b, C_TRACK);
    char n[2] = {(char)('1' + i), 0};
    ui::gtext(n, bx + b / 2, ui::capMid(&Silk16, by + b / 2), &Silk16, C_TEXT,
              C_TRACK, C_BASELINE);
    const char *lbl = s.askOpt[i].c_str();
    int lx = bx + b + 8, lw = r.x + r.w - 6 - lx;
    const GFXfont *lf = ui::fitFont(lbl, lw, OPT_FONTS, 3);
    ui::gtextClamp(lbl, lx, ui::capMid(lf, r.y + r.h / 2), lf, C_TEXT, C_CARD,
                   L_BASELINE, lw);
  }
  termBtn.w = W - 2 * termBtn.x; // the whole bar alone
  ui::drawButton(termBtn, "Entendi", C_BG);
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
  // the request: the tool big, then what it would run in a terminal box; the
  // answer is given in Claude. A tool running too long (askStuck) reads the same.
  bool stuck = s.askStuck > 0;
  char line[40];
  if (stuck)
    snprintf(line, sizeof line, "rodando há %u min", (unsigned)s.askStuck);
  drawHeader(stuck ? "Travada?" : "Permissão", (stuck ? s.askProj : s.project).c_str(),
             C_MUTED, C_AMBER);
  ui::gtext(stuck ? line : "o Claude quer executar", Q_X, ui::capMid(&VT20, 44), &VT20,
            C_MUTED, C_BG, L_BASELINE);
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
  ui::gtext(stuck ? "confira no Claude" : "responda no Claude", Q_X,
            ui::capMid(&VT25, termBtn.y - 18), &VT25, C_CORAL, C_BG, L_BASELINE);
  termBtn.w = W - 2 * termBtn.x;
  ui::drawButton(termBtn, "Entendi", C_BG);
}

// ---- Claude's last answer, paged like a long question ----
static uint32_t shownReply = 0;
static int replyPage = 0, replyPages = 1;

void renderReply() {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  int W = t.width(), start[MAX_LINES], n;
  Q_W = W - 2 * Q_X;
  BAR_Y = termBtn.y;
  Q_TOP = 44;
  if (s.replyId != shownReply) {
    shownReply = s.replyId;
    replyPage = 0;
  }
  t.fillScreen(C_BG);
  drawHeader("Resposta", s.replyProj.c_str());
  const GFXfont *f = pickFont(s.replyTxt.c_str(), BAR_Y - 6, start, &n);
  int fit = linesIn(f, BAR_Y - 6);
  replyPages = 1;
  if (n > fit) {
    fit--; // the last row says how to page
    replyPages = (n + fit - 1) / fit;
  }
  if (replyPage >= replyPages)
    replyPage = 0;
  int from = replyPage * fit;
  drawLines(s.replyTxt, start, n, from, min(n, from + fit), f, false);
  if (replyPages > 1) {
    char hint[40];
    snprintf(hint, sizeof hint, "(%d/%d) toque para %s", replyPage + 1, replyPages,
             replyPage + 1 < replyPages ? "seguir" : "voltar");
    ui::gtext(hint, W - Q_X, Q_TOP + capOf(f) + fit * f->yAdvance, f, C_MUTED, C_BG,
              R_BASELINE);
  }
  Q_TOP = 62;
  termBtn.w = W - 2 * termBtn.x;
  ui::drawButton(termBtn, "Voltar", C_BG);
}

bool replyTap(int x, int y) {
  if (ui::inRect(termBtn, x, y))
    return false;
  if (replyPages > 1 && y < BAR_Y) {
    replyPage = (replyPage + 1) % replyPages;
    renderReply();
  }
  return true;
}

bool askPageTap(int x, int y) {
  if (!net::hub.state().askQ.length())
    return false;
  if (fullPage) {
    if (ui::inRect(termBtn, x, y))
      return false; // Entendi: the caller closes the notice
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
