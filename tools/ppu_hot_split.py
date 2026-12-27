#!/usr/bin/env python3
"""Compile the hot lifted PPU functions at -O3, the rest of the lift at -O1.

    ppu_hot_split.py <opt_dir> <hot_list>     split (idempotent)
    ppu_hot_split.py --clean <opt_dir>        take the split out again

<opt_dir> is tools/lift_opt.py's copy of the lift (cache/lift_opt/<title>);
<hot_list> names one func_XXXXXXXX per line, '#' starts a comment
(port/ppu_hot.txt). The lifted chunks are 40-90 MB of C++ each and compile at
-O1 (port/CMakeLists.txt, AFRO_PPU_OPT); this moves the named functions'
bodies into one small file that compiles at -O3.

Everything it writes goes into <opt_dir>/hot/, and <opt_dir> itself is never
changed: tools/lift_opt.py rewrites any top-level file whose text is not its
own output and deletes top-level .c/.cpp/.h files it did not write, so an
in-place edit would be undone (and recompiled) on every build. In hot/:

  ppu_recomp_NNN.cpp   a copy of each chunk that holds a hot function, where
                       the only change is that function's definition line,
                       `void func_X(` -> `void func_X__o1(`. Every call site
                       still calls func_X.
  ppu_recomp_hot.cpp   the chunk preamble (ppu_recomp.h and the static inline
                       helpers; a definition with an initializer in it, such
                       as tools/apply_ppu_hooks.py's afro_hook_*_present
                       string, becomes a declaration), each hot body renamed
                       func_X__o3, and func_X itself as a dispatcher with the
                       original signature:
                         if (g_afro_ppu_hot) -> func_X__o3, else func_X__o1
                       (a musttail jump with clang, as the lift's PPU_TAIL).
                       g_afro_ppu_hot is port/afro_heat.cpp's (AFRO_PPU_HOT,
                       and the in-run A/B).

port/CMakeLists.txt (Android) compiles the hot/ copies in place of the
chunks of the same name, and the hot file with -O3 last, when
hot/ppu_recomp_hot.cpp exists. The output is a function of <opt_dir>'s
chunks and the list only, and a file is written only when its text changes,
so an unchanged lift and list recompile nothing. Stale files in hot/ are
removed; with no function left to split, hot/ is removed.

A function is left at -O1 (and reported) when its body is not exactly what
this expects: the signature is not `void func_X(ppu_context*[ __restrict] ctx) {`,
the braces do not close at the column-0 `}` that ends it, it is defined in
more than one chunk, it has a function-local static or names __func__ (the
two copies would not share it), it has inline asm, or its chunk's preamble
differs from the others by more than extern declarations. Labels and gotos
are function-local in C++, so they move with the body.

Exit status: 0 done (also when nothing was split), 1 a usage or input error
(nothing is written then).
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import re
import sys

HOT_DIR = 'hot'
HOT_TU = 'ppu_recomp_hot.cpp'
INDEX = '.ppu_hot_index.json'   # name -> chunk, per chunk size and mtime; not a source
CHUNK_RE = re.compile(r'^ppu_recomp_\d+\.(cpp|c)$')
FUNC_NAME_RE = re.compile(r'^func_[0-9A-Fa-f]+$')
# A lifted function's definition line; lift_opt's noalias pass adds __restrict.
DEF_RE = re.compile(rb'^void (func_[0-9A-Za-z_]+)\(ppu_context\* (?:__restrict )?ctx\) \{$', re.M)
ANY_DEF_RE = re.compile(rb'^void (func_[0-9A-Za-z_]+)\(', re.M)
FIRST_DEF_RE = re.compile(r'^void func_', re.M)
PREAMBLE_INIT_RE = re.compile(r'^(?!static\b|#|/|\*|\s)(?P<decl>[^=;(]*?[\w\]])\s*=\s*.*?;(?P<rest>\s*(/\*.*\*/)?\s*)$')
PREAMBLE_FUNC_RE = re.compile(r'^(?!static\b|extern\b|#|/|\*|\s|\{|\})[A-Za-z_].*\(.*[^;]\s*$')


class SplitError(Exception):
    pass


# ---------------------------------------------------------------------------------------------
# Reading the tree
# ---------------------------------------------------------------------------------------------

# Latin-1 both ways: one character per byte, so the index's byte offsets are text offsets, and any
# byte (the lift's UTF-8 comments) comes back out unchanged.
def read_text(path):
    with open(path, 'rb') as f:
        return f.read().decode('latin-1')


def to_bytes(text):
    return text.encode('latin-1')


def read_list(path):
    names, bad = [], []
    for n, line in enumerate(read_text(path).splitlines(), 1):
        s = line.split('#', 1)[0].strip()
        if not s:
            continue
        if not FUNC_NAME_RE.match(s):
            bad.append('%s:%d: %r' % (path, n, s))
        elif s not in names:
            names.append(s)
    if bad:
        raise SplitError('not a func_XXXXXXXX name:\n  ' + '\n  '.join(bad))
    return names


def chunks_of(opt_dir):
    return sorted(os.path.join(opt_dir, n) for n in os.listdir(opt_dir)
                  if CHUNK_RE.match(n) and os.path.isfile(os.path.join(opt_dir, n)))


def scan_chunk(path):
    """{name: [offset of its definition line, ...]} for every lifted definition in the chunk."""
    with open(path, 'rb') as f:
        data = f.read()
    defs = {}
    for m in ANY_DEF_RE.finditer(data):
        defs.setdefault(m.group(1).decode(), []).append(m.start())
    return defs


def load_index(opt_dir):
    """Where each function is defined, from the chunks; a chunk is scanned again only when its size or
    mtime changed since the last run (hot/.ppu_hot_index.json)."""
    path = os.path.join(opt_dir, HOT_DIR, INDEX)
    old = {}
    try:
        with open(path) as f:
            old = json.load(f)
    except (OSError, ValueError):
        pass
    new = {}
    for c in chunks_of(opt_dir):
        st = os.stat(c)
        key = [st.st_size, st.st_mtime_ns]
        n = os.path.basename(c)
        e = old.get(n)
        new[n] = e if e and e.get('key') == key else {'key': key, 'defs': scan_chunk(c)}
    return new, path, new != old


# ---------------------------------------------------------------------------------------------
# One function's body
# ---------------------------------------------------------------------------------------------

def brace_end(text, start):
    """Index just past the `}` that closes the first `{` at or after `start`, skipping string and character
    literals and comments; None when the text ends first."""
    depth = 0
    i, n = start, len(text)
    while i < n:
        c = text[i]
        if c == '/' and text.startswith('//', i):
            j = text.find('\n', i)
            i = n if j < 0 else j
            continue
        if c == '/' and text.startswith('/*', i):
            j = text.find('*/', i + 2)
            if j < 0:
                return None
            i = j + 2
            continue
        if c == '"' or c == "'":
            j = i + 1
            while j < n and text[j] != c:
                if text[j] == '\\':
                    j += 1
                elif text[j] == '\n':
                    return None
                j += 1
            i = j + 1
            continue
        if c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0:
                return i + 1
            if depth < 0:
                return None
        i += 1
    return None


def code_only(text):
    """The text with comments and string/character literals blanked, for the body checks."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith('//', i):
            j = text.find('\n', i)
            j = n if j < 0 else j
            out.append(' ')
            i = j
        elif text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(' ')
            i = j
        elif c == '"' or c == "'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == '\\' else 1
            out.append('""')
            i = j + 1
        else:
            out.append(c)
            i += 1
    return ''.join(out)


