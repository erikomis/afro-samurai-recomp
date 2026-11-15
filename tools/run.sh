#!/bin/zsh
# Run the recompiled Afro Samurai build. Extra arguments are passed through as
# VAR=value environment overrides, e.g.  tools/run.sh PS3_FSLOG=1
#
# A disc title: the ISO is mounted read-only (tools/mount.sh) and its
# PS3_GAME is linked into the VFS root at leaf level, so /dev_bdvd resolves into
# the disc. /dev_hdd0 and /dev_hdd1 are this repo's own writable trees under
# rpcs3/, never RPCS3's install, so test runs cannot touch the owner's saves.
#
# Headless test run (no window over the owner's work):
#   tools/run.sh PS3RECOMP_METAL_HEADLESS=1 PS3RECOMP_METAL_FRAME_DUMP=/path/f.ppm
set -e
source "${0:A:h}/env.sh"
if [ ! -x "$AFRO_BUILD/AfroSamuraiRecomp" ]; then
    echo "run: o executavel ainda nao existe ($AFRO_BUILD/AfroSamuraiRecomp)." >&2
    [ -d "$AFRO_ROOT/cache/build.lock" ] && echo "run: a build esta em andamento; espere ela terminar." >&2 \
        || echo "run: compile primeiro com tools/build.sh" >&2
    exit 1
fi
"${0:A:h}/mount.sh"

mkdir -p "$AFRO_VFS_ROOT"
ln -sfn "$AFRO_MOUNT/PS3_DISC.SFB" "$AFRO_VFS_ROOT/PS3_DISC.SFB"
ln -sfn "$AFRO_MOUNT/PS3_GAME" "$AFRO_VFS_ROOT/PS3_GAME"
export PS3_VFS_ROOT=$AFRO_VFS_ROOT

# /dev_hdd0: game data and saves the title creates.
export PS3_HDD0_ROOT=${PS3_HDD0_ROOT:-$AFRO_ROOT/rpcs3/dev_hdd0}
mkdir -p "$PS3_HDD0_ROOT/game" "$PS3_HDD0_ROOT/home/00000001/savedata"
# /dev_hdd1: the CACHE partition cellSysCacheMount mounts; must be writable.
export PS3_HDD1_ROOT=${PS3_HDD1_ROOT:-$AFRO_ROOT/rpcs3/dev_hdd1}
mkdir -p "$PS3_HDD1_ROOT/cache"
# cellSaveData appends /dev_hdd0/home/00000001/savedata to this root.
export PS3_GAMEDATA_ROOT=${PS3_GAMEDATA_ROOT:-$AFRO_ROOT/rpcs3}
export PS3_BOOT_PATH=${PS3_BOOT_PATH:-/dev_bdvd/PS3_GAME/USRDIR/EBOOT.BIN}
# The guest shaders' MSL translations, kept across runs: a first-seen shader
# costs a glslang + spirv-cross pass (most of a first use) only once. The
# toolkit reads PS3RECOMP_MSL_CACHE (rsx_shader_msl.cpp); stale files from
# another translator build are misses, never served.
export PS3RECOMP_MSL_CACHE=${PS3RECOMP_MSL_CACHE:-$AFRO_ROOT/cache/msl}
mkdir -p "$PS3RECOMP_MSL_CACHE"
# Firmware tree, read-only: FMOD may load its MP3 codec from /dev_flash.
[ -d "$HOME/Library/Application Support/rpcs3/dev_flash" ] && \
    export PS3_DEV_FLASH="${PS3_DEV_FLASH:-$HOME/Library/Application Support/rpcs3/dev_flash}"
export PS3_TITLE=${PS3_TITLE:-"Afro Samurai"}
# The game's own icon in the Dock while it runs, read from the player's disc
# (nothing of the game is copied into the build); without it macOS shows the
# generic "exec" icon. The launcher passes the same variable.
[ -f "$AFRO_MOUNT/PS3_GAME/ICON0.PNG" ] && export PS3_APP_ICON=${PS3_APP_ICON:-$AFRO_MOUNT/PS3_GAME/ICON0.PNG}
# The in-game menu (F1, Cmd+, or L3+R3) in the port's red. In a window it
# keeps what the player changes in rpcs3/overlay.ini and the bindings it
# rebinds in rpcs3/input.toml, beside this checkout's saves; a headless run
# reads and writes neither, so a test always starts from the defaults.
export PS3_OVERLAY_ACCENT=${PS3_OVERLAY_ACCENT:-C8102E}
headless=${PS3RECOMP_METAL_HEADLESS:-}
for a in "$@"; do [ "$a" = "PS3RECOMP_METAL_HEADLESS=1" ] && headless=1; done
own_map=
if [ "$headless" != 1 ]; then
    export PS3_OVERLAY_INI=${PS3_OVERLAY_INI:-$AFRO_ROOT/rpcs3/overlay.ini}
    export PS3_INPUT_MAP_SAVE=${PS3_INPUT_MAP_SAVE:-$AFRO_ROOT/rpcs3/input.toml}
    [ -f "$PS3_INPUT_MAP_SAVE" ] && own_map=$PS3_INPUT_MAP_SAVE
fi
# The controls: what the menu saved, else the port's own layout
# (port/input.toml), unless another file is given.
export PS3_INPUT_MAP=${PS3_INPUT_MAP:-${own_map:-$AFRO_ROOT/port/input.toml}}
# A DualSense's light bar in the port's gold (PS3_PAD_LIGHT=off: dark).
export PS3_PAD_LIGHT=${PS3_PAD_LIGHT:-D6AA46}
# A redirected stderr means verbose by default (runtime/ps3_log.h); keep it quiet
# unless asked: PS3_VERBOSE=1.
export PS3_VERBOSE=${PS3_VERBOSE:-0}
export AUDIO_ELASTIC=${AUDIO_ELASTIC:-1}

cd "$AFRO_ROOT"
# AFRO_WRAP=<program>: run the game under it (a debugger wrapper script), which
# gets the executable and its argument.
exec env "$@" ${AFRO_WRAP:+"$AFRO_WRAP"} "$AFRO_BUILD/AfroSamuraiRecomp" "$AFRO_EBOOT"
