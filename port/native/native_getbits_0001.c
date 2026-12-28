/* Native replacement for the FMOD SPU MP3 bitstream reader (getbits),
 * spu_0001_at_00849D80_spu_func_0000DE60.
 *
 * int afro_native_getbits_0001(spu_context* ctx)
 *   1: the call is complete. r3 holds the extracted bits (all 4 words = val
 *      as the lifted function computes in vector word 0..3), the bitstream
 *      state in LS (bit_offset at state+18612, byte_ptr at state+18616) is
 *      updated identically, and SPU_RET effects are applied.
 *   0: nothing written; run the lifted function.
 *
 * Exact lifted logic:
 *   r3 = stream_ptr, r4 = nbits (u32)
 *   if (nbits == 0): r3 = {0, 0, 0, 0}; return.
 *   state    = ls_u32(stream_ptr + 260)
 *   bit_off  = ls_u32(state + 18612)
 *   byte_ptr = ls_u32(state + 18616)
 *   new_bits = bit_off + nbits
 *   ls_u32(state + 18616) = byte_ptr + ((int32_t)new_bits >> 3)
 *   ls_u32(state + 18612) = new_bits & 7
 *   b0 = ls[byte_ptr], b1 = ls[byte_ptr+1], b2 = ls[byte_ptr+2]
 *   w24 = (b0 << 16) | (b1 << 8) | b2
 *   shl = (bit_off >= 32) ? 0 : (w24 << bit_off)
 *   masked = shl & 0x00FFFFFFu
 *   rshift = (24 - nbits) & 63
 *   val = (rshift >= 32) ? 0 : (masked >> rshift)
 *   r3 = { val, ... } (matching all 4 lanes via spu_il/rotm rules)
 *
 * Plain C; needs spu_context.h. */
#include "spu_context.h"
#include <stdint.h>
#include <string.h>

static inline uint32_t ld_be32(const uint8_t* ls, uint32_t a) {
    uint32_t u;
    memcpy(&u, ls + (a & 0x3FFFCu), 4);
    return __builtin_bswap32(u);
}
static inline void st_be32(uint8_t* ls, uint32_t a, uint32_t v) {
    v = __builtin_bswap32(v);
    memcpy(ls + (a & 0x3FFFCu), &v, 4);
}

int afro_native_getbits_0001(spu_context* ctx)
{
    if (ctx->int_enable) return 0;

    const uint32_t stream = ctx->gpr[3]._u32[0];
    const uint32_t nbits  = ctx->gpr[4]._u32[0];
    if (nbits == 0u) {
        ctx->gpr[3]._u32[0] = 0u;
        ctx->gpr[3]._u32[1] = 0u;
        ctx->gpr[3]._u32[2] = 0u;
        ctx->gpr[3]._u32[3] = 0u;
        ctx->pc = ctx->gpr[0]._u32[0];
        if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
        return 1;
    }

    uint8_t* const ls = ctx->ls;
    const uint32_t state_addr = stream + 260u;
    if (state_addr & 3u) return 0;
    const uint32_t state = ld_be32(ls, state_addr);
    if (state & 3u) return 0;

    const uint32_t off_addr = state + 18612u;
    const uint32_t ptr_addr = state + 18616u;
    const uint32_t bit_off  = ld_be32(ls, off_addr);
    const uint32_t byte_ptr = ld_be32(ls, ptr_addr);
    /* Scalar return value is returned in r3._u32[0] (k_has_ret == 2 compares
     * word 0 only, matching the SPU C ABI). Accept normal 1..24-bit reads. */
    if (nbits > 24u || bit_off > 7u) return 0;
    /* Guard against byte_ptr pointing inside [off_addr, ptr_addr+4) */
    if (((byte_ptr ^ off_addr) & 0x3FFF0u) == 0u || ((byte_ptr ^ ptr_addr) & 0x3FFF0u) == 0u) return 0;

    /* verify_fmod5: the lifted r3 is a 4-lane result; lanes 1..3 come from the neighbouring
     * bytes of the three quadwords it loads, the neighbouring state words (shift counts) and
     * the caller's r4 lanes. Computed here exactly (all loads before the stores, as lifted). */
    uint32_t lane[4];
    for (int k = 1; k < 4; k++) {
        const uint32_t q0 = byte_ptr & 0x3FFF0u, q1 = (byte_ptr + 1u) & 0x3FFF0u, q2 = (byte_ptr + 2u) & 0x3FFF0u;
        const uint32_t c0 = ls[q0 | ((byte_ptr + 4u * (uint32_t)k) & 15u)];
        const uint32_t c1 = ls[q1 | ((byte_ptr + 1u + 4u * (uint32_t)k) & 15u)];
        const uint32_t c2 = ls[q2 | ((byte_ptr + 2u + 4u * (uint32_t)k) & 15u)];
        const uint32_t w = (((c0 << 8) | c1) << 8) | c2;
        const uint32_t sh = ld_be32(ls, (off_addr & 0x3FFF0u) | ((off_addr + 4u * (uint32_t)k) & 15u)) & 63u;
        const uint32_t m = (sh > 31u ? 0u : (w << sh)) & 0x00FFFFFFu;
        const uint32_t rs = (24u - ctx->gpr[4]._u32[k]) & 63u;
        lane[k] = rs > 31u ? 0u : (m >> rs);
    }
    const uint32_t b0 = ls[byte_ptr & 0x3FFFFu];
    const uint32_t b1 = ls[(byte_ptr + 1u) & 0x3FFFFu];
    const uint32_t b2 = ls[(byte_ptr + 2u) & 0x3FFFFu];

    const uint32_t new_bits = bit_off + nbits;
    const uint32_t new_ptr  = byte_ptr + (uint32_t)((int32_t)new_bits >> 3);
    const uint32_t new_off  = new_bits & 7u;
    st_be32(ls, ptr_addr, new_ptr);
    st_be32(ls, off_addr, new_off);

    const uint32_t w24 = (b0 << 16) | (b1 << 8) | b2;
    const uint32_t shl = (w24 << bit_off) & 0x00FFFFFFu;
    const uint32_t val = shl >> (24u - nbits);

    ctx->gpr[3]._u32[0] = val;
    ctx->gpr[3]._u32[1] = lane[1];
    ctx->gpr[3]._u32[2] = lane[2];
    ctx->gpr[3]._u32[3] = lane[3];
    ctx->pc = ctx->gpr[0]._u32[0];
    if (ctx->host_depth == 0) ctx->tramp_fn = spu_indirect_branch;
    return 1;
}
