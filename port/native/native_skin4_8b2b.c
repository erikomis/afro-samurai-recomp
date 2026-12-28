/* Bit-exact native NEON replacement for the skinning SPURS job's 4-bone vertex
 * loop, job_8B2B4776E3A079D8_spu_func_000035A0.
 *
 * int afro_native_skin4_8b2b(spu_context* ctx)
 *   1: complete. Local store outside the dead stack frame [r1-0x320, r1),
 *      r0, r1, r3 (= spu_mpyui(r4, 48)), r80..r127, ctx->pc and ctx->tramp_fn
 *      match the lifted function bit-for-bit.
 *   0: nothing written; run the lifted function.
 *
 * Shape of the work: N groups (N = low halfword of r4), each an 80-byte input
 * record of 2 vertices at r3 + 80k, rewritten in place as a 48-byte output
 * record at r3 + 48k:
 *   Input (80 B, big-endian):
 *     +0..31   : 2 x { float x, y, z, w }
 *     +32..63  : 2 x { uint32 wb0, wb1, wb2, wb3 }
 *                each wb_j is an IEEE-754 float weight with a 10-bit bone
 *                index packed in its low 10 bits (used unmasked as the weight)
 *     +64..71  : 2 x uint8[4] packed normal  { unused, z, y, x }
 *     +72..79  : 2 x uint8[4] packed tangent { w, z, y, x }
 *   Output (48 B, big-endian, 2 x 24 B):
 *     +0..11   : float px, py, pz
 *     +12..15  : uint32 norm_cmp (10:11:11 signed)
 *     +16..19  : uint8[4] tan_out { w, z, y, x }
 *     +20..23  : uint32 w (copied verbatim)
 *
 * Exact SPU operation order (from func_000035A0):
 *   p_bi[c] = (Bi.r0[c]*x + Bi.r2[c]*z) + (Bi.r1[c]*y + Bi.r3[c])
 *   P[c]    = fma(p_b3[c], w3, fma(p_b2[c], w2, fma(p_b1[c], w1, fm(p_b0[c], w0))))
 *   n_bi[c] = fma(Bi.r2[c], nz, fma(Bi.r1[c], ny, fm(Bi.r0[c], nx)))
 *   N[c]    = fma(n_b3[c], w3, fma(n_b2[c], w2, fma(n_b1[c], w1, fm(n_b0[c], w0))))
 *   s       = fma(N[2], N[2], fma(N[0], N[0], fm(N[1], N[1])))
 *   inv     = SPU frsqest+fi+Newton -> L -> frest+fi+Newton
 *   t_bi[c] = fma(Bi.r2[c], tz, fma(Bi.r1[c], ty, fm(Bi.r0[c], tx)))
 *   T[c]    = fma(t_b3[c], w3, fma(t_b2[c], w2, fma(t_b1[c], w1, fm(t_b0[c], w0))))
 *
 * Processes 2 groups (4 vertices) per 4-wide SoA NEON pass, plus an optional
 * trailing odd group (2 vertices duplicated in lanes 2..3 for safe SIMD).
 */
#include "spu_context.h"
#include "spu_helpers.h"
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

#pragma clang fp contract(off)

int afro_native_skin4_force_slow = 0;
unsigned long long afro_native_skin4_slow_groups = 0;

#define LSM 0x3FFF0u

static inline uint32x4_t ld_be(const uint8_t* ls, uint32_t a) {
    return vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(ls + (a & LSM))));
}
static inline void st_be(uint8_t* ls, uint32_t a, uint32x4_t v) {
    vst1q_u8(ls + (a & LSM), vrev32q_u8(vreinterpretq_u8_u32(v)));
}
static inline uint32x4_t U(float32x4_t f) { return vreinterpretq_u32_f32(f); }
static inline float32x4_t Fv(uint32x4_t u) { return vreinterpretq_f32_u32(u); }
static inline u128 V(uint32x4_t v) { u128 r; vst1q_u32(r._u32, v); return r; }
static inline uint32x4_t W4(u128 v) { return vld1q_u32(v._u32); }

static const uint8_t k_frest_b0[32] = {
    0xE0, 0xA6, 0x72, 0x40, 0x12, 0xEA, 0xC4, 0xA0, 0x7E, 0x62, 0x44, 0x2A, 0x12, 0xFA, 0xE4, 0xD2,
    0xBE, 0xAC, 0x9A, 0x8E, 0x76, 0x76, 0x5A, 0x5A, 0x43, 0x43, 0x2D, 0x2D, 0x1A, 0x1A, 0x07, 0x07 };
