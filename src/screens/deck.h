#pragma once
#include "ui/widgets.h"

namespace screens {

// Agents page, Stream Deck style: one tile per project with live Claude
// sessions (a mascot in the project's own colour, name, sessions + activity),
// six per page. It is the start screen; a tile opens home showing only that
// project (its status pill or a right swipe on the stats card comes back),
// the bottom bar opens the plan usage gauges and, past six projects, the next
// page.
constexpr int DECK_PER_PAGE = 6;
int deckPages(); // >= 1
// full=true repaints the whole page; false only the tiles + page counter
// (data refresh, flicker-free)
void renderDeck(int page, bool full);
// call every loop while the deck is up: steps the working tiles' animation
void animateDeck(int page, uint32_t now);
// the project index under a screen point on this page, or -1
int deckTileAt(int page, int x, int y);
extern ui::Rect deckHomeBtn, deckNextBtn;

} // namespace screens
