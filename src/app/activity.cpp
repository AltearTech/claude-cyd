#include "activity.h"
#include "ui/theme.h"

namespace app {

// state-label words, drawn in capitals (Silkscreen) like a "WORKING" sign
const char *WHIMSY[] = {
    "Zumbindo",   "Ponderando", "Fermentando", "Mexendo",
    "Matutando",  "Cogitando",  "Conjurando",  "Coando",
    "Fervilhando", "Marinando", "Remoendo",    "Vibrando",
    "Triturando", "Cozinhando", "Girando",     "Forjando",
    "Chocando",   "Divagando",  "Processando", "Ajustando"};
const int N_WHIMSY = sizeof(WHIMSY) / sizeof(WHIMSY[0]);

const char *IDLE_MSGS[] = {"Pronto pra você", "Tudo em dia",
                           "A postos", "Ao seu dispor",
                           "Ocioso"};
const int N_IDLE = sizeof(IDLE_MSGS) / sizeof(IDLE_MSGS[0]);

int intensityTier(int burst, int agents) {
  if (burst >= 8 || agents >= 2) return 2;
  if (burst >= 3 || agents >= 1) return 1;
  return 0;
}

// Every "working" state: the generic busy carousel plus the tool-aware
// activities the hook sends as "act" (tools/buddy_hook.py TOOL_ACT) and the
// PreCompact fx. Each has clips in the GIF pack's manifest.
bool isWork(const char *st) {
  static const char *W[] = {"busy",     "typing",    "building", "thinking",
                            "reading",  "searching", "planning", "tooling",
                            "juggling", "sweeping"};
  for (auto w : W)
    if (!strcmp(st, w)) return true;
  return false;
}

// Tuned per clip: tools that legitimately run long (Bash builds/tests,
// subagents, web fetches) get a roomy window; quick edits/reads
// recover fast. A genuinely long tool that crosses its window just shows idle
// until its PostToolUse lands — a minor cosmetic cost in exchange for never
// being permanently stuck on a WORKING screen.
uint32_t actTimeout(const char *st) {
  if (!strcmp(st, "juggling")) return 600000UL; // subagents (Task) run longest
  if (!strcmp(st, "building")) return 360000UL; // Bash: builds/installs/tests
  if (!strcmp(st, "thinking")) return 180000UL; // deep reasoning
  if (!strcmp(st, "searching") || !strcmp(st, "tooling"))
    return 180000UL; // web fetches / MCP servers can be slow
  if (!strcmp(st, "typing") || !strcmp(st, "reading") ||
      !strcmp(st, "planning"))
    return 90000UL; // edits/reads/todo updates are quick; recover promptly
  return 180000UL;  // generic busy / carousel / unknown
}

const char *actVerb(const char *st) {
  if (!strcmp(st, "typing")) return "Editando";
  if (!strcmp(st, "building")) return "Executando";
  if (!strcmp(st, "thinking")) return "Pensando";
  if (!strcmp(st, "reading")) return "Lendo";
  if (!strcmp(st, "searching")) return "Buscando";
  if (!strcmp(st, "planning")) return "Planejando";
  if (!strcmp(st, "tooling")) return "Ferramentas";
  if (!strcmp(st, "juggling")) return "Delegando";
  if (!strcmp(st, "sweeping")) return "Compactando"; // PreCompact fx
  return "Trabalhando";
}

uint16_t stateColor(const char *st) {
  if (isWork(st)) return C_CORAL;                // orange (working)
  if (!strcmp(st, "dizzy")) return 0xA81F;       // purple
  if (!strcmp(st, "attention") || !strcmp(st, "notification")) return C_AMBER; // your turn
  if (!strcmp(st, "error")) return C_NO;
  if (!strcmp(st, "celebrate")) return C_CORAL;
  if (!strcmp(st, "heart")) return 0xFB56;        // pink
  if (!strcmp(st, "idle")) return C_TEXT;        // connected, ready
  return C_MUTED;                                // asleep (C_DIM is for hints only)
}

const char *stateLabel(const char *st) {
  if (isWork(st)) return "TRABALHANDO";
  if (!strcmp(st, "dizzy")) return "TONTO";
  if (!strcmp(st, "attention") || !strcmp(st, "notification")) return "SUA VEZ";
  if (!strcmp(st, "error")) return "OPS";
  if (!strcmp(st, "celebrate")) return "FEITO!";
  if (!strcmp(st, "heart")) return "OLÁ";
  if (!strcmp(st, "idle")) return "PRONTO";
  return "DORMINDO";
}

} // namespace app
