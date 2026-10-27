#pragma once
// UI fonts: pixel fonts (Latin-1, 0x20..0xFF, so the pt-BR screens show
// accents) at the sizes where their pixel grid lands on whole screen pixels --
// anything else draws uneven strokes in 1 bit. Regenerate with
// tools/gen_fonts.py --px (Silkscreen also --caps: it draws every letter as a
// capital, like the "WORKING" label it is used for).
#include <TFT_eSPI.h>
#include "fonts/Silk16.h" // labels, buttons: Silkscreen 2x (cap 10 px, 12 px/letter)
#include "fonts/Silk24.h" // big labels: Silkscreen 3x
#include "fonts/VT25.h"   // text and small figures: VT323 1x (cap 14 px, 10 px/letter)
#include "fonts/VT20.h"   // long questions: VT323 at 20 (cap 11 px, 8 px/letter; a bit uneven)
#include "fonts/VT18.h"   // longest questions: VT323 at 18 (cap 10 px, 7 px/letter)
#include "fonts/VT50.h"   // big figures: VT323 2x
