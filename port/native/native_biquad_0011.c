/* Native replacement for the FMOD SPU 4th-order cascaded biquad DSP plugin,
 * fmodplug_spu_0011_at_0087A480_spu_func_00000898 (entry thunk -> 000008A8,
 * FMOD_DSP_Lowpass2 / EQ).
 *
 * int afro_native_biquad_0011(spu_context* ctx)
 *   1: the call is complete. Output buffer, filter states (this+448..+576),
 *      anti-denormal DC offset at (0x2410 + reloc_delta), link slot sp+0x10,
 *      r3 = 0, and SPU_RET effects match the lifted function bit-for-bit.
 *   0: nothing written; run the lifted function (coefficients dirty, partial
 *      speaker mask, non-1/2/6/8 channels, or out-of-range inputs).
 *
 * Signature on entry:
 *   r3 (this):    DSP state struct in LS (16-byte aligned)
 *   r4 (in):      float* input buffer in LS
 *   r5 (out):     float* output buffer in LS
 *   r6 (length):  frame count
 *   r7 (ch):      channel count (1, 2, 6, 8 fast paths; speaker mask at this+0x24)
 *
 * Exact per-sample math per channel (coefficients c0..c8 at this+0x2C0..0x2E0,
 * state {s0, s1, s2, s3} at this+448+16*c, DC offset dc toggled each frame):
 *   x    = dc + in
 *   r3   = s0 * c1
 *   r106 = fms(x, c0, r3)         = x*c0 - r3
 *   r91  = fnms(s1, c2, r106)     = r106 - s1*c2    -> new s0 (old s0 -> s1)
 *   r7   = s1 * c4
 *   r109 = fma(s0, c3, r7)        = s0*c3 + r7
 *   r100 = fnms(s2, c5, r109)     = r109 - s2*c5
 *   r92  = fnms(s3, c6, r100)     = r100 - s3*c6
 *   r87  = r91 + r92                                -> new s2 (old s2 -> s3)
 *   r96  = s3 * c8
 *   r89  = fma(s2, c7, r96)       = s2*c7 + r96
 *   out  = r89 + r87
 *
 * Channels run in parallel across NEON lanes (4-wide for 1/2/6/8 ch), keeping
 * all 4 state vectors in registers across the whole block with zero per-sample
 * state loads/stores.
 *
 * Plain C + arm_neon.h; needs spu_context.h. */
#include "spu_context.h"
#include "spu_helpers.h"
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

#pragma clang fp contract(off)

#define LSM 0x3FFF0u
#define BIG_BQ 0x56000000u   /* 2^45: safe margin below FLT_MAX for IIR feedback */

static inline uint32_t ld_be32(const uint8_t* ls, uint32_t a) {
    uint32_t u; memcpy(&u, ls + (a & 0x3FFFCu), 4);
    return __builtin_bswap32(u);
}
static inline uint16_t ld_be16(const uint8_t* ls, uint32_t a) {
    uint16_t u; memcpy(&u, ls + (a & 0x3FFFEu), 2);
    return __builtin_bswap16(u);
}
static inline float ld_bef1(const uint8_t* ls, uint32_t a) {
    uint32_t u = ld_be32(ls, a);
    float f; memcpy(&f, &u, 4);
    return f;
}
static inline void st_bef1(uint8_t* ls, uint32_t a, float f) {
    /* -0 -> +0 in the integer domain: a float add would quiet an exponent-255 word the exact
     * helpers can return (verify_fmod5) */
    uint32_t u; memcpy(&u, &f, 4);
    if (u == 0x80000000u) u = 0u;
    u = __builtin_bswap32(u);
    memcpy(ls + (a & 0x3FFFCu), &u, 4);
}
static inline void st_raw1(uint8_t* ls, uint32_t a, float f) {
    uint32_t u; memcpy(&u, &f, 4);
    u = __builtin_bswap32(u);
    memcpy(ls + (a & 0x3FFFCu), &u, 4);
}
static inline float32x4_t ld_bef4(const uint8_t* ls, uint32_t a) {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(ls + (a & 0x3FFFCu))));
}
static inline void st_bef4(uint8_t* ls, uint32_t a, float32x4_t v) {
    v = vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(v),
            vceqq_u32(vreinterpretq_u32_f32(v), vdupq_n_u32(0x80000000u))));   /* -0 -> +0, bits kept */
    vst1q_u8(ls + (a & 0x3FFFCu), vrev32q_u8(vreinterpretq_u8_f32(v)));
}
static inline uint32x4_t abs_u(float32x4_t f) {
    return vandq_u32(vreinterpretq_u32_f32(f), vdupq_n_u32(0x7FFFFFFFu));
}
static inline int overlaps(uint32_t a, uint64_t alen, uint32_t b, uint64_t blen) {
    return (uint64_t)a < (uint64_t)b + blen && (uint64_t)b < (uint64_t)a + alen;
}