UNSAFE = [
    (re.compile(r'\bstatic\b'), 'a function-local static (the -O1 and -O3 copies would not share it)'),
    (re.compile(r'\b(__func__|__FUNCTION__|__PRETTY_FUNCTION__)\b'), 'names its own function (__func__)'),
    (re.compile(r'\b(asm|__asm__|__asm)\b'), 'inline asm'),
]


def extract(text, off, name):
    """(signature line, body text after the signature line up to and including the closing `}` line) of
    the definition at `off`, or raise SplitError with the reason it cannot move."""
    eol = text.find('\n', off)
    sig = text[off:eol]
    if not DEF_RE.match(to_bytes(sig)):
        raise SplitError('signature is not void %s(ppu_context*[ __restrict] ctx) {: %r' % (name, sig[:120]))
    # The lifter closes every function with a `}` alone at column 0, and indents everything inside it.
    close = text.find('\n}\n', eol)
    if close < 0:
        if text.endswith('\n}'):
            close = len(text) - 2
        else:
            raise SplitError('no column-0 } after the definition')
    end = close + 2   # index just past that `}`
    nxt = FIRST_DEF_RE.search(text, eol + 1, close + 1)
    if nxt:
        raise SplitError('another definition starts before its closing }')
    b = brace_end(text, eol - 1)
    if b != end:
        raise SplitError('braces do not close at the column-0 } that ends it')
    body = text[eol + 1:end] + '\n'
    code = code_only(body)
    for pat, why in UNSAFE:
        if pat.search(code):
            raise SplitError(why)
    return sig, body


