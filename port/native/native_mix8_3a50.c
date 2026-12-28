/* Native replacement for the FMOD SPU mixer's mono -> 8 channel
 * accumulate, spu_0001_at_00849D80_spu_func_00003A50. See notes.md.
 *
 * int afro_native_mix8_3a50(spu_context* ctx)
 *   1: the call is complete. The local store and r2..r63 are what the lifted
 *      function leaves (r0, r1, r64..r127 are not touched by either),
 *      ctx->pc = r0 word 0 and, at host depth 0, ctx->tramp_fn =
 *      spu_indirect_branch (SPU_RET).
 *   0: nothing written: FPCR not in the SPU mode (RZ + FZ, DN optional), or
 *      interrupts enabled (the lifted loop may then leave mid-way).
 *
 * What it does (r3 = src, r4 = dst, r5 = count, r6 / r7 = gain pointers):
 *   g0 = the 4 words at r6, g1 = the 4 words at r7 (word loads, the SPU's
 *   rotate-and-insert sequence); for each mono sample s = word at src + 4i:
 *       dst[32i +  0..15] = fma(s, g0, dst[32i +  0..15])   (channels 0-3)
 *       dst[32i + 16..31] = fma(s, g1, dst[32i + 16..31])   (channels 4-7)
 *   two samples per loop pass (count >> 1 passes), then one more if the
 *   count is odd. Every quadword address is masked to the LS (& 0x3FFF0)
 *   and every word load is the SPU's rotqby of the containing quadword, so
 *   any alignment and the LS wrap behave as on the SPU.
 *
 * How it stays exact:
 *  - The prologue (gain loads, pointer copies) and the last two-sample pass
 *    and the odd-sample pass run as the lifted statements themselves, with
 *    the toolkit helpers, on u128 copies of the registers, so every register
 *    the lifted code leaves (r2..r32, r34..r63, garbage lanes included) is
 *    reproduced. The passes before the last only touch the local store and
 *    the pointer/counter registers, which are advanced in closed form.
 *  - Each pass is two runs for the lifter (fma for channels 4-7 then 0-3,
 *    store, the second sample, fma, store). Per run: both fmas as host
 *    fused multiply-adds (the spu_fma_d forms), and if any lane of either
 *    is not below FLT_MAX in magnitude, both are recomputed with spu_fma
 *    (the lifted exact copy). Loads and stores are in the lifted order
 *    (the second sample is read after the first two stores), so a source
 *    buffer overlapping the destination reads the same values.
 *
 * Plain C + arm_neon.h; needs spu_context.h / spu_helpers.h. */
#include "spu_context.h"
#include "spu_helpers.h"
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

#pragma clang fp contract(off)

/* test hook: runs that took the exact (helper) path in the bulk loop */
unsigned long long afro_native_mix8_exact_runs = 0;

#define LSM 0x3FFF0u

static inline float32x4_t ld_be(const uint8_t* ls, uint32_t a) {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(ls + (a & LSM))));
}
static inline void st_be(uint8_t* ls, uint32_t a, float32x4_t v) {
    vst1q_u8(ls + (a & LSM), vrev32q_u8(vreinterpretq_u8_f32(v)));
}
/* word 0 of rotqby(read128(a), a): the 4 bytes from a & 15 of the quadword
 * at a & 0x3FFF0, wrapping inside the quadword */
static inline uint32_t ld_word(const uint8_t* ls, uint32_t a) {
    const uint8_t* q = ls + (a & LSM);
    const uint32_t o = a & 15u;
    if (__builtin_expect(o <= 12u, 1)) { uint32_t w; memcpy(&w, q + o, 4); return __builtin_bswap32(w); }
    return ((uint32_t)q[o] << 24) | ((uint32_t)q[(o + 1) & 15] << 16) | ((uint32_t)q[(o + 2) & 15] << 8) | q[(o + 3) & 15];
}
static inline u128 to_u(float32x4_t v) { u128 u; memcpy(&u, &v, 16); return u; }
static inline float32x4_t to_f(u128 u) { float32x4_t v; memcpy(&v, &u, 16); return v; }

