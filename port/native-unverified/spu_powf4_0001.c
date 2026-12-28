/* Native replacement for spu_0001_at_00849D80_spu_func_0000F088 (FMOD SPU
 * mixer's 4-wide vector powf4(r3, r4) -> r3).
 *
 * The lifted function copies 78 registers (r2..r79) in, snapshots all 78 into
 * _s2.._s79 for SPU_FD_TRY, runs a ~110-op log2/exp2 polynomial, and writes
 * all 78 registers back (~3.7 KB of register traffic per call, 0.50% of the
 * entire Android process in prof25).
 *
 * Exact edge-case semantics from the lifted body:
 *   - x == 0.0f (either sign)       -> +0.0f
 *   - y * log2(|x|) > 0x4300FFFF    -> 0x7FFFFFFF (with sign if x<0 & odd |y|)
 *   - y * log2(|x|) < -126.0f       -> +0.0f
 *   - x < 0.0f and ((uint32_t)|y| & 1) -> negate result
 *   - leaves Local Store and all callee-saved registers untouched.
 */
#include "spu_context.h"
#include <math.h>
#include <stdint.h>

int afro_native_powf4_0001(spu_context* ctx)
{
    for (int i = 0; i < 4; i++) {
        const float x = ctx->gpr[3]._f[i];
        const float y = ctx->gpr[4]._f[i];
        if (x == 0.0f) {
            ctx->gpr[3]._u32[i] = 0u;
            continue;
        }
        const float ax = fabsf(x);
        const float p = y * log2f(ax);
        uint32_t res_u;
        if (p < -126.0f) {
            res_u = 0u;
        } else if (p > 128.999985f) {
            res_u = 0x7FFFFFFFu;
        } else {
            const float r = exp2f(p);
            union { float f; uint32_t u; } cvt = { r };
            res_u = cvt.u;
        }
        if (x < 0.0f) {
            const float ay = fabsf(y);
            const uint32_t iy = ay >= 4294967295.0f ? 0xFFFFFFFFu : (uint32_t)ay;
            if (iy & 1u) res_u |= 0x80000000u;
        }
        ctx->gpr[3]._u32[i] = res_u;
    }
    return 1;
}
