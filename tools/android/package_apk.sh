#!/bin/zsh
# Packs build/android-arm64 into a debug-signed APK without Gradle (the PES
# 2013 port's recipe, through the Heavenly Sword port's package_apk.sh):
# javac (SDL's Java + AfroActivity) -> d8 -> aapt2 link -> native libraries
# stored uncompressed -> zipalign (16 KB pages) -> apksigner.
#
#   tools/android/package_apk.sh            writes build/android-arm64/afrosamurai.apk
#   tools/android/package_apk.sh --install  and installs it (install.sh --apk-only,
#                                           under the shared tablet lock)
#   AFRO_APK_PLACEHOLDER=1 ...              Java only, no native libraries: an APK with the
#                                           same package and key, so push_data.sh (run-as) can
#                                           copy the game while libmain.so is still building
#
#   ANDROID_HOME  the SDK (platforms;android-35, build-tools;35.x); found as build.sh finds it
#   JAVA_HOME     a JDK 17 (default: $AFRO_ANDROID_DEPS/jdk, else Homebrew's openjdk@17)
#
# The APK carries no game data and no keys. It is signed with this Mac's
# ~/.android/debug.keystore (made here if missing), so a rebuilt APK installs
# over the last one and the game's data and saves on the device stay.
export PATH=/opt/homebrew/bin:$PATH
export AFRO_TOOLKIT=v20
here=${0:A:h}; source "$here/../env.sh"
DEPS=${AFRO_ANDROID_DEPS:-}
SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}
[ -z "$SDK" ] && [ -n "$DEPS" ] && [ -d "$DEPS/sdk" ] && SDK=$DEPS/sdk
# A shared fallback is only used when this user owns it and nobody else can
# write to it: its libraries and tools end up inside the APK.
afro_own_dir() {
    [ -d "$1" ] || return 1
    local owner perm
    owner=$(stat -f %Su "$1" 2>/dev/null) && perm=$(stat -f %Lp "$1" 2>/dev/null) || return 1
    [ "$owner" = "$(id -un)" ] && (( (8#$perm & 8#022) == 0 ))
}
[ -z "$SDK" ] && afro_own_dir /Users/Shared/r1android/toolchains/sdk && SDK=/Users/Shared/r1android/toolchains/sdk
[ -z "$SDK" ] && [ -d "$HOME/Android/sdk" ] && SDK=$HOME/Android/sdk
[ -z "$ANDROID_NDK" ] && ANDROID_NDK=${ANDROID_NDK_HOME:-$(print -l $SDK/ndk/*(N/) | tail -1)}
ABUILD=${AFRO_ANDROID_BUILD:-$AFRO_ROOT/build/android-arm64}
SRC=${AFRO_ANDROID_SRC:-}
[ -z "$SRC" ] && [ -n "$DEPS" ] && [ -d "$DEPS/src" ] && SRC=$DEPS/src
[ -z "$SRC" ] && SRC=$HOME/Android/src
SDL2=$(print -l $SRC/SDL2-2.*(N/) | tail -1)
if [ -z "$JAVA_HOME" ]; then
    for j in "$DEPS/jdk/Contents/Home" "$DEPS/jdk" /opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home; do
        [ -n "$j" ] && [ -x "$j/bin/javac" ] && { JAVA_HOME=$j; break; }
    done
fi
export JAVA_HOME PATH=$JAVA_HOME/bin:$PATH
BT=$(print -l $SDK/build-tools/*(N/) | tail -1)
JAR=$(print -l $SDK/platforms/android-*/android.jar(N) | tail -1)
LLVM=$ANDROID_NDK/toolchains/llvm/prebuilt/darwin-x86_64
APP=$AFRO_ROOT/android/app

die() { print -u2 "package: $*"; exit 1; }
[ -x "$JAVA_HOME/bin/javac" ] || die "no JDK 17 (JAVA_HOME=...)"
[ -n "$BT" ] && [ -f "$JAR" ] || die "no build-tools/platform in $SDK"
PH=${AFRO_APK_PLACEHOLDER:-}
if [ -z "$PH" ]; then
    [ -f "$ABUILD/port/libmain.so" ] || die "no $ABUILD/port/libmain.so (tools/android/build.sh)"
    [ -f "$ABUILD/sdl2/libSDL2.so" ] || die "no libSDL2.so"
fi
[ -d "$SDL2/android-project/app/src/main/java/org/libsdl/app" ] || die "no SDL2 Java sources under $SRC"

out=$ABUILD/apk; rm -rf "$out"; mkdir -p "$out/classes" "$out/stage/lib/arm64-v8a"

echo "package: java"
javac -nowarn --release 11 -encoding UTF-8 -cp "$JAR" -d "$out/classes" \
    $SDL2/android-project/app/src/main/java/org/libsdl/app/*.java \
    $APP/java/io/github/afrosamurairecomp/*.java 2> "$out/javac.log" || { cat "$out/javac.log"; die "javac failed"; }
"$BT/d8" --release --min-api 31 --lib "$JAR" --output "$out/stage" $(find "$out/classes" -name '*.class') \
    || die "d8 failed"

echo "package: resources"
"$BT/aapt2" compile --dir "$APP/res" -o "$out/res.zip" || die "aapt2 compile failed"
"$BT/aapt2" link -o "$out/base.apk" -I "$JAR" --manifest "$APP/AndroidManifest.xml" \
    --min-sdk-version 31 --target-sdk-version 35 --debug-mode "$out/res.zip" || die "aapt2 link failed"

if [ -z "$PH" ]; then
    echo "package: native libraries (stripped copies; the unstripped ones stay in $ABUILD for ndk-stack)"
    "$LLVM/bin/llvm-strip" --strip-unneeded -o "$out/stage/lib/arm64-v8a/libmain.so" "$ABUILD/port/libmain.so" || die "strip libmain.so failed"
    "$LLVM/bin/llvm-strip" --strip-unneeded -o "$out/stage/lib/arm64-v8a/libSDL2.so" "$ABUILD/sdl2/libSDL2.so" || die "strip libSDL2.so failed"
    cp "$LLVM/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so" "$out/stage/lib/arm64-v8a/"
    # FFmpeg for PAMF movies (H.264), dlopen'd by name (afro_android.cpp), as
    # in the Heavenly Sword port. Afro Samurai's movies seen so far are Bink,
    # decoded by the game's own lifted code; without FFmpeg a PAMF movie, if
    # the game has one, is skipped.
    FF=${AFRO_FFMPEG_ANDROID:-}
    [ -z "$FF" ] && [ -n "$DEPS" ] && [ -d "$DEPS/ffmpeg" ] && FF=$DEPS/ffmpeg
    [ -z "$FF" ] && afro_own_dir /Users/Shared/r1android/ffmpeg-android && afro_own_dir /Users/Shared/r1android/ffmpeg-android/lib && FF=/Users/Shared/r1android/ffmpeg-android
    if [ -f "$FF/lib/libavcodec.so" ] && [ -f "$FF/lib/libavutil.so" ]; then
        for l in libavcodec.so libavutil.so; do
            "$LLVM/bin/llvm-strip" --strip-unneeded -o "$out/stage/lib/arm64-v8a/$l" "$FF/lib/$l" || die "strip $l failed"
        done
    else
        echo "package: no FFmpeg for Android (AFRO_FFMPEG_ANDROID): the PAMF movies will be skipped"
    fi
else
    echo "package: PLACEHOLDER (no native libraries; it cannot run the game)"
fi

cp "$out/base.apk" "$out/unaligned.apk"
( cd "$out/stage" && zip -q "$out/unaligned.apk" classes.dex && \
  { [ -n "$(ls lib/arm64-v8a)" ] && zip -q -0 -r "$out/unaligned.apk" lib || true; } ) \
    || die "zip failed"
"$BT/zipalign" -P 16 -f 4 "$out/unaligned.apk" "$out/aligned.apk" || die "zipalign failed"

ks=$HOME/.android/debug.keystore
if [ ! -f "$ks" ]; then
    mkdir -p "$HOME/.android"
    keytool -genkeypair -keystore "$ks" -storepass android -keypass android -alias androiddebugkey \
        -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1 \
        || die "keytool failed"
fi
apk=$ABUILD/afrosamurai${PH:+-placeholder}.apk
"$BT/apksigner" sign --ks "$ks" --ks-pass pass:android --key-pass pass:android --out "$apk" "$out/aligned.apk" \
    || die "apksigner failed"
"$BT/apksigner" verify "$apk" || die "the signed APK does not verify"
"$BT/zipalign" -c -P 16 4 "$apk" || die "the APK is not 16 KB aligned"
echo "package: $apk ($(du -h "$apk" | cut -f1))"

if [ "$1" = "--install" ]; then
    # Through install.sh, which holds the shared tablet lock (device.sh): a
    # bare adb install would run over another port's test.
    AFRO_APK=$apk exec zsh "$here/install.sh" --apk-only
fi
