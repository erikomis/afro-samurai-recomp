# Native FMOD SPU mixer routines: powf4 (`func_0000F088`) and mix8 (`func_00003A50`)

Image: `spu_0001_at_00849D80` (the FMOD SPU mixer). Both routines are exact. In every test case they leave the **whole `spu_context`** byte-identical to the lifted function: all 128 registers, all 256 KB of LS, `pc`, `tramp_fn` and every other field.

## Files in this folder

| file | what it is |
|---|---|
| `native_powf4_0001.c` | `int afro_native_powf4_0001(spu_context*)` |
| `native_mix8_3a50.c` | `int afro_native_mix8_3a50(spu_context*)` |
| `check_mix.c` | Exactness + timing harness for both routines (`./check_mix [calls] [seed]`, `./check_mix time`) |
| `build.sh` | Mac build of the harness, then an NDK compile of each native file |
| `lifted.c` | The lifted functions, cut unchanged from `spu_recomp.c` with the hook lines removed: `func_00003A50` + its three resume entries (`3B20`, `3B90`, `3BA0`) and `func_0000F088`. It is compiled at -O3 with `-DSPU_USE_DISPATCH_MT -DSPU_LS_NO_DIAG`. |
| `spu_recomp.c/.h` | Copy of the port's image, with the two `/* afro_spu_native */` lines deleted |
| `f250.c`, `live_f250.py` | Liveness proof for the opt-in powf4 variant (§1.4) |
| `results_*.txt` | The last check run and timing runs |

The contract follows `port/afro_spu_native.c`:
- **Return 1:** the call is complete. The LS and registers are as the lifted function leaves them, `ctx->pc = r0` word 0, and `ctx->tramp_fn = spu_indirect_branch` if `host_depth == 0`. This is SPU_RET exactly; in this runtime `g_spu_trampoline_fn` is `ctx->tramp_fn`.
- **Return 0:** nothing was written.

Neither routine touches the stack, so `k_stack_frame = 0` in afro_spu_native.c is right for both.

---

## 1. powf4: `spu_0001_at_00849D80_spu_func_0000F088`

### 1.1 What the lifted function is
- One straight-line run of about 110 SPU instructions: `r3 = powf4(r3, r4)`, four lanes.
  - No branch, no LS access, no call, no interrupt check.
  - It writes all of r2..r79. r0, r1 and r80..r127 are untouched.
- Dataflow:
  - **log2 part:**
    - `m` = the mantissa of |x| scaled into [0.5, 1). If m < √½, then m is doubled and e is decremented.
    - `z = (m−1)/(m+1)`, computed with `frest` + `fi` + one Newton step.
    - An odd polynomial in z²; then `log2|x| = e + (m−1)·0x3FB8AA3A + …`.
    - x with exponent 0 gives the pattern 0xFFFFFFFF.
  - **exp2 part:** `t = y·log2|x|`, then `i = cflts(t + (t<0 ? 0 : 0.99999994))`, then `2^i` via the exponent field, times a degree-6 polynomial in `(i−t)·ln2`.
  - **Clamps:**
    - t > 128.99998: the result is 0x7FFFFFFF.
    - t < −126: the result is +0.
  - **Sign:** negated if x < 0 and the integer part of |y| is odd.
  - x = ±0 or a denormal gives +0.
- The lifter emits the run twice:
  - a **fast copy**: host float ops, each result range-checked (`spu_*_d`);
  - an **exact copy**: the `spu_fa/fm/fma/...` helpers, run from the entry values if any lane of any of the 30 float results was not below FLT_MAX.

### 1.2 Native version
- **`fast_path`:** the same 30 float operations, in the same order, with the same operands. Each is one NEON instruction (`fmla`/`fmls` for fma/fnms, `fneg`+`fmla` for fms).
  - The range check is a running `max |s|`. FMAX propagates NaN, so it fails exactly when one of the lifted per-op checks fails.
  - The −0 → +0 flush is `s + 0`. Under FZ the host never produces a denormal, so `spu__nv_flush` only changes −0, and `−0 + +0 = +0` in RZ.
  - The integer ops are bit-exact equivalents of the helpers:
    - `frest`: TBL lookup of the SPU fraction table (the helper does four scalar table loads).
    - `fi`: the helper's arithmetic.
    - `csflt/cflts/cfltu`: the helper's conversion.
    - `fcgt/fceq`: on values the fast path can only hold as +0 or normal numbers, where the SPU key compare equals the host compare. `fceq(|x|, 0)` is "exponent field 0", exactly.
  - All 78 results are then stored to r2..r79.
