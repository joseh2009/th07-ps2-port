# Touhou 7 (Perfect Cherry Blossom) for PlayStation 2

🇬🇧 English · 🇧🇷 [Português](README.pt-BR.md)

An experimental PlayStation 2 port of 東方妖々夢 ~ Perfect Cherry Blossom 1.00b, built on the portable
[`some100/th07`](https://github.com/some100/th07) decompilation (SDL2) with ps2dev, ps2sdk and gsKit. The game logic is not changed:
movement, collision, RNG, replays and patterns stay as in the original. Only drawing, buffers, audio and synchronization differ.

**This repository contains no game data** (`th07.dat`, `thbgm.dat`, `msgothic.ttc`). You need your own legitimate copy.
`*.dat` files and `msgothic.ttc` are in `.gitignore`.

## Current state

Tested on a real PS2 (photos of the TV and of the R3 diagnostic panel). Summary and measurements:
[docs/CURRENT_STATE.md](docs/CURRENT_STATE.md).

- Recommended stable version: **v34** (30 fps presentation, L3 menu, short boot, lighter bullets). Build commands are below.
- Several options have not been run on a console yet; the options table says which:
  [README-PS2.md](README-PS2.md).

## Building

You need the ps2dev toolchain (with SDL2, SDL2_ttf, SDL2_image, freetype, libpng, libjpeg and zlib from ps2sdk-ports).

    export PS2DEV=/usr/local/ps2dev PS2SDK=$PS2DEV/ps2sdk GSKIT=$PS2DEV/gsKit
    export PATH=$PATH:$PS2DEV/bin:$PS2DEV/ee/bin:$PS2DEV/iop/bin:$PS2DEV/dvp/bin:$PS2SDK/bin

    # plain: the build to play
    make -f Makefile.ps2 clean && make -f Makefile.ps2 -j8 DEFS="TH07_PS2_FRAMESKIP=1 TH07_PS2_DEVMENU"

    # profile: the same plus the R3 diagnostic pages (measurement)
    make -f Makefile.ps2 clean && make -f Makefile.ps2 -j8 DEFS="TH07_PS2_FRAMESKIP=1 TH07_PS2_DEVMENU TH07_PS2_AUDIO_PROFILE"

Rules: always run `clean` first (the Makefile does not track header dependencies) and do **not** use `TECHDEMO=1` for a build
with the menu (it boots straight into the demo). Put `th07.elf` next to your own game data and run it.

## Repository layout

| Folder / file | Contents |
|---|---|
| `src/` | Game code; PS2 files: `graphics/PS2GS.*` (GS backend), `ps2audio.*`, `ps2boot.cpp`, `Ps2*.hpp` |
| `Makefile.ps2` | PS2 build (the `DEFS` option switches the `TH07_PS2_*` flags) |
| `README-PS2.md` | Table of `TH07_PS2_*` options, limitations and credits |
| `docs/` | Documentation in English (main); `docs/pt-BR/` has the Portuguese version: current state, changelog, tutorial, references, history |
| `tools/` | Host-side tests (they build on a PC) and A/B build scripts |
| `experimentos/` | Historical archive: packages, patches, logs and comparisons from the `otim-2` phase |
| `CMakeLists.txt` | Original portable build (SDL2 / OpenGL ES) |

## Branches

- `main`: latest PS2 port code and the documentation.
- `ps2-otim-3`: working history of the current version (the same code tree as `main`).
- `ps2-otim-2`, `ps2-port`, `pacote-final`: older milestones, kept for reference.

## Credits

All the decompilation work was done by other people; see the full list in [docs/pt-BR/REFERENCIAS.md](docs/pt-BR/REFERENCIAS.md)
(Portuguese) and in [README-PS2.md](README-PS2.md): `some100/th07`, `N0zoM1z0/th07`, GensokyoClub (th06, th08), ps2dev and the th06
PS2 ports (`sammwyy/th06-ps2`, `makmal0962/th06-ps2`). Touhou Project is by ZUN (Team Shanghai Alice).

## About the original README

The original portable decompilation (SDL2 / OpenGL ES) listed these caveats: big endian machines are not supported, text looks
larger than in the original, and some features (16 bit colour mode, MIDI output) are not implemented. On the PS2 the colour mode is
16 bit by default and MIDI output is not used. See the git history for the full text of the old README.
