#!/bin/zsh
# Rebuild the Afro Samurai port: decrypt, analyse, lift, spu, build.
#
#   tools/rebuild.sh [step ...]
#
# Steps, in order (default: all of them): stage decrypt analyse lift spu build
#
#   stage    mounts the ISO read-only and copies PS3_GAME/USRDIR/EBOOT.BIN and
#            PARAM.SFO into game/ (skipped when they are already there)
#   decrypt  decrypts game/EBOOT.BIN (disc SELF, key_rev 0x0001, APP) into
#            game/EBOOT.elf with tools/decrypt_self.py and $AFRO_KEYS
#   analyse  toolkit tools/ppu_loader.py -> analysis/BLUS30264
#   lift     toolkit tools/ppu_lifter.py -> recompiled/BLUS30264
#   spu      extract the EBOOT's embedded SPU ELFs and lift them (tools/lift_spu.sh),
#            the skinning jobs (lift_jobs.sh) and FMOD's plugins as relocatable
#            overlays (lift_fmod_plugins.sh)
#   build    configure once if needed, then tools/build.sh (resource guards)
#   launcher only when named (tools/rebuild.sh launcher): the desktop app in
#            launcher/ (Tauri; needs Node 20+ and Rust) -> build/launcher/
#            Afro Samurai Launcher.app. CARGO_TARGET_DIR is honoured.
#
# Environment: see tools/env.sh. JOBS controls lifting; BUILD_JOBS controls build;
# CHUNKS the number of lifted translation units (default 12).
set -e
here=${0:A:h}; source "$here/env.sh"
E=$AFRO_EBOOT
if (( $# )); then steps=("$@"); else steps=(stage decrypt analyse lift spu build); fi
jobs=(); [ -n "$JOBS" ] && jobs=(-j "$JOBS")
: ${CHUNKS:=12}

say() { print -P "%B==> $*%b"; }

# The lifts are heavy work: they take the Mac's shared slot (tools/slot.sh),
# given back before the build step, whose build.sh takes it on its own.
source "$here/slot.sh"
trap afro_release_slot EXIT
trap 'exit 143' TERM INT HUP

for s in $steps; do
    case $s in
    analyse|lift|spu) afro_take_slot "rebuild $s" || exit 1 ;;
    *) afro_release_slot ;;
    esac
    case $s in
    stage)
        say "stage"
        mkdir -p "$AFRO_GAME"
        if [ ! -f "$AFRO_EBOOT_BIN" ] || [ ! -f "$AFRO_GAME/PARAM.SFO" ]; then
            "$here/mount.sh"
            cp "$AFRO_MOUNT/PS3_GAME/USRDIR/EBOOT.BIN" "$AFRO_MOUNT/PS3_GAME/PARAM.SFO" "$AFRO_GAME/"
            chmod 644 "$AFRO_GAME/EBOOT.BIN" "$AFRO_GAME/PARAM.SFO"
        fi
        echo "  $AFRO_EBOOT_BIN: $(shasum -a 256 "$AFRO_EBOOT_BIN" | cut -d' ' -f1)" ;;
    decrypt)
        say "decrypt"
        if [ ! -f "$E" ]; then
            [ -f "$AFRO_EBOOT_BIN" ] || { echo "EBOOT.BIN not found: $AFRO_EBOOT_BIN (run the stage step)" >&2; exit 1; }
            [ -f "$AFRO_KEYS" ] || { echo "no key file: $AFRO_KEYS (run tools/setup.sh)" >&2; exit 1; }
            "$PY" "$here/decrypt_self.py" "$AFRO_EBOOT_BIN" -o "$E.partial" --keys "$AFRO_KEYS" \
                || { rm -f "$E.partial"; exit 1; }
            mv "$E.partial" "$E"
        fi
        [ "$(head -c 4 "$E")" = $'\x7fELF' ] || { echo "$E is not an ELF" >&2; exit 1; }
        echo "  $E: $(shasum -a 256 "$E" | cut -d' ' -f1)" ;;
    analyse)
        say "analyse"
        "$PY" "$PS3RECOMP_DIR/tools/ppu_loader.py" "$E" -o "$AFRO_ANALYSIS" ;;
    lift)
        say "lift"
        # Jump-table case targets as extra function entries (tools/jumptables.txt).
        # Guest busy-wait loops marked for the runtime (tools/spin_waits.txt,
        # v0.20 lifter only): they nap or wait in WFE instead of holding a core.
        spin=()
        if [[ $AFRO_RECOMP == *-v20 ]]; then
            sw=$(grep -v '^[[:space:]]*#' "$here/spin_waits.txt" 2>/dev/null | awk '{print $1}' | paste -sd, -)
            [[ -n $sw ]] && spin=(--spin-wait "$sw")
        fi
        "$PY" "$here/augment_functions.py" "$E" "$AFRO_ANALYSIS/EBOOT.functions.json" \
            "$here/jumptables.txt" "$AFRO_ANALYSIS/EBOOT.functions.aug.json"
        "$PY" "$PS3RECOMP_DIR/tools/ppu_lifter.py" "$E" "${jobs[@]}" --chunks "$CHUNKS" \
            --functions "$AFRO_ANALYSIS/EBOOT.functions.aug.json" \
            --hle-stubs "$AFRO_ANALYSIS/EBOOT.imports.json" \
            "${spin[@]}" --output "$AFRO_RECOMP"
        # The port's hook calls (port/gameplay.cpp) into the fresh lift.
        "$PY" "$here/apply_ppu_hooks.py" --dir "$AFRO_RECOMP" ;;
    spu)
        say "spu"
        "$PY" "$PS3RECOMP_DIR/tools/extract_spu_images.py" "$E" -o "$AFRO_ANALYSIS/spu"
        "$here/lift_spu.sh"
        "$here/lift_jobs.sh"
        "$here/lift_fmod_plugins.sh" ;;
    build)
        say "build"
        if [ ! -f "$AFRO_BUILD/build.ninja" ]; then
            cmake -S "$AFRO_ROOT/port" -B "$AFRO_BUILD" -G Ninja \
                  -DPS3RECOMP_DIR="$PS3RECOMP_DIR" -DRECOMP_DIR="$AFRO_RECOMP" \
                  -DSPU_DIR="$AFRO_SPU" \
                  -DPython3_EXECUTABLE="$PY"
        fi
        "$here/build.sh" --check
        "$here/build.sh"
        echo ""
        echo "run it:"
        echo "  tools/run.sh" ;;
    launcher)
        say "launcher (the desktop app)"
        command -v npm >/dev/null || { echo "npm not found: install Node 20+ (brew install node)" >&2; exit 1; }
        command -v cargo >/dev/null || PATH=$HOME/.cargo/bin:$PATH
        command -v cargo >/dev/null || { echo "cargo not found: install Rust (https://rustup.rs)" >&2; exit 1; }
        # Release builds keep their symbols: with Cargo's default stripping
        # (debuginfo) rustc cannot load some of the stripped proc-macro
        # libraries on macOS 27 ("can't find crate for tauri_macros" /
        # "phf_macros"), as the Resistance port found with its build scripts.
        # Set either to override.
        ( cd "$AFRO_ROOT/launcher" && npm ci --no-audit --no-fund &&
          CARGO_PROFILE_RELEASE_STRIP=${CARGO_PROFILE_RELEASE_STRIP:-false} \
          CARGO_PROFILE_RELEASE_BUILD_OVERRIDE_STRIP=${CARGO_PROFILE_RELEASE_BUILD_OVERRIDE_STRIP:-false} \
          npx tauri build --bundles app )
        tgt=${CARGO_TARGET_DIR:-$AFRO_ROOT/launcher/src-tauri/target}
        mkdir -p "$AFRO_ROOT/build/launcher"
        rm -rf "$AFRO_ROOT/build/launcher/Afro Samurai Launcher.app"
        cp -R "$tgt/release/bundle/macos/Afro Samurai Launcher.app" "$AFRO_ROOT/build/launcher/"
        echo "$AFRO_ROOT/build/launcher/Afro Samurai Launcher.app" ;;
    *)
        echo "unknown step '$s' (stage decrypt analyse lift spu build launcher)" >&2; exit 2 ;;
    esac
done
say "done"