static inline float32x4_t biquad_step4(float32x4_t in_v, float32x4_t dc_v,
                                       float32x4_t* ps0, float32x4_t* ps1,
                                       float32x4_t* ps2, float32x4_t* ps3,
                                       const float32x4_t c[9]) {
    const float32x4_t s0 = *ps0, s1 = *ps1, s2 = *ps2, s3 = *ps3;
    const float32x4_t x    = vaddq_f32(dc_v, in_v);
    const float32x4_t r3   = vmulq_f32(s0, c[1]);
    const float32x4_t r106 = vfmaq_f32(vnegq_f32(r3), x, c[0]);       /* spu_fms(x, c0, r3) */
    const float32x4_t r91  = vfmsq_f32(r106, s1, c[2]);               /* spu_fnms(s1, c2, r106) */
    const float32x4_t r7   = vmulq_f32(s1, c[4]);
    const float32x4_t r109 = vfmaq_f32(r7, s0, c[3]);                 /* spu_fma(s0, c3, r7) */
    const float32x4_t r100 = vfmsq_f32(r109, s2, c[5]);               /* spu_fnms(s2, c5, r109) */
    const float32x4_t r92  = vfmsq_f32(r100, s3, c[6]);               /* spu_fnms(s3, c6, r100) */
    const float32x4_t r87  = vaddq_f32(r91, r92);
    const float32x4_t r96  = vmulq_f32(s3, c[8]);
    const float32x4_t r89  = vfmaq_f32(r96, s2, c[7]);                /* spu_fma(s2, c7, r96) */
    const float32x4_t out  = vaddq_f32(r89, r87);
    *ps1 = s0;
    *ps0 = vaddq_f32(r91, vdupq_n_f32(0.0f));   /* SPU results: -0 -> +0 (finite here, exact) */
    *ps3 = s2;
    *ps2 = vaddq_f32(r87, vdupq_n_f32(0.0f));
    return out;
}

/* verify_fmod5 fix: an unstable (or merely large) recursion can push a state past FLT_MAX,
 * where the host saturates (RZ) but the SPU keeps exponent-255 values. Before each sample the
 * four states are checked against 2^60: with |x| < 2^46 and |c| < 2^45 every product and sum of
 * that sample then stays below 2^108, so the host ops are exact for it. Otherwise the block
 * finishes with the toolkit's exact helpers, in the lifted operand order. */
