/* Native replacement for the FMOD SPU mixer's vector powf,
 * spu_0001_at_00849D80_spu_func_0000F088: r3 = powf4(r3, r4), four lanes.
 * See notes.md next to this file.
 *
 * int afro_native_powf4_0001(spu_context* ctx)
 *   1: the call is complete. r2..r79 hold exactly what the lifted function
 *      leaves in them (it writes all 78; r0, r1, r80..r127 and the local
 *      store are not touched by either), ctx->pc = r0 word 0 and, at host
 *      depth 0, ctx->tramp_fn = spu_indirect_branch (SPU_RET).
 *   0: nothing written: the FPCR is not the SPU mode (RZ + FZ, DN optional).
 *
 * Build option AFRO_NATIVE_POWF4_R3_ONLY (off by default): the fast path
 * writes r3 only and leaves r2, r4..r79 as they were (the caller never reads
 * them, see notes.md); about 1.7x faster again, the exact path unchanged.
 *
 * The lifted function is one straight-line run of ~110 SPU instructions
 * (no branch, no LS access, no call, no interrupt check) emitted twice by
 * the lifter: a fast copy of host float ops with a range check on every
 * float result (spu_*_d), and, if any lane of any result was out of range,
 * the exact copy (spu_fa/spu_fm/spu_fma/... helpers) from the entry values.
 * This file does the same:
 *  - fast_path(): the same float operations, in the same order, with the
 *    same operands (one NEON instruction each, then x + 0 for the -0 -> +0
 *    flush, see op_chk below) and a running-max range check. The integer ops are
 *    exact bit-for-bit equivalents of the helpers (frest from a TBL lookup
 *    of the SPU table, fi as the helper's arithmetic, fcgt/fceq on values
 *    the fast path can only hold as normal numbers or +0, where the SPU key
 *    compare and the host compare agree; the conversions likewise).
 *  - exact_path(): the lifted exact copy statement for statement (the same
 *    helper calls; text taken from the lifted body), used when the fast
 *    path's check fails in any lane: x = +-0 or a denormal (log2 of 0 is
 *    the 0xFFFFFFFF pattern), |y*log2|x|| beyond the polynomial's range,
 *    exponent-255 operands, ...
 *
 * Plain C + arm_neon.h; needs spu_context.h / spu_helpers.h. */
#include "spu_context.h"
#include "spu_helpers.h"
#include <arm_neon.h>
#include <stdint.h>

#pragma clang fp contract(off)

/* test hooks: force the exact path; count calls that took it */
int afro_native_powf4_force_exact = 0;
unsigned long long afro_native_powf4_exact_calls = 0;

typedef uint32x4_t V;
static inline float32x4_t F(V u) { return vreinterpretq_f32_u32(u); }
static inline V U(float32x4_t f) { return vreinterpretq_u32_f32(f); }
#define K(c) vdupq_n_u32((uint32_t)(c))

/* frest fraction table (spu_frest_fraction_lut), split by byte for TBL */
static const uint8_t k_frest_b0[32] = {
    0xE0, 0xA6, 0x72, 0x40, 0x12, 0xEA, 0xC4, 0xA0, 0x7E, 0x62, 0x44, 0x2A, 0x12, 0xFA, 0xE4, 0xD2,
    0xBE, 0xAC, 0x9A, 0x8E, 0x76, 0x76, 0x5A, 0x5A, 0x43, 0x43, 0x2D, 0x2D, 0x1A, 0x1A, 0x07, 0x07 };
static const uint8_t k_frest_b1[32] = {
    0xFB, 0x87, 0xEF, 0x8B, 0x8B, 0x3A, 0x92, 0x4A, 0xCA, 0x92, 0x0A, 0xD6, 0x2E, 0xFD, 0x15, 0xF1,
    0xA9, 0x85, 0xD5, 0xBD, 0x85, 0x85, 0xAD, 0xAD, 0x45, 0x45, 0x39, 0x39, 0x85, 0x85, 0x1D, 0x1D };
static const uint8_t k_frest_b2[32] = {
    0x7F, 0x7F, 0x70, 0x70, 0x63, 0x63, 0x57, 0x57, 0x4C, 0x4C, 0x43, 0x42, 0x3A, 0x39, 0x32, 0x31,
    0x2A, 0x2A, 0x23, 0x23, 0x1D, 0x1D, 0x17, 0x17, 0x12, 0x12, 0x0D, 0x0D, 0x08, 0x08, 0x04, 0x04 };
