#pragma once

// Start-up loading screen (BIOS style), drawn by the PS2 GS backend. PS2_LOAD(percent, label) updates it; it does nothing
// on other platforms and after the title screen has finished loading for the first time.
#ifdef __PS2__
void Ps2LoadScreen(int percent, const char *label);
void Ps2LoadScreenOverlay(); // re-arm the bar for a stage/menu load and draw it over the game's loading image
#define PS2_LOAD(p, l) Ps2LoadScreen((p), (l))
#define PS2_LOAD_OVERLAY() Ps2LoadScreenOverlay()
#else
#define PS2_LOAD(p, l) ((void)0)
#define PS2_LOAD_OVERLAY() ((void)0)
#endif
