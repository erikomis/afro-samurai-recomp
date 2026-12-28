/* Native replacement for the FMOD SPU mixer's MPEG/MP3 32-sample polyphase
 * synthesis filter, spu_0001_at_00849D80_spu_func_00013E50.
 *
 * int afro_native_synth_0001(spu_context* ctx)
 *   1: the call is complete. The 32 output int16 PCM samples in LS (and all
 *      callee-saved registers r80..r127, r0, r1) match the lifted function
 *      bit-for-bit, ctx->pc = r0 word 0 and, at host depth 0, ctx->tramp_fn
 *      = spu_indirect_branch (SPU_RET). The function is void (r3 is dead).
 *   0: nothing was written (not the LS, not a register, not ctx); run the
 *      lifted function.
 *
 * Signature on entry:
 *   r3 (W0):  window / D-table base in LS (16-byte aligned, 1088 B read)
 *   r4 (idx): ring-buffer offset
 *   r5 (st):  output sample stride in int16 units (1 = mono contiguous, 2 = stereo)
 *   r6 (out): output int16 buffer in LS
 * Static LS addresses read:
 *   0x1EF10 word 0: V ring pointer (V0 = ls_u32(0x1EF10) - 4*idx + 64)
 *   0x1ED20 + ((V0   << 2) & 48): forward unaligned shufb pattern
 *   0x1ECE0 + ((Vrev << 2) & 48): reverse unaligned shufb pattern
 *   0x1B260: scale vector K_FWD for samples 0..15 (samples 17..31 use -1.0f)
 *   0x1B250: shufb pattern packing 8 clamped int32 lanes into 8 int16 lanes
 *
 * How it stays exact:
 *  - Every 16-tap dot product computes the exact same four 4-wide products
 *    p_j = fm(fm(shufb(v_j, v_{j+1}, pat), w_j), K), horizontal reductions
 *    q_j = (p_j[0] + p_j[2]) + (p_j[1] + p_j[3]), and left-to-right sum
 *    ((q_0 + q_1) + q_2) + q_3, using 4x4 NEON transposes so all operations
 *    stay 4-wide vector float in RZ+FZ mode with zero scalar float overhead.
 *  - Sample 16 uses the exact 8-tap FMA chain in order i = 1, 0, 2, 3, 4, 5, 6, 7.
 *  - Float inputs are bounded on the fly (|x| < 2^28, which also excludes
 *    exponent-255 / NaN / Inf); under that bound no product or sum can
 *    overflow or reach SPU extended range, and vcvtq_s32_f32(x * 32768.0f)
 *    matches spu_cflts(x, 158) bit-for-bit. Any group exceeding the bound
 *    falls back to the toolkit's spu_helpers.h exact path.
 *  - Groups of 8 samples are written in the same order as lifted (0..7, 8..15,
 *    16..23, 24..31), matching even if out aliases V/W.
 *
 * Plain C + arm_neon.h; needs spu_context.h and spu_helpers.h. */
#include "spu_context.h"
#include "spu_helpers.h"
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

#pragma clang fp contract(off)

/* test hooks: force exact helper path; count 8-sample groups taking it */
int afro_native_synth_force_slow = 0;
unsigned long long afro_native_synth_slow_groups = 0;

#define LSM 0x3FFF0u
#define BIG_F 0x4D800000u   /* 2^28: 16 * (2^28)^3 = 2^88 << FLT_MAX */

static inline uint8x16_t ld_raw(const uint8_t* ls, uint32_t a) {
    return vld1q_u8(ls + (a & LSM));
}
static inline uint32x4_t ld_be(const uint8_t* ls, uint32_t a) {
    return vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(ls + (a & LSM))));
}
static inline float32x4_t ld_bef(const uint8_t* ls, uint32_t a) {
    return vreinterpretq_f32_u32(ld_be(ls, a));
}
static inline float ld_bef1(const uint8_t* ls, uint32_t a) {
    uint32_t u;
    memcpy(&u, ls + (a & 0x3FFFCu), 4);
    u = __builtin_bswap32(u);
    float f; memcpy(&f, &u, 4);
    return f;
}
static inline uint32x4_t U(float32x4_t f) { return vreinterpretq_u32_f32(f); }
static inline u128 V(uint32x4_t v) { u128 r; vst1q_u32(r._u32, v); return r; }
static inline uint32x4_t W4(u128 r) { return vld1q_u32(r._u32); }

