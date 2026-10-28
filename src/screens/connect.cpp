#include "connect.h"
#include "layout.h"
#include "net/hub.h"
#include "net/wifi_setup.h"
#include "ui/text.h"
#include "ui/theme.h"
#include <qrcode.h>

namespace screens {

ui::Rect connWifiBtn, connBottomBtn; // set by renderConnect() for the orientation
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
// a step's box: 0 waiting (grey), 1 now (orange ring + dot), 2 done (check)
static void stepBox(int x, int y, int state) {
  TFT_eSPI &t = ui::tft();
  if (state == 2) {
    t.fillRect(x, y, 16, 16, C_CORAL);
    for (int d = 0; d < 2; d++) {
      t.drawLine(x + 3, y + 8 + d, x + 6, y + 11 + d, C_BG);
      t.drawLine(x + 6, y + 11 + d, x + 12, y + 4 + d, C_BG);
    }
    return;
  }
  uint16_t col = state ? C_CORAL : C_IDLE;
  t.drawRect(x, y, 16, 16, col);
  t.drawRect(x + 1, y + 1, 14, 14, col);
  if (state)
    t.fillRect(x + 5, y + 5, 6, 6, C_CORAL);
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
    option(connWifiBtn, wifiIcon, "WiFi", "pelo celular");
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
  option(connWifiBtn, wifiIcon, "WiFi", "pelo celular");
  drawCableCard(t);
  ui::drawButton(connBottomBtn, "< Voltar", C_BG);
}

// the QR lands here: dark modules on the white card, centred, whole pixels
static int g_qrX, g_qrY, g_qrSide;
static void drawQrModules(esp_qrcode_handle_t q) {
  int n = esp_qrcode_get_size(q), px = (g_qrSide - 16) / n;
  int x0 = g_qrX + (g_qrSide - n * px) / 2, y0 = g_qrY + (g_qrSide - n * px) / 2;
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      if (esp_qrcode_get_module(q, x, y))
        ui::tft().fillRect(x0 + x * px, y0 + y * px, px, px, C_BG);
}

// the QR on the left and the network to join on the right (lying down), or
// the QR on top and the network under it (standing)
static void drawWifiQr() {
  TFT_eSPI &t = ui::tft();
  bool land = ui::landscape();
  drawHeader("WiFi", "1/2");
  g_qrX = land ? 6 : 45, g_qrY = 38, g_qrSide = 150;
  t.fillRoundRect(g_qrX, g_qrY, g_qrSide, g_qrSide, 6, C_TEXT);
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = drawQrModules;
  cfg.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
  String payload = net::wifisetup::qrPayload();
  esp_qrcode_generate(&cfg, payload.c_str());
  if (!land) {
    line("Escaneie com o celular", 205, C_TEXT);
    pairLine("rede ", net::wifisetup::apName(), 229);
    pairLine("senha ", net::wifisetup::apPass(), 253);
    ui::drawButton(connBottomBtn, "< Voltar", C_BG);
    return;
  }
  int x = 168;
  text("Escaneie com", x, 52, &VT25, C_TEXT);
  text("o celular", x, 76, &VT25, C_TEXT);
  text("rede", x, 110, &VT20, C_MUTED);
  text(net::wifisetup::apName(), x, 128, &VT20, C_TEXT);
  text("senha", x, 156, &VT20, C_MUTED);
  text(net::wifisetup::apPass(), x, 178, &VT25, C_CORAL);
  ui::drawButton(connBottomBtn, "< Voltar", C_BG);
}

static void drawWifiPhone(const ConnView &v) {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  int W = t.width();
  t.fillScreen(C_BG);
  drawHeader("WiFi", "2/2");
  const String &chosen = net::wifisetup::chosen();
  bool submitted = chosen.length() > 0;
  bool joined = submitted || net::wifisetup::phoneJoined();
  int state[3] = {joined ? 2 : 1, submitted ? 2 : (joined ? 1 : 0),
                  s.wifi == "up" && submitted ? 2 : (submitted ? 1 : 0)};
  static const char *const LABEL[3] = {"Celular conectado", "Escolha sua rede",
                                       "Entrar na rede"};
  bool land = ui::landscape();
  int pitch = land ? 40 : 46, rh = land ? 34 : 40; // the three step rows
  for (int i = 0; i < 3; i++) {
    int y = (land ? 36 : 38) + i * pitch;
    ui::drawPanel(t, 6, y, W - 12, rh, 8, C_BG, state[i] == 1 ? C_CORAL : C_EDGE);
    stepBox(16, y + (rh - 16) / 2, state[i]);
    ui::gtext(LABEL[i], 42, ui::capMid(&VT25, y + rh / 2), &VT25,
              state[i] ? C_TEXT : C_DIM, C_BG, L_BASELINE);
  }
  if (!land) { // standing: centred VT25 lines under the steps
    if (v.wifiFailed) {
      line("não entrou na rede", 194, C_NO);
      line("confira a senha e", 218, C_MUTED);
      line("tente de novo", 242, C_MUTED);
    } else if (submitted) {
      line("entrando em", 206, C_MUTED);
      line(chosen.c_str(), 232, C_CORAL);
    } else {
      line("a página abre sozinha", 194, C_MUTED);
      line("no celular, ou acesse", 218, C_MUTED);
      line("192.168.4.1", 246, C_CORAL);
    }
  } else if (v.wifiFailed) {
    text("não entrou na rede: confira a senha", 10, 166, &VT20, C_NO);
    text("e tente de novo", 10, 184, &VT20, C_MUTED);
  } else if (submitted) {
    text("entrando em", 10, 166, &VT20, C_MUTED);
    text(chosen.c_str(), 10, 184, &VT20, C_CORAL);
  } else {
    text("a página abre sozinha no celular, ou", 10, 166, &VT20, C_MUTED);
    text("acesse", 10, 184, &VT20, C_MUTED);
    text("192.168.4.1", 10 + ui::textW("acesse ", &VT20), 184, &VT20, C_CORAL);
  }
  ui::drawButton(connBottomBtn, v.wifiFailed ? "Tentar de novo" : "Cancelar",
                 C_BG);
}

// Clawd and "Conectado" on the left, where the CYD now is on the right
static void drawDone(const ConnView &) {
  TFT_eSPI &t = ui::tft();
  net::AppState &s = net::hub.state();
  drawHeader("Conexão", "WiFi");
  if (!ui::landscape()) { // standing: one centred column
    ui::drawMascot(t, 84, 56, 6, C_CORAL);
    t.fillRect(89, 100, 62, 3, C_LINE);
    ui::gtext("Conectado", t.width() / 2, ui::capMid(&Silk24, 132), &Silk24, C_CORAL,
              C_BG, C_BASELINE);
    pairLine("rede ", net::wifisetup::chosen().c_str(), 168);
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
  text(net::wifisetup::chosen().c_str(), x, 74, &VT25, C_TEXT);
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
  if (full && v.step != CONN_WIFI_PHONE)
    t.fillScreen(C_BG);
  switch (v.step) {
  case CONN_CHOOSE:
    if (full) drawChoose();
    break;
  case CONN_WIFI_QR:
    if (full) drawWifiQr();
    break;
  case CONN_WIFI_PHONE: // only repainted when one of its steps moved
    drawWifiPhone(v);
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