# ---------------------------------------------------------------------------------------------
# The chunk preamble
# ---------------------------------------------------------------------------------------------

def preamble(text):
    m = FIRST_DEF_RE.search(text)
    if not m:
        raise SplitError('no lifted function in it')
    return text[:m.start()]


def norm_preamble(pre):
    """The preamble with each definition that has an initializer made a declaration (it is defined once,
    in its chunk). A non-static function definition in it is an error."""
    out = []
    for line in pre.split('\n'):
        if line.startswith('static') or line.startswith((' ', '\t')):
            out.append(line)
            continue
        m = PREAMBLE_INIT_RE.match(line)
        if m:
            decl = m.group('decl').rstrip()
            if not decl.startswith('extern'):
                decl = 'extern ' + decl
            out.append(decl + '; /* tools/ppu_hot_split.py: defined in its chunk */')
            continue
        if PREAMBLE_FUNC_RE.match(line) and not line.rstrip().endswith((';', ',', '\\')):
            raise SplitError('a non-static definition in the preamble: %r' % line[:120])
        out.append(line)
    return out


def is_extern_decl(line):
    return line.startswith('extern ') and '{' not in line and line.split('/*', 1)[0].rstrip().endswith(';')


def merge_preambles(pres):
    """{chunk: normalised preamble lines} -> (the hot file's preamble, {chunk: reason it does not fit}).
    The base is the commonest preamble; another fits when, without its single-line extern declarations,
    it is the same text as the base without its own. Externs only another chunk has go after the base's
    #include "ppu_recomp.h"."""
    count = {}
    for lines in pres.values():
        k = '\n'.join(lines)
        count[k] = count.get(k, 0) + 1
    base = max(sorted(count), key=lambda k: count[k]).split('\n')
    base_core = [l for l in base if not is_extern_decl(l)]
    base_set = set(base)
    extra, bad = [], {}
    for chunk, lines in sorted(pres.items()):
        core = [l for l in lines if not is_extern_decl(l)]
        if core != base_core:
            diff = next((a for a, b in zip(core + [''], base_core + ['']) if a != b), '')
            bad[chunk] = 'its preamble differs from the other chunks (at %r)' % diff[:100]
            continue
        for l in lines:
            if is_extern_decl(l) and l not in base_set and l not in extra:
                extra.append(l)
    if extra:
        at = next((i + 1 for i, l in enumerate(base) if l.startswith('#include "ppu_recomp.h"')), 0)
        base = base[:at] + extra + base[at:]
    return base, bad


# ---------------------------------------------------------------------------------------------
# Output
# ---------------------------------------------------------------------------------------------