static inline void tr4f(float32x4_t a, float32x4_t b, float32x4_t c, float32x4_t d,
                        float32x4_t* o0, float32x4_t* o1, float32x4_t* o2, float32x4_t* o3) {
    const float32x4_t t0 = vzip1q_f32(a, c), t1 = vzip2q_f32(a, c);
    const float32x4_t t2 = vzip1q_f32(b, d), t3 = vzip2q_f32(b, d);
    *o0 = vzip1q_f32(t0, t2); *o1 = vzip2q_f32(t0, t2);
    *o2 = vzip1q_f32(t1, t3); *o3 = vzip2q_f32(t1, t3);
}

/* One 16-tap forward dot product: returns q[0..3] where q[j] = (p_j[0]+p_j[2])+(p_j[1]+p_j[3]).
 * Accumulates max(|v|, |w|) into *mx for the fast-path range check. */
static inline float32x4_t dot16_fwd_q(const uint8_t* ls, uint32_t vbase, uint32_t wbase,
                                      uint8x16_t pat, float32x4_t kf, uint32x4_t* mx) {
    const uint32x4_t abs_m = vdupq_n_u32(0x7FFFFFFFu);
    const uint8x16_t v0 = ld_raw(ls, vbase + 0x00u);
    const uint8x16_t v1 = ld_raw(ls, vbase + 0x10u);
    const uint8x16_t v2 = ld_raw(ls, vbase + 0x20u);
    const uint8x16_t v3 = ld_raw(ls, vbase + 0x30u);
    const uint8x16_t v4 = ld_raw(ls, vbase + 0x40u);

    const uint8x16x2_t pair0 = { { v0, v1 } };
    const uint8x16x2_t pair1 = { { v1, v2 } };
    const uint8x16x2_t pair2 = { { v2, v3 } };
    const uint8x16x2_t pair3 = { { v3, v4 } };

    const float32x4_t x0 = vreinterpretq_f32_u8(vrev32q_u8(vqtbl2q_u8(pair0, pat)));
    const float32x4_t x1 = vreinterpretq_f32_u8(vrev32q_u8(vqtbl2q_u8(pair1, pat)));
    const float32x4_t x2 = vreinterpretq_f32_u8(vrev32q_u8(vqtbl2q_u8(pair2, pat)));
    const float32x4_t x3 = vreinterpretq_f32_u8(vrev32q_u8(vqtbl2q_u8(pair3, pat)));

    const float32x4_t w0 = ld_bef(ls, wbase + 0x00u);
    const float32x4_t w1 = ld_bef(ls, wbase + 0x10u);
    const float32x4_t w2 = ld_bef(ls, wbase + 0x20u);
    const float32x4_t w3 = ld_bef(ls, wbase + 0x30u);

    uint32x4_t m = vmaxq_u32(vmaxq_u32(vandq_u32(U(x0), abs_m), vandq_u32(U(x1), abs_m)),
                             vmaxq_u32(vandq_u32(U(x2), abs_m), vandq_u32(U(x3), abs_m)));
    m = vmaxq_u32(m, vmaxq_u32(vmaxq_u32(vandq_u32(U(w0), abs_m), vandq_u32(U(w1), abs_m)),
                               vmaxq_u32(vandq_u32(U(w2), abs_m), vandq_u32(U(w3), abs_m))));
    *mx = vmaxq_u32(*mx, m);

    const float32x4_t p0 = vmulq_f32(vmulq_f32(x0, w0), kf);
    const float32x4_t p1 = vmulq_f32(vmulq_f32(x1, w1), kf);
    const float32x4_t p2 = vmulq_f32(vmulq_f32(x2, w2), kf);
    const float32x4_t p3 = vmulq_f32(vmulq_f32(x3, w3), kf);

    float32x4_t c0, c1, c2, c3;
    tr4f(p0, p1, p2, p3, &c0, &c1, &c2, &c3);
    return vaddq_f32(vaddq_f32(c0, c2), vaddq_f32(c1, c3));
}

