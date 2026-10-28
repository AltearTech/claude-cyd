#pragma once
#include <TFT_eSPI.h>
#include <stdint.h>

// Palette (RGB565), "black + Claude orange": a black page, near-black cards
// with a dark rim, and the Claude orange only on what is live (a working
// agent, the state label, the main button, the gauges). Coral = Anthropic's
// accent (#D97757) warmed to match the on-screen Clawd art (render::tintColor
// R x1.06, B x0.85), so the UI orange and the character read as one color.
#define C_CORAL 0xE3A8 // #E67541
#define C_TEXT 0xF7BE  // #F5F5F5
#define C_MUTED 0x9CD3 // #9A9A9A secondary text (7.4:1 on black)
#define C_DIM 0x6B4D   // #6B6B6B hints that may fade (never essential text)
#define C_IDLE 0x4A49  // #4A4A4A an idle agent's mascot
#define C_NAME_IDLE 0xBDF7 // #BDBDBD an idle agent's name
#define C_BG 0x0000    // page
// cards are black too: on this TN panel near-black greys turn light lilac seen
// from below, while true black stays black at any angle
#define C_CARD 0x0000
#define C_EDGE 0x2965  // #2E2E2E card rim
#define C_LINE 0x18E3  // #1F1F1F dividers; Clawd's shadow
#define C_TRACK 0x2124 // #262626 a gauge's empty track
#define C_BTN 0x632C   // #666666 secondary button rim (3.7:1 on black)
#define C_NO 0xFB4D    // #FF6B6B deny / power off (outline + text)
#define C_AMBER 0xFDA8 // #FFB547 needs you / a limit getting close
#define C_OK 0x7ED1    // #7BD88F linked / done
// one colour per agent (a project), never amber ("your turn") or red (error):
// coral, blue, violet, lime, teal, pink (the hook's "pj" colour index)
#define AGENT_COLORS 6
static const uint16_t AGENT_COL[AGENT_COLORS] = {0xE3A8, 0x5D5F, 0xAC5F,
                                                 0xB70B, 0x3697, 0xFBF6};
