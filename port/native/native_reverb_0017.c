/* Native replacement for fmodplug_spu_0017_at_00884700_spu_func_00000820 (FMOD SFX reverb,
 * one 256-sample block). See notes.md for the layout and the decoding.
 *
 *   int afro_native_reverb_0017(spu_context* ctx)
 *     1: the call is complete: LS, main memory (through the same spu_wrch/spu_rdch
 *        sequence), $0, $1, $3, $80..$127, ctx->pc and (at host depth 0) ctx->tramp_fn are
 *        what the lifted function leaves (SPU_RET's effects included), so the caller just
 *        returns. $2 and $4..$79 are dead (volatile; caller 0x2C88 sets $3 = 0 and returns).
 *        Also 1 after a HALT assert, as the lifted code (status set, spu_halt called).
 *     0: nothing was written (not LS, not ctx, no channel op); run the lifted function.
 *
 * Exactness rules (checked by check_reverb.c):
 *  - FPCR must be SPU_FPCR_RZFZ or SPU_FPCR_AX (as the runtime sets around SPU code);
 *    otherwise give up. Each float op is the host op (round toward zero, flush to zero) with
 *    the toolkit's own range check: a result with |r| >= FLT_MAX, Inf or NaN (an SPU
 *    exponent-255 operand) is recomputed by the toolkit helper (spu_fa/spu_fm/spu_fma...) on
 *    the same operands, which picks the same exact/AX form as the lifted code does.
 *  - Results are flushed (+0 for any exponent-0 word) when they are stored, as every lifted
 *    result is. Intermediates are not: a -0 instead of +0 can only change the sign of a zero
 *    result further on, and every stored result is flushed again.
 *  - fma/fms/fnms are fused (one rounding), as spu__rz_fma's vfmaq is. No contraction else.
 *  - Loads and stores are done word by word, in the lifted order; the guards below rule out
 *    the aliasing that would make that differ from the lifted quadword read-modify-writes.
 */
#pragma clang fp contract(off)
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <arm_neon.h>
#include "spu_context.h"
#include "spu_helpers.h"

typedef uint32_t u32;

/* runtime and lifted entry points (as declared in spu_recomp.h) */
u128 spu_rdch(spu_context* ctx, uint32_t channel);
void spu_wrch(spu_context* ctx, uint32_t channel, u128 value);
void spu_halt(spu_context* ctx);
void fmodplug_spu_0017_at_00884700_spu_func_00000090(spu_context* ctx);
void fmodplug_spu_0017_at_00884700_spu_func_00002CF0(spu_context* ctx);

#define NR_INLINE static inline __attribute__((always_inline))
#define NR_COLD   static __attribute__((noinline, cold))

