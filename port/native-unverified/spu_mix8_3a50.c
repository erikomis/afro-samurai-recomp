/* Native replacement for spu_0001_at_00849D80_spu_func_00003A50 (FMOD SPU
 * mono-to-8-channel accumulate mixer: out[8*i + c] += in[i] * gain[c]).
 *
 * Arguments (in SPU GPRs, big-endian Local Store):
 *   r3 : in_addr    (float[count], 4-byte aligned)
 *   r4 : out_addr   (float[count * 8], 16-byte aligned)
 *   r5 : count      (uint32 sample count)
 *   r6 : gain0_addr (float[4] for channels 0..3)
 *   r7 : gain1_addr (float[4] for channels 4..7)
 *
 * Leaves all callee-saved registers and stack untouched; returns 0 without
 * writing on unexpected alignment or bounds.
 */
#include "spu_context.h"
#include <stdint.h>
#include <string.h>

#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#define AFRO_MIX8_NEON 1
#endif

static inline float load_bef32(const uint8_t* p)
{
    uint32_t u;
    memcpy(&u, p, 4);
    u = __builtin_bswap32(u);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

#ifdef AFRO_MIX8_NEON
static inline float32x4_t load_bef32x4(const uint8_t* p)
{
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p)));
}

static inline void store_bef32x4(uint8_t* p, float32x4_t v)
{
    vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v)));
}
#else
static inline void store_bef32(uint8_t* p, float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    u = __builtin_bswap32(u);
    memcpy(p, &u, 4);
}
#endif

int afro_native_mix8_3a50(spu_context* ctx)
{
    const uint32_t in_addr  = ctx->gpr[3]._u32[0];
    const uint32_t out_addr = ctx->gpr[4]._u32[0];
    const uint32_t count    = ctx->gpr[5]._u32[0];
    const uint32_t g0_addr  = ctx->gpr[6]._u32[0];
    const uint32_t g1_addr  = ctx->gpr[7]._u32[0];

    if ((out_addr & 15u) != 0u || (in_addr & 3u) != 0u) return 0;
    if (count > (SPU_LS_SIZE >> 5)) return 0;
    if (in_addr + count * 4u > SPU_LS_SIZE) return 0;
    if (out_addr + count * 32u > SPU_LS_SIZE) return 0;
    if (g0_addr + 16u > SPU_LS_SIZE || g1_addr + 16u > SPU_LS_SIZE) return 0;
    /* Guard against in/out aliasing (never happens in FMOD, safe fallback). */
    if (count > 0u && in_addr < out_addr + count * 32u && out_addr < in_addr + count * 4u) return 0;

    if (count == 0u) return 1;

    uint8_t* const ls = ctx->ls;
    const uint8_t* in_p = ls + in_addr;
    uint8_t* out_p = ls + out_addr;

#ifdef AFRO_MIX8_NEON
    const float g0_arr[4] = {
        load_bef32(ls + g0_addr + 0),  load_bef32(ls + g0_addr + 4),
        load_bef32(ls + g0_addr + 8),  load_bef32(ls + g0_addr + 12)
    };
    const float g1_arr[4] = {
        load_bef32(ls + g1_addr + 0),  load_bef32(ls + g1_addr + 4),
        load_bef32(ls + g1_addr + 8),  load_bef32(ls + g1_addr + 12)
    };
    const float32x4_t g0 = vld1q_f32(g0_arr);
    const float32x4_t g1 = vld1q_f32(g1_arr);

    for (uint32_t i = 0; i < count; i++, in_p += 4, out_p += 32) {
        const float s = load_bef32(in_p);
        const float32x4_t o0 = vfmaq_n_f32(load_bef32x4(out_p + 0),  g0, s);
        const float32x4_t o1 = vfmaq_n_f32(load_bef32x4(out_p + 16), g1, s);
        store_bef32x4(out_p + 0,  o0);
        store_bef32x4(out_p + 16, o1);
    }
#else
    float g[8];
    for (int c = 0; c < 4; c++) {
        g[c]     = load_bef32(ls + g0_addr + (uint32_t)c * 4u);
        g[c + 4] = load_bef32(ls + g1_addr + (uint32_t)c * 4u);
    }
    for (uint32_t i = 0; i < count; i++, in_p += 4, out_p += 32) {
        const float s = load_bef32(in_p);
        for (int c = 0; c < 8; c++)
            store_bef32(out_p + c * 4, load_bef32(out_p + c * 4) + s * g[c]);
    }
#endif
    return 1;
}
