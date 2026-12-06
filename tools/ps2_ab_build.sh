#!/bin/sh
# Builds the demo-build (TECHDEMO=1) A/B variants used by the console tests. Run from the repository root with the
# ps2dev environment set:  sh tools/ps2_ab_build.sh [outdir] [variant ...]     (default: ab-builds, all variants)
# For each variant: th07-<name>.elf (stripped), <name>.syms.txt and <name>.log.
set -eu
OUT=${1:-ab-builds}
[ $# -gt 0 ] && shift
WANT="$*"
mkdir -p "$OUT"

NOCLIP="TH07_PS2_BULLET_CULL_MARGIN=100000.0f"
NOFLICKER="TH07_PS2_BULLET_DRAW_LIMIT=100000"
ALLOFF="TH07_PS2_NO_TRIVIAL_REJECT TH07_PS2_NO_ENEMY_CULL TH07_PS2_NO_EFFECT_CULL TH07_PS2_NO_BG_CULL $NOCLIP $NOFLICKER"

build() {
    name=$1
    defs=$2
    if [ -n "$WANT" ]; then
        case " $WANT " in *" $name "*) ;; *) return 0 ;; esac
    fi
    make -f Makefile.ps2 clean >/dev/null
    if ! make -f Makefile.ps2 -j"$(nproc)" TECHDEMO=1 DEFS="$defs" >"$OUT/$name.log" 2>&1; then
        echo "FAILED: $name (see $OUT/$name.log)" >&2
        exit 1
    fi
    mips64r5900el-ps2-elf-nm -n th07.elf >"$OUT/$name.syms.txt"
    mips64r5900el-ps2-elf-strip -o "$OUT/th07-$name.elf" th07.elf
    echo "$name: ${defs:-(no DEFS)}"
}

build base         ""
build blendflush   "TH07_PS2_BLEND_FLUSH"
build alloff       "$ALLOFF"
build alloff-blend "$ALLOFF TH07_PS2_BLEND_FLUSH"
build no-reject    "TH07_PS2_NO_TRIVIAL_REJECT"
build no-enemycull "TH07_PS2_NO_ENEMY_CULL"
build no-fxcull    "TH07_PS2_NO_EFFECT_CULL"
build no-bgcull    "TH07_PS2_NO_BG_CULL"
build no-bulletcull "$NOCLIP"
build no-flicker   "$NOFLICKER"
build no-vbinit    "TH07_PS2_NO_VB_INIT"
build popup-split  "TH07_PS2_FLUSH_AFTER_BULLETS"
build panel-every  "TH07_PS2_PANEL_EVERY_FRAME"

make -f Makefile.ps2 clean >/dev/null