/* One 16-tap reverse dot product (samples 17..31): walks backwards through V
 * (shufb(LD(vbase-16-16j), LD(vbase-16j), pat_rev)) and multiplies by -1.0f. */
static inline float32x4_t dot16_rev_q(const uint8_t* ls, uint32_t vbase, uint32_t wbase,
                                      uint8x16_t pat, uint32x4_t* mx) {
    const uint32x4_t abs_m = vdupq_n_u32(0x7FFFFFFFu);
    const float32x4_t neg1 = vdupq_n_f32(-1.0f);
    const uint8x16_t v0 = ld_raw(ls, vbase - 0x00u);
    const uint8x16_t v1 = ld_raw(ls, vbase - 0x10u);
    const uint8x16_t v2 = ld_raw(ls, vbase - 0x20u);
    const uint8x16_t v3 = ld_raw(ls, vbase - 0x30u);
    const uint8x16_t v4 = ld_raw(ls, vbase - 0x40u);

    const uint8x16x2_t pair0 = { { v1, v0 } };
    const uint8x16x2_t pair1 = { { v2, v1 } };
    const uint8x16x2_t pair2 = { { v3, v2 } };
    const uint8x16x2_t pair3 = { { v4, v3 } };

    const float32x4_t x0 = vreinterpretq_f32_u8(vrev32q_u8(vqtbl2q_u8(pair0, pat)));
    const float32x4_t x1 = vreinterpretq_f32_u8(vrev32q_u8(vqtbl2q_u8(pair1, pat)));
    const float32x4_t x2 = vreinterpretq_f32_u8(vrev32q_u8(vqtbl2q_u8(pair2, pat)));
    const float32x4_t x3 = vreinterpretq_f32_u8(vrev32q_u8(vqtbl2q_u8(pair3, pat)));

    const float32x4_t w0 = ld_bef(ls, wbase + 0x00u);
    const float32x4_t w1 = ld_bef(ls, wbase + 0x10u);
    const float32x4_t w2 = ld_bef(ls, wbase + 0x20u);
    const float32x4_t w3 = ld_bef(ls, wbase + 0x30u);

    uint32x4_t m = vmaxq_u32(vmaxq_u32(vandq_u32(U(x0), abs_m), vandq_u32(U(x1), abs_m)),
                             vmaxq_u32(vandq_u32(U(x2), abs_m), vandq_u32(U(x3), abs_m)));
    m = vmaxq_u32(m, vmaxq_u32(vmaxq_u32(vandq_u32(U(w0), abs_m), vandq_u32(U(w1), abs_m)),
                               vmaxq_u32(vandq_u32(U(w2), abs_m), vandq_u32(U(w3), abs_m))));
    *mx = vmaxq_u32(*mx, m);

    const float32x4_t p0 = vmulq_f32(vmulq_f32(x0, w0), neg1);
    const float32x4_t p1 = vmulq_f32(vmulq_f32(x1, w1), neg1);
    const float32x4_t p2 = vmulq_f32(vmulq_f32(x2, w2), neg1);
    const float32x4_t p3 = vmulq_f32(vmulq_f32(x3, w3), neg1);

    float32x4_t c0, c1, c2, c3;
    tr4f(p0, p1, p2, p3, &c0, &c1, &c2, &c3);
    return vaddq_f32(vaddq_f32(c0, c2), vaddq_f32(c1, c3));
}

/* Combine four q vectors (one per sample) into a float32x4_t of 4 samples:
 * lane i = ((q_i[0] + q_i[1]) + q_i[2]) + q_i[3]. */
static inline float32x4_t sum4_q(float32x4_t q0, float32x4_t q1, float32x4_t q2, float32x4_t q3) {
    float32x4_t Q0, Q1, Q2, Q3;
    tr4f(q0, q1, q2, q3, &Q0, &Q1, &Q2, &Q3);
    return vaddq_f32(vaddq_f32(vaddq_f32(Q0, Q1), Q2), Q3);
}

