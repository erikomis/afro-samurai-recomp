# fmodplug_spu_0017_at_00884700_spu_func_00000820: the FMOD SFX reverb block

Image `fmodplug_spu_0017_at_00884700` (BLUS30264 v20). Lifted body: `port/spu-v20/fmodplug_spu_0017_at_00884700/spu_recomp.c`, lines 1705–4217.
Native version: `native_reverb_0017.c`, `int afro_native_reverb_0017(spu_context* ctx)`.

## Inputs

Called from func_00002C88 (it sets R3 = dsp + 368 and swaps R6/R7). After the call, 2C88 sets R3 = 0 and returns.

| reg | meaning |
|---|---|
| $3 | S: the reverb state block (32496 bytes, 16-aligned) |
| $4 | in: interleaved float input, ns × ch words |
| $5 | out: interleaved float output (may be the same buffer as in) |
| $6 | ch, 1..8 (8 takes a separate quad path in the dither copy) |
| $7 | ns, samples per block (256 in the game) |
| $9 | dry gain, a float (word at dsp+0x806C); copied to $125 |
| $10 | speaker mask in the low 16 bits (rotqbyi(LD(+0x20),2)); copied to $127 |
| $8 | csflt from the caller; never read (dead) |
| $0, $1 | link and stack pointer |

The image's constant quads at 0x2D40 and 0x2D50 (+reloc) are shufb patterns: word swaps used by the Hadamard.

## State block layout (offsets from S)

| off | what |
|---|---|
| 0 .. 1023 | mono downmix (func_0090 writes it; the word at +0x410 points to it, saved and restored) |
| 1056 + 1024k, k = 0..8 | T windows: 9 taps of the shared delay line, 256 samples each |
| 10288 / 10292 / 10296 / 10300 / 10304 | lowpass gain: target / flag byte / cur / old / prev |
| 10308, 10312 | lowpass states z1, z2 |
| 10352 / 10384 / 10400 / 10432 / 10464 / 10496 | per-line feedback gain: new / flag bytes / cur / 1−cur / old / prev |
| 10528 (P2, 6 quads) | Hadamard outputs |
| 10688 (P1, 8 words) | line states |
| 10784, 10800 | pointers P1 and P2 (rewritten each call) |
| 10816 / 10848 / 10880 / 10912 | per-line crossfade coefficients: new / cur / prev / old |
| 10944 | Hadamard coefficient a |
| 10964 … 11000 | G2 and G1 smoothed gains (target / flag / cur / old / prev) |
| 11004 | late gain; 11024 allpass coefficient; 11028 line count (≤ 8) |
| 11072 | line EAs (8); 11136 delays; 11168 delays prev; 11200 second delays; 11264 delay flags (bytes) |
| 11280 | line masks; 11312 write positions; 11344 read positions U; 11376 old read positions; 11408 read positions V |
| 11440 | EA of the shared line; 11520 taps (9); 11568 taps prev; 11616 tap flags (bytes) |
| 11648 | shared line mask (quad); 11664 shared write position (quad); 11680 tap positions; 11728 old tap positions |
| 11776 .. 28239 | early-reflection buffer; 28240 ER mask (quad); 28256 ER position (quad); 28272 ER taps (7) |
| 28304 / 30352 | allpass A and B buffers |
| 32448 … 32484 | allpass masks, write and read positions |

## Stack frame (SP = $1 − 18736)

$80..$127 are saved at $1−16k and $0 at $1+16. Within the frame:
* SP+0: back chain
* SP+32 / 48..63: the 4-byte DMA sample and its landing quad
* SP+64: V table (8 window pointers)
* SP+96..127: early taps e[0..7]
* SP+128: U table
* SP+160: T table (9)
* SP+208..1247: pre-delay buffer
* V windows at SP+1248+1040k; U windows at SP+9584+1040k
* SP+17920: channel flag quad; SP+17936: ns·4 quad; SP+17952: SP+100 quad

## What a call does