static inline V n_frest(V x) {
    const V exp = vandq_u32(vshrq_n_u32(x, 23), K(0xFF));
    /* idx in byte 0 of each word, bytes 1..3 out of range (TBL gives 0) */
    const uint8x16_t ix = vreinterpretq_u8_u32(vorrq_u32(vandq_u32(vshrq_n_u32(x, 18), K(0x1F)), K(0xFFFFFF00u)));
    const uint8x16x2_t t0 = { { vld1q_u8(k_frest_b0), vld1q_u8(k_frest_b0 + 16) } };
    const uint8x16x2_t t1 = { { vld1q_u8(k_frest_b1), vld1q_u8(k_frest_b1 + 16) } };
    const uint8x16x2_t t2 = { { vld1q_u8(k_frest_b2), vld1q_u8(k_frest_b2 + 16) } };
    const V frac = vorrq_u32(vorrq_u32(vreinterpretq_u32_u8(vqtbl2q_u8(t0, ix)), vshlq_n_u32(vreinterpretq_u32_u8(vqtbl2q_u8(t1, ix)), 8)),
                             vshlq_n_u32(vreinterpretq_u32_u8(vqtbl2q_u8(t2, ix)), 16));
    V rexp = vbicq_u32(vsubq_u32(K(253), exp), vcgtq_u32(exp, K(252)));
    rexp = vbslq_u32(vceqzq_u32(exp), K(255), rexp);
    return vorrq_u32(vorrq_u32(vandq_u32(x, K(0x80000000u)), vshlq_n_u32(rexp, 23)), frac);
}
/* fi(a, est): spu_fi's arithmetic */
static inline V n_fi(V a, V est) {
    const V exp = vandq_u32(vshrq_n_u32(est, 23), K(0xFF));
    const V u0 = vshlq_n_u32(vandq_u32(vshrq_n_u32(est, 10), K(0x1FFF)), 19);
    const V t = vmulq_u32(vandq_u32(est, K(0x3FF)), vandq_u32(a, K(0x7FFFF)));
    const V u = vsubq_u32(u0, t);
    const V brw = vcltq_u32(u0, t);
    const V frac = vbslq_u32(brw, vandq_u32(vshrq_n_u32(u, 8), K(0x7FFFFF)), vshrq_n_u32(u, 9));
    const V e2 = vaddq_u32(exp, brw);
    const V r = vorrq_u32(vorrq_u32(vandq_u32(est, K(0x80000000u)), vshlq_n_u32(e2, 23)), frac);
    return vbicq_u32(r, vorrq_u32(vceqzq_u32(exp), vceqzq_u32(e2)));
}

/* The fast copy's float ops (spu_*_d): the host operation; the result is
 * kept only if every lane is below FLT_MAX in magnitude (Inf, NaN and the
 * round-toward-zero overflow fail), and zero-flushed: with FZ the host never
 * produces a denormal, so the flush only turns -0 into +0, which is what
 * s + (+0) does under round toward zero (s itself otherwise). The check is
 * accumulated as a running max of |s| (FMAX propagates NaN). */
static inline float32x4_t op_chk(float32x4_t s, float32x4_t* mx, float32x4_t zf) {
    *mx = vmaxq_f32(*mx, vabsq_f32(s));
    return vaddq_f32(s, zf);
}
#define FA(a, b)      U(op_chk(vaddq_f32(F(a), F(b)), &mx, zf))
#define FS(a, b)      U(op_chk(vsubq_f32(F(a), F(b)), &mx, zf))
#define FM(a, b)      U(op_chk(vmulq_f32(F(a), F(b)), &mx, zf))
#define FMA(a, b, c)  U(op_chk(vfmaq_f32(F(c), F(a), F(b)), &mx, zf))              /* a*b + c */
#define FMS(a, b, c)  U(op_chk(vfmaq_f32(vnegq_f32(F(c)), F(a), F(b)), &mx, zf))   /* a*b - c */
#define FNMS(a, b, c) U(op_chk(vfmsq_f32(F(c), F(a), F(b)), &mx, zf))              /* c - a*b */

