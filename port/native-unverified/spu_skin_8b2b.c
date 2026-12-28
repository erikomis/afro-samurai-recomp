/* Native replacement for job_8B2B4776E3A079D8_spu_func_00000380 (rigid 1-bone
 * skinning of 4-vertex packets: 112 B in -> 96 B out in place).
 *
 * Called via port/afro_spu_native.c when AFRO_SPU_NATIVE is enabled (or in
 * check mode). Returns 1 when handled, or 0 without writing anything on
 * unexpected alignment/bounds so the lifted function runs instead.
 *
 * Input packet (112 bytes, big-endian in Local Store):
 *   +0..63   : 4 x { float px, py, pz, extra }
 *   +64..79  : 4 x uint32 bone_index (low 16 bits, 64-byte 4x4 matrix stride)
 *   +80..95  : 4 x uint8[4] packed normal  { w, z, y, x } in [0..255] -> [-1..1]
 *   +96..111 : 4 x uint8[4] packed tangent { w, z, y, x } in [0..255] -> [-1..1]
 *
 * Output packet (96 bytes, big-endian in Local Store, written in-place at r3):
 *   4 x 24 bytes:
 *     +0..11  : float ox, oy, oz   (pos * M_4x4, row-vector)
 *     +12..15 : uint32 norm_cmp    (CELL_GCM_VERTEX_CMP: 10_11_11 signed)
 *     +16..19 : uint8[4] tan_out   ({ w, z, y, x } rotated by M_3x3, unnormalized)
 *     +20..23 : float extra        (copied verbatim)
 *
 * Return value: r3 = spu_mpyui(r4, 96) (byte size of output in slot 0).
 */
#include "spu_context.h"
#include <math.h>
#include <stdint.h>
#include <string.h>

#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#define AFRO_SKIN_NEON 1
#endif

static inline uint32_t load_be32(const uint8_t* p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return __builtin_bswap32(v);
}

static inline void store_be32(uint8_t* p, uint32_t v)
{
    v = __builtin_bswap32(v);
    memcpy(p, &v, 4);
}

