# The Mac's shared build/heavy-work slot, sourced (zsh). The ports on this Mac
# serialise compiles, lifts and heavy runs through one directory (Heavenly
# Sword's tools/build_slot.sh): an atomic mkdir, an owner line
# "<project> <what> <date> pid <pid>", and only our own line is ever removed.
#
#   afro_take_slot <what>   take it; waits while AFRO_SLOT_WAIT=1, else returns 1
#   afro_release_slot       give it back if it is still ours
#
#   AFRO_BUILD_SLOT=0       skip the slot (no other port on this Mac)
AFRO_SLOT=/Users/Shared/r1sweep/slot.lock AFRO_SLOT_MINE= AFRO_SLOT_LINE=
# Every take and release, with the time and the owner line, in
# cache/slot.log: what a question about who held the slot when is answered from.
afro_slot_log() {
    print -r -- "$(date '+%Y-%m-%d %H:%M:%S') pid $$ $1: $AFRO_SLOT_LINE" >> "${AFRO_ROOT:-.}/cache/slot.log" 2>/dev/null
}
afro_take_slot() {
    [ "${AFRO_BUILD_SLOT:-1}" = 0 ] && return 0
    [ -n "$AFRO_SLOT_MINE" ] && return 0
    mkdir -p -m 700 "${AFRO_SLOT:h}" 2>/dev/null
    if [[ ! -d ${AFRO_SLOT:h} || -L ${AFRO_SLOT:h} || ! -O ${AFRO_SLOT:h} ]]; then
        print -u2 "slot: ${AFRO_SLOT:h} is not a directory of this user's (a symlink, or someone else's)"
        return 1
    fi
    local said=
    until mkdir "$AFRO_SLOT" 2>/dev/null; do
        if [ -z "$AFRO_SLOT_WAIT" ]; then
            print -u2 "slot: held by: $(cat "$AFRO_SLOT/owner" 2>/dev/null)"; return 1
        fi
        [ -n "$said" ] || { print -u2 "slot: waiting, held by: $(cat "$AFRO_SLOT/owner" 2>/dev/null)"; said=1; }
        sleep 5   # a 30 s poll kept losing the slot to ports that retake it between runs
    done
    AFRO_SLOT_LINE="AfroSamurai $1 $(date) pid $$"
    print -r -- "$AFRO_SLOT_LINE" > "$AFRO_SLOT/owner"
    AFRO_SLOT_MINE=1
    afro_slot_log "taken"
}
afro_release_slot() {
    [ -n "$AFRO_SLOT_MINE" ] || return 0
    # The owner line must be ours to the letter: a substring test ("pid 6215"
    # in "pid 62158") could remove another port's live lock.
    if [[ $(cat "$AFRO_SLOT/owner" 2>/dev/null) == "$AFRO_SLOT_LINE" ]]; then
        rm -f "$AFRO_SLOT/owner"; rmdir "$AFRO_SLOT" 2>/dev/null
        afro_slot_log "released"
    else
        afro_slot_log "not released: owner is now '$(cat "$AFRO_SLOT/owner" 2>/dev/null)'"
    fi
    AFRO_SLOT_MINE=
}
