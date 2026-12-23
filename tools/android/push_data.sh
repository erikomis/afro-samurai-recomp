#!/bin/zsh
# Copies the owner's own game into the Android app's internal storage over
# adb, streamed as tar straight from the mounted disc image (nothing is staged
# on the Mac's disk). Needs the debug APK installed (run-as). The PES 2013
# port's recipe, through the Heavenly Sword port's push_data.sh.
#
# What tools/run.sh puts together on the Mac, sent to the device:
#   disc      the ISO's PS3_DISC.SFB and PS3_GAME (tools/mount.sh mounts it
#             read-only at $AFRO_MOUNT if it is not mounted yet)
#   elf       the decrypted EBOOT ($AFRO_EBOOT, game/EBOOT.elf)
#   input     the port's controls (port/input.toml)
#   saves     rpcs3/dev_hdd0/home/00000001/savedata
#   flash     the RPCS3 firmware tree, if installed (FMOD may load its MP3
#             codec from /dev_flash)
#   settings  only when named: the in-game menu's rpcs3/overlay.ini and the
#             bindings it saved (rpcs3/input.toml), which on the Mac are
#             mostly keyboard bindings
#
#   tools/android/push_data.sh            disc elf input saves flash
#   tools/android/push_data.sh disc       only the disc
#   parts: disc elf input saves flash settings   (any of them, in any order)
#
# Layout on the device: see port/afro_android.cpp.
export PATH=/opt/homebrew/bin:$PATH
export AFRO_TOOLKIT=v20
here=${0:A:h}; source "$here/../env.sh"; source "$here/device.sh"
PKG=io.github.afrosamurairecomp
FLASH=${PS3_DEV_FLASH:-$HOME/Library/Application Support/rpcs3/dev_flash}
SAVES=${AFRO_SAVES:-$AFRO_ROOT/rpcs3/dev_hdd0/home/00000001/savedata}
DISC=${PS3_VFS_DISC:-$AFRO_MOUNT}
if (( $# )); then parts=("$@"); else parts=(disc elf input saves flash); fi

die() { print -u2 "push: $*"; exit 1; }
afro_device_lock "copy ${parts[*]}" || exit 2
trap afro_device_unlock EXIT; trap 'afro_device_unlock; exit 130' INT TERM
adb shell run-as $PKG true 2>/dev/null || die "$PKG is not installed as a debug APK (tools/android/install.sh --apk-only)"

on_dev() { adb shell run-as $PKG sh -c "'$1'"; }
# tar from a host directory into files/<dest> on the device
send() {
    local from=$1 dest=$2; shift 2
    echo "push: $from -> files/$dest"
    on_dev "mkdir -p files/$dest"
    python3 -I "$here/tar_stream.py" "$from" "$@" \
        | adb exec-in run-as $PKG sh -c "tar -xf - -C files/$dest" || die "copy of $from failed"
}

free_kb=$(adb shell df -k /data | awk 'NR==2{print $4}')
echo "push: device has $((free_kb / 1024 / 1024)) GB free in /data"

for p in $parts; do
    case $p in
    disc)
        if [ ! -d "$DISC/PS3_GAME" ]; then
            zsh "$here/../mount.sh" || die "no disc: put your Afro Samurai image behind game_iso/ (tools/mount.sh)"
            DISC=$AFRO_MOUNT
        fi
        need=$(du -sk "$DISC/PS3_GAME" | cut -f1)
        [ "$free_kb" -gt $((need + 2*1024*1024)) ] || \
            die "not enough space on the device: the disc needs $((need / 1024 / 1024 + 2)) GB, $((free_kb / 1024 / 1024)) GB free"
        send "$DISC" disc PS3_DISC.SFB PS3_GAME ;;
    elf)
        [ -f "$AFRO_EBOOT" ] || die "no decrypted EBOOT at $AFRO_EBOOT: set the game up on the Mac first (tools/install.sh)"
        send "${AFRO_EBOOT:h}" elf "${AFRO_EBOOT:t}"
        [ "${AFRO_EBOOT:t}" = EBOOT.elf ] || on_dev "mv files/elf/${AFRO_EBOOT:t} files/elf/EBOOT.elf" ;;
    input)
        send "$AFRO_ROOT/port" . input.toml ;;
    saves)
        [ -d "$SAVES" ] && send "$SAVES" rpcs3/dev_hdd0/home/00000001/savedata . \
            || echo "push: no saves at $SAVES, skipped" ;;
    flash)
        [ -d "$FLASH/sys" ] && send "$FLASH" dev_flash sys || echo "push: no dev_flash, skipped" ;;
    settings)
        files=(); for f in overlay.ini input.toml; do [ -f "$AFRO_ROOT/rpcs3/$f" ] && files+=$f; done
        (( ${#files} )) && send "$AFRO_ROOT/rpcs3" rpcs3 $files || echo "push: no rpcs3/overlay.ini or rpcs3/input.toml, skipped" ;;
    *) die "unknown part $p (disc elf input saves flash settings)" ;;
    esac
done
on_dev "du -sh files/* 2>/dev/null"