static const uint8_t k_frest_b1[32] = {
    0xFB, 0x87, 0xEF, 0x8B, 0x8B, 0x3A, 0x92, 0x4A, 0xCA, 0x92, 0x0A, 0xD6, 0x2E, 0xFD, 0x15, 0xF1,
    0xA9, 0x85, 0xD5, 0xBD, 0x85, 0x85, 0xAD, 0xAD, 0x45, 0x45, 0x39, 0x39, 0x85, 0x85, 0x1D, 0x1D };
static const uint8_t k_frest_b2[32] = {
    0x7F, 0x7F, 0x70, 0x70, 0x63, 0x63, 0x57, 0x57, 0x4C, 0x4C, 0x43, 0x42, 0x3A, 0x39, 0x32, 0x31,
    0x2A, 0x2A, 0x23, 0x23, 0x1D, 0x1D, 0x17, 0x17, 0x12, 0x12, 0x0D, 0x0D, 0x08, 0x08, 0x04, 0x04 };
static const uint8_t k_frsqest_b0[64] = {
    0x60, 0x54, 0x3D, 0x3D, 0x23, 0x23, 0x0D, 0x0D, 0xF9, 0xF9, 0xE9, 0xE9, 0xD9, 0xD9, 0xCB, 0xCB,
    0xC0, 0xC0, 0xB3, 0xB3, 0xAA, 0xAA, 0xA1, 0xA1, 0x98, 0x98, 0x91, 0x91, 0x89, 0x89, 0x83, 0x83,
    0xF4, 0xDE, 0xC8, 0xBA, 0x9C, 0x9C, 0x7C, 0x7C, 0x61, 0x61, 0x49, 0x49, 0x33, 0x33, 0x1F, 0x1F,
    0x0F, 0x0F, 0xFE, 0xFE, 0xF0, 0xF0, 0xE4, 0xE4, 0xD7, 0xD7, 0xCC, 0xCC, 0xC3, 0xC3, 0xBA, 0xBA };
static const uint8_t k_frsqest_b1[64] = {
    0x01, 0xE9, 0x99, 0x99, 0xA5, 0xA5, 0x19, 0x19, 0xE4, 0xE4, 0x00, 0x00, 0x5C, 0x5C, 0xF8, 0xF8,
    0xCC, 0xCC, 0xCC, 0xCC, 0x00, 0x00, 0x58, 0x58, 0xD4, 0xD4, 0x74, 0x74, 0x30, 0x30, 0x0C, 0x0C,
    0xFD, 0xD1, 0x59, 0x3D, 0x55, 0x55, 0xE5, 0xE5, 0xF5, 0xF5, 0x71, 0x71, 0x4D, 0x4D, 0x81, 0x81,
    0x05, 0x05, 0xC8, 0xC8, 0xD0, 0xD0, 0x10, 0x10, 0x80, 0x80, 0x24, 0x24, 0xF4, 0xF4, 0xE8, 0xE8 };
static const uint8_t k_frsqest_b2[64] = {
    0x35, 0x34, 0x2F, 0x2F, 0x2A, 0x2A, 0x26, 0x26, 0x21, 0x21, 0x1E, 0x1E, 0x1A, 0x1A, 0x16, 0x16,
    0x13, 0x13, 0x10, 0x10, 0x0E, 0x0E, 0x0B, 0x0B, 0x08, 0x08, 0x06, 0x06, 0x04, 0x04, 0x02, 0x02,
    0x7F, 0x7F, 0x78, 0x78, 0x71, 0x71, 0x6A, 0x6A, 0x64, 0x64, 0x5F, 0x5F, 0x5A, 0x5A, 0x55, 0x55,
    0x51, 0x51, 0x4C, 0x4C, 0x48, 0x48, 0x45, 0x45, 0x41, 0x41, 0x3E, 0x3E, 0x3A, 0x3A, 0x37, 0x37 };