static inline float load_bef32(const uint8_t* p)
{
    uint32_t u = load_be32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static inline void store_bef32(uint8_t* p, float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    store_be32(p, u);
}

static inline uint8_t pack_u8_clamped(float v)
{
    float q = (v + 1.0f) * 127.5f;
    if (q <= 0.0f) return 0u;
    if (q >= 255.0f) return 255u;
    return (uint8_t)(unsigned)q;
}

static inline int32_t sat_s32(float v)
{
    if (v >= 2147483647.0f) return INT32_MAX;
    if (v <= -2147483648.0f) return INT32_MIN;
    return (int32_t)v;
}

#ifdef AFRO_SKIN_NEON
static inline float32x4_t load_bef32x4(const uint8_t* p)
{
    uint8x16_t raw = vld1q_u8(p);
    return vreinterpretq_f32_u8(vrev32q_u8(raw));
}
#endif

int afro_native_skin_8b2b(spu_context* ctx)
{
    const uint32_t in_base = ctx->gpr[3]._u32[0];
    const uint32_t count = ctx->gpr[4]._u32[0] & 0xFFFFu;
    const uint32_t bones_base = ctx->gpr[5]._u32[0];

    /* Unusual inputs: unaligned pointers or out-of-LS bounds -> fall back to lifted. */
    if ((in_base & 15u) != 0u || (bones_base & 15u) != 0u) return 0;
    if (in_base + count * 112u > SPU_LS_SIZE) return 0;
    if (bones_base >= SPU_LS_SIZE) return 0;

    uint8_t* const ls = ctx->ls;

    if (count == 0u) {
        ctx->gpr[3] = spu_mpyui(ctx->gpr[4], 96);
        return 1;
    }

    /* Validate all bone indices before mutating LS so fallback stays clean. */
    const uint32_t max_bone = (SPU_LS_SIZE - bones_base) >> 6;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* idx_p = ls + in_base + i * 112u + 64u;
        if ((load_be32(idx_p + 0)  & 0xFFFFu) >= max_bone ||
            (load_be32(idx_p + 4)  & 0xFFFFu) >= max_bone ||
            (load_be32(idx_p + 8)  & 0xFFFFu) >= max_bone ||
            (load_be32(idx_p + 12) & 0xFFFFu) >= max_bone) {
            return 0;
        }
    }

    const float k_inv255_x2 = 2.0f / 255.0f;

    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* const in_p = ls + in_base + i * 112u;
        uint8_t* const out_p = ls + in_base + i * 96u;

        /* Stage the 4 vertices before writing: for i == 0, out_p == in_p. */
        float pos[4][3];
        uint32_t extra_bits[4];
        uint32_t bidx[4];
        uint8_t n_bytes[4][4];
        uint8_t t_bytes[4][4];

        for (int k = 0; k < 4; k++) {
            const uint8_t* vp = in_p + k * 16;
            pos[k][0] = load_bef32(vp + 0);
            pos[k][1] = load_bef32(vp + 4);
            pos[k][2] = load_bef32(vp + 8);
            extra_bits[k] = load_be32(vp + 12);
            bidx[k] = load_be32(in_p + 64 + k * 4) & 0xFFFFu;
            memcpy(n_bytes[k], in_p + 80 + k * 4, 4);
            memcpy(t_bytes[k], in_p + 96 + k * 4, 4);
        }

        for (int k = 0; k < 4; k++) {
            const uint8_t* const mp = ls + bones_base + (bidx[k] << 6);
            uint8_t* const vo = out_p + k * 24;

#ifdef AFRO_SKIN_NEON
            const float32x4_t r0 = load_bef32x4(mp + 0);
            const float32x4_t r1 = load_bef32x4(mp + 16);
            const float32x4_t r2 = load_bef32x4(mp + 32);
            const float32x4_t r3 = load_bef32x4(mp + 48);

            /* Position: px*r0 + py*r1 + pz*r2 + r3 */
            float32x4_t op = vfmaq_n_f32(r3, r0, pos[k][0]);
            op = vfmaq_n_f32(op, r1, pos[k][1]);
            op = vfmaq_n_f32(op, r2, pos[k][2]);

            const float ox = vgetq_lane_f32(op, 0);
            const float oy = vgetq_lane_f32(op, 1);
            const float oz = vgetq_lane_f32(op, 2);

            /* Normal: bytes {w, z, y, x} -> [-1, 1], rotate by 3x3, normalize. */
            const float nx = (float)n_bytes[k][3] * k_inv255_x2 - 1.0f;
            const float ny = (float)n_bytes[k][2] * k_inv255_x2 - 1.0f;
            const float nz = (float)n_bytes[k][1] * k_inv255_x2 - 1.0f;
            float32x4_t on = vmulq_n_f32(r0, nx);
            on = vfmaq_n_f32(on, r1, ny);
            on = vfmaq_n_f32(on, r2, nz);

            float onx = vgetq_lane_f32(on, 0);
            float ony = vgetq_lane_f32(on, 1);
            float onz = vgetq_lane_f32(on, 2);
            const float len2 = onx * onx + ony * ony + onz * onz;
            if (len2 > 0.0f) {
                const float inv = 1.0f / sqrtf(len2);
                onx *= inv;
                ony *= inv;
                onz *= inv;
            }
            const uint32_t ix = (uint32_t)sat_s32(onx * 1023.0f) & 0x7FFu;
            const uint32_t iy = (uint32_t)sat_s32(ony * 1023.0f) & 0x7FFu;
            const uint32_t iz = (uint32_t)sat_s32(onz * 511.0f)  & 0x3FFu;
            const uint32_t ncmp = (iz << 22) | (iy << 11) | ix;

            /* Tangent: bytes {w, z, y, x} -> [-1, 1], rotate by 3x3, no normalize. */
            const float tx = (float)t_bytes[k][3] * k_inv255_x2 - 1.0f;
            const float ty = (float)t_bytes[k][2] * k_inv255_x2 - 1.0f;
            const float tz = (float)t_bytes[k][1] * k_inv255_x2 - 1.0f;
            float32x4_t ot = vmulq_n_f32(r0, tx);
            ot = vfmaq_n_f32(ot, r1, ty);
            ot = vfmaq_n_f32(ot, r2, tz);

            const float otx = vgetq_lane_f32(ot, 0);
            const float oty = vgetq_lane_f32(ot, 1);
            const float otz = vgetq_lane_f32(ot, 2);
#else
            float m[16];
            for (int j = 0; j < 16; j++) m[j] = load_bef32(mp + j * 4);

            const float ox = pos[k][0] * m[0] + pos[k][1] * m[4] + pos[k][2] * m[8]  + m[12];
            const float oy = pos[k][0] * m[1] + pos[k][1] * m[5] + pos[k][2] * m[9]  + m[13];
            const float oz = pos[k][0] * m[2] + pos[k][1] * m[6] + pos[k][2] * m[10] + m[14];

            const float nx = (float)n_bytes[k][3] * k_inv255_x2 - 1.0f;
            const float ny = (float)n_bytes[k][2] * k_inv255_x2 - 1.0f;
            const float nz = (float)n_bytes[k][1] * k_inv255_x2 - 1.0f;
            float onx = nx * m[0] + ny * m[4] + nz * m[8];
            float ony = nx * m[1] + ny * m[5] + nz * m[9];
            float onz = nx * m[2] + ny * m[6] + nz * m[10];
            const float len2 = onx * onx + ony * ony + onz * onz;
            if (len2 > 0.0f) {
                const float inv = 1.0f / sqrtf(len2);
                onx *= inv;
                ony *= inv;
                onz *= inv;
            }
            const uint32_t ix = (uint32_t)sat_s32(onx * 1023.0f) & 0x7FFu;
            const uint32_t iy = (uint32_t)sat_s32(ony * 1023.0f) & 0x7FFu;
            const uint32_t iz = (uint32_t)sat_s32(onz * 511.0f)  & 0x3FFu;
            const uint32_t ncmp = (iz << 22) | (iy << 11) | ix;

            const float tx = (float)t_bytes[k][3] * k_inv255_x2 - 1.0f;
            const float ty = (float)t_bytes[k][2] * k_inv255_x2 - 1.0f;
            const float tz = (float)t_bytes[k][1] * k_inv255_x2 - 1.0f;
            const float otx = tx * m[0] + ty * m[4] + tz * m[8];
            const float oty = tx * m[1] + ty * m[5] + tz * m[9];
            const float otz = tx * m[2] + ty * m[6] + tz * m[10];
#endif
            store_bef32(vo + 0, ox);
            store_bef32(vo + 4, oy);
            store_bef32(vo + 8, oz);
            store_be32(vo + 12, ncmp);
            vo[16] = t_bytes[k][0];
            vo[17] = pack_u8_clamped(otz);
            vo[18] = pack_u8_clamped(oty);
            vo[19] = pack_u8_clamped(otx);
            store_be32(vo + 20, extra_bits[k]);
        }
    }

    ctx->gpr[3] = spu_mpyui(ctx->gpr[4], 96);
    return 1;
}

