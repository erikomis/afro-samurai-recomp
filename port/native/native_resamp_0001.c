/* Native replacement for the FMOD SPU mixer's linear resampler,
 * spu_0001_at_00849D80_spu_func_00006CA0.
 *
 * int afro_native_resamp_0001(spu_context* ctx)
 *   1: the call is complete. The resampled float output buffer and updated
 *      64-bit fixed-point position (*pos_ptr) in LS match the lifted function
 *      bit-for-bit, callee-saved regs r80..r127 and r0/r1 are untouched, and
 *      SPU_RET effects are applied. The function is void (r3 is dead).
 *   0: nothing was written; run the lifted function.
 *
 * Signature on entry:
 *   r3 (out):       float* output buffer in LS (4-byte aligned)
 *   r4 (length):    number of output frames
 *   r5 (in):        int16_t* (fmt==2) or float* (fmt==5) input buffer in LS
 *   r6 (format):    2 = PCM16, 5 = PCMFLOAT (other values: no-op)
 *   r7 (pos_ptr):   uint64_t* 32.32 fixed-point position in LS (8-byte aligned)
 *   r8 (speed_ptr): uint64_t* 32.32 fixed-point step in LS (8-byte aligned)
 *   r9 (channels):  channel count (1 = mono, 2 = stereo, else N)
 *
 * Exact per-frame math (identical across all 6 lifted paths: mono, stereo,
 * N-channel, PCM16 and PCMFLOAT, head/vector/tail):
 *   idx      = (uint32_t)(pos >> 32)
 *   frac     = (float)(uint32_t)pos * 2^-32   (RZ+FZ; exact for all uint32)
 *   inv_frac = 1.0f - frac
 *   s0       = PCM16 ? (float)in_s16[idx*ch + c] * 2^-15 : in_f32[idx*ch + c]
 *   s1       = PCM16 ? (float)in_s16[(idx+1)*ch + c] * 2^-15 : in_f32[(idx+1)*ch + c]
 *   out[t*ch + c] = fma(inv_frac, s0, frac * s1)  (with -0.0f -> +0.0f flush)
 *   pos     += step
 *
 * Plain C + arm_neon.h; needs spu_context.h and spu_helpers.h. */
#include "spu_context.h"
#include "spu_helpers.h"
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

#pragma clang fp contract(off)

int afro_native_resamp_force_slow = 0;
unsigned long long afro_native_resamp_slow_calls = 0;

#define BIG_F 0x5D800000u   /* 2^60: safe bound for fma(inv_frac, s0, frac*s1) */

static inline uint32_t ld_be32(const uint8_t* ls, uint32_t a) {
    uint32_t u; memcpy(&u, ls + (a & 0x3FFFCu), 4);
    return __builtin_bswap32(u);
}
static inline uint64_t ld_be64(const uint8_t* ls, uint32_t a) {
    uint64_t u; memcpy(&u, ls + (a & 0x3FFF8u), 8);
    return __builtin_bswap64(u);
}
static inline void st_be64(uint8_t* ls, uint32_t a, uint64_t v) {
    v = __builtin_bswap64(v);
    memcpy(ls + (a & 0x3FFF8u), &v, 8);
}
static inline int16_t ld_bes16(const uint8_t* ls, uint32_t a) {
    uint16_t u; memcpy(&u, ls + (a & 0x3FFFEu), 2);
    return (int16_t)__builtin_bswap16(u);
}
static inline float ld_bef1(const uint8_t* ls, uint32_t a) {
    uint32_t u = ld_be32(ls, a);
    float f; memcpy(&f, &u, 4);
    return f;
}
static inline void st_bef1(uint8_t* ls, uint32_t a, float f) {
    /* -0 -> +0 in the integer domain: a float add would quiet an SPU exponent-255 word
     * (a host NaN pattern) that the exact helpers return (verify_fmod5 fix) */
    uint32_t u; memcpy(&u, &f, 4);
    if (u == 0x80000000u) u = 0u;
    u = __builtin_bswap32(u);
    memcpy(ls + (a & 0x3FFFCu), &u, 4);
}
static inline void st_bef4(uint8_t* ls, uint32_t a, float32x4_t v) {
    v = vaddq_f32(v, vdupq_n_f32(0.0f));
    const uint8x16_t be = vrev32q_u8(vreinterpretq_u8_f32(v));
    if (((a & 0x3FFFCu) + 16u) <= SPU_LS_SIZE) {
        vst1q_u8(ls + (a & 0x3FFFCu), be);
    } else {
        uint32_t tmp[4]; vst1q_u32(tmp, vreinterpretq_u32_u8(be));
        for (int i = 0; i < 4; i++) memcpy(ls + ((a + 4u * (uint32_t)i) & 0x3FFFCu), &tmp[i], 4);
    }
}
static inline uint32x4_t abs_u(float32x4_t f) {
    return vandq_u32(vreinterpretq_u32_f32(f), vdupq_n_u32(0x7FFFFFFFu));
}
static inline u128 u128_from_f32(float f) {
    u128 r = {0}; r._f32[0] = f; return r;
}
static inline u128 u128_from_u32(uint32_t u) {
    u128 r = {0}; r._u32[0] = u; return r;
}

