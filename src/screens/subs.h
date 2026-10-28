#pragma once
#include "ui/widgets.h"

namespace screens {

// Subagentes: a project's sessions (oldest first), each followed by its
// subagents, as tiles like the agents page; colour = the project's, lighter
// for its 2nd / 3rd session (demand), whose number sits in each tile's corner.
// Data: the "subs" envelope, which the bridge sends after a {"t":"view"}
// message names the project (main.cpp sends it).
void renderSubs(const String &proj, bool full);
void animateSubs(uint32_t now);
int subsTileAt(int x, int y); // index into AppState::subs, or -1
extern ui::Rect subsPanelBtn; // "Painel": the project's home

// Execuções: one tile's latest tool calls (running now / ok / error, ages),
// the task, its state and counts. `idx` into AppState::subs.
void renderRuns(int idx, bool full);
void animateRuns(int idx, uint32_t now);
extern ui::Rect runsOpenBtn; // "Abrir no PC": the session in the Claude app

// a tile's identity across "subs" updates (the list shifts as subagents end);
// subsFind gives its index now, or -1 once it is gone
String subsKey(int idx);
int subsFind(const String &key);

} // namespace screens
