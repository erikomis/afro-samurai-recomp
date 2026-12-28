# Verification of the second batch of native SPU routines

Each routine was run against its lifted function (port/spu-v20, hook lines
removed) in a two-copy Mac harness: random but realistic contexts plus
fuzzed and special floats, layout edges, FPCR RZ+FZ, RZ+FZ+DN and the default
mode (where every routine must give up), host depth 0 and 1. The whole
spu_context was compared, then the ABI-live part the port's check mode
compares: the LS outside the callee's stack frame, r0, r1, r3 when the
function returns a value, r80..r127, pc, tramp_fn and the rest of the struct.
Planted one-line bugs were caught (skin2/skin3: 6 of 6).

| routine | lifted function | verdict | realistic give-ups | Mac speed-up |
|---|---|---|---|---|
| skin2 | job_8B2B func_00001430 | ABI-live exact, ~1M calls | 0 | 8.5-9.1x |
| skin3 | job_8B2B func_000029A0 | ABI-live exact, ~1M calls | 0 | 7.7-8.4x |
| synth | spu_0001 func_00013E50 | ABI-live exact as written | 0 | 5.8x |
| resamp | spu_0001 func_00006CA0 | corrected, then ABI-live exact | 0 | 8.5-11.9x |
| dct64 | spu_0001 func_00013790 | corrected, then ABI-live exact | 0 | 5.7x |
| biquad | fmodplug 0011 func_00000898 | corrected, then ABI-live exact | 0 (stable 1/2/6/8 ch) | 9.5-18x |
| getbits | spu_0001 func_0000DE60 | corrected, then exact on all of r3 | 0 | 3.3x |

What the corrections fixed (the first drafts):
- resamp: did not compile (u128 has no `_f`); flushing -0 with `f + 0.0f`
  quieted an exponent-255 sample (0x7F96841A -> 0x7FD6841A): now flushed in
  the integer domain.
- dct64: did not compile (spu_helpers.h missing); assumed the shuffle
  patterns at 0x1B210/0x1B230/0x1B240 and claimed a 2^24 bound that does not
  hold: now gives up unless the patterns are the image's and every constant is
  below 2^8 (mpg123 cos tables peak near 10.2).
- biquad: did not compile (spu_helpers.h missing); states past FLT_MAX
  saturated on the host but not on the SPU (now checked per sample, with an
  exact tail through the toolkit helpers); a forward-overlapping bypass copy
  used memmove where the lifted copy smears (now gives up); entry states were
  flushed instead of copied raw.
- getbits: wrote 0 to r3 words 1..3 where the lifted code leaves data there
  (r3 feeds shufb at some call sites): all four lanes are now computed. The
  check mode compares all of r3 for it.

None of the seven issues DMA or channel operations, so the on-device check
mode can check all of them. They stay off by default until it has.

## Third batch: skin4 and mix8_38e0

| routine | lifted function | verdict | realistic give-ups | Mac speed-up |
|---|---|---|---|---|
| skin4 | job_8B2B func_000035A0 | ABI-live exact as written, ~200k calls | 0 | 7.3-8.0x |
| mix8_8 | spu_0001 func_000038E0 | corrected, then ABI-live exact, 300k calls | 0 | 6.0x |

The first mix8_38e0 draft loaded the two gain vectors in order 0..3; the
lifted prologue places gain j in word slot ((r1 >> 2) + j) & 3 (shufb with
spu_cwd(r1, ...)), so with r1 & 0xC nonzero the channels came out rotated
(r1 0x3FFE4: lifted 4 1 2 3 8 5 6 7, draft 1 2 3 4 5 6 7 8). The ABI keeps
r1 16-aligned, so the game should never hit it; the corrected routine places
the gains the lifted way at no cost. Planted bugs caught: skin4 18 of 18,
mix8_38e0 11 of 11. Both off until the tablet check.
