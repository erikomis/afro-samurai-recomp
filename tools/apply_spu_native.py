#!/usr/bin/env python3
"""Put the native-routine switch into the lifted SPU sources, in place.

The port replaces its heaviest lifted SPU functions with hand-written routines
(port/afro_spu_native.c, port/native/). Each listed function gets one line at
the top of its body:

    if (afro_spu_native(<id>, ctx, <function>)) return;  /* afro_spu_native */

Only the image that holds the function changes, so no re-lift and no other
recompile. The lift scripts run this after the lifter, so a fresh lift has the
lines too.

    apply_spu_native.py [--dir port/spu-v20]   apply (idempotent)
    apply_spu_native.py --check                report, change nothing
    apply_spu_native.py --revert               take the lines out

Exit status 0 done (or already as asked), 1 a function was not found (nothing
is written then).
"""
from __future__ import annotations
import argparse
import os
import re
import sys

# id: AFRO_NATIVE_* in port/afro_spu_native.c
SITES = [
    (0, "job_8B2B4776E3A079D8", "job_8B2B4776E3A079D8_spu_func_00000380"),        # skinning job
    (1, "fmodplug_spu_0017_at_00884700", "fmodplug_spu_0017_at_00884700_spu_func_00000820"),  # FMOD reverb
]
MARK = "/* afro_spu_native */"


def line_for(i: int, fn: str) -> str:
    return ("    { extern int afro_spu_native(int, spu_context*, void (*)(spu_context*));"
            f" if (afro_spu_native({i}, ctx, {fn})) return; }} {MARK}\n")


def main() -> int:
    ap = argparse.ArgumentParser()
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--dir", default=os.path.join(here, "..", "port", "spu-v20"))
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--revert", action="store_true")
    a = ap.parse_args()

    plans = []
    for i, img, fn in SITES:
        path = os.path.join(a.dir, img, "spu_recomp.c")
        if not os.path.exists(path):
            print(f"apply_spu_native: {path}: missing")
            return 1
        with open(path) as f:
            lines = f.readlines()
        head = re.compile(r"^void (?:__attribute__\(\(weak\)\) )?" + re.escape(fn) + r"\(spu_context\* ctx\) \{\s*$")
        at = next((k for k, l in enumerate(lines) if head.match(l)), None)
        if at is None:
            print(f"apply_spu_native: {fn}: definition not found in {path}")
            return 1
        has = at + 1 < len(lines) and MARK in lines[at + 1]
        plans.append((path, lines, at, has, i, fn))

    for path, lines, at, has, i, fn in plans:
        state = "present" if has else "absent"
        if a.check:
            print(f"{fn}: {state}")
            continue
        if a.revert and has:
            del lines[at + 1]
        elif not a.revert and not has:
            lines.insert(at + 1, line_for(i, fn))
        else:
            print(f"{fn}: already {state}")
            continue
        with open(path, "w") as f:
            f.writelines(lines)
        print(f"{fn}: {'removed' if a.revert else 'added'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
