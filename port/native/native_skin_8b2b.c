/* Native replacement for the skinning SPURS job's vertex loop,
 * job_8B2B4776E3A079D8_spu_func_00000380 (job binary at guest 0x0084C080).
 * See notes.md next to this file for what the function does.
 *
 * int afro_native_skin_8b2b(spu_context* ctx)
 *   1: the call is complete. The local store and every register are what
 *      func_00000380 leaves, ctx->pc is the return address and, at host depth
 *      0, ctx->tramp_fn is spu_indirect_branch (SPU_RET's effects): the caller
 *      returns at once.
 *   0: nothing was written (not the LS, not a register, not ctx); run the
 *      lifted function.
 *
 * Shape of the work: N groups (N = low halfword of r4), each a 112-byte input
 * record of four vertices at r3 + 112k, rewritten in place as a 96-byte output
 * record at r3 + 96k. Each vertex: one bone (a 4x4 float matrix at
 * r5 + 64*idx), its position transformed, its normal (3 bytes) decoded,
 * transformed, normalised and packed 11:11:10, its tangent (4 bytes) decoded,
 * transformed and packed to 4 bytes, one word passed through.
 *
 * How it stays exact:
 *  - The SPU code works on one vertex word at a time in lane 0 of each vector;
 *    here the four vertices of a group are the four lanes, and every lane goes
 *    through the same operations, in the same order, with the same operands as
 *    the SPU code (the dataflow was extracted from the lifted body
 *    symbolically, see notes.md).
 *  - Float operations are the host ones with FPCR in round-toward-zero +
 *    flush-to-zero (the mode the runtime enters around SPU code; checked on
 *    entry). Instead of a range check per result, a group's float inputs are
 *    bounded (|x| < 2^60, which also rules out exponent-255 / NaN / Inf
 *    patterns) and the squared normal length must be a normal number; under
 *    those bounds no result can overflow, and only the stored floats need
 *    -0 -> +0 (see fast_group). A group outside the bounds is recomputed with
 *    the toolkit's own spu_fm/spu_fa/... helpers (what the lifted code's
 *    second copy uses), so extended-range values, NaN/Inf patterns, huge or
 *    zero-length normals still give the lifted result.
 *  - Estimates (frest, frsqest, fi) and conversions are the SPU bit rules.
 *  - The last group is run by the lifted loop itself
 *    (job_8B2B4776E3A079D8_spu_func_000004E8, the loop head's own entry, then
 *    the epilogue func_00001358), so the registers the loop leaves behind
 *    (r2, r4..r79: the last group's temporaries, garbage lanes included) and
 *    the epilogue (r3 = 96*N, r80..r127 reloaded, SPU_RET) are the lifted
 *    code's own. The loop-carried registers it starts from (r94..r97 word 0,
 *    r105..r108 all four lanes) are computed natively from group N-2
 *    (loop_regs_fast/_slow), r90/r116 and the invariants set like the
 *    prologue sets them.
 *
 * Gives up (0) when: FPCR is not RZ+FZ(+DN); interrupts are enabled; N < 2
 * (nothing left for the native loop); r1 or r3 is not 16-byte aligned; the
 * frame [r1-0x380, r1) or the in/out buffer [r3, r3+112N) wraps the local
 * store; the buffer overlaps the frame; any bone matrix row of any group
 * falls inside the frame or inside the in/out buffer (the buffer is rewritten
 * in place; the read order would in fact match, see notes.md, but such a
 * layout is not worth relying on).
 *
 * Plain C + arm_neon.h; needs the toolkit headers spu_context.h and
 * spu_helpers.h (for the exact cold path) on the include path, like the lifted
 * sources. Compile with clang -O2/-O3 for aarch64. */
#include "spu_context.h"
#include "spu_helpers.h"
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

#pragma clang fp contract(off)

void job_8B2B4776E3A079D8_spu_func_000004E8(spu_context* ctx);
void job_8B2B4776E3A079D8_spu_func_00001358(spu_context* ctx);

/* test hook: 1 = every group through the exact (helper) path */
int afro_native_skin_force_slow = 0;
/* groups that took the exact path (relaxed atomic; for the harness / logs) */
unsigned long long afro_native_skin_slow_groups = 0;

#define LSM 0x3FFF0u

static inline uint32x4_t ld_be(const uint8_t* ls, uint32_t a) {
    return vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(ls + (a & LSM))));
}
static inline void st_be(uint8_t* ls, uint32_t a, uint32x4_t v) {
    vst1q_u8(ls + (a & LSM), vrev32q_u8(vreinterpretq_u8_u32(v)));
}
static inline uint32x4_t U(float32x4_t f) { return vreinterpretq_u32_f32(f); }
static inline float32x4_t Fv(uint32x4_t u) { return vreinterpretq_f32_u32(u); }

