/* Bit-exact native NEON replacement for the FMOD SPU mixer's 8ch -> 8ch gain
 * accumulate, spu_0001_at_00849D80_spu_func_000038E0.
 *
 * int afro_native_mix8_38e0(spu_context* ctx)
 *   1: the call is complete. The local store, r0, r1, r80..r127, ctx->pc and
 *      ctx->tramp_fn match the lifted function bit-for-bit (void return, zero
 *      stack frame).
 *   0: nothing written; run the lifted function (FPCR not in SPU RZ+FZ mode or
 *      interrupts enabled).
 *
 * Signature on entry:
 *   r3 (src):   8-channel float* in LS (32 bytes/frame)
 *   r4 (dst):   8-channel float* in LS (32 bytes/frame)
 *   r5 (count): frame count
 *   r6 (g_lo):  pointer to 4 float gains for channels 0..3
 *   r7 (g_hi):  pointer to 4 float gains for channels 4..7
 *
 * Preserves the exact quadword load/store order of the lifted 2-frame unrolled
 * loop (4 dst loads before stores, interleaved src loads + FMAs + dst stores)
 * and exact SPU quadword masking (& 0x3FFF0) / word-load rotation, the gain
 * slot order the lifted cwd(r1) masks give (rotated when r1 & 0xC != 0), with a
 * per-quadword spu_fma fallback for any lane reaching FLT_MAX / NaN.
 */
#include "spu_context.h"
#include "spu_helpers.h"
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

#pragma clang fp contract(off)

#define LSM 0x3FFF0u

static inline float32x4_t ld_be(const uint8_t* ls, uint32_t a) {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(ls + (a & LSM))));
}
static inline void st_be(uint8_t* ls, uint32_t a, float32x4_t v) {
    vst1q_u8(ls + (a & LSM), vrev32q_u8(vreinterpretq_u8_f32(v)));
}
static inline uint32_t ld_word(const uint8_t* ls, uint32_t a) {
    const uint8_t* q = ls + (a & LSM);
    const uint32_t o = a & 15u;
    if (__builtin_expect(o <= 12u, 1)) { uint32_t w; memcpy(&w, q + o, 4); return __builtin_bswap32(w); }
    return ((uint32_t)q[o] << 24) | ((uint32_t)q[(o + 1u) & 15u] << 16) |
           ((uint32_t)q[(o + 2u) & 15u] << 8) | q[(o + 3u) & 15u];
}
static inline u128 to_u(float32x4_t v) { u128 u; memcpy(&u, &v, 16); return u; }
static inline float32x4_t to_f(u128 u) { float32x4_t v; memcpy(&v, &u, 16); return v; }

static __attribute__((noinline, cold)) float32x4_t fma_exact(float32x4_t a, float32x4_t b, float32x4_t c) {
    return to_f(spu_fma(to_u(a), to_u(b), to_u(c)));
}
static inline float32x4_t fma_spu(float32x4_t a, float32x4_t b, float32x4_t c,
                                  float32x4_t fmax, float32x4_t z) {
    const float32x4_t r = vfmaq_f32(c, a, b);
    if (__builtin_expect(vminvq_u32(vcaltq_f32(r, fmax)) == 0xFFFFFFFFu, 1))
        return vaddq_f32(r, z);
    return fma_exact(a, b, c);
}

int afro_native_mix8_38e0(spu_context* ctx)
{
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;
    if (ctx->int_enable) return 0;

    uint8_t* const ls = ctx->ls;
    uint32_t s = ctx->gpr[3]._u32[0];
    uint32_t d = ctx->gpr[4]._u32[0];
    const uint32_t count = ctx->gpr[5]._u32[0];
    const uint32_t g_lo_a = ctx->gpr[6]._u32[0];
    const uint32_t g_hi_a = ctx->gpr[7]._u32[0];

    /* The lifted prologue assembles each gain vector with shufb masks from
     * cwd(r1, 0/4/8/12): gain j lands in word slot ((r1 >> 2) + j) & 3. With
     * the usual 16-aligned r1 that is slot j; otherwise the gains rotate. */
    const uint32_t p = (ctx->gpr[1]._u32[0] >> 2) & 3u;
    uint32_t gl[4], gh[4];
    for (uint32_t j = 0; j < 4u; j++) {
        gl[(p + j) & 3u] = ld_word(ls, g_lo_a + 4u * j);
        gh[(p + j) & 3u] = ld_word(ls, g_hi_a + 4u * j);
    }
    const float32x4_t g0 = vreinterpretq_f32_u32(vld1q_u32(gl));
    const float32x4_t g1 = vreinterpretq_f32_u32(vld1q_u32(gh));
    const float32x4_t fmax = vdupq_n_f32(0x1.fffffep127f);
    const float32x4_t z = vdupq_n_f32(0.0f);

    const uint32_t pairs = count >> 1;
    for (uint32_t k = 0; k < pairs; k++, s += 64u, d += 64u) {
        const float32x4_t s0 = ld_be(ls, s);
        const float32x4_t d0 = ld_be(ls, d);
        const float32x4_t d1 = ld_be(ls, d + 16u);
        const float32x4_t d2 = ld_be(ls, d + 32u);
        const float32x4_t d3 = ld_be(ls, d + 48u);
        st_be(ls, d,       fma_spu(s0, g0, d0, fmax, z));
        st_be(ls, d + 16u, fma_spu(ld_be(ls, s + 16u), g1, d1, fmax, z));
        st_be(ls, d + 32u, fma_spu(ld_be(ls, s + 32u), g0, d2, fmax, z));
        st_be(ls, d + 48u, fma_spu(ld_be(ls, s + 48u), g1, d3, fmax, z));
    }
    if (count & 1u) {
        const float32x4_t s0 = ld_be(ls, s);
        const float32x4_t d0 = ld_be(ls, d);
        const float32x4_t d1 = ld_be(ls, d + 16u);
        st_be(ls, d,       fma_spu(s0, g0, d0, fmax, z));
        st_be(ls, d + 16u, fma_spu(ld_be(ls, s + 16u), g1, d1, fmax, z));
    }

    ctx->pc = ctx->gpr[0]._u32[0];
    if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
    return 1;
}