#ifdef NR_COV
unsigned long g_nr_cov[16];
#define COV(i) (g_nr_cov[i]++)
#else
#define COV(i) ((void)0)
#endif
/* ---- LS access (big-endian words) ---- */
NR_INLINE u32 be_ld(const uint8_t* p) { u32 v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
NR_INLINE void be_st(uint8_t* p, u32 v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
/* rotqby(lqd(a), a) word 0: the word at a, wrapping inside a's quadword when a is unaligned */
NR_COLD u32 ldw_unaligned(const uint8_t* ls, u32 a) {
    const u32 line = a & 0x3FFF0u, o = a & 15u;
    return ((u32)ls[line + (o & 15)] << 24) | ((u32)ls[line + ((o + 1) & 15)] << 16) |
           ((u32)ls[line + ((o + 2) & 15)] << 8) | (u32)ls[line + ((o + 3) & 15)];
}
NR_INLINE u32 ldw(const uint8_t* ls, u32 a) {
    a &= 0x3FFFFu;
    if (__builtin_expect(a & 3u, 0)) return ldw_unaligned(ls, a);
    return be_ld(ls + a);
}
/* shufb(v, lqd(a), cwd(a)) + stqd: the word at a & ~3 */
NR_INLINE void stw(uint8_t* ls, u32 a, u32 v) { be_st(ls + (a & 0x3FFFCu), v); }
NR_INLINE void stb(uint8_t* ls, u32 a, u32 v) { ls[a & 0x3FFFFu] = (uint8_t)v; }
NR_INLINE u32 ldb(const uint8_t* ls, u32 a) { return ls[a & 0x3FFFFu]; }
NR_INLINE void stq(uint8_t* ls, u32 a, const u32 w[4]) {
    uint8_t* p = ls + (a & 0x3FFF0u);
    be_st(p, w[0]); be_st(p + 4, w[1]); be_st(p + 8, w[2]); be_st(p + 12, w[3]);
}
NR_INLINE void ldq(const uint8_t* ls, u32 a, u32 w[4]) {
    const uint8_t* p = ls + (a & 0x3FFF0u);
    w[0] = be_ld(p); w[1] = be_ld(p + 4); w[2] = be_ld(p + 8); w[3] = be_ld(p + 12);
}
NR_INLINE void stq128(uint8_t* ls, u32 a, u128 v) { stq(ls, a, v._u32); }

/* ---- floats ---- */
NR_INLINE float F(u32 x) { float f; memcpy(&f, &x, 4); return f; }
NR_INLINE u32 U(float f) { u32 x; memcpy(&x, &f, 4); return x; }
NR_INLINE u32 flushu(u32 x) { return (x & 0x7F800000u) ? x : 0u; }
NR_INLINE u32 fl(float f) { return flushu(U(f)); }            /* the stored form of a result */
NR_INLINE u128 splat(u32 x) { u128 r; r._u32[0] = r._u32[1] = r._u32[2] = r._u32[3] = x; return r; }
#define NR_FMAX 0x1.fffffep127f
#define NR_BAD(r) __builtin_expect(!(__builtin_fabsf(r) < NR_FMAX), 0)
NR_COLD float fa_slow(float a, float b) { COV(0); return F(spu_fa(splat(fl(a)), splat(fl(b)))._u32[0]); }
NR_COLD float fs_slow(float a, float b) { COV(0); return F(spu_fs(splat(fl(a)), splat(fl(b)))._u32[0]); }
NR_COLD float fm_slow(float a, float b) { COV(0); return F(spu_fm(splat(fl(a)), splat(fl(b)))._u32[0]); }
NR_COLD float fma_slow(float a, float b, float c) { COV(0); return F(spu_fma(splat(fl(a)), splat(fl(b)), splat(fl(c)))._u32[0]); }
NR_COLD float fnms_slow(float a, float b, float c) { COV(0); return F(spu_fnms(splat(fl(a)), splat(fl(b)), splat(fl(c)))._u32[0]); }
NR_INLINE float fa(float a, float b) { float r = a + b; if (NR_BAD(r)) r = fa_slow(a, b); return r; }
NR_INLINE float fs(float a, float b) { float r = a - b; if (NR_BAD(r)) r = fs_slow(a, b); return r; }
NR_INLINE float fm(float a, float b) { float r = a * b; if (NR_BAD(r)) r = fm_slow(a, b); return r; }
/* a*b + c, fused */
NR_INLINE float fma_(float a, float b, float c) { float r = __builtin_fmaf(a, b, c); if (NR_BAD(r)) r = fma_slow(a, b, c); return r; }
/* c - a*b, fused */
NR_INLINE float fnms(float a, float b, float c) { float r = __builtin_fmaf(-a, b, c); if (NR_BAD(r)) r = fnms_slow(a, b, c); return r; }
NR_INLINE int fceq(u32 x, u32 y) { return spu__sf_key(x) == spu__sf_key(y); }
/* the lifted clamp of the late sum when it is a NaN pattern (compares by spu__sf_key) */
NR_COLD float clamp_key(float late) { COV(1);
    if (spu__sf_key(0xBF800000u) > spu__sf_key(U(late))) late = -1.0f;
    if (spu__sf_key(U(late)) > spu__sf_key(0x3F800000u)) late = 1.0f;
    return late;
}
/* four fused C + A*B, each the stored (flushed) form; any lane out of range -> per-lane fma_ */
NR_COLD uint32x4_t hfma_slow(float32x4_t A, float32x4_t B, float32x4_t C) {
    float a[4], b[4], c[4]; u32 r[4]; COV(2);
    vst1q_f32(a, A); vst1q_f32(b, B); vst1q_f32(c, C);
    for (int k = 0; k < 4; k++) r[k] = fl(fma_(a[k], b[k], c[k]));
    return vld1q_u32(r);
}
NR_INLINE uint32x4_t hfma(float32x4_t A, float32x4_t B, float32x4_t C) {
    const float32x4_t r = vfmaq_f32(C, A, B);
    if (__builtin_expect(vminvq_u32(vcaltq_f32(r, vdupq_n_f32(NR_FMAX))) == 0, 0)) return hfma_slow(A, B, C);
    const uint32x4_t ru = vreinterpretq_u32_f32(r);
    return vbicq_u32(ru, vceqzq_u32(vandq_u32(ru, vdupq_n_u32(0x7F800000u))));
}
NR_INLINE float cuf(u32 v) { return (float)v; }   /* cuflt(v,155); exact here (v <= 256) */

/* ---- channels and calls, exactly as the lifted code issues them ---- */
NR_INLINE u128 pref(u32 v) { u128 r; r._u32[0] = v; r._u32[1] = r._u32[2] = r._u32[3] = 0; return r; }
NR_INLINE void dma(spu_context* ctx, u32 lsa, u32 ea, u32 size, u32 tag, u32 cmd) {
    spu_wrch(ctx, MFC_LSA, pref(lsa));
    spu_wrch(ctx, MFC_EAH, pref(0));
    spu_wrch(ctx, MFC_EAL, pref(ea));
    spu_wrch(ctx, MFC_Size, pref(size));
    spu_wrch(ctx, MFC_TagID, pref(tag));
    spu_wrch(ctx, MFC_Cmd, pref(cmd));
}
NR_INLINE void tagwait(spu_context* ctx, u32 mask) {
    spu_wrch(ctx, MFC_WrTagMask, pref(mask));
    spu_wrch(ctx, MFC_WrTagUpdate, pref(2));
    (void)spu_rdch(ctx, MFC_RdTagStat);
}
NR_INLINE u32 shl1(u32 t) { t &= 0x3F; return t < 32 ? (1u << t) : 0u; }
NR_COLD void nr_halt(spu_context* ctx, u32 pc) {
    COV(9);
    fprintf(stderr, "[spu] HALT-ASSERT heqi pc=0x%05X img=%d\n", pc, ctx->image_id);
    ctx->status = SPU_STATUS_STOPPED_BY_HALT; spu_halt(ctx);
}
#define ASSERT(c, pc) do { if (__builtin_expect(!(c), 0)) { nr_halt(ctx, pc); return 1; } } while (0)
#define ALN(x) (((x) & 15u) == 0)
#define LE16K(x) ((u32)(x) <= 16384u)
#define CALL(ret, fn) do {                                                                   \
        ctx->gpr[0] = spu_link(((ret) + (uint32_t)ctx->reloc_delta) & 0x3FFFFu);            \
        int32_t _si = (int32_t)ctx->image_id; const int32_t _rd = ctx->reloc_delta;         \
        uint32_t _dr = ctx->drain_ret_pc;                                                    \
        ctx->drain_ret_pc = ((ret) + (uint32_t)ctx->reloc_delta) & 0x3FFFFu;                \
        ctx->host_depth++; fn(ctx);                                                          \
        spu_drain_call(ctx, ((ret) + (uint32_t)ctx->reloc_delta) & 0x3FFFFu);               \
        ctx->host_depth--; ctx->drain_ret_pc = _dr; spu_img_restore(ctx, _si);               \
        ctx->reloc_delta = _rd; } while (0)
/* func_00002CF0: one synchronous 4-byte GET, tag 0 (the lifted function, same registers) */
#define DMA4(ret, lsa, ea) do {                                                              \
        u128 _r4 = pref(0); _r4._u32[1] = (ea);                                              \
        ctx->gpr[3] = pref(lsa); ctx->gpr[4] = _r4; ctx->gpr[5] = pref(4);                   \
        ctx->gpr[6] = pref(0); ctx->gpr[7] = pref(64);                                        \
        CALL(ret, fmodplug_spu_0017_at_00884700_spu_func_00002CF0); } while (0)