- **`exact_path`:** the lifted exact copy, statement for statement (text taken from the lifted body). It is used:
  - when the fast check fails;
  - directly, without trying the fast path, when some lane has x of exponent 0 or y of exponent 255. Those lanes always fail the fast copy's check: `r46` is 0xFFFFFFFF, a host NaN, or y is a host Inf/NaN.
- **Gives up (returns 0)** only when FPCR is not RZ+FZ (DN optional). There is no LS access and no interrupt check, so there is nothing else to refuse.

### 1.3 Dead registers
- **Default build:** none. All 78 written registers match the lifted values.

### 1.4 Opt-in `-DAFRO_NATIVE_POWF4_R3_ONLY`
- The fast path stores only r3. r2 and r4..r79 keep their entry values where the lifted function leaves its temporaries. The exact path is unchanged.
- It is safe because those registers are dead after every call:
  - `live_f250.py` runs a backward liveness analysis over the only caller, `func_0000F250`. All 12 `brsl` call sites are there; the other functions that call F088 are its resume-entry duplicates.
  - The two callees are summarised:
    - F088: reads {r3, r4}, writes r2..r79.
    - `func_0000DE60`: reads {r3, r4}, writes {r2, r3, r16, r17, r18} on every path.
  - Interrupt exits resume at the same pc, so they are treated as no-ops.
- Result: with r0, r1, r3, r80..r127 live at F250's own return (the SPU ABI), **no** r2/r4..r79 value from any powf4 call is read before it is overwritten.
- With *every* register assumed live at F250's return, they reach the return unwritten. So the proof rests on F250's caller following the ABI, the same assumption as the tablet check mode (r0, r1, r3, r80..r127).
- Checked with `check_mix_r3only`: 0 differences in everything except powf4's r2, r4..r79.

## 2. mix8: `spu_0001_at_00849D80_spu_func_00003A50`

### 2.1 What the lifted function is
- Inputs:
  - r3 = src (mono float samples)
  - r4 = dst (8 interleaved float channels per sample, 32 bytes)
  - r5 = count (32-bit word)
  - r6 / r7 = pointers to gains g0 (channels 0-3) and g1 (channels 4-7)
- Prologue:
  - The 8 gains are word-loaded (`lqd` + `rotqby`) and inserted into r20 / r19 with `cwd(r1, 0/4/8/12)` + `shufb`. The insert slots follow r1's low bits.
  - r13 = count >> 1.
- Loop of count>>1 passes. Each pass is two lifter runs:
  1. Sample s0 = word at src. Read the 4 dst quadwords. `fma(s0, g1, d[16..31])`, `fma(s0, g0, d[0..15])`. Store +0x10, +0x00.
  2. Then sample s1 = word at src+4. `fma` into d[32..63]. Store +0x30, +0x20.

  Every LS address is masked (`& 0x3FFF0`), so dst's low 4 bits are dropped and the buffers wrap the LS.
