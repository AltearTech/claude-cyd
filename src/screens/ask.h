#pragma once
#include <stdint.h>

namespace screens {

// A notice of what Claude is asking: the tool it wants permission for, or an
// AskUserQuestion with its options. The answer is given in Claude; "Entendi"
// (termBtn, the whole bar) closes it.
void renderAsk();

// AskUserQuestion: a question that doesn't fit above its options first shows
// whole on a page of its own (Entendi / Opções). Takes the taps that turn
// those pages and returns true for them; false = the caller handles the tap.
bool askPageTap(int x, int y);

} // namespace screens