/* state offsets (from S = $3) */
enum {
    O_MONO = 0x410, O_WIN = 1056, O_LP_TGT = 10288, O_LP_FLAG = 10292, O_LP_CUR = 10296,
    O_LP_OLD = 10300, O_LP_PREV = 10304, O_Z1 = 10308, O_Z2 = 10312, O_LN_NEW = 10352,
    O_LN_FLAG = 10384, O_LN_CUR = 10400, O_LN_1M = 10432, O_LN_OLD = 10464, O_LN_PREV = 10496,
    O_HAD = 10528, O_LST = 10688, O_P1 = 10784, O_P2 = 10800, O_CF_NEW = 10816, O_CF_CUR = 10848,
    O_CF_PREV = 10880, O_CF_OLD = 10912, O_HAD_A = 10944, O_G2_TGT = 10964, O_G1_TGT = 10968,
    O_G1_FLAG = 10972, O_G1_CUR = 10976, O_G1_OLD = 10980, O_G1_PREV = 10984, O_G2_FLAG = 10988,
    O_G2_CUR = 10992, O_G2_OLD = 10996, O_G2_PREV = 11000, O_LGAIN = 11004, O_APC = 11024,
    O_NLINES = 11028, O_LEA = 11072, O_DLY = 11136, O_DLY_PREV = 11168, O_DLY2 = 11200,
    O_DLY_FLAG = 11264, O_LMASK = 11280, O_WPOS = 11312, O_RPU = 11344, O_RPOLD = 11376,
    O_RPV = 11408, O_SHEA = 11440, O_TAP = 11520, O_TAP_PREV = 11568, O_TAP_FLAG = 11616,
    O_SHMASK = 11648, O_SHW = 11664, O_TPOS = 11680, O_TOLD = 11728, O_ER = 11776,
    O_ERMASK = 28240, O_ERPOS = 28256, O_ERTAP = 28272, O_APA = 28304, O_APB = 30352,
    O_APA_M = 32448, O_APB_M = 32452, O_APA_W = 32464, O_APB_W = 32468, O_APA_R = 32480,
    O_APB_R = 32484, O_END = 32496
};
#define FRAME 18736u

static int overlap(u32 a0, u32 a1, u32 b0, u32 b1) { return a0 < b1 && b0 < a1; }

