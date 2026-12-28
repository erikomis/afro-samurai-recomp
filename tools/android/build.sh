#!/bin/zsh
# The Android native build (libSDL2.so + libmain.so, arm64-v8a). Taken from
# the Heavenly Sword port's tools/android/build.sh. It has the same guards as
# tools/build.sh: one build at a time (the same lock, cache/build.lock), the
# Mac's shared build slot (tools/slot.sh) around the heavy part, stop on low
# memory, refuse low disk. Never run ninja or cmake --build directly. The
# Mac's v20 lift is compiled as it is; nothing is lifted again.
#
# Always against the v20 toolkit (../ps3recomp-afro20: upstream v0.20 plus
# Heavenly Sword's patch, which brings the Vulkan backend and the Android
# CMake branch): AFRO_TOOLKIT=v20 is forced before tools/env.sh, so the lift
# is recompiled/BLUS30264-v20 and the SPU tree port/spu-v20.
#
#   tools/android/build.sh                 configure if needed, build libmain.so
#   tools/android/build.sh --configure     configure only
#   tools/android/build.sh --check         say what would be rebuilt
#   BUILD_TARGET="a b" ...                 build these targets (e.g. ps3recomp_runtime first)
#
#   ANDROID_NDK        the NDK (default: newest under $ANDROID_HOME/ndk)
#   ANDROID_HOME       the SDK (default: $AFRO_ANDROID_DEPS/sdk, else the shared
#                      /Users/Shared/r1android/toolchains/sdk if this user owns it,
#                      else ~/Android/sdk)
#   AFRO_ANDROID_SRC   SDL2 and glslang sources (default: $AFRO_ANDROID_DEPS/src, else ~/Android/src)
#   AFRO_ANDROID_BUILD the build directory (default: build/android-arm64)
#   BUILD_JOBS=n       parallel compiles (default 2)
#   BUILD_KEEP_GOING=1 do not stop at the first failed file (ninja -k 0)
#   BUILD_ALLOW_FULL=1 allow compiling every lifted chunk (a first build does)
#   BUILD_SLOT_WAIT=1  wait for the shared build slot instead of refusing
#                      (AFRO_SLOT_WAIT=1 works as well; AFRO_BUILD_SLOT=0 skips it)
#   AFRO_LIFT_OPT=0    compile the plain lift instead of tools/lift_opt.py's copy
#                      (cache/lift_opt/<title>); AFRO_LIFT_OPT_PASSES picks the passes
#   AFRO_PPU_HOT_LIST=<file>  the lifted PPU functions compiled at -O3, the rest at -O1
#                      (tools/ppu_hot_split.py on lift_opt's copy, into its hot/; default
#                      port/ppu_hot.txt when it exists). AFRO_PPU_HOT_LIST= (empty) builds the
#                      chunks as before. On the device AFRO_PPU_HOT=0 runs the -O1 bodies, and
#                      PS3RECOMP_AB_PERIOD=5 PS3RECOMP_AB_KNOB=AFRO_PPU_HOT alternates them in one run
#   AFRO_PGO=generate|use, AFRO_PGO_PROFILE=<.profdata>  profile-guided builds, set
#                      at configure time (tools/android/pgo.sh drives them, each
#                      in its own AFRO_ANDROID_BUILD directory)
#   AFRO_PGO_SCOPE=game|runtime  instrument (generate) or optimize (use) one side only;
#                      runtime recompiles only the toolkit (AFRO_ANDROID_BUILD=build/android-arm64
#                      with --configure: no lifted chunk recompiles)
#
# Exit codes: 0 built, 1 failed, 2 refused (nothing started), 99 memory guard.
export PATH=/opt/homebrew/bin:$PATH
export AFRO_TOOLKIT=v20
here=${0:A:h}; source "$here/../env.sh"
LOCK=$AFRO_ROOT/cache/build.lock
MIN_DISK_GB=${MIN_DISK_GB:-4} MIN_MEM_PCT=15 MAX_CHUNKS=6
JOBS=${BUILD_JOBS:-2} OWNER=${BUILD_OWNER:-$USER}
TARGET=${BUILD_TARGET:-AfroSamuraiRecomp}
ABUILD=${AFRO_ANDROID_BUILD:-$AFRO_ROOT/build/android-arm64}
DEPS=${AFRO_ANDROID_DEPS:-}