/* Shared helper: emit one 24-byte skinned vertex given a blended 4x4 matrix
 * (r0..r3) and vertex attributes. */
#ifdef AFRO_SKIN_NEON
static inline void skin_emit_vertex_neon(uint8_t* vo,
                                         float32x4_t r0, float32x4_t r1,
                                         float32x4_t r2, float32x4_t r3,
                                         float px, float py, float pz,
                                         uint32_t extra_bits,
                                         const uint8_t n_b[4],
                                         const uint8_t t_b[4])
{
    const float k_inv255_x2 = 2.0f / 255.0f;

    float32x4_t op = vfmaq_n_f32(r3, r0, px);
    op = vfmaq_n_f32(op, r1, py);
    op = vfmaq_n_f32(op, r2, pz);

    const float nx = (float)n_b[3] * k_inv255_x2 - 1.0f;
    const float ny = (float)n_b[2] * k_inv255_x2 - 1.0f;
    const float nz = (float)n_b[1] * k_inv255_x2 - 1.0f;
    float32x4_t on = vmulq_n_f32(r0, nx);
    on = vfmaq_n_f32(on, r1, ny);
    on = vfmaq_n_f32(on, r2, nz);

    float onx = vgetq_lane_f32(on, 0);
    float ony = vgetq_lane_f32(on, 1);
    float onz = vgetq_lane_f32(on, 2);
    const float len2 = onx * onx + ony * ony + onz * onz;
    if (len2 > 0.0f) {
        const float inv = 1.0f / sqrtf(len2);
        onx *= inv; ony *= inv; onz *= inv;
    }
    const uint32_t ix = (uint32_t)sat_s32(onx * 1023.0f) & 0x7FFu;
    const uint32_t iy = (uint32_t)sat_s32(ony * 1023.0f) & 0x7FFu;
    const uint32_t iz = (uint32_t)sat_s32(onz * 511.0f)  & 0x3FFu;

    const float tx = (float)t_b[3] * k_inv255_x2 - 1.0f;
    const float ty = (float)t_b[2] * k_inv255_x2 - 1.0f;
    const float tz = (float)t_b[1] * k_inv255_x2 - 1.0f;
    float32x4_t ot = vmulq_n_f32(r0, tx);
    ot = vfmaq_n_f32(ot, r1, ty);
    ot = vfmaq_n_f32(ot, r2, tz);

    store_bef32(vo + 0, vgetq_lane_f32(op, 0));
    store_bef32(vo + 4, vgetq_lane_f32(op, 1));
    store_bef32(vo + 8, vgetq_lane_f32(op, 2));
    store_be32(vo + 12, (iz << 22) | (iy << 11) | ix);
    vo[16] = t_b[0];
    vo[17] = pack_u8_clamped(vgetq_lane_f32(ot, 2));
    vo[18] = pack_u8_clamped(vgetq_lane_f32(ot, 1));
    vo[19] = pack_u8_clamped(vgetq_lane_f32(ot, 0));
    store_be32(vo + 20, extra_bits);
}
#else
static inline void skin_emit_vertex_scalar(uint8_t* vo, const float m[16],
                                           float px, float py, float pz,
                                           uint32_t extra_bits,
                                           const uint8_t n_b[4],
                                           const uint8_t t_b[4])
{
    const float k_inv255_x2 = 2.0f / 255.0f;
    const float ox = px * m[0] + py * m[4] + pz * m[8]  + m[12];
    const float oy = px * m[1] + py * m[5] + pz * m[9]  + m[13];
    const float oz = px * m[2] + py * m[6] + pz * m[10] + m[14];

    const float nx = (float)n_b[3] * k_inv255_x2 - 1.0f;
    const float ny = (float)n_b[2] * k_inv255_x2 - 1.0f;
    const float nz = (float)n_b[1] * k_inv255_x2 - 1.0f;
    float onx = nx * m[0] + ny * m[4] + nz * m[8];
    float ony = nx * m[1] + ny * m[5] + nz * m[9];
    float onz = nx * m[2] + ny * m[6] + nz * m[10];
    const float len2 = onx * onx + ony * ony + onz * onz;
    if (len2 > 0.0f) {
        const float inv = 1.0f / sqrtf(len2);
        onx *= inv; ony *= inv; onz *= inv;
    }
    const uint32_t ix = (uint32_t)sat_s32(onx * 1023.0f) & 0x7FFu;
    const uint32_t iy = (uint32_t)sat_s32(ony * 1023.0f) & 0x7FFu;
    const uint32_t iz = (uint32_t)sat_s32(onz * 511.0f)  & 0x3FFu;

    const float tx = (float)t_b[3] * k_inv255_x2 - 1.0f;
    const float ty = (float)t_b[2] * k_inv255_x2 - 1.0f;
    const float tz = (float)t_b[1] * k_inv255_x2 - 1.0f;
    const float otx = tx * m[0] + ty * m[4] + tz * m[8];
    const float oty = tx * m[1] + ty * m[5] + tz * m[9];
    const float otz = tx * m[2] + ty * m[6] + tz * m[10];

    store_bef32(vo + 0, ox);
    store_bef32(vo + 4, oy);
    store_bef32(vo + 8, oz);
    store_be32(vo + 12, (iz << 22) | (iy << 11) | ix);
    vo[16] = t_b[0];
    vo[17] = pack_u8_clamped(otz);
    vo[18] = pack_u8_clamped(oty);
    vo[19] = pack_u8_clamped(otx);
    store_be32(vo + 20, extra_bits);
}
#endif

