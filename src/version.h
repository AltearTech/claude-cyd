#pragma once
// The firmware's version, sent in every "info" message and shown in
// Estatísticas. The PC companion (tools/buddy_tray.py) compares it with the
// images it carries (buddy_firmware/manifest.json, written from this line by
// the PC installer) and offers to update an older board. Bump it with every
// release that boards should get.
#define FW_VERSION "1.9.0" // 1.9.0: Claudinho, the virtual pet (Claudinho on the agents page: care, two games, achievements, biscuits from commits, a bubble on the agents page, optional buzzer); 1.8.0: Claude's last answer to read on the your-turn screen, a notice for a tool running 10+ min, reactions to tests / push / commit, Atividade (5-week grid), the clock on the empty agents page, the cell read on IO35 (batt 3) and a low-battery economy; 1.7.0: a dumb charger on IO35 reads as charging (batt 2, the battery fills), questions and permissions as a notice (answered in Claude), WiFi set up on the screen (list + keyboard); 1.6.0: agent colours, Subagentes and Execuções screens, project home fixes; 1.5.1: the screen upside down too (rot 3 / 2, touch mirrored); 1.5.0: the board on the internet (remote link, updates over it; new partition table: cable once); 1.4.1: screens as in the mockup (Clawd top left, icons); 1.4.0: new look (segmented gauges, Tendências); 1.3.1: no PC user folder in the image; 1.3.0: updates over WiFi
