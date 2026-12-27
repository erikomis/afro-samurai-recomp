# Shared settings for the shell scripts in tools/. Sourced, not run (zsh).
#
#   AFRO_ROOT      this repository (default: the parent of tools/)
#   PS3RECOMP_DIR  the toolkit checkout (default: ../ps3recomp-afro: upstream
#                  v0.19.0 + this port's memory fixes, branch afro/v0.19; it
#                  is a worktree of ../ps3recomp-up-r8, not shared with the
#                  other ports; title choices stay env-gated in port/main.cpp)
#   AFRO_GAME      the game's files and the decrypted EBOOT (default:
#                  $AFRO_ROOT/game): EBOOT.elf, EBOOT.BIN, PARAM.SFO
#   AFRO_EBOOT     the decrypted PPU ELF the loader and lifter read
#   Disc data      the ISO stays in ~/Downloads behind $AFRO_ROOT/game_iso;
#                  run.sh mounts it read-only and links PS3_GAME into the VFS
#   AFRO_KEYS      the disc SELF key file (tools/fetch_keys.py writes it to a
#                  per-user folder outside the repository)
#   PY             the Python in this repository's venv (.venv, made by
#                  tools/setup.sh)
#   AFRO_TOOLKIT   v20: the toolkit at ../ps3recomp-afro20 (upstream v0.20.0
#                  plus Heavenly Sword's patch, which carries this port's
#                  earlier patch, its Vulkan and Android work, plus this port's
#                  later deltas); the analysis, lift and build trees then get a
#                  -v20 suffix so the v0.19 trees stay usable side by side
export AFRO_ROOT=${AFRO_ROOT:-${0:A:h:h}}
export AFRO_TITLE_ID=BLUS30264
# AFRO_TOOLKIT_BASE/_PATCH/_BRANCH: the upstream commit, the patch that turns
# it into this port's toolkit (tools/setup_toolkit.sh, export_toolkit_patch.sh)
# and the branch name of a fresh checkout.
if [[ ${AFRO_TOOLKIT:-} == v20 ]]; then
    export PS3RECOMP_DIR=${PS3RECOMP_DIR:-$AFRO_ROOT/../ps3recomp-afro20}
    export AFRO_TOOLKIT_BASE=d81c393e AFRO_TOOLKIT_BRANCH=afro/v0.20
    _afro_sfx=-v20
else
    export PS3RECOMP_DIR=${PS3RECOMP_DIR:-$AFRO_ROOT/../ps3recomp-afro}
    export AFRO_TOOLKIT_BASE=ae92407b AFRO_TOOLKIT_BRANCH=afro/v0.19
    _afro_sfx=
