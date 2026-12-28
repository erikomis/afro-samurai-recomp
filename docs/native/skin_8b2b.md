# Native skinning: `job_8B2B4776E3A079D8_spu_func_00000380`

Files in this folder:

- `native_skin_8b2b.c`: the native routine, `int afro_native_skin_8b2b(spu_context*)`.
- `check_skin.c`: the exactness and timing harness. `build.sh` builds it on the Mac.
- `spu_recomp.c` / `spu_recomp.h`: unchanged copies of the port's lifted image.
- `clean.c`, `symb.py`, `dag.py`, `canon.py`, `regs.py`: the analysis. `clean.c` is the lifted body without the duplicated fast copies. `symb.py` evaluates one loop iteration symbolically. `dag_out.txt` holds the per-output-word dataflow.

## 1. What the function does

It is the vertex loop of the skinning job: rigid skinning, one bone per vertex, four vertices per loop iteration ("group").

### Inputs

| reg | meaning |
|---|---|
| r1 word 0 | stack pointer (the frame is `[r1-0x380, r1)`) |
| r3 word 0 | LS address of the vertex buffer. It is both input and output (rewritten in place). |
| r4 | N = **low halfword of word 0** = number of groups. N = 0 skips the loop. |
| r5 word 0 | LS address of the bone matrix palette |
| r0 | link (return address) |
| r80..r125, r127 | callee-saved: saved to the frame and restored |

Input group k is at `r3 + 112k` (112 bytes, big-endian words):

| offset | content |
|---|---|
| 16j + 0/4/8 | vertex j position x, y, z (float), j = 0..3 |
| 16j + 12 | vertex j word copied unchanged (uv etc.) |
| 64 + 4j | vertex j bone index = low 16 bits (the high half is ignored) |
| 80 + 4j | vertex j normal: bytes (LSB first) x, y, z. The top byte is unused. |
| 96 + 4j | vertex j tangent: bytes (LSB first) x, y, z, w |

The bone matrix for index i starts at `r5 + 64*i`: four rows of four floats. The LS loads mask the address (`& 0x3FFF0`), so an unaligned r5 reads the floor and large indices wrap the LS. Columns 0..2 of all four rows are used; column 3 only shows up in garbage lanes (see §3).

### Per vertex (M = its bone, `Mrc` = row r, column c)

- **Position** (c = 0..2): `out_c = fa( fma(M2c, z, fm(M0c, x)), fma(M1c, y, M3c) )`.
- **Byte decode**: `dec(b) = fs(fa(q,q), 1.0)`, where
  - `f = cuflt(b)`
  - `t = fm(f, Y)`, with `Y = fi(255, frest(255)) = 0x3B808380`
  - `q = fma(fnms(t, 255, f), Y, t)`

  This is 2·b/255 − 1 computed the SPU way.
- **Normal**:
  - Transform: `Nc = fma(M2c, nz, fma(M1c, ny, fm(M0c, nx)))`.
  - Squared length: `s = fma(N2,N2, fma(N0,N0, fm(N1,N1)))`.
  - Square root: `y = fi(s, frsqest(s))`, `q = fm(y,s)`, `L = fma(fnms(y,q,1.0000001f), fm(q,0.5), q)`.
  - Inverse: `e = fi(L, frest(L))`, `e1 = fm(1,e)`, `inv = fma(fnms(e1,L,1), e, e1)`.
  - Pack: `cx = cflts(fm(fm(N0,inv),1023))`, `cy` the same with N1, `cz = cflts(fm(fm(N2,inv),511))`. The word is `(cx&0x7FF) | (cy&0x7FF)<<11 | cz<<22`.
- **Tangent**:
  - Transform: `Tc` = the same transform as the normal, applied to the decoded tangent bytes.
  - Byte: `ub(v) = cfltu(fm(fa(v,1),127.5)) & 0xFF`.
  - Word: `ub(dec(w))<<24 | ub(T2)<<16 | ub(T1)<<8 | ub(T0)`.

### Outputs a caller can observe

**Local store**
- **Output group k** at `r3 + 96k` (96 bytes): per vertex j the words x', y', z', normal, tangent, copied word.
  - All 24 words of a group are rewritten. No output word depends on the old contents (checked symbolically).
  - Every input/bone load of a group precedes its first output store, so in-place operation is safe: the output of group k ends at 96k+96 ≤ 112(k+1).
- **Register save area** in the frame: 47 quadwords at `r1-0x10 … r1-0x2F0`, plus `r1-0x380` = entry r1. These are written once in the prologue, from the entry values.
- **Scratch** at `r1new+0x20 … r1new+0x8F` (r1new = r1−0x380), rewritten in every iteration. Only the last iteration's values remain, and they come from the lifted last group (see §2).