static inline uint32x4_t lut_frest(uint32x4_t idx) {
    const uint8x16_t ix = vreinterpretq_u8_u32(vorrq_u32(idx, vdupq_n_u32(0xFFFFFF00u)));
    const uint8x16x2_t t0 = { { vld1q_u8(k_frest_b0), vld1q_u8(k_frest_b0 + 16) } };
    const uint8x16x2_t t1 = { { vld1q_u8(k_frest_b1), vld1q_u8(k_frest_b1 + 16) } };
    const uint8x16x2_t t2 = { { vld1q_u8(k_frest_b2), vld1q_u8(k_frest_b2 + 16) } };
    return vorrq_u32(vorrq_u32(vreinterpretq_u32_u8(vqtbl2q_u8(t0, ix)), vshlq_n_u32(vreinterpretq_u32_u8(vqtbl2q_u8(t1, ix)), 8)),
                     vshlq_n_u32(vreinterpretq_u32_u8(vqtbl2q_u8(t2, ix)), 16));
}
static inline uint32x4_t lut_frsqest(uint32x4_t idx) {
    const uint8x16_t ix = vreinterpretq_u8_u32(vorrq_u32(idx, vdupq_n_u32(0xFFFFFF00u)));
    const uint8x16x4_t t0 = { { vld1q_u8(k_frsqest_b0), vld1q_u8(k_frsqest_b0 + 16), vld1q_u8(k_frsqest_b0 + 32), vld1q_u8(k_frsqest_b0 + 48) } };
    const uint8x16x4_t t1 = { { vld1q_u8(k_frsqest_b1), vld1q_u8(k_frsqest_b1 + 16), vld1q_u8(k_frsqest_b1 + 32), vld1q_u8(k_frsqest_b1 + 48) } };
    const uint8x16x4_t t2 = { { vld1q_u8(k_frsqest_b2), vld1q_u8(k_frsqest_b2 + 16), vld1q_u8(k_frsqest_b2 + 32), vld1q_u8(k_frsqest_b2 + 48) } };
    return vorrq_u32(vorrq_u32(vreinterpretq_u32_u8(vqtbl4q_u8(t0, ix)), vshlq_n_u32(vreinterpretq_u32_u8(vqtbl4q_u8(t1, ix)), 8)),
                     vshlq_n_u32(vreinterpretq_u32_u8(vqtbl4q_u8(t2, ix)), 16));
}
static inline uint32x4_t n_frest(uint32x4_t x) {
    const uint32x4_t exp = vandq_u32(vshrq_n_u32(x, 23), vdupq_n_u32(0xFF));
    const uint32x4_t frac = vandq_u32(lut_frest(vandq_u32(vshrq_n_u32(x, 18), vdupq_n_u32(0x1F))), vdupq_n_u32(0x7FFFFF));
    uint32x4_t rexp = vbicq_u32(vsubq_u32(vdupq_n_u32(253), exp), vcgtq_u32(exp, vdupq_n_u32(252)));
    rexp = vbslq_u32(vceqzq_u32(exp), vdupq_n_u32(255), rexp);
    return vorrq_u32(vorrq_u32(vandq_u32(x, vdupq_n_u32(0x80000000u)), vshlq_n_u32(rexp, 23)), frac);
}
static inline uint32x4_t n_frsqest(uint32x4_t x) {
    const uint32x4_t exp = vandq_u32(vshrq_n_u32(x, 23), vdupq_n_u32(0xFF));
    const uint32x4_t frac = vandq_u32(lut_frsqest(vandq_u32(vshrq_n_u32(x, 18), vdupq_n_u32(0x3F))), vdupq_n_u32(0x7FFFFF));
    uint32x4_t rexp = vsubq_u32(vdupq_n_u32(190), vshrq_n_u32(vaddq_u32(exp, vdupq_n_u32(1)), 1));
    rexp = vbslq_u32(vceqzq_u32(exp), vdupq_n_u32(255), rexp);
    return vorrq_u32(vshlq_n_u32(rexp, 23), frac);
}
static inline uint32x4_t n_fi(uint32x4_t a, uint32x4_t est) {
    const uint32x4_t exp = vandq_u32(vshrq_n_u32(est, 23), vdupq_n_u32(0xFF));
    const uint32x4_t u0 = vshlq_n_u32(vandq_u32(vshrq_n_u32(est, 10), vdupq_n_u32(0x1FFF)), 19);
    const uint32x4_t t = vmulq_u32(vandq_u32(est, vdupq_n_u32(0x3FF)), vandq_u32(a, vdupq_n_u32(0x7FFFF)));
    const uint32x4_t u = vsubq_u32(u0, t);
    const uint32x4_t brw = vcltq_u32(u0, t);
    const uint32x4_t frac = vbslq_u32(brw, vandq_u32(vshrq_n_u32(u, 8), vdupq_n_u32(0x7FFFFF)), vshrq_n_u32(u, 9));
    const uint32x4_t e2 = vaddq_u32(exp, brw);
    uint32x4_t r = vorrq_u32(vorrq_u32(vandq_u32(est, vdupq_n_u32(0x80000000u)), vshlq_n_u32(e2, 23)), frac);
    return vbicq_u32(r, vorrq_u32(vceqzq_u32(exp), vceqzq_u32(e2)));
}