def write_if_changed(path, data):
    try:
        with open(path, 'rb') as f:
            if f.read() == data:
                return False
    except OSError:
        pass
    tmp = path + '.tmp'
    with open(tmp, 'wb') as f:
        f.write(data)
    os.replace(tmp, path)
    return True


DISPATCH_HDR = '''
/* ---- tools/ppu_hot_split.py ------------------------------------------------------------------ */
/* port/afro_heat.cpp: AFRO_PPU_HOT (default 1), or the in-run A/B's half for AFRO_PPU_HOT. A plain int;
 * the relaxed load is an ordinary ldr. */
extern "C" __attribute__((visibility("hidden"))) int g_afro_ppu_hot;
/* port/afro_heat.cpp's [ppu-hot] line (a weak reference there). */
extern "C" int afro_ppu_hot_count(void) { return %d; }
#ifdef PPU_TAIL_MUST
#define AFRO_PPU_HOT_JUMP(f) [[clang::musttail]] return f(ctx)
#else
#define AFRO_PPU_HOT_JUMP(f) do { f(ctx); return; } while (0)
#endif

'''


def hot_tu(pre_lines, moved, skipped, opt_dir):
    out = ['/* Generated by tools/ppu_hot_split.py from %s: do not edit.\n'
           ' * %d function(s) compiled at -O3 (func_X__o3), the -O1 body is func_X__o1 in hot/<its chunk>;\n'
           ' * func_X dispatches on g_afro_ppu_hot.' % (os.path.basename(os.path.normpath(opt_dir)), len(moved))]
    for name, chunk, size, _, _ in moved:
        out.append(' *   %s  %s  %d bytes' % (name, chunk, size))
    for name, why in skipped:
        out.append(' *   left at -O1: %s: %s' % (name, why.replace('*/', '* /')))
    out.append(' */')
    text = '\n'.join(out) + '\n' + '\n'.join(pre_lines)
    if not text.endswith('\n'):
        text += '\n'
    text += DISPATCH_HDR % len(moved)
    for name, _, _, _, _ in moved:
        text += 'void %s__o1(ppu_context* ctx);\nvoid %s__o3(ppu_context* ctx);\n' % (name, name)
    for name, chunk, _, sig, body in moved:
        text += '\n/* %s from %s */\n' % (name, chunk)
        text += sig.replace('void %s(' % name, 'void %s__o3(' % name, 1) + '\n' + body
    text += '\n/* The dispatchers: the original names and signatures. */\n'
    for name, _, _, sig, _ in moved:
        text += ('%s\n    if (__builtin_expect(__atomic_load_n(&g_afro_ppu_hot, __ATOMIC_RELAXED), 1)) { AFRO_PPU_HOT_JUMP(%s__o3); }\n'
                 '    AFRO_PPU_HOT_JUMP(%s__o1);\n}\n' % (sig, name, name))
    return text


def clean(opt_dir):
    d = os.path.join(opt_dir, HOT_DIR)
    if not os.path.isdir(d):
        return 0
    n = 0
    for f in os.listdir(d):
        if f.endswith(('.cpp', '.c', '.tmp')) or f == INDEX:
            os.remove(os.path.join(d, f))
            n += 1
    try:
        os.rmdir(d)
    except OSError as e:
        print('ppu_hot_split: %s left in place: %s' % (d, e))
    return n