/* all 78 results, r2..r79, as the lifted function leaves them */
typedef struct { V r[80]; } regs_out;

static inline int fast_path(V x, V y, regs_out* o)
{
    float32x4_t mx = vdupq_n_f32(0.0f);
    const float32x4_t zf = vdupq_n_f32(0.0f);
    V* const R = o->r;
    const V sign = K(0x80000000u), expm = K(0x7F800000u);
    const V r73 = vbicq_u32(x, sign);                                  /* |x| */
    const V r14a = vbslq_u32(expm, K(0x3F000000u), r73);               /* mantissa of x in [0.5, 1) */
    const V r15a = FA(r14a, r14a);
    const V r25a = vcgtq_u32(K(0x3F3504F3u), r14a);                    /* fcgt: both positive normals */
    const V r6a = vbslq_u32(r25a, r15a, r14a);
    const V r26 = K(0x3F800000u);
    const V r77 = FA(r6a, r26);
    const V r51 = FS(r6a, r26);
    const V r24a = vandq_u32(r73, expm);
    const V r2a = n_frest(r77);
    const V r13a = vshrq_n_u32(r24a, 23);
    const V r76 = n_fi(r77, r2a);
    const V r21a = vsubq_u32(r13a, K(127));
    const V r3a = vsubq_u32(r13a, K(126));
    const V r79 = vbslq_u32(r25a, r21a, r3a);
    const V r75 = U(vcvtq_f32_s32(vreinterpretq_s32_u32(r79)));         /* csflt(,155): RZ convert, scale 1 */
    const V r78 = K(0x3F800001u);
    const V r71 = FNMS(r77, r76, r78);
    const V r72 = FM(r51, r76);
    const V r48 = vceqzq_u32(r24a);                                    /* fceq(|x|, 0): exponent 0 */
    const V r74 = K(0x3FB8AA3Au);
    const V r49 = FMA(r51, r74, r75);
    const V r61 = FMA(r71, r72, r72);
    const V r65 = FM(r61, r61);
    const V r69 = K(0x3E990214u), r70 = K(0x3ECCAE10u), r68 = K(0x3F2AAABFu);
    const V r67 = FMA(r65, r69, r70);
    const V r66 = vbicq_u32(y, sign);
    const V r64 = FMA(r67, r65, r68);
    /* cfltu(|y|, 173): truncate; exponent 255 -> all ones, exponent 0 -> 0 */
    const V ey = vandq_u32(r66, expm);
    V r63 = vcvtq_u32_f32(F(r66));
    r63 = vbslq_u32(vceqq_u32(ey, expm), K(0xFFFFFFFFu), r63);
    r63 = vbicq_u32(r63, vceqzq_u32(ey));
    const V r62 = FMS(r64, r65, r51);
    const V r59 = vandq_u32(r63, K(1));
    const V r56 = vandq_u32(vcltzq_s32(vreinterpretq_s32_u32(x)), vtstq_u32(x, expm));   /* fcgt(0, x) */
    const V r57 = vtstq_u32(r63, K(1));                                /* clgt(r59, 0) */
    const V r25 = r48;                                                 /* fceq(x, 0) */
    const V r54 = FM(r61, r62);
    const V r13 = vandq_u32(r56, r57);
    const V r55 = K(0x3FB8AA3Bu), r53 = K(0x32A5705Fu);
    const V r52 = FM(r54, r55);
    const V r50 = FMA(r51, r53, r52);
    const V r47 = FA(r49, r50);
    const V r46 = vorrq_u32(r47, r48);                                 /* selb(r47, r48, r48) */
    const V r37 = FM(y, r46);
    const V r43 = vreinterpretq_u32_s32(vshrq_n_s32(vreinterpretq_s32_u32(r37), 31));
    /* r37 is +0 or a normal number wherever the check passes: host compares */
    const V r45 = K(0x4300FFFFu), r44 = K(0xC2FC0000u), r42 = K(0x3F7FFFFFu);
    const V r14 = vcgtq_f32(F(r37), F(r45));
    const V r6 = vcgtq_f32(F(r44), F(r37));
    const V r41 = vbicq_u32(r42, r43);
    const V r40 = FA(r37, r41);
    const V r39 = vreinterpretq_u32_s32(vcvtq_s32_f32(F(r40)));        /* cflts(,173): r40 normal or +0 */
    const V r36 = U(vcvtq_f32_s32(vreinterpretq_s32_u32(r39)));
    const V r38 = vaddq_u32(r39, K(126));
    const V r35 = vshlq_n_u32(r38, 23);
    const V r33 = FS(r36, r37);
    const V r5 = FA(r35, r35);
    const V r34 = K(0x3F317217u);
    const V r18 = FM(r33, r34);
    const V r31 = K(0xB9142E40u), r32 = K(0x3AAE4F6Fu), r29 = K(0xBE2AAA4Fu), r30 = K(0x3EFFFFFDu);
    const V r28 = K(0xBC08026Du), r16 = K(0xBF800000u), r17 = K(0x3D2AA0E5u);
    const V r23 = FMA(r18, r31, r32);
    const V r22 = FMA(r18, r29, r30);
    const V r20 = FM(r18, r18);
    const V r19 = FMA(r18, r23, r28);
    const V r11 = FMA(r18, r22, r16);
    const V r9 = FM(r20, r20);
    const V r10 = FMA(r18, r19, r17);
    const V r12 = FMA(r18, r11, r26);
    const V r8 = FMA(r9, r10, r12);
    const V r7 = FM(r8, r5);
    const V r15 = K(0x7FFFFFFFu);
    const V r4 = vbslq_u32(r14, r15, r7);
    const V r2 = vbicq_u32(r4, r6);
    const V r24 = vorrq_u32(r2, sign);
    const V r3 = vbicq_u32(vbslq_u32(r13, r24, r2), r25);
    if (vminvq_u32(vcaltq_f32(mx, vdupq_n_f32(0x1.fffffep127f))) != 0xFFFFFFFFu) return 0;

    R[2] = r2; R[3] = r3; R[4] = r4; R[5] = r5; R[6] = r6; R[7] = r7; R[8] = r8; R[9] = r9;
    R[10] = r10; R[11] = r11; R[12] = r12; R[13] = r13; R[14] = r14; R[15] = r15; R[16] = r16;
    R[17] = r17; R[18] = r18; R[19] = r19; R[20] = r20; R[21] = vdupq_n_u32(0); R[22] = r22;
    R[23] = r23; R[24] = r24; R[25] = r25; R[26] = r26; R[27] = sign; R[28] = r28; R[29] = r29;
    R[30] = r30; R[31] = r31; R[32] = r32; R[33] = r33; R[34] = r34; R[35] = r35; R[36] = r36;
    R[37] = r37; R[38] = r38; R[39] = r39; R[40] = r40; R[41] = r41; R[42] = r42; R[43] = r43;
    R[44] = r44; R[45] = r45; R[46] = r46; R[47] = r47; R[48] = r48; R[49] = r49; R[50] = r50;
    R[51] = r51; R[52] = r52; R[53] = r53; R[54] = r54; R[55] = r55; R[56] = r56; R[57] = r57;
    R[58] = x; R[59] = r59; R[60] = vdupq_n_u32(0); R[61] = r61; R[62] = r62; R[63] = r63;
    R[64] = r64; R[65] = r65; R[66] = r66; R[67] = r67; R[68] = r68; R[69] = r69; R[70] = r70;
    R[71] = r71; R[72] = r72; R[73] = r73; R[74] = r74; R[75] = r75; R[76] = r76; R[77] = r77;
    R[78] = r78; R[79] = r79;
    return 1;
}