#define K_Y 0x3B808380u
static inline float32x4_t dec_byte(uint32x4_t b) {
    const float32x4_t Y = Fv(vdupq_n_u32(K_Y)), c255 = vdupq_n_f32(255.0f), one = vdupq_n_f32(1.0f);
    const float32x4_t f = vcvtq_f32_u32(b);
    const float32x4_t t = vmulq_f32(f, Y);
    const float32x4_t r = vfmsq_f32(f, t, c255);
    const float32x4_t q = vfmaq_f32(t, r, Y);
    const float32x4_t d = vaddq_f32(q, q);
    return vsubq_f32(d, one);
}

static inline void tr4(uint32x4_t a, uint32x4_t b, uint32x4_t c, uint32x4_t d,
                       uint32x4_t* c0, uint32x4_t* c1, uint32x4_t* c2, uint32x4_t* c3) {
    const uint32x4_t ab0 = vtrn1q_u32(a, b), ab1 = vtrn2q_u32(a, b);
    const uint32x4_t cd0 = vtrn1q_u32(c, d), cd1 = vtrn2q_u32(c, d);
    *c0 = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(ab0), vreinterpretq_u64_u32(cd0)));
    *c1 = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(ab1), vreinterpretq_u64_u32(cd1)));
    *c2 = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(ab0), vreinterpretq_u64_u32(cd0)));
    *c3 = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(ab1), vreinterpretq_u64_u32(cd1)));
}

static inline uint32x4_t pack3(uint32x4_t cx, uint32x4_t cy, uint32x4_t cz) {
    const uint32x4_t m11 = vdupq_n_u32(0x7FF);
    return vorrq_u32(vorrq_u32(vandq_u32(cx, m11), vshlq_n_u32(vandq_u32(cy, m11), 11)), vshlq_n_u32(cz, 22));
}

typedef struct {
    uint32x4_t X, Y, Z, W;
    uint32x4_t W0, W1, W2, W3;
    uint32x4_t NRM, TAN;
    uint32x4_t M[4][4][3];
} grp4_in;

typedef struct { uint32x4_t P[3], NW, TW; } grp4_out;

static inline void load_bone_rows4(const uint8_t* ls, uint32_t bones, uint32x4_t idx, uint32x4_t M[4][3]) {
    const uint32x4_t mb = vaddq_u32(vdupq_n_u32(bones), vshlq_n_u32(idx, 6));
    const uint32_t m0 = vgetq_lane_u32(mb, 0), m1 = vgetq_lane_u32(mb, 1);
    const uint32_t m2 = vgetq_lane_u32(mb, 2), m3 = vgetq_lane_u32(mb, 3);
    for (int r = 0; r < 4; r++) {
        uint32x4_t dummy;
        tr4(ld_be(ls, m0 + 16u * r), ld_be(ls, m1 + 16u * r), ld_be(ls, m2 + 16u * r), ld_be(ls, m3 + 16u * r),
            &M[r][0], &M[r][1], &M[r][2], &dummy);
    }
}

static inline void load_pair4(const uint8_t* ls, uint32_t in0, uint32_t in1, uint32_t bones, grp4_in* g) {
    tr4(ld_be(ls, in0), ld_be(ls, in0 + 16), ld_be(ls, in1), ld_be(ls, in1 + 16),
        &g->X, &g->Y, &g->Z, &g->W);
    tr4(ld_be(ls, in0 + 32), ld_be(ls, in0 + 48), ld_be(ls, in1 + 32), ld_be(ls, in1 + 48),
        &g->W0, &g->W1, &g->W2, &g->W3);
    const uint32x4_t nt0 = ld_be(ls, in0 + 64);
    const uint32x4_t nt1 = ld_be(ls, in1 + 64);
    g->NRM = vcombine_u32(vget_low_u32(nt0), vget_low_u32(nt1));
    g->TAN = vcombine_u32(vget_high_u32(nt0), vget_high_u32(nt1));
    const uint32x4_t m10 = vdupq_n_u32(0x3FFu);
    load_bone_rows4(ls, bones, vandq_u32(g->W0, m10), g->M[0]);
    load_bone_rows4(ls, bones, vandq_u32(g->W1, m10), g->M[1]);
    load_bone_rows4(ls, bones, vandq_u32(g->W2, m10), g->M[2]);
    load_bone_rows4(ls, bones, vandq_u32(g->W3, m10), g->M[3]);
}

#define BIG_POS 0x5D800000u   /* 2^60 */
#define BIG_MAT 0x4D800000u   /* 2^28 */