/* Native replacement for job_8B2B4776E3A079D8_spu_func_00001430 (2-bone
 * weighted skinning of 4-vertex packets: 128 B in -> 96 B out in place).
 *
 * Input packet (128 bytes, big-endian):
 *   +0..63   : 4 x { float px, py, pz, extra }
 *   +64..79  : 4 x float w0  (w1 = 1.0f - w0)
 *   +80..95  : 4 x { uint16 b0, uint16 b1 }
 *   +96..111 : 4 x uint8[4] packed normal  { w, z, y, x }
 *   +112..127: 4 x uint8[4] packed tangent { w, z, y, x }
 */
int afro_native_skin2_8b2b(spu_context* ctx)
{
    const uint32_t in_base = ctx->gpr[3]._u32[0];
    const uint32_t count = ctx->gpr[4]._u32[0] & 0xFFFFu;
    const uint32_t bones_base = ctx->gpr[5]._u32[0];

    if ((in_base & 15u) != 0u || (bones_base & 15u) != 0u) return 0;
    if (in_base + count * 128u > SPU_LS_SIZE) return 0;
    if (bones_base >= SPU_LS_SIZE) return 0;

    uint8_t* const ls = ctx->ls;
    if (count == 0u) {
        ctx->gpr[3] = spu_mpyui(ctx->gpr[4], 96);
        return 1;
    }

    const uint32_t max_bone = (SPU_LS_SIZE - bones_base) >> 6;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* bp = ls + in_base + i * 128u + 80u;
        for (int k = 0; k < 4; k++) {
            const uint32_t pair = load_be32(bp + k * 4);
            if ((pair >> 16) >= max_bone || (pair & 0xFFFFu) >= max_bone) return 0;
        }
    }

    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* const in_p = ls + in_base + i * 128u;
        uint8_t* const out_p = ls + in_base + i * 96u;

        float pos[4][3], w0[4];
        uint32_t extra_bits[4], b0[4], b1[4];
        uint8_t n_b[4][4], t_b[4][4];

        for (int k = 0; k < 4; k++) {
            const uint8_t* vp = in_p + k * 16;
            pos[k][0] = load_bef32(vp + 0);
            pos[k][1] = load_bef32(vp + 4);
            pos[k][2] = load_bef32(vp + 8);
            extra_bits[k] = load_be32(vp + 12);
            w0[k] = load_bef32(in_p + 64 + k * 4);
            const uint32_t pair = load_be32(in_p + 80 + k * 4);
            b0[k] = pair >> 16;
            b1[k] = pair & 0xFFFFu;
            memcpy(n_b[k], in_p + 96 + k * 4, 4);
            memcpy(t_b[k], in_p + 112 + k * 4, 4);
        }

        for (int k = 0; k < 4; k++) {
            const uint8_t* const m0p = ls + bones_base + (b0[k] << 6);
            const uint8_t* const m1p = ls + bones_base + (b1[k] << 6);
            const float wa = w0[k], wb = 1.0f - wa;
#ifdef AFRO_SKIN_NEON
            const float32x4_t r0 = vfmaq_n_f32(vmulq_n_f32(load_bef32x4(m1p + 0),  wb), load_bef32x4(m0p + 0),  wa);
            const float32x4_t r1 = vfmaq_n_f32(vmulq_n_f32(load_bef32x4(m1p + 16), wb), load_bef32x4(m0p + 16), wa);
            const float32x4_t r2 = vfmaq_n_f32(vmulq_n_f32(load_bef32x4(m1p + 32), wb), load_bef32x4(m0p + 32), wa);
            const float32x4_t r3 = vfmaq_n_f32(vmulq_n_f32(load_bef32x4(m1p + 48), wb), load_bef32x4(m0p + 48), wa);
            skin_emit_vertex_neon(out_p + k * 24, r0, r1, r2, r3,
                                  pos[k][0], pos[k][1], pos[k][2], extra_bits[k], n_b[k], t_b[k]);
#else
            float m[16];
            for (int j = 0; j < 16; j++)
                m[j] = load_bef32(m0p + j * 4) * wa + load_bef32(m1p + j * 4) * wb;
            skin_emit_vertex_scalar(out_p + k * 24, m,
                                    pos[k][0], pos[k][1], pos[k][2], extra_bits[k], n_b[k], t_b[k]);
#endif
        }
    }

    ctx->gpr[3] = spu_mpyui(ctx->gpr[4], 96);
    return 1;
}