/* ---- SPU estimate / interpolate bit rules, four lanes ---- */

/* frest / frsqest fraction tables (the SPU's, as in the toolkit's
 * spu_frest_fraction_lut / spu_frsqest_fraction_lut), split by byte (byte 0 =
 * low) for TBL lookups */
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
/* idx < 32 (frest) or < 64 (frsqest) in each word: byte 0 of each word
 * indexes the byte tables, bytes 1..3 are 0xFF (out of range: TBL gives 0) */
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
/* fi(a, b): b the estimate, a the operand */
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

/* ---- checked float ops (the spu_*_d forms): result with zero made +0, ok
 * cleared in any lane whose magnitude is not below FLT_MAX (Inf, NaN, the
 * round-toward-zero overflow). x + (+0) is x except that -0 becomes +0 in RZ;
 * FZ already made every tiny result a zero. ---- */
#define FMAXV vdupq_n_f32(0x1.fffffep127f)
static inline float32x4_t chk(float32x4_t r, uint32x4_t* ok) {
    *ok = vandq_u32(*ok, vcaltq_f32(r, FMAXV));
    return vaddq_f32(r, vdupq_n_f32(0.0f));
}
#define FM(a, b)      chk(vmulq_f32((a), (b)), ok)
#define FA(a, b)      chk(vaddq_f32((a), (b)), ok)
#define FMA(a, b, c)  chk(vfmaq_f32((c), (a), (b)), ok)       /* a*b + c */
#define FNMS(a, b, c) chk(vfmsq_f32((c), (a), (b)), ok)       /* c - a*b */

/* 2*(b/255) - 1 the SPU way (cuflt, then q = b*Y refined by one Newton step
 * against 255, doubled, minus 1). Only bytes go in: every step is a normal
 * number far from FLT_MAX or an exact +0 (a nonzero f - t*255 is at least
 * 2^-40), so there is nothing to check or flush (check_skin.c compares all
 * 256 bytes with the exact helpers, afro_native_skin_dec_test). */
#define K_Y 0x3B808380u          /* fi(255, frest(255)) */
static inline float32x4_t dec_byte(uint32x4_t b) {
    const float32x4_t Y = Fv(vdupq_n_u32(K_Y)), c255 = vdupq_n_f32(255.0f), one = vdupq_n_f32(1.0f);
    const float32x4_t f = vcvtq_f32_u32(b);             /* +0 or a positive integer */
    const float32x4_t t = vmulq_f32(f, Y);              /* >= +0 */
    const float32x4_t r = vfmsq_f32(f, t, c255);        /* f - t*255: an exact zero is +0 in RZ */
    const float32x4_t q = vfmaq_f32(t, r, Y);           /* >= +0 */
    const float32x4_t d = vaddq_f32(q, q);
    return vsubq_f32(d, one);                           /* d - 1: an exact zero is +0 in RZ */
}

/* 4x4 transpose of rows a,b,c,d (as u32 vectors) */
static inline void tr4(uint32x4_t a, uint32x4_t b, uint32x4_t c, uint32x4_t d,
                       uint32x4_t* c0, uint32x4_t* c1, uint32x4_t* c2, uint32x4_t* c3) {
    const uint32x4_t ab0 = vtrn1q_u32(a, b), ab1 = vtrn2q_u32(a, b);
    const uint32x4_t cd0 = vtrn1q_u32(c, d), cd1 = vtrn2q_u32(c, d);
    *c0 = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(ab0), vreinterpretq_u64_u32(cd0)));
    *c1 = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(ab1), vreinterpretq_u64_u32(cd1)));
    *c2 = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(ab0), vreinterpretq_u64_u32(cd0)));
    *c3 = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(ab1), vreinterpretq_u64_u32(cd1)));
}

/* The inputs of one group, SoA (lane j = vertex j). */
typedef struct {
    uint32x4_t X, Y, Z, W;          /* position words 0..3 */
    uint32x4_t NRM, TAN;            /* packed normal / tangent bytes */
    uint32x4_t M[4][4];             /* M[row][col] of each vertex's bone (col 3: see loop_regs) */
} grp_in;