def split(opt_dir, names):
    """Returns (moved [(name, chunk, body bytes)], skipped [(name, reason)], files written)."""
    hot = os.path.join(opt_dir, HOT_DIR)
    if not os.path.isfile(os.path.join(opt_dir, 'ppu_recomp.h')):
        raise SplitError('%s has no ppu_recomp.h' % opt_dir)
    os.makedirs(hot, exist_ok=True)
    index, index_path, index_changed = load_index(opt_dir)
    already = sorted(n for c in index.values() for n in c['defs'] if n.endswith(('__o1', '__o3')))
    if already:
        raise SplitError('%s was split in place (%s defined): tools/lift_opt.py would have rewritten it; '
                         'rerun lift_opt' % (opt_dir, already[0]))
    where = {}
    for chunk, e in index.items():
        for n, offs in e['defs'].items():
            where.setdefault(n, []).extend((chunk, o) for o in offs)

    skipped, want = [], {}
    for n in names:
        locs = where.get(n, [])
        if not locs:
            skipped.append((n, 'not defined in any chunk'))
        elif len(locs) > 1:
            skipped.append((n, 'defined %d times (%s)' % (len(locs), ' '.join(c for c, _ in locs))))
        else:
            want.setdefault(locs[0][0], []).append((n, locs[0][1]))

    texts, pres, bodies = {}, {}, {}
    for chunk in sorted(want):
        text = read_text(os.path.join(opt_dir, chunk))
        try:
            pres[chunk] = norm_preamble(preamble(text))
        except SplitError as e:
            for n, _ in want[chunk]:
                skipped.append((n, '%s: %s' % (chunk, e)))
            continue
        texts[chunk] = text
        for n, off in want[chunk]:
            try:
                bodies[n] = (chunk, off) + extract(text, off, n)
            except SplitError as e:
                skipped.append((n, str(e)))
    pre_lines, bad = merge_preambles(pres) if pres else ([], {})
    for chunk, why in bad.items():
        for n, _ in want[chunk]:
            if n in bodies:
                del bodies[n]
                skipped.append((n, '%s: %s' % (chunk, why)))

    moved = []   # list order
    for n in names:
        if n in bodies:
            chunk, off, sig, body = bodies[n]
            moved.append((n, chunk, len(to_bytes(sig + '\n' + body)), sig, body))

    keep, written = set(), 0
    if moved:
        for chunk in sorted({m[1] for m in moved}):
            text = texts[chunk]
            # Back to front, so the offsets stay right.
            for n, off in sorted(((n, bodies[n][1]) for n, c, *_ in moved if c == chunk), key=lambda t: -t[1]):
                head = 'void %s(' % n
                assert text.startswith(head, off)
                text = text[:off] + 'void %s__o1(' % n + text[off + len(head):]
            written += write_if_changed(os.path.join(hot, chunk), to_bytes(text))
            keep.add(chunk)
        written += write_if_changed(os.path.join(hot, HOT_TU), to_bytes(hot_tu(pre_lines, moved, skipped, opt_dir)))
        keep.add(HOT_TU)
    for f in os.listdir(hot):
        if f.endswith(('.cpp', '.c', '.tmp')) and f not in keep:
            os.remove(os.path.join(hot, f))
            written += 1
    if moved:
        if index_changed:
            write_if_changed(index_path, json.dumps(index, sort_keys=True).encode())
    else:
        clean(opt_dir)
    return [(m[0], m[1], m[2]) for m in moved], skipped, written


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--clean', action='store_true', help='remove <opt_dir>/hot')
    ap.add_argument('opt_dir')
    ap.add_argument('hot_list', nargs='?')
    a = ap.parse_args(argv)
    if a.clean:
        n = clean(a.opt_dir)
        print('ppu_hot_split: removed %d file(s) from %s' % (n, os.path.join(a.opt_dir, HOT_DIR)))
        return 0
    if not a.hot_list:
        ap.error('the hot list is needed (or --clean)')
    try:
        names = read_list(a.hot_list)
        moved, skipped, written = split(a.opt_dir, names)
    except (SplitError, OSError) as e:
        print('ppu_hot_split: %s' % e, file=sys.stderr)
        return 1
    size = sum(m[2] for m in moved)
    print('ppu_hot_split: %d of %d functions at -O3 (%d KB of bodies, %d chunks), %d file(s) written'
          % (len(moved), len(names), size // 1024, len({m[1] for m in moved}), written))
    for n, why in skipped:
        print('ppu_hot_split: left at -O1: %s: %s' % (n, why))
    return 0


if __name__ == '__main__':
    sys.exit(main())
