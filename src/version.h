#pragma once
// The firmware's version, sent in every "info" message and shown in
// Estatísticas. The PC companion (tools/buddy_tray.py) compares it with the
// images it carries (buddy_firmware/manifest.json, written from this line by
// the PC installer) and offers to update an older board. Bump it with every
// release that boards should get.
#define FW_VERSION "1.6.0" // 1.6.0: agent colours, Subagentes and Execuções screens, project home fixes; 1.5.1: the screen upside down too (rot 3 / 2, touch mirrored); 1.5.0: the board on the internet (remote link, updates over it; new partition table: cable once); 1.4.1: screens as in the mockup (Clawd top left, icons); 1.4.0: new look (segmented gauges, Tendências); 1.3.1: no PC user folder in the image; 1.3.0: updates over WiFi