static __attribute__((noinline, cold)) float slow_lerp_f32(uint32_t frac_u, float s0, float s1) {
    const u128 k_inv32 = u128_from_u32(0x2F800000u);
    const u128 k_one   = u128_from_u32(0x3F800000u);
    const u128 frac = spu_fm(spu_cuflt(u128_from_u32(frac_u), 155), k_inv32);
    const u128 inv  = spu_fs(k_one, frac);
    const u128 p1   = spu_fm(frac, u128_from_f32(s1));
    const u128 res  = spu_fma(inv, u128_from_f32(s0), p1);
    return res._f32[0];
}

static inline int ranges_overlap(uint32_t a, uint64_t alen, uint32_t b, uint64_t blen) {
    return (uint64_t)a < (uint64_t)b + blen && (uint64_t)b < (uint64_t)a + alen;
}

int afro_native_resamp_0001(spu_context* ctx)
{
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;
    if (ctx->int_enable) return 0;

    const uint32_t out0 = ctx->gpr[3]._u32[0];
    const uint32_t length = ctx->gpr[4]._u32[0];
    const uint32_t in0 = ctx->gpr[5]._u32[0];
    const uint32_t fmt = ctx->gpr[6]._u32[0];
    const uint32_t pos_ptr = ctx->gpr[7]._u32[0];
    const uint32_t spd_ptr = ctx->gpr[8]._u32[0];
    const int32_t channels = ctx->gpr[9]._s32[0];

    if (fmt != 2u && fmt != 5u) {
        ctx->pc = ctx->gpr[0]._u32[0];
        if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
        return 1;
    }
    if (length == 0u) {
        ctx->pc = ctx->gpr[0]._u32[0];
        if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
        return 1;
    }
    if ((out0 & 3u) || (pos_ptr & 7u) || (spd_ptr & 7u)) return 0;
    if (fmt == 2u ? (in0 & 1u) : (in0 & 3u)) return 0;

    uint8_t* const ls = ctx->ls;
    const uint32_t p_addr = pos_ptr & 0x3FFF8u;
    const uint32_t s_addr = spd_ptr & 0x3FFF8u;
    /* Guard against pos_ptr/speed_ptr aliasing or out overwriting pos/speed/in. */
    if (p_addr == s_addr) return 0;

    uint64_t pos = ld_be64(ls, p_addr);
    const uint64_t step = ld_be64(ls, s_addr);

    if (channels <= 0) {
        pos += (uint64_t)length * step;
        st_be64(ls, p_addr, pos);
        ctx->pc = ctx->gpr[0]._u32[0];
        if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
        return 1;
    }

    const uint32_t ch = (uint32_t)channels;
    if (ch == 2u && (out0 & 7u)) return 0; /* stereo vector path assumes 8-byte alignment */
    const uint64_t out_bytes = (uint64_t)length * (uint64_t)ch * 4ull;
    const uint32_t o_addr = out0 & 0x3FFFCu;
    if (out_bytes > SPU_LS_SIZE || (uint64_t)o_addr + out_bytes > SPU_LS_SIZE) return 0;
    if (ranges_overlap(o_addr, out_bytes, p_addr, 8ull) ||
        ranges_overlap(o_addr, out_bytes, s_addr, 8ull)) return 0;
    /* Check if out overlaps input span [min_idx, max_idx+1]. */
    {
        const uint64_t last_pos = pos + (uint64_t)(length - 1u) * step;
        const uint32_t i_start = (uint32_t)(pos >> 32);
        const uint32_t i_end   = (uint32_t)(last_pos >> 32);
        const uint32_t i_lo = i_start < i_end ? i_start : i_end;
        const uint32_t i_hi = i_start < i_end ? i_end : i_start;
        const uint32_t elem = (fmt == 2u) ? 2u : 4u;
        const uint32_t in_lo = (in0 + i_lo * ch * elem) & (SPU_LS_SIZE - 1u);
        const uint64_t in_span = ((uint64_t)(i_hi - i_lo) + 2ull) * (uint64_t)ch * (uint64_t)elem;
        if ((uint64_t)in_lo + in_span > SPU_LS_SIZE ||
            ranges_overlap(o_addr, out_bytes, in_lo, in_span)) return 0;
    }

    const float32x4_t k_inv32 = vdupq_n_f32(1.0f / 4294967296.0f);
    const float32x4_t k_inv15 = vdupq_n_f32(1.0f / 32768.0f);
    const float32x4_t k_one   = vdupq_n_f32(1.0f);
    const float f_inv32 = 1.0f / 4294967296.0f;
    const float f_inv15 = 1.0f / 32768.0f;
    uint32_t out = o_addr;

    if (fmt == 2u) {
        /* ==================== PCM16 ==================== */
        if (ch == 1u) {
            uint32_t t = 0;
            for (; t + 4u <= length; t += 4u) {
                uint32_t fr[4];
                int32_t a0[4], a1[4];
                for (int k = 0; k < 4; k++) {
                    const uint32_t idx = (uint32_t)(pos >> 32);
                    fr[k] = (uint32_t)pos;
                    const uint32_t a = in0 + (idx << 1);
                    a0[k] = (int32_t)ld_bes16(ls, a);
                    a1[k] = (int32_t)ld_bes16(ls, a + 2u);
                    pos += step;
                }
                const float32x4_t frac = vmulq_f32(vcvtq_f32_u32(vld1q_u32(fr)), k_inv32);
                const float32x4_t inv  = vsubq_f32(k_one, frac);
                const float32x4_t s0   = vmulq_f32(vcvtq_f32_s32(vld1q_s32(a0)), k_inv15);
                const float32x4_t s1   = vmulq_f32(vcvtq_f32_s32(vld1q_s32(a1)), k_inv15);
                st_bef4(ls, out, vfmaq_f32(vmulq_f32(frac, s1), inv, s0));
                out += 16u;
            }
            for (; t < length; t++) {
                const uint32_t idx = (uint32_t)(pos >> 32);
                const float frac = (float)(uint32_t)pos * f_inv32;
                const float inv  = 1.0f - frac;
                const uint32_t a = in0 + (idx << 1);
                const float s0 = (float)ld_bes16(ls, a) * f_inv15;
                const float s1 = (float)ld_bes16(ls, a + 2u) * f_inv15;
                st_bef1(ls, out, __builtin_fmaf(inv, s0, frac * s1));
                out += 4u;
                pos += step;
            }
        } else if (ch == 2u) {
            uint32_t t = 0;
            for (; t + 2u <= length; t += 2u) {
                const uint32_t i0 = (uint32_t)(pos >> 32);
                const uint32_t f0 = (uint32_t)pos;
                pos += step;
                const uint32_t i1 = (uint32_t)(pos >> 32);
                const uint32_t f1 = (uint32_t)pos;
                pos += step;
                const uint32_t a0 = in0 + (i0 << 2), a1 = in0 + (i1 << 2);
                const uint32x4_t fr_u = { f0, f0, f1, f1 };
                const int32x4_t v0_i = { ld_bes16(ls, a0), ld_bes16(ls, a0 + 2u), ld_bes16(ls, a1), ld_bes16(ls, a1 + 2u) };
                const int32x4_t v1_i = { ld_bes16(ls, a0 + 4u), ld_bes16(ls, a0 + 6u), ld_bes16(ls, a1 + 4u), ld_bes16(ls, a1 + 6u) };
                const float32x4_t frac = vmulq_f32(vcvtq_f32_u32(fr_u), k_inv32);
                const float32x4_t inv  = vsubq_f32(k_one, frac);
                const float32x4_t s0   = vmulq_f32(vcvtq_f32_s32(v0_i), k_inv15);
                const float32x4_t s1   = vmulq_f32(vcvtq_f32_s32(v1_i), k_inv15);
                st_bef4(ls, out, vfmaq_f32(vmulq_f32(frac, s1), inv, s0));
                out += 16u;
            }
            if (t < length) {
                const uint32_t idx = (uint32_t)(pos >> 32);
                const float frac = (float)(uint32_t)pos * f_inv32;
                const float inv  = 1.0f - frac;
                const uint32_t a = in0 + (idx << 2);
                const float s0l = (float)ld_bes16(ls, a)      * f_inv15;
                const float s0r = (float)ld_bes16(ls, a + 2u) * f_inv15;
                const float s1l = (float)ld_bes16(ls, a + 4u) * f_inv15;
                const float s1r = (float)ld_bes16(ls, a + 6u) * f_inv15;
                st_bef1(ls, out,      __builtin_fmaf(inv, s0l, frac * s1l));
                st_bef1(ls, out + 4u, __builtin_fmaf(inv, s0r, frac * s1r));
                pos += step;
            }
        } else {
            for (uint32_t t = 0; t < length; t++) {
                const uint32_t idx = (uint32_t)(pos >> 32);
                const float frac = (float)(uint32_t)pos * f_inv32;
                const float inv  = 1.0f - frac;
                const float32x4_t vfr = vdupq_n_f32(frac), vin = vdupq_n_f32(inv);
                uint32_t a0 = in0 + idx * ch * 2u;
                uint32_t a1 = in0 + (idx + 1u) * ch * 2u;
                uint32_t c = 0;
                for (; c + 4u <= ch; c += 4u) {
                    const int32x4_t i0 = { ld_bes16(ls, a0), ld_bes16(ls, a0+2u), ld_bes16(ls, a0+4u), ld_bes16(ls, a0+6u) };
                    const int32x4_t i1 = { ld_bes16(ls, a1), ld_bes16(ls, a1+2u), ld_bes16(ls, a1+4u), ld_bes16(ls, a1+6u) };
                    const float32x4_t s0 = vmulq_f32(vcvtq_f32_s32(i0), k_inv15);
                    const float32x4_t s1 = vmulq_f32(vcvtq_f32_s32(i1), k_inv15);
                    st_bef4(ls, out, vfmaq_f32(vmulq_f32(vfr, s1), vin, s0));
                    a0 += 8u; a1 += 8u; out += 16u;
                }
                for (; c < ch; c++) {
                    const float s0 = (float)ld_bes16(ls, a0) * f_inv15;
                    const float s1 = (float)ld_bes16(ls, a1) * f_inv15;
                    st_bef1(ls, out, __builtin_fmaf(inv, s0, frac * s1));
                    a0 += 2u; a1 += 2u; out += 4u;
                }
                pos += step;
            }
        }
    } else {
        /* ==================== PCMFLOAT ==================== */
        if (ch == 1u) {
            uint32_t t = 0;
            for (; t + 4u <= length; t += 4u) {
                uint32_t fr[4];
                float a0[4], a1[4];
                for (int k = 0; k < 4; k++) {
                    const uint32_t idx = (uint32_t)(pos >> 32);
                    fr[k] = (uint32_t)pos;
                    const uint32_t a = in0 + (idx << 2);
                    a0[k] = ld_bef1(ls, a);
                    a1[k] = ld_bef1(ls, a + 4u);
                    pos += step;
                }
                const float32x4_t s0 = vld1q_f32(a0), s1 = vld1q_f32(a1);
                if (!afro_native_resamp_force_slow && vmaxvq_u32(vmaxq_u32(abs_u(s0), abs_u(s1))) < BIG_F) {
                    const float32x4_t frac = vmulq_f32(vcvtq_f32_u32(vld1q_u32(fr)), k_inv32);
                    const float32x4_t inv  = vsubq_f32(k_one, frac);
                    st_bef4(ls, out, vfmaq_f32(vmulq_f32(frac, s1), inv, s0));
                } else {
                    for (int k = 0; k < 4; k++) st_bef1(ls, out + 4u * (uint32_t)k, slow_lerp_f32(fr[k], a0[k], a1[k]));
                    __atomic_fetch_add(&afro_native_resamp_slow_calls, 1ull, __ATOMIC_RELAXED);
                }
                out += 16u;
            }
            for (; t < length; t++) {
                const uint32_t idx = (uint32_t)(pos >> 32), fr = (uint32_t)pos;
                const uint32_t a = in0 + (idx << 2);
                const float s0 = ld_bef1(ls, a), s1 = ld_bef1(ls, a + 4u);
                uint32_t u0, u1; memcpy(&u0, &s0, 4); memcpy(&u1, &s1, 4);
                if (!afro_native_resamp_force_slow && ((u0 & 0x7FFFFFFFu) < BIG_F) && ((u1 & 0x7FFFFFFFu) < BIG_F)) {
                    const float frac = (float)fr * f_inv32;
                    st_bef1(ls, out, __builtin_fmaf(1.0f - frac, s0, frac * s1));
                } else {
                    st_bef1(ls, out, slow_lerp_f32(fr, s0, s1));
                    __atomic_fetch_add(&afro_native_resamp_slow_calls, 1ull, __ATOMIC_RELAXED);
                }
                out += 4u;
                pos += step;
            }
        } else if (ch == 2u) {
            uint32_t t = 0;
            for (; t + 2u <= length; t += 2u) {
                const uint32_t i0 = (uint32_t)(pos >> 32), f0 = (uint32_t)pos; pos += step;
                const uint32_t i1 = (uint32_t)(pos >> 32), f1 = (uint32_t)pos; pos += step;
                const uint32_t a0 = in0 + (i0 << 3), a1 = in0 + (i1 << 3);
                const float s0_arr[4] = { ld_bef1(ls, a0), ld_bef1(ls, a0 + 4u), ld_bef1(ls, a1), ld_bef1(ls, a1 + 4u) };
                const float s1_arr[4] = { ld_bef1(ls, a0 + 8u), ld_bef1(ls, a0 + 12u), ld_bef1(ls, a1 + 8u), ld_bef1(ls, a1 + 12u) };
                const float32x4_t s0 = vld1q_f32(s0_arr), s1 = vld1q_f32(s1_arr);
                if (!afro_native_resamp_force_slow && vmaxvq_u32(vmaxq_u32(abs_u(s0), abs_u(s1))) < BIG_F) {
                    const uint32x4_t fr_u = { f0, f0, f1, f1 };
                    const float32x4_t frac = vmulq_f32(vcvtq_f32_u32(fr_u), k_inv32);
                    const float32x4_t inv  = vsubq_f32(k_one, frac);
                    st_bef4(ls, out, vfmaq_f32(vmulq_f32(frac, s1), inv, s0));
                } else {
                    const uint32_t fr[4] = { f0, f0, f1, f1 };
                    for (int k = 0; k < 4; k++) st_bef1(ls, out + 4u * (uint32_t)k, slow_lerp_f32(fr[k], s0_arr[k], s1_arr[k]));
                    __atomic_fetch_add(&afro_native_resamp_slow_calls, 1ull, __ATOMIC_RELAXED);
                }
                out += 16u;
            }
            if (t < length) {
                const uint32_t idx = (uint32_t)(pos >> 32), fr = (uint32_t)pos;
                const uint32_t a = in0 + (idx << 3);
                for (int k = 0; k < 2; k++) {
                    const float s0 = ld_bef1(ls, a + 4u * (uint32_t)k);
                    const float s1 = ld_bef1(ls, a + 8u + 4u * (uint32_t)k);
                    uint32_t u0, u1; memcpy(&u0, &s0, 4); memcpy(&u1, &s1, 4);
                    if (!afro_native_resamp_force_slow && ((u0 & 0x7FFFFFFFu) < BIG_F) && ((u1 & 0x7FFFFFFFu) < BIG_F)) {
                        const float frac = (float)fr * f_inv32;
                        st_bef1(ls, out + 4u * (uint32_t)k, __builtin_fmaf(1.0f - frac, s0, frac * s1));
                    } else {
                        st_bef1(ls, out + 4u * (uint32_t)k, slow_lerp_f32(fr, s0, s1));
                        __atomic_fetch_add(&afro_native_resamp_slow_calls, 1ull, __ATOMIC_RELAXED);
                    }
                }
                pos += step;
            }
        } else {
            for (uint32_t t = 0; t < length; t++) {
                const uint32_t idx = (uint32_t)(pos >> 32), fr = (uint32_t)pos;
                const float frac = (float)fr * f_inv32;
                const float inv  = 1.0f - frac;
                const float32x4_t vfr = vdupq_n_f32(frac), vin = vdupq_n_f32(inv);
                uint32_t a0 = in0 + idx * ch * 4u;
                uint32_t a1 = in0 + (idx + 1u) * ch * 4u;
                uint32_t c = 0;
                for (; c + 4u <= ch; c += 4u) {
                    const float s0_arr[4] = { ld_bef1(ls, a0), ld_bef1(ls, a0+4u), ld_bef1(ls, a0+8u), ld_bef1(ls, a0+12u) };
                    const float s1_arr[4] = { ld_bef1(ls, a1), ld_bef1(ls, a1+4u), ld_bef1(ls, a1+8u), ld_bef1(ls, a1+12u) };
                    const float32x4_t s0 = vld1q_f32(s0_arr), s1 = vld1q_f32(s1_arr);
                    if (!afro_native_resamp_force_slow && vmaxvq_u32(vmaxq_u32(abs_u(s0), abs_u(s1))) < BIG_F) {
                        st_bef4(ls, out, vfmaq_f32(vmulq_f32(vfr, s1), vin, s0));
                    } else {
                        for (int k = 0; k < 4; k++) st_bef1(ls, out + 4u * (uint32_t)k, slow_lerp_f32(fr, s0_arr[k], s1_arr[k]));
                        __atomic_fetch_add(&afro_native_resamp_slow_calls, 1ull, __ATOMIC_RELAXED);
                    }
                    a0 += 16u; a1 += 16u; out += 16u;
                }
                for (; c < ch; c++) {
                    const float s0 = ld_bef1(ls, a0), s1 = ld_bef1(ls, a1);
                    uint32_t u0, u1; memcpy(&u0, &s0, 4); memcpy(&u1, &s1, 4);
                    if (!afro_native_resamp_force_slow && ((u0 & 0x7FFFFFFFu) < BIG_F) && ((u1 & 0x7FFFFFFFu) < BIG_F)) {
                        st_bef1(ls, out, __builtin_fmaf(inv, s0, frac * s1));
                    } else {
                        st_bef1(ls, out, slow_lerp_f32(fr, s0, s1));
                        __atomic_fetch_add(&afro_native_resamp_slow_calls, 1ull, __ATOMIC_RELAXED);
                    }
                    a0 += 4u; a1 += 4u; out += 4u;
                }
                pos += step;
            }
        }
    }

    st_be64(ls, p_addr, pos);
    ctx->pc = ctx->gpr[0]._u32[0];
    if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
    return 1;
}
