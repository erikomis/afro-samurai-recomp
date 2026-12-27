/* Native routines for the heaviest lifted SPU functions (the Killzone 2 PC
 * port's technique, docs/NATIVE.md of github.com/dodoflump/K2XPC).
 *
 * tools/apply_spu_native.py puts one line at the top of each listed lifted
 * function:
 *
 *     if (afro_spu_native(<id>, ctx, <the lifted function>)) return;
 *
 * afro_spu_native runs the hand-written routine for <id> when it is switched
 * on and the routine accepts the input; the routine leaves the local store
 * and every register a caller reads as the lifted function would, or writes
 * nothing and returns 0 (unusual input), and the lifted body runs.
 *
 *   AFRO_SPU_NATIVE=0           every function lifted (the routines never run)
 *   AFRO_SPU_NATIVE=1           all routines (default once each passed check)
 *   AFRO_SPU_NATIVE=skin,reverb only those
 *   AFRO_SPU_NATIVE=check       both run on the same input, the lifted result
 *                               is kept, and every 10 s a line says how many
 *                               calls differed (local store or registers) and
 *                               the first differing offset. Slow: a copy of
 *                               the whole context per call. The picture and
 *                               sound are the lifted function's.
 *   PS3RECOMP_AB_KNOB=AFRO_SPU_NATIVE  in-run A/B (port/afro_heat.cpp sets
 *                               g_afro_spu_native_ab from the A/B half).
 *
 * The routines themselves are in port/native/ (weak stubs here: a build
 * without them runs every function lifted). */
#include "spu_context.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { AFRO_NATIVE_SKIN = 0, AFRO_NATIVE_REVERB = 1, AFRO_NATIVE_N };
static const char* const k_names[AFRO_NATIVE_N] = { "skin", "reverb" };

/* The routines: 1 done, 0 nothing written. Weak references: a build without
 * port/native/ links, the pointer is null and the function stays lifted. */
extern int afro_native_skin_8b2b(spu_context* ctx) __attribute__((weak));
extern int afro_native_reverb_0017(spu_context* ctx) __attribute__((weak));
typedef int (*afro_native_fn)(spu_context*);
static afro_native_fn k_fns[AFRO_NATIVE_N];

/* port/afro_heat.cpp's A/B half (1 outside an A/B run). Read without a clock. */
__attribute__((visibility("hidden"))) int g_afro_spu_native_ab = 1;

static int s_mode = -1;          /* 0 off, 1 on, 2 check */
static unsigned s_wanted;        /* bit per routine */
static void native_init(void)
{
    const char* e = getenv("AFRO_SPU_NATIVE");
    unsigned want = (1u << AFRO_NATIVE_N) - 1u;
    int mode = 0;                /* off until each routine has passed check on the tablet */
    if (e && *e) {
        if (!strcmp(e, "0")) { mode = 0; }
        else if (!strcmp(e, "1")) { mode = 1; }
        else if (!strncmp(e, "check", 5)) { mode = 2; }
        else {
            mode = 1; want = 0;
            for (int i = 0; i < AFRO_NATIVE_N; i++) if (strstr(e, k_names[i])) want |= 1u << i;
        }
    }
    k_fns[AFRO_NATIVE_SKIN] = afro_native_skin_8b2b;
    k_fns[AFRO_NATIVE_REVERB] = afro_native_reverb_0017;
    for (int i = 0; i < AFRO_NATIVE_N; i++) if (!k_fns[i]) want &= ~(1u << i);
    s_wanted = want;
    __atomic_store_n(&s_mode, mode, __ATOMIC_RELEASE);
    fprintf(stderr, "[spu-native] %s (skin %s, reverb %s; routines %s/%s)\n",
            mode == 0 ? "off" : mode == 1 ? "on" : "check",
            (want & 1u) ? "yes" : "no", (want & 2u) ? "yes" : "no",
            k_fns[0] ? "linked" : "absent", k_fns[1] ? "linked" : "absent");
}

/* Check mode: per routine, calls compared / differing / given up. */
static _Thread_local int t_in_check;
static unsigned long long s_n[AFRO_NATIVE_N], s_diff[AFRO_NATIVE_N], s_gave[AFRO_NATIVE_N];
static int s_first_off[AFRO_NATIVE_N];
static unsigned long long s_t0;

#include <time.h>
static unsigned long long now_ms(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000ull + (unsigned long long)t.tv_nsec / 1000000ull;
}

static void check_report(void)
{
    const unsigned long long t = now_ms();
    if (!s_t0) { s_t0 = t; return; }
    if (t - s_t0 < 10000ull) return;
    s_t0 = t;
    for (int i = 0; i < AFRO_NATIVE_N; i++)
        if (__atomic_load_n(&s_n[i], __ATOMIC_RELAXED))
            fprintf(stderr, "[spu-native] check %s: %llu calls, %llu differ (first at %d), %llu given up\n",
                    k_names[i], s_n[i], s_diff[i], s_first_off[i], s_gave[i]);
}

int afro_spu_native(int id, spu_context* ctx, void (*lifted)(spu_context*))
{
    int mode = __atomic_load_n(&s_mode, __ATOMIC_ACQUIRE);
    if (__builtin_expect(mode < 0, 0)) { native_init(); mode = s_mode; }
    if (mode == 0 || t_in_check || (unsigned)id >= AFRO_NATIVE_N || !(s_wanted & (1u << id))) return 0;
    if (mode == 1)
        return __atomic_load_n(&g_afro_spu_native_ab, __ATOMIC_RELAXED) ? k_fns[id](ctx) : 0;

    /* Check: the native routine on a copy, the lifted function on ctx (kept). */
    spu_context* copy = (spu_context*)malloc(sizeof *copy);
    if (!copy) return 0;
    memcpy(copy, ctx, sizeof *copy);
    copy->ls = copy->ls_store + (ctx->ls - ctx->ls_store);   /* a job's LS is its own store */
    const int done = ctx->ls == ctx->ls_store ? k_fns[id](copy) : 0;
    t_in_check = 1;
    lifted(ctx);
    t_in_check = 0;
    __atomic_fetch_add(&s_n[id], 1ull, __ATOMIC_RELAXED);
    if (!done) {
        __atomic_fetch_add(&s_gave[id], 1ull, __ATOMIC_RELAXED);
    } else {
        int off = -1;
        if (memcmp(copy->ls_store, ctx->ls_store, SPU_LS_SIZE)) {
            for (int o = 0; o < SPU_LS_SIZE; o++) if (copy->ls_store[o] != ctx->ls_store[o]) { off = o; break; }
        } else if (memcmp(copy->gpr, ctx->gpr, sizeof ctx->gpr)) {
            for (int r = 0; r < 128; r++) if (memcmp(&copy->gpr[r], &ctx->gpr[r], 16)) { off = 0x40000 + r; break; }
        }
        if (off >= 0) {
            if (__atomic_fetch_add(&s_diff[id], 1ull, __ATOMIC_RELAXED) == 0) s_first_off[id] = off;
        }
    }
    free(copy);
    check_report();
    return 1;   /* the lifted function already ran on ctx */
}
