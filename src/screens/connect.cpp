#include "connect.h"
#include "layout.h"
#include "net/hub.h"
#include "net/wifi_setup.h"
#include "ui/text.h"
#include "ui/theme.h"

namespace screens {

// set by renderConnect() for the orientation and the step
ui::Rect connWifiBtn, connBottomBtn, connMoreBtn, connBackBtn;
// the cable card: a hint, not a button (set by renderConnect for the orientation)
static ui::Rect CABLE_CARD = {163, 92, 151, 96};

// a centred VT323 line, its capitals centred on cy (a network name can be
// 32 letters: clamped to the screen)
static void line(const char *s, int cy, uint16_t col) {
  int W = ui::tft().width();
  ui::gtextClamp(s, W / 2, ui::capMid(&VT25, cy), &VT25, col, C_BG, C_BASELINE,
                 W - 12);
}

// a left-aligned line from x, its capitals centred on cy, clamped to the edge
static void text(const char *s, int x, int cy, const GFXfont *f, uint16_t col) {
  int W = ui::tft().width();
  ui::gtextClamp(s, x, ui::capMid(f, cy), f, col, C_BG, L_BASELINE, W - x - 6);
}

// "label value" centred as one line: the label grey, the value white (standing)
static void pairLine(const char *label, const char *value, int cy) {
  int W = ui::tft().width(), lw = ui::textW(label, &VT25);
  int vw = min(ui::textW(value, &VT25), W - 12 - lw);
  int x = (W - lw - vw) / 2, base = ui::capMid(&VT25, cy);
  ui::gtext(label, x, base, &VT25, C_MUTED, C_BG, L_BASELINE);
  ui::gtextClamp(value, x + lw, base, &VT25, C_TEXT, C_BG, L_BASELINE, vw);
}

// ---- pixel icons (2 px strokes) ----
static void wifiIcon(int x, int y, uint16_t col) { // 22 x 18
  TFT_eSPI &t = ui::tft();
  int cx = x + 11, cy = y + 16;
  t.drawArc(cx, cy, 13, 11, 135, 225, col, C_BG, false);
  t.drawArc(cx, cy, 8, 6, 135, 225, col, C_BG, false);
  t.fillRect(cx - 2, cy - 3, 4, 4, col);
}
static void plugIcon(int x, int y, uint16_t col) { // 20 x 22: prongs, body, cord
  TFT_eSPI &t = ui::tft();
  t.fillRect(x + 5, y, 2, 5, col);
  t.fillRect(x + 13, y, 2, 5, col);
  t.fillRect(x + 2, y + 5, 16, 8, col);
  t.fillRect(x + 8, y + 13, 4, 9, col);
}

// a choice button: icon, Silkscreen title, grey line, ">"; a 2 px orange rim
// (it is the way to go, next to the cable hint)
static void option(const ui::Rect &r, void (*icon)(int, int, uint16_t),
                   const char *title, const char *sub) {
  TFT_eSPI &t = ui::tft();
  ui::drawPanel(t, r.x, r.y, r.w, r.h, 8, C_BG, C_CORAL);
  t.drawRoundRect(r.x + 1, r.y + 1, r.w - 2, r.h - 2, 7, C_CORAL);
  int top = r.y + r.h / 3 + 1, bot = r.y + r.h * 2 / 3 + 1; // the two lines (64 px: 22, 44)
  icon(r.x + 12, r.y + (r.h - 18) / 2, C_CORAL);
  ui::gtext(title, r.x + 44, ui::capMid(&Silk16, top), &Silk16, C_TEXT, C_BG,
            L_BASELINE);
  ui::gtext(sub, r.x + 44, ui::capMid(&VT20, bot), &VT20, C_MUTED, C_BG, L_BASELINE);
  // on the title's line: the subtitle runs up to the right edge
  ui::gtext(">", r.x + r.w - 10, ui::capMid(&VT25, top), &VT25, C_MUTED, C_BG,
            R_BASELINE);
}

// the cable: a grey card beside (under, standing) the WiFi choice
static void drawCableCard(TFT_eSPI &t) {
  const ui::Rect &c = CABLE_CARD;
  int top = c.y + c.h / 3 + 1, bot = c.y + c.h * 2 / 3 + 1;
  ui::drawPanel(t, c.x, c.y, c.w, c.h, 8, C_BG, C_EDGE);
  plugIcon(c.x + 12, c.y + (c.h - 22) / 2, C_MUTED);
  ui::gtext("Cabo USB", c.x + 44, ui::capMid(&Silk16, top), &Silk16, C_TEXT, C_BG,
            L_BASELINE);
  ui::gtext("ligue no PC", c.x + 44, ui::capMid(&VT20, bot), &VT20, C_MUTED, C_BG,
            L_BASELINE);
}

static void drawChoose() {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  drawHeader("Conexão", s.linkUp ? s.links.c_str() : "sem PC",
             s.linkUp ? C_MUTED : C_CORAL);
  if (!ui::landscape()) { // standing: Clawd, three lines, WiFi, the cable hint
    ui::drawMascot(t, 90, 40, 5, C_IDLE);
    t.fillRect(95, 78, 50, 3, C_LINE); // his shadow
    t.fillRoundRect(154, 32, 18, 18, 3, C_TEXT);
    ui::gtext("?", 163, ui::capMid(&Silk16, 41), &Silk16, C_BG, C_TEXT, C_BASELINE);
    if (s.linkUp) {
      String via = String("ligada via ") + s.links;
      line(via.c_str(), 94, C_TEXT);
      line("para ligar sem o cabo,", 116, C_MUTED);
      line("escolha abaixo", 136, C_MUTED);
    } else {
      line("Nenhum PC encontrado", 94, C_TEXT);
      line("USB e WiFi", 116, C_MUTED);
      line("sem resposta", 136, C_MUTED);
    }
    option(connWifiBtn, wifiIcon, "WiFi", "nesta tela");
    drawCableCard(t);
    ui::drawButton(connBottomBtn, "< Voltar", C_BG);
    return;
  }
  // lying down: Clawd (grey: no PC) left of the two lines, the two cards
  // side by side under them
  ui::drawMascot(t, 12, 44, 4, C_IDLE);
  t.fillRect(16, 75, 40, 3, C_LINE); // his shadow
  if (s.linkUp) {
    String via = String("ligada via ") + s.links;
    text(via.c_str(), 72, 50, &VT25, C_TEXT);
    text("para ligar sem o cabo:", 72, 74, &VT20, C_MUTED);
  } else {
    text("Nenhum PC encontrado", 72, 50, &VT25, C_TEXT);
    text("USB e WiFi sem resposta", 72, 74, &VT20, C_MUTED);
  }
  option(connWifiBtn, wifiIcon, "WiFi", "nesta tela");
  drawCableCard(t);
  ui::drawButton(connBottomBtn, "< Voltar", C_BG);
}

// ---- the networks around: one card per network (name, lock, signal) ----
static int listPitch() { return ui::landscape() ? 36 : 40; }
int connListRows() {
  return (ui::tft().height() - 48 - CONTENT_Y) / listPitch(); // 4 lying, 5 standing
}
static ui::Rect netRow(int i) {
  return {6, CONTENT_Y + i * listPitch(), ui::tft().width() - 12, listPitch() - 4};
}
int connNetAt(const ConnView &v, int x, int y) {
  if (v.scanning)
    return -1;
  for (int i = 0; i < connListRows(); i++) {
    int k = v.page * connListRows() + i;
    if (k < net::wifisetup::count() && ui::inRect(netRow(i), x, y))
      return k;
  }
  return -1;
}

static void signalBars(int x, int y, int rssi) { // 15 x 12, 1-4 bars lit
  int lit = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : 1;
  for (int b = 0; b < 4; b++) {
    int h = 3 + b * 3;
    ui::tft().fillRect(x + b * 4, y + 12 - h, 3, h, b < lit ? C_TEXT : C_TRACK);
  }
}
static void lockIcon(int x, int y, uint16_t col) { // 8 x 10: shackle + body
  ui::tft().drawRect(x + 1, y, 6, 5, col);
  ui::tft().fillRect(x, y + 4, 8, 6, col);
}

static void drawWifiList(const ConnView &v) {
  TFT_eSPI &t = ui::tft();
  int W = t.width(), H = t.height(), rows = connListRows();
  int n = net::wifisetup::count(), pages = max(1, (n + rows - 1) / rows);
  char note[12] = "";
  if (!v.scanning && pages > 1)
    snprintf(note, sizeof(note), "%d/%d", v.page + 1, pages);
  drawHeader("WiFi", v.scanning ? "procurando..." : note);
  if (v.scanning) {
    ui::drawMascot(t, W / 2 - 30, H / 2 - 50, 5, C_IDLE);
    line("procurando redes", H / 2 + 10, C_MUTED);
  } else if (!n) {
    line("nenhuma rede encontrada", H / 2 - 10, C_TEXT);
    line("toque em Buscar", H / 2 + 14, C_MUTED);
  } else {
    for (int i = 0; i < rows && v.page * rows + i < n; i++) {
      const net::wifisetup::Net &w = net::wifisetup::net(v.page * rows + i);
      ui::Rect r = netRow(i);
      ui::drawPanel(t, r.x, r.y, r.w, r.h, 8, C_BG, C_EDGE);
      ui::gtextClamp(w.ssid.c_str(), r.x + 10, ui::capMid(&VT25, r.y + r.h / 2), &VT25,
                     C_TEXT, C_BG, L_BASELINE, r.w - 54);
      if (!w.open)
        lockIcon(r.x + r.w - 38, r.y + r.h / 2 - 5, C_MUTED);
      signalBars(r.x + r.w - 23, r.y + r.h / 2 - 6, w.rssi);
    }
  }
  int half = (W - 18) / 2;
  connBottomBtn = {6, H - 44, half, 40};
  connMoreBtn = {12 + half, H - 44, half, 40};
  ui::drawButton(connBottomBtn, "< Voltar", C_BG);
  if (!v.scanning) // more networks on the next screenful, else a fresh scan
    ui::drawButton(connMoreBtn, v.page + 1 < pages ? "Mais >" : "Buscar", C_BG);
}

// ---- the touch keyboard: 5 rows of 10 units; letters + digits, or symbols.
//      One layout table feeds both the drawing and the hit test. ----
struct Key {
  char c; // a character, or KEY_SHIFT / KEY_MODE / KEY_BACK / KEY_OK
  uint8_t u; // width in tenths of the screen
};
static int rowKeys(uint8_t kb, int row, Key *out) {
  static const char *const LET[4] = {"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm.@"};
  static const char *const SYM[4] = {"1234567890", "!@#$%^&*()", "-_=+[]{}\\|", ";:'\",.<>/?"};
  int n = 0;
  if (row == 4) {
    out[n++] = {KEY_MODE, 2};
    if (kb == 2) { // the two symbols the rows above have no room for
      out[n++] = {'`', 1};
      out[n++] = {'~', 1};
      out[n++] = {' ', 2};
    } else {
      out[n++] = {' ', 4};
    }
    out[n++] = {KEY_BACK, 2};
    out[n++] = {KEY_OK, 2};
    return n;
  }
  if (row == 3 && kb != 2)
    out[n++] = {KEY_SHIFT, 1};
  for (const char *p = (kb == 2 ? SYM : LET)[row]; *p; p++)
    out[n++] = {kb == 1 ? (char)toupper(*p) : *p, 1};
  return n;
}
static int fieldH() { return ui::landscape() ? 30 : 36; }
static ui::Rect keyRect(int row, int col, int units) {
  TFT_eSPI &t = ui::tft();
  int y0 = CONTENT_Y + fieldH() + 6, rowH = (t.height() - 2 - y0) / 5,
      u = (t.width() - 4) / 10;
  return {2 + col * u + 1, y0 + row * rowH + 1, units * u - 2, rowH - 2};
}
int connKeyAt(const ConnView &v, int x, int y) {
  Key keys[12];
  for (int row = 0; row < 5; row++) {
    int n = rowKeys(v.kb, row, keys), col = 0;
    for (int i = 0; i < n; col += keys[i++].u)
      if (ui::inRect(keyRect(row, col, keys[i].u), x, y))
        return (uint8_t)keys[i].c;
  }
  return 0;
}

static void drawKeyboard(const ConnView &v) {
  TFT_eSPI &t = ui::tft();
  Key keys[12];
  for (int row = 0; row < 5; row++) {
    int n = rowKeys(v.kb, row, keys), col = 0;
    for (int i = 0; i < n; col += keys[i++].u) {
      ui::Rect r = keyRect(row, col, keys[i].u);
      char c = keys[i].c, one[2] = {c, 0};
      const char *label = one;
      bool lit = (c == KEY_SHIFT && v.kb == 1) || c == KEY_OK;
      if (c == KEY_SHIFT) label = "Aa";
      else if (c == KEY_MODE) label = v.kb == 2 ? "abc" : "#+=";
      else if (c == KEY_BACK) label = "<-";
      else if (c == KEY_OK) label = "OK";
      else if (c == ' ') label = "espaço";
      uint16_t fill = lit ? C_CORAL : C_BG;
      ui::drawPanel(t, r.x, r.y, r.w, r.h, 5, fill, c < ' ' ? C_BTN : C_EDGE);
      ui::gtextClamp(label, r.x + r.w / 2, ui::capMid(&VT25, r.y + r.h / 2), &VT25,
                     lit ? C_BG : C_TEXT, fill, C_BASELINE, r.w - 2);
    }
  }
}

// the password typed so far, its tail when it outgrows the field, a cursor
static void drawPassField(const ConnView &v) {
  TFT_eSPI &t = ui::tft();
  int W = t.width(), h = fieldH();
  connBackBtn = {6, CONTENT_Y, 36, h};
  ui::drawButton(connBackBtn, "<", C_BG);
  int x = 48, w = W - x - 6;
  ui::drawPanel(t, x, CONTENT_Y, w, h, 6, C_BG, C_CORAL);
  int cy = ui::capMid(&VT25, CONTENT_Y + h / 2);
  if (!v.pass.length()) {
    ui::gtext("digite a senha_", x + 8, cy, &VT25, C_DIM, C_BG, L_BASELINE);
    return;
  }
  String shown = v.pass + "_";
  while (shown.length() > 1 && ui::textW(shown.c_str(), &VT25) > w - 16)
    shown.remove(0, 1);
  ui::gtext(shown.c_str(), x + 8, cy, &VT25, C_TEXT, C_BG, L_BASELINE);
}

static void drawWifiPass(const ConnView &v, bool full) {
  if (full) {
    drawHeader("Senha", v.ssid.c_str(), C_TEXT);
    drawKeyboard(v);
  }
  drawPassField(v);
}

// joining: Clawd and the network's name; or the network refused the CYD
static void drawWifiJoin(const ConnView &v) {
  TFT_eSPI &t = ui::tft();
  int W = t.width(), cy = ui::landscape() ? 128 : 160;
  t.fillScreen(C_BG);
  drawHeader("WiFi", "");
  ui::drawMascot(t, W / 2 - 30, cy - 76, 5, v.wifiFailed ? C_IDLE : C_CORAL);
  if (v.wifiFailed) {
    line("não entrou na rede", cy, C_NO);
    line("confira a senha", cy + 24, C_MUTED);
  } else {
    line("entrando em", cy, C_MUTED);
    line(v.ssid.c_str(), cy + 24, C_CORAL);
  }
  ui::drawButton(connBottomBtn, !v.wifiFailed ? "Cancelar"
                                : v.pass.length() ? "Corrigir senha" : "Voltar",
                 C_BG);
}

// Clawd and "Conectado" on the left, where the CYD now is on the right
static void drawDone(const ConnView &v) {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  drawHeader("Conexão", "WiFi");
  if (!ui::landscape()) { // standing: one centred column
    ui::drawMascot(t, 84, 56, 6, C_CORAL);
    t.fillRect(89, 100, 62, 3, C_LINE);
    ui::gtext("Conectado", t.width() / 2, ui::capMid(&Silk24, 132), &Silk24, C_CORAL,
              C_BG, C_BASELINE);
    pairLine("rede ", v.ssid.c_str(), 168);
    pairLine("IP ", s.ip.c_str(), 192);
    line("o PC encontra a CYD", 222, C_MUTED);
    line("sozinho pela rede", 246, C_MUTED);
    ui::drawButton(connBottomBtn, "OK", C_CORAL, C_BG, C_CORAL);
    return;
  }
  ui::drawMascot(t, 34, 50, 8, C_CORAL);
  t.fillRect(42, 110, 80, 3, C_LINE);
  ui::gtext("Conectado", 84, ui::capMid(&Silk24, 140), &Silk24, C_CORAL, C_BG,
            C_BASELINE);
  int x = 168;
  text("rede", x, 54, &VT20, C_MUTED);
  text(v.ssid.c_str(), x, 74, &VT25, C_TEXT);
  text("IP", x, 104, &VT20, C_MUTED);
  text(s.ip.c_str(), x, 124, &VT25, C_TEXT);
  text("o PC encontra a", x, 156, &VT20, C_MUTED);
  text("CYD pela rede", x, 176, &VT20, C_MUTED);
  ui::drawButton(connBottomBtn, "OK", C_CORAL, C_BG, C_CORAL);
}

void renderConnect(const ConnView &v, bool full) {
  TFT_eSPI &t = ui::tft();
  connWifiBtn = ui::landscape() ? ui::Rect{6, 92, 151, 96} : ui::Rect{6, 150, 228, 52};
  CABLE_CARD = ui::landscape() ? ui::Rect{163, 92, 151, 96} : ui::Rect{6, 208, 228, 52};
  connBottomBtn = {6, t.height() - 44, t.width() - 12, 40};
  if (full && v.step != CONN_WIFI_JOIN)
    t.fillScreen(C_BG);
  switch (v.step) {
  case CONN_CHOOSE:
    if (full) drawChoose();
    break;
  case CONN_WIFI_LIST:
    if (full) drawWifiList(v);
    break;
  case CONN_WIFI_PASS: // typing repaints only the field
    drawWifiPass(v, full);
    break;
  case CONN_WIFI_JOIN: // repainted whole when it fails
    drawWifiJoin(v);
    break;
  case CONN_DONE:
    if (full) drawDone(v);
    break;
  }
}

void renderUpdating(const char *what, int pct) {
  static const char *shown = nullptr; // the part on screen: a new one repaints all
  static int lit = -1;                // segments lit on screen
  if (pct < 0) {
    shown = nullptr;
    return;
  }
  TFT_eSPI &t = ui::tft();
  int W = t.width(), H = t.height();
  int bx = 10, bw = W - 20, by = 104, bh = 16, segs = 25;
  if (what != shown) { // the header, the part's name and the warning box
    shown = what;
    lit = -1;
    t.fillScreen(C_BG);
    drawHeader("Atualizando", "pelo WiFi");
    ui::gtext(what, bx, ui::capMid(&VT25, 70), &VT25, C_TEXT, C_BG, L_BASELINE);
    ui::Rect box = {6, H - 46, W - 12, 40};
    ui::drawPanel(t, box.x, box.y, box.w, box.h, 8, C_BG, C_AMBER);
    t.drawRoundRect(box.x + 1, box.y + 1, box.w - 2, box.h - 2, 7, C_AMBER);
    ui::gtext("Não desligue", W / 2, ui::capMid(&Silk16, box.y + box.h / 2), &Silk16,
              C_AMBER, C_BG, C_BASELINE);
  }
  int on = pct * segs / 100;
  ui::segBar(t, bx, by, bw, bh, segs, on, C_CORAL, lit, 3);
  lit = on;
  char b[8];
  snprintf(b, sizeof(b), "%d%%", pct);
  ui::blitText(W - 110, 44, 100, 48, b, W - bx, ui::capMid(&VT50, 70), &VT50, C_CORAL, C_BG,
               R_BASELINE, 100);
}

} // namespace screens