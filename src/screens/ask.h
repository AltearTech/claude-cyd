#pragma once
#include <stdint.h>

namespace screens {

// A notice of what Claude is asking: the tool it wants permission for, or an
// AskUserQuestion with its options, or a tool that has run too long
// (askStuck). The answer is given in Claude; "Entendi" (termBtn, the whole
// bar) closes it.
void renderAsk();

// AskUserQuestion: a question that doesn't fit above its options first shows
// whole on a page of its own (Entendi / Opções). Takes the taps that turn
// those pages and returns true for them; false = the caller handles the tap.
bool askPageTap(int x, int y);

// Claude's last answer (the "reply" envelope), from the your-turn screen:
// paged by a tap on the text; replyTap returns false for Voltar (termBtn,
// the caller closes it).
void renderReply();
bool replyTap(int x, int y);

} // namespace screens
