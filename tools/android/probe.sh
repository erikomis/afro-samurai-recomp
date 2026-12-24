#!/bin/zsh
# A timed test run on the tablet, the Android twin of tools/probe.sh: holds the
# shared tablet lock, starts the game, takes a screenshot every PROBE_SNAP
# seconds, and keeps the game's own log and logcat. From the Heavenly Sword
# port's tools/android/probe.sh (its notes about past runs are HS's).
#
#   tools/android/probe.sh <label> <seconds> [VAR=value ...]
#
# VAR=value pairs go into the app's env.txt for this run only (the previous
# env.txt is put back afterwards). Writes cache/android-probe/<label>.log (the
# game's stdout/stderr), <label>.logcat, <label>_t<sec>.png and
# <label>.meta.txt (APK and libmain.so hashes, the device).
#
#   PROBE_SNAP=<n>   screenshot interval in seconds (default 30; 0 = only at the end)
#   PROBE_VIDEO=<at>:<dur>  also record the screen from <at> s for <dur> s
#                    (screenrecord, at most 180) into <label>.mp4. Judge visual
#                    bugs from that, frame by frame, not from the stills: a
#                    blink lasts a frame or two (/Users/Shared/r1sweep/tools/flicker_scan.py).
#   PROBE_TOP="<s> <s> ..."  per-thread CPU (top -H) at these seconds -> <label>.top
#   PROBE_PERF=<at>:<dur>    a simpleperf CPU profile from <at> s for <dur> s,
#                    reported on the Mac against the unstripped libraries
#                    -> <label>.perf.txt (by thread, then by symbol)
#   PROBE_PERF_G=1   record call stacks too (frame pointers), for who calls what
#   PROBE_PERF_G=dwarf  the same through DWARF unwinding: the build omits frame
#                    pointers, so fp stacks end at the first frame (heavier:
#                    keep the window short and the rate lower, PROBE_PERF_HZ)
#   PROBE_PERF_HZ=<n>  samples per second (default 1000)
#   PROBE_PERF_OFFCPU=1  count time off the CPU as well (--trace-offcpu): where
#                    a thread blocks, not only where it runs; needs PROBE_PERF_G
export PATH=/opt/homebrew/bin:$PATH
export AFRO_TOOLKIT=v20
here=${0:A:h}; source "$here/../env.sh"; source "$here/device.sh"
PKG=io.github.afrosamurairecomp
label=${1:?label}; secs=${2:?seconds}; shift 2
out=$AFRO_ROOT/cache/android-probe; mkdir -p "$out"
snap=${PROBE_SNAP:-30}

# Thermal gate (R1's finding, 2026-12-24, relayed by PES): back-to-back holds
# leave the tablet capped (cpu7 scaling_max_freq 2400000 of 3206400, battery
# 42 C) while the CPU sensor cools in seconds, so such runs are not comparable.
# R1 then saw the big cores (cpu2-4) capped at 2611200/2323200 of 3014400
# with cpu7 at its max and ThermalStatus 0, and fps following the cap; so
# every cpu is checked. Wait, without the lock, for: no cpu's
# scaling_max_freq below its cpuinfo_max_freq, battery < 37.0 C and the
# hottest CPU sensor < 55 C. PROBE_THERMAL_GATE=0 skips it; it gives up
# after 40 min and runs anyway (the note says "throttled run").
gate_note="thermal gate off"
if [ "${PROBE_THERMAL_GATE:-1}" = 1 ]; then
    tg0=$(date +%s)
    while :; do
        bt=$(adb shell dumpsys battery 2>/dev/null | awk '/^ *temperature:/{print $2}')
        caps=$(adb shell 'for c in /sys/devices/system/cpu/cpu[0-9]*; do m=$(cat $c/cpufreq/scaling_max_freq); x=$(cat $c/cpufreq/cpuinfo_max_freq); [ "$m" = "$x" ] || echo -n "${c##*/}:$m "; done; echo ok' 2>/dev/null | tr -d '\r')
        ct=$(adb shell 'dumpsys thermalservice | sed -n "/Current temperatures from HAL/,/Current cooling devices/p"' 2>/dev/null | tr -d '\r' |
             awk '/Temperature\{/ && /mName=CPU/ { v=$0; sub(/.*mValue=/, "", v); sub(/,.*/, "", v); if (m == "" || v+0 > m) m = v+0 } END { if (m != "") printf "%d", m }')
        if [ -n "$bt" ] && [ "$bt" -lt 370 ] && [ "$caps" = ok ] && [ -n "$ct" ] && [ "$ct" -lt 55 ]; then
            gate_note="thermal gate ok: battery ${bt} cpu ${ct}C no cap"; break
        fi
        if (( $(date +%s) - tg0 >= 2400 )); then
            gate_note="thermal gate GAVE UP after 40 min: battery ${bt:-?} cpu ${ct:-?}C caps ${caps:-?} (throttled run)"; break
        fi
        echo "probe: thermal wait: battery ${bt:-?} cpu ${ct:-?}C caps ${caps:-?} $(date +%T)"
        sleep 60
    done