static inline int fast_pair4(const grp4_in* g, grp4_out* o) {
    const uint32x4_t abs = vdupq_n_u32(0x7FFFFFFFu);
    const uint32x4_t mp = vmaxq_u32(vmaxq_u32(vandq_u32(g->X, abs), vandq_u32(g->Y, abs)), vandq_u32(g->Z, abs));
    if (vmaxvq_u32(mp) >= BIG_POS) return 0;
    uint32x4_t mm = vmaxq_u32(vmaxq_u32(vandq_u32(g->W0, abs), vandq_u32(g->W1, abs)),
                              vmaxq_u32(vandq_u32(g->W2, abs), vandq_u32(g->W3, abs)));
    for (int b = 0; b < 4; b++)
        for (int r = 0; r < 4; r++)
            mm = vmaxq_u32(mm, vmaxq_u32(vmaxq_u32(vandq_u32(g->M[b][r][0], abs), vandq_u32(g->M[b][r][1], abs)),
                                         vandq_u32(g->M[b][r][2], abs)));
    if (vmaxvq_u32(mm) >= BIG_MAT) return 0;

    const float32x4_t X = Fv(g->X), Y = Fv(g->Y), Z = Fv(g->Z);
    const float32x4_t zero = vdupq_n_f32(0.0f), one = vdupq_n_f32(1.0f);
    const float32x4_t w0 = Fv(g->W0), w1 = Fv(g->W1), w2 = Fv(g->W2), w3 = Fv(g->W3);
#define BM(b, r, c) Fv(g->M[b][r][c])
    for (int c = 0; c < 3; c++) {
        const float32x4_t p0 = vaddq_f32(vfmaq_f32(vmulq_f32(BM(0, 0, c), X), BM(0, 2, c), Z),
                                         vfmaq_f32(BM(0, 3, c), BM(0, 1, c), Y));
        const float32x4_t p1 = vaddq_f32(vfmaq_f32(vmulq_f32(BM(1, 0, c), X), BM(1, 2, c), Z),
                                         vfmaq_f32(BM(1, 3, c), BM(1, 1, c), Y));
        const float32x4_t p2 = vaddq_f32(vfmaq_f32(vmulq_f32(BM(2, 0, c), X), BM(2, 2, c), Z),
                                         vfmaq_f32(BM(2, 3, c), BM(2, 1, c), Y));
        const float32x4_t p3 = vaddq_f32(vfmaq_f32(vmulq_f32(BM(3, 0, c), X), BM(3, 2, c), Z),
                                         vfmaq_f32(BM(3, 3, c), BM(3, 1, c), Y));
        const float32x4_t P = vfmaq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(p0, w0), p1, w1), p2, w2), p3, w3);
        o->P[c] = U(vaddq_f32(P, zero));
    }

    const uint32x4_t ff = vdupq_n_u32(0xFFu);
    const float32x4_t nx = dec_byte(vandq_u32(g->NRM, ff));
    const float32x4_t ny = dec_byte(vandq_u32(vshrq_n_u32(g->NRM, 8), ff));
    const float32x4_t nz = dec_byte(vandq_u32(vshrq_n_u32(g->NRM, 16), ff));
    float32x4_t N[3];
    for (int c = 0; c < 3; c++) {
        const float32x4_t n0 = vfmaq_f32(vfmaq_f32(vmulq_f32(BM(0, 0, c), nx), BM(0, 1, c), ny), BM(0, 2, c), nz);
        const float32x4_t n1 = vfmaq_f32(vfmaq_f32(vmulq_f32(BM(1, 0, c), nx), BM(1, 1, c), ny), BM(1, 2, c), nz);
        const float32x4_t n2 = vfmaq_f32(vfmaq_f32(vmulq_f32(BM(2, 0, c), nx), BM(2, 1, c), ny), BM(2, 2, c), nz);
        const float32x4_t n3 = vfmaq_f32(vfmaq_f32(vmulq_f32(BM(3, 0, c), nx), BM(3, 1, c), ny), BM(3, 2, c), nz);
        N[c] = vfmaq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(n0, w0), n1, w1), n2, w2), n3, w3);
    }
    const float32x4_t s = vfmaq_f32(vfmaq_f32(vmulq_f32(N[1], N[1]), N[0], N[0]), N[2], N[2]);
    if (vminvq_u32(U(s)) < 0x00800000u) return 0;
    const float32x4_t yv = Fv(n_fi(U(s), n_frsqest(U(s))));
    const float32x4_t q = vmulq_f32(yv, s);
    const float32x4_t a = vfmsq_f32(Fv(vdupq_n_u32(0x3F800001u)), yv, q);
    const float32x4_t h = vmulq_f32(q, vdupq_n_f32(0.5f));
    const float32x4_t L = vfmaq_f32(q, a, h);
    const float32x4_t e = Fv(n_fi(U(L), n_frest(U(L))));
    const float32x4_t e1 = vmulq_f32(one, e);
    const float32x4_t b = vfmsq_f32(one, e1, L);
    const float32x4_t inv = vfmaq_f32(e1, b, e);
    o->NW = pack3(vreinterpretq_u32_s32(vcvtq_s32_f32(vmulq_f32(vmulq_f32(N[0], inv), vdupq_n_f32(1023.0f)))),
                  vreinterpretq_u32_s32(vcvtq_s32_f32(vmulq_f32(vmulq_f32(N[1], inv), vdupq_n_f32(1023.0f)))),
                  vreinterpretq_u32_s32(vcvtq_s32_f32(vmulq_f32(vmulq_f32(N[2], inv), vdupq_n_f32(511.0f)))));

    const float32x4_t tx = dec_byte(vandq_u32(g->TAN, ff));
    const float32x4_t ty = dec_byte(vandq_u32(vshrq_n_u32(g->TAN, 8), ff));
    const float32x4_t tz = dec_byte(vandq_u32(vshrq_n_u32(g->TAN, 16), ff));
    const float32x4_t tw = dec_byte(vshrq_n_u32(g->TAN, 24));
    const float32x4_t k1275 = vdupq_n_f32(127.5f);
    uint32x4_t tb[3];
    for (int c = 0; c < 3; c++) {
        const float32x4_t t0 = vfmaq_f32(vfmaq_f32(vmulq_f32(BM(0, 0, c), tx), BM(0, 1, c), ty), BM(0, 2, c), tz);
        const float32x4_t t1 = vfmaq_f32(vfmaq_f32(vmulq_f32(BM(1, 0, c), tx), BM(1, 1, c), ty), BM(1, 2, c), tz);
        const float32x4_t t2 = vfmaq_f32(vfmaq_f32(vmulq_f32(BM(2, 0, c), tx), BM(2, 1, c), ty), BM(2, 2, c), tz);
        const float32x4_t t3 = vfmaq_f32(vfmaq_f32(vmulq_f32(BM(3, 0, c), tx), BM(3, 1, c), ty), BM(3, 2, c), tz);
        const float32x4_t T = vfmaq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(t0, w0), t1, w1), t2, w2), t3, w3);
        tb[c] = vandq_u32(vcvtq_u32_f32(vmulq_f32(vaddq_f32(T, one), k1275)), ff);
    }
    const uint32x4_t tbw = vandq_u32(vcvtq_u32_f32(vmulq_f32(vaddq_f32(tw, one), k1275)), ff);
    o->TW = vorrq_u32(vorrq_u32(vshlq_n_u32(tbw, 24), vshlq_n_u32(tb[2], 16)),
                      vorrq_u32(vshlq_n_u32(tb[1], 8), tb[0]));
