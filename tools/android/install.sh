#!/bin/zsh
# Installs the APK on the tablet and copies the game into it, holding the
# shared tablet lock for the whole sequence (tools/android/device.sh). From
# the Heavenly Sword port's install.sh.
#
#   tools/android/install.sh              install, then copy what push_data.sh copies
#   tools/android/install.sh --apk-only   install only
#   tools/android/install.sh disc elf     install, then only these parts
#   AFRO_APK=<apk>                        another APK (pgo.sh's instrumented one)
export PATH=/opt/homebrew/bin:$PATH
export AFRO_TOOLKIT=v20
here=${0:A:h}; source "$here/../env.sh"; source "$here/device.sh"
APK=${AFRO_APK:-$AFRO_ROOT/build/android-arm64/afrosamurai.apk}
[ -f "$APK" ] || { print -u2 "install: no $APK (tools/android/package_apk.sh)"; exit 1; }
afro_device_lock "install + copy" || exit 2
trap afro_device_unlock EXIT; trap 'afro_device_unlock; exit 130' INT TERM
echo "install: $APK -> $AFRO_ANDROID_SERIAL"
out=$(adb install -r -g "$APK" 2>&1); rc=$?
print -r -- "$out" | tail -2
if (( rc != 0 )); then
    case $out in
    *INSTALL_FAILED_UPDATE_INCOMPATIBLE*|*signatures\ do\ not\ match*)
        print -u2 "install: the app on the device was signed by another Mac; uninstall it first (its data goes with it)" ;;
    *INSTALL_FAILED_INSUFFICIENT_STORAGE*)
        print -u2 "install: not enough space on the device" ;;
    *INSTALL_FAILED_USER_RESTRICTED*)
        print -u2 "install: the device refused it: turn on \"Install via USB\" in Developer options" ;;
    esac
    exit 1
fi
[ "$1" = "--apk-only" ] && exit 0
exec zsh "$here/push_data.sh" "$@"