static inline void load_group(const uint8_t* ls, uint32_t in, uint32_t bones, grp_in* g) {
    const uint32x4_t p0 = ld_be(ls, in), p1 = ld_be(ls, in + 16), p2 = ld_be(ls, in + 32), p3 = ld_be(ls, in + 48);
    tr4(p0, p1, p2, p3, &g->X, &g->Y, &g->Z, &g->W);
    const uint32x4_t idx = vandq_u32(ld_be(ls, in + 64), vdupq_n_u32(0xFFFF));
    g->NRM = ld_be(ls, in + 80);
    g->TAN = ld_be(ls, in + 96);
    const uint32x4_t mb = vaddq_u32(vdupq_n_u32(bones), vshlq_n_u32(idx, 6));
    const uint32_t m0 = vgetq_lane_u32(mb, 0), m1 = vgetq_lane_u32(mb, 1);
    const uint32_t m2 = vgetq_lane_u32(mb, 2), m3 = vgetq_lane_u32(mb, 3);
    for (int r = 0; r < 4; r++) {
        tr4(ld_be(ls, m0 + 16 * r), ld_be(ls, m1 + 16 * r), ld_be(ls, m2 + 16 * r), ld_be(ls, m3 + 16 * r),
            &g->M[r][0], &g->M[r][1], &g->M[r][2], &g->M[r][3]);
    }
}

typedef struct { uint32x4_t P[3], NW, TW; } grp_out;

/* the 11:11:10 normal word */
static inline uint32x4_t pack3(uint32x4_t cx, uint32x4_t cy, uint32x4_t cz) {
    const uint32x4_t m11 = vdupq_n_u32(0x7FF);
    return vorrq_u32(vorrq_u32(vandq_u32(cx, m11), vshlq_n_u32(vandq_u32(cy, m11), 11)), vshlq_n_u32(cz, 22));
}


/* Fast path. Instead of a range check on every result, the inputs are bounded:
 * every float a group reads (positions x, y, z and the bone rows' columns
 * 0..2) has magnitude below 2^60 (no exponent-255 pattern, no NaN/Inf to the
 * host), and the decoded bytes are within [-1, 1]. Then no result can reach
 * FLT_MAX: the position and the transforms are sums of at most three
 * products below 2^120, s < 27 * 2^120 < 2^125, and once s is a normal number
 * (checked: s >= 2^-126) the square-root and reciprocal steps stay within
 * [2^-64, 2^64]. A denormal operand reads as zero on both sides (FZ), a tiny
 * result is zero on both sides; only the sign of such zeros can differ (the
 * SPU makes every zero +0), and a zero's sign changes nothing here except a
 * zero's sign: s and L are positive, the conversions ignore it, x + 1 does
 * not care. So the stored floats (the position) are made +0-clean
 * (x + (+0) in RZ) and nothing else needs it. Returns 0 when a bound fails
 * (out undefined then). */