/* Exact helper fallback for one 16-tap dot product (forward or reverse). */
static __attribute__((noinline, cold)) u128 slow_dot16(const uint8_t* ls, uint32_t vbase, uint32_t wbase,
                                                       u128 pat, u128 kf, int rev) {
    u128 q[4];
    for (int j = 0; j < 4; j++) {
        u128 va, vb;
        if (!rev) {
            va = V(ld_be(ls, vbase + 16u * (uint32_t)j));
            vb = V(ld_be(ls, vbase + 16u * (uint32_t)(j + 1)));
        } else {
            va = V(ld_be(ls, vbase - 16u * (uint32_t)(j + 1)));
            vb = V(ld_be(ls, vbase - 16u * (uint32_t)j));
        }
        const u128 x = spu_shufb(va, vb, pat);
        const u128 w = V(ld_be(ls, wbase + 16u * (uint32_t)j));
        const u128 p = spu_fm(spu_fm(x, w), kf);
        const u128 h2 = spu_fa(p, spu_rotqbyi(p, 8));
        q[j] = spu_fa(h2, spu_rotqbyi(h2, 4));
    }
    return spu_fa(spu_fa(spu_fa(q[0], q[1]), q[2]), q[3]);
}

static __attribute__((noinline, cold)) u128 slow_sample16(const uint8_t* ls, uint32_t v16, uint32_t w16) {
    static const uint32_t off[8] = { 8, 0, 16, 24, 32, 40, 48, 56 };
    u128 acc;
    for (int i = 0; i < 8; i++) {
        const uint32_t va = v16 + off[i], wa = w16 + off[i];
        u128 v, w;
        u128 vidx = { ._u32 = { va, 0, 0, 0 } };
        u128 widx = { ._u32 = { wa, 0, 0, 0 } };
        v = spu_rotqby(V(ld_be(ls, va)), vidx);
        w = spu_rotqby(V(ld_be(ls, wa)), widx);
        acc = (i == 0) ? spu_fm(v, w) : spu_fma(v, w, acc);
    }
    return acc;
}

/* Convert two float32x4_t (8 samples) to 8 clamped int16s packed by pack_mask,
 * and write them to LS (mono contiguous or strided halfwords). */
static inline void pack_and_store8(uint8_t* ls, uint32_t out_addr, uint32_t stride_bytes,
                                   int mono, int32x4_t i0, int32x4_t i1, uint8x16_t pack_mask) {
    const int32x4_t lo = vdupq_n_s32(-32768), hi = vdupq_n_s32(32767);
    const int32x4_t c0 = vmaxq_s32(vminq_s32(i0, hi), lo);
    const int32x4_t c1 = vmaxq_s32(vminq_s32(i1, hi), lo);
    const uint8x16x2_t pair = { { vrev32q_u8(vreinterpretq_u8_s32(c0)),
                                  vrev32q_u8(vreinterpretq_u8_s32(c1)) } };
    const uint8x16_t packed = vqtbl2q_u8(pair, pack_mask);
    if (mono) {
        vst1q_u8(ls + (out_addr & LSM), packed);
    } else {
        uint16_t h[8];
        vst1q_u16(h, vreinterpretq_u16_u8(packed));
        uint32_t a = out_addr;
        for (int k = 0; k < 8; k++) {
            memcpy(ls + (a & 0x3FFFEu), &h[k], 2);
            a += stride_bytes;
        }
    }
}

static inline int32x4_t fast_cflts158(float32x4_t v) {
    return vcvtq_s32_f32(vmulq_f32(v, vdupq_n_f32(32768.0f)));
}

