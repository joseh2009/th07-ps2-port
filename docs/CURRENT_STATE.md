# PS2 port: current state (v34)

🇬🇧 English · 🇧🇷 [Português](pt-BR/ESTADO_ATUAL.md)

What works, what was measured and what is open. Measurements come from photos of the R3 panel on a real PS2. The full table of
`TH07_PS2_*` options is in [../README-PS2.md](../README-PS2.md).

## What v34 has

- 30 fps presentation (`TH07_PS2_FRAMESKIP=1`; the logic still runs 60 ticks per second).
- Developer menu on L3 (`TH07_PS2_DEVMENU`): stage selector, god mode, lives, bombs and power. For testing only.
- R3 diagnostic panel (*profile* builds): page 1/3 video and system, 2/3 audio and music, 3/3 loading and boot.
- Audio mixed in its own thread above the main thread priority; music read by a read-ahead thread.
- Short boot: the monitor refresh probe (`CheckVSync`, written for PCs) is skipped.
- Bullet update no longer walks the 96 bomb clear boxes when none is active.
- No loading bar (`TH07_PS2_LOAD_SCREEN` brings it back).

## Plain and profile

- **plain**: the one to play. Has the L3 menu.
- **profile**: the same plus the R3 measurement pages and per-function counters. The panel costs about 5 to 6 ms per frame, so
  measure the real FPS on plain.

## Measurements (R3 panel)

| Subject | Before | After | Note |
|---|---|---|---|
| Boot | 101 s until registration (88 s in the vsync probe) | about ten seconds (estimate) | The user confirmed loading "takes almost nothing" |
| `BulletManager::OnUpdate` | 10.7 ms | 1.6 to 2.1 ms | Different scenes, but the gap is too large to be the scene |
| FPS in a bullet scene (cherry blossom stage) | 40 | 56 | R3 panel open in both |
| GS in a spellcard | | 20 to 25 ms | Becomes the bottleneck: the CPU waits for the GS |

## Cause of the visual bug in v29 to v31

When the vsync probe failed it left `vsyncDisabled = TRUE` ("forced 60 frame mode"), and `GameWindow::Render` then paces the game
with its own 60 Hz timer. Skipping the probe without that value switched the game to the other pacing path and garbled the picture.
v32 sets the value directly.

## Options tried and dropped

- `TH07_PS2_GS_PIPELINE`: the EE builds the next frame while the GS draws the current one. On the console the title screen came up
  without the logo and the menu text. Probably a texture rewritten every frame and read before the GS finished. Do not use.
- `TH07_PS2_NEAREST_FILTER`: the photo was of a different scene, so there was nothing to compare. Dropped.
- Loading bar over the game's own image: two different images in the two buffers caused flicker and garbage.

## Open

- Slowdown in heavy spellcards (GS at 20 to 25 ms). Ideas not implemented, in order: draw in pieces so the EE and GS overlap, with
  texture protection; smarter bullet culling (decorative effects first, then bullets far from the player, driven by GS time).
- An independent review of the whole set of changes.
- Title and menu still cost about 18 ms of drawing per frame (part of it is the R3 panel).

## Data rule

`th07.dat` and the other game data never go to GitHub. `.gitignore` blocks `*.dat` and `msgothic.ttc`.