#undef BM
    return 1;
}

static u128 h_dec(u128 b) {
    const u128 Yc = V(vdupq_n_u32(K_Y)), c255 = V(vdupq_n_u32(0x437F0000u)), one = V(vdupq_n_u32(0x3F800000u));
    const u128 f = spu_cuflt(b, 155);
    const u128 t = spu_fm(f, Yc);
    const u128 r = spu_fnms(t, c255, f);
    const u128 q = spu_fma(r, Yc, t);
    const u128 d = spu_fa(q, q);
    return spu_fs(d, one);
}

static __attribute__((noinline, cold)) void slow_pair4(const grp4_in* g, grp4_out* o) {
    const u128 X = V(g->X), Y = V(g->Y), Z = V(g->Z);
    const u128 one = V(vdupq_n_u32(0x3F800000u));
    const u128 w0 = V(g->W0), w1 = V(g->W1), w2 = V(g->W2), w3 = V(g->W3);
    u128 M[4][4][3];
    for (int b = 0; b < 4; b++)
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 3; c++) M[b][r][c] = V(g->M[b][r][c]);
    for (int c = 0; c < 3; c++) {
        const u128 p0 = spu_fa(spu_fma(M[0][2][c], Z, spu_fm(M[0][0][c], X)), spu_fma(M[0][1][c], Y, M[0][3][c]));
        const u128 p1 = spu_fa(spu_fma(M[1][2][c], Z, spu_fm(M[1][0][c], X)), spu_fma(M[1][1][c], Y, M[1][3][c]));
        const u128 p2 = spu_fa(spu_fma(M[2][2][c], Z, spu_fm(M[2][0][c], X)), spu_fma(M[2][1][c], Y, M[2][3][c]));
        const u128 p3 = spu_fa(spu_fma(M[3][2][c], Z, spu_fm(M[3][0][c], X)), spu_fma(M[3][1][c], Y, M[3][3][c]));
        o->P[c] = W4(spu_fma(p3, w3, spu_fma(p2, w2, spu_fma(p1, w1, spu_fm(p0, w0)))));
    }
    const uint32x4_t ff = vdupq_n_u32(0xFFu);
    const u128 nx = h_dec(V(vandq_u32(g->NRM, ff)));
    const u128 ny = h_dec(V(vandq_u32(vshrq_n_u32(g->NRM, 8), ff)));
    const u128 nz = h_dec(V(vandq_u32(vshrq_n_u32(g->NRM, 16), ff)));
    u128 N[3];
    for (int c = 0; c < 3; c++) {
        const u128 n0 = spu_fma(M[0][2][c], nz, spu_fma(M[0][1][c], ny, spu_fm(M[0][0][c], nx)));
        const u128 n1 = spu_fma(M[1][2][c], nz, spu_fma(M[1][1][c], ny, spu_fm(M[1][0][c], nx)));
        const u128 n2 = spu_fma(M[2][2][c], nz, spu_fma(M[2][1][c], ny, spu_fm(M[2][0][c], nx)));
        const u128 n3 = spu_fma(M[3][2][c], nz, spu_fma(M[3][1][c], ny, spu_fm(M[3][0][c], nx)));
        N[c] = spu_fma(n3, w3, spu_fma(n2, w2, spu_fma(n1, w1, spu_fm(n0, w0))));
    }
    const u128 s = spu_fma(N[2], N[2], spu_fma(N[0], N[0], spu_fm(N[1], N[1])));
    const u128 yv = spu_fi(s, spu_frsqest(s));
    const u128 q = spu_fm(yv, s);
    const u128 a = spu_fnms(yv, q, V(vdupq_n_u32(0x3F800001u)));
    const u128 h = spu_fm(q, V(vdupq_n_u32(0x3F000000u)));
    const u128 L = spu_fma(a, h, q);
    const u128 e = spu_fi(L, spu_frest(L));
    const u128 e1 = spu_fm(one, e);
    const u128 b = spu_fnms(e1, L, one);
    const u128 inv = spu_fma(b, e, e1);
    const u128 c1023 = V(vdupq_n_u32(0x447FC000u)), c511 = V(vdupq_n_u32(0x43FF8000u));
    o->NW = pack3(W4(spu_cflts(spu_fm(spu_fm(N[0], inv), c1023), 173)),
                  W4(spu_cflts(spu_fm(spu_fm(N[1], inv), c1023), 173)),
                  W4(spu_cflts(spu_fm(spu_fm(N[2], inv), c511), 173)));
    const u128 tx = h_dec(V(vandq_u32(g->TAN, ff)));
    const u128 ty = h_dec(V(vandq_u32(vshrq_n_u32(g->TAN, 8), ff)));
    const u128 tz = h_dec(V(vandq_u32(vshrq_n_u32(g->TAN, 16), ff)));
    const u128 tw = h_dec(V(vshrq_n_u32(g->TAN, 24)));
    const u128 k1275 = V(vdupq_n_u32(0x42FF0000u));
    uint32x4_t tb[3];
    for (int c = 0; c < 3; c++) {
        const u128 t0 = spu_fma(M[0][2][c], tz, spu_fma(M[0][1][c], ty, spu_fm(M[0][0][c], tx)));
        const u128 t1 = spu_fma(M[1][2][c], tz, spu_fma(M[1][1][c], ty, spu_fm(M[1][0][c], tx)));
        const u128 t2 = spu_fma(M[2][2][c], tz, spu_fma(M[2][1][c], ty, spu_fm(M[2][0][c], tx)));
        const u128 t3 = spu_fma(M[3][2][c], tz, spu_fma(M[3][1][c], ty, spu_fm(M[3][0][c], tx)));
        const u128 T = spu_fma(t3, w3, spu_fma(t2, w2, spu_fma(t1, w1, spu_fm(t0, w0))));
        tb[c] = vandq_u32(W4(spu_cfltu(spu_fm(spu_fa(T, one), k1275), 173)), ff);
    }
    const uint32x4_t tbw = vandq_u32(W4(spu_cfltu(spu_fm(spu_fa(tw, one), k1275), 173)), ff);
    o->TW = vorrq_u32(vorrq_u32(vshlq_n_u32(tbw, 24), vshlq_n_u32(tb[2], 16)),
                      vorrq_u32(vshlq_n_u32(tb[1], 8), tb[0]));
}