/* one run of the bulk loop: hi = fma(s, g1, d_hi), lo = fma(s, g0, d_lo) */
static __attribute__((noinline, cold)) void run_exact(float32x4_t s, float32x4_t g1, float32x4_t g0,
                                                    float32x4_t* hi, float32x4_t* lo, float32x4_t dhi, float32x4_t dlo) {
    *hi = to_f(spu_fma(to_u(s), to_u(g1), to_u(dhi)));
    *lo = to_f(spu_fma(to_u(s), to_u(g0), to_u(dlo)));
    __atomic_fetch_add(&afro_native_mix8_exact_runs, 1ull, __ATOMIC_RELAXED);
}
static inline void run(float32x4_t s, float32x4_t g1, float32x4_t g0, float32x4_t dhi, float32x4_t dlo,
                       float32x4_t* hi, float32x4_t* lo) {
    const float32x4_t fmax = vdupq_n_f32(0x1.fffffep127f), z = vdupq_n_f32(0.0f);
    const float32x4_t h = vfmaq_f32(dhi, s, g1), l = vfmaq_f32(dlo, s, g0);
    const uint32x4_t ok = vandq_u32(vcaltq_f32(h, fmax), vcaltq_f32(l, fmax));
    if (__builtin_expect(vminvq_u32(ok) == 0xFFFFFFFFu, 1)) {
        /* flush: FZ never yields a denormal, so only -0 -> +0, which is x + (+0) in RZ */
        *hi = vaddq_f32(h, z); *lo = vaddq_f32(l, z);
    } else {
        run_exact(s, g1, g0, hi, lo, dhi, dlo);
    }
}

/* passes 0 .. n-1 of the two-sample loop: LS only */
static void bulk(uint8_t* ls, uint32_t d, uint32_t s, uint32_t n, float32x4_t g0, float32x4_t g1)
{
    for (uint32_t k = 0; k < n; k++, d += 64u, s += 8u) {
        float32x4_t hi, lo;
        const float32x4_t s0 = vreinterpretq_f32_u32(vdupq_n_u32(ld_word(ls, s)));
        const float32x4_t d0 = ld_be(ls, d), d1 = ld_be(ls, d + 16u), d2 = ld_be(ls, d + 32u), d3 = ld_be(ls, d + 48u);
        run(s0, g1, g0, d1, d0, &hi, &lo);
        st_be(ls, d + 16u, hi);
        st_be(ls, d, lo);
        const float32x4_t s1 = vreinterpretq_f32_u32(vdupq_n_u32(ld_word(ls, s + 4u)));   /* after the stores */
        run(s1, g1, g0, d3, d2, &hi, &lo);
        st_be(ls, d + 48u, hi);
        st_be(ls, d + 32u, lo);
    }
}

static inline u128 add_all(u128 v, uint32_t k) { for (int i = 0; i < 4; i++) v._u32[i] += k; return v; }

