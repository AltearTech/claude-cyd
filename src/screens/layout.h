#pragma once
#include <TFT_eSPI.h>
#include "render/character.h"
#include "ui/widgets.h"

namespace screens {

// Every screen's header: a Silkscreen title on the left, a grey note on the
// right, a divider under them; content starts at CONTENT_Y.
constexpr int HEAD_H = 30, CONTENT_Y = 36;

// Shared tap-target layout, computed once from the panel size at boot: the
// ask notice's bottom bar, the Settings rows, and the "Entendi" button on the
// your-turn screen. All at least 40 px tall.
// The ask notice: up to 4 options to read (a 2 x 2 grid lying down, stacked
// standing) over the Entendi bar (termBtn, the whole bar alone; a long
// question's own page splits it with Opções, okBtn)
extern ui::Rect optBtns[4], termBtn, okBtn;
extern ui::Rect ackBtn; // "Entendi" on the your-turn screen (dismisses -> idle)
extern ui::Rect replyBtn; // "Resposta" beside it when Claude's answer came (w 0: none)
// Settings, by action: Power off / Stats / Quiet / Brightness / Recalibrate /
// Close (lying down, 2 x 3: Quiet | Brightness, Stats | Recalibrate,
// Power off | Close; standing, one column: Quiet, Brightness, Stats,
// Recalibrate, Power off, Close)
extern ui::Rect setBtns[6];

void computeButtons(TFT_eSPI &t);

// The header band (see HEAD_H): title in orange (or titleCol), `note` on the
// right.
void drawHeader(const char *title, const char *note, uint16_t noteCol = C_MUTED,
                uint16_t titleCol = C_CORAL);

} // namespace screens
