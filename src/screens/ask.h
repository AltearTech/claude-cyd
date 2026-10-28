#pragma once
#include <stdint.h>

namespace screens {

// "Allow this tool?" — shown when a synchronous PermissionRequest hook is
// waiting on the device. A tap approves/denies just this one pending call.
void renderAsk();

// While an approval is up: steps its countdown bar (`elapsed` of `total` ms)
// and the seconds beside it, repainting only what changed.
void tickAsk(uint32_t elapsed, uint32_t total);

// AskUserQuestion: a question that doesn't fit above its options first shows
// whole on a page of its own (Terminal / Responder). Takes the taps that turn
// those pages and returns true for them; false = the caller handles the tap.
bool askPageTap(int x, int y);

} // namespace screens