int afro_native_mix8_3a50(spu_context* ctx)
{
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;
    if (ctx->int_enable) return 0;

    u128* const G = ctx->gpr;
    const u128 r1 = G[1];
    u128 r2 = G[2], r3 = G[3], r4 = G[4], r5 = G[5], r6 = G[6], r7 = G[7], r8 = G[8], r9 = G[9], r10 = G[10];
    u128 r11 = G[11], r12 = G[12], r13 = G[13], r14 = G[14], r15 = G[15], r16 = G[16], r17 = G[17], r18 = G[18];
    u128 r19 = G[19], r20 = G[20], r21 = G[21], r22 = G[22], r23 = G[23], r24 = G[24], r25 = G[25], r26 = G[26];
    u128 r27 = G[27], r28 = G[28], r29 = G[29], r30 = G[30], r31 = G[31], r32 = G[32], r34 = G[34], r35 = G[35];
    u128 r36 = G[36], r37 = G[37], r38 = G[38], r39 = G[39], r40 = G[40], r41 = G[41], r42 = G[42], r43 = G[43];
    u128 r44 = G[44], r45 = G[45], r46 = G[46], r47 = G[47], r48 = G[48], r49 = G[49], r50 = G[50], r51 = G[51];
    u128 r52 = G[52], r53 = G[53], r54 = G[54], r55 = G[55], r56 = G[56], r57 = G[57], r58 = G[58], r59 = G[59];
    u128 r60 = G[60], r61 = G[61], r62 = G[62], r63 = G[63];

    /* ---- prologue: the lifted statements (gains g0 -> r20, g1 -> r19) ---- */
    r41 = spu_il(4); r40 = spu_ls_read128(ctx, r6._u32[0] + 0x0);
    r36 = spu_il(8); r37 = spu_ls_read128(ctx, r7._u32[0] + 0x0);
    r14 = spu_ai(r7, 4); r21 = spu_ls_read128(ctx, r7._u32[0] + r41._u32[0]);
    r38 = spu_il(0); r31 = spu_ls_read128(ctx, r6._u32[0] + r41._u32[0]);
    r32 = spu_ai(r6, 4); r35 = spu_cwd(r1, 0);
    r28 = spu_il(12); r24 = spu_ls_read128(ctx, r7._u32[0] + r36._u32[0]);
    r13 = spu_ai(r6, 8); r39 = spu_rotqby(r40, r6);
    r15 = spu_ai(r7, 8); r34 = spu_rotqby(r37, r7);
    r26 = spu_ls_read128(ctx, r6._u32[0] + r36._u32[0]); r11 = spu_rotqby(r21, r14);
    r21 = spu_ori(r5, 0); r16 = spu_cwd(r1, 4);
    r14 = spu_ori(r4, 0); r29 = spu_shufb(r39, r38, r35);
    r27 = spu_shufb(r34, r38, r35); r30 = spu_rotqby(r31, r32);
    r22 = spu_ls_read128(ctx, r7._u32[0] + r28._u32[0]); r7 = spu_ai(r7, 12);
    r23 = spu_ls_read128(ctx, r6._u32[0] + r28._u32[0]); r6 = spu_ai(r6, 12);
    r17 = spu_cwd(r1, 8); r10 = spu_shufb(r11, r27, r16);
    r11 = spu_ori(r3, 0); r2 = spu_rotqby(r26, r13);
    r13 = spu_rotmi(r5, -1); r12 = spu_rotqby(r24, r15);
    r5 = spu_ori(r4, 0); r25 = spu_shufb(r30, r29, r16);
    r18 = spu_cwd(r1, 12); r8 = spu_rotqby(r23, r6);
    r19 = spu_shufb(r12, r10, r17); r20 = spu_shufb(r2, r25, r17);
    r9 = spu_rotqby(r22, r7); r20 = spu_shufb(r8, r20, r18);
    r19 = spu_shufb(r9, r19, r18);

    if (r13._u32[0] != 0) {
        r8 = spu_ori(r4, 0);
        r10 = spu_ori(r13, 0);
        r9 = spu_shlqbyi(r3, 0);
        r12 = spu_ila(0x10203);
        /* ---- passes 0 .. np-2 natively (they leave only the LS and the
         * pointer / counter registers behind) ---- */
        const uint32_t np = r10._u32[0];
        if (np > 1u) {
            bulk(ctx->ls, r8._u32[0], r9._u32[0], np - 1u, to_f(r20), to_f(r19));
            r8 = add_all(r8, 64u * (np - 1u));
            r9 = add_all(r9, 8u * (np - 1u));
            r10 = add_all(r10, 0u - (np - 1u));
        }
        /* ---- the last pass: the lifted statements (loc_00003B20) ---- */
        {
            spu_fd_ok ok = SPU_FD_INIT();
            r47 = spu_il(4);
            r54 = spu_ls_read128(ctx, r9._u32[0] + 0x0);
            r46 = spu_ai(r9, 4);
            r51 = spu_ls_read128(ctx, r8._u32[0] + 0x0);
            r10 = spu_ai(r10, -1);
            r52 = spu_ls_read128(ctx, r8._u32[0] + 0x10);
            r42 = spu_ls_read128(ctx, r8._u32[0] + 0x20);
            r43 = spu_ls_read128(ctx, r8._u32[0] + 0x30);
            r53 = spu_rotqby(r54, r9);
            r50 = spu_shufb(r53, r53, r12);
            r49 = spu_fma_d(&ok, r50, r19, r52);
            r48 = spu_fma_d(&ok, r50, r20, r51);
            if (!SPU_FD_ALL(ok)) { r49 = spu_fma(r50, r19, r52); r48 = spu_fma(r50, r20, r51); }
        }
        spu_ls_write128(ctx, r8._u32[0] + 0x10, r49);
        spu_ls_write128(ctx, r8._u32[0] + 0x0, r48);
        {
            spu_fd_ok ok = SPU_FD_INIT();
            r45 = spu_ls_read128(ctx, r9._u32[0] + r47._u32[0]);
            r9 = spu_ai(r9, 8);
            r44 = spu_rotqby(r45, r46);
            r5 = spu_shufb(r44, r44, r12);
            r4 = spu_fma_d(&ok, r5, r19, r43);
            r3 = spu_fma_d(&ok, r5, r20, r42);
            if (!SPU_FD_ALL(ok)) { r4 = spu_fma(r5, r19, r43); r3 = spu_fma(r5, r20, r42); }
        }
        spu_ls_write128(ctx, r8._u32[0] + 0x30, r4);
        spu_ls_write128(ctx, r8._u32[0] + 0x20, r3);
        r8 = spu_ai(r8, 64);
        r56 = spu_shli(r13, 6);
        r55 = spu_shli(r13, 3);
        r5 = spu_a(r14, r56);
        r11 = spu_a(r11, r55);
    }
    /* ---- loc_00003B90: the odd sample (the lifted statements) ---- */
    r6 = spu_andi(r21, 1);
    if (r6._u32[0] != 0) {
        r7 = spu_ila(0x10203);
        do {
            {
                spu_fd_ok ok = SPU_FD_INIT();
                r6 = spu_ai(r6, -1);
                r63 = spu_ls_read128(ctx, r11._u32[0] + 0x0);
                r60 = spu_ls_read128(ctx, r5._u32[0] + 0x0);
                r61 = spu_ls_read128(ctx, r5._u32[0] + 0x10);
                r62 = spu_rotqby(r63, r11);
                r11 = spu_ai(r11, 4);
                r59 = spu_shufb(r62, r62, r7);
                r58 = spu_fma_d(&ok, r59, r19, r61);
                r57 = spu_fma_d(&ok, r59, r20, r60);
                if (!SPU_FD_ALL(ok)) { r58 = spu_fma(r59, r19, r61); r57 = spu_fma(r59, r20, r60); }
            }
            spu_ls_write128(ctx, r5._u32[0] + 0x10, r58);
            spu_ls_write128(ctx, r5._u32[0] + 0x0, r57);
            r5 = spu_ai(r5, 32);
        } while (r6._u32[0] != 0);
    }

    G[2] = r2; G[3] = r3; G[4] = r4; G[5] = r5; G[6] = r6; G[7] = r7; G[8] = r8; G[9] = r9; G[10] = r10;
    G[11] = r11; G[12] = r12; G[13] = r13; G[14] = r14; G[15] = r15; G[16] = r16; G[17] = r17; G[18] = r18;
    G[19] = r19; G[20] = r20; G[21] = r21; G[22] = r22; G[23] = r23; G[24] = r24; G[25] = r25; G[26] = r26;
    G[27] = r27; G[28] = r28; G[29] = r29; G[30] = r30; G[31] = r31; G[32] = r32; G[34] = r34; G[35] = r35;
    G[36] = r36; G[37] = r37; G[38] = r38; G[39] = r39; G[40] = r40; G[41] = r41; G[42] = r42; G[43] = r43;
    G[44] = r44; G[45] = r45; G[46] = r46; G[47] = r47; G[48] = r48; G[49] = r49; G[50] = r50; G[51] = r51;
    G[52] = r52; G[53] = r53; G[54] = r54; G[55] = r55; G[56] = r56; G[57] = r57; G[58] = r58; G[59] = r59;
    G[60] = r60; G[61] = r61; G[62] = r62; G[63] = r63;
    /* SPU_RET */
    ctx->pc = G[0]._u32[0];
    if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
    return 1;
}