fi
echo "probe: $gate_note $(date +%T)"
afro_device_lock "probe $label ${secs}s" || exit 2
trap afro_device_unlock EXIT; trap 'afro_device_unlock; exit 130' INT TERM
adb shell run-as $PKG true 2>/dev/null || { print -u2 "probe: $PKG is not installed (tools/android/install.sh)"; exit 1; }

{
    echo "label $label, ${secs}s, $(date '+%Y-%m-%d %H:%M:%S')"
    echo "device $(adb shell getprop ro.product.model | tr -d '\r') android $(adb shell getprop ro.build.version.release | tr -d '\r')"
    apk=$AFRO_ROOT/build/android-arm64/afrosamurai.apk
    [ -f "$apk" ] && echo "apk $(shasum -a 256 "$apk" | cut -c1-16) $(stat -f %Sm "$apk")"
    so=$AFRO_ROOT/build/android-arm64/port/libmain.so
    [ -f "$so" ] && echo "libmain.so $(shasum -a 256 "$so" | cut -c1-16)"
    echo "env: $*"
} > "$out/$label.meta.txt"

on_dev() { adb shell run-as $PKG sh -c "'$1'"; }
on_dev "[ -f files/env.txt ] && cp files/env.txt files/env.txt.probe-saved; : > files/env.txt.new"
for kv in "$@"; do
    printf '%s\n' "$kv" | adb exec-in run-as $PKG sh -c "cat >> files/env.txt.new"
done
on_dev "cat files/env.txt.probe-saved 2>/dev/null > files/env.txt; cat files/env.txt.new >> files/env.txt; rm files/env.txt.new"

adb shell am force-stop $PKG
# Other ports' games stopped too: one left in front keeps the surface and this
# run measures nothing (R2's 2026-12-24 04:46 hold, inF2 still in front;
# PES's run2.sh does the same). Keeps com.recomp.toolchain, non-recomp apps
# and the Punisher package, which the tablet rules say never to touch.
for op in $(adb shell pm list packages | tr -d '\r' | sed -n 's/^package://p' | grep -E 'recomp|erikomis' | grep -v toolchain | grep -vx io.github.erikomis.punisher | grep -vx "$PKG"); do
    adb shell am force-stop $op
done
adb logcat -c
adb logcat -v time > "$out/$label.logcat" 2>/dev/null &
lc=$!
restore() {
    kill $lc 2>/dev/null
    adb shell am force-stop $PKG
    # The launcher in front again: other ports' scripts refuse to start over
    # a foreign app.
    adb shell input keyevent KEYCODE_HOME
    [ -n "${stay_prev:-}" ] && adb shell settings put global stay_on_while_plugged_in "$stay_prev"
    on_dev "if [ -f files/env.txt.probe-saved ]; then mv files/env.txt.probe-saved files/env.txt; else rm -f files/env.txt; fi"
}
trap 'restore; afro_device_unlock' EXIT; trap 'restore; afro_device_unlock; exit 130' INT TERM

# The screen on and unlocked for the whole run: with the display asleep the
# activity never gets a surface, the renderer never opens its window, and the
# game only waits for a present that never comes (Heavenly Sword's ch1e/ch1f
# runs: black, and read at first as a 0.2 fps regression). The previous stay-on setting is
# put back by restore().
stay_prev=$(adb shell settings get global stay_on_while_plugged_in | tr -d '\r')
adb shell svc power stayon true
adb shell input keyevent KEYCODE_WAKEUP
adb shell wm dismiss-keyguard 2>/dev/null
for i in {1..20}; do
    adb shell dumpsys power | grep -q "mWakefulness=Awake" && \
        ! adb shell dumpsys window | grep -q "isKeyguardShowing=true" && break
    sleep 0.5