#define BIG 0x5D800000u           /* 2^60 */
static inline int fast_group(const grp_in* g, grp_out* o) {
    const uint32x4_t abs = vdupq_n_u32(0x7FFFFFFFu);
    uint32x4_t mx = vmaxq_u32(vmaxq_u32(vandq_u32(g->X, abs), vandq_u32(g->Y, abs)), vandq_u32(g->Z, abs));
    for (int r = 0; r < 4; r++)
        mx = vmaxq_u32(mx, vmaxq_u32(vmaxq_u32(vandq_u32(g->M[r][0], abs), vandq_u32(g->M[r][1], abs)),
                                     vandq_u32(g->M[r][2], abs)));
    if (vmaxvq_u32(mx) >= BIG) return 0;
    const float32x4_t X = Fv(g->X), Y = Fv(g->Y), Z = Fv(g->Z), zero = vdupq_n_f32(0.0f);
#define MM(r, c) Fv(g->M[r][c])
    /* position: (M0c*x + M2c*z) + (M1c*y + M3c) */
    for (int c = 0; c < 3; c++) {
        const float32x4_t a = vfmaq_f32(vmulq_f32(MM(0, c), X), MM(2, c), Z);
        const float32x4_t b = vfmaq_f32(MM(3, c), MM(1, c), Y);
        o->P[c] = U(vaddq_f32(vaddq_f32(a, b), zero));
    }
    /* normal */
    const uint32x4_t ff = vdupq_n_u32(0xFF);
    const float32x4_t nx = dec_byte(vandq_u32(g->NRM, ff));
    const float32x4_t ny = dec_byte(vandq_u32(vshrq_n_u32(g->NRM, 8), ff));
    const float32x4_t nz = dec_byte(vandq_u32(vshrq_n_u32(g->NRM, 16), ff));
    float32x4_t N[3];
    for (int c = 0; c < 3; c++) N[c] = vfmaq_f32(vfmaq_f32(vmulq_f32(MM(0, c), nx), MM(1, c), ny), MM(2, c), nz);
    const float32x4_t s = vfmaq_f32(vfmaq_f32(vmulq_f32(N[1], N[1]), N[0], N[0]), N[2], N[2]);
    if (vminvq_u32(U(s)) < 0x00800000u) return 0;       /* s is +0 or positive: one unsigned compare */
    const float32x4_t yv = Fv(n_fi(U(s), n_frsqest(U(s))));
    const float32x4_t q = vmulq_f32(yv, s);
    const float32x4_t a = vfmsq_f32(Fv(vdupq_n_u32(0x3F800001u)), yv, q);
    const float32x4_t h = vmulq_f32(q, vdupq_n_f32(0.5f));
    const float32x4_t L = vfmaq_f32(q, a, h);
    const float32x4_t e = Fv(n_fi(U(L), n_frest(U(L))));
    const float32x4_t e1 = vmulq_f32(vdupq_n_f32(1.0f), e);
    const float32x4_t b = vfmsq_f32(vdupq_n_f32(1.0f), e1, L);
    const float32x4_t inv = vfmaq_f32(e1, b, e);
    o->NW = pack3(vreinterpretq_u32_s32(vcvtq_s32_f32(vmulq_f32(vmulq_f32(N[0], inv), vdupq_n_f32(1023.0f)))),
                  vreinterpretq_u32_s32(vcvtq_s32_f32(vmulq_f32(vmulq_f32(N[1], inv), vdupq_n_f32(1023.0f)))),
                  vreinterpretq_u32_s32(vcvtq_s32_f32(vmulq_f32(vmulq_f32(N[2], inv), vdupq_n_f32(511.0f)))));
    /* tangent */
    const float32x4_t tx = dec_byte(vandq_u32(g->TAN, ff));
    const float32x4_t ty = dec_byte(vandq_u32(vshrq_n_u32(g->TAN, 8), ff));
    const float32x4_t tz = dec_byte(vandq_u32(vshrq_n_u32(g->TAN, 16), ff));
    const float32x4_t tw = dec_byte(vshrq_n_u32(g->TAN, 24));
    const float32x4_t one = vdupq_n_f32(1.0f), k1275 = vdupq_n_f32(127.5f);
    uint32x4_t tb[3];
    for (int c = 0; c < 3; c++) {
        const float32x4_t T = vfmaq_f32(vfmaq_f32(vmulq_f32(MM(0, c), tx), MM(1, c), ty), MM(2, c), tz);
        tb[c] = vandq_u32(vcvtq_u32_f32(vmulq_f32(vaddq_f32(T, one), k1275)), ff);
    }
    const uint32x4_t tbw = vandq_u32(vcvtq_u32_f32(vmulq_f32(vaddq_f32(tw, one), k1275)), ff);
    o->TW = vorrq_u32(vorrq_u32(vshlq_n_u32(tbw, 24), vshlq_n_u32(tb[2], 16)),
                      vorrq_u32(vshlq_n_u32(tb[1], 8), tb[0]));
#undef MM
    return 1;
}

