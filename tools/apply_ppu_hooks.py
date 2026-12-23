#!/usr/bin/env python3
"""Put the port's PPU hook calls into the lifted sources, in place.

From the inFAMOUS 1 port's tools/apply_ppu_hooks.py, with one difference:
these hooks take the guest context (`void name(ppu_context*)`), because they
change a guest register (a damage value in f1). Only the chunk that holds the
hooked function changes, so no re-lift and no full recompile is needed.
tools/rebuild.sh lift runs it after the lifter, so a fresh lift has them too.

    apply_ppu_hooks.py [--dir recompiled/BLUS30264-v20]   apply (idempotent)
    apply_ppu_hooks.py --check                             report, change nothing
    apply_ppu_hooks.py --revert                            take the calls out

Exit status 0 done (or already as asked), 1 a site was not found as expected
(nothing is written then).

A hook site is named by its function and the two lifted lines it goes
between (the instruction before the hooked one, and the hooked one). Only the
first match inside that function's body is used.
"""
from __future__ import annotations
import argparse
import glob
import os
import re
import sys

HOOKS = [
    {
        # port/gameplay.cpp AFRO_DAMAGE_TAKEN: AddHealth(component r3, delta f1)
        # before its first use of the delta (0x005E5378 lfs f0,0(r3)), after
        # the prologue's last store (it saves GPRs only, f1 is untouched).
        'name': 'afro_hook_add_health',
        'addr': 0x005E5378,
        'func': 'func_005E5358',
        'prev': 'vm_write64(ctx->gpr[1] + 0xA0, ctx->gpr[0]);',
        'at': '{ uint32_t tmp = vm_read32(ctx->gpr[3] + 0x0); float ftmp; memcpy(&ftmp, &tmp, 4); ctx->fpr[0] = ftmp; }',
        # Tells the port the hook is in this build (gameplay.cpp has a weak
        # empty string), and the launcher too: it looks for the marker text.
        'present': 'afro_hook_add_health_present',
        'marker': 'AFRO_DAMAGE_TAKEN_HOOK',
    },
    {
        # The same body lifted again from the padding nop before it (an entry
        # at 0x005E5354 the function table also holds).
        'name': 'afro_hook_add_health',
        'addr': 0x005E5378,
        'func': 'func_005E5354',
        'prev': 'vm_write64(ctx->gpr[1] + 0xA0, ctx->gpr[0]);',
        'at': '{ uint32_t tmp = vm_read32(ctx->gpr[3] + 0x0); float ftmp; memcpy(&ftmp, &tmp, 4); ctx->fpr[0] = ftmp; }',
        'present': 'afro_hook_add_health_present',
        'marker': 'AFRO_DAMAGE_TAKEN_HOOK',
    },
]

INCLUDE_RE = re.compile(r'^#include "ppu_recomp\.h"[^\n]*\n', re.M)


def call_line(h):
    return f"        {h['name']}(ctx); /* tools/apply_ppu_hooks.py 0x{h['addr']:08X} */\n"


def decl_block(h):
    s = f'extern "C" void {h["name"]}(ppu_context* ctx); /* tools/apply_ppu_hooks.py */\n'
    if h.get('present'):
        s += f'extern "C" const char {h["present"]}[] = "{h["marker"]}"; /* tools/apply_ppu_hooks.py */\n'
    return s


def func_span(text, func):
    m = re.search(r'^void ' + re.escape(func) + r'\(ppu_context\* ctx\) \{\n', text, re.M)
    if not m:
        return None
    end = text.find('\n}\n', m.end())
    return (m.end(), end if end >= 0 else len(text))


def edit(text, h, revert):
    """-> (new text, state): state 'absent' (function not in this chunk),
    'plain', 'hooked'. Raises ValueError when the function is here but the
    site is not."""
    span = func_span(text, h['func'])
    if span is None:
        return text, 'absent'
    a, b = span
    body = text[a:b]
    plain = f"        {h['prev']}\n        {h['at']}\n"
    hooked = f"        {h['prev']}\n{call_line(h)}        {h['at']}\n"
    decl = decl_block(h)
    if hooked in body:
        if not revert:
            return text, 'hooked'
        body = body.replace(hooked, plain, 1)
        text = text[:a] + body + text[b:]
        return text.replace(decl, ''), 'hooked'
    if plain not in body:
        raise ValueError(f"{h['func']}: the lines around 0x{h['addr']:08X} are not as expected")
    if revert:
        return text, 'plain'
    body = body.replace(plain, hooked, 1)
    text = text[:a] + body + text[b:]
    if decl not in text:
        m = INCLUDE_RE.search(text)
        if not m:
            raise ValueError('no #include "ppu_recomp.h" to put the declaration after')
        text = text[:m.end()] + decl + text[m.end():]
    return text, 'plain'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
    ap.add_argument('--dir', default=os.path.join(root, 'recompiled', 'BLUS30264-v20'))
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--revert', action='store_true')
    args = ap.parse_args()
    chunks = sorted(glob.glob(os.path.join(args.dir, 'ppu_recomp_*.cpp')))
    if not chunks:
        print(f'apply_ppu_hooks: no lifted chunks in {args.dir}', file=sys.stderr)
        return 1
    writes = {}
    for h in HOOKS:
        found = False
        for path in chunks:
            text = writes.get(path)
            if text is None:
                with open(path) as f:
                    text = f.read()
            try:
                new, state = edit(text, h, args.revert)
            except ValueError as e:
                print(f'apply_ppu_hooks: {os.path.basename(path)}: {e}', file=sys.stderr)
                return 1
            if state == 'absent':
                continue
            found = True
            name = os.path.basename(path)
            if args.check:
                print(f"{h['name']} @ 0x{h['addr']:08X}, {name}: {state}")
            elif new != text:
                writes[path] = new
                print(f"{h['name']} @ 0x{h['addr']:08X}, {name}: {'removed' if args.revert else 'added'}")
            else:
                print(f"{h['name']} @ 0x{h['addr']:08X}, {name}: already {state}")
        if not found:
            print(f"apply_ppu_hooks: {h['func']} is in no chunk of {args.dir}", file=sys.stderr)
            return 1
    for path, text in writes.items():
        tmp = path + '.hooks.tmp'
        with open(tmp, 'w') as f:
            f.write(text)
        os.replace(tmp, path)
    return 0


if __name__ == '__main__':
    sys.exit(main())