/* Native replacement for job_8B2B4776E3A079D8_spu_func_000029A0 (3-bone
 * weighted skinning of 2-vertex packets: 80 B in -> 48 B out in place).
 *
 * Input packet (80 bytes, big-endian):
 *   +0..31   : 2 x { float px, py, pz, extra }
 *   +32..63  : 2 x { float w0, w1, w2, pad } with 10-bit bone index in low
 *              10 bits of each float's mantissa (used unmasked as weight too)
 *   +64..71  : 2 x uint8[4] packed normal  { w, z, y, x }
 *   +72..79  : 2 x uint8[4] packed tangent { w, z, y, x }
 */
int afro_native_skin3_8b2b(spu_context* ctx)
{
    const uint32_t in_base = ctx->gpr[3]._u32[0];
    const uint32_t count = ctx->gpr[4]._u32[0] & 0xFFFFu;
    const uint32_t bones_base = ctx->gpr[5]._u32[0];

    if ((in_base & 15u) != 0u || (bones_base & 15u) != 0u) return 0;
    if (in_base + count * 80u > SPU_LS_SIZE) return 0;
    if (bones_base >= SPU_LS_SIZE) return 0;

    uint8_t* const ls = ctx->ls;
    if (count == 0u) {
        ctx->gpr[3] = spu_mpyui(ctx->gpr[4], 48);
        return 1;
    }

    const uint32_t max_bone = (SPU_LS_SIZE - bones_base) >> 6;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* wp = ls + in_base + i * 80u + 32u;
        for (int k = 0; k < 2; k++) {
            const uint8_t* wk = wp + k * 16;
            if ((load_be32(wk + 0) & 0x3FFu) >= max_bone ||
                (load_be32(wk + 4) & 0x3FFu) >= max_bone ||
                (load_be32(wk + 8) & 0x3FFu) >= max_bone) {
                return 0;
            }
        }
    }

    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* const in_p = ls + in_base + i * 80u;
        uint8_t* const out_p = ls + in_base + i * 48u;

        float pos[2][3], w[2][3];
        uint32_t extra_bits[2], b[2][3];
        uint8_t n_b[2][4], t_b[2][4];

        for (int k = 0; k < 2; k++) {
            const uint8_t* vp = in_p + k * 16;
            pos[k][0] = load_bef32(vp + 0);
            pos[k][1] = load_bef32(vp + 4);
            pos[k][2] = load_bef32(vp + 8);
            extra_bits[k] = load_be32(vp + 12);
            const uint8_t* wk = in_p + 32 + k * 16;
            for (int j = 0; j < 3; j++) {
                uint32_t raw = load_be32(wk + j * 4);
                b[k][j] = raw & 0x3FFu;
                memcpy(&w[k][j], &raw, 4);
            }
            memcpy(n_b[k], in_p + 64 + k * 4, 4);
            memcpy(t_b[k], in_p + 72 + k * 4, 4);
        }

        for (int k = 0; k < 2; k++) {
            const uint8_t* const m0p = ls + bones_base + (b[k][0] << 6);
            const uint8_t* const m1p = ls + bones_base + (b[k][1] << 6);
            const uint8_t* const m2p = ls + bones_base + (b[k][2] << 6);
            const float w0 = w[k][0], w1 = w[k][1], w2 = w[k][2];
#ifdef AFRO_SKIN_NEON
            float32x4_t r0 = vmulq_n_f32(load_bef32x4(m0p + 0), w0);
            r0 = vfmaq_n_f32(r0, load_bef32x4(m1p + 0), w1);
            r0 = vfmaq_n_f32(r0, load_bef32x4(m2p + 0), w2);
            float32x4_t r1 = vmulq_n_f32(load_bef32x4(m0p + 16), w0);
            r1 = vfmaq_n_f32(r1, load_bef32x4(m1p + 16), w1);
            r1 = vfmaq_n_f32(r1, load_bef32x4(m2p + 16), w2);
            float32x4_t r2 = vmulq_n_f32(load_bef32x4(m0p + 32), w0);
            r2 = vfmaq_n_f32(r2, load_bef32x4(m1p + 32), w1);
            r2 = vfmaq_n_f32(r2, load_bef32x4(m2p + 32), w2);
            float32x4_t r3 = vmulq_n_f32(load_bef32x4(m0p + 48), w0);
            r3 = vfmaq_n_f32(r3, load_bef32x4(m1p + 48), w1);
            r3 = vfmaq_n_f32(r3, load_bef32x4(m2p + 48), w2);
            skin_emit_vertex_neon(out_p + k * 24, r0, r1, r2, r3,
                                  pos[k][0], pos[k][1], pos[k][2], extra_bits[k], n_b[k], t_b[k]);
#else
            float m[16];
            for (int j = 0; j < 16; j++)
                m[j] = load_bef32(m0p + j * 4) * w0 + load_bef32(m1p + j * 4) * w1 + load_bef32(m2p + j * 4) * w2;
            skin_emit_vertex_scalar(out_p + k * 24, m,
                                    pos[k][0], pos[k][1], pos[k][2], extra_bits[k], n_b[k], t_b[k]);
#endif
        }
    }

    ctx->gpr[3] = spu_mpyui(ctx->gpr[4], 48);
    return 1;
}