/* Exact path: the same dataflow through the toolkit's SPU float helpers. */
static inline u128 V(uint32x4_t v) { u128 r; vst1q_u32(r._u32, v); return r; }
static inline uint32x4_t W4(u128 v) { return vld1q_u32(v._u32); }
static u128 h_dec(u128 b) {
    const u128 Yc = V(vdupq_n_u32(K_Y)), c255 = V(vdupq_n_u32(0x437F0000u)), one = V(vdupq_n_u32(0x3F800000u));
    const u128 f = spu_cuflt(b, 155);
    const u128 t = spu_fm(f, Yc);
    const u128 r = spu_fnms(t, c255, f);
    const u128 q = spu_fma(r, Yc, t);
    const u128 d = spu_fa(q, q);
    return spu_fs(d, one);
}
static __attribute__((noinline, cold)) void slow_group(const grp_in* g, grp_out* o) {
    const u128 X = V(g->X), Y = V(g->Y), Z = V(g->Z);
    u128 M[4][3];
    for (int r = 0; r < 4; r++) for (int c = 0; c < 3; c++) M[r][c] = V(g->M[r][c]);
    for (int c = 0; c < 3; c++) {
        const u128 a = spu_fma(M[2][c], Z, spu_fm(M[0][c], X));
        const u128 b = spu_fma(M[1][c], Y, M[3][c]);
        o->P[c] = W4(spu_fa(a, b));
    }
    const uint32x4_t ff = vdupq_n_u32(0xFF);
    const u128 nx = h_dec(V(vandq_u32(g->NRM, ff)));
    const u128 ny = h_dec(V(vandq_u32(vshrq_n_u32(g->NRM, 8), ff)));
    const u128 nz = h_dec(V(vandq_u32(vshrq_n_u32(g->NRM, 16), ff)));
    u128 N[3];
    for (int c = 0; c < 3; c++) N[c] = spu_fma(M[2][c], nz, spu_fma(M[1][c], ny, spu_fm(M[0][c], nx)));
    const u128 s = spu_fma(N[2], N[2], spu_fma(N[0], N[0], spu_fm(N[1], N[1])));
    const u128 yv = spu_fi(s, spu_frsqest(s));
    const u128 q = spu_fm(yv, s);
    const u128 a = spu_fnms(yv, q, V(vdupq_n_u32(0x3F800001u)));
    const u128 h = spu_fm(q, V(vdupq_n_u32(0x3F000000u)));
    const u128 L = spu_fma(a, h, q);
    const u128 e = spu_fi(L, spu_frest(L));
    const u128 one = V(vdupq_n_u32(0x3F800000u));
    const u128 e1 = spu_fm(one, e);
    const u128 b = spu_fnms(e1, L, one);
    const u128 inv = spu_fma(b, e, e1);
    const u128 c1023 = V(vdupq_n_u32(0x447FC000u)), c511 = V(vdupq_n_u32(0x43FF8000u));
    const uint32x4_t cx = W4(spu_cflts(spu_fm(spu_fm(N[0], inv), c1023), 173));
    const uint32x4_t cy = W4(spu_cflts(spu_fm(spu_fm(N[1], inv), c1023), 173));
    const uint32x4_t cz = W4(spu_cflts(spu_fm(spu_fm(N[2], inv), c511), 173));
    const uint32x4_t m11 = vdupq_n_u32(0x7FF);
    o->NW = vorrq_u32(vorrq_u32(vandq_u32(cx, m11), vshlq_n_u32(vandq_u32(cy, m11), 11)), vshlq_n_u32(cz, 22));
    const u128 tx = h_dec(V(vandq_u32(g->TAN, ff)));
    const u128 ty = h_dec(V(vandq_u32(vshrq_n_u32(g->TAN, 8), ff)));
    const u128 tz = h_dec(V(vandq_u32(vshrq_n_u32(g->TAN, 16), ff)));
    const u128 tw = h_dec(V(vshrq_n_u32(g->TAN, 24)));
    const u128 k1275 = V(vdupq_n_u32(0x42FF0000u));
    uint32x4_t tb[3];
    for (int c = 0; c < 3; c++) {
        const u128 T = spu_fma(M[2][c], tz, spu_fma(M[1][c], ty, spu_fm(M[0][c], tx)));
        tb[c] = vandq_u32(W4(spu_cfltu(spu_fm(spu_fa(T, one), k1275), 173)), ff);
    }
    const uint32x4_t tbw = vandq_u32(W4(spu_cfltu(spu_fm(spu_fa(tw, one), k1275), 173)), ff);
    o->TW = vorrq_u32(vorrq_u32(vshlq_n_u32(tbw, 24), vshlq_n_u32(tb[2], 16)),
                      vorrq_u32(vshlq_n_u32(tb[1], 8), tb[0]));
}

static __attribute__((noinline, cold)) void loop_regs_slow(const grp_in* g, uint32x4_t P[4]) {
    const uint32x4_t ff = vdupq_n_u32(0xFF);
    const u128 nx = h_dec(V(vandq_u32(g->NRM, ff)));
    const u128 ny = h_dec(V(vandq_u32(vshrq_n_u32(g->NRM, 8), ff)));
    const u128 nz = h_dec(V(vandq_u32(vshrq_n_u32(g->NRM, 16), ff)));
    u128 N[4];
    for (int c = 0; c < 4; c++)
        N[c] = spu_fma(V(g->M[2][c]), nz, spu_fma(V(g->M[1][c]), ny, spu_fm(V(g->M[0][c]), nx)));
    const u128 one = V(vdupq_n_u32(0x3F800000u));
    for (int i = 0; i < 4; i++) {
        const u128 A = N[i], B = N[(i + 1) & 3], C = N[(i + 2) & 3];
        const u128 s = spu_fma(C, C, spu_fma(A, A, spu_fm(B, B)));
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
        P[i] = pack3(W4(spu_cflts(spu_fm(spu_fm(A, inv), c1023), 173)),
                     W4(spu_cflts(spu_fm(spu_fm(B, inv), c1023), 173)),
                     W4(spu_cflts(spu_fm(spu_fm(C, inv), c511), 173)));
    }
}

