#!/bin/zsh
# Profile-guided optimization of the Android build, in three steps (from the
# Heavenly Sword port's tools/android/pgo.sh, where it was worth about a fifth
# of the frame rate; not measured on Afro Samurai):
#
#   tools/android/pgo.sh generate   build the instrumented game in
#                                   build/android-arm64-pgogen and package it
#   tools/android/pgo.sh pull       after playing (or a probe) with that APK
#                                   installed: fetch files/pgo/*.profraw and merge
#                                   them into cache/pgo/afro.profdata
#   tools/android/pgo.sh use        build the normal APK (build/android-arm64)
#                                   with cache/pgo/afro.profdata
#
# "use" is a configure-time setting and stays until the next configure:
# `tools/android/build.sh --configure` (with AFRO_PGO unset) goes back to the
# plain build. PGO is opt-in: on Heavenly Sword one PGO run of four
# corrupted guest state and crashed, and a retrained profile failed 3 runs
# of 5, which no plain build did (its docs/ANDROID.md).
#
# The instrumented build is slower (every branch counts), so a probe on it
# reaches a scene later than the normal one. A profile records what the run
# did: play the scenes that should be fast. Merging adds to what is already
# in cache/pgo/ (remove the folder to start over).
export PATH=/opt/homebrew/bin:$PATH
export AFRO_TOOLKIT=v20
here=${0:A:h}; source "$here/../env.sh"
PKG=io.github.afrosamurairecomp
GEN=$AFRO_ROOT/build/android-arm64-pgogen
PROF=$AFRO_ROOT/cache/pgo
die() { print -u2 "pgo: $*"; exit 1; }

# The shared SDK only when this user owns it and no one else can write to it
# (it runs llvm-profdata from there), as build.sh does.
afro_own_dir() {
    [ -d "$1" ] || return 1
    local owner perm
    owner=$(stat -f %Su "$1" 2>/dev/null) && perm=$(stat -f %Lp "$1" 2>/dev/null) || return 1
    [ "$owner" = "$(id -un)" ] && (( (8#$perm & 8#022) == 0 ))
}
ndk() {
    local sdk=${ANDROID_HOME:-${AFRO_ANDROID_DEPS:+$AFRO_ANDROID_DEPS/sdk}}
    [ -z "$sdk" ] && afro_own_dir /Users/Shared/r1android/toolchains/sdk && sdk=/Users/Shared/r1android/toolchains/sdk
    print -l ${ANDROID_NDK:-} $sdk/ndk/*(N/) | tail -1
}

case ${1:-} in
generate)
    AFRO_ANDROID_BUILD=$GEN AFRO_PGO=generate BUILD_ALLOW_FULL=1 zsh "$here/build.sh" || exit $?
    AFRO_ANDROID_BUILD=$GEN zsh "$here/package_apk.sh" || exit $?
    echo "pgo: install with AFRO_APK=$GEN/afrosamurai.apk tools/android/install.sh --apk-only, then play"
    ;;
pull)
    source "$here/device.sh"
    afro_device_lock "pgo pull" || exit 2
    trap afro_device_unlock EXIT; trap 'afro_device_unlock; exit 130' INT TERM
    mkdir -p "$PROF/raw"
    # Written every 30 s and on going to the background: send it there first.
    adb shell input keyevent KEYCODE_HOME; sleep 3
    files=(${(f)"$(adb shell run-as $PKG sh -c "'ls files/pgo/ 2>/dev/null'" | tr -d '\r')"})
    (( ${#files} )) || die "no files/pgo/*.profraw on the device (is the instrumented APK installed?)"
    for f in $files; do
        adb exec-out run-as $PKG cat "files/pgo/$f" > "$PROF/raw/$(date +%Y%m%d-%H%M%S)-$f" || die "pull of $f failed"
    done
    adb shell run-as $PKG sh -c "'rm -f files/pgo/*.profraw'"
    llvm=$(ndk)/toolchains/llvm/prebuilt/darwin-x86_64/bin
    [ -x "$llvm/llvm-profdata" ] || die "no llvm-profdata in the NDK ($llvm)"
    "$llvm/llvm-profdata" merge -o "$PROF/afro.profdata" "$PROF"/raw/*.profraw || die "merge failed"
    echo "pgo: $PROF/afro.profdata from $(ls "$PROF"/raw/*.profraw | wc -l | tr -d ' ') run(s)"
    ;;
use)
    [ -f "$PROF/afro.profdata" ] || die "no $PROF/afro.profdata (pgo.sh pull)"
    # A configure-time switch: reconfigure the normal build with the profile.
    AFRO_PGO=use AFRO_PGO_PROFILE=$PROF/afro.profdata BUILD_ALLOW_FULL=1 zsh "$here/build.sh" --configure || exit $?
    BUILD_ALLOW_FULL=1 zsh "$here/build.sh" || exit $?
    zsh "$here/package_apk.sh"
    ;;
*)
    print -u2 "usage: tools/android/pgo.sh generate | pull | use"; exit 2 ;;
esac