int afro_native_synth_0001(spu_context* ctx)
{
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;
    if (ctx->int_enable) return 0;

    const uint32_t sp = ctx->gpr[1]._u32[0];
    const uint32_t w0 = ctx->gpr[3]._u32[0];
    const uint32_t idx = ctx->gpr[4]._u32[0];
    const uint32_t stride = ctx->gpr[5]._u32[0];
    const uint32_t out0 = ctx->gpr[6]._u32[0];
    if ((sp & 15u) || (w0 & 15u)) return 0;
    if (sp < 0x270u || sp > SPU_LS_SIZE) return 0;

    uint8_t* const ls = ctx->ls;
    uint32_t vptr;
    memcpy(&vptr, ls + 0x1EF10u, 4);
    vptr = __builtin_bswap32(vptr);
    if (vptr & 3u) return 0;

    const uint32_t v0 = vptr - (idx << 2) + 64u;
    const uint32_t vrev = v0 + 1920u + (idx << 3);

    const uint8x16_t pat_fwd_raw = ld_raw(ls, 0x1ED20u + ((v0 << 2) & 48u));
    const uint8x16_t pat_rev_raw = ld_raw(ls, 0x1ECE0u + ((vrev << 2) & 48u));
    const uint8x16_t pack_mask = ld_raw(ls, 0x1B250u);
    /* vqtbl2q_u8 matches spu_shufb iff all pattern bytes are in [0, 31] */
    if (vmaxvq_u8(vmaxq_u8(vmaxq_u8(pat_fwd_raw, pat_rev_raw), pack_mask)) >= 32u) return 0;

    const float32x4_t kf = ld_bef(ls, 0x1B260u);
    const uint32_t kf_max = vmaxvq_u32(vandq_u32(U(kf), vdupq_n_u32(0x7FFFFFFFu)));
    const int kf_ok = (kf_max < BIG_F);

    const int mono = (stride == 1u);
    const uint32_t stride_bytes = stride << 1;
    const uint32_t group_step = mono ? 16u : (stride_bytes << 3);
    uint32_t out = out0;

    /* ---- Groups 0 & 1: samples 0..7 and 8..15 (forward) ---- */
    for (int g = 0; g < 2; g++) {
        const uint32_t vb = v0 + (uint32_t)(g * 1024);
        const uint32_t wb = w0 + (uint32_t)(g * 512);
        int32x4_t i0, i1;
        if (!afro_native_synth_force_slow && kf_ok) {
            uint32x4_t mx = vdupq_n_u32(0);
            const float32x4_t q0 = dot16_fwd_q(ls, vb + 0x000u, wb + 0x000u, pat_fwd_raw, kf, &mx);
            const float32x4_t q1 = dot16_fwd_q(ls, vb + 0x080u, wb + 0x040u, pat_fwd_raw, kf, &mx);
            const float32x4_t q2 = dot16_fwd_q(ls, vb + 0x100u, wb + 0x080u, pat_fwd_raw, kf, &mx);
            const float32x4_t q3 = dot16_fwd_q(ls, vb + 0x180u, wb + 0x0C0u, pat_fwd_raw, kf, &mx);
            const float32x4_t q4 = dot16_fwd_q(ls, vb + 0x200u, wb + 0x100u, pat_fwd_raw, kf, &mx);
            const float32x4_t q5 = dot16_fwd_q(ls, vb + 0x280u, wb + 0x140u, pat_fwd_raw, kf, &mx);
            const float32x4_t q6 = dot16_fwd_q(ls, vb + 0x300u, wb + 0x180u, pat_fwd_raw, kf, &mx);
            const float32x4_t q7 = dot16_fwd_q(ls, vb + 0x380u, wb + 0x1C0u, pat_fwd_raw, kf, &mx);
            if (vmaxvq_u32(mx) < BIG_F) {
                i0 = fast_cflts158(sum4_q(q0, q1, q2, q3));
                i1 = fast_cflts158(sum4_q(q4, q5, q6, q7));
                pack_and_store8(ls, out, stride_bytes, mono, i0, i1, pack_mask);
                out += group_step;
                continue;
            }
        }
        const u128 pat_u = V(vreinterpretq_u32_u8(vrev32q_u8(pat_fwd_raw)));
        const u128 kf_u = V(U(kf));
        u128 f0 = {0}, f1 = {0};
        for (int s = 0; s < 4; s++) {
            f0._u32[s] = slow_dot16(ls, vb + 128u * (uint32_t)s,       wb + 64u * (uint32_t)s,       pat_u, kf_u, 0)._u32[0];
            f1._u32[s] = slow_dot16(ls, vb + 128u * (uint32_t)(s + 4), wb + 64u * (uint32_t)(s + 4), pat_u, kf_u, 0)._u32[0];
        }
        i0 = vreinterpretq_s32_u32(W4(spu_cflts(f0, 158)));
        i1 = vreinterpretq_s32_u32(W4(spu_cflts(f1, 158)));
        __atomic_fetch_add(&afro_native_synth_slow_groups, 1ull, __ATOMIC_RELAXED);
        pack_and_store8(ls, out, stride_bytes, mono, i0, i1, pack_mask);
        out += group_step;
    }

    /* ---- Group 2: sample 16 (8-tap middle) + samples 17..23 (reverse) ---- */
    {
        int32x4_t i0, i1;
        int ok = 0;
        if (!afro_native_synth_force_slow) {
            const uint32_t v16 = v0 + 2048u, w16 = w0 + 1024u;
            const float sv[8] = {
                ld_bef1(ls, v16 +  8u), ld_bef1(ls, v16 +  0u),
                ld_bef1(ls, v16 + 16u), ld_bef1(ls, v16 + 24u),
                ld_bef1(ls, v16 + 32u), ld_bef1(ls, v16 + 40u),
                ld_bef1(ls, v16 + 48u), ld_bef1(ls, v16 + 56u)
            };
            const float sw[8] = {
                ld_bef1(ls, w16 +  8u), ld_bef1(ls, w16 +  0u),
                ld_bef1(ls, w16 + 16u), ld_bef1(ls, w16 + 24u),
                ld_bef1(ls, w16 + 32u), ld_bef1(ls, w16 + 40u),
                ld_bef1(ls, w16 + 48u), ld_bef1(ls, w16 + 56u)
            };
            uint32_t m16 = 0;
            for (int k = 0; k < 8; k++) {
                uint32_t uv, uw; memcpy(&uv, &sv[k], 4); memcpy(&uw, &sw[k], 4);
                uv &= 0x7FFFFFFFu; uw &= 0x7FFFFFFFu;
                if (uv > m16) m16 = uv;
                if (uw > m16) m16 = uw;
            }
            uint32x4_t mx = vdupq_n_u32(m16);
            const float32x4_t q1 = dot16_rev_q(ls, vrev - 128u * 0u, w0 + 960u - 64u * 0u, pat_rev_raw, &mx);
            const float32x4_t q2 = dot16_rev_q(ls, vrev - 128u * 1u, w0 + 960u - 64u * 1u, pat_rev_raw, &mx);
            const float32x4_t q3 = dot16_rev_q(ls, vrev - 128u * 2u, w0 + 960u - 64u * 2u, pat_rev_raw, &mx);
            const float32x4_t q4 = dot16_rev_q(ls, vrev - 128u * 3u, w0 + 960u - 64u * 3u, pat_rev_raw, &mx);
            const float32x4_t q5 = dot16_rev_q(ls, vrev - 128u * 4u, w0 + 960u - 64u * 4u, pat_rev_raw, &mx);
            const float32x4_t q6 = dot16_rev_q(ls, vrev - 128u * 5u, w0 + 960u - 64u * 5u, pat_rev_raw, &mx);
            const float32x4_t q7 = dot16_rev_q(ls, vrev - 128u * 6u, w0 + 960u - 64u * 6u, pat_rev_raw, &mx);
            if (vmaxvq_u32(mx) < BIG_F) {
                float acc = sv[0] * sw[0];
                for (int k = 1; k < 8; k++) acc = __builtin_fmaf(sv[k], sw[k], acc);
                float32x4_t s16_19 = sum4_q(vdupq_n_f32(0.0f), q1, q2, q3);
                s16_19 = vsetq_lane_f32(acc, s16_19, 0);
                i0 = fast_cflts158(s16_19);
                i1 = fast_cflts158(sum4_q(q4, q5, q6, q7));
                ok = 1;
            }
        }
        if (!ok) {
            const u128 pat_u = V(vreinterpretq_u32_u8(vrev32q_u8(pat_rev_raw)));
            const u128 neg1_u = { ._u32 = { 0xBF800000u, 0xBF800000u, 0xBF800000u, 0xBF800000u } };
            u128 f0 = {0}, f1 = {0};
            f0._u32[0] = slow_sample16(ls, v0 + 2048u, w0 + 1024u)._u32[0];
            for (int k = 0; k < 3; k++)
                f0._u32[k + 1] = slow_dot16(ls, vrev - 128u * (uint32_t)k, w0 + 960u - 64u * (uint32_t)k, pat_u, neg1_u, 1)._u32[0];
            for (int k = 3; k < 7; k++)
                f1._u32[k - 3] = slow_dot16(ls, vrev - 128u * (uint32_t)k, w0 + 960u - 64u * (uint32_t)k, pat_u, neg1_u, 1)._u32[0];
            i0 = vreinterpretq_s32_u32(W4(spu_cflts(f0, 158)));
            i1 = vreinterpretq_s32_u32(W4(spu_cflts(f1, 158)));
            __atomic_fetch_add(&afro_native_synth_slow_groups, 1ull, __ATOMIC_RELAXED);
        }
        pack_and_store8(ls, out, stride_bytes, mono, i0, i1, pack_mask);
        out += group_step;
    }

    /* ---- Group 3: samples 24..31 (reverse, k = 7..14) ---- */
    {
        int32x4_t i0, i1;
        int ok = 0;
        if (!afro_native_synth_force_slow) {
            uint32x4_t mx = vdupq_n_u32(0);
            const float32x4_t q0 = dot16_rev_q(ls, vrev - 128u *  7u, w0 + 960u - 64u *  7u, pat_rev_raw, &mx);
            const float32x4_t q1 = dot16_rev_q(ls, vrev - 128u *  8u, w0 + 960u - 64u *  8u, pat_rev_raw, &mx);
            const float32x4_t q2 = dot16_rev_q(ls, vrev - 128u *  9u, w0 + 960u - 64u *  9u, pat_rev_raw, &mx);
            const float32x4_t q3 = dot16_rev_q(ls, vrev - 128u * 10u, w0 + 960u - 64u * 10u, pat_rev_raw, &mx);
            const float32x4_t q4 = dot16_rev_q(ls, vrev - 128u * 11u, w0 + 960u - 64u * 11u, pat_rev_raw, &mx);
            const float32x4_t q5 = dot16_rev_q(ls, vrev - 128u * 12u, w0 + 960u - 64u * 12u, pat_rev_raw, &mx);
            const float32x4_t q6 = dot16_rev_q(ls, vrev - 128u * 13u, w0 + 960u - 64u * 13u, pat_rev_raw, &mx);
            const float32x4_t q7 = dot16_rev_q(ls, vrev - 128u * 14u, w0 + 960u - 64u * 14u, pat_rev_raw, &mx);
            if (vmaxvq_u32(mx) < BIG_F) {
                i0 = fast_cflts158(sum4_q(q0, q1, q2, q3));
                i1 = fast_cflts158(sum4_q(q4, q5, q6, q7));
                ok = 1;
            }
        }
        if (!ok) {
            const u128 pat_u = V(vreinterpretq_u32_u8(vrev32q_u8(pat_rev_raw)));
            const u128 neg1_u = { ._u32 = { 0xBF800000u, 0xBF800000u, 0xBF800000u, 0xBF800000u } };
            u128 f0 = {0}, f1 = {0};
            for (int k = 0; k < 4; k++) {
                f0._u32[k] = slow_dot16(ls, vrev - 128u * (uint32_t)(k +  7), w0 + 960u - 64u * (uint32_t)(k +  7), pat_u, neg1_u, 1)._u32[0];
                f1._u32[k] = slow_dot16(ls, vrev - 128u * (uint32_t)(k + 11), w0 + 960u - 64u * (uint32_t)(k + 11), pat_u, neg1_u, 1)._u32[0];
            }
            i0 = vreinterpretq_s32_u32(W4(spu_cflts(f0, 158)));
            i1 = vreinterpretq_s32_u32(W4(spu_cflts(f1, 158)));
            __atomic_fetch_add(&afro_native_synth_slow_groups, 1ull, __ATOMIC_RELAXED);
        }
        pack_and_store8(ls, out, stride_bytes, mono, i0, i1, pack_mask);
    }

    ctx->pc = ctx->gpr[0]._u32[0];
    if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
    return 1;
}