/* The lifted function's exact copy, statement for statement (the helpers
 * dispatch on the FPCR mode exactly as in the lifted code). */
static __attribute__((noinline)) void exact_path(spu_context* ctx)
{
    u128 r2, r3 = ctx->gpr[3], r4 = ctx->gpr[4], r5, r6, r7, r8, r9, r10, r11, r12, r13, r14, r15, r16, r17, r18, r19;
    u128 r20, r21, r22, r23, r24, r25, r26, r27, r28, r29, r30, r31, r32, r33, r34, r35, r36, r37, r38, r39;
    u128 r40, r41, r42, r43, r44, r45, r46, r47, r48, r49, r50, r51, r52, r53, r54, r55, r56, r57, r58, r59;
    u128 r60, r61, r62, r63, r64, r65, r66, r67, r68, r69, r70, r71, r72, r73, r74, r75, r76, r77, r78, r79;
    r58 = spu_ori(r3, 0); r27 = spu_ilhu(0x8000); r60 = spu_fsmbi(0x0);
    r7 = spu_ilhu(0x7F80); r73 = spu_andc(r58, r27); r9 = spu_ilhu(0x3F00);
    r5 = spu_ilhu(0x3F35); r14 = spu_selb(r73, r9, r7); r5 = spu_iohl(r5, 0x4F3);
    r15 = spu_fa(r14, r14); r25 = spu_fcgt(r5, r14); r26 = spu_ilhu(0x3F80);
    r8 = spu_ilhu(0x3F80); r69 = spu_ilhu(0x3E99); r78 = spu_ori(r8, 1);
    r6 = spu_selb(r14, r15, r25); r70 = spu_ilhu(0x3ECC); r77 = spu_fa(r6, r26);
    r51 = spu_fs(r6, r26); r69 = spu_iohl(r69, 0x214); r70 = spu_iohl(r70, 0xAE10);
    r68 = spu_ilhu(0x3F2A); r24 = spu_and(r73, r7); r68 = spu_iohl(r68, 0xAABF);
    r2 = spu_frest(r77); r13 = spu_rotmi(r24, -23); r55 = spu_ilhu(0x3FB8);
    r53 = spu_ilhu(0x32A5); r76 = spu_fi(r77, r2); r74 = spu_shlqbyi(r55, 0);
    r21 = spu_ai(r13, -127); r3 = spu_ai(r13, -126); r55 = spu_iohl(r55, 0xAA3B);
    r79 = spu_selb(r3, r21, r25); r21 = spu_fsmbi(0x0); r74 = spu_iohl(r74, 0xAA3A);
    r75 = spu_csflt(r79, 155); r53 = spu_iohl(r53, 0x705F); r71 = spu_fnms(r77, r76, r78);
    r72 = spu_fm(r51, r76); r48 = spu_fceq(r73, r21); r42 = spu_ilhu(0x3F7F);
    r34 = spu_ilhu(0x3F31); r49 = spu_fma(r51, r74, r75); r42 = spu_iohl(r42, 0xFFFF);
    r61 = spu_fma(r71, r72, r72); r34 = spu_iohl(r34, 0x7217); r31 = spu_ilhu(0xB914);
    r32 = spu_ilhu(0x3AAE); r29 = spu_ilhu(0xBE2A); r30 = spu_ilhu(0x3EFF);
    r65 = spu_fm(r61, r61); r31 = spu_iohl(r31, 0x2E40); r32 = spu_iohl(r32, 0x4F6F);
    r29 = spu_iohl(r29, 0xAA4F); r30 = spu_iohl(r30, 0xFFFD); r28 = spu_ilhu(0xBC08);
    r67 = spu_fma(r65, r69, r70); r16 = spu_ilhu(0xBF80); r28 = spu_iohl(r28, 0x26D);
    r17 = spu_ilhu(0x3D2A); r66 = spu_andc(r4, r27); r17 = spu_iohl(r17, 0xA0E5);
    r64 = spu_fma(r67, r65, r68); r63 = spu_cfltu(r66, 173); r45 = spu_ilhu(0x4300);
    r15 = spu_ilhu(0x7FFF); r45 = spu_iohl(r45, 0xFFFF); r44 = spu_ilhu(0xC2FC);
    r62 = spu_fms(r64, r65, r51); r15 = spu_iohl(r15, 0xFFFF); r59 = spu_andi(r63, 1);
    r56 = spu_fcgt(r60, r58); r57 = spu_clgt(r59, r21); r25 = spu_fceq(r58, r21);
    r54 = spu_fm(r61, r62); r13 = spu_and(r56, r57); r52 = spu_fm(r54, r55);
    r50 = spu_fma(r51, r53, r52); r47 = spu_fa(r49, r50); r46 = spu_selb(r47, r48, r48);
    r37 = spu_fm(r4, r46); r43 = spu_rotmai(r37, -31); r14 = spu_fcgt(r37, r45);
    r6 = spu_fcgt(r44, r37); r41 = spu_andc(r42, r43); r40 = spu_fa(r37, r41);
    r39 = spu_cflts(r40, 173); r36 = spu_csflt(r39, 155); r38 = spu_ai(r39, 126);
    r35 = spu_shli(r38, 23); r33 = spu_fs(r36, r37); r5 = spu_fa(r35, r35);
    r18 = spu_fm(r33, r34); r23 = spu_fma(r18, r31, r32); r22 = spu_fma(r18, r29, r30);
    r20 = spu_fm(r18, r18); r19 = spu_fma(r18, r23, r28); r11 = spu_fma(r18, r22, r16);
    r9 = spu_fm(r20, r20); r10 = spu_fma(r18, r19, r17); r12 = spu_fma(r18, r11, r26);
    r8 = spu_fma(r9, r10, r12); r7 = spu_fm(r8, r5); r4 = spu_selb(r7, r15, r14);
    r2 = spu_selb(r4, r21, r6); r24 = spu_or(r2, r27); r3 = spu_selb(r2, r24, r13);
    r3 = spu_selb(r3, r21, r25);
    u128* const G = ctx->gpr;
    G[2] = r2; G[3] = r3; G[4] = r4; G[5] = r5; G[6] = r6; G[7] = r7; G[8] = r8; G[9] = r9;
    G[10] = r10; G[11] = r11; G[12] = r12; G[13] = r13; G[14] = r14; G[15] = r15; G[16] = r16;
    G[17] = r17; G[18] = r18; G[19] = r19; G[20] = r20; G[21] = r21; G[22] = r22; G[23] = r23;
    G[24] = r24; G[25] = r25; G[26] = r26; G[27] = r27; G[28] = r28; G[29] = r29; G[30] = r30;
    G[31] = r31; G[32] = r32; G[33] = r33; G[34] = r34; G[35] = r35; G[36] = r36; G[37] = r37;
    G[38] = r38; G[39] = r39; G[40] = r40; G[41] = r41; G[42] = r42; G[43] = r43; G[44] = r44;
    G[45] = r45; G[46] = r46; G[47] = r47; G[48] = r48; G[49] = r49; G[50] = r50; G[51] = r51;
    G[52] = r52; G[53] = r53; G[54] = r54; G[55] = r55; G[56] = r56; G[57] = r57; G[58] = r58;
    G[59] = r59; G[60] = r60; G[61] = r61; G[62] = r62; G[63] = r63; G[64] = r64; G[65] = r65;
    G[66] = r66; G[67] = r67; G[68] = r68; G[69] = r69; G[70] = r70; G[71] = r71; G[72] = r72;
    G[73] = r73; G[74] = r74; G[75] = r75; G[76] = r76; G[77] = r77; G[78] = r78; G[79] = r79;
}