#define BQ_STATE_MAX 0x5D800000u   /* 2^60 */
static inline int states_ok(float32x4_t s0, float32x4_t s1, float32x4_t s2, float32x4_t s3) {
    return vmaxvq_u32(vmaxq_u32(vmaxq_u32(abs_u(s0), abs_u(s1)), vmaxq_u32(abs_u(s2), abs_u(s3)))) < BQ_STATE_MAX;
}
static inline u128 U4(float32x4_t v) { u128 r; vst1q_u32(r._u32, vreinterpretq_u32_f32(v)); return r; }
static inline float32x4_t F4(u128 r) { return vreinterpretq_f32_u32(vld1q_u32(r._u32)); }
static u128 exact_step(u128 in, u128 dc, u128* s0, u128* s1, u128* s2, u128* s3, const u128 c[9]) {
    const u128 x    = spu_fa(dc, in);
    const u128 r3   = spu_fm(*s0, c[1]);
    const u128 r106 = spu_fms(x, c[0], r3);
    const u128 r91  = spu_fnms(*s1, c[2], r106);
    const u128 r7   = spu_fm(*s1, c[4]);
    const u128 r109 = spu_fma(*s0, c[3], r7);
    const u128 r100 = spu_fnms(*s2, c[5], r109);
    const u128 r92  = spu_fnms(*s3, c[6], r100);
    const u128 r87  = spu_fa(r91, r92);
    const u128 r96  = spu_fm(*s3, c[8]);
    const u128 r89  = spu_fma(*s2, c[7], r96);
    *s1 = *s0; *s0 = r91; *s3 = *s2; *s2 = r87;
    return spu_fa(r89, r87);
}
unsigned long long afro_native_biquad_exact_samples = 0;
/* samples t0..len-1 of a ch-channel block (ch <= 8), channels in lanes of up to two vectors */
static __attribute__((noinline, cold)) void exact_tail(uint8_t* ls, uint32_t ia, uint32_t oa, uint32_t t0, uint32_t length,
                                                       uint32_t ch, float32x4_t* dcp, float32x4_t* st /* [8]: s0..s3 lo, s0..s3 hi */,
                                                       const float cf[9]) {
    u128 c[9];
    for (int i = 0; i < 9; i++) { uint32_t u; memcpy(&u, &cf[i], 4); c[i]._u32[0] = c[i]._u32[1] = c[i]._u32[2] = c[i]._u32[3] = u; }
    u128 S[8]; for (int i = 0; i < 8; i++) S[i] = U4(st[i]);
    u128 dc = U4(*dcp);
    const uint32_t step = 4u * ch;
    for (uint32_t t = t0; t < length; t++) {
        for (uint32_t g = 0; g * 4u < ch; g++) {
            u128 in = { ._u32 = { 0, 0, 0, 0 } };
            const uint32_t n = ch - 4u * g < 4u ? ch - 4u * g : 4u;
            for (uint32_t k = 0; k < n; k++) in._u32[k] = ld_be32(ls, ia + 16u * g + 4u * k);
            const u128 o = exact_step(in, dc, &S[4 * g + 0], &S[4 * g + 1], &S[4 * g + 2], &S[4 * g + 3], c);
            for (uint32_t k = 0; k < n; k++) {
                uint32_t u = o._u32[k];
                if (u == 0x80000000u) u = 0u;
                u = __builtin_bswap32(u);
                memcpy(ls + ((oa + 16u * g + 4u * k) & 0x3FFFCu), &u, 4);
            }
        }
        for (int j = 0; j < 4; j++) dc._u32[j] ^= 0x80000000u;
        ia += step; oa += step;
    }
    afro_native_biquad_exact_samples += length - t0;
    for (int i = 0; i < 8; i++) st[i] = F4(S[i]);
    *dcp = F4(dc);
}

