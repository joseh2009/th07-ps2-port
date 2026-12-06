#pragma once

// Start-up loading bar (BIOS style), drawn by the PS2 GS backend. It is OFF by default: with the start-up probe gone the
// boot takes a few seconds and the bar was not needed. Build with TH07_PS2_LOAD_SCREEN to get it back.
#if !defined(TH07_PS2_LOAD_SCREEN) && !defined(TH07_PS2_NO_LOAD_SCREEN)
#define TH07_PS2_NO_LOAD_SCREEN
#endif

#if defined(__PS2__) && !defined(TH07_PS2_NO_LOAD_SCREEN)
void Ps2LoadScreen(int percent, const char *label);
void Ps2LoadScreenOverlay();
#define PS2_LOAD(p, l) Ps2LoadScreen((p), (l))
#define PS2_LOAD_OVERLAY() Ps2LoadScreenOverlay()
#else
#define PS2_LOAD(p, l) ((void)0)
#define PS2_LOAD_OVERLAY() ((void)0)
#endif
