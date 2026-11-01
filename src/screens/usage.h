#pragma once
#include "ui/widgets.h"

namespace screens {

// Claude plan usage (what /usage shows) as gauges: the 5-hour session big on
// top, the week and its Fable share below, each with its renewal countdown.
// Opened by "Métricas" on the agents page (or swiping left past the
// Tendências page); the bottom bar or a rightward swipe goes back. full=true
// repaints the page; false only the gauges and texts (flicker-free, for new
// numbers and the countdowns).
void renderUsage(bool full);
// Tendências (a left swipe on a project's screen): tokens per day for the
// last 14 days, today in orange, with the 7-day total, the average and today.
// The header goes back (it is usageBackBtn while shown); a left swipe moves
// on to renderMap.
void renderTrends();
// Atividade (a left swipe on Tendências): the last five weeks of the history
// ring as a grid -- a square per day, darker orange for more tokens -- with
// the tokens, active days and the busiest day. The header goes back; a left
// swipe moves on to renderUsage.
void renderMap();
extern ui::Rect usageBackBtn;

} // namespace screens