/* Output record of a group: per vertex j the words x y z nrm tan w. */
static inline void store_group(uint8_t* ls, uint32_t out, const grp_out* o, uint32x4_t W) {
    uint32x4_t A0, A1, A2, A3;
    tr4(o->P[0], o->P[1], o->P[2], o->NW, &A0, &A1, &A2, &A3);       /* Aj = x y z n of vertex j */
    const uint32x4_t B01 = vzip1q_u32(o->TW, W);                     /* t0 w0 t1 w1 */
    const uint32x4_t B23 = vzip2q_u32(o->TW, W);                     /* t2 w2 t3 w3 */
#define LO(v) vget_low_u32(v)
#define HI(v) vget_high_u32(v)
    st_be(ls, out + 0, A0);
    st_be(ls, out + 16, vcombine_u32(LO(B01), LO(A1)));
    st_be(ls, out + 32, vcombine_u32(HI(A1), HI(B01)));
    st_be(ls, out + 48, A2);
    st_be(ls, out + 64, vcombine_u32(LO(B23), LO(A3)));
    st_be(ls, out + 80, vcombine_u32(HI(A3), HI(B23)));
#undef LO
#undef HI
}

/* The loop-carried registers a group leaves for the next one.
 *
 * r94..r97: word 0 is vertex j's tangent word (built byte by byte, so the next
 * group's intermediate registers r25, r32, ... hold bytes of it), words 1..3
 * are never written (entry values).
 * r105..r108: vertex j's normal, packed by three selb. The SPU code transforms
 * the normal as one vector, N = (col 0, col 1, col 2, col 3) of M times
 * (nx, ny, nz), and normalises and packs all four rotations of it: lane i of
 * r105+j is pack(N[i], N[i+1], N[i+2]) of vertex j (indices mod 4), lane 0
 * being the stored normal. The three other lanes use the bone's column 3, so
 * they are computed here from the same inputs, same operations, same order.
 * Only needed for the group before the one the lifted loop finishes. */
static int loop_regs_fast(const grp_in* g, uint32x4_t P[4]) {
    uint32x4_t okv = vdupq_n_u32(0xFFFFFFFFu), *ok = &okv;
    const uint32x4_t ff = vdupq_n_u32(0xFF);
    const float32x4_t nx = dec_byte(vandq_u32(g->NRM, ff));
    const float32x4_t ny = dec_byte(vandq_u32(vshrq_n_u32(g->NRM, 8), ff));
    const float32x4_t nz = dec_byte(vandq_u32(vshrq_n_u32(g->NRM, 16), ff));
    float32x4_t N[4];
    for (int c = 0; c < 4; c++)
        N[c] = FMA(Fv(g->M[2][c]), nz, FMA(Fv(g->M[1][c]), ny, FM(Fv(g->M[0][c]), nx)));
    for (int i = 0; i < 4; i++) {
        const float32x4_t A = N[i], B = N[(i + 1) & 3], C = N[(i + 2) & 3];
        const float32x4_t s = FMA(C, C, FMA(A, A, FM(B, B)));
        const float32x4_t yv = Fv(n_fi(U(s), n_frsqest(U(s))));
        const float32x4_t q = FM(yv, s);
        const float32x4_t a = FNMS(yv, q, Fv(vdupq_n_u32(0x3F800001u)));
        const float32x4_t h = FM(q, vdupq_n_f32(0.5f));
        const float32x4_t L = FMA(a, h, q);
        const float32x4_t e = Fv(n_fi(U(L), n_frest(U(L))));
        const float32x4_t e1 = FM(vdupq_n_f32(1.0f), e);
        const float32x4_t b = FNMS(e1, L, vdupq_n_f32(1.0f));
        const float32x4_t inv = FMA(b, e, e1);
        P[i] = pack3(vreinterpretq_u32_s32(vcvtq_s32_f32(FM(FM(A, inv), vdupq_n_f32(1023.0f)))),
                     vreinterpretq_u32_s32(vcvtq_s32_f32(FM(FM(B, inv), vdupq_n_f32(1023.0f)))),
                     vreinterpretq_u32_s32(vcvtq_s32_f32(FM(FM(C, inv), vdupq_n_f32(511.0f)))));
    }
    return vminvq_u32(okv) == 0xFFFFFFFFu;
}
/* the prologue's register saves, (offset from the entry r1, register) */
static const struct { int16_t off; uint8_t reg; } k_saves[] = {
    {-0x150, 100}, {-0x160, 101}, {-0x130, 98}, {-0x170, 102}, {-0x1F0, 110}, {-0x2F0, 127}, {-0x10, 80},
    {-0x20, 81}, {-0x30, 82}, {-0x40, 83}, {-0x50, 84}, {-0x60, 85}, {-0x70, 86}, {-0x80, 87}, {-0x90, 88},
    {-0xA0, 89}, {-0xB0, 90}, {-0xC0, 91}, {-0xD0, 92}, {-0xE0, 93}, {-0xF0, 94}, {-0x100, 95}, {-0x110, 96},
    {-0x120, 97}, {-0x140, 99}, {-0x180, 103}, {-0x190, 104}, {-0x1A0, 105}, {-0x1B0, 106}, {-0x1C0, 107},
    {-0x1D0, 108}, {-0x1E0, 109}, {-0x200, 111}, {-0x210, 112}, {-0x220, 113}, {-0x230, 114}, {-0x240, 115},
    {-0x250, 116}, {-0x260, 117}, {-0x270, 118}, {-0x280, 119}, {-0x290, 120}, {-0x2A0, 121}, {-0x2B0, 122},
    {-0x2C0, 123}, {-0x2D0, 124}, {-0x2E0, 125}, {-0x380, 1} };

