#!/bin/zsh
# Headless test run with a known PID, a time limit, a log and frame dumps.
#
#   tools/probe.sh <label> <seconds> [VAR=value ...]
#
# Writes cache/probe/<label>.log and cache/probe/<label>.ppm (a frame every
# PS3RECOMP_METAL_FRAME_DUMP_EVERY presents, default 120). Stops only the
# process it started. Input: PAD_SCRIPT="<sec>:<mask>,..." (wall-clock seconds,
# or flips with PAD_CLOCK=flips) passes through: START 0x0008, UP 0x0010,
# DOWN 0x0040, CROSS 0x4000, CIRCLE 0x2000, SQUARE 0x8000, TRIANGLE 0x1000.
set -u
here=${0:A:h}; source "$here/env.sh"; source "$here/slot.sh"
label=${1:?label}; secs=${2:?seconds}; shift 2
# A run is heavy work: it waits for the Mac's shared slot (tools/slot.sh) and
# gives it back at the end. PROBE_SLOT=0 runs without it.
if [ "${PROBE_SLOT:-1}" != 0 ]; then
    AFRO_SLOT_WAIT=1 afro_take_slot "probe $label ${secs}s" || exit 1
fi
pid= game=
trap '[ -n "$pid" ] && kill -0 $pid 2>/dev/null && { pkill -TERM -P $pid; kill -TERM $pid; } 2>/dev/null; afro_release_slot' EXIT
trap 'exit 143' TERM INT HUP
out=$AFRO_ROOT/cache/probe; mkdir -p "$out"
log=$out/$label.log
# Muted (PS3_AUDIO_MUTE=1): the owner is at the Mac and hears a test run
# otherwise; the title's audio still runs, paced as always. PS3_AUDIO_MUTE=0
# after the label and seconds brings the sound back.
# The frame dump reads the picture back and writes 2.7 MB every 120 presents
# (4 s at 30 fps): a 50 ms hitch every 4 s in a frame-time trace. A run
# with PS3_FTRACE in its variables gets no periodic dump (PROBE_DUMP=1 keeps
# it); PS3RECOMP_METAL_FRAME_DUMP_EVERY takes at most 1000000.
dump_every=()
if [[ " $* " == *" PS3_FTRACE="* && "${PROBE_DUMP:-0}" != 1 ]]; then
    dump_every=(PS3RECOMP_METAL_FRAME_DUMP_EVERY=1000000)
fi
caffeinate -i "$here/run.sh" PS3RECOMP_METAL_HEADLESS=1 PS3_AUDIO_MUTE=1 \
    PS3RECOMP_METAL_FRAME_DUMP="$out/$label.ppm" $dump_every "$@" > "$log" 2>&1 &
