#pragma once
#include "ui/widgets.h"

namespace screens {

// Claude plan usage (what /usage shows) as gauges: the 5-hour session big on
// top, the week and its Fable share below, each with its renewal countdown.
// Opened by "Métricas" on the agents page (or swiping left past a project's
// Tendências card); the bottom bar or a rightward swipe goes back. full=true repaints the page; false only the
// gauges and texts (flicker-free, for new numbers and the countdowns).
void renderUsage(bool full);
extern ui::Rect usageBackBtn;

} // namespace screens
