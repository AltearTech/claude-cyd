#pragma once
#include <Arduino.h>
#include "hal/display.h" // pulls in TFT_eSPI (GFX free fonts come with LOAD_GFXFF)
#include "fonts.h"       // the Latin-1 *pt8b fonts the UI draws with

namespace ui {

// Bind the UI helpers to the display once at boot, before any draw call.
void begin(hal::Display &disp);
TFT_eSPI &tft();
// The panel's orientation, picked at boot from NVS "rot" (the PC sets it):
// 320 x 240 lying down, 240 x 320 standing. Every layout asks this.
inline bool landscape() { return tft().width() > tft().height(); }

// Draw a string with a GFX free font. Always transparent: `bg` only names the
// colour already under the text (TFT_eSPI's opaque mode paints a band the
// height of the font's tallest glyph + deepest descender behind the text,
// which clipped the lines and pictures next to it). To replace a text in
// place use blitText, which repaints its cell first.
void gtext(const char *s, int x, int y, const GFXfont *f, uint16_t fg,
           uint16_t bg, uint8_t datum);

// Pixel width of a string in a GFX font (selects the font as a side effect).
int textW(const char *s, const GFXfont *f);

// The baseline that centres a font's capitals on y, for L_/C_/R_BASELINE.
// Text is placed by baseline everywhere: TFT_eSPI's TL/MC datums measure from
// the font's tallest glyph -- an accented capital in these Latin-1 fonts -- so
// they put text 6..16 px lower than its capitals suggest.
int capMid(const GFXfont *f, int y);

// The first of `fonts` (largest first) in which s fits maxW px; the last one
// if none does (the caller still clamps, so it can only end in "...").
const GFXfont *fitFont(const char *s, int maxW, const GFXfont *const *fonts,
                       int n);

// Like gtext, but truncates with a trailing ellipsis so it never exceeds maxW.
void gtextClamp(const char *s, int x, int y, const GFXfont *f, uint16_t fg,
                uint16_t bg, uint8_t datum, int maxW);

// Canvas-explicit variants of gtext/gtextClamp: draw on `c` (the screen or an
// off-screen sprite -- TFT_eSprite inherits TFT_eSPI so both fit). Text width
// for clamping is still measured on the real display's font engine.
void gtextC(TFT_eSPI &c, const char *s, int x, int y, const GFXfont *f,
            uint16_t fg, uint16_t bg, uint8_t datum);
void gtextClampC(TFT_eSPI &c, const char *s, int x, int y, const GFXfont *f,
                 uint16_t fg, uint16_t bg, uint8_t datum, int maxW);

// Flicker-free text update. The CYD has no double buffer, so the usual on-screen
// fillRect(bg)+drawString briefly shows the cleared cell between erase and redraw
// -- that blank frame is the "一闪一闪" flicker. Here we render the cell into an
// off-screen sprite (RAM) and blit it in ONE pass, so old text swaps to new with
// no blank in between. (rx,ry,w,h) = the on-screen cell to repaint; the string is
// positioned by `datum` at absolute (tx,ty) and clamped with an ellipsis to maxW.
void blitText(int rx, int ry, int w, int h, const char *s, int tx, int ty,
              const GFXfont *f, uint16_t fg, uint16_t bg, uint8_t datum,
              int maxW);

// Compact token count: 1.2M / 123k / 45 (bare number; the cell label gives units).
void fmtTok(long long t, char *out, size_t n);

void fmtDur(uint32_t ms, char *out, size_t n);

} // namespace ui