**Registers at exit**
- r1: restored to the entry value (all lanes).
- r3 = `mpyui(r4, 96)` in each word, so word 0 = 96·N. This is the return value: the caller does `r8 = r3` and branches on it.
- r80..r125, r127: reloaded from the save area (= the entry values).
- r2, r4..r79: whatever the last group left (temporaries, garbage lanes included).
- r0, r126: untouched.
- `ctx->pc` = r0 word 0; `ctx->tramp_fn` = `spu_indirect_branch` when host depth is 0 (SPU_RET).

### Loop, calls, channels
- One loop: groups k = 0..N−1, back-branch `ceqh(r127, r116)`.
- No callees, no `spu_rdch`/`spu_wrch`, no DMA.
- There is a pending-interrupt check at the loop head (`int_enable && event_status & event_mask`).
- The function is pure compute: worth a native version.
- It is called from guest 0x140 (link 0x150) with r3 = input, r4 = count, r5 = palette.

## 2. The native routine

- **Prologue**: the native code writes the same 47 save-area quadwords.
- **Groups 0..N−2** are native. One group = 4 vertices = 4 NEON lanes. Each lane goes through exactly the SPU's operation sequence, operand order included (the SPU computed each vertex in lane 0 of separate vectors).
  - Matrices and positions are transposed into SoA form.
  - Outputs are transposed back and stored big-endian.