int afro_native_reverb_0017(spu_context* ctx)
{
    /* ------------------------------------------------------------ give-up checks */
    {
        uint64_t fpcr; __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
        if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;
    }
    if (ctx->int_enable) return 0;                     /* loop-head interrupt checks */
    if (g_spu_ls_rdiag > 0 || g_spu_ls_wdiag > 0) return 0;   /* LS diagnostics armed */
    uint8_t* const ls = ctx->ls;
    const u128 r0o = ctx->gpr[0], r1o = ctx->gpr[1], r3o = ctx->gpr[3], r4o = ctx->gpr[4];
    const u128 r5o = ctx->gpr[5], r6o = ctx->gpr[6], r7o = ctx->gpr[7];
    const u128 r9o = ctx->gpr[9], r10o = ctx->gpr[10];
    const u32 S = r3o._u32[0], in = r4o._u32[0], out = r5o._u32[0];
    const u32 ch = r6o._u32[0], ns = r7o._u32[0], R1 = r1o._u32[0];
    if ((S & 15) || S > 0x40000u - O_END) return 0;
    if ((R1 & 15) || R1 < FRAME || R1 > 0x40000u - 32) return 0;
    const u32 SP = R1 - FRAME;
    if (ns < 4 || ns > 256 || (ns & 3)) return 0;
    if (ch < 1 || ch > 8) return 0;
    if ((in & 3) || (out & 3)) return 0;
    if (ch == 8 && ((in & 15) || (out & 15))) return 0;
    const u32 bytes = ns * ch * 4;
    if (in > 0x40000u - bytes || out > 0x40000u - bytes) return 0;
    if (overlap(S, S + O_END, SP, R1 + 32)) return 0;
    if (overlap(in, in + bytes, S, S + O_END) || overlap(in, in + bytes, SP, R1 + 32)) return 0;
    if (overlap(out, out + bytes, S, S + O_END) || overlap(out, out + bytes, SP, R1 + 32)) return 0;
    /* buffers addressed through masks read from the state stay inside their regions, so no
     * computed store can reach the masks, positions or tables the loop reads back */
    if (be_ld(ls + S + O_ERMASK) > (O_ERMASK - O_ER) / 4 - 1) return 0;
    if (be_ld(ls + S + O_APA_M) > (O_APB - O_APA) / 4 - 1) return 0;
    if (be_ld(ls + S + O_APB_M) > (O_APA_M - O_APB) / 4 - 1) return 0;
    if (be_ld(ls + S + O_SHMASK) >= (1u << 24)) return 0;
    if ((int32_t)be_ld(ls + S + O_NLINES) > 8) return 0;   /* eight lines at most */
    for (u32 n = 0; n < 8; n++) if (be_ld(ls + S + O_LMASK + 4 * n) >= (1u << 24)) return 0;
    /* the Hadamard permutes come from the image (0x2D40/0x2D50): word swaps */
    {
        static const uint8_t p40[16] = {4,5,6,7,0,1,2,3,12,13,14,15,8,9,10,11};
        static const uint8_t p50[16] = {8,9,10,11,12,13,14,15,0,1,2,3,4,5,6,7};
        const u32 a40 = (0x2D40u + (u32)ctx->reloc_delta) & 0x3FFF0u;
        const u32 a50 = (0x2D50u + (u32)ctx->reloc_delta) & 0x3FFF0u;
        if (memcmp(ls + a40, p40, 16) || memcmp(ls + a50, p50, 16)) return 0;
    }

    /* ------------------------------------------------------------ prologue */
    for (int k = 1; k <= 48; k++) stq128(ls, R1 - 16u * k, ctx->gpr[79 + k]);
    stq128(ls, R1 + 0x10, r0o);
    u128 sp4;                                         /* $1 after ai $1,$1,-18736 */
    for (int k = 0; k < 4; k++) sp4._u32[k] = r1o._u32[k] - FRAME;
    stq128(ls, SP, r1o);                              /* back chain: the whole old $1 */
    const u32 mono_save = be_ld(ls + S + O_MONO);     /* $122 word 0 */
    stw(ls, S + O_MONO, (S + 15) & ~15u);
    {
        u32 w[4];
        for (int k = 0; k < 4; k++) w[k] = r3o._u32[k] + 10528u;
        stq(ls, S + 10800, w);
        for (int k = 0; k < 4; k++) w[k] = r3o._u32[k] + 10688u;
        stq(ls, S + 10784, w);
    }
    /* $110 = 1/ns (frest, fi, one Newton step) */
    const float inv_ns = F(({
        const u128 one = splat(0x3F800000u), r12 = spu_cuflt(splat(ns), 155);
        const u128 r11 = spu_frest(r12), r3 = spu_fi(r12, r11), r7 = spu_fm(one, r3);
        spu_fma(spu_fnms(r7, r12, one), r3, r7); })._u32[0]);

    /* ------------------------------------------------------------ dither copy in -> out */
    const u32 EPS = 0x26901D7Cu, NEPS = 0xA6901D7Cu;
    if (ch != 8) {
        u32 w[4];
        for (int k = 0; k < 4; k++) w[k] = ((int32_t)r6o._u32[k] > 0) ? 0xFFFFFFFFu : 0u;
        stq(ls, SP + 17920, w);
        const u32 stride = ch * 8;
        for (u32 c = 0; c < ch; c++) {
            u32 pi = in + 4 * c, po = out + 4 * c, n = 0;
            do { n += 2; float x = F(ldw(ls, pi)); pi += stride; stw(ls, po, fl(fa(x, F(EPS)))); po += stride; } while (ns > n);
            if (ns > 1) {
                pi = in + ch * 4 + 4 * c; po = out + ch * 4 + 4 * c; n = 1;
                do { n += 2; float x = F(ldw(ls, pi)); pi += stride; stw(ls, po, fl(fs(x, F(EPS)))); po += stride; } while (ns > n);
            }
        }
    } else {
        static const u32 ones[4] = {~0u, ~0u, ~0u, ~0u};
        stq(ls, SP + 17920, ones);
        const u32 n4 = ns >> 2;
        u32 pi = in, po = out;
        for (u32 k = 0; k < n4; k++) {
            for (int q = 0; q < 8; q++) {
                u32 w[4]; ldq(ls, pi + 16 * q, w);
                const float e = F((q & 2) ? NEPS : EPS);
                for (int l = 0; l < 4; l++) w[l] = fl(fa(F(w[l]), e));
                stq(ls, po + 16 * q, w);
            }
            pi += 128; po += 128;
        }
        if (n4) stq(ls, SP + 17920, ones);
    }

    /* ------------------------------------------------------------ downmix (lifted) */
    ctx->gpr[6] = r5o; ctx->gpr[3] = r3o; ctx->gpr[4] = r7o; ctx->gpr[5] = r6o;
    ctx->gpr[1] = sp4;
    CALL(0xAA0u, fmodplug_spu_0017_at_00884700_spu_func_00000090);

    /* ------------------------------------------------------------ taps of the shared line */
    {
        const u32 N = be_ld(ls + S + O_SHMASK), K = be_ld(ls + S + O_SHW), Nm = N & ~3u;
        for (u32 i = 0; i < 9; i++) {
            const u32 a = ldw(ls, S + O_TAP + 4 * i), b = ldw(ls, S + O_TAP_PREV + 4 * i);
            stw(ls, S + O_TPOS + 4 * i, (a + K - 1) & Nm);
            const u32 r10 = (b + K - 1) & N;
            if (a == b) stb(ls, S + O_TAP_FLAG + i, 0);
            else {
                stb(ls, S + O_TAP_FLAG + i, 1);
                stw(ls, S + O_TOLD + 4 * i, r10);
                stw(ls, S + O_TAP_PREV + 4 * i, a);
            }
        }
    }
    /* ------------------------------------------------------------ per-line parameters */
    const u32 ONE = 0x3F800000u;
    for (u32 i = 0; i < 8; i++) {
        const u32 r12 = ldw(ls, S + O_DLY + 4 * i), r14 = ldw(ls, S + O_WPOS + 4 * i);
        const u32 r105 = ldw(ls, S + O_DLY2 + 4 * i), r13 = ldw(ls, S + O_LMASK + 4 * i);
        const u32 r5 = ldw(ls, S + O_DLY_PREV + 4 * i);
        stw(ls, S + O_RPU + 4 * i, (r12 + r14 - 1) & r13);
        stw(ls, S + O_RPV + 4 * i, (r105 + r14 - 1) & r13);
        if (r12 == r5) stb(ls, S + O_DLY_FLAG + i, 0);
        else {
            stb(ls, S + O_DLY_FLAG + i, 1);
            stw(ls, S + O_RPOLD + 4 * i, (r5 + r14 - 1) & r13);
            stw(ls, S + O_DLY_PREV + 4 * i, r12);
        }
        const u32 nw = ldw(ls, S + O_CF_NEW + 4 * i), pv = ldw(ls, S + O_CF_PREV + 4 * i);
        stw(ls, S + O_CF_CUR + 4 * i, nw);
        if (fceq(pv, nw)) stw(ls, S + O_CF_OLD + 4 * i, nw);
        else {
            if (ldb(ls, S + O_DLY_FLAG + i) == 0) {
                stb(ls, S + O_DLY_FLAG + i, 1);
                const u32 x = ldw(ls, S + O_DLY_PREV + 4 * i);
                stw(ls, S + O_RPOLD + 4 * i, (x + r14 - 1) & r13);
            }
            const u32 cur = ldw(ls, S + O_CF_CUR + 4 * i);
            stw(ls, S + O_CF_OLD + 4 * i, pv);
            stw(ls, S + O_CF_PREV + 4 * i, cur);
        }
        const u32 r7 = ldw(ls, S + O_LN_NEW + 4 * i), r10 = ldw(ls, S + O_LN_PREV + 4 * i);
        const float r6 = fs(F(ONE), F(r7));
        stw(ls, S + O_LN_CUR + 4 * i, r7);
        stw(ls, S + O_LN_1M + 4 * i, fl(r6));
        if (fceq(r7, r10)) stb(ls, S + O_LN_FLAG + i, 0);
        else {
            stb(ls, S + O_LN_FLAG + i, 1);
            stw(ls, S + O_LN_OLD + 4 * i, r10);
            stw(ls, S + O_LN_PREV + 4 * i, r7);
        }
    }
    /* ------------------------------------------------------------ smoothed scalars */
    {
        u32 r9 = be_ld(ls + S + O_G1_TGT); stw(ls, S + O_G1_CUR, r9);
        u32 r10 = be_ld(ls + S + O_G1_PREV);
        if (fceq(r10, r9)) stb(ls, S + O_G1_FLAG, 0);
        else { stb(ls, S + O_G1_FLAG, 1); stw(ls, S + O_G1_OLD, r10); stw(ls, S + O_G1_PREV, r9); }
        r9 = be_ld(ls + S + O_G2_TGT); stw(ls, S + O_G2_CUR, r9);
        r10 = be_ld(ls + S + O_G2_PREV);
        if (fceq(r10, r9)) stb(ls, S + O_G2_FLAG, 0);
        else { stb(ls, S + O_G2_FLAG, 1); stw(ls, S + O_G2_OLD, r10); stw(ls, S + O_G2_PREV, r9); }
        r9 = be_ld(ls + S + O_LP_TGT); stw(ls, S + O_LP_CUR, r9);
        r10 = be_ld(ls + S + O_LP_PREV);
        if (fceq(r10, r9)) stb(ls, S + O_LP_FLAG, 0);
        else { stb(ls, S + O_LP_FLAG, 1); stw(ls, S + O_LP_OLD, r10); stw(ls, S + O_LP_PREV, r9); }
    }
    /* ------------------------------------------------------------ clear the windows */
    memset(ls + SP + 208, 0, 17920 - 208);
    memset(ls + S + O_WIN, 0, O_LP_TGT - O_WIN);
    for (u32 k = 0; k < 8; k++) {
        stw(ls, SP + 128 + 4 * k, (SP + 32 + 9567 + 1040 * k) & ~15u);   /* U[k] */
        stw(ls, SP + 64 + 4 * k, (SP + 32 + 1231 + 1040 * k) & ~15u);    /* V[k] */
    }
    for (u32 k = 0; k < 9; k++) stw(ls, SP + 160 + 4 * k, (S + 1071 + 1024 * k) & ~15u);   /* T[k] */
    const u32 R20 = ns << 2;
    {
        u32 w[4];
        for (int k = 0; k < 4; k++) w[k] = r7o._u32[k] << 2;
        stq(ls, SP + 17936, w);
    }
    const int szA = ALN(R20), szL = LE16K(R20);

    /* ------------------------------------------------------------ GET: taps of the shared line */
    u32 mask = 0, t = 0;
    for (u32 j = 0; j < 9; j++) {
        const u32 Nn = be_ld(ls + S + O_SHMASK);
        const u32 pos = ldw(ls, S + O_TPOS + 4 * j);
        const u32 r4 = (pos - ns) & Nn;
        if ((int32_t)r4 > (int32_t)pos) { COV(10);
            const u32 sz1 = (ns - pos) << 2, lsa1 = ldw(ls, SP + 160 + 4 * j);
            const u32 ea1 = (r4 << 2) + be_ld(ls + S + O_SHEA);
            ASSERT(ALN(lsa1) && ALN(sz1) && LE16K(sz1) && ALN(ea1) && t <= 31, 0x010E8);
            dma(ctx, lsa1, ea1, sz1, t, 64);
            const u32 t2 = t + 1, pos2 = ldw(ls, S + O_TPOS + 4 * j), base = be_ld(ls + S + O_SHEA);
            const u32 sz2 = pos2 << 2, lsa2 = lsa1 + ((ns - pos2) << 2);
            ASSERT(ALN(sz2) && ALN(base) && ALN(lsa2) && LE16K(sz2) && t2 <= 31, 0x01190);
            dma(ctx, lsa2, base, sz2, t2, 64);
            mask = (mask | shl1(t)) | shl1(t2);
            t += 2;
        } else {
            const u32 ea = (r4 << 2) + be_ld(ls + S + O_SHEA), lsa = ldw(ls, SP + 160 + 4 * j);
            ASSERT(ALN(lsa) && szA && t <= 31 && ALN(ea) && szL, 0x01250);
            dma(ctx, lsa, ea, be_ld(ls + SP + 17936), t, 64);
            mask |= shl1(t); t += 1;
        }
    }
    /* ------------------------------------------------------------ GET: U windows (lines) */
    {
        u32 cnt = be_ld(ls + S + O_NLINES);
        if ((int32_t)cnt > 0) {
            const u32 sz = R20 + 16;
            const int zA = ALN(sz), zL = LE16K(sz);
            u32 m = 0;
            do {
                const u32 rp = ldw(ls, S + O_RPU + 4 * m), mk = ldw(ls, S + O_LMASK + 4 * m);
                const u32 r10 = rp + 1, r4 = ((r10 - ns) - 4) & mk;
                if ((int32_t)r4 > (int32_t)r10) { COV(11);
                    const u32 base = ldw(ls, S + O_LEA + 4 * m), lsa = ldw(ls, SP + 128 + 4 * m);
                    const u32 sz1 = ((ns - r10) << 2) + 16, ea1 = (r4 << 2) + base;
                    ASSERT(ALN(sz1) && ALN(lsa) && LE16K(sz1) && ALN(ea1) && t <= 31, 0x0137C);
                    dma(ctx, lsa, ea1, sz1, t, 64);
                    const u32 sz2 = r10 << 2, base2 = ldw(ls, S + O_LEA + 4 * m);
                    const u32 lsa2 = lsa + ((ns - r10) << 2) + 16, t2 = t + 1;
                    ASSERT(ALN(sz2) && ALN(lsa2) && LE16K(sz2) && t2 <= 31 && ALN(base2), 0x01420);
                    dma(ctx, lsa2, base2, sz2, t2, 64);
                    mask = (shl1(t) | mask) | shl1(t2);
                    t += 2;
                } else {
                    const u32 base = ldw(ls, S + O_LEA + 4 * m), lsa = ldw(ls, SP + 128 + 4 * m);
                    const u32 ea = (r4 << 2) + base;
                    ASSERT(ALN(ea) && zL && ALN(lsa) && zA && t <= 31, 0x014F8);
                    dma(ctx, lsa, ea, sz, t, 64);
                    mask |= shl1(t); t += 1;
                }
                cnt = be_ld(ls + S + O_NLINES); m++;
            } while ((int32_t)cnt > (int32_t)m);
        }
    }
    tagwait(ctx, mask);
    /* ------------------------------------------------------------ GET: V windows (per channel) */
    const u32 flag = be_ld(ls + SP + 17920);
    mask = 0;
    if (flag != 0) {
        const u32 sz = R20 + 16;
        const int zA = ALN(sz), zL = LE16K(sz);
        u32 c = 0, tg = 0;
        do {
            const u32 rp = ldw(ls, S + O_RPV + 4 * c), mk = ldw(ls, S + O_LMASK + 4 * c);
            const u32 r10 = rp + 1, r4 = ((r10 - ns) - 4) & mk;
            if ((int32_t)r4 > (int32_t)r10) { COV(12);
                const u32 base = ldw(ls, S + O_LEA + 4 * c), lsa = ldw(ls, SP + 64 + 4 * c);
                const u32 sz1 = ((ns - r10) << 2) + 16, ea1 = (r4 << 2) + base;
                ASSERT(ALN(ea1) && LE16K(sz1) && ALN(lsa) && ALN(sz1) && tg <= 31, 0x01644);
                dma(ctx, lsa, ea1, sz1, tg, 64);
                const u32 sz2 = r10 << 2, base2 = ldw(ls, S + O_LEA + 4 * c);
                const u32 lsa2 = lsa + ((ns - r10) << 2) + 16, t2 = tg + 1;
                ASSERT(ALN(lsa2) && LE16K(sz2) && ALN(base2) && ALN(sz2) && t2 <= 31, 0x016E8);
                dma(ctx, lsa2, base2, sz2, t2, 64);
                mask = (mask | shl1(tg)) | shl1(t2);
                tg += 2;
            } else {
                const u32 base = ldw(ls, S + O_LEA + 4 * c), lsa = ldw(ls, SP + 64 + 4 * c);
                const u32 ea = (r4 << 2) + base;
                ASSERT(ALN(ea) && zL && ALN(lsa) && zA && tg <= 31, 0x017B8);
                dma(ctx, lsa, ea, sz, tg, 64);
                mask |= shl1(tg); tg += 1;
            }
            c++;
        } while (c != ch);
    }
    tagwait(ctx, mask);

    /* ------------------------------------------------------------ the samples
     * The lifted loop keeps every position and state in LS and reloads it each sample. With
     * the guards above no store of the loop can reach a parameter, mask, flag, table or
     * position word other than the one being updated, so those are read once and the
     * positions/states live in registers; their final values are stored after the loop. The
     * window, buffer and output stores are done in place, in the lifted order. */
    {
        u32 T[9], Uw[8], Vw[8];
        for (int k = 0; k < 9; k++) T[k] = be_ld(ls + SP + 160 + 4 * k);
        for (int k = 0; k < 8; k++) { Uw[k] = be_ld(ls + SP + 128 + 4 * k); Vw[k] = be_ld(ls + SP + 64 + 4 * k); }
        u32 pre = SP + 208 + R20 - 4;
        u32 off = R20 - 4;
        {
            u32 w[4];
            for (int k = 0; k < 4; k++) w[k] = sp4._u32[k] + 100u;
            stq(ls, SP + 17952, w);
        }
        u32 outp = out, inp = in;
        const u32 dry = r9o._u32[0];                    /* $125 = $9 */
        const int dryzero = spu__sf_key(dry) == 0;
        const u32 smask = r10o._u32[0] & 0xFFFFu;       /* $127 = $10 */
        const u32 nk = 8u / ch;
        const u32 flagch = be_ld(ls + SP + 17920);
        const u32 mono = be_ld(ls + S + O_MONO);
        const u32 cnt = be_ld(ls + S + O_NLINES);
        const u32 ncnt = ((int32_t)cnt > 0) ? cnt : 0;  /* <= 8, guarded */
        /* parameters (constant over the block) */
        const int lpf = ldb(ls, S + O_LP_FLAG) != 0, g2f = ldb(ls, S + O_G2_FLAG) != 0, g1f = ldb(ls, S + O_G1_FLAG) != 0;
        const float lp_cur = F(be_ld(ls + S + O_LP_CUR)), lp_old = F(be_ld(ls + S + O_LP_OLD));
        const float g2_cur = F(be_ld(ls + S + O_G2_CUR)), g2_old = F(be_ld(ls + S + O_G2_OLD));
        const float g1_cur = F(be_ld(ls + S + O_G1_CUR)), g1_old = F(be_ld(ls + S + O_G1_OLD));
        const float omg_c = fs(F(ONE), lp_cur);         /* 1 - g when g is not moving */
        const float apc = F(be_ld(ls + S + O_APC)), lgain = F(be_ld(ls + S + O_LGAIN));
        const u32 mA = be_ld(ls + S + O_APA_M), mB = be_ld(ls + S + O_APB_M);
        const u32 shea = be_ld(ls + S + O_SHEA);
        const u32 had_a = be_ld(ls + S + O_HAD_A);
        const u32 P1 = be_ld(ls + S + O_P1), P2 = be_ld(ls + S + O_P2);
        u32 Nq[4], Kq[4], Mq[4], Eq[4];
        ldq(ls, S + O_SHMASK, Nq); ldq(ls, S + O_SHW, Kq);
        ldq(ls, S + O_ERMASK, Mq); ldq(ls, S + O_ERPOS, Eq);
        const u32 N = Nq[0], m0 = Mq[0];
        u32 tpos[9], told[9], ertap[7];
        for (int j = 0; j < 9; j++) { tpos[j] = be_ld(ls + S + O_TPOS + 4 * j); told[j] = be_ld(ls + S + O_TOLD + 4 * j); }
        for (int m = 0; m < 7; m++) ertap[m] = be_ld(ls + S + O_ERTAP + 4 * m);
        u32 rA = be_ld(ls + S + O_APA_R), wA = be_ld(ls + S + O_APA_W);
        u32 rB = be_ld(ls + S + O_APB_R), wB = be_ld(ls + S + O_APB_W);
        u32 z1b = be_ld(ls + S + O_Z1), z2b = be_ld(ls + S + O_Z2);
        /* lines */
        u32 rpu[8], rpold[8], wpos[8], rpv[8], lmask[8], lea[8], stv[8];
        float cfc[8], cfo[8], lnc[8], lno[8], ln1[8];
        int dlyf[8], lnf[8], tapf[8];
        for (int m = 0; m < 8; m++) {
            rpu[m] = be_ld(ls + S + O_RPU + 4 * m); rpold[m] = be_ld(ls + S + O_RPOLD + 4 * m);
            wpos[m] = be_ld(ls + S + O_WPOS + 4 * m); rpv[m] = be_ld(ls + S + O_RPV + 4 * m);
            lmask[m] = be_ld(ls + S + O_LMASK + 4 * m); lea[m] = be_ld(ls + S + O_LEA + 4 * m);
            stv[m] = be_ld(ls + P1 + 4 * m);
            cfc[m] = F(be_ld(ls + S + O_CF_CUR + 4 * m)); cfo[m] = F(be_ld(ls + S + O_CF_OLD + 4 * m));
            lnc[m] = F(be_ld(ls + S + O_LN_CUR + 4 * m)); lno[m] = F(be_ld(ls + S + O_LN_OLD + 4 * m));
            ln1[m] = F(be_ld(ls + S + O_LN_1M + 4 * m));
            dlyf[m] = ldb(ls, S + O_DLY_FLAG + m) != 0; lnf[m] = ldb(ls, S + O_LN_FLAG + m) != 0;
            tapf[m] = ldb(ls, S + O_TAP_FLAG + 1 + m) != 0;
        }
        u32 e[8] = {0};
        u32 had[6][4] = {{0}};
        const float32x4_t vA1 = vreinterpretq_f32_u32((uint32x4_t){had_a, had_a ^ 0x80000000u, had_a, had_a ^ 0x80000000u});
        const float32x4_t vA2 = vreinterpretq_f32_u32((uint32x4_t){had_a, had_a, had_a ^ 0x80000000u, had_a ^ 0x80000000u});
        const float32x4_t vA3 = vreinterpretq_f32_u32(vdupq_n_u32(had_a));
        const float32x4_t vA4 = vreinterpretq_f32_u32(vdupq_n_u32(had_a ^ 0x80000000u));
        u32 i = 0;
        for (; i < ns; i++) {
            const float fi_ = cuf(i), fni = cuf(ns - i);
            const float x = F(ldw(ls, mono + 4 * i));
            float g, omg;
            if (!lpf) { g = lp_cur; omg = omg_c; }
            else { COV(6); g = fm(inv_ns, fma_(fni, lp_old, fm(fi_, lp_cur))); omg = fs(F(ONE), g); }
            /* two one-pole lowpasses into the pre-delay buffer */
            const float t66 = fm(omg, F(z1b));
            for (int k = 0; k < 4; k++) Kq[k] = (Kq[k] - 1) & Nq[k];
            const u32 Kn = Kq[0];
            const float z1n = fma_(g, x, t66);
            const u32 p0n = (tpos[0] - 1) & N;
            tpos[0] = p0n;
            z1b = fl(z1n);
            const float t9 = fm(omg, F(z2b));
            const float z2n = fma_(g, z1n, t9);
            z2b = fl(z2n);
            stw(ls, pre, z2b);
            /* short taps of the shared line: this sample straight into the windows */
            {
                const u32 d = (p0n - Kn) & N, idx = 255u - d - i;
                if (!((int32_t)d > 255 || idx > 255u)) stw(ls, T[0] + (idx << 2), z2b);
            }
            for (u32 j = 1; j < 9; j++) {
                const u32 d = ((tpos[j] - Kn) - 1) & N, idx = 255u - d - i;
                if ((int32_t)d > 255 || idx > 255u) continue;
                stw(ls, T[j] + (idx << 2), z2b);
            }
            const float g2 = !g2f ? g2_cur : fm(inv_ns, fma_(fni, g2_old, fm(fi_, g2_cur)));
            /* two allpasses */
            float r27;
            {
                const float y0 = F(ldw(ls, T[0] + off));
                const float in0 = fm(g2, y0);
                rA = (rA - 1) & mA; wA = (wA - 1) & mA;
                const float a1 = F(ldw(ls, S + O_APA + 4 * rA));
                const float v = fnms(in0, apc, a1);
                const float cv = fm(apc, v);
                const float wv = fa(in0, cv);
                stw(ls, S + O_APA + 4 * wA, fl(wv));
                rB = (rB - 1) & mB; wB = (wB - 1) & mB;
                const float b1 = F(ldw(ls, S + O_APB + 4 * rB));
                r27 = fs(b1, cv);
                const float wb = fma_(apc, r27, v);
                stw(ls, S + O_APB + 4 * wB, fl(wb));
            }
            /* early reflections */
            for (int k = 0; k < 4; k++) Eq[k] = (Eq[k] - 1) & Mq[k];
            e[0] = fl(r27);
            stw(ls, S + O_ER + 4 * Eq[0], e[0]);
            for (int m = 0; m < 7; m++) {
                ertap[m] = (ertap[m] - 1) & m0;
                e[m + 1] = ldw(ls, S + O_ER + 4 * ertap[m]);
            }
            /* the late lines */
            const float g1 = !g1f ? g1_cur : fm(inv_ns, fma_(fni, g1_old, fm(fi_, g1_cur)));
            for (u32 m = 0; m < ncnt; m++) {
                tpos[m + 1] = (tpos[m + 1] - 1) & N;
                float y = F(ldw(ls, T[m + 1] + off));
                if (tapf[m]) {
                    told[m + 1] = (told[m + 1] - 1) & N;
                    const u32 ea = (told[m + 1] << 2) + shea;
                    ASSERT((ea & 3) == 0, 0x020E8);
                    const u32 lsa = SP + 48 + (ea & 15);
                    COV(3); DMA4(0x2110u, lsa, ea);
                    const float f = F(ldw(ls, lsa));
                    y = fm(inv_ns, fma_(fni, f, fm(y, fi_)));
                }
                const float r91 = !g1f ? fm(y, g1_cur) : fm(y, g1);
                const u32 mk = lmask[m];
                rpu[m] = (rpu[m] - 1) & mk;
                float r6;
                if (!dlyf[m]) {
                    const float smp = F(ldw(ls, Uw[m] + off + 12));
                    r6 = fma_(smp, cfc[m], r91);
                } else {
                    rpold[m] = (rpold[m] - 1) & mk;
                    const u32 ea = (rpold[m] << 2) + lea[m];
                    ASSERT((ea & 3) == 0, 0x01FB4);
                    const u32 lsa = SP + 48 + (ea & 15);
                    COV(4); DMA4(0x1FD8u, lsa, ea);
                    const u32 f1 = ldw(ls, lsa);
                    stw(ls, SP + 32, f1);
                    const float r90 = fm(F(f1), cfo[m]);
                    const u32 ea2 = (rpu[m] << 2) + lea[m];
                    ASSERT((ea2 & 3) == 0, 0x02034);
                    const u32 lsa2 = SP + 48 + (ea2 & 15);
                    DMA4(0x2058u, lsa2, ea2);
                    const u32 f2 = ldw(ls, lsa2);
                    stw(ls, SP + 32, f2);
                    const float r15 = fm(F(f2), cfc[m]);
                    const float r17 = fm(r15, fi_);
                    const float r87 = fma_(r90, fni, r17);
                    r6 = fma_(inv_ns, r87, r91);
                }
                const float r13 = fm(r6, lgain);
                const float st = F(stv[m]);
                if (lnf[m]) { COV(5);
                    const float gm = fm(inv_ns, fma_(fni, lno[m], fm(fi_, lnc[m])));
                    const float om = fs(F(ONE), gm);
                    const float t22 = fm(om, st);
                    stv[m] = fl(fma_(r13, gm, t22));
                } else {
                    const float t4 = fm(st, ln1[m]);
                    stv[m] = fl(fma_(r13, lnc[m], t4));
                }
                wpos[m] = (wpos[m] - 1) & mk;
            }
            /* Hadamard mix of the eight line states, scattered into the windows */
            {
                const float32x4_t X = vreinterpretq_f32_u32(vld1q_u32(stv));
                const float32x4_t X2 = vreinterpretq_f32_u32(vld1q_u32(stv + 4));
                const uint32x4_t r15 = hfma(vA1, vrev64q_f32(X), X);
                const uint32x4_t r78 = hfma(vA2, vextq_f32(vreinterpretq_f32_u32(r15), vreinterpretq_f32_u32(r15), 2), vreinterpretq_f32_u32(r15));
                const uint32x4_t r14 = hfma(vA1, vrev64q_f32(X2), X2);
                const uint32x4_t r8 = hfma(vA2, vextq_f32(vreinterpretq_f32_u32(r14), vreinterpretq_f32_u32(r14), 2), vreinterpretq_f32_u32(r14));
                const uint32x4_t r75 = hfma(vA3, vreinterpretq_f32_u32(r8), vreinterpretq_f32_u32(r78));
                const uint32x4_t r76 = hfma(vA4, vreinterpretq_f32_u32(r78), vreinterpretq_f32_u32(r8));
                vst1q_u32(had[0], r15); vst1q_u32(had[1], r14); vst1q_u32(had[2], r78);
                vst1q_u32(had[3], r8); vst1q_u32(had[4], r75); vst1q_u32(had[5], r76);
                stw(ls, T[0] + off, had[4][1]); stw(ls, T[1] + off, had[4][2]);
                stw(ls, T[2] + off, had[4][3]); stw(ls, T[3] + off, had[5][0]);
                stw(ls, T[4] + off, had[5][1]); stw(ls, T[5] + off, had[5][2]);
                stw(ls, T[6] + off, had[5][3]); stw(ls, T[7] + off, had[4][0]);
            }
            if (flagch != 0) {
                /* short delays of the V lines: this sample straight into the windows */
                for (u32 c = 0; c < ch; c++) {
                    const u32 d = ((rpv[c] - wpos[c]) - 1) & lmask[c], idx = 258u - d - i;
                    if ((int32_t)d > 255 || idx > 259u) continue;
                    stw(ls, Vw[c] + (idx << 2), ldw(ls, T[c] + off));
                }
            }
            for (u32 m = 0; m < 8; m++) {
                const u32 d = (rpu[m] - wpos[m]) & lmask[m], idx = 258u - d - i;
                if ((int32_t)d > 259 || idx > 259u) continue;
                stw(ls, Uw[m] + (idx << 2), ldw(ls, T[m] + off));
            }
            if (flagch != 0) {
                for (u32 c = 0; c < ch; c++) {
                    if (((int32_t)smask >> c & 1) == 0) {
                        COV(7); stw(ls, outp + 4 * c, ldw(ls, inp + 4 * c));
                        continue;
                    }
                    float early = 0.0f, late = 0.0f;
                    for (u32 k = 0, ix = c; k < nk; k++, ix += ch) {
                        early = fa(early, F(e[ix]));
                        rpv[ix] = (rpv[ix] - 1) & lmask[ix];
                        late = fa(late, F(ldw(ls, Vw[ix] + off + 12)));
                        if (__builtin_expect(late != late, 0)) late = clamp_key(late);
                        else {
                            if (late < -1.0f) late = -1.0f;
                            if (late > 1.0f) late = 1.0f;
                        }
                    }
                    if (dryzero) stw(ls, outp + 4 * c, fl(fa(late, early)));
                    else { COV(8);
                        const float xin = F(ldw(ls, inp + 4 * c));
                        stw(ls, outp + 4 * c, fl(fa(fma_(F(dry), xin, early), late)));
                    }
                }
            }
            off -= 4; pre -= 4;
            outp += ch * 4; inp += ch * 4;
        }
        /* the final values of what the lifted loop stores every sample */
        stq(ls, S + O_SHW, Kq);
        for (int j = 0; j < 9; j++) { stw(ls, S + O_TPOS + 4 * j, tpos[j]); stw(ls, S + O_TOLD + 4 * j, told[j]); }
        stw(ls, S + O_Z1, z1b); stw(ls, S + O_Z2, z2b);
        stw(ls, S + O_APA_R, rA); stw(ls, S + O_APA_W, wA);
        stw(ls, S + O_APB_R, rB); stw(ls, S + O_APB_W, wB);
        stq(ls, S + O_ERPOS, Eq);
        for (int m = 0; m < 7; m++) stw(ls, S + O_ERTAP + 4 * m, ertap[m]);
        for (int k = 0; k < 8; k++) stw(ls, SP + 96 + 4 * k, e[k]);
        for (int m = 0; m < 8; m++) {
            stw(ls, S + O_RPU + 4 * m, rpu[m]); stw(ls, S + O_RPOLD + 4 * m, rpold[m]);
            stw(ls, S + O_WPOS + 4 * m, wpos[m]); stw(ls, S + O_RPV + 4 * m, rpv[m]);
            stw(ls, P1 + 4 * m, stv[m]);
        }
        stq(ls, P2, had[0]); stq(ls, P2 + 0x10, had[1]); stq(ls, P2 + 0x20, had[2]);
        stq(ls, P2 + 0x30, had[3]); stq(ls, P2 + 0x40, had[4]); stq(ls, P2 + 0x50, had[5]);
    }
    /* ------------------------------------------------------------ PUT the windows back */
    {
        const u32 ea = (be_ld(ls + S + O_SHW) << 2) + be_ld(ls + S + O_SHEA);
        ASSERT(ALN(ea) && szL && szA, 0x02688);
        dma(ctx, SP + 208, ea, be_ld(ls + SP + 17936), 0, 32);
        u32 m2 = 1;
        for (u32 n = 0; n < 8; n++) {
            const u32 wp = ldw(ls, S + O_WPOS + 4 * n), base = ldw(ls, S + O_LEA + 4 * n);
            const u32 Tn = ldw(ls, SP + 160 + 4 * n), e2 = (wp << 2) + base;
            ASSERT(ALN(Tn) && szA && (n + 1) <= 31 && ALN(e2) && szL, 0x02740);
            dma(ctx, Tn, e2, be_ld(ls + SP + 17936), n + 1, 32);
            m2 |= shl1(n + 1);
        }
        spu_wrch(ctx, MFC_WrTagMask, pref(m2));
        spu_wrch(ctx, MFC_WrTagUpdate, pref(2));
        ctx->gpr[3] = spu_rdch(ctx, MFC_RdTagStat);   /* $3 at the return: the last tag status */
    }
    stw(ls, S + O_MONO, mono_save);
    /* registers: $0, $1, $3 and $80..$127 as the lifted function leaves them; $2, $4..$79 are dead */
    ctx->gpr[0] = r0o;
    ctx->gpr[1] = r1o;
    /* SPU_RET's effects (bi $r0): the caller returns at once */
    ctx->pc = r0o._u32[0];
    if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
    return 1;
}
