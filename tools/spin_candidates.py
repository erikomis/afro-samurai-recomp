#!/usr/bin/env python3
"""Static candidates for guest busy-wait loops in the PPU executable.

    tools/spin_candidates.py game/EBOOT.elf [out.json]

A candidate is a backward conditional branch (not a CTR-counted one, not
branch-always) to at most 16 instructions before it, whose body loads from
memory, stores and calls nothing, and has a load whose base register the loop
never writes (it re-reads the same address; stack locals left out). These are
only candidates: a list walk can look the same. Cross them with a profile of
the frame (the hot lifted functions that contain one) and read the loop in
Ghidra before listing it in tools/spin_waits.txt (branch address, and @rN with
the invariant base register when the loop polls one word).
"""

import struct, sys, json
MAXLEN = 16
elf = open(sys.argv[1], 'rb').read()
phoff, = struct.unpack_from('>Q', elf, 0x20)
phentsize, phnum = struct.unpack_from('>HH', elf, 0x36)
segs = []
for i in range(phnum):
    o = phoff + i * phentsize
    ptype, pflags, off, vaddr, paddr, filesz = struct.unpack_from('>IIQQQQ', elf, o)
    if ptype == 1 and pflags & 1:
        segs.append((vaddr, elf[off:off + filesz]))
LOADS31 = {23, 87, 20, 84, 21, 279, 343, 55, 119, 311, 375, 53}
STORES31 = {151, 215, 150, 214, 149, 407, 183, 247, 181, 439, 662, 918, 727, 663, 695, 759, 983}
def cls(w):
    op = w >> 26
    if op in (32, 33, 34, 35, 40, 41, 42, 43, 48, 49, 50, 51): return 'L'
    if op == 58: return 'L'
    if op in (36, 37, 38, 39, 44, 45, 52, 53, 54, 55, 62): return 'S'
    if op == 18 and (w & 1): return 'C'
    if op == 19 and ((w >> 1) & 0x3FF) in (528, 16) and (w & 1): return 'C'
    if op == 17: return 'C'   # sc
    if op == 31:
        xo = (w >> 1) & 0x3FF
        if xo in LOADS31: return 'L' if xo not in (20, 84) else 'R'
        if xo in STORES31: return 'S'
        if xo == 598: return 'Y'   # sync / lwsync
    return '.'
out = []
for va, d in segs:
    n = len(d) // 4
    words = struct.unpack_from('>%dI' % n, d)
    for i, w in enumerate(words):
        if w >> 26 != 16 or (w & 3): continue     # bc, not absolute, no link
        bd = w & 0xFFFC
        if bd & 0x8000: bd -= 0x10000
        if bd >= 0 or -bd // 4 > MAXLEN: continue
        bo = (w >> 21) & 31
        if bo & 0x14 == 0x14: continue            # branch always
        if not (bo & 4): continue                 # decrements CTR: a counted loop
        j = i + bd // 4
        body = [cls(words[k]) for k in range(j, i + 1)]
        if 'S' in body or 'C' in body or 'L' not in body and 'R' not in body: continue
        out.append({'branch': va + 4 * i, 'top': va + 4 * j, 'len': i - j + 1,
                    'body': ''.join(body), 'resv': 'R' in body, 'sync': 'Y' in body})

def writes(w):
    op = w >> 26
    if op in (16, 18, 19, 17, 10, 11): return set()          # branches, sc, cmpli/cmpi
    if op in (36, 37, 38, 39, 44, 45, 52, 53, 54, 55, 62): return {(w >> 16) & 31} if op in (37, 39, 45, 53, 55) else set()
    if op == 31:
        xo = (w >> 1) & 0x3FF
        if xo in (0, 32): return set()                       # cmp, cmpl
        if xo in STORES31: return set()
        if xo in (598, 854, 86, 54, 278, 246, 1014): return set()  # sync, eieio, dcb*
        if xo in (28, 60, 444, 412, 124, 284, 316, 476, 26, 58, 24, 27, 536, 539, 792, 794, 824, 826, 954, 922, 986):
            return {(w >> 16) & 31}                         # logical/shift ops write RA
        return {(w >> 21) & 31}
    if op in (24, 25, 26, 27, 28, 29, 20, 21, 23, 30): return {(w >> 16) & 31}   # ori/xori/andi/rlw*/rld*
    if op in (33, 35, 41, 43, 49, 51): return {(w >> 21) & 31, (w >> 16) & 31}  # update loads
    return {(w >> 21) & 31}
def load_ra(w):
    op = w >> 26
    if op in (32, 33, 34, 35, 40, 41, 42, 43, 58): return (w >> 16) & 31
    if op == 31 and ((w >> 1) & 0x3FF) in LOADS31 | {20, 84}: return (w >> 16) & 31
    return None
refined = []
for va, d in segs:
    n = len(d) // 4
    words = struct.unpack_from('>%dI' % n, d)
    idx = {c['branch']: c for c in out}
    for c in out:
        if not (va <= c['branch'] < va + len(d)): continue
        i = (c['branch'] - va) // 4; j = (c['top'] - va) // 4
        body = words[j:i + 1]
        wr = set().union(*(writes(w) for w in body))
        inv = [load_ra(w) for w in body if load_ra(w) not in (None, 0) and load_ra(w) not in wr]
        if inv: c['invariant_base'] = sorted(set(inv)); refined.append(c)
refined = [c for c in refined if c['invariant_base'] != [1]]   # stack locals
refined.sort(key=lambda c: (c['len'], c['branch']))
sys.stderr.write(f"{len(out)} store-free, call-free short loops; {len(refined)} re-read a "
                 f"loop-invariant, non-stack address\n")
json.dump(refined, open(sys.argv[2], 'w') if len(sys.argv) > 2 else sys.stdout, indent=0)