static inline void store_pair4(uint8_t* ls, uint32_t out, const grp4_out* o, uint32x4_t W, int both) {
    uint32x4_t A0, A1, A2, A3;
    tr4(o->P[0], o->P[1], o->P[2], o->NW, &A0, &A1, &A2, &A3);
    const uint32x4_t B01 = vzip1q_u32(o->TW, W);
    st_be(ls, out + 0,  A0);
    st_be(ls, out + 16, vcombine_u32(vget_low_u32(B01), vget_low_u32(A1)));
    st_be(ls, out + 32, vcombine_u32(vget_high_u32(A1), vget_high_u32(B01)));
    if (both) {
        const uint32x4_t B23 = vzip2q_u32(o->TW, W);
        st_be(ls, out + 48, A2);
        st_be(ls, out + 64, vcombine_u32(vget_low_u32(B23), vget_low_u32(A3)));
        st_be(ls, out + 80, vcombine_u32(vget_high_u32(A3), vget_high_u32(B23)));
    }
}

static inline int overlaps(uint32_t a, uint32_t alen, uint32_t b, uint32_t blen) {
    return a < b + blen && b < a + alen;
}

int afro_native_skin4_8b2b(spu_context* ctx)
{
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;
    if (ctx->int_enable) return 0;

    const uint32_t sp = ctx->gpr[1]._u32[0];
    const uint32_t buf = ctx->gpr[3]._u32[0];
    const uint32_t n = ctx->gpr[4]._u32[0] & 0xFFFFu;
    const uint32_t bones = ctx->gpr[5]._u32[0];
    if ((sp & 15u) || (buf & 15u) || (bones & 15u)) return 0;
    if (sp < 0x320u || sp > SPU_LS_SIZE) return 0;
    const uint32_t frame = sp - 0x320u;
    if (n == 0u) {
        ctx->gpr[3] = spu_mpyui(ctx->gpr[4], 48);
        ctx->pc = ctx->gpr[0]._u32[0];
        if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
        return 1;
    }
    if (buf >= SPU_LS_SIZE || (uint64_t)buf + 80ull * n > SPU_LS_SIZE) return 0;
    if (overlaps(buf, 80u * n, frame, 0x320u)) return 0;

    uint8_t* const ls = ctx->ls;
    {
        const uint32_t bend = buf + 80u * n;
        uint32x4_t mx = vdupq_n_u32(0);
        const uint32x4_t m10 = vdupq_n_u32(0x3FFu);
        for (uint32_t k = 0; k < n; k++) {
            mx = vmaxq_u32(mx, vandq_u32(ld_be(ls, buf + 80u * k + 32u), m10));
            mx = vmaxq_u32(mx, vandq_u32(ld_be(ls, buf + 80u * k + 48u), m10));
        }
        const uint32_t b0 = bones & LSM, end = b0 + (vmaxvq_u32(mx) << 6) + 64u;
        if (!(end <= SPU_LS_SIZE && (end <= frame || b0 >= sp) && (end <= buf || b0 >= bend))) return 0;
    }

    uint32_t k = 0;
    for (; k + 1 < n; k += 2) {
        grp4_in g; grp4_out o;
        load_pair4(ls, buf + 80u * k, buf + 80u * (k + 1), bones, &g);
        if (afro_native_skin4_force_slow || !fast_pair4(&g, &o)) {
            slow_pair4(&g, &o);
            __atomic_fetch_add(&afro_native_skin4_slow_groups, 2ull, __ATOMIC_RELAXED);
        }
        store_pair4(ls, buf + 48u * k, &o, g.W, 1);
    }
    if (k < n) {
        grp4_in g; grp4_out o;
        load_pair4(ls, buf + 80u * k, buf + 80u * k, bones, &g);
        if (afro_native_skin4_force_slow || !fast_pair4(&g, &o)) {
            slow_pair4(&g, &o);
            __atomic_fetch_add(&afro_native_skin4_slow_groups, 1ull, __ATOMIC_RELAXED);
        }
        store_pair4(ls, buf + 48u * k, &o, g.W, 0);
    }

    ctx->gpr[3] = spu_mpyui(ctx->gpr[4], 48);
    ctx->pc = ctx->gpr[0]._u32[0];
    if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
    return 1;
}