refuse() { print -u2 "android build: REFUSED: $*"; exit 2; }

SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}
[ -z "$SDK" ] && [ -n "$DEPS" ] && [ -d "$DEPS/sdk" ] && SDK=$DEPS/sdk
# A shared fallback is only used when this user owns it and nobody else can
# write to it: its libraries and tools end up inside the APK.
[ -z "$SDK" ] && afro_own_path /Users/Shared/r1android/toolchains/sdk && SDK=/Users/Shared/r1android/toolchains/sdk
[ -z "$SDK" ] && [ -d "$HOME/Android/sdk" ] && SDK=$HOME/Android/sdk
[ -z "$ANDROID_NDK" ] && ANDROID_NDK=${ANDROID_NDK_HOME:-$(print -l $SDK/ndk/*(N/) | tail -1)}
[ -f "$ANDROID_NDK/build/cmake/android.toolchain.cmake" ] || refuse "no NDK at '$ANDROID_NDK' (ANDROID_NDK=...)"

SRC=${AFRO_ANDROID_SRC:-}
[ -z "$SRC" ] && [ -n "$DEPS" ] && [ -d "$DEPS/src" ] && SRC=$DEPS/src
[ -z "$SRC" ] && SRC=$HOME/Android/src
SDL2=$(print -l $SRC/SDL2-2.*(N/) | tail -1)
GLSLANG=$(print -l $SRC/glslang-*(N/) | tail -1)
[ -n "$SDL2" ] && [ -n "$GLSLANG" ] || refuse "SDL2/glslang sources missing under $SRC"

[ -d "$PS3RECOMP_DIR/libs/video" ] || refuse "no v20 toolkit at $PS3RECOMP_DIR (upstream v0.20 + the Heavenly Sword toolkit patch)"
[ -f "$AFRO_RECOMP/ppu_recomp.h" ] || refuse "no v20 lift at $AFRO_RECOMP: lift on the Mac first (AFRO_TOOLKIT=v20 tools/rebuild.sh analyse lift spu)"
SPU_DIR=${AFRO_SPU_DIR:-$AFRO_SPU}

mkdir -p "$AFRO_ROOT/cache"
others=$(pgrep -x ninja | while read p; do ps -o pid=,etime=,command= -p $p; done)
[ -n "$others" ] && refuse "another ninja is running, wait for it:
$others"
free_gb=$(df -g "$AFRO_ROOT" | awk 'NR==2{print $4}')
[ "$free_gb" -lt $MIN_DISK_GB ] && refuse "only ${free_gb} GB free on disk (minimum $MIN_DISK_GB)"

if ! mkdir "$LOCK" 2>/dev/null; then
    holder=$(cat "$LOCK/pid" 2>/dev/null)
    if [ -n "$holder" ] && kill -0 "$holder" 2>/dev/null; then
        refuse "held by $(cat "$LOCK/owner" 2>/dev/null) (pid $holder)"
    fi
    rm -rf "$LOCK"; mkdir "$LOCK" || refuse "cannot take $LOCK"
fi
echo $$ > "$LOCK/pid"; echo "$OWNER (android)" > "$LOCK/owner"
source "$here/../slot.sh"
trap 'afro_release_slot; rm -rf "$LOCK"' EXIT
trap 'exit 143' TERM INT HUP   # a killed build still runs the EXIT trap
# The shared slot from here on: lift_opt (-j4), the configure and the
# compile are all heavy work on a Mac other ports build on too.
[ -n "$BUILD_SLOT_WAIT" ] && AFRO_SLOT_WAIT=1
afro_take_slot "android build ($OWNER)" || refuse "no shared build slot (see above)"

# The PPU lift is compiled from an optimised copy (tools/lift_opt.py) unless
# AFRO_LIFT_OPT=0. On Heavenly Sword (measured there, not here) this was
# about +0.8 fps in its chapter 1 fight: tail calls stay on the frame
# (musttail), so the thread-local trampoline test after every call goes
# away; compares feed their branches directly; __restrict ctx; NaN tests on
# float results only; dead callee-save stores dropped. The copy is rewritten
# only where its text changes, so an unchanged lift recompiles nothing.
#
# Not the "so" pass, which HS uses: it drops XER.SO from every compare, and
# is only right when nothing ever sets SO. Afro's v0.19 lift has 775
# overflow-enabled writes that do set it ("(_ov << 31)"), so it stays out
# until someone shows those never reach a compare.
if [ "${AFRO_LIFT_OPT:-1}" != 0 ]; then
    OPT_DIR=$AFRO_ROOT/cache/lift_opt/${AFRO_RECOMP:t}
    echo "android build: lift_opt $AFRO_RECOMP -> $OPT_DIR"
    optlog=$AFRO_ROOT/cache/lift_opt.log
    "$PY" -I "$AFRO_ROOT/tools/lift_opt.py" "$AFRO_RECOMP" "$OPT_DIR" \
        --passes ${AFRO_LIFT_OPT_PASSES:-drain,cr,noalias,nan,tail,cs} -j ${AFRO_LIFT_OPT_JOBS:-4} \
        > "$optlog" 2>&1 || { tail -20 "$optlog"; print -u2 "android build: lift_opt failed"; exit 1; }
    grep -E "^lift_opt: [0-9]+ files|tail:" "$optlog" | cut -c1-200
    # The hot functions at -O3 (port/CMakeLists.txt compiles $OPT_DIR/hot/
    # when it holds ppu_recomp_hot.cpp). lift_opt never touches hot/, and the
    # split writes a file only when its text changes, so an unchanged lift
    # and list recompile nothing; with the list empty a split is taken out.
    if (( ${+AFRO_PPU_HOT_LIST} )); then hot_list=$AFRO_PPU_HOT_LIST
    elif [ -f "$AFRO_ROOT/port/ppu_hot.txt" ]; then hot_list=$AFRO_ROOT/port/ppu_hot.txt
    else hot_list=; fi
    if [ -n "$hot_list" ]; then
        [[ $hot_list != /* && ! -f $hot_list ]] && hot_list=$AFRO_ROOT/$hot_list
        [ -f "$hot_list" ] || { print -u2 "android build: AFRO_PPU_HOT_LIST: no file $hot_list"; exit 1; }
        hotlog=$AFRO_ROOT/cache/ppu_hot_split.log
        "$PY" -I "$AFRO_ROOT/tools/ppu_hot_split.py" "$OPT_DIR" "$hot_list" > "$hotlog" 2>&1 \
            || { tail -20 "$hotlog"; print -u2 "android build: ppu_hot_split failed"; exit 1; }
        cut -c1-200 "$hotlog"
    elif [ -d "$OPT_DIR/hot" ]; then
        "$PY" -I "$AFRO_ROOT/tools/ppu_hot_split.py" --clean "$OPT_DIR"
    fi
    AFRO_RECOMP=$OPT_DIR
elif [ -n "${AFRO_PPU_HOT_LIST:-}" ]; then
    echo "android build: AFRO_PPU_HOT_LIST ignored: the split works on lift_opt's copy (AFRO_LIFT_OPT=0)"
fi
# A build directory configured for the other tree is pointed at this one
# (its other settings, PGO included, stay as they were).
if [ -f "$ABUILD/CMakeCache.txt" ] && [ "$1" != "--configure" ]; then
    was=$(sed -n 's/^RECOMP_DIR:PATH=//p' "$ABUILD/CMakeCache.txt")
    if [ "$was" != "$AFRO_RECOMP" ]; then
        echo "android build: lift was $was, now $AFRO_RECOMP"
        cmake -DRECOMP_DIR="$AFRO_RECOMP" "$ABUILD" > "$AFRO_ROOT/cache/android-configure.log" 2>&1 \
            || { tail -30 "$AFRO_ROOT/cache/android-configure.log"; exit 1; }
    fi
fi

if [ ! -f "$ABUILD/build.ninja" ] || [ "$1" = "--configure" ]; then
    echo "android build: configuring $ABUILD"
    echo "  NDK     $ANDROID_NDK"
    echo "  toolkit $PS3RECOMP_DIR"
    echo "  lift    $AFRO_RECOMP"
    echo "  spu     $SPU_DIR"
    cmake -S "$AFRO_ROOT/android" -B "$ABUILD" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-31 \
        -DANDROID_STL=c++_shared \
        -DCMAKE_BUILD_TYPE=Release \
        -DPS3RECOMP_DIR="$PS3RECOMP_DIR" -DRECOMP_DIR="$AFRO_RECOMP" -DSPU_DIR="$SPU_DIR" \
        -DAFRO_SDL2_SOURCE="$SDL2" -DAFRO_GLSLANG_SOURCE="$GLSLANG" \
        -DPython3_EXECUTABLE="$PY" \
        -DAFRO_PGO="${AFRO_PGO:-}" -DAFRO_PGO_PROFILE="${AFRO_PGO_PROFILE:-}" -DAFRO_PGO_SCOPE="${AFRO_PGO_SCOPE:-all}" \
        -DAFRO_ANDROID_LTO="${AFRO_ANDROID_LTO:-OFF}" \
        > "$AFRO_ROOT/cache/android-configure.log" 2>&1 \
        || { tail -30 "$AFRO_ROOT/cache/android-configure.log"; exit 1; }
    grep -E "SDL2:|Vulkan:|Shaders:|Lifted|HLE NID|fiber|Fiber|PGO|ThinLTO|SPU native" "$AFRO_ROOT/cache/android-configure.log"
    [ "$1" = "--configure" ] && exit 0
fi

cd "$ABUILD" || exit 2
ninja build.ninja > /dev/null || { print -u2 "android build: regenerating build.ninja failed"; exit 1; }
tmp=dry_$$.ninja plan=$(mktemp)
cp build.ninja $tmp; ninja -f $tmp -n ${=TARGET} > "$plan" 2>&1; rm -f $tmp
steps=$(grep -c '^\[' "$plan"); chunks=$(grep -o 'ppu_recomp_[0-9]*\.cpp\.o' "$plan" | sort -u | wc -l | tr -d ' ')
rm -f $plan
echo "android build: $TARGET, $steps steps, $chunks lifted chunks, ${free_gb} GB free on disk"
[ "$1" = "--check" ] && exit 0
[ "$chunks" -gt $MAX_CHUNKS ] && [ -z "$BUILD_ALLOW_FULL" ] && \
    refuse "$chunks lifted chunks would compile; set BUILD_ALLOW_FULL=1"

log=$AFRO_ROOT/cache/android-build-last.log
keep=(); [ -n "${BUILD_KEEP_GOING:-}" ] && keep=(-k 0)
ninja -j$JOBS $keep ${=TARGET} > "$log" 2>&1 &
pid=$!
low=100
while kill -0 $pid 2>/dev/null; do
    f=$(memory_pressure 2>/dev/null | awk -F': ' '/free percentage/{print int($2)}')
    [ -n "$f" ] && [ "$f" -lt "$low" ] && low=$f
    if [ -n "$f" ] && [ "$f" -lt $MIN_MEM_PCT ]; then
        print -u2 "android build: GUARD: ${f}% memory free, stopping this build"
        kill $pid; wait $pid; exit 99
    fi
    d=$(df -g "$AFRO_ROOT" | awk 'NR==2{print $4}')
    if [ "$d" -lt 2 ]; then
        print -u2 "android build: GUARD: ${d} GB free on disk, stopping this build"
        kill $pid; wait $pid; exit 99
    fi
    sleep 5
done
wait $pid; rc=$?
echo "android build: ninja rc=$rc, lowest free memory ${low}%, log $log"
[ $rc -eq 0 ] || { grep -E "error:|FAILED" "$log" | cut -c1-240 | head -${BUILD_ERRORS:-30}; exit 1; }
tail -1 "$log" | cut -c1-120
