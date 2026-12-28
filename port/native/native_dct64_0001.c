/* Native replacement for the FMOD SPU mixer's MPEG/MP3 32->64 DCT-II,
 * spu_0001_at_00849D80_spu_func_00013790 (called right before synth 00013E50).
 *
 * int afro_native_dct64_0001(spu_context* ctx)
 *   1: the call is complete. The 33 output floats written to r3+0x000..0x400
 *      and r4+0x000..0x3C0 (stride 0x40) match the lifted function bit-for-bit,
 *      callee-saved regs r80..r127 and r0/r1 are untouched, and SPU_RET effects
 *      are applied. The function is void (r3 is dead).
 *   0: nothing written; run the lifted function (out-of-range inputs or
 *      non-RZFZ FPCR).
 *
 * Straight-line 4-wide NEON translation of the lifted butterfly: zero branches,
 * zero loops, zero stack LS spills, direct 32-bit big-endian stores instead of
 * 33 read-modify-write cwd+shufb cycles, and a single input bound check
 * (|in|, |cos| < 2^24 -> guaranteed < FLT_MAX at every butterfly stage) before
 * any output is written.
 *
 * Plain C + arm_neon.h; needs spu_context.h. */
#include "spu_context.h"
#include "spu_helpers.h"
#include <arm_neon.h>
#include <stdint.h>
#include <string.h>

#pragma clang fp contract(off)

#define LSM 0x3FFF0u
#define BIG_DCT 0x4B800000u   /* 2^24: safe bound through 5 DCT butterfly stages */

static inline uint8x16_t ld_raw(const uint8_t* ls, uint32_t a) {
    return vld1q_u8(ls + (a & LSM));
}
static inline float32x4_t ld_bef(const uint8_t* ls, uint32_t a) {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(ls + (a & LSM))));
}
static inline uint32_t ld_be32(const uint8_t* ls, uint32_t a) {
    uint32_t u; memcpy(&u, ls + (a & 0x3FFFCu), 4);
    return __builtin_bswap32(u);
}
static inline float ld_bef1(const uint8_t* ls, uint32_t a) {
    uint32_t u = ld_be32(ls, a);
    float f; memcpy(&f, &u, 4);
    return f;
}
static inline void st_bef1(uint8_t* ls, uint32_t a, float f) {
    f = f + 0.0f; /* flush -0.0f -> +0.0f as SPU float ops do */
    uint32_t u; memcpy(&u, &f, 4);
    u = __builtin_bswap32(u);
    memcpy(ls + (a & 0x3FFFCu), &u, 4);
}
static inline float32x4_t shuf_self(float32x4_t x, uint8x16_t pat) {
    const uint8x16_t b = vrev32q_u8(vreinterpretq_u8_f32(x));
    const uint8x16x2_t pair = { { b, b } };
    return vreinterpretq_f32_u8(vrev32q_u8(vqtbl2q_u8(pair, pat)));
}
static inline uint32x4_t abs_u(float32x4_t f) {
    return vandq_u32(vreinterpretq_u32_f32(f), vdupq_n_u32(0x7FFFFFFFu));
}