int afro_native_powf4_0001(spu_context* ctx)
{
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;

    regs_out o;
    const V x = vld1q_u32(ctx->gpr[3]._u32), y = vld1q_u32(ctx->gpr[4]._u32);
    /* a lane with x of exponent 0 (log2 is then the 0xFFFFFFFF pattern, a host
     * NaN) or y of exponent 255 (a host Inf/NaN) makes r37 = y * log2|x| fail
     * the fast copy's check whatever the other lanes hold: straight to the
     * exact copy, without running the fast one first */
    const V expm = K(0x7F800000u);
    const V doomed = vorrq_u32(vceqzq_u32(vandq_u32(x, expm)), vceqq_u32(vandq_u32(y, expm), expm));
    if (__builtin_expect(!afro_native_powf4_force_exact, 1) && !vmaxvq_u32(doomed) && fast_path(x, y, &o)) {
#ifdef AFRO_NATIVE_POWF4_R3_ONLY
        /* opt-in: only the result. r2, r4..r79 keep their entry values where
         * the lifted function leaves its temporaries; notes.md has the
         * liveness proof that the only caller (func_0000F250) never reads
         * them before writing them (given the SPU ABI at its own return). */
        vst1q_u32(ctx->gpr[3]._u32, o.r[3]);
#else
        for (int i = 2; i < 80; i++) vst1q_u32(ctx->gpr[i]._u32, o.r[i]);
#endif
    } else {
        exact_path(ctx);
        __atomic_fetch_add(&afro_native_powf4_exact_calls, 1ull, __ATOMIC_RELAXED);
    }
    /* SPU_RET */
    ctx->pc = ctx->gpr[0]._u32[0];
    if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
    return 1;
}