done
adb shell am start -n $PKG/.AfroActivity >/dev/null
echo "probe: $label started for ${secs}s"
if [ -n "${PROBE_VIDEO:-}" ]; then
    v_at=${PROBE_VIDEO%%:*}; v_dur=${PROBE_VIDEO#*:}; (( v_dur > 180 )) && v_dur=180
    ( sleep $v_at; adb shell screenrecord --size ${PROBE_VIDEO_SIZE:-1752x1096} --time-limit $v_dur --bit-rate 20M /sdcard/afro_probe.mp4 >/dev/null 2>&1
      adb pull /sdcard/afro_probe.mp4 "$out/$label.mp4" >/dev/null 2>&1; adb shell rm -f /sdcard/afro_probe.mp4 ) &
    vid=$!
fi
if [ -n "${PROBE_PERF:-}" ] && (( ${PROBE_PERF%%:*} >= secs )); then
    # Nothing would watch the game past the end of the run: a profile still
    # to start then waited forever for a game that had died meanwhile,
    # holding the tablet (simpleperf --app waits for the app to appear).
    echo "probe: PROBE_PERF starts at ${PROBE_PERF%%:*}s, after this ${secs}s run ends; no profile"
elif [ -n "${PROBE_PERF:-}" ]; then
    p_at=${PROBE_PERF%%:*}; p_dur=${PROBE_PERF#*:}
    ( sleep $p_at
      adb shell simpleperf record --app $PKG -e cpu-clock -f ${PROBE_PERF_HZ:-1000} --duration $p_dur ${PROBE_PERF_G:+--call-graph ${${PROBE_PERF_G:#dwarf}:+fp}${${(M)PROBE_PERF_G:#dwarf}:+dwarf}} ${PROBE_PERF_OFFCPU:+--trace-offcpu} \
          -o /data/local/tmp/afro_perf.data > "$out/$label.perf.rec" 2>&1
      adb pull /data/local/tmp/afro_perf.data "$out/$label.perf.data" >/dev/null 2>&1
      adb shell rm -f /data/local/tmp/afro_perf.data ) &
    perfjob=$!
fi
# Heat next to fps: the tablet reaches ~105 C on its CPU cores within a
# minute of play and throttles, so a frame rate means little without the
# temperatures and clocks it was measured at. Every PROBE_THERMAL seconds
# (default 5, 0 = off): the hottest CPU and GPU sensor, skin and battery
# temperatures, the battery current/voltage the thermal HAL reports (ibat,
# vbat: net battery flow, near zero on a charger at 100%, so not the
# game's draw; sysfs current_now is not readable without root) and each
# cpufreq policy's current clock in MHz. One adb call per sample. The
# values come from the HAL's live block: the "Cached temperatures" block
# above it holds whatever was last broadcast and can stay put for minutes.
th_every=${PROBE_THERMAL:-5}
if (( th_every > 0 )); then
    echo "t,cpu_max_c,gpu_max_c,skin_c,batt_c,ibat_a,vbat_v,mhz_by_policy" > "$out/$label.thermal.csv"
    ( t0=$SECONDS
      while sleep $th_every && kill -0 $$ 2>/dev/null; do
          s=$(adb shell 'dumpsys thermalservice | sed -n "/Current temperatures from HAL/,/Current cooling devices/p" | grep "Temperature{"; for p in /sys/devices/system/cpu/cpufreq/policy*; do echo "freq ${p##*policy} $(cat $p/scaling_cur_freq)"; done' 2>/dev/null | tr -d '\r') || continue
          echo "$s" | awk -v t=$((SECONDS - t0)) '
              /Temperature\{/ { v=$0; sub(/.*mValue=/, "", v); sub(/,.*/, "", v); n=$0; sub(/.*mName=/, "", n); sub(/,.*/, "", n)
                  if (n ~ /^CPU/ && (cpu == "" || v+0 > cpu)) cpu = v+0
                  else if (n ~ /^GPU/ && (gpu == "" || v+0 > gpu)) gpu = v+0
                  else if (n == "skin") skin = v; else if (n == "battery") bat = v
                  else if (n == "ibat") ib = v; else if (n == "vbat") vb = v }
              /^freq / { f = f (f == "" ? "" : "/") int($3 / 1000) }
              END { if (cpu != "") printf "%d,%s,%s,%s,%s,%s,%s,%s\n", t, cpu, gpu, skin, bat, ib, vb, f }'
      done >> "$out/$label.thermal.csv" ) &
    thjob=$!
fi
top_at=(${=PROBE_TOP:-})
: > "$out/$label.top"
t=0; win_ok=0
while (( t < secs )); do
    step=$(( snap > 0 && snap < secs - t ? snap : secs - t ))
    sleep $step; (( t += step ))
    if (( snap > 0 || t >= secs )); then
        adb exec-out screencap -p > "$out/${label}_t${t}.png" 2>/dev/null
    fi
    pid=$(adb shell pidof $PKG | tr -d '\r')
    if [ -z "$pid" ]; then
        echo "probe: the game is not running at ${t}s"
        # simpleperf --app would wait for it forever, holding the tablet.
        for j in ${perfjob:-} ${vid:-}; do pkill -P $j 2>/dev/null; kill $j 2>/dev/null; done
        adb shell pkill -f "simpleperf record" 2>/dev/null
        break
    fi
    for ta in $top_at; do
        if (( ta > t - step && ta <= t )); then
            { echo "== ${t}s"; adb shell top -H -b -n 1 -m 25 -p $pid 2>/dev/null; } >> "$out/$label.top"
        fi
    done
    top=$(adb shell dumpsys activity activities 2>/dev/null | grep -m1 -E "mResumedActivity|topResumedActivity" | tr -d '\r')
    case $top in *$PKG*|"") ;; *) echo "probe: at ${t}s another app is in front: $top";; esac
    adb shell dumpsys power | grep -q "mWakefulness=Awake" || echo "probe: at ${t}s the screen is asleep"
    if (( t >= 30 && ! win_ok )); then
        if on_dev "grep -q \"Vulkan backend init OK\" files/log/boot-last.log"; then win_ok=1
        else echo "probe: WARNING at ${t}s the renderer has not opened its window (screen off or locked?): this run measures nothing"; win_ok=1
        fi
    fi
done
[ -n "${thjob:-}" ] && { kill $thjob 2>/dev/null; wait $thjob 2>/dev/null; }
if [ -n "${perfjob:-}" ]; then
    wait $perfjob 2>/dev/null
    if [ -s "$out/$label.perf.data" ]; then
        # The first simpleperf found, the user's own SDKs first, and only one
        # that this user owns and nobody else can write to, all the way up
        # (the shared one in /Users/Shared included).
        own_path() {
            local p=$1 owner perm
            while [ -n "$p" ] && [ "$p" != / ]; do
                owner=$(stat -f %Su "$p" 2>/dev/null) && perm=$(stat -f %Lp "$p" 2>/dev/null) || return 1
                [ "$owner" = "$(id -un)" ] && (( (8#$perm & 8#022) == 0 )) || return 1
                p=${p:h}
                case $p in /Users/Shared|/Users|/Users/$(id -un)) return 0 ;; esac
            done
        }
        sp=
        for c in ${ANDROID_HOME:-/nonexistent}/ndk/*/simpleperf/bin/darwin/x86_64/simpleperf(N) \
                 ${AFRO_ANDROID_DEPS:-/nonexistent}/sdk/ndk/*/simpleperf/bin/darwin/x86_64/simpleperf(N) \
                 /Users/Shared/r1android/toolchains/sdk/ndk/*/simpleperf/bin/darwin/x86_64/simpleperf(N); do
            own_path "$c" && { sp=$c; break; }
        done
        if [ -n "$sp" ]; then
            { "$sp" report -i "$out/$label.perf.data" --symdir "$AFRO_ROOT/build/android-arm64" --sort comm 2>/dev/null | head -40
              echo; "$sp" report -i "$out/$label.perf.data" --symdir "$AFRO_ROOT/build/android-arm64" --sort comm,symbol 2>/dev/null | head -80
            } > "$out/$label.perf.txt"
            echo "probe: profile $out/$label.perf.txt"
        fi
    fi
fi
[ -n "${vid:-}" ] && { wait $vid 2>/dev/null; [ -s "$out/$label.mp4" ] && echo "probe: video $out/$label.mp4"; }
on_dev "cat files/log/boot-last.log" > "$out/$label.log" 2>/dev/null
echo "probe: log $out/$label.log ($(wc -l < "$out/$label.log" | tr -d ' ') lines), $(ls "$out"/${label}_t*.png 2>/dev/null | wc -l | tr -d ' ') screenshots"
grep -E "FATAL|Fatal signal|SIGSEGV|SIGBUS|SIGABRT|backtrace" "$out/$label.logcat" | head -5
# An exit with no crash and no tombstone is usually the low-memory killer
# (lmkd), which kills even a foreground app once zram swap runs out (seen
# with inFAMOUS on this tablet). The -b all buffers carry its verdict.
adb logcat -d -b all 2>/dev/null | grep -E "killinfo|am_proc_died|SwapFreeLow|lowmemorykiller" \
    | grep -F "$PKG" > "$out/$label.lmk" || true
[ -s "$out/$label.lmk" ] && { echo "probe: low-memory killer lines ($out/$label.lmk):"; head -3 "$out/$label.lmk"; }
adb shell dumpsys meminfo $PKG 2>/dev/null | grep -E "TOTAL PSS|TOTAL RSS|Graphics:|Native Heap:" > "$out/$label.mem" || true
exit 0