static inline int overlaps(uint32_t a, uint32_t alen, uint32_t b, uint32_t blen) {
    return a < b + blen && b < a + alen;
}

/* test hook for check_skin.c: the fast decode of byte b, bit pattern */
uint32_t afro_native_skin_dec_test(uint32_t b) { return vgetq_lane_u32(U(dec_byte(vdupq_n_u32(b))), 0); }

int afro_native_skin_8b2b(spu_context* ctx)
{
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;
    if (ctx->int_enable) return 0;

    const uint32_t sp = ctx->gpr[1]._u32[0];
    const uint32_t buf = ctx->gpr[3]._u32[0];
    const uint32_t n = ctx->gpr[4]._u32[0] & 0xFFFFu;
    const uint32_t bones = ctx->gpr[5]._u32[0];
    if (n < 2) return 0;
    if ((sp & 15u) || (buf & 15u)) return 0;
    if (sp < 0x380u || sp > SPU_LS_SIZE) return 0;
    const uint32_t frame = sp - 0x380u;
    if (buf >= SPU_LS_SIZE || (uint64_t)buf + 112ull * n > SPU_LS_SIZE) return 0;
    if (overlaps(buf, 112u * n, frame, 0x380u)) return 0;

    uint8_t* const ls = ctx->ls;
    /* every bone row every group reads, outside the frame and outside the
     * in/out buffer. Quick test on the largest index; the exact per-row test
     * only when that one is unsure. */
    {
        const uint32_t bend = buf + 112u * n;
        uint32x4_t mx = vdupq_n_u32(0);
        for (uint32_t k = 0; k < n; k++) mx = vmaxq_u32(mx, vandq_u32(ld_be(ls, buf + 112u * k + 64), vdupq_n_u32(0xFFFF)));
        const uint32_t b0 = bones & LSM, end = b0 + (vmaxvq_u32(mx) << 6) + 64u;
        if (!(end <= SPU_LS_SIZE && (end <= frame || b0 >= sp) && (end <= buf || b0 >= bend))) {
            for (uint32_t k = 0; k < n; k++) {
                const uint32_t in = buf + 112u * k;
                for (int j = 0; j < 4; j++) {
                    const uint8_t* p = ls + in + 64 + 4 * j;
                    const uint32_t idx = ((uint32_t)p[2] << 8) | p[3];
                    const uint32_t m = bones + (idx << 6);
                    for (int r = 0; r < 4; r++) {
                        const uint32_t ra = (m + 16u * r) & LSM;
                        if (ra < sp && frame < ra + 16u) return 0;
                        if (ra < bend && buf < ra + 16u) return 0;
                    }
                }
            }
        }
    }

    /* ---- committed: the prologue's saves ---- */
    for (unsigned i = 0; i < sizeof k_saves / sizeof k_saves[0]; i++)
        st_be(ls, sp + k_saves[i].off, vld1q_u32(ctx->gpr[k_saves[i].reg]._u32));

    /* ---- groups 0 .. n-2 ---- */
    uint32x4_t tw_last = vdupq_n_u32(0), P[4];
    for (uint32_t k = 0; k + 1 < n; k++) {
        grp_in g; grp_out o;
        load_group(ls, buf + 112u * k, bones, &g);
        if (afro_native_skin_force_slow || !fast_group(&g, &o)) {
            slow_group(&g, &o);
            __atomic_fetch_add(&afro_native_skin_slow_groups, 1ull, __ATOMIC_RELAXED);
        }
        if (k + 2 == n) {            /* the registers this group leaves for the last one */
            tw_last = o.TW;
            if (afro_native_skin_force_slow || !loop_regs_fast(&g, P)) loop_regs_slow(&g, P);
        }
        store_group(ls, buf + 96u * k, &o, g.W);
    }

    /* ---- the loop head's registers for k = n-1, then the lifted loop
     * entry runs the last group and the epilogue. Same statements as the
     * lifted prologue (r2, r100..r102 etc. as it computes them). ---- */
    u128* const R = ctx->gpr;
    const u128 r1e = R[1], r3e = R[3], r4e = R[4], r5e = R[5];
    R[2] = spu_il(-896);
    R[100] = spu_iohl(spu_ilhu(0x809), 0xA0B);
    R[101] = spu_iohl(spu_ilhu(0x405), 0x607);
    R[98] = spu_ori(r5e, 0);
    R[110] = spu_ori(r3e, 0);
    R[127] = spu_ori(r4e, 0);
    R[102] = spu_ila(0x10203);
    R[1] = spu_a(r1e, R[2]);
    R[118] = spu_cbd(R[1], 3);
    R[109] = spu_iohl(spu_ilhu(0x447F), 0xC000);
    R[119] = spu_cbd(R[1], 2);
    R[111] = spu_iohl(spu_ilhu(0x3F), 0xF800);
    R[120] = spu_cbd(R[1], 1);
    R[112] = spu_iohl(spu_ilhu(0x43FF), 0x8000);
    R[121] = spu_cbd(R[1], 0);
    R[114] = spu_ori(spu_ilhu(0x3F80), 1);
    R[125] = spu_ai(R[1], 32);
    R[124] = spu_ai(R[1], 64);
    R[123] = spu_ai(R[1], 80);
    R[122] = spu_ai(R[1], 96);
    R[104] = spu_ai(R[1], 48);
    R[103] = spu_ai(R[1], 128);
    R[117] = spu_ila(0xFFFF);
    R[92] = spu_ilhu(0x437F);
    R[91] = spu_ilhu(0x3F80);
    R[113] = spu_ilhu(0x3F00);
    R[99] = spu_il(2047);
    R[115] = spu_ilhu(0xFFC0);
    R[93] = spu_ilhu(0x42FF);
    /* r116: every halfword = n-1 (fsmbi(0), then ahi 1 per group);
     * r90: r3 + 96*(n-1) in each word (ai 96 per group) */
    {
        u128 c; for (int i = 0; i < 8; i++) c._u16[i] = (uint16_t)(n - 1u);
        R[116] = c;
        u128 o = spu_shlqbyi(r3e, 0);
        for (int i = 0; i < 4; i++) o._u32[i] += 96u * (n - 1u);
        R[90] = o;
    }
    /* r94..r97, r105..r108 as group n-2 leaves them (see loop_regs_fast):
     * word 0 of r94+j = vertex j's tangent word, words 1..3 untouched;
     * r105+j lane i = P[i] of vertex j. */
    {
        uint32_t tw[4]; vst1q_u32(tw, tw_last);
        for (int j = 0; j < 4; j++) R[94 + j]._u32[0] = tw[j];
    }
    {
        uint32x4_t r0, r1, r2, r3;
        tr4(P[0], P[1], P[2], P[3], &r0, &r1, &r2, &r3);
        vst1q_u32(R[105]._u32, r0); vst1q_u32(R[106]._u32, r1);
        vst1q_u32(R[107]._u32, r2); vst1q_u32(R[108]._u32, r3);
    }
    /* func_000004E8 leaves through SPU_DIRECT to the epilogue (func_00001358):
     * a tail call when the runtime's direct transfers are on, otherwise it
     * queues it in ctx->tramp_fn and returns. Lifted func_00000380 runs the
     * epilogue inline, so a queued one is run here, with tramp_fn as it was. */
    void (*const tramp0)(spu_context*) = ctx->tramp_fn;
    job_8B2B4776E3A079D8_spu_func_000004E8(ctx);
    if (ctx->tramp_fn == job_8B2B4776E3A079D8_spu_func_00001358) {
        ctx->tramp_fn = tramp0;
        job_8B2B4776E3A079D8_spu_func_00001358(ctx);
    }
    return 1;
}
