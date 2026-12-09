# Touhou 7 (Perfect Cherry Blossom) — PlayStation 2 port (experimental)

A PlayStation 2 build of the portable `th07` decompilation, using ps2dev / ps2sdk / gsKit.
Tested by photographing the TV of a real PS2 (the user's console) and the R3 diagnostic panel; **not every option has been
run on a console** (the table below says which). Expect bugs. Current state, measurements and history:
[docs/CURRENT_STATE.md](docs/CURRENT_STATE.md) (English), [docs/pt-BR/ESTADO_ATUAL.md](docs/pt-BR/ESTADO_ATUAL.md) (Portuguese).

## Credits / licence

This is a derivative work. All game logic comes from the people who did the real work:

* [some100/th07](https://github.com/some100/th07) (`portable` branch) – the SDL2 portable decompilation this port is built on (CC0).
* [N0zoM1z0/th07](https://github.com/N0zoM1z0/th07) – the th07 decompilation project.
* [GensokyoClub/th06](https://github.com/GensokyoClub/th06) and [GensokyoClub/th08](https://github.com/GensokyoClub/th08) – the th06/th08 decompilations that th07's structure and naming derive from.
* Touhou Project / 東方妖々夢 are by ZUN (Team Shanghai Alice). This repository contains **no game data**.
* [sammwyy/th06-ps2](https://github.com/sammwyy/th06-ps2) and [makmal0962/th06-ps2](https://github.com/makmal0962/th06-ps2) – th06 PS2 ports; the native libpad input and the audsrv audio set-up follow their approach.
* PS2 toolchain: [ps2dev](https://github.com/ps2dev), ps2sdk, gsKit, ps2sdk-ports (SDL2, SDL2_ttf, SDL2_image).

Files added for the PS2: `src/graphics/PS2GS.*` (GS backend), `src/ps2audio.*` (SDL2 based replacement for the
miniaudio subset the game uses), `Makefile.ps2`, this file. Small `#ifdef __PS2__` changes elsewhere.

## Building

    export PS2DEV=/usr/local/ps2dev PS2SDK=$PS2DEV/ps2sdk GSKIT=$PS2DEV/gsKit
    export PATH=$PATH:$PS2DEV/bin:$PS2DEV/ee/bin:$PS2DEV/iop/bin:$PS2DEV/dvp/bin:$PS2SDK/bin
    make -f Makefile.ps2            # th07.elf        (CT32=1 for a 32 bit frame buffer)

## Running

Put `th07.elf` next to **your own legitimate copy** of the game data and start it (host:, USB, mass: ...):

* `th07.dat`, `thbgm.dat` (and the `.cfg`/`.dat` files the game creates)
* `msgothic.ttc` – required for text (MS Gothic, or any Japanese TTF renamed to this name)

Progress is printed to the EE console (`th07 PS2: ...`, `LOG:`, `FATAL:`). The screen flashes dark blue for 1.5 s on
start: if you see that and then black, the GS backend works and the problem is data files / paths (see the log).
Controls: standard pad. Defaults: Cross = shoot/confirm, Circle = bomb/back, L1 = focus, R1 = skip dialogue, Select = pause/back,
Start = Enter. They can be changed in the game's own **Options > Key Config** screen: put the cursor on an action, press **Cross** (the icon goes blank), then press the
pad button you want (the row shows the sprite of the assigned button instead of a number; a button already in use is swapped).
The d-pad and the left stick always move and cannot be assigned; the direction rows show them (d-pad icon, then stick icon). The layout is saved in the config file. The button sprites are embedded in the ELF
(`tools/make_pad_legend.py` builds `src/Ps2PadLegend.inc` from a sheet).

## Known limitations

* Fog is not implemented (distant stage geometry is not faded).
* `ReadPixels` (replay thumbnails / screenshots) returns black.
* Colour op ADD and REPLACE are approximated; separate alpha/colour ops only partially.
* MIDI output and 16 bit colour options are not available.
* Audio is mixed and sent by its own thread above the main thread priority; BGM is streamed from `thbgm.dat` by a
  read-ahead thread (non-blocking reads, silence instead of ending the sound if the disk is late).
* Memory (32 MB) and VRAM (4 MB, textures are swapped by gsKit's texture manager) are tight.

## Recommended builds

Always run `clean` first, and do **not** use `TECHDEMO=1` for a build with the menu (it boots into the demo).

    # plain: what to play
    make -f Makefile.ps2 clean && make -f Makefile.ps2 -j8 DEFS="TH07_PS2_FRAMESKIP=1 TH07_PS2_DEVMENU"
    # profile: the same plus the R3 diagnostic pages (R3 steps through 3 pages, then off)
    make -f Makefile.ps2 clean && make -f Makefile.ps2 -j8 DEFS="TH07_PS2_FRAMESKIP=1 TH07_PS2_DEVMENU TH07_PS2_AUDIO_PROFILE"

`TH07_PS2_FRAMESKIP=1` is the 30 fps presentation (the logic still runs 60 ticks a second); `TH07_PS2_DEVMENU` is the L3 developer
menu (stage selector, god mode, ...). Forgetting either one gives a different build: without them the game runs at 60 fps
presentation and has no L3 menu.

## Build options

- `CT32=1`: 32 bit frame buffer (more VRAM use, no 16 bit dithering).
- `TH07_PS2_VERBOSE` (on by default in `Makefile.ps2`): also prints every log line to the EE console (`printf` +
  flush). This is slow on real hardware; remove the line from `Makefile.ps2` for release builds. The on-screen exit
  log is kept either way.

## A/B builds and console checks

`DEFS` adds preprocessor symbols without editing files; always run `clean` first (no header dependencies):

    make -f Makefile.ps2 clean && make -f Makefile.ps2 -j8 TECHDEMO=1 DEFS="TH07_PS2_BLEND_FLUSH"
    sh tools/ps2_ab_build.sh            # every variant below, into ab-builds/

| Define | Default | Effect | Risk / status |
| --- | --- | --- | --- |
| `TH07_PS2_NO_VB_INIT` | off | Old behaviour: vertex buffer pointers NULL until the first reset | Brings back the demo build TLB miss; A/B only |
| `TH07_PS2_BLEND_FLUSH` | off | Submit pending sprites before blend / depth write / depth func change (as the GLES backend does) | More batches (EE and GS time); not checked on console |
| `TH07_PS2_NO_TRIVIAL_REJECT` | off | Build colour and UV for every vertex | Host test: same triangles either way |
| `TH07_PS2_NO_ENEMY_CULL`, `TH07_PS2_NO_EFFECT_CULL`, `TH07_PS2_NO_BG_CULL` | off | Draw everything the cull would skip | More GS / EE work |
| `TH07_PS2_BULLET_CULL_MARGIN=100000.0f` | 64.0f | Effectively no bullet cull | More EE work |
| `TH07_PS2_BULLET_DRAW_LIMIT=100000` | 256 | Effectively no bullet flicker | Much slower in heavy scenes |
| `TH07_PS2_BULLET_OLD_FLICKER` | off | Old bullet skipping (every 2nd bullet above the limit) | Visible blinking in dense patterns | By default the limit adapts to frame time (floor `TH07_PS2_BULLET_DRAW_LIMIT`) and only the excess bullets are skipped, spread evenly and rotating each frame. Not run on a console yet. |
| `TH07_PS2_CHECK_VSYNC` | off | Runs the PC refresh-rate probe at start-up again | Up to 1800 frames (about 88 s measured on console) | By default the probe is skipped on PS2 and the logo it drew is skipped too; the loading bar stays on screen until the menu appears. |
| `TH07_PS2_GS_PIPELINE` | off | The EE builds the next frame while the GS draws the previous one (SwapBuffers waits for the previous frame, flips and kicks the new one without waiting). Meant for heavy bullet scenes: the R3 panel showed calc 11.5 ms x2 + draw 14 ms + GS wait 14.7 ms = about 50 ms per presented frame at 30 fps, so only 40 logic ticks/s; the GS wait is the part that can overlap | **Known broken on console (v33 test): the title screen came up without the title logo and menu text.** Do not use until the cause is found. Costs one frame of latency. Textures are protected with `PS2_WAIT_FOR_GS()` before they are changed or freed, but this has not been tried on a console: look for garbled text or textures. The GS ms line in R3 then shows only the wait for the previous frame |
| `TH07_PS2_NO_BOMBBOX_SKIP` | off (the skip is on) | Turns off the bomb-box shortcut: `BulletManager::OnUpdate` checks once per update whether any of the 96 bomb clear boxes is active and, if none is, `Player::CalcBombCollision` returns 0 at once instead of walking all 96 boxes for every bullet (it was called twice per bullet: graze and hit box) | Same result by construction: the walk would find no box. Meant to cut part of the 10.7 ms `BulletManager::OnUpdate` seen on the R3 panel in heavy scenes; the gain is not measured on console yet |
| `TH07_PS2_FIXED_PAD` | off | Old fixed pad layout; Key Config does nothing | Buttons cannot be remapped | Fallback if the customisable layout misbehaves on a console |
| `TH07_PS2_NO_PAD_LEGEND` | off | Does not draw the embedded button sprites in Key Config (the numbers stay hidden, so rows look empty) | No button shown on that screen | Use if the sprites are misplaced (offset from the old digits: `TH07_PS2_ICON_DX/DY`, default 0,7) |
| `TH07_PS2_NO_LOGO` | off | Does not show the original start-up logo picture after the file check (plain skip, as in v32 to v42) | Black file-check screen goes straight to the loading time | Fallback if the logo ever shows garbled; `TH07_PS2_LOGO_MS` sets how long it is held (default 1200 ms). Not run on console yet |
| `TH07_PS2_NEAREST_FILTER` | off | Point sampling instead of bilinear for every texture | Scaled or rotated sprites and the stage background look blockier | Test build for heavy scenes where the R3 panel shows GS at 25 ms per frame while the bullet update is only 1.6 ms. Whether it helps is not known: it depends on whether the GS is limited by texture fill rate (not measured) |
| `TH07_PS2_FLUSH_AFTER_BULLETS` | off | Time bullet / item vertex work in `BulletManager::OnDraw` instead of `OnDrawPopups` | Measurement only |
| `TH07_PS2_PANEL_EVERY_FRAME` | off | Format the R3 panel text every frame (old behaviour) | Measurement only. PCSX2: `Supervisor::OnDraw` 0.73 ms with it, 0.13 ms without (one sample each) |
| `TH07_PS2_NO_QUAD_REUSE` | off | Convert all six vertices of a sprite quad (old behaviour) | Measurement only; identical packets in a host test |
| `TH07_PS2_NO_AUDIO_FAST` | off | Upsample effects with 64 bit divisions (old behaviour) | Measurement only; identical samples in a host test |
| `TH07_PS2_NO_ANM_TRIM` | off | Keep the pixels embedded in ANM files in RAM after upload (old behaviour) | Brings back the higher memory use (Stage 4 ran out of memory). The trim relies on newlib `realloc` shrinking in place and stops with a message otherwise; host test only |
| `TH07_PS2_TEST_NO_DAMAGE` | off | **Test only, changes gameplay:** the player is never hit | Replays desync; scores saved by this build are not legitimate (back up `score.dat`) |
| `TH07_PS2_NO_EXIT_TRAP` | off | Old behaviour: `abort()` / `exit()` return to the PS2 browser | By default a `CRASH:` screen with the reason and the log is shown instead; not exercised on PCSX2 or console |
| `TH07_PS2_NO_BLACK_CAPTURE` | off | Screen captures allocate the full frame copy (old behaviour) | Brings back the 672 KB `new` that crashed at the start of Stage 4. The new path paints the same black (SDL check on the host) |
| `TH07_PS2_NO_QUEUE_BEFORE_FREE` | off | A texture drawn in this frame's queue runs the queue (`gsKit_queue_exec` + `gsKit_finish`) before its memory is freed or rewritten (`SetTextureSubImage`) | Brings back grey noise on the ending background and text over text (the GS read freed or rewritten memory). Hypothesis from the code, not yet confirmed on console. Cost: a GS wait when text is rewritten after being drawn in the same frame |
| `TH07_PS2_NO_SURFACE_BANDS` | off | Full-screen JPG backgrounds (ending, credits, title/result) are drawn in bands of 64 rows, one small texture each | Brings back the one big 1024x512 (2 MB) or 1024x1024 (4 MB) texture that does not fit in GS VRAM. Hypothesis (VRAM size), not yet confirmed on console. Cost: more texture uploads per frame on those screens |
| `TH07_PS2_DEVMENU` | off | Hidden developer menu on L3: stage selector (1-6, Extra, Phantasm), go to ending, god mode, lives/bombs/power. The game gets no pad input while it is open | Test builds only: stage jumps and the ending item change the run (no valid replay, play statistics count a clear). Not tried on console yet |
| `TH07_PS2_FRAMESKIP=N` | unset (0) | Sets the game's own frame skip at start-up: 1 draws every 2nd frame (steady 30 fps picture) while the logic runs 60 times a second; 2 draws every 3rd. The dev menu has a FRAMESKIP item to switch it at run time | Not measured on console. If the EE cannot finish two logic frames in 33 ms the game still slows down. A replay recorded with another value is not written (cfg is compared) |
| `TH07_PS2_NO_AUDIO_THREAD` | off (the thread is on) | Removes the audio thread (`ps2audio.cpp`): the mixing and the audsrv sends go back to the main loop (`ps2audio_pump()`) | The audsrv queue holds only ~90 ms of sound and on console one line of text takes 300 ms or more on the main thread, so audio from the main loop ran dry on every dialogue, menu and ending. The thread mixes and sends every 4 ms at a priority above the main thread (R3 panel `P<main>/<audio>`); a mutex protects the sound list and state (`ma_sound_*` calls and the mixer). **Not run on console yet**: if it hangs or gives no sound there, this is the switch to A/B |
| `TH07_PS2_NO_BGM_THREAD` | off (the thread is on) | Removes the read-ahead thread of the streamed BGM (`src/Ps2BgmStream.hpp`). With it the music file is read by the main thread, as before | On console one 32 KB read of the music took about 50 ms and the main thread waited for it (R3 panel: `bgm` 19 ms per frame, 1.5 ms in the emulator). The thread (priority above the audio thread) reads 16 KB blocks into a 192 KB ring ahead of the mixer; the mixer never waits for it: if the ring is empty it plays silence and resumes at the same place. Host test: `tools/bgmstream_test.cpp` (byte-identical stream incl. loops and seeks, negative control). **Not run on console yet**: if the thread misbehaves there (hang, no music), this is the switch to A/B |
| `TH07_PS2_NO_FONT_CACHE` | off (the cache is on) | `msgothic.ttc` is opened through a block cache (8 KB x 32, `src/Ps2CachedRW.hpp`) instead of plain stdio | On console one text line took 0.7-1.3 s (72 ms in the emulator): FreeType's many small reads of the font file hit the disk. Bytes returned are identical (host test `tools/cachedrw_test.cpp`, with negative control). **Not run on console yet**; R3 panel `FNT h/m/max` shows hits, misses and the slowest miss |
| `TH07_PS2_BOOT_SCAN_ALL` | off | Boot screen tries every folder for `th07.dat` and waits 4 s at the end (old behavior). Default: stops at the first folder that has it and waits 1 s | cdrom0:, host: and mc0: can each wait a long time when nothing is there. **Not run on console yet**; profile builds also show a boot timeline (ms since main) on the title screen |
| `TH07_PS2_LOAD_SCREEN` | off | Brings back the BIOS-style start-up loading bar (compact bar at the lower left: step name, percentage, blue-to-green gradient; `Ps2LoadScreen` in `src/graphics/PS2GS.cpp`, `PS2_LOAD()` calls in main, Supervisor, SoundPlayer, MainMenu). Off by default: boot is short now and a photo of a build with the bar showed visual glitches at the menu | Drawn straight into the GS with a built-in 5x7 font. Not verified on console; the percentages are estimates per step. Without it the old 1.5 s blue flash is shown at start |
| `TH07_PS2_REOPEN_ARCHIVE` | off | Closes and opens `th07.dat` again for every file read from the archive (old behavior). Default: the archive stays open and each entry is a seek and a read | Every entry read used to cost an open (directory lookup) plus a seek that walks the FAT cluster chain from the start of the file; start-up and every stage load read hundreds of entries. Bytes read are the same. **Not run on console yet** |
| `TH07_PS2_HYBRID_FPS` | off | Test build of the "hybrid FPS" request, use with `TH07_PS2_FRAMESKIP=1`. Keeps the picture at 30 fps or lower, never above (frame skip cannot go below 1). Only if the logic stays under 45 ticks/s for 4 s at 30 fps (measured on console: 54-58 in play, so normally never), it draws every 3rd frame (20 fps), and retries 30 fps after 30, 60, 120, 240 s pauses. R3 panel shows presented fps, the highest over 2 s windows (`max`, `CAP30`), logic fps, level and an "interpolation" mode flag with hysteresis (on at >= 52 logic fps, off at < 48) | **No interpolated picture is produced.** The output is capped at 30 fps and the logic runs 60 ticks/s, so a state between two ticks cannot look smoother than the two ticks that are skipped; it would only add latency. The flag shows when a 60 fps output would be reachable. Changing the frame skip at run time means a replay recorded across a change is not written (cfg is compared). Not run on console: only the decision logic was simulated on the host |
| `TH07_PS2_NO_BGM_TIMING` | off | Removes the `bgm <step>: N ms` console lines printed when a music track is stopped, preloaded or opened | Diagnostic only, no behaviour change. The lines show which step of a music change blocks the main thread (hitch when a track changes) |
| `TH07_PS2_BAND_CACHE` | off | The 64-row bands of full-screen JPGs stay as textures between frames | Made the whole screen flicker on console (hypothesis: 2 MB of bands exceed GS VRAM together with the menu textures). Off by default; it would remove ~33 ms of draw on the music screen |
| `TH07_PS2_NO_LOAD_PUMP` | off | Audio is not topped up while a JPG or an ANM file loads | Brings back audio gaps of seconds during screen loads (3.6 s measured on the panel) |
| `TH07_PS2_NO_FAST_CONVERT` | off | RGBA bytes into a 32-bit texture use the general per-pixel loop | Brings back ~33 ms of draw for a full-screen JPG (title screen at 39 logic fps) |
| `TH07_PS2_NO_EXTRA_PUMP` | off | Audio is topped up once per Render call only | Brings back the music stutter when a frame is slow (hypothesis, not measured) |
| `TH07_PS2_NO_REPLAY_TRIM` | off | Replay recorder keeps 2 x 450 KB per stage (old behaviour) | Brings back the out of memory at Stage 5/6. Replay files are unchanged (same bytes saved) |
| `TH07_PS2_AUDIO_PROFILE` | off | Extra panel lines: audio parts and the sprite flush (ms per frame) | Measurement only; adds a few timer reads per frame | Also two panel lines: `Q min` (smallest audsrv queue in bytes), `EMPTY` (pumps that found it empty = audible gap), `gap max` (ms between pumps), `bgm read max` (us). They count from the moment the panel is switched on with R3.

All R3 panel values, including heap, pad and texture binds, refresh with the fps counter (twice a second). The
top-left status line still shows the pad live.

`PS2GS::EmitTriangle` reads the viewport once per triangle: about 22 fewer instructions per textured vertex
(counted in the compiled code). A host test gave identical GS packets for 2 million triangles. No time gain visible on
PCSX2 (demo, around F1275: draw callbacks plus final sprite flush 15.9 ms before and after).

Profile lines: `ask` (`audsrv_available`), `send` (`audsrv_play_audio`), `bgm` and `sfx` (reading the music and
the effects, effects include upsampling), `mix` (the rest of the mixer), `anm` (final sprite flush), `GS` (present).

With `TECHDEMO=1`, `F<n>` below the panel (left side of the play area) is the frame of the current stage: compare
captures at the same `F`.

Known, unchanged: the PS2 build limits the pools to 512 bullets (original 1024) and 160 enemies (original 480) to save
RAM. Spawns beyond those limits do not happen, so very dense scenes can differ from the PC game, replays included.

The PCSX2 warning "Possible incorrect Q value used in COP2" at boot comes from `init_mx4sio_driver` in the ps2sdk-ports
`ps2_drivers` library (its inlined `isCOP2Pipelined` runs two `vdiv` on purpose), not from the game.

**R3 panel pages:** R3 steps through the pages and back to off. Profile builds: 1 video and system (start-up status line, fps counter text, timings, callbacks), 2 audio and music, 3 loading and boot. Plain builds: page 1 only. The start-up status line and the fps counter are no longer drawn on screen when the panel is off, except the status line when the files or the pad failed.