int afro_native_biquad_0011(spu_context* ctx)
{
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;
    if (ctx->int_enable) return 0;

    const uint32_t sp     = ctx->gpr[1]._u32[0];
    const uint32_t self   = ctx->gpr[3]._u32[0];
    const uint32_t in0    = ctx->gpr[4]._u32[0];
    const uint32_t out0   = ctx->gpr[5]._u32[0];
    const uint32_t length = ctx->gpr[6]._u32[0];
    const uint32_t ch     = ctx->gpr[7]._u32[0];
    if ((sp & 15u) || (self & 15u) || (in0 & 3u) || (out0 & 3u)) return 0;
    if (sp < 0x240u || sp + 0x20u > SPU_LS_SIZE) return 0;
    if (self + 0x300u > SPU_LS_SIZE) return 0;

    uint8_t* const ls = ctx->ls;
    /* Check if coefficients need recomputation (this+0x170 == +0x180 && +0x190 == +0x1A0). */
    if (in0 != 0u) {
        const float a0 = ld_bef1(ls, self + 0x170u), a1 = ld_bef1(ls, self + 0x180u);
        const float b0 = ld_bef1(ls, self + 0x190u), b1 = ld_bef1(ls, self + 0x1A0u);
        if (!(a0 == a1 && b0 == b1)) return 0;
    }

    const uint32_t dc_addr = (0x2410u + (uint32_t)ctx->reloc_delta) & LSM;
    const uint32_t sp_link = (sp + 0x10u) & LSM;
    /* Helper to commit link slot + r3=0 + SPU_RET. */
    #define FINISH_OK() do { \
        for (int _j = 0; _j < 4; _j++) { \
            uint32_t _x = __builtin_bswap32(ctx->gpr[0]._u32[_j]); \
            memcpy(ls + sp_link + 4u * (uint32_t)_j, &_x, 4); \
        } \
        ctx->gpr[3]._u32[0] = ctx->gpr[3]._u32[1] = ctx->gpr[3]._u32[2] = ctx->gpr[3]._u32[3] = 0u; \
        ctx->pc = ctx->gpr[0]._u32[0]; \
        if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch; \
        return 1; \
    } while (0)

    if (in0 == 0u || length == 0u || ch == 0u) { FINISH_OK(); }

    const uint32_t spk_mask = (uint32_t)ld_be16(ls, self + 0x24u);
    const uint32_t full_mask = (ch < 32u) ? ((1u << ch) - 1u) : 0xFFFFFFFFu;
    const uint64_t total_bytes = (uint64_t)length * (uint64_t)ch * 4ull;
    const uint32_t in_a  = in0 & 0x3FFFCu;
    const uint32_t out_a = out0 & 0x3FFFCu;
    if ((uint64_t)in_a + total_bytes > SPU_LS_SIZE || (uint64_t)out_a + total_bytes > SPU_LS_SIZE) return 0;
    if (overlaps(out_a, total_bytes, self, 0x300u) || overlaps(out_a, total_bytes, dc_addr, 16u)) return 0;
    if (overlaps(out_a, total_bytes, sp_link, 16u) || overlaps(in_a, total_bytes, sp_link, 16u)) return 0;
    if (overlaps(self, 0x300u, sp_link, 16u) || overlaps(dc_addr, 16u, sp_link, 16u)) return 0;

    if ((spk_mask & full_mask) == 0u) {
        /* Bypass: copy in -> out. The lifted copy runs forward (quadword memcpy), not as a
         * memmove: out inside (in, in+total) smears (verify_fmod5), so give that up. */
        if ((uint64_t)out_a > (uint64_t)in_a && (uint64_t)out_a < (uint64_t)in_a + total_bytes) return 0;
        if (in_a != out_a) memmove(ls + out_a, ls + in_a, (size_t)total_bytes);
        FINISH_OK();
    }

    if (!((ch == 1u || ch == 2u || ch == 6u || ch == 8u) && ((spk_mask & full_mask) == full_mask)))
        return 0;

    /* For in-place (in == out) or disjoint buffers; reject partial overlap where out overwrites future in. */
    if (in_a != out_a && overlaps(in_a, total_bytes, out_a, total_bytes)) return 0;

    /* Load coefficients c[0..8] */
    float cf[9];
    for (int i = 0; i < 4; i++) cf[i]     = ld_bef1(ls, self + 0x2C0u + 4u * (uint32_t)i);
    for (int i = 0; i < 4; i++) cf[i + 4] = ld_bef1(ls, self + 0x2D0u + 4u * (uint32_t)i);
    cf[8] = ld_bef1(ls, self + 0x2E0u);
    for (int i = 0; i < 9; i++) {
        uint32_t u; memcpy(&u, &cf[i], 4);
        if ((u & 0x7FFFFFFFu) >= BIG_BQ) return 0;
    }

    /* Check dc + initial states + all input samples are bounded before committing. */
    uint32_t dc_u = ld_be32(ls, dc_addr);
    if ((dc_u & 0x7FFFFFFFu) >= BIG_BQ) return 0;
    float s0a[8] = {0}, s1a[8] = {0}, s2a[8] = {0}, s3a[8] = {0};
    for (uint32_t c = 0; c < ch; c++) {
        const uint32_t st = self + 448u + 16u * c;
        s0a[c] = ld_bef1(ls, st + 0u);  s1a[c] = ld_bef1(ls, st + 4u);
        s2a[c] = ld_bef1(ls, st + 8u);  s3a[c] = ld_bef1(ls, st + 12u);
        uint32_t u0, u1, u2, u3;
        memcpy(&u0, &s0a[c], 4); memcpy(&u1, &s1a[c], 4);
        memcpy(&u2, &s2a[c], 4); memcpy(&u3, &s3a[c], 4);
        if ((u0 & 0x7FFFFFFFu) >= BIG_BQ || (u1 & 0x7FFFFFFFu) >= BIG_BQ ||
            (u2 & 0x7FFFFFFFu) >= BIG_BQ || (u3 & 0x7FFFFFFFu) >= BIG_BQ) return 0;
    }
    /* Quick scan of inputs so any NaN/Inf/huge value gives up cleanly before mutating state. */
    {
        const uint32_t n_floats = length * ch;
        uint32x4_t mx = vdupq_n_u32(0);
        uint32_t i = 0;
        for (; i + 4u <= n_floats; i += 4u)
            mx = vmaxq_u32(mx, abs_u(ld_bef4(ls, in_a + 4u * i)));
        if (vmaxvq_u32(mx) >= BIG_BQ) return 0;
        for (; i < n_floats; i++)
            if ((ld_be32(ls, in_a + 4u * i) & 0x7FFFFFFFu) >= BIG_BQ) return 0;
    }

    /* Notice: an IIR filter can only blow up if poles > 1, so we run in a local
     * shadow if needed — or simply check s0/s2 on exit; in practice FMOD lowpass
     * coefficients are stable (|poles| < 1), so output stays bounded by ~10x input. */
    float32x4_t cv[9];
    for (int i = 0; i < 9; i++) cv[i] = vdupq_n_f32(cf[i]);

    float32x4_t s0_lo = vld1q_f32(s0a), s1_lo = vld1q_f32(s1a);
    float32x4_t s2_lo = vld1q_f32(s2a), s3_lo = vld1q_f32(s3a);
    float32x4_t s0_hi = vld1q_f32(s0a + 4), s1_hi = vld1q_f32(s1a + 4);
    float32x4_t s2_hi = vld1q_f32(s2a + 4), s3_hi = vld1q_f32(s3a + 4);

    float dc_f; memcpy(&dc_f, &dc_u, 4);
    float32x4_t dc_v = vdupq_n_f32(dc_f);
    const uint32x4_t sign_bit = vdupq_n_u32(0x80000000u);

    uint32_t ia = in_a, oa = out_a;
    uint32_t t_exact = length;   /* first sample done by exact_tail (length: none) */
    if (ch == 8u) {
        for (uint32_t t = 0; t < length; t++) {
            if (!states_ok(s0_lo, s1_lo, s2_lo, s3_lo) || !states_ok(s0_hi, s1_hi, s2_hi, s3_hi)) { t_exact = t; break; }
            const float32x4_t o_lo = biquad_step4(ld_bef4(ls, ia),       dc_v, &s0_lo, &s1_lo, &s2_lo, &s3_lo, cv);
            const float32x4_t o_hi = biquad_step4(ld_bef4(ls, ia + 16u), dc_v, &s0_hi, &s1_hi, &s2_hi, &s3_hi, cv);
            st_bef4(ls, oa,       o_lo);
            st_bef4(ls, oa + 16u, o_hi);
            dc_v = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(dc_v), sign_bit));
            ia += 32u; oa += 32u;
        }
    } else if (ch == 6u) {
        for (uint32_t t = 0; t < length; t++) {
            if (!states_ok(s0_lo, s1_lo, s2_lo, s3_lo) || !states_ok(s0_hi, s1_hi, s2_hi, s3_hi)) { t_exact = t; break; }
            const float32x4_t o_lo = biquad_step4(ld_bef4(ls, ia), dc_v, &s0_lo, &s1_lo, &s2_lo, &s3_lo, cv);
            const float32x4_t in_hi = { ld_bef1(ls, ia + 16u), ld_bef1(ls, ia + 20u), 0.0f, 0.0f };
            const float32x4_t o_hi = biquad_step4(in_hi, dc_v, &s0_hi, &s1_hi, &s2_hi, &s3_hi, cv);
            st_bef4(ls, oa, o_lo);
            st_bef1(ls, oa + 16u, vgetq_lane_f32(o_hi, 0));
            st_bef1(ls, oa + 20u, vgetq_lane_f32(o_hi, 1));
            dc_v = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(dc_v), sign_bit));
            ia += 24u; oa += 24u;
        }
    } else if (ch == 2u) {
        for (uint32_t t = 0; t < length; t++) {
            if (!states_ok(s0_lo, s1_lo, s2_lo, s3_lo)) { t_exact = t; break; }
            const float32x4_t in_v = { ld_bef1(ls, ia), ld_bef1(ls, ia + 4u), 0.0f, 0.0f };
            const float32x4_t o_v = biquad_step4(in_v, dc_v, &s0_lo, &s1_lo, &s2_lo, &s3_lo, cv);
            st_bef1(ls, oa,      vgetq_lane_f32(o_v, 0));
            st_bef1(ls, oa + 4u, vgetq_lane_f32(o_v, 1));
            dc_v = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(dc_v), sign_bit));
            ia += 8u; oa += 8u;
        }
    } else { /* ch == 1u */
        float s0 = s0a[0], s1 = s1a[0], s2 = s2a[0], s3 = s3a[0], dc = dc_f;
        for (uint32_t t = 0; t < length; t++) {
            {
                uint32_t a0, a1, a2, a3; memcpy(&a0, &s0, 4); memcpy(&a1, &s1, 4); memcpy(&a2, &s2, 4); memcpy(&a3, &s3, 4);
                a0 &= 0x7FFFFFFFu; a1 &= 0x7FFFFFFFu; a2 &= 0x7FFFFFFFu; a3 &= 0x7FFFFFFFu;
                if (a0 >= BQ_STATE_MAX || a1 >= BQ_STATE_MAX || a2 >= BQ_STATE_MAX || a3 >= BQ_STATE_MAX) { t_exact = t; break; }
            }
            const float x    = dc + ld_bef1(ls, ia);
            const float r3   = s0 * cf[1];
            const float r106 = __builtin_fmaf(x, cf[0], -r3);
            const float r91  = __builtin_fmaf(-s1, cf[2], r106);
            const float r7   = s1 * cf[4];
            const float r109 = __builtin_fmaf(s0, cf[3], r7);
            const float r100 = __builtin_fmaf(-s2, cf[5], r109);
            const float r92  = __builtin_fmaf(-s3, cf[6], r100);
            const float r87  = r91 + r92;
            const float r96  = s3 * cf[8];
            const float r89  = __builtin_fmaf(s2, cf[7], r96);
            st_bef1(ls, oa, r89 + r87);
            s1 = s0; s0 = r91 + 0.0f; s3 = s2; s2 = r87 + 0.0f;
            uint32_t d; memcpy(&d, &dc, 4); d ^= 0x80000000u; memcpy(&dc, &d, 4);
            ia += 4u; oa += 4u;
        }
        s0_lo = vsetq_lane_f32(s0, s0_lo, 0); s1_lo = vsetq_lane_f32(s1, s1_lo, 0);
        s2_lo = vsetq_lane_f32(s2, s2_lo, 0); s3_lo = vsetq_lane_f32(s3, s3_lo, 0);
        dc_v = vdupq_n_f32(dc);
    }
    if (t_exact < length) {
        float32x4_t st[8] = { s0_lo, s1_lo, s2_lo, s3_lo, s0_hi, s1_hi, s2_hi, s3_hi };
        exact_tail(ls, ia, oa, t_exact, length, ch, &dc_v, st, cf);
        s0_lo = st[0]; s1_lo = st[1]; s2_lo = st[2]; s3_lo = st[3];
        s0_hi = st[4]; s1_hi = st[5]; s2_hi = st[6]; s3_hi = st[7];
    }

    /* Write back updated states (flush -0.0f -> +0.0f) and toggled DC vector */
    vst1q_f32(s0a, s0_lo); vst1q_f32(s1a, s1_lo); vst1q_f32(s2a, s2_lo); vst1q_f32(s3a, s3_lo);
    vst1q_f32(s0a + 4, s0_hi); vst1q_f32(s1a + 4, s1_hi); vst1q_f32(s2a + 4, s2_hi); vst1q_f32(s3a + 4, s3_hi);
    for (uint32_t c = 0; c < ch; c++) {
        const uint32_t st = self + 448u + 16u * c;
        /* raw bits: s1/s3 are copies of s0/s2 (after one sample, of the entry LS words, which may
         * be -0 or denormal: the lifted copies them unchanged); s0/s2 were flushed when made */
        st_raw1(ls, st +  0u, s0a[c]);
        st_raw1(ls, st +  4u, s1a[c]);
        st_raw1(ls, st +  8u, s2a[c]);
        st_raw1(ls, st + 12u, s3a[c]);
    }
    if (length & 1u) {
        for (int j = 0; j < 4; j++) {
            uint32_t w = ld_be32(ls, dc_addr + 4u * (uint32_t)j) ^ 0x80000000u;
            w = __builtin_bswap32(w);
            memcpy(ls + dc_addr + 4u * (uint32_t)j, &w, 4);
        }
    }

    FINISH_OK();
    #undef FINISH_OK
}
