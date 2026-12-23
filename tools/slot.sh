# The Mac's shared build/heavy-work slot, sourced (zsh). The ports on this Mac
# serialise compiles, lifts and heavy runs through one directory (Heavenly
# Sword's tools/build_slot.sh): an atomic mkdir, an owner line
# "<project> <what> <date> pid <pid>", and only our own line is ever removed.
#
#   afro_take_slot <what>   take it; waits while AFRO_SLOT_WAIT=1, else returns 1
#   afro_release_slot       give it back if it is still ours
#
#   AFRO_BUILD_SLOT=0       skip the slot (no other port on this Mac)
AFRO_SLOT=/Users/Shared/r1sweep/slot.lock AFRO_SLOT_MINE=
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
    print -r -- "AfroSamurai $1 $(date) pid $$" > "$AFRO_SLOT/owner"
    AFRO_SLOT_MINE=1
}
afro_release_slot() {
    [ -n "$AFRO_SLOT_MINE" ] || return 0
    grep -qF "pid $$" "$AFRO_SLOT/owner" 2>/dev/null && { rm -f "$AFRO_SLOT/owner"; rmdir "$AFRO_SLOT" 2>/dev/null; }
    AFRO_SLOT_MINE=
}
