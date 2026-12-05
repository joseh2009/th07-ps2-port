#pragma once

// Start-up loading screen (BIOS style), drawn by the PS2 GS backend. PS2_LOAD(percent, label) updates it; it does nothing
// on other platforms and after the title screen has finished loading for the first time.
#ifdef __PS2__
void Ps2LoadScreen(int percent, const char *label);
#define PS2_LOAD(p, l) Ps2LoadScreen((p), (l))
#else
#define PS2_LOAD(p, l) ((void)0)
#endif
