#include "pet.h"
#include "app/pet.h"
#include "layout.h"
#include "render/character.h"
#include "ui/text.h"
#include "ui/theme.h"
#include "ui/widgets.h"

using namespace app;

namespace screens {

#define C_BROWN 0x8AC5 // #8B5A2B, what he leaves on the floor

enum View : uint8_t { V_MAIN, V_FEED, V_PLAY, V_GUESS, V_BUGS, V_INFO, V_ACH, V_SET, V_GROW };
static View g_view = V_MAIN;
static bool g_shown = false; // false: the view repaints in full on its next pass
static int g_hour = -1;
static uint8_t g_msg = MSG_NONE;
static uint32_t g_msgUntil = 0, g_clipUntil = 0;
static const char *g_clip = "idle";

static inline bool before(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }
static int W() { return ui::tft().width(); }
static int H() { return ui::tft().height(); }
static bool inR(const ui::Rect &r, int x, int y) { return ui::inRect(r, x, y); }

// ---- the buzzer (CYD SPEAK connector, IO26): short tunes, never blocking ----
#define SPK_PIN 26
#define SPK_CH 4 // LEDC: the LED takes 1..3, the backlight 7
static const uint16_t TUNE_ALERT[] = {1568, 90, 0, 60, 1568, 90, 0, 0};
static const uint16_t TUNE_YUM[] = {1047, 70, 1319, 70, 1568, 110, 0, 0};
static const uint16_t TUNE_WIN[] = {1319, 80, 1568, 80, 2093, 160, 0, 0};
static const uint16_t TUNE_SAD[] = {784, 120, 659, 200, 0, 0};
static const uint16_t *g_tune = nullptr;
static uint32_t g_tuneAt = 0;
static void play(const uint16_t *tune) {
  if (!pet.sound)
    return;
  static bool ready = false;
  if (!ready) {
    ready = true;
    ledcSetup(SPK_CH, 2000, 8);
    ledcAttachPin(SPK_PIN, SPK_CH);
  }
  g_tune = tune;
  g_tuneAt = millis();
}
static void stepTune(uint32_t now) {
  if (!g_tune || before(now, g_tuneAt))
    return;
  if (!g_tune[1]) { // the end
    ledcWriteTone(SPK_CH, 0);
    g_tune = nullptr;
    return;
  }
  ledcWriteTone(SPK_CH, g_tune[0]);
  g_tuneAt = now + g_tune[1];
  g_tune += 2;
}

// ---- words ----
static const char *const MSG_TXT[MSG_COUNT] = {
    "", "nhac! que delícia", "estou cheio!", "ai... dor de barriga",
    "sem biscoito.\nganhe com commits", "tudo limpinho!", "melhorei, obrigado!",
    "não estou doente", "3 h direto...\npausa pro café?", "+1 biscoito: dia\ndentro do limite",
    "+1 biscoito\npelo commit!", "testes verdes!", "um teste falhou...\nvamos ver juntos?",
    "ganhei! de novo?", "foi quase!", "tá bom... desculpa", "eba! (vou fazer\nbirra de novo)",
    "cansado demais\npra brincar", "hehe, gostei!", "ei! eu tava\ndormindo..."};
static const char *const STAGE_TXT[3] = {"bebê", "criança", "adulto"};
static const char *const KIND_TXT[4] = {"", "Sênior", "Guloso", "Agitado"};
static const char *const KIND_SAY[4] = {"", "revisa tudo antes\ndo commit",
                                        "sonha com biscoito\no dia inteiro",
                                        "não para quieto\num minuto"};
static const char *const ACH_NAME[PET_ACH] = {
    "1º commit", "100 verdes", "Madrugada", "7 dias bem", "Biscoiteiro", "Adulto",
    "Caça-bugs", "Vidente",   "Educado",   "30 dias",    "Faxineiro",   "Saudável"};
static const char *const ACH_DESC[PET_ACH] = {
    "fez o primeiro commit com ele",       "100 rodadas de testes passando",
    "programou depois da meia-noite",      "7 dias sem a saúde baixar de 40%",
    "ganhou 50 biscoitos",                 "o Claudinho virou adulto",
    "pegou 15 bugs numa partida",          "acertou 5 de 5 no Pra que lado?",
    "chegou à disciplina cheia",           "30 dias juntos",
    "limpou 50 vezes",                     "14 dias seguidos sem ficar doente"};

void petSay(uint8_t msg, uint32_t now) {
  if (msg == MSG_NONE || msg >= MSG_COUNT)
    return;
  g_msg = msg;
  uint32_t dur = msg == MSG_BREAK ? 1200000UL : msg == MSG_COOKIE_DAY ? 600000UL : 6000UL;
  g_msgUntil = now + dur;
  const char *clip = nullptr;
  const uint16_t *tune = nullptr;
  switch (msg) {
  case MSG_YUM: case MSG_LOVE: clip = "heart"; tune = TUNE_YUM; break;
  case MSG_COOKIE_DAY: case MSG_COOKIE_COMMIT: clip = "heart"; tune = TUNE_YUM; break;
  case MSG_CLEAN: clip = "sweeping"; break;
  case MSG_CURED: case MSG_WON: case MSG_TESTS_OK: clip = "celebrate"; tune = TUNE_WIN; break;
  case MSG_TUMMY: clip = "dizzy"; tune = TUNE_SAD; break;
  case MSG_TESTS_FAIL: case MSG_LOST: clip = "error"; tune = TUNE_SAD; break;
  case MSG_SCOLDED: case MSG_WOKE: case MSG_NOT_SICK: case MSG_TIRED: clip = "error"; break;
  default: break;
  }
  if (msg == MSG_LOVE)
    tune = nullptr; // a pet is a pet, not a jingle
  if (clip) {
    g_clip = clip;
    g_clipUntil = now + 2600;
  }
  if (tune)
    play(tune);
}

static const char *needSentence(const char *need) {
  if (!need)
    return "";
  switch (need[0]) {
  case 'd': return "não me sinto bem...";
  case 'b': return "quero biscoito!\n(é manha)";
  case 'f': return "estou com fome";
  case 's': return need[1] == 'u' ? "preciso de um banho" : "estou com sono";
  default: return "vamos brincar?";
  }
}

const char *petAlertWord() {
  if (!pet.notify)
    return nullptr;
  const char *n = petNeed(g_hour);
  if (n)
    return n;
  return g_msg == MSG_BREAK && before(millis(), g_msgUntil) ? "pausa?" : nullptr;
}

bool petService(uint32_t now, uint32_t sec, int hour) {
  g_hour = hour;
  petTick(sec, hour);
  stepTune(now);
  static const char *shown = nullptr;
  const char *w = petAlertWord();
  if (w == shown)
    return false;
  if (w && !shown)
    play(TUNE_ALERT);
  shown = w;
  return true;
}

// ---- drawing helpers ----
// 8 x 8 pixel icons, one byte per row (bit 7 = left)
static const uint8_t ICO_FOOD[8] = {0x18, 0x20, 0x7E, 0xFF, 0xFF, 0xFF, 0x7E, 0x3C};
static const uint8_t ICO_BALL[8] = {0x3C, 0x5A, 0x99, 0xFF, 0xFF, 0x99, 0x5A, 0x3C};
static const uint8_t ICO_MOON[8] = {0x38, 0x60, 0xC0, 0xC0, 0xC0, 0xC1, 0x63, 0x3E};
static const uint8_t ICO_DROP[8] = {0x10, 0x10, 0x38, 0x7C, 0x7C, 0xFE, 0xFE, 0x7C};
static const uint8_t ICO_CROSS[8] = {0x3C, 0x3C, 0xFF, 0xFF, 0xFF, 0xFF, 0x3C, 0x3C};
static void icon(int x, int y, int s, const uint8_t *rows, uint16_t col) {
  for (int r = 0; r < 8; r++)
    for (int c = 0; c < 8; c++)
      if (rows[r] & (0x80 >> c))
        ui::tft().fillRect(x + c * s, y + r * s, s, s, col);
}
static void poop(int x, int y, int s) {
  TFT_eSPI &t = ui::tft();
  t.fillRect(x + 3 * s, y, 2 * s, 2 * s, C_BROWN);
  t.fillRect(x + 2 * s, y + 2 * s, 4 * s, 2 * s, C_BROWN);
  t.fillRect(x + s, y + 4 * s, 6 * s, 2 * s, C_BROWN);
}
// up to two lines ("a\nb") from baseline y, 20 px apart; `oneLine` joins them
static void lines(const char *s, int x, int y, const GFXfont *f, uint16_t fg, uint8_t datum,
                  int maxW, bool oneLine = false) {
  char buf[64];
  strncpy(buf, s, sizeof buf - 1);
  buf[sizeof buf - 1] = 0;
  char *nl = strchr(buf, '\n');
  if (nl && oneLine)
    *nl = ' ';
  else if (nl)
    *nl++ = 0;
  ui::gtextClamp(buf, x, y, f, fg, C_BG, datum, maxW);
  if (nl && !oneLine)
    ui::gtextClamp(nl, x, y + 20, f, fg, C_BG, datum, maxW);
}
static void headerNote(const char *note) {
  int w = ui::textW(note, &VT25) + 8; // only the note's own cell: the title stays
  ui::blitText(W() - 10 - w, 2, w + 4, 26, note, W() - 10, 22, &VT25, C_MUTED, C_BG, R_BASELINE, w);
}
static int pct(int16_t m) { return (m + 50) / 100; }
static void fmtKg(char *out, size_t n) {
  snprintf(out, n, "%d,%d kg", pet.weight / 10, pet.weight % 10);
}
static bool swipeRight(const PetInput &in, uint32_t now) {
  int dx = in.x - in.px, dy = in.y - in.py;
  return in.released && dx >= 60 && abs(dy) <= 45 && now - in.pressMs < 700;
}
// a bottom row of n buttons, 40 px tall
static void bottomRow(int n, ui::Rect *r) {
  int gap = 4, bw = (W() - 8 - gap * (n - 1)) / n, y = H() - 44;
  for (int i = 0; i < n; i++)
    r[i] = {4 + i * (bw + gap), y, i == n - 1 ? W() - 4 - (4 + i * (bw + gap)) : bw, 40};
}
static void button(const ui::Rect &r, const char *label, uint16_t edge = C_BTN,
                   uint16_t fg = C_TEXT) {
  ui::drawButton(r, label, C_BG, fg, edge);
}
static bool regView(View v) { return v == V_MAIN || v == V_FEED || v == V_PLAY || v == V_INFO || v == V_GROW; }
static bool inReg(int x, int y) {
  return x >= render::REG_X && x < render::REG_X + render::REG_W && y >= render::REG_Y &&
         y < render::REG_Y + render::REG_H;
}
static void go(View v) {
  g_view = v;
  g_shown = false;
}

// ---- the pet (V_MAIN) ----
static const char *mood(uint32_t sec) {
  if (pet.asleep)
    return pet.badSleep ? "dormindo mal" : "dormindo";
  if (pet.sick)
    return "doente";
  if (pet.tantrum)
    return "de birra";
  if (petWorried(sec))
    return "preocupado";
  const char *n = petNeed(g_hour);
  if (n)
    return n[0] == 'f' ? "com fome" : n[0] == 's' ? (n[1] == 'u' ? "sujo" : "com sono") : "entediado";
  return pet.happy > 7000 ? "contente" : "tranquilo";
}
static const char *restClip(uint32_t sec) {
  if (pet.asleep)
    return "sleep";
  if (pet.sick)
    return "dizzy";
  if (pet.tantrum || petWorried(sec) || petNeed(g_hour))
    return "error";
  static const char *const KIND_CLIP[4] = {"idle", "reading", "heart", "juggling"};
  return pet.happy > 7000 ? KIND_CLIP[pet.kind & 3] : "idle";
}
static String balloonText(uint32_t now) {
  if (g_msg && before(now, g_msgUntil))
    return MSG_TXT[g_msg];
  if (pet.asleep) {
    if (!pet.lightOff)
      return "a luz ficou acesa...\napague pra ele";
    int from, to;
    petBedtime(pet.bedtime, from, to);
    if (!petNight(g_hour))
      return "zZz... cochilando";
    char b[40];
    snprintf(b, sizeof b, "zZz... acordo\nàs %02d:00", to);
    return b;
  }
  return needSentence(petNeed(g_hour));
}

// layout of the pet page: bars beside Clawd lying down, under him standing
struct MainLay {
  int barX, barY, rowH, labW, barW;
  int moodX, moodY;
  ui::Rect bal;
  bool oneLine;
};
static MainLay mainLay() {
  MainLay L;
  int below = render::REG_Y + render::REG_H;
  if (ui::landscape()) {
    L = {132, 40, 22, 64, W() - 132 - 64 - 8, render::REG_X + render::REG_W / 2, below + 18,
         {132, 152, W() - 136, 40}, false};
  } else {
    L = {8, below + 26, 20, 64, W() - 8 - 64 - 8, W() / 2, below + 16,
         {4, below + 26 + 100, W() - 8, 24}, true};
  }
  return L;
}

static void paintBars(bool full) {
  static int shown[5] = {-1, -1, -1, -1, -1};
  static const char *const LBL[5] = {"Fome", "Alegria", "Energia", "Higiene", "Saúde"};
  const int16_t *val[5] = {&pet.hunger, &pet.happy, &pet.energy, &pet.hygiene, &pet.health};
  MainLay L = mainLay();
  TFT_eSPI &t = ui::tft();
  for (int i = 0; i < 5; i++) {
    int p = pct(*val[i]);
    if (!full && p == shown[i])
      continue;
    shown[i] = p;
    int y = L.barY + i * L.rowH;
    if (full)
      ui::gtext(LBL[i], L.barX, y + 13, &VT20, C_TEXT, C_BG, L_BASELINE);
    uint16_t col = p < 20 ? C_NO : p < 40 ? C_AMBER : (i == 4 ? C_OK : C_CORAL);
    int fw = L.barW * p / 100;
    t.fillRect(L.barX + L.labW, y + 6, fw, 8, col);
    t.fillRect(L.barX + L.labW + fw, y + 6, L.barW - fw, 8, C_TRACK);
  }
}

// the bottom row's mode: 0..31 = the five actions (bit i: amber, he needs it),
// 32 tantrum, 33 asleep in the dark, 34 asleep with the light on
static int bottomMode() {
  if (pet.asleep)
    return pet.lightOff ? 33 : 34;
  if (pet.tantrum)
    return 32;
  bool night = petNight(g_hour);
  return (pet.hunger < 3000) | (pet.happy < 2500) << 1 | (night || pet.energy < 2000) << 2 |
         (pet.poops > 0 || pet.hygiene < 3000) << 3 | pet.sick << 4;
}
static void paintBottom(int mode) {
  TFT_eSPI &t = ui::tft();
  t.fillRect(0, H() - 46, W(), 46, C_BG);
  ui::Rect r[5];
  if (mode >= 33) {
    bottomRow(1, r);
    button(r[0], mode == 33 ? "Acender a luz" : "Apagar a luz", C_BTN);
    return;
  }
  if (mode == 32) {
    bottomRow(2, r);
    button(r[0], "Bronca", C_CORAL);
    button(r[1], "Biscoito");
    return;
  }
  static const char *const LBL[5] = {"Comer", "Brincar", "Dormir", "Limpar", "Remédio"};
  static const uint8_t *const ICO[5] = {ICO_FOOD, ICO_BALL, ICO_MOON, ICO_DROP, ICO_CROSS};
  bottomRow(5, r);
  bool land = ui::landscape();
  for (int i = 0; i < 5; i++) {
    uint16_t edge = mode & (1 << i) ? C_AMBER : C_BTN;
    ui::drawPanel(t, r[i].x, r[i].y, r[i].w, r[i].h, 8, C_BG, edge);
    int cx = r[i].x + r[i].w / 2;
    if (land) {
      icon(cx - 8, r[i].y + 5, 2, ICO[i], C_CORAL);
      ui::gtext(LBL[i], cx, r[i].y + 35, &VT20, C_TEXT, C_BG, C_BASELINE);
    } else { // standing: no room for the words
      icon(cx - 12, r[i].y + 8, 3, ICO[i], C_CORAL);
    }
  }
}

static void paintMain(bool full, uint32_t now, uint32_t sec) {
  TFT_eSPI &t = ui::tft();
  MainLay L = mainLay();
  static String shownMood, shownBal, shownNote;
  static int shownPoops = -1, shownMode = -1;
  char note[32];
  snprintf(note, sizeof note, "%s · dia %d", STAGE_TXT[pet.stage % 3], petAgeDays(sec) + 1);
  if (full) {
    t.fillScreen(C_BG);
    drawHeader("< Claudinho", note);
    shownMood = shownBal = "-";
    shownPoops = shownMode = -1;
    shownNote = note;
  } else if (shownNote != note) {
    shownNote = note;
    headerNote(note);
  }
  paintBars(full);
  String m = mood(sec);
  if (m != shownMood) {
    shownMood = m;
    uint16_t col = pet.sick ? C_NO : petNeed(g_hour) || pet.tantrum ? C_AMBER : C_MUTED;
    int mw = ui::landscape() ? render::REG_W : W() - 8;
    ui::blitText(L.moodX - mw / 2, L.moodY - 14, mw, 20, m.c_str(), L.moodX, L.moodY, &VT20, col,
                 C_BG, C_BASELINE, mw);
  }
  int pp = pet.asleep ? 0 : pet.poops;
  if (pp != shownPoops) {
    shownPoops = pp;
    bool land = ui::landscape();
    int s = land ? 3 : 2, px = land ? 10 : render::REG_X + render::REG_W + 4,
        py = land ? L.moodY + 10 : render::REG_Y + render::REG_H - 16;
    t.fillRect(px, py, 3 * (8 * s + 4), 6 * s, C_BG);
    for (int i = 0; i < pp; i++)
      poop(px + i * (8 * s + 4), py, s);
  }
  String b = balloonText(now);
  if (b != shownBal) {
    shownBal = b;
    t.fillRect(L.bal.x, L.bal.y, L.bal.w, L.bal.h, C_BG);
    if (b.length()) {
      t.fillRoundRect(L.bal.x, L.bal.y, L.bal.w, L.bal.h, 8, C_TEXT);
      // drawn black on white: gtext's bg is only a hint, so paint by hand
      char buf[64];
      strncpy(buf, b.c_str(), sizeof buf - 1);
      buf[sizeof buf - 1] = 0;
      char *nl = strchr(buf, '\n');
      int cx = L.bal.x + L.bal.w / 2;
      if (nl && L.oneLine)
        *nl = ' ', nl = nullptr;
      else if (nl)
        *nl++ = 0;
      int y0 = nl ? L.bal.y + 17 : L.bal.y + L.bal.h / 2 + 6;
      ui::gtextClamp(buf, cx, y0, &VT20, C_BG, C_TEXT, C_BASELINE, L.bal.w - 12);
      if (nl)
        ui::gtextClamp(nl, cx, y0 + 18, &VT20, C_BG, C_TEXT, C_BASELINE, L.bal.w - 12);
    }
  }
  int mode = bottomMode();
  if (mode != shownMode) {
    shownMode = mode;
    paintBottom(mode);
  }
}

static void loopMain(uint32_t now, uint32_t sec, const PetInput &in, bool &close) {
  if (swipeRight(in, now) || (in.tap && in.y < HEAD_H && in.x < W() / 2)) {
    close = true;
    return;
  }
  if (in.tap && in.y < HEAD_H) {
    go(V_INFO);
    return;
  }
  if (in.tap && inReg(in.x, in.y) && !pet.asleep)
    petSay(petCaress(sec), now);
  int mode = bottomMode();
  ui::Rect r[5];
  if (in.tap && mode >= 33) {
    bottomRow(1, r);
    if (inR(r[0], in.x, in.y)) {
      if (mode == 33)
        petSay(petWake(), now);
      else
        petSleep();
    }
  } else if (in.tap && mode == 32) {
    bottomRow(2, r);
    if (inR(r[0], in.x, in.y))
      petSay(petScold(), now);
    else if (inR(r[1], in.x, in.y))
      petSay(petGiveIn(), now);
  } else if (in.tap) {
    bottomRow(5, r);
    if (inR(r[0], in.x, in.y))
      go(V_FEED);
    else if (inR(r[1], in.x, in.y)) {
      if (petCanPlay())
        go(V_PLAY);
      else
        petSay(MSG_TIRED, now);
    } else if (inR(r[2], in.x, in.y))
      petSleep();
    else if (inR(r[3], in.x, in.y))
      petSay(petClean(), now);
    else if (inR(r[4], in.x, in.y))
      petSay(petMedicine(), now);
  }
  if (g_view == V_MAIN) {
    paintMain(!g_shown, now, sec);
    g_shown = true;
  }
}

// ---- Comer / Brincar: two choices beside Clawd ----
static void chooserRects(ui::Rect *r) {
  if (ui::landscape()) {
    r[0] = {132, 40, W() - 136, 60};
    r[1] = {132, 110, W() - 136, 60};
  } else {
    int y = render::REG_Y + render::REG_H + 10;
    r[0] = {4, y, W() - 8, 60};
    r[1] = {4, y + 70, W() - 8, 60};
  }
}
static void paintChooser(const char *title, const char *note, const char *t0, const char *s0,
                         const char *t1, const char *s1, const char *foot) {
  TFT_eSPI &t = ui::tft();
  t.fillScreen(C_BG);
  drawHeader(title, note);
  ui::Rect r[2];
  chooserRects(r);
  const char *tt[2] = {t0, t1}, *ss[2] = {s0, s1};
  for (int i = 0; i < 2; i++) {
    ui::drawPanel(t, r[i].x, r[i].y, r[i].w, r[i].h, 8, C_BG, i ? C_BTN : C_CORAL);
    int cx = r[i].x + r[i].w / 2;
    ui::gtextClamp(tt[i], cx, r[i].y + 25, &Silk16, C_TEXT, C_BG, C_BASELINE, r[i].w - 12);
    ui::gtextClamp(ss[i], cx, r[i].y + 47, &VT20, C_MUTED, C_BG, C_BASELINE, r[i].w - 12);
  }
  ui::gtextClamp(foot, W() / 2, H() - 18, &VT20, C_MUTED, C_BG, C_BASELINE, W() - 16);
}

static void startGuess();
static void startBugs(uint32_t now);

static void loopChooser(uint32_t now, uint32_t sec, const PetInput &in) {
  bool feed = g_view == V_FEED;
  if (!g_shown) {
    g_shown = true;
    char note[24], t1[24], s0[24], s1[24];
    if (feed) {
      fmtKg(note, sizeof note);
      snprintf(t1, sizeof t1, "Biscoito ×%u", (unsigned)pet.cookies);
      paintChooser("< Comer", note, "Refeição", "enche a fome", t1,
                   pet.cookies ? "dá alegria" : "ganhe com commits",
                   "biscoito demais dá dor de barriga");
    } else {
      snprintf(s0, sizeof s0, "recorde %u de 5", (unsigned)pet.guessBest);
      snprintf(s1, sizeof s1, "recorde %u", (unsigned)pet.bugBest);
      paintChooser("< Brincar", "", "Pra que lado?", s0, "Pega o bug", s1,
                   "brincar cansa e dá fome");
    }
  }
  if (swipeRight(in, now) || (in.tap && in.y < HEAD_H)) {
    go(V_MAIN);
    return;
  }
  ui::Rect r[2];
  chooserRects(r);
  int pick = !in.tap ? -1 : inR(r[0], in.x, in.y) ? 0 : inR(r[1], in.x, in.y) ? 1 : -1;
  if (pick < 0)
    return;
  if (feed) {
    go(V_MAIN);
    petSay(pick ? petSnack(sec) : petMeal(), now);
  } else if (pick == 0) {
    startGuess();
  } else {
    startBugs(now);
  }
}

// ---- Pra que lado?: he looks left or right; guess which, 5 rounds ----
static int g_round, g_hits, g_dir;
static bool g_reveal;
static uint32_t g_until;
static void startGuess() {
  g_round = g_hits = 0;
  g_reveal = false;
  go(V_GUESS);
}
static void guessRects(ui::Rect *r) {
  int y = H() - 84, bw = (W() - 12) / 2;
  r[0] = {4, y, bw, 80};
  r[1] = {8 + bw, y, W() - 12 - bw, 80};
}
// Clawd 12 x 7 at `s` px, his eyes (the holes in row 1) turned by dir
static void lookingClawd(int x, int y, int s, int dir) {
  TFT_eSPI &t = ui::tft();
  t.fillRect(x - s, y, 14 * s, 7 * s, C_BG);
  ui::drawMascot(t, x, y, s, C_CORAL);
  t.fillRect(x + 3 * s, y + s, s, s, C_CORAL);
  t.fillRect(x + 8 * s, y + s, s, s, C_CORAL);
  t.fillRect(x + (3 + dir) * s, y + s, s, s, C_BG);
  t.fillRect(x + (8 + dir) * s, y + s, s, s, C_BG);
}
static void paintGuess(bool full) {
  TFT_eSPI &t = ui::tft();
  char note[16], line[40];
  snprintf(note, sizeof note, "%d de 5", g_round + 1);
  if (full) {
    t.fillScreen(C_BG);
    drawHeader("< Pra que lado?", note);
    ui::Rect r[2];
    guessRects(r);
    button(r[0], "< Esquerda");
    button(r[1], "Direita >");
  } else {
    headerNote(note);
  }
  int s = 7, mx = (W() - 12 * s) / 2;
  lookingClawd(mx, 46, s, g_reveal ? g_dir : 0);
  snprintf(line, sizeof line, "acertos %d · recorde %u", g_hits, (unsigned)pet.guessBest);
  int ly = 46 + 7 * s + 22;
  ui::blitText(4, ly - 16, W() - 8, 22, line, W() / 2, ly, &VT20, C_TEXT, C_BG, C_BASELINE, W() - 8);
  const char *res = !g_reveal ? "" : g_dir < 0 ? "ele olhou pra esquerda" : "ele olhou pra direita";
  ui::blitText(4, ly + 4, W() - 8, 22, res, W() / 2, ly + 20, &VT20, C_MUTED, C_BG, C_BASELINE,
               W() - 8);
}
static void loopGuess(uint32_t now, const PetInput &in) {
  if (!g_shown) {
    g_shown = true;
    paintGuess(true);
  }
  if (swipeRight(in, now) || (in.tap && in.y < HEAD_H)) {
    go(V_PLAY);
    return;
  }
  if (g_reveal) {
    if (before(now, g_until))
      return;
    g_reveal = false;
    if (++g_round == 5) {
      go(V_MAIN);
      petSay(petGuessDone(g_hits), now);
      return;
    }
    paintGuess(false);
    return;
  }
  ui::Rect r[2];
  guessRects(r);
  int pick = !in.tap ? 0 : inR(r[0], in.x, in.y) ? -1 : inR(r[1], in.x, in.y) ? 1 : 0;
  if (!pick)
    return;
  g_dir = petRand(2) ? 1 : -1;
  g_hits += pick == g_dir;
  g_reveal = true;
  g_until = now + 1100;
  paintGuess(false);
}

// ---- Pega o bug: 20 s of bugs to tap before they run off ----
struct Bug {
  int16_t x, y;
  uint32_t until;
  bool red, live;
};
static Bug g_bugs[3];
static int g_score;
static uint32_t g_end, g_next;
static const uint8_t BUG[6] = {0x82, 0x7C, 0xD6, 0x7C, 0xFE, 0xAA}; // 7 wide, bit 7 = left
static const int BUG_S = 4, BUG_W = 7 * BUG_S, BUG_H = 6 * BUG_S;
static void drawBug(const Bug &b, bool on) {
  TFT_eSPI &t = ui::tft();
  if (!on) {
    t.fillRect(b.x, b.y, BUG_W, BUG_H, C_BG);
    return;
  }
  for (int r = 0; r < 6; r++)
    for (int c = 0; c < 7; c++)
      if (BUG[r] & (0x80 >> c))
        t.fillRect(b.x + c * BUG_S, b.y + r * BUG_S, BUG_S, BUG_S, b.red ? C_NO : C_OK);
}
static void bugsScore() {
  char line[32];
  snprintf(line, sizeof line, "bugs %d · recorde %u", g_score, (unsigned)pet.bugBest);
  ui::blitText(4, H() - 34, W() - 8, 26, line, W() / 2, H() - 16, &VT25, C_TEXT, C_BG,
               C_BASELINE, W() - 8);
}
static void startBugs(uint32_t now) {
  g_score = 0;
  g_end = now + 20000;
  g_next = now + 600;
  for (Bug &b : g_bugs)
    b.live = false;
  go(V_BUGS);
}
static void loopBugs(uint32_t now, const PetInput &in) {
  static int shownSec = -1;
  if (!g_shown) {
    g_shown = true;
    ui::tft().fillScreen(C_BG);
    drawHeader("< Pega o bug", "0:20");
    ui::tft().drawFastHLine(8, H() - 40, W() - 16, C_LINE);
    bugsScore();
    shownSec = 20;
  }
  if (swipeRight(in, now) || (in.tap && in.y < HEAD_H)) {
    go(V_PLAY);
    return;
  }
  if (!before(now, g_end)) {
    go(V_MAIN);
    petSay(petBugsDone(g_score), now);
    return;
  }
  int left = (g_end - now + 999) / 1000;
  if (left != shownSec) {
    shownSec = left;
    char n[8];
    snprintf(n, sizeof n, "0:%02d", left);
    headerNote(n);
  }
  for (Bug &b : g_bugs) {
    if (b.live && !before(now, b.until)) { // it got away
      b.live = false;
      drawBug(b, false);
    }
    if (b.live && in.tap && in.x >= b.x - 10 && in.x < b.x + BUG_W + 10 && in.y >= b.y - 10 &&
        in.y < b.y + BUG_H + 10) {
      b.live = false;
      drawBug(b, false);
      g_score += b.red ? 3 : 1;
      bugsScore();
    }
  }
  if (before(now, g_next))
    return;
  g_next = now + 350 + petRand(500);
  for (Bug &b : g_bugs)
    if (!b.live) {
      b.red = petRand(100) < 15; // a nasty one: worth 3, runs off sooner
      b.x = 8 + petRand(W() - 16 - BUG_W);
      b.y = HEAD_H + 8 + petRand(H() - 48 - HEAD_H - 8 - BUG_H);
      b.until = now + (b.red ? 900 : 1500);
      b.live = true;
      drawBug(b, true);
      break;
    }
}

// ---- Ficha, Conquistas, Ajustes, Cresceu! ----
static void infoRects(ui::Rect *r) { bottomRow(2, r); }
static void paintInfo(uint32_t sec) {
  TFT_eSPI &t = ui::tft();
  t.fillScreen(C_BG);
  drawHeader("< Ficha", pet.kind ? KIND_TXT[pet.kind & 3] : STAGE_TXT[pet.stage % 3]);
  int age = petAgeDays(sec);
  char v[8][24];
  const char *k[8] = {"fase", "", "idade", "peso", "biscoitos", "disciplina", "recordes", "cuidado"};
  snprintf(v[0], 24, "%s", STAGE_TXT[pet.stage % 3]);
  if (pet.stage == STAGE_ADULT) {
    k[1] = "jeito";
    snprintf(v[1], 24, "%s", KIND_TXT[pet.kind & 3]);
  } else {
    k[1] = "cresce em";
    int d = (pet.stage == STAGE_BABY ? 2 : 5) - age;
    snprintf(v[1], 24, "%d %s", d, d == 1 ? "dia" : "dias");
  }
  snprintf(v[2], 24, "%d %s", age, age == 1 ? "dia" : "dias");
  fmtKg(v[3], 24);
  snprintf(v[4], 24, "%u", (unsigned)pet.cookies);
  snprintf(v[5], 24, "%u de 5", (unsigned)pet.disc);
  snprintf(v[6], 24, "%u/5 · %u bugs", (unsigned)pet.guessBest, (unsigned)pet.bugBest);
  snprintf(v[7], 24, "%u%%", (unsigned)pet.care);
  bool land = ui::landscape();
  int x0 = land ? 132 : 8, y0 = land ? 52 : render::REG_Y + render::REG_H + 20, x1 = W() - 10;
  for (int i = 0; i < 8; i++) {
    int y = y0 + i * 19;
    ui::gtext(k[i], x0, y, &VT20, C_MUTED, C_BG, L_BASELINE);
    uint16_t col = i == 4 ? C_CORAL : i == 7 ? (pet.care >= 60 ? C_OK : C_AMBER) : C_TEXT;
    ui::gtext(v[i], x1, y, &VT20, col, C_BG, R_BASELINE);
  }
  ui::Rect r[2];
  infoRects(r);
  button(r[0], "Conquistas");
  button(r[1], "Ajustes");
}

static int g_sel = -1;
static void achCell(int i, ui::Rect &r) {
  int cols = ui::landscape() ? 4 : 3, gap = 6, cw = (W() - 8 - gap * (cols - 1)) / cols;
  r = {4 + (i % cols) * (cw + gap), 38 + (i / cols) * 46, cw, 40};
}
static void paintAchDesc() {
  ui::Rect last;
  achCell(PET_ACH - 1, last);
  int y = last.y + last.h + 8;
  TFT_eSPI &t = ui::tft();
  t.fillRect(0, y, W(), H() - y, C_BG);
  if (g_sel < 0) {
    ui::gtext("toque numa medalha", W() / 2, y + 30, &VT20, C_MUTED, C_BG, C_BASELINE);
    return;
  }
  bool got = (pet.ach >> g_sel) & 1;
  ui::gtextClamp(got ? ACH_NAME[g_sel] : "trancada", W() / 2, y + 22, &Silk16,
                 got ? C_CORAL : C_MUTED, C_BG, C_BASELINE, W() - 16);
  ui::gtextClamp(ACH_DESC[g_sel], W() / 2, y + 46, &VT20, C_TEXT, C_BG, C_BASELINE, W() - 16);
}
static void paintAch() {
  TFT_eSPI &t = ui::tft();
  t.fillScreen(C_BG);
  int n = 0;
  for (int i = 0; i < PET_ACH; i++)
    n += (pet.ach >> i) & 1;
  char note[16];
  snprintf(note, sizeof note, "%d de %d", n, PET_ACH);
  drawHeader("< Conquistas", note);
  for (int i = 0; i < PET_ACH; i++) {
    ui::Rect r;
    achCell(i, r);
    bool got = (pet.ach >> i) & 1;
    ui::drawPanel(t, r.x, r.y, r.w, r.h, 8, C_BG, got ? (i == g_sel ? C_CORAL : C_EDGE) : C_LINE);
    if (got) // a medal: a coral disc on a ribbon
      t.fillCircle(r.x + 12, r.y + r.h / 2, 6, i % 3 == 1 ? C_OK : i % 3 == 2 ? C_AMBER : C_CORAL);
    ui::gtextClamp(got ? ACH_NAME[i] : "???", r.x + (got ? 22 : r.w / 2), ui::capMid(&VT18, r.y + r.h / 2),
                   &VT18, got ? C_TEXT : C_IDLE, C_BG, got ? L_BASELINE : C_BASELINE,
                   r.w - (got ? 24 : 8));
  }
  paintAchDesc();
}

static uint32_t g_confirm = 0; // "Recomeçar" asks once more until then
static void setRow(int i, ui::Rect &r) { r = {4, 36 + i * 48, W() - 8, 44}; }
static void paintSet(uint32_t now) {
  TFT_eSPI &t = ui::tft();
  t.fillScreen(C_BG);
  drawHeader("< Ajustes", "");
  static const char *const NAME[3] = {"Som", "Aviso nos Agentes", "Hora de dormir"};
  static const char *const SUB[3] = {"buzzer no IO26 (SPEAK)", "ponto e balão quando precisa",
                                     "ele pede pra apagar a luz"};
  for (int i = 0; i < 3; i++) {
    ui::Rect r;
    setRow(i, r);
    ui::gtext(NAME[i], r.x + 8, r.y + 17, &VT20, C_TEXT, C_BG, L_BASELINE);
    ui::gtextClamp(SUB[i], r.x + 8, r.y + 37, &VT18, C_MUTED, C_BG, L_BASELINE, r.w - 120);
    if (i < 2) {
      bool on = i == 0 ? pet.sound : pet.notify;
      int tx = r.x + r.w - 44, ty = r.y + 14;
      t.fillRoundRect(tx, ty, 36, 18, 9, on ? C_CORAL : C_TRACK);
      t.fillCircle(on ? tx + 27 : tx + 9, ty + 9, 6, C_TEXT);
    } else {
      int from, to;
      petBedtime(pet.bedtime, from, to);
      char v[16];
      if (from < 0)
        snprintf(v, sizeof v, "desligado");
      else
        snprintf(v, sizeof v, "%02d:00-%02d:00", from, to);
      ui::gtext(v, r.x + r.w - 8, r.y + 27, &VT20, C_CORAL, C_BG, R_BASELINE);
    }
  }
  ui::Rect b[1];
  bottomRow(1, b);
  bool ask = before(now, g_confirm);
  button(b[0], ask ? "Apagar mesmo?" : "Recomeçar", C_NO, C_NO);
}

static void paintGrow() {
  TFT_eSPI &t = ui::tft();
  t.fillScreen(C_BG);
  bool adult = pet.stage == STAGE_ADULT;
  drawHeader(adult ? "Virou adulto!" : "Cresceu!", "");
  bool land = ui::landscape();
  int x = land ? 140 : 12, y = land ? 62 : render::REG_Y + render::REG_H + 30;
  ui::gtext(adult ? KIND_TXT[pet.kind & 3] : "Criança", x, y, &Silk24, C_CORAL, C_BG, L_BASELINE);
  lines(adult ? KIND_SAY[pet.kind & 3] : "já anda sozinho e\nquer brincar mais", x, y + 26, &VT20,
        C_MUTED, L_BASELINE, W() - x - 8);
  if (adult) {
    ui::gtext("podia ter sido:", x, y + 80, &VT20, C_MUTED, C_BG, L_BASELINE);
    int row = 0;
    for (int k = 1; k <= 3; k++)
      if (k != pet.kind)
        ui::gtext(KIND_TXT[k], x, y + 100 + 20 * row++, &VT20, C_TEXT, C_BG, L_BASELINE);
  }
  ui::Rect b[1];
  bottomRow(1, b);
  button(b[0], "Continuar", C_CORAL);
}

static void loopPages(uint32_t now, uint32_t sec, const PetInput &in) {
  bool back = swipeRight(in, now) || (in.tap && in.y < HEAD_H);
  if (g_view == V_INFO) {
    if (!g_shown)
      paintInfo(sec);
    g_shown = true;
    ui::Rect r[2];
    infoRects(r);
    if (back)
      go(V_MAIN);
    else if (in.tap && inR(r[0], in.x, in.y))
      g_sel = -1, go(V_ACH);
    else if (in.tap && inR(r[1], in.x, in.y))
      go(V_SET);
  } else if (g_view == V_ACH) {
    if (!g_shown)
      paintAch();
    g_shown = true;
    if (back) {
      go(V_INFO);
      return;
    }
    for (int i = 0; in.tap && i < PET_ACH; i++) {
      ui::Rect r;
      achCell(i, r);
      if (inR(r, in.x, in.y) && i != g_sel) {
        g_sel = i;
        g_shown = false; // the rims and the text below
      }
    }
  } else if (g_view == V_SET) {
    static bool asked = false;
    if (!g_shown)
      paintSet(now);
    g_shown = true;
    if (asked && !before(now, g_confirm)) { // the confirmation lapsed
      asked = false;
      g_shown = false;
    }
    if (back) {
      go(V_INFO);
      return;
    }
    if (!in.tap)
      return;
    ui::Rect r, b[1];
    bottomRow(1, b);
    for (int i = 0; i < 3; i++) {
      setRow(i, r);
      if (!inR(r, in.x, in.y))
        continue;
      if (i == 0)
        pet.sound = !pet.sound;
      else if (i == 1)
        pet.notify = !pet.notify;
      else
        pet.bedtime = (pet.bedtime + 1) % PET_BEDTIMES;
      g_shown = false;
    }
    if (inR(b[0], in.x, in.y)) {
      if (asked) {
        asked = false;
        g_confirm = 0;
        petReset(sec);
        go(V_MAIN);
      } else {
        asked = true;
        g_confirm = now + 5000;
        g_shown = false;
      }
    }
  } else { // V_GROW
    if (!g_shown)
      paintGrow();
    g_shown = true;
    ui::Rect b[1];
    bottomRow(1, b);
    if (in.tap && inR(b[0], in.x, in.y)) {
      pet.grew = 0;
      go(V_MAIN);
    }
  }
}

void petOpen() {
  g_view = pet.grew ? V_GROW : V_MAIN;
  g_shown = false;
}

bool petLoop(uint32_t now, uint32_t sec, int hour, const PetInput &in, bool full) {
  g_hour = hour;
  if (full)
    g_shown = false;
  if (pet.grew && g_view == V_MAIN)
    go(V_GROW);
  bool close = false;
  View was = g_view;
  switch (g_view) {
  case V_MAIN: loopMain(now, sec, in, close); break;
  case V_FEED: case V_PLAY: loopChooser(now, sec, in); break;
  case V_GUESS: loopGuess(now, in); break;
  case V_BUGS: loopBugs(now, in); break;
  default: loopPages(now, sec, in); break;
  }
  if (close)
    return false;
  if (g_view != was)
    return true; // the new page paints on the next pass
  if (regView(g_view) && g_shown) { // Clawd beside the page, in the mood's clip
    const char *clip = before(now, g_clipUntil) ? g_clip
                       : g_view == V_FEED       ? "heart"
                       : g_view == V_GROW       ? "celebrate"
                                                : restClip(sec);
    render::character.setState(clip);
    render::character.update();
  }
  return true;
}

} // namespace screens