int afro_native_dct64_0001(spu_context* ctx)
{
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if ((fpcr & ~SPU_FPCR_DN) != SPU_FPCR_RZFZ) return 0;

    const uint32_t sp = ctx->gpr[1]._u32[0];
    const uint32_t out3 = ctx->gpr[3]._u32[0];
    const uint32_t out4 = ctx->gpr[4]._u32[0];
    const uint32_t in5 = ctx->gpr[5]._u32[0];
    if ((sp & 15u) || (in5 & 15u) || (out3 & 3u) || (out4 & 3u)) return 0;
    if (sp < 0x120u || sp > SPU_LS_SIZE) return 0;

    uint8_t* const ls = ctx->ls;
    const uint8x16_t m210 = ld_raw(ls, 0x1B210u);
    const uint8x16_t m230 = ld_raw(ls, 0x1B230u);
    const uint8x16_t m240 = ld_raw(ls, 0x1B240u);
    /* The butterfly below was derived for the image's constant patterns (read-only text):
     * any other pattern gives a different shuffle than the lifted code (verify_fmod5: random
     * in-range patterns differed), so require them exactly. */
    {
        static const uint8_t k210[16] = { 0x0c,0x0d,0x0e,0x0f, 0x08,0x09,0x0a,0x0b, 0x04,0x05,0x06,0x07, 0x00,0x01,0x02,0x03 };
        static const uint8_t k230[16] = { 0x0c,0x0d,0x0e,0x0f, 0x08,0x09,0x0a,0x0b, 0x08,0x09,0x0a,0x0b, 0x0c,0x0d,0x0e,0x0f };
        static const uint8_t k240[16] = { 0x00,0x01,0x02,0x03, 0x04,0x05,0x06,0x07, 0x04,0x05,0x06,0x07, 0x00,0x01,0x02,0x03 };
        const uint8x16_t ne = vorrq_u8(vorrq_u8(veorq_u8(m210, vld1q_u8(k210)), veorq_u8(m230, vld1q_u8(k230))),
                                       veorq_u8(m240, vld1q_u8(k240)));
        if (vmaxvq_u8(ne) != 0u) return 0;
    }

    /* Pointer table at 0x1B420..0x1B430 (cos64, cos32, cos16, cos8, cos4) */
    const uint32_t p0 = ld_be32(ls, 0x1B420u);
    const uint32_t p1 = ld_be32(ls, 0x1B424u);
    const uint32_t p2 = ld_be32(ls, 0x1B428u);
    const uint32_t p3 = ld_be32(ls, 0x1B42Cu);
    const uint32_t p4 = ld_be32(ls, 0x1B430u);
    if ((p0 & 15u) || (p1 & 15u) || (p2 & 15u) || (p3 & 3u) || (p4 & 3u)) return 0;

    /* Load all inputs + cos constants and check safe float range up front */
    const float32x4_t in_0 = ld_bef(ls, in5 + 0x00u), in_1 = ld_bef(ls, in5 + 0x10u);
    const float32x4_t in_2 = ld_bef(ls, in5 + 0x20u), in_3 = ld_bef(ls, in5 + 0x30u);
    const float32x4_t in_4 = ld_bef(ls, in5 + 0x40u), in_5 = ld_bef(ls, in5 + 0x50u);
    const float32x4_t in_6 = ld_bef(ls, in5 + 0x60u), in_7 = ld_bef(ls, in5 + 0x70u);
    const float32x4_t c220 = ld_bef(ls, 0x1B220u);
    const float32x4_t c0_0 = ld_bef(ls, p0 + 0x00u), c0_1 = ld_bef(ls, p0 + 0x10u);
    const float32x4_t c0_2 = ld_bef(ls, p0 + 0x20u), c0_3 = ld_bef(ls, p0 + 0x30u);
    const float32x4_t c1_0 = ld_bef(ls, p1 + 0x00u), c1_1 = ld_bef(ls, p1 + 0x10u);
    const float32x4_t c2_0 = ld_bef(ls, p2 + 0x00u);
    const float c3_0 = ld_bef1(ls, p3 + 0u), c3_1 = ld_bef1(ls, p3 + 4u);
    const float c4_0 = ld_bef1(ls, p4 + 0u);
    const float32x4_t v_c3 = { 1.0f, 1.0f, c3_1, c3_0 };
    const float32x4_t v_c4 = vdupq_n_f32(c4_0);
    {
        uint32x4_t mx = vmaxq_u32(vmaxq_u32(abs_u(in_0), abs_u(in_1)), vmaxq_u32(abs_u(in_2), abs_u(in_3)));
        mx = vmaxq_u32(mx, vmaxq_u32(vmaxq_u32(abs_u(in_4), abs_u(in_5)), vmaxq_u32(abs_u(in_6), abs_u(in_7))));
        mx = vmaxq_u32(mx, vmaxq_u32(abs_u(c220), vmaxq_u32(abs_u(v_c3), abs_u(v_c4))));
        mx = vmaxq_u32(mx, vmaxq_u32(vmaxq_u32(abs_u(c0_0), abs_u(c0_1)), vmaxq_u32(abs_u(c0_2), abs_u(c0_3))));
        mx = vmaxq_u32(mx, vmaxq_u32(vmaxq_u32(abs_u(c1_0), abs_u(c1_1)), abs_u(c2_0)));
        if (vmaxvq_u32(mx) >= BIG_DCT) return 0;
        /* 2^24 on the constants too is not enough: with every constant and input just
         * under 2^24 an output overflows (verify_fmod5). The real tables are <= 10.2 and
         * c220 is +-1; with constants < 2^8 the worst case stays below 2^24 * 2^(8*7) * 2^6. */
        uint32x4_t mc = vmaxq_u32(abs_u(c220), vmaxq_u32(abs_u(v_c3), abs_u(v_c4)));
        mc = vmaxq_u32(mc, vmaxq_u32(vmaxq_u32(abs_u(c0_0), abs_u(c0_1)), vmaxq_u32(abs_u(c0_2), abs_u(c0_3))));
        mc = vmaxq_u32(mc, vmaxq_u32(vmaxq_u32(abs_u(c1_0), abs_u(c1_1)), abs_u(c2_0)));
        if (vmaxvq_u32(mc) >= 0x43800000u) return 0;   /* 2^8 */
    }

    const float32x4_t v2 = shuf_self(in_7, m210);
    const float32x4_t v3 = shuf_self(in_6, m210);
    const float32x4_t v4 = shuf_self(in_5, m210);
    const float32x4_t v5 = shuf_self(in_4, m210);
    const float32x4_t v6 = vaddq_f32(in_0, v2);
    const float32x4_t v7 = vaddq_f32(in_1, v3);
    const float32x4_t v8 = vaddq_f32(in_2, v4);
    const float32x4_t v9 = shuf_self(in_3, m210);
    const float32x4_t v10 = vaddq_f32(in_3, v5);
    const float32x4_t v11 = shuf_self(in_2, m210);
    const float32x4_t v12 = shuf_self(in_1, m210);
    const float32x4_t v13 = shuf_self(in_0, m210);
    const float32x4_t v14 = vsubq_f32(v9, in_4);
    const float32x4_t v15 = vsubq_f32(v11, in_5);
    const float32x4_t v16 = vsubq_f32(v12, in_6);
    const float32x4_t v17 = vsubq_f32(v13, in_7);
    const float32x4_t v18 = shuf_self(v6, m210);
    const float32x4_t v19 = shuf_self(v10, m210);
    const float32x4_t v20 = shuf_self(v8, m210);
    const float32x4_t v21 = vsubq_f32(v18, v10);
    const float32x4_t v22 = vaddq_f32(v6, v19);
    const float32x4_t v23 = shuf_self(c0_3, m210);
    const float32x4_t v24 = vaddq_f32(v7, v20);
    const float32x4_t v25 = shuf_self(v7, m210);
    const float32x4_t v26 = vmulq_f32(v14, v23);
    const float32x4_t v27 = vsubq_f32(v25, v8);
    const float32x4_t v28 = shuf_self(v24, m210);
    const float32x4_t v29 = shuf_self(v22, m210);
    const float32x4_t v30 = vaddq_f32(v22, v28);
    const float32x4_t v31 = vsubq_f32(v29, v24);
    const float32x4_t v32 = shuf_self(v26, m210);
    const float32x4_t v33 = shuf_self(c0_2, m210);
    const float32x4_t v34 = shuf_self(v30, m230);
    const float32x4_t v35 = shuf_self(v30, m240);
    const float32x4_t v36 = vmulq_f32(v15, v33);
    const float32x4_t v37 = vfmaq_f32(v35, v34, c220);
    const float32x4_t v38 = shuf_self(v36, m210);
    const float32x4_t v39 = shuf_self(c0_1, m210);
    const float32x4_t v40 = vmulq_f32(v16, v39);
    const float32x4_t v41 = vsubq_f32(v40, v38);
    const float32x4_t v42 = shuf_self(v40, m210);
    const float32x4_t v43 = shuf_self(c0_0, m210);
    const float32x4_t v44 = vaddq_f32(v36, v42);
    const float32x4_t v45 = vmulq_f32(v17, v43);
    const float32x4_t v46 = shuf_self(v44, m210);
    const float32x4_t v47 = vsubq_f32(v45, v32);
    const float32x4_t v48 = shuf_self(v45, m210);
    const float32x4_t v49 = vaddq_f32(v26, v48);
    const float32x4_t v50 = shuf_self(c1_1, m210);
    const float32x4_t v51 = vmulq_f32(v27, v50);
    const float32x4_t v52 = vaddq_f32(v49, v46);
    const float32x4_t v53 = shuf_self(v49, m210);
    const float32x4_t v54 = vsubq_f32(v53, v44);
    const float32x4_t v55 = shuf_self(v51, m210);
    const float32x4_t v56 = shuf_self(v52, m230);
    const float32x4_t v57 = shuf_self(v52, m240);
    const float32x4_t v58 = shuf_self(c1_0, m210);
    const float32x4_t v59 = vfmaq_f32(v57, v56, c220);
    const float32x4_t v60 = vmulq_f32(v21, v58);
    const float32x4_t v61 = vsubq_f32(v60, v55);
    const float32x4_t v62 = shuf_self(v60, m210);
    const float32x4_t v63 = vaddq_f32(v51, v62);
    const float32x4_t v64 = shuf_self(c1_1, m210);
    const float32x4_t v65 = vmulq_f32(v41, v64);
    const float32x4_t v66 = shuf_self(v63, m240);
    const float32x4_t v67 = shuf_self(v63, m230);
    const float32x4_t v68 = vfmaq_f32(v66, v67, c220);
    const float32x4_t v69 = shuf_self(v65, m210);
    const float32x4_t v70 = shuf_self(c1_0, m210);
    const float32x4_t v71 = vmulq_f32(v47, v70);
    const float32x4_t v72 = vsubq_f32(v71, v69);
    const float32x4_t v73 = shuf_self(v71, m210);
    const float32x4_t v74 = vaddq_f32(v65, v73);
    const float32x4_t v75 = shuf_self(c2_0, m210);
    const float32x4_t v76 = vmulq_f32(v31, v75);
    const float32x4_t v77 = shuf_self(v74, m240);
    const float32x4_t v78 = shuf_self(v74, m230);
    const float32x4_t v79 = vfmaq_f32(v77, v78, c220);
    const float32x4_t v80 = shuf_self(v76, m210);
    const float32x4_t v81 = vfmaq_f32(v76, v80, c220);
    const float32x4_t v82 = shuf_self(c2_0, m210);
    const float32x4_t v83 = vmulq_f32(v61, v82);
    const float32x4_t v84 = shuf_self(v83, m210);
    const float32x4_t v85 = vfmaq_f32(v83, v84, c220);
    const float32x4_t v86 = shuf_self(c2_0, m210);
    const float32x4_t v87 = vmulq_f32(v54, v86);
    const float32x4_t v88 = shuf_self(v87, m210);
    const float32x4_t v89 = vfmaq_f32(v87, v88, c220);
    const float32x4_t v90 = shuf_self(c2_0, m210);
    const float32x4_t v91 = vmulq_f32(v72, v90);
    const float32x4_t v92 = shuf_self(v91, m210);
    const float32x4_t v93 = vfmaq_f32(v91, v92, c220);
    const float32x4_t v94 = vmulq_f32(v81, v_c3);
    const float32x4_t v95 = vmulq_f32(v37, v_c3);
    const float32x4_t v96 = vmulq_f32(v85, v_c3);
    const float32x4_t v97 = vmulq_f32(v68, v_c3);
    const float32x4_t v98 = vmulq_f32(v93, v_c3);
    const float32x4_t v99 = vmulq_f32(v59, v_c3);
    const float32x4_t v100 = vmulq_f32(v89, v_c3);
    const float32x4_t v101 = vmulq_f32(v79, v_c3);
    const float32x4_t v102 = vextq_f32(v94, v94, 3);
    const float32x4_t v103 = vextq_f32(v94, v94, 2);
    const float32x4_t v104 = vextq_f32(v95, v95, 3);
    const float32x4_t v105 = vextq_f32(v95, v95, 2);
    const float32x4_t v106 = vextq_f32(v94, v94, 1);
    const float32x4_t v107 = vsubq_f32(v102, v103);
    const float32x4_t v108 = vaddq_f32(v103, v102);
    const float32x4_t v109 = vextq_f32(v95, v95, 1);
    const float32x4_t v110 = vsubq_f32(v104, v105);
    const float32x4_t v111 = vextq_f32(v96, v96, 3);
    const float32x4_t v112 = vsubq_f32(v94, v106);
    const float32x4_t v113 = vextq_f32(v96, v96, 2);
    const float32x4_t v114 = vaddq_f32(v105, v104);
    const float32x4_t v115 = vextq_f32(v97, v97, 3);
    const float32x4_t v116 = vsubq_f32(v95, v109);
    const float32x4_t v117 = vextq_f32(v97, v97, 2);
    const float32x4_t v118 = vmulq_f32(v_c4, v107);
    const float32x4_t v119 = vextq_f32(v96, v96, 1);
    const float32x4_t v120 = vsubq_f32(v111, v113);
    const float32x4_t v121 = vextq_f32(v97, v97, 1);
    const float32x4_t v122 = vaddq_f32(v94, v106);
    const float32x4_t v123 = vextq_f32(v98, v98, 3);
    const float32x4_t v124 = vmulq_f32(v_c4, v112);
    const float32x4_t v125 = vextq_f32(v98, v98, 2);
    const float32x4_t v126 = vmulq_f32(v_c4, v110);
    const float32x4_t v127 = vextq_f32(v100, v100, 2);
    const float32x4_t v128 = vaddq_f32(v113, v111);
    const float32x4_t v129 = vaddq_f32(v118, v108);
    const float32x4_t v130 = vextq_f32(v101, v101, 3);
    const float32x4_t v131 = vmulq_f32(v_c4, v120);
    const float32x4_t v132 = vsubq_f32(v115, v117);
    const float32x4_t v133 = vaddq_f32(v95, v109);
    const float32x4_t v134 = vextq_f32(v100, v100, 3);
    const float32x4_t v135 = vaddq_f32(v114, v126);
    const float32x4_t v136 = vextq_f32(v101, v101, 2);
    const float32x4_t v137 = vmulq_f32(v_c4, v116);
    const float32x4_t v138 = vaddq_f32(v122, v129);
    const float32x4_t v139 = vextq_f32(v99, v99, 3);
    const float32x4_t v140 = vaddq_f32(v129, v124);
    const float32x4_t v141 = vsubq_f32(v96, v119);
    const float32x4_t v142 = vaddq_f32(v117, v115);
    const float32x4_t v143 = vaddq_f32(v131, v128);
    const float32x4_t v144 = vmulq_f32(v_c4, v132);
    const float32x4_t v145 = vaddq_f32(v96, v119);
    const float32x4_t v146 = vaddq_f32(v124, v118);
    const float32x4_t v147 = vmulq_f32(v_c4, v141);
    const float32x4_t v148 = vsubq_f32(v97, v121);
    const float32x4_t v149 = vaddq_f32(v97, v121);
    const float32x4_t v150 = vaddq_f32(v142, v144);
    const float32x4_t v151 = vaddq_f32(v145, v143);
    const float32x4_t v152 = vsubq_f32(v123, v125);
    const float32x4_t v153 = vextq_f32(v98, v98, 1);
    const float32x4_t v154 = vextq_f32(v99, v99, 2);
    const float32x4_t v155 = vaddq_f32(v143, v147);
    const float32x4_t v156 = vmulq_f32(v_c4, v148);
    const float32x4_t v157 = vmulq_f32(v_c4, v152);
    const float32x4_t v158 = vsubq_f32(v134, v127);
    const float32x4_t v159 = vsubq_f32(v130, v136);
    const float32x4_t v160 = vextq_f32(v101, v101, 1);
    const float32x4_t v161 = vsubq_f32(v98, v153);
    const float32x4_t v162 = vextq_f32(v100, v100, 1);
    const float32x4_t v163 = vaddq_f32(v125, v123);
    const float32x4_t v164 = vaddq_f32(v149, v151);
    const float32x4_t v165 = vaddq_f32(v151, v150);
    const float32x4_t v166 = vaddq_f32(v150, v155);
    const float32x4_t v167 = vaddq_f32(v155, v156);
    const float32x4_t v168 = vmulq_f32(v_c4, v161);
    const float32x4_t v169 = vaddq_f32(v157, v163);
    const float32x4_t v170 = vsubq_f32(v139, v154);
    const float32x4_t v171 = vsubq_f32(v100, v162);
    const float32x4_t v172 = vsubq_f32(v101, v160);
    const float32x4_t v173 = vaddq_f32(v127, v134);
    const float32x4_t v174 = vextq_f32(v99, v99, 1);
    const float32x4_t v175 = vaddq_f32(v136, v130);
    const float32x4_t v176 = vaddq_f32(v98, v153);
    const float32x4_t v177 = vmulq_f32(v_c4, v158);
    const float32x4_t v178 = vmulq_f32(v_c4, v159);
    const float32x4_t v179 = vaddq_f32(v147, v131);
    const float32x4_t v180 = vmulq_f32(v_c4, v170);
    const float32x4_t v181 = vmulq_f32(v_c4, v171);
    const float32x4_t v182 = vmulq_f32(v_c4, v172);
    const float32x4_t v183 = vaddq_f32(v177, v173);
    const float32x4_t v184 = vaddq_f32(v176, v169);
    const float32x4_t v185 = vaddq_f32(v175, v178);
    const float32x4_t v186 = vaddq_f32(v169, v168);
    const float32x4_t v187 = vaddq_f32(v154, v139);
    const float32x4_t v188 = vaddq_f32(v100, v162);
    const float32x4_t v189 = vaddq_f32(v101, v160);
    const float32x4_t v190 = vsubq_f32(v99, v174);
    const float32x4_t v191 = vaddq_f32(v156, v179);
    const float32x4_t v192 = vaddq_f32(v179, v144);
    const float32x4_t v193 = vaddq_f32(v144, v131);
    const float32x4_t v194 = vaddq_f32(v188, v183);
    const float32x4_t v195 = vaddq_f32(v189, v184);
    const float32x4_t v196 = vmulq_f32(v_c4, v190);
    const float32x4_t v197 = vaddq_f32(v187, v180);
    const float32x4_t v198 = vaddq_f32(v183, v181);
    const float32x4_t v199 = vaddq_f32(v184, v185);
    const float32x4_t v200 = vaddq_f32(v185, v186);
    const float32x4_t v201 = vaddq_f32(v186, v182);
    const float32x4_t v202 = vaddq_f32(v99, v174);
    const float32x4_t v203 = vaddq_f32(v168, v157);
    const float32x4_t v204 = vaddq_f32(v195, v194);
    const float32x4_t v205 = vaddq_f32(v199, v194);
    const float32x4_t v206 = vaddq_f32(v199, v197);
    const float32x4_t v207 = vaddq_f32(v200, v197);
    const float32x4_t v208 = vaddq_f32(v195, v202);
    const float32x4_t v209 = vaddq_f32(v200, v198);
    const float32x4_t v210 = vaddq_f32(v201, v198);
    const float32x4_t v211 = vaddq_f32(v201, v196);
    const float32x4_t v212 = vaddq_f32(v181, v177);
    const float32x4_t v213 = vaddq_f32(v182, v203);
    const float32x4_t v214 = vaddq_f32(v203, v178);
    const float32x4_t v215 = vaddq_f32(v178, v157);
    const float32x4_t v216 = vaddq_f32(v177, v157);
    const float32x4_t v217 = vaddq_f32(v213, v196);
    const float32x4_t v218 = vaddq_f32(v213, v212);
    const float32x4_t v219 = vaddq_f32(v214, v212);
    const float32x4_t v220 = vaddq_f32(v214, v180);
    const float32x4_t v221 = vaddq_f32(v215, v180);
    const float32x4_t v222 = vaddq_f32(v215, v177);

    st_bef1(ls, out3 + 0x400u, vgetq_lane_f32(v133, 0));
    st_bef1(ls, out3 + 0x0u, vgetq_lane_f32(v137, 0));
    st_bef1(ls, out3 + 0x200u, vgetq_lane_f32(v135, 0));
    st_bef1(ls, out3 + 0x300u, vgetq_lane_f32(v138, 0));
    st_bef1(ls, out3 + 0x100u, vgetq_lane_f32(v140, 0));
    st_bef1(ls, out4 + 0x0u, vgetq_lane_f32(v137, 0));
    st_bef1(ls, out4 + 0x100u, vgetq_lane_f32(v146, 0));
    st_bef1(ls, out4 + 0x200u, vgetq_lane_f32(v126, 0));
    st_bef1(ls, out4 + 0x300u, vgetq_lane_f32(v118, 0));
    st_bef1(ls, out3 + 0x380u, vgetq_lane_f32(v164, 0));
    st_bef1(ls, out3 + 0x280u, vgetq_lane_f32(v165, 0));
    st_bef1(ls, out3 + 0x180u, vgetq_lane_f32(v166, 0));
    st_bef1(ls, out3 + 0x80u, vgetq_lane_f32(v167, 0));
    st_bef1(ls, out4 + 0x380u, vgetq_lane_f32(v131, 0));
    st_bef1(ls, out4 + 0x80u, vgetq_lane_f32(v191, 0));
    st_bef1(ls, out4 + 0x180u, vgetq_lane_f32(v192, 0));
    st_bef1(ls, out4 + 0x280u, vgetq_lane_f32(v193, 0));
    st_bef1(ls, out3 + 0x340u, vgetq_lane_f32(v204, 0));
    st_bef1(ls, out3 + 0x2C0u, vgetq_lane_f32(v205, 0));
    st_bef1(ls, out3 + 0x240u, vgetq_lane_f32(v206, 0));
    st_bef1(ls, out3 + 0x1C0u, vgetq_lane_f32(v207, 0));
    st_bef1(ls, out3 + 0x40u, vgetq_lane_f32(v211, 0));
    st_bef1(ls, out3 + 0x3C0u, vgetq_lane_f32(v208, 0));
    st_bef1(ls, out3 + 0x140u, vgetq_lane_f32(v209, 0));
    st_bef1(ls, out3 + 0xC0u, vgetq_lane_f32(v210, 0));
    st_bef1(ls, out4 + 0x40u, vgetq_lane_f32(v217, 0));
    st_bef1(ls, out4 + 0xC0u, vgetq_lane_f32(v218, 0));
    st_bef1(ls, out4 + 0x140u, vgetq_lane_f32(v219, 0));
    st_bef1(ls, out4 + 0x1C0u, vgetq_lane_f32(v220, 0));
    st_bef1(ls, out4 + 0x240u, vgetq_lane_f32(v221, 0));
    st_bef1(ls, out4 + 0x2C0u, vgetq_lane_f32(v222, 0));
    st_bef1(ls, out4 + 0x340u, vgetq_lane_f32(v216, 0));
    st_bef1(ls, out4 + 0x3C0u, vgetq_lane_f32(v157, 0));

    ctx->pc = ctx->gpr[0]._u32[0];
    if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
    return 1;
}
