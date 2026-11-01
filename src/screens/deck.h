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
extern ui::Rect deckHomeBtn, deckPetBtn, deckNextBtn; // Métricas, Claudinho, Próx

// What a tile shows: a project on the agents page, or a session / subagent on
// the subagents screen (screens/subs.cpp), drawn the same way.
struct TileView {
  String name, act;
  uint16_t col = C_CORAL, dim = C_IDLE; // its colour, and dimmed for idle
  bool working = false, waiting = false;
  uint8_t mini = 0, more = 0; // small Clawds beside it (2 at most), "+N" past them
  String corner;              // top right: "×2" sessions in grey, or...
  bool chip = false;          // ... the demand's number on its colour
};
// Paints tiles 0..n-1 of the grid (empty slots past n); shownSig[DECK_PER_PAGE]
// remembers what each slot shows, so only changed tiles repaint ("-" = all).
void paintTiles(const TileView *v, int n, String *shownSig);
void animateTiles(const TileView *v, int n, uint32_t now); // working: Clawd hops
int tileAt(int n, int x, int y); // the tile index under a screen point, or -1

// No agent listed: the clock under the sleeping Clawd follows the minute
// (call every pass while the page shows).
void tickDeckClock();

} // namespace screens