- An odd count does one more sample at loc_3BA0.
- Registers left behind:
  - r2..r32 and r34..r63 (the prologue's gain/shuffle temporaries, the last pass's loads and fma results in r3/r4/r48/r49, pointer and counter registers with all lanes advanced, and the odd sample's temporaries).
  - r33, r64..r127, r0, r1 are untouched.
- Each run's fmas have the same fast/exact pair as powf4.

### 2.2 Native version
- **Prologue, the last pass, the odd sample and the post-loop updates:** the lifted statements themselves, transcribed, using the helpers on `u128` copies of the registers. Every register is reproduced, garbage lanes included.
- **Passes 0..np−2 (`bulk`):** NEON.
  - Per run: two host fmas (`vfmaq_f32`, operands as in `spu_fma_d`), a range check, and the `+0` flush. If any lane of either fma fails, both are recomputed with `spu_fma`, which is the lifted exact copy.
  - Loads and stores are in the lifted order, so a src overlapping dst reads the same values: s1 is read after the first two stores.
  - Word loads reproduce `rotqby` of the containing quadword, including unaligned src that wraps inside the quadword.
  - These passes leave only the LS and the pointer/counter registers behind. Those are advanced in closed form (+64·k, +8·k, −k in all lanes).
- **Gives up (returns 0)** when:
  - FPCR is not RZ+FZ (DN optional);
  - `ctx->int_enable` is set: the lifted loop checks for pending events every pass and may leave mid-way.
- There is no count limit: a garbage count costs the same time as the lifted loop.
- **Dead registers:** none; all 128 registers match.

---

## 3. Test coverage and results

Each case:
- builds a random context: all 128 registers random, the whole LS random for mix8, `host_depth` 0/1, `g_spu_direct` 0/1, `steps` 1/2;
- runs the lifted function and the native routine on separate copies;
- compares the **entire `spu_context` struct** with memcmp (the `ls` pointer is excluded).

Give-ups are checked to have written nothing at all.

### 3.1 powf4 kinds
- realistic x ∈ (0, 4], y ∈ [−8, 8]
- volume curves (x ∈ [0, 1], y ∈ {0.5, 2, 1/2.2, 2.2, 3, 0.25, 1.5})
- 10^(dB/20) and 2^y
- negative x with integer and half-integer y (the sign rule)
- ±0 and denormal x lanes
- range edges (t = y·log2 x near 125..130 and −128..−124, the clamps)
- fuzzed bit patterns
- special words: ±0, denormals, exponent-255, near FLT_MAX, small integers, huge, tiny

### 3.2 mix8 kinds
- realistic (256/512 samples, or 1..2048; gains [0, 1], samples [−1, 1], dst ±2)
- small and odd counts 0..7
- fuzzed floats (overflowing products)
- special words in gains, samples and dst
- src inside or overlapping dst, gains inside dst
- layout edges:
  - unaligned src (`rotqby` wrap), unaligned dst, unaligned gains
  - dst, src or gains wrapping the LS end
  - r1 not 16-aligned (`cwd` slots move)
  - counts up to ~9000 (the loop wraps the whole LS)
- interrupts enabled (must give up)

### 3.3 Passes
- **Pass 0:** FPCR RZ+FZ.
- **Pass 1:** FPCR RZ+FZ+DN (SPU_APPROX_FLOAT; the exact helpers then take their `spu__ax_*` forms).
- **Pass 2:** RZ+FZ with powf4 forced through its exact path.
- **Final check:** at the default FPCR (round to nearest) both routines must give up.

### 3.4 Result of `./check_mix 20000 <seed>`

This was run with seeds 1, 2, 3, 21, 22 and 23. Every run reported "OK: 0 differences (whole spu_context compared)".

| pass 0 (RZ+FZ), seed 23 | calls | differ | exact-path use |
|---|---:|---:|---|
| powf4 realistic / volume / dB / negative x | 136 k | 0 | 0 calls |
| powf4 zero x / range edges / fuzz / special | 64 k | 0 | 50 k calls |
| mix8 realistic + small/odd | 11 k | 0 | 0 runs |
| mix8 fuzz / special / overlap | 5.6 k | 0 | 711 k runs |
| mix8 layout edges | 2.6 k | 0 | 0 runs |
| mix8 interrupts enabled | 802 | gave up 802, wrote nothing | — |

Pass 1 (DN) and pass 2 (forced exact) also showed 0 differences (`results_check.txt`). `check_mix_r3only 10000` also passed.

### 3.5 Mutation check (the harness catches real errors)

Each of these one-line changes was caught (FAIL):

| mutation | result |
|---|---|
| powf4: a constant off by one ulp | caught |
| powf4: r21 left non-zero | caught |
| powf4: no −0 flush | caught |
| mix8: s1 read before the stores | caught |
| mix8: fma unfused (mul + add) | caught |
| mix8: no exact fallback | caught |
| mix8: no 16-byte LS mask | caught |
| mix8: no −0 flush | caught |

Two changes were *not* caught, because they are provably unreachable:
- dropping the exponent-255 patch of `cfltu(|y|)`: such a y always fails the fast check through r37;
- dropping the range check on the final `r8·r5`: r8 ≤ 1 and r5 ≤ 2^127 whenever the other checks pass.

The native code keeps both anyway, to mirror the lifted code.

## 4. Timing

- **Machine:** Mac, Apple arm64. It was heavily loaded by other sessions (load average 15–30); numbers are the minimum over 25 reps, single thread.
- **Method:** the lifted copy at -O3 like the Android SPU TUs. Both functions are called directly, so the port's hook dispatch (`afro_spu_native`) and the lifted function's entry before the hook are *not* included; in the port each call pays those on top of the native time.

| routine / input | lifted | native | speed-up |
|---|---:|---:|---:|
| powf4, realistic x^y | 69.7 ns | 35.2 ns | ×1.98 |
| powf4, volume curves | 70.5 ns | 36.1 ns | ×1.95 |
| powf4, 10^(dB/20) | 69.7 ns | 36.2 ns | ×1.93 |
| powf4, a ±0/denormal x lane (exact path) | 236.7 ns | 214.2 ns | ×1.11 |
| powf4 `R3_ONLY` build, realistic | 70.3 ns | 21.1 ns | ×3.34 |
| mix8, n = 1 sample | 34 ns | 33 ns | ×1.02 |
| mix8, n = 16 | 58 ns | 42 ns | ×1.37 |
| mix8, n = 64 | 149 ns | 86 ns | ×1.74 |
| mix8, n = 256 | 520 ns (2.03 ns/sample) | 261 ns (1.02 ns/sample) | ×1.99 |
| mix8, n = 512 | 1005 ns | 498 ns | ×2.02 |
| mix8, n = 1024 | 1975 ns | 953 ns | ×2.07 |

Notes:
- **powf4:** the default build's time is about half the computation and half storing 78 registers (the `R3_ONLY` build shows the split).
- **x = 0 lanes:** these always take the exact helper path in both the lifted code and the native routine (about 215–235 ns). If the game calls powf4(0, y) often, a native exact formula for those lanes would be the next step; it has not been written.
- **mix8:** the fixed cost (prologue, last pass, odd sample, 61 register write-backs) is about 30 ns. The bulk is about 1 ns/sample against 2 ns/sample.
  - A 4-sample loop with one combined check, valid only when src and dst provably do not overlap and do not wrap, could go further. It was not done; the 2× version keeps the strict lifted load/store order for every layout.
- Android timing has not been measured (no device was touched).

## 5. NDK build

`build.sh` compiles both files, and the `R3_ONLY` variant, with:

```
NDK clang --target=aarch64-none-linux-android31 -O3 -Wall -Wextra -c -DSPU_USE_DISPATCH_MT -DSPU_LS_NO_DIAG -I…/runtime/spu
```

They compile with no warnings.
- Undefined symbols: `spu_indirect_branch`, plus what the toolkit helpers' fix-up paths use (`fprintf`, `getenv`, `snprintf`, `stderr`) and `__aarch64_ldadd8_relax` for the test counters. The lifted TUs need the same symbols.

## 6. Bringing them into the port (not done here)

1. Copy the two `.c` files to `port/native/`. The weak stubs in `afro_spu_native.c` are then overridden. The test-hook globals `afro_native_powf4_force_exact`, `afro_native_powf4_exact_calls` and `afro_native_mix8_exact_runs` are harmless; the counters are only touched on the exact path.
2. On the tablet, run `AFRO_SPU_NATIVE=check` with 0 differences for `powf4` and `mix8`, then enable them.
3. `-DAFRO_NATIVE_POWF4_R3_ONLY` is optional. It passes the tablet check, which compares r0, r1, r3, r80..r127, but it is the weaker form (§1.4).