fi
export AFRO_TOOLKIT_PATCH=$AFRO_ROOT/patches/ps3recomp-$AFRO_TOOLKIT_BASE-afro.patch
export AFRO_GAME=${AFRO_GAME:-$AFRO_ROOT/game}
export AFRO_EBOOT=${AFRO_EBOOT:-$AFRO_GAME/EBOOT.elf}
export AFRO_EBOOT_BIN=${AFRO_EBOOT_BIN:-$AFRO_GAME/EBOOT.BIN}
export AFRO_ANALYSIS=${AFRO_ANALYSIS:-$AFRO_ROOT/analysis/$AFRO_TITLE_ID$_afro_sfx}
export AFRO_RECOMP=${AFRO_RECOMP:-$AFRO_ROOT/recompiled/$AFRO_TITLE_ID$_afro_sfx}
export AFRO_BUILD=${AFRO_BUILD:-$AFRO_ROOT/build/$AFRO_TITLE_ID$_afro_sfx}
# SPU lifts with the guest registers in C locals and the float range checks
# deferred (the v0.20 lifter; Heavenly Sword measured its job solver loop at
# 73 -> 34 ns a constraint and +2 fps on Android with them). The lifter reads
# these itself, so lift_spu.sh, lift_jobs.sh and lift_fmod_plugins.sh all get
# them. AFRO_SPU_PROMOTE=0 lifts plainly.
# SPU_LIFT_PROMOTE_WIDE=1 also promotes the functions only their guarded exits
# (the interrupt check at each label) kept out: FMOD's mixer 1016 -> 1138 of
# 1424, its mono-to-8-channel loop at LS 0x3A50 among them (0.97 -> 0.80 us a
# block on the Mac). AFRO_SPU_PROMOTE_WIDE=0 keeps the plain rule.
# SPU_LIFT_PROMOTE_VEC=1 keeps the promoted registers in a vector type rather
# than the u128 union clang splits and spills (toolkit wip 70359608): 0x3A50
# 0.69 -> 0.46 us, 0x13E50 0.76-0.81 of before, same registers and local store.
# AFRO_SPU_PROMOTE_VEC=0 keeps the union.
if [[ -n $_afro_sfx && ${AFRO_SPU_PROMOTE:-1} != 0 ]]; then
    export SPU_LIFT_PROMOTE_REGS=1 SPU_LIFT_DEFER_FLOAT=1
    if [[ ${AFRO_SPU_PROMOTE_WIDE:-1} != 0 ]]; then export SPU_LIFT_PROMOTE_WIDE=1; fi
    if [[ ${AFRO_SPU_PROMOTE_VEC:-1} != 0 ]]; then export SPU_LIFT_PROMOTE_VEC=1; fi
fi
# The lifted SPU images and their registration TUs (never committed).
export AFRO_SPU=${AFRO_SPU:-$AFRO_ROOT/port/spu$_afro_sfx}
export AFRO_ISO_DIR=${AFRO_ISO_DIR:-$AFRO_ROOT/game_iso}
export AFRO_MOUNT=${AFRO_MOUNT:-/Volumes/AFRO_SAMURAI}
# Disc SELF (key_rev 0x0001, APP). tools/fetch_keys.py writes it here.
if [[ $OSTYPE == darwin* ]]; then _afro_data=$HOME/Library/Application\ Support
else _afro_data=${XDG_DATA_HOME:-$HOME/.local/share}; fi
export AFRO_KEYS=${AFRO_KEYS:-$_afro_data/afro-samurai-recomp/keys/self_keys.txt}
unset _afro_data
# The VFS tree run.sh assembles: the disc's PS3_GAME by leaf symlinks, plus the
# save/cache trees the title creates under this repo, not under RPCS3's install.
export AFRO_VFS_ROOT=${AFRO_VFS_ROOT:-$AFRO_ROOT/rpcs3/dev_hdd0/disc/$AFRO_TITLE_ID}
export AFRO_VENV=${AFRO_VENV:-$AFRO_ROOT/.venv}
export PY=${PY:-$AFRO_VENV/bin/python}
export PATH=/opt/homebrew/bin:$PATH
unset _afro_sfx
# afro_own_path <path>: true when <path> and every folder above it, up to
# /Users/Shared or the home folder, belong to this user and nobody else can
# write to them. The Android scripts use toolchains and locks under
# /Users/Shared only when this holds: what is found there ends up in the APK
# or runs on this Mac.
afro_own_path() {
    local p=${1:a} owner perm me=$(id -un)
    [ -e "$p" ] || return 1
    [ "$p" = "${1:A}" ] || return 1   # no symlink anywhere: the path checked is the path used
    while [ -n "$p" ] && [ "$p" != / ]; do
        [ -L "$p" ] && return 1
        owner=$(stat -f %Su "$p" 2>/dev/null) && perm=$(stat -f %Lp "$p" 2>/dev/null) || return 1
        [ "$owner" = "$me" ] && (( (8#$perm & 8#022) == 0 )) || return 1
        p=${p:h}
        case $p in /Users/Shared|/Users/$me) return 0 ;; esac
    done
    return 1
}