pid=$!
echo "probe: pid $pid, log $log"
t=0
# PROBE_SNAP=<s>: keep a copy of the latest dump every <s> seconds as
# <label>_t<sec>.ppm, so a run shows a sequence rather than its last frame.
snap=${PROBE_SNAP:-0}
# PROBE_SAMPLE=<s>:<d>: macOS `sample` of the game for <d> seconds from second
# <s>, every thread's stacks, into <label>.sample.txt (the profile for a
# scene: the hot lifted functions, which thread runs them).
samp_at=${${PROBE_SAMPLE:-}%%:*} samp_for=${${PROBE_SAMPLE:-}##*:}
# CPU seconds of a process (ps time: [dd-]hh:mm:ss.cc or mm:ss.cc).
probe_cpu() {
    local v=$(ps -o time= -p $1 2>/dev/null | tr -d ' ') d=0 sec=0
    [ -n "$v" ] || return
    [[ $v == *-* ]] && { d=${v%%-*}; v=${v#*-}; }
    for part in ${(s.:.)v}; do sec=$(( sec * 60 + ${part%%.*} )); done
    echo $(( d * 86400 + sec ))
}
# The game binary among caffeinate's descendants (run.sh and env sit in
# between; the first child can be a shell, not the game).
find_game() {
    [ -n "${game:-}" ] && kill -0 $game 2>/dev/null && return
    game= ; local kids=$pid k c
    while [ -n "$kids" ] && [ -z "$game" ]; do
        for k in ${=kids}; do
            c=$(ps -o comm= -p $k 2>/dev/null); [ "${c:t}" = AfroSamuraiRecomp ] && { game=$k; break; }
        done
        kids=$(for k in ${=kids}; do pgrep -P $k; done)
    done
}
# PROBE_MEM=<s>: every <s> seconds one line into <label>.mem.txt with the
# game's resident size and its footprint (the dirty memory macOS charges to
# it), split into malloc, graphics (IOAccelerator/IOSurface, the GPU heaps)
# and anonymous VM (the guest's address space). A leak shows as a column that
# keeps climbing over a long run.
mem_every=${PROBE_MEM:-0}
probe_mem() {
    find_game; [ -n "$game" ] || return
    local rss=$(( $(ps -o rss= -p $game 2>/dev/null | tr -d ' ') / 1024 ))
    footprint -p $game 2>/dev/null | awk -v t=$t -v rss=$rss '
        function mb(v, u) { return u == "GB" ? v * 1024 : u == "MB" ? v : u == "KB" ? v / 1024 : v / 1048576 }
        /Footprint:/ { for (i = 1; i <= NF; i++) if ($i == "Footprint:") fp = mb($(i+1), $(i+2)) }
        NF >= 8 && $1 ~ /^[0-9.]+$/ {
            d = mb($1, $2); cat = ""; for (i = 8; i <= NF; i++) cat = cat (i > 8 ? " " : "") $i
            if (cat ~ /^Malloc/) ma += d
            else if (cat ~ /IOAccelerator|IOSurface|graphics|GPU/) gx += d
            else if (cat ~ /VM_ALLOCATE|Untagged|untagged/) vm += d
        }
        END { printf "mem t=%ds rss=%dMB footprint=%.0fMB malloc=%.0fMB gfx=%.0fMB vm=%.0fMB\n", t, rss, fp, ma, gx, vm }'
}
# PROBE_LEAKS=<s>: macOS `leaks` on the game at second <s> (unreferenced
# malloc blocks; it pauses the game while it scans) into <label>.leaks.txt.
leaks_at=${PROBE_LEAKS:--1}
[ -n "${PROBE_SAMPLE:-}" ] || samp_at=-1
while kill -0 $pid 2>/dev/null && (( t < secs )); do
    sleep 1; (( t++ ))
    (( mem_every > 0 && t % mem_every == 0 )) && probe_mem >> "$out/$label.mem.txt"
    if (( t == leaks_at )); then
        find_game
        [ -n "$game" ] && { leaks $game > "$out/$label.leaks.txt" 2>&1 &
                            echo "probe: leaks on pid $game at ${t}s"; }
    fi
    if (( t == samp_at )); then
        find_game
        # PROBE_NOSAMPLE=1: the CPU window alone (sample suspends the threads
        # to walk their stacks and drags the frame rate down while it runs).
        [ -n "$game" ] && { [ "${PROBE_NOSAMPLE:-0}" = 1 ] ||
                              { sample $game $samp_for -mayDie -file "$out/$label.sample.txt" >/dev/null 2>&1 &
                                echo "probe: sampling pid $game for ${samp_for}s at ${t}s"; }
                            cpu0=$(probe_cpu $game); }
    fi
    # The game's CPU time over the sampling window, as % of one core.
    if [ -n "${game:-}" ] && (( t == samp_at + samp_for )); then
        cpu1=$(probe_cpu $game)
        [ -n "$cpu0" ] && [ -n "$cpu1" ] &&
            echo "probe: game CPU over ${samp_for}s: $(( (cpu1 - cpu0) * 100 / samp_for ))% of a core" | tee -a "$log"
    fi
    if (( snap > 0 && t % snap == 0 )) && [ -f "$out/$label.ppm" ]; then
        cp "$out/$label.ppm" "$out/${label}_t$(printf %03d $t).ppm"
    fi
done
if kill -0 $pid 2>/dev/null; then
    # caffeinate's child is the game; stop both, children first.
    pkill -TERM -P $pid 2>/dev/null; sleep 1; kill -TERM $pid 2>/dev/null
    sleep 1; pkill -KILL -P $pid 2>/dev/null; kill -KILL $pid 2>/dev/null
    echo "probe: stopped after ${secs}s"
else
    wait $pid; echo "probe: exited rc=$? after ${t}s"
fi
echo "probe: $(wc -l < "$log") log lines, $(ls "$out"/$label*.ppm 2>/dev/null | wc -l | tr -d ' ') frame dumps"
