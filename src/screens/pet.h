#pragma once
#include <stdint.h>

namespace screens {

// A touch as the pet screens read it: tap = the contact began this pass,
// released = it ended this pass; (x, y) where it is (or last was), (px, py)
// where it began, pressMs its start (millis).
struct PetInput {
  bool tap, released;
  int x, y, px, py;
  uint32_t pressMs;
};

// Claudinho, the virtual pet (app/pet.h has its rules): the "Claudinho"
// button of the agents page opens it. Its own pages -- the pet, Comer,
// Brincar and the two games, Ficha, Conquistas, Ajustes, Cresceu! -- go back
// one level with the header's left half or a rightward swipe.
void petOpen();
// One pass while open (sec = the pet's clock, hour = local hour or -1;
// full = repaint everything). false once it closed, back to the agents page.
bool petLoop(uint32_t now, uint32_t sec, int hour, const PetInput &in, bool full);
// Every pass, open or not: ages the pet, plays the buzzer. true when the
// agents page's bubble changed (it repaints).
bool petService(uint32_t now, uint32_t sec, int hour);
// A balloon over the pet (msg = app::PetMsg), e.g. for Claude's events.
void petSay(uint8_t msg, uint32_t now);
// The agents page's bubble: what he needs ("fome!", "pausa?"), or null --
// also null when the Ajustes turned the notice off.
const char *petAlertWord();

} // namespace screens
