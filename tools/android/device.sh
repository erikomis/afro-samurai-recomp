#!/bin/zsh
# Sourced by the Android scripts: which device, and the lock the ports that
# share one tablet take before using it (the GTA2 port's device_lock, same
# directory and owner format). Copied from the Heavenly Sword port's
# tools/android/device.sh with the names changed (hs_ -> afro_, HS_ -> AFRO_,
# owner tag "afro-samurai"); the protocol is the same, so the ports keep
# seeing each other: /Users/Shared/r1android/device-<serial>.lock, its .want
# queue file, the 15 min stale rule, the 120 s livelock guard.
# One rule added here: a lock whose owner line starts with "erik" (the
# owner holding the tablet by hand) is never taken over, stale or not.
#
# A test run, an install or a copy holds it; a stale lock (its pid gone) is
# taken over.
#
#   AFRO_ANDROID_SERIAL   the device (default: the only one adb lists)
#   AFRO_DEVICE_LOCK_WAIT seconds to wait for another port's lock (default 600)
afro_adb_serial() {
    [ -n "$AFRO_ANDROID_SERIAL" ] && { print -r -- $AFRO_ANDROID_SERIAL; return; }
    local s=(${(f)"$(adb devices 2>/dev/null | awk 'NR>1 && $2=="device" {print $1}')"})
    (( ${#s} == 1 )) && print -r -- $s[1]
}
afro_device_lock() {   # <what>
    local what=$1 max=${AFRO_DEVICE_LOCK_WAIT:-600} waited=0 owner pid
    # A script started by one that holds the lock (AFRO_DEVICE_LOCK_HELD) runs
    # under it: no second wait for itself.
    if [ -n "$AFRO_DEVICE_LOCK_HELD" ]; then
        export AFRO_ANDROID_SERIAL=${AFRO_ANDROID_SERIAL:-$(afro_adb_serial)} ANDROID_SERIAL=${AFRO_ANDROID_SERIAL:-$(afro_adb_serial)}
        # Reached through exec (install.sh -> push_data.sh) it is the same pid:
        # the caller's own afro_device_unlock trap releases it at the end.
        return 0
    fi
    local serial=$(afro_adb_serial)
    [ -n "$serial" ] || { print -u2 "device: no single device on adb (USB debugging on, this Mac allowed; AFRO_ANDROID_SERIAL=... for several)"; return 1; }
    export AFRO_ANDROID_SERIAL=$serial ANDROID_SERIAL=$serial
    # Battery gate (2026-12-22: back-to-back runs from several ports drained
    # the tablet on its charger until it shut down, and every run queued
    # meanwhile failed). Below AFRO_BATTERY_MIN % (default 25) wait for it to
    # charge before queueing for the tablet at all.
    local lvl
    while lvl=$(adb -s $serial shell dumpsys battery 2>/dev/null | awk '/^ *level:/ {print $2; exit}' | tr -d '\r') &&
          [[ $lvl == <-> ]] && (( lvl < ${AFRO_BATTERY_MIN:-25} )); do
        (( waited >= max )) && { print -u2 "device: battery at ${lvl}% for ${max} s"; return 1; }
        (( waited % 300 == 0 )) && print -u2 "device: battery at ${lvl}%, waiting for ${AFRO_BATTERY_MIN:-25}%"
        sleep 60; (( waited += 60 ))
    done
    AFRO_DEVICE_LOCK=/Users/Shared/r1android/device-$serial.lock
    mkdir -p /Users/Shared/r1android 2>/dev/null
    afro_own_path /Users/Shared/r1android || {
        print -u2 "device: /Users/Shared/r1android is not this user's alone (a symlink, another owner, or writable by others)"; return 1; }
    # The queue between ports: a waiting port keeps <lock>.want fresh with its
    # owner line, and a port about to take the lock first waits while another
    # port's .want is under 6 min old (and its pid alive). Back-to-back runs
    # from one port then leave the tablet to the port queued behind them.
    # The shared queue file is <lock>.want (device-<serial>.lock.want, what
    # the other ports write and read). This script used to write and read
    # device-<serial>.want instead, so it never saw another port waiting and
    # took the tablet back-to-back over them. Both are honoured; ours is
    # written to the shared name.
    local want=$AFRO_DEVICE_LOCK.want old_want=${AFRO_DEVICE_LOCK%.lock}.want me_tag="afro-samurai $what pid $$ "
    # declared once, outside the loop: zsh prints a variable that "local"
    # meets again with a value, which flooded the waiters' logs
    local free_for=0 wf wline wpid wage queued better age wtier
    # The owner's tablet priority (2026-12-23,
    # /Users/Shared/r1android/device-priority.txt): games closest to a
    # steady 30 go first. A fresh waiter of a better tier is always deferred
    # to, even with the lock free (no 120 s fallback); a waiter of a worse
    # tier is not deferred to. The file is read as data (tier, tag regexes);
    # nothing shared is sourced.
    local prio_file=/Users/Shared/r1android/device-priority.txt
    afro_prio_tier() {
        [ -f $prio_file ] || { echo 9; return; }
        awk -v t="$1" '$1 ~ /^[0-9]+$/ { for (i = 2; i <= NF; i++) if (t ~ ("^" $i "$")) { print $1; f = 1; exit } }
                       END { if (!f) print 9 }' $prio_file
    }
    local my_tier=$(afro_prio_tier afro-samurai)
    while true; do
        queued="" better=""
        for wf in ${AFRO_DEVICE_LOCK%.lock}*want*(N.); do
            wline=$(cat "$wf" 2>/dev/null)
            [ -n "$wline" ] && [[ $wline != *"pid $$ "* ]] || continue
            wpid=$(print -r -- "$wline" | grep -o 'pid [0-9]*' | tail -1 | cut -d' ' -f2)
            wage=$(( $(date +%s) - $(stat -f %m "$wf" 2>/dev/null || echo 0) ))
            (( wage < 360 )) || continue
            wtier=$(afro_prio_tier "${wline%% *}")
            if (( wtier < my_tier )); then better=$wline; break; fi
            (( wtier > my_tier )) && continue
            if [[ $wpid == <-> ]] && kill -0 $wpid 2>/dev/null; then queued=$wline; fi
        done
        if [ -n "$better" ]; then
            free_for=0
            (( waited >= max )) && { print -u2 "device: a better-tier port waited ${max} s: $better"; return 1; }
            (( waited == 0 )) && print -u2 "device: priority: a better-tier port is waiting, deferring: $better"
            [[ -L $want ]] || print -r -- "$me_tag$(date '+%Y-%m-%d %H:%M:%S')" > "$want"
            sleep 5; (( waited += 5 )); continue
        fi
        # Livelock guard (the rule the ports agreed on 2026-12-22, after ~3 h
        # with the lock free and every port deferring to another's fresh
        # .want): if the lock has been absent for 120 s in a row while this
        # script defers, everyone is deferring, so stop deferring and take it
        # (mkdir is atomic; a real next waiter takes a free lock in seconds).
        if [ -n "$queued" ]; then
            if [ -d "$AFRO_DEVICE_LOCK" ]; then free_for=0; else (( free_for += 5 )); fi
            if (( free_for < 120 )); then
                (( waited >= max )) && { print -u2 "device: queued behind ${max} s: $queued"; return 1; }
                (( waited == 0 )) && print -u2 "device: another port is queued first: $queued"
                sleep 5; (( waited += 5 )); continue
            fi
            print -u2 "device: the lock has been free for ${free_for} s with everyone deferring; taking it"
        fi
        mkdir "$AFRO_DEVICE_LOCK" 2>/dev/null && break
        [[ -L $want ]] || print -r -- "$me_tag$(date '+%Y-%m-%d %H:%M:%S')" > "$want"
        owner=$(cat "$AFRO_DEVICE_LOCK/owner" 2>/dev/null)
        pid=$(print -r -- "$owner" | grep -o 'pid [0-9]*' | tail -1 | cut -d' ' -f2)
        # Stale only when its pid is gone AND the owner file is over 15 min
        # old, the rule the ports sharing this tablet agreed on: a holder that
        # is releasing, or has just taken it, is never broken.
        age=$(( $(date +%s) - $(stat -f %m "$AFRO_DEVICE_LOCK/owner" 2>/dev/null || date +%s) ))
        # Never take over a lock whose owner line starts with "erik": the
        # tablet is being held by hand, whatever its pid says.
        if [[ $owner != erik* ]] && [[ $pid == <-> ]] && ! kill -0 $pid 2>/dev/null && (( age > 900 )); then
            print -u2 "device: $AFRO_DEVICE_LOCK ($owner) is stale: taken over"
            rm -f "$AFRO_DEVICE_LOCK/owner"; rmdir "$AFRO_DEVICE_LOCK" 2>/dev/null; continue
        fi
        (( waited >= max )) && { print -u2 "device: held for ${max} s by: $owner"; return 1; }
        (( waited == 0 )) && print -u2 "device: waiting for the tablet, in use by: $owner"
        sleep 5; (( waited += 5 ))
    done
    grep -qF "pid $$ " "$want" 2>/dev/null && rm -f "$want"
    grep -qF "pid $$ " "$old_want" 2>/dev/null && rm -f "$old_want"
    AFRO_DEVICE_LOCK_OWNER="afro-samurai $what pid $$"
    print -r -- "$AFRO_DEVICE_LOCK_OWNER $(date '+%Y-%m-%d %H:%M:%S')" > "$AFRO_DEVICE_LOCK/owner"
    # Twice a take was undone seconds later: the port that had just let go
    # was still releasing (rm owner; rmdir) and removed this fresh lock, and a
    # third port then launched over the run. Settle, then check it is ours.
    sleep 10
    if ! grep -qF "pid $$ " "$AFRO_DEVICE_LOCK/owner" 2>/dev/null; then
        print -u2 "device: the lock was taken from under this take; waiting again"
        (( waited += 10 ))
        afro_device_lock "$what"; return
    fi
    export AFRO_DEVICE_LOCK_HELD=1 AFRO_DEVICE_LOCK
    # Keep the owner file fresh, and say so loudly if the lock is gone while
    # held (another port's release racing this take removed it once, and a
    # second port then ran over a probe).
    local me=$$ L=$AFRO_DEVICE_LOCK O=$AFRO_DEVICE_LOCK_OWNER
    ( while kill -0 $me 2>/dev/null; do
          sleep 20
          kill -0 $me 2>/dev/null || break
          if [ -d "$L" ]; then
              grep -qF "pid $me " "$L/owner" 2>/dev/null && print -r -- "$O $(date '+%Y-%m-%d %H:%M:%S')" > "$L/owner"
          elif mkdir "$L" 2>/dev/null; then
              print -r -- "$O $(date '+%Y-%m-%d %H:%M:%S')" > "$L/owner"
              print -u2 "device: WARNING: the tablet lock vanished while held; taken back"
          else
              print -u2 "device: WARNING: the tablet lock was lost to: $(cat "$L/owner" 2>/dev/null)"
          fi
      done ) &!
    AFRO_DEVICE_LOCK_KEEPER=$!
    # No trap here: in zsh an EXIT trap set inside a function fires when the
    # function returns, which released the lock the moment it was taken and
    # let the other ports run over this one's tests. Each script sets
    #     trap afro_device_unlock EXIT; trap 'afro_device_unlock; exit 130' INT TERM
    # at its top level right after this call.
}
# Release: only a lock whose owner file still names this process.
afro_device_unlock() {
    [ -n "$AFRO_DEVICE_LOCK_KEEPER" ] && kill $AFRO_DEVICE_LOCK_KEEPER 2>/dev/null
    if [ -n "$AFRO_DEVICE_LOCK" ] && grep -qF "pid $$ " "$AFRO_DEVICE_LOCK/owner" 2>/dev/null; then
        rm -f "$AFRO_DEVICE_LOCK/owner"; rmdir "$AFRO_DEVICE_LOCK" 2>/dev/null
    fi
}