1. Prologue: saves the registers. Computes 1/ns (frest/fi plus one Newton step, exactly as the SPU code does).
2. Dither copy in → out: +eps on even frames, −eps on odd ones, with eps = 0x26901D7C. ch == 8 uses a quad path.
3. Downmix to mono: **calls the lifted func_00000090 → func_00000098**.
4. Parameter step. Tap and line read positions, flags, crossfade and gain smoothing (cur/old/prev/flag) for the 8 lines, G1, G2 and the lowpass.
5. Clears the windows, then GETs (cmd 0x40): the 9 shared-line taps into T, the line windows into U (line count), and the per-channel windows into V. A window that wraps the ring buffer is split into two GETs. Each group ends with a tag wait.
6. A loop over the ns samples:
   - a 2-pole lowpass of the mono input into the pre-delay buffer, and a scatter of short taps into T;
   - 2 allpasses (A, B);
   - the ER buffer plus 7 ER taps;
   - up to 8 late lines. Each has optional tap-crossfade and delay-crossfade paths. Those paths use a synchronous 4-byte GET, **the lifted func_00002CF0**: 1 or 2 per line per sample while a delay or tap changes. Each line also has a gain-smoothing path;
   - an 8-point Hadamard (fused fma; P2 holds the outputs) scattered into T, plus short-delay scatters into V and U;
   - per channel: early sum + clamp(late sum, ±1) (+ dry·in), or a plain copy of in when the channel's mask bit is 0.
7. PUT (cmd 0x20) of the pre-delay buffer to the shared line and of the 8 T windows to the lines, then a tag wait.
8. Restores +0x410 and returns. The `heqi` HALT asserts check every DMA alignment and size.

Every float op is the toolkit's spu_fa/fs/fm/fma/fnms (RZ+FZ or AX). Compares use spu__sf_key.

## Outputs a caller can observe

* **LS**: out[ ]; the whole state block (windows, states, positions, flags, smoothing words, P2 quads, ER/AP buffers); the 18736-byte stack frame plus the saves at $1−768..$1 and $1+16. The native code writes all of these exactly as the lifted code does; the harness compares all 256 KB.
* **Main memory**: what the PUTs write. Same channel-op sequence: every spu_wrch value word 0, in order.
* **Registers**:
  * $0 and $1 keep their entry values.
  * **$3 is the last MFC_RdTagStat value**, exactly as the lifted code leaves it.
  * $80..$127 keep their entry values: the lifted epilogue reloads them.
  * `ctx->pc = $0`, and `tramp_fn = spu_indirect_branch` at host depth 0. These are SPU_RET's effects: the native routine does them itself, so `if (afro_spu_native(...)) return;` is correct.
* **Dead, may differ: $2 and $4..$79.** They are volatile; caller 2C88 does nothing with them after the call except set R3 = 0 and return. The port's check mode compares only $0, $1, $3 and $80..$127, which matches.

## The native version

* The structure follows the lifted code. Every float op is the host op under the runtime's FPCR (RZ+FZ, +DN in AX mode) plus the toolkit's range check: `|r| < FLT_MAX`, otherwise the toolkit helper on the same flushed operands. fma/fms/fnms are fused (`__builtin_fmaf`, `vfmaq_f32`). The file has `#pragma clang fp contract(off)`. **Do not build it with `-ffp-contract=fast` or `-ffast-math`**: with `-ffp-contract=fast` the NDK clang fuses two extra ops despite the pragma. The port's flags (none of these) are fine.
* Results are flushed (exp-0 → +0) when stored, as the SPU stores them.
* **The downmix (func_0090) and the 4-byte DMA (func_2CF0) stay calls into the lifted code**, with the lifted call bracket: link, image id, reloc, drain_ret_pc, host_depth, spu_drain_call, spu_img_restore.
* The DMA GET/PUT/tag-wait sequence is the same, with the same values. The HALT asserts are the same checks at the same points, with the same message and status.
* The sample loop (v2) keeps every position and state in registers. It reads parameters once per call and stores the final positions/states after the loop; the guards make that equivalent (see below). The Hadamard is NEON (`vrev64q`/`vextq` + `vfmaq`); a lane out of range redoes that quad lane by lane with the scalar exact ops.
* ARM64 only (arm_neon.h, `mrs fpcr`). It needs `spu_context.h` and `spu_helpers.h` from the toolkit's runtime/spu on the include path.

### Give-up rule (returns 0, writes nothing)

* FPCR is not RZ+FZ (DN allowed), interrupts are enabled, or the LS read/write diagnostics are armed (`g_spu_ls_rdiag > 0 || g_spu_ls_wdiag > 0`).
* S is not 16-aligned, or S+32496 runs past the LS. $1 is not 16-aligned, $1 < 18736, or $1 > 0x40000−32.
* ns not in 4..256 or not a multiple of 4. ch not in 1..8.
* in or out not 4-aligned (16-aligned when ch == 8). in or out runs past the LS, or overlaps S's block or the frame [SP, $1+32). S's block overlaps the frame. (in == out is allowed.)
* ER mask > 4115, allpass A mask > 511, allpass B mask > 523, shared mask ≥ 2^24, any line mask ≥ 2^24, or line count > 8. With these bounds no computed store can reach a parameter, mask, position or table word, so caching them is exact.
* The image quads at 0x2D40 or 0x2D50 (+reloc) are not the expected word swaps.