- **Group N−1 and the epilogue** run on the lifted code itself:
  1. The native code sets the loop-head registers in `ctx->gpr`:
     - the invariants, computed with the same helper calls as the lifted prologue
     - r1 − 896
     - r90 = r3 + 96(N−1)
     - r116 = N−1 in every halfword
     - the loop-carried r94..r97 / r105..r108 (below)
  2. It calls `func_000004E8`, the loop head's own lifted entry.
  3. That function leaves through `SPU_DIRECT` to `func_00001358`, the epilogue. If the runtime queued that function in `tramp_fn` instead of tail-calling it, the routine restores `tramp_fn` and calls it, as lifted 380 runs it inline.

  This way r2, r4..r79 (the last group's temporaries) and the epilogue are bit-for-bit the lifted ones.
- **Loop-carried state** (found with `live.py` and checked by the harness):
  - r94+j: word 0 = vertex j's tangent word of group N−2. It is built byte by byte, so the next group's temporaries r25/r32 etc. hold its bytes. Words 1..3 are never written in the loop.
  - r105+j: the packed normal, built by three selb. The SPU transforms the normal as the vector `N = (col0, col1, col2, col3)` and normalises and packs all four rotations. Lane i of r105+j is `pack(N[i], N[i+1], N[i+2])`, where lane 0 is the stored normal and the other lanes use the bone's column 3.
  - `loop_regs_fast`/`loop_regs_slow` compute these lanes for group N−2. A first version that left them alone gave differences in r25/r32/r35/r59 only. Handing off two groups also worked, but cost about 300 ns more per call.

### Float exactness
- **FPCR**: the routine requires RZ+FZ (with or without DN), the mode `spu_float_mode_enter` sets. It reads FPCR and gives up otherwise.
- **Fast path**: no per-operation range checks. A group is accepted only when:
  - every float it reads (x, y, z, rows 0..3 of columns 0..2) has |value| < 2^60, which also excludes all exponent-255/NaN/Inf patterns, and
  - s is a normal number (≥ 2^-126).

  Under these bounds no result can reach FLT_MAX:
  - sums of ≤ 3 products < 2^122
  - s < 2^125
  - the sqrt/reciprocal chain stays within 2^±64

  Then:
  - The host RZ result equals the SPU truncation.
  - Denormal inputs read as zero on both sides, and tiny results become zero on both sides.
  - Only the sign of a zero can differ: the SPU makes every zero +0. A zero's sign changes nothing downstream (s and L > 0, the conversions ignore it, v+1 does not care) except the stored position floats, which get `+ (+0)` (−0 → +0 in RZ).
  - The byte decode needs no check at all. `afro_native_skin_dec_test` is compared on all 256 bytes against the exact helpers.
- **Exact path**: a group that fails the bounds is recomputed lane-wise with the toolkit's `spu_fm/fa/fs/fma/fnms/fi/frest/frsqest/cuflt/cflts/cfltu`, the functions the lifted second copy calls. So the lifted function's result holds in every mode:
  - in RZ, SPU-exact
  - under `SPU_APPROX_FLOAT` (RZ+FZ+DN), the ax forms, which equal the fast forms wherever the fast forms are in range.

### Give-up rule (returns 0, nothing written: LS, registers and ctx untouched)
The routine gives up when any of the following holds:
- FPCR is not RZ+FZ(+DN).
- `ctx->int_enable` is set.
- N < 2.
- r1 or r3 is not 16-byte aligned.
- r1 < 0x380.
- The buffer `[r3, r3+112N)` does not fit below 256 KB.
- The buffer overlaps the frame.
- Any bone row of any group (including the lifted last one) lies inside the frame or inside the buffer. A quick test on the largest index runs first; the exact per-row test runs only when the quick test is unsure.

Unusual float values do **not** cause a give-up: they take the exact path for that group.

**Bone rows inside the in-place buffer** (the coordinator's question): the order of reads and writes would in fact match. Both versions process groups in order. Within a group, every input and bone load comes before the first output store: in the lifted body all loads from r13/r98/r75/r24/r26/r80 are at `clean.c` lines ≤ 846, and the first output store is at line 847. So both versions read the same bytes.

The harness's layout case "bones inside the buffer" ran with 0 differences before the check was added. The routine still gives up on such layouts now, as the coordinator asked. Realistic layouts never have them.

### Registers treated as dead
**None.** The harness compares all 128 registers, the whole 256 KB LS, `pc` and `tramp_fn`.

`ctx->fd_skip` is not used on arm64 (`SPU_FD_TRY` is 1 there). The routine does not touch the context state that lifted 380 does not touch.

For a possible future all-native variant, I traced the guest code after the return: 0x150 → 0x190 → 0x4308 → 0x43B4/0x4324 → `SPU_RET` to the job kernel. That path reads only r3 (copied to r8) and registers it writes itself first. So r2, r4..r79 are dead after the call, and by the SPU ABI they are volatile anyway. The scratch and save area below the caller's sp are dead too.

Such a variant would save the lifted last group (~300 ns per call). It would differ from lifted in those registers and in the dead frame, so a full-context check (like `AFRO_SPU_NATIVE=check`) would flag it. I did not implement it.

## 3. Verification (`./check_skin [calls] [seed]`)

**Case kinds**
- Realistic: random unit-quaternion rotations ± scale + translation, positions ±3, random bytes, high index half random, N 2..255.
- Scaled.
- Fuzz floats.
- Special patterns: ±0, denormals, exp-255, huge, ~2^60, ~2^-64.
- Zero/degenerate bones.
- Index wrap.
- Layout edges: N 0/1, unaligned r3/r1, buffer touching the frame, buffer at the LS end or wrapping, bones in or next to the frame, bones in the buffer, unaligned bone base.

**Common settings**
- The whole LS and all registers start random.
- host_depth is 0/1, and `g_spu_direct` is 0/1 (so the epilogue is reached both by tail call and by trampoline).

**Passes**
- RZ+FZ.
- RZ+FZ+DN.
- RZ+FZ with every group forced through the exact path.

**Results, seeds 7 and 12345**

| | per seed |
|---|---|
| calls | 36 000 |
| native calls | ≈ 33 470 |
| vertices | ≈ 7.95 M |
| calls differing | **0** |
| give-ups that wrote | 0 |

- All 256 decode bytes match in both modes.
- The default FPCR (round to nearest) leads to a give-up.

**Give-ups**
- Realistic and realistic-scaled: 0 of 15 591.
- Index wrap: 640 of 956 (rows landing in the frame or buffer).
- Layout edges: 1065 of 1392 (intended).

**Exact path**
- Realistic groups: 0 of 922 176.
- Fuzz and special-pattern groups: about 98%.

## 4. Timing (Mac arm64, clang -O3, RZ+FZ, realistic data; best of 5)

| N groups (vertices) | lifted | native | speed-up |
|---|---|---|---|
| 4 (16) | 1190 ns (74 ns/vertex) | 540 ns (34) | ×2.2 |
| 16 (64) | 4460 ns (70) | 900 ns (14) | ×5.0 |
| 64 (256) | 17 500 ns (68) | 2 300 ns (9.0) | ×7.6 |
| 256 (1024) | 70 000 ns (68) | 8 000 ns (7.8) | ×8.7 |

- Native costs ≈ 29 ns per group (7 ns per vertex), against ≈ 275 ns per group lifted.
- Fixed cost per call ≈ 450 ns: one lifted group through `func_000004E8` (≈ 300 ns) plus the prologue saves, the register setup, `loop_regs` and the prescan.
- Break-even is at N ≈ 2.

## 5. Risks / integration notes

- **N on the device is unknown.** The benefit grows with N (×2.2 at 4 groups, ×7.6 at 64). It is worth logging the N distribution once.
- **Android untested.** The file compiles cleanly with the NDK clang (`--target=aarch64-linux-android29 -O3`), but has not been run or timed on the device.
- **Build requirements**:
  - It needs the toolkit's `spu_context.h`/`spu_helpers.h` on the include path (same as the lifted TUs).
  - It needs the non-static lifted symbols `job_8B2B4776E3A079D8_spu_func_000004E8` and `job_8B2B4776E3A079D8_spu_func_00001358`.
  - `#pragma clang fp contract(off)` keeps clang from fusing operations.
- **Hook placement**: the hook must sit only at the top of func_00000380, not in 4E8 or 1358 (the routine calls those).
- **Re-lifting**: if the job is re-lifted with a different register allocation or lifter version, the hand-off assumptions must be re-derived by re-running `symb.py`/`live.py` on the new body: which registers are loop-carried, the save offsets, and the 4E8/1358 entry points.
- **Stats**: `afro_native_skin_slow_groups` (a relaxed atomic) counts exact-path groups and can be logged. `afro_native_skin_force_slow` is a test switch.