On realistic input none of these trigger: **0 give-ups in 187,728 realistic calls** (the two final runs).

## Verification (check_reverb.c)

The harness links a copy of the lifted spu_recomp.c (`lift/img/f17/`, unmodified) and the native file. It runs two worlds, each with its own ctx, 8 MB of fake main memory and a DMA log. The spu_wrch/rdch stubs execute GET/PUT with memcpy.

* Sessions of 40–240 consecutive blocks. FMOD-like parameters: delays, taps, masks 4095/8191/16383, short delays and taps, parameter changes that drive the crossfade and DMA4 paths.
* Configurations:
  * ch ∈ {1..8}, ns ∈ {256, 128, 64, 252, 200, 4}, reloc 0 or 0x4000, random S, R1 and in-place output;
  * dry ∈ {0, 1, 0.5, −0}; speaker masks with bits off;
  * every 3rd session in AX mode; host depth 0 in 1 of 4 sessions.
* Every 4th session is hostile: unstable gains, odd float bit patterns (Inf/NaN/denormal/±FLT_MAX), random state words, and misaligned EAs that make the HALT asserts fire.
* Compared after every call:
  * all 256 KB of LS;
  * main memory;
  * the DMA log;
  * $0, $1, $3 and $80..$127;
  * the rest of spu_context (pc, tramp_fn, status, …).

  After a HALT, LS, memory and status are compared; registers are mid-function in the lifted code, so they are not.

Final runs:

```
./check_reverb 120000 1
calls 120000 (897 sessions): realistic 93958 (gave up 0), hostile 26042 (gave up 0), halts 52 → calls with differences: 0
./cov/check_cov 120000 5     (another seed, built with -DNR_COV)
calls 120000 (912 sessions): realistic 93770 (gave up 0), hostile 26230 (gave up 0), halts 64 → calls with differences: 0
```

(See final_s1.txt and final_s5.txt; v1 and the first v2 build also ran 120k each with 0 differences.)

Coverage on the seed-5 run: all of these paths ran millions of times:
* float slow path: 104M ops;
* NaN clamp: 2.4M;
* Hadamard slow quads: 12.2M;
* DMA4 tap crossfade: 31.8M; DMA4 line crossfade: 31.8M;
* line-gain ramps; lowpass ramps;
* channels with the mask bit off (copy); dry mix.

Split GETs (tap, U and V) ran 13k–34k times each, and HALT asserts 64 times.

## Timing (Mac arm64, clang -O3, realistic input, ns = 256, 3000 calls; the machine had load ~30, so medians)

| ch | lifted | native v1 | native v2 (final) | speedup |
|---|---|---|---|---|
| 2 | 301 µs | 35.2 µs | **20.4 µs** | ×14.7 |
| 6 | 321 µs | 34.3 µs | **20.4 µs** | ×15.8 |
| 8 | 341 µs | 36.8 µs | **22.2 µs** | ×15.4 |
| 1 | 289 µs | 30.5 µs | **16.2 µs** | ×17.8 |

The lifted downmix call (func_0090/0098) is part of the native time: about 5 µs at ch 2. That makes it the next target if more is wanted.

## Integration

The port's dispatcher already has the slot: `port/afro_spu_native.c`, AFRO_NATIVE_REVERB, the weak `afro_native_reverb_0017`, `k_stack_frame` 0x4930 = 18736. Copy `native_reverb_0017.c` into port/native/ and build it like native_skin_8b2b.c (include path runtime/spu, -O3, without -ffp-contract=fast).

## Risks / caveats

* **The port's check mode (`AFRO_SPU_NATIVE=check`) is not a clean test for this routine.** The routine issues real channel ops. On the context copy its GETs/PUTs go through the shared MFC engine (`ctx->mfc_cache` is copied) into real main memory, and its PUTs land before the lifted call runs its own GETs. The data PUT is the same data the lifted call would PUT. The short-tap and short-delay scatters overwrite the window entries such an overlap could change, so the result should still match, but this is not proven. The Mac harness, with separate worlds, is the exactness proof.
* spu_img_restore after each call into lifted code could rewrite LS image bytes. The native code reads nothing from the image after the entry checks (the 0x2D40/0x2D50 patterns are checked at entry), so it behaves like the lifted code if that ever happens.
* LS watch/diagnostic probes inside the lifted LD/ST macros are bypassed. They are gated on, and the routine gives up when the diagnostics are armed. Diagnostic history at wrch sees only word 0 (spu_wrch uses only word 0).
* The routine relies on the FPCR the runtime sets around SPU code (RZ+FZ, or AX = RZ+FZ+DN). It checks FPCR on entry and gives up otherwise.
