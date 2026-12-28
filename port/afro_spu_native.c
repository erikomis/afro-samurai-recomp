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
 *   AFRO_SPU_NATIVE_CHECK_CAP=N checked calls per routine per second in check
 *                               mode (default 1000, 0 = every call)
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

enum { AFRO_NATIVE_SKIN = 0, AFRO_NATIVE_REVERB = 1, AFRO_NATIVE_SKIN2 = 2, AFRO_NATIVE_SKIN3 = 3, AFRO_NATIVE_POWF4 = 4, AFRO_NATIVE_MIX8 = 5, AFRO_NATIVE_SYNTH = 6, AFRO_NATIVE_DCT64 = 7, AFRO_NATIVE_RESAMP = 8, AFRO_NATIVE_GETBITS = 9, AFRO_NATIVE_BIQUAD = 10, AFRO_NATIVE_SKIN4 = 11, AFRO_NATIVE_MIX8_8 = 12, AFRO_NATIVE_N };
static const char* const k_names[AFRO_NATIVE_N] = { "skin", "reverb", "skin2", "skin3", "powf4", "mix8", "synth", "dct64", "resamp", "getbits", "biquad", "skin4", "mix8_8" };
/* Dead stack frame below r1 on entry that each lifted function uses for spills
 * and callee-saved backups; a native routine leaves it untouched. */
static const uint32_t k_stack_frame[AFRO_NATIVE_N] = { 0x380u, 0x4930u, 0x4E0u, 0x270u, 0u, 0u, 0x270u, 0x120u, 0u, 0u, 0x240u, 0x320u, 0u };
/* Check mode runs the native routine on a copy of ctx, but DMA it issues goes to
 * the real main memory, before the lifted call reads it again: a routine that
 * DMAs (the reverb: delay lines in main memory) cannot be checked that way and
 * would disturb the sound. Those stay lifted in check mode; their proof is the
 * two-world Mac harness (docs/native/). */
static const unsigned char k_device_check[AFRO_NATIVE_N] = { 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
/* Return value in r3: 0 = void (r3 dead), 1 = full 16-byte r3, 2 = scalar word 0 (r3._u32[0]). */
static const unsigned char k_has_ret[AFRO_NATIVE_N] = { 1, 0, 1, 1, 1, 1, 0, 0, 0, 1, 1, 1, 0 };   /* getbits: all four r3 lanes, as the lifted code leaves them */

/* The routines: 1 done, 0 nothing written, -1 absent stub (falls back to
 * lifted and clears its bit so check mode never copies ctx for it). Weak
 * definitions here let every platform (Android ELF and macOS Mach-O) link
 * cleanly even when only a subset of port/native/ routines exists. */
__attribute__((weak)) int afro_native_skin_8b2b(spu_context* ctx)   { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_reverb_0017(spu_context* ctx) { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_skin2_8b2b(spu_context* ctx)  { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_skin3_8b2b(spu_context* ctx)  { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_powf4_0001(spu_context* ctx)  { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_mix8_3a50(spu_context* ctx)   { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_synth_0001(spu_context* ctx)  { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_dct64_0001(spu_context* ctx)  { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_resamp_0001(spu_context* ctx) { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_getbits_0001(spu_context* ctx){ (void)ctx; return -1; }
__attribute__((weak)) int afro_native_biquad_0011(spu_context* ctx) { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_skin4_8b2b(spu_context* ctx)  { (void)ctx; return -1; }
__attribute__((weak)) int afro_native_mix8_38e0(spu_context* ctx)   { (void)ctx; return -1; }
typedef int (*afro_native_fn)(spu_context*);
static afro_native_fn k_fns[AFRO_NATIVE_N];

/* port/afro_heat.cpp's A/B half (1 outside an A/B run) and per-frame skinning
 * call counter (for [spike] attribution). Read/updated without locks. */
__attribute__((visibility("hidden"))) int g_afro_spu_native_ab = 1;
__attribute__((visibility("hidden"))) unsigned long long g_afro_skin_calls = 0;

static int s_mode = -1;          /* 0 off, 1 on, 2 check */
static unsigned s_check_cap = 1000u;   /* checked calls per routine per second (0: all) */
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
            /* comma-separated names, each matched whole ("skin" is not "skin2") */
            for (const char* p = e; *p; ) {
                const size_t n = strcspn(p, ",");
                for (int i = 0; i < AFRO_NATIVE_N; i++)
                    if (strlen(k_names[i]) == n && !strncmp(p, k_names[i], n)) want |= 1u << i;
                p += n + (p[n] == ',');
            }
        }
    }
    k_fns[AFRO_NATIVE_SKIN] = afro_native_skin_8b2b;
    k_fns[AFRO_NATIVE_REVERB] = afro_native_reverb_0017;
    k_fns[AFRO_NATIVE_SKIN2] = afro_native_skin2_8b2b;
    k_fns[AFRO_NATIVE_SKIN3] = afro_native_skin3_8b2b;
    k_fns[AFRO_NATIVE_POWF4] = afro_native_powf4_0001;
    k_fns[AFRO_NATIVE_MIX8] = afro_native_mix8_3a50;
    k_fns[AFRO_NATIVE_SYNTH] = afro_native_synth_0001;
    k_fns[AFRO_NATIVE_DCT64] = afro_native_dct64_0001;
    k_fns[AFRO_NATIVE_RESAMP] = afro_native_resamp_0001;
    k_fns[AFRO_NATIVE_GETBITS] = afro_native_getbits_0001;
    k_fns[AFRO_NATIVE_BIQUAD] = afro_native_biquad_0011;
    k_fns[AFRO_NATIVE_SKIN4] = afro_native_skin4_8b2b;
    k_fns[AFRO_NATIVE_MIX8_8] = afro_native_mix8_38e0;
    for (int i = 0; i < AFRO_NATIVE_N; i++) if (!k_fns[i]) want &= ~(1u << i);
    s_wanted = want;
    const char* cap = getenv("AFRO_SPU_NATIVE_CHECK_CAP");
    if (cap && *cap) s_check_cap = (unsigned)strtoul(cap, NULL, 10);
    __atomic_store_n(&s_mode, mode, __ATOMIC_RELEASE);
    fprintf(stderr, "[spu-native] %s (skin %s, skin2 %s, skin3 %s, skin4 %s, powf4 %s, mix8 %s, mix8_8 %s, synth %s, dct64 %s, resamp %s, getbits %s, biquad %s, reverb %s)\n",
            mode == 0 ? "off" : mode == 1 ? "on" : "check",
            (want & (1u << AFRO_NATIVE_SKIN)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_SKIN2)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_SKIN3)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_SKIN4)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_POWF4)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_MIX8)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_MIX8_8)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_SYNTH)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_DCT64)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_RESAMP)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_GETBITS)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_BIQUAD)) ? "yes" : "no",
            (want & (1u << AFRO_NATIVE_REVERB)) ? "yes" : "no");
}

/* Check mode: per routine, calls compared / differing / given up. */
static _Thread_local int t_in_check;
static unsigned long long s_n[AFRO_NATIVE_N], s_diff[AFRO_NATIVE_N], s_gave[AFRO_NATIVE_N];
static int s_first_off[AFRO_NATIVE_N];
static unsigned long long s_t0;
static unsigned long long s_win[AFRO_NATIVE_N];
static unsigned s_win_n[AFRO_NATIVE_N];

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
    if (id == AFRO_NATIVE_SKIN || id == AFRO_NATIVE_SKIN2 ||
        id == AFRO_NATIVE_SKIN3 || id == AFRO_NATIVE_SKIN4)
        __atomic_fetch_add(&g_afro_skin_calls, 1ull, __ATOMIC_RELAXED);
    int mode = __atomic_load_n(&s_mode, __ATOMIC_ACQUIRE);
    if (__builtin_expect(mode < 0, 0)) { native_init(); mode = s_mode; }
    if (mode == 0 || (unsigned)id >= AFRO_NATIVE_N || !(s_wanted & (1u << id))) return 0;
    if (mode == 1) {
        if (!__atomic_load_n(&g_afro_spu_native_ab, __ATOMIC_RELAXED)) return 0;
        const int r = k_fns[id](ctx);
        if (r < 0) { s_wanted &= ~(1u << id); return 0; }
        return r;
    }
    /* Only mode == 2 (check) touches _Thread_local t_in_check, keeping
     * __tlsdesc_dynamic completely off the hot path in a dlopen'd libmain.so. */
    if (t_in_check) return 0;
    if (!k_device_check[id]) {
        static unsigned s_told;
        if (!(__atomic_fetch_or(&s_told, 1u << id, __ATOMIC_RELAXED) & (1u << id)))
            fprintf(stderr, "[spu-native] check %s: not checkable on the device (DMA), stays lifted\n", k_names[id]);
        return 0;
    }

    /* At most s_check_cap checked calls per routine per second (a copy and two
     * 256 KB compares each: powf4 alone is called ~10^5 times a second); the
     * other calls just run lifted. AFRO_SPU_NATIVE_CHECK_CAP=0: every call. */
    if (s_check_cap) {
        const unsigned long long t = now_ms() / 1000ull;
        if (__atomic_load_n(&s_win[id], __ATOMIC_RELAXED) != t) {
            __atomic_store_n(&s_win[id], t, __ATOMIC_RELAXED);
            __atomic_store_n(&s_win_n[id], 0u, __ATOMIC_RELAXED);
        }
        if (__atomic_fetch_add(&s_win_n[id], 1u, __ATOMIC_RELAXED) >= s_check_cap) return 0;
    }

    /* Check: the native routine on a copy, the lifted function on ctx (kept). */
    uint32_t sp_entry = ctx->gpr[1]._u32[0] & (SPU_LS_SIZE - 1u);
    if (sp_entry == 0) sp_entry = SPU_LS_SIZE;   /* sp 0x40000: the frame is the LS top, not [0, ...) */
    spu_context* copy = (spu_context*)malloc(sizeof *copy);
    if (!copy) return 0;
    memcpy(copy, ctx, sizeof *copy);
    copy->ls = copy->ls_store + (ctx->ls - ctx->ls_store);   /* a job's LS is its own store */
    const int done = ctx->ls == ctx->ls_store ? k_fns[id](copy) : 0;
    if (done < 0) {
        free(copy);
        s_wanted &= ~(1u << id);
        return 0;
    }
    t_in_check = 1;
    lifted(ctx);
    t_in_check = 0;
    __atomic_fetch_add(&s_n[id], 1ull, __ATOMIC_RELAXED);
    if (!done) {
        __atomic_fetch_add(&s_gave[id], 1ull, __ATOMIC_RELAXED);
    } else {
        int off = -1;
        /* Skip the callee's dead stack frame [sp_lo, sp_entry) below SP. */
        const uint32_t frame = k_stack_frame[id];
        const uint32_t sp_lo = sp_entry > frame ? sp_entry - frame : 0u;
        if (sp_lo > 0 && memcmp(copy->ls_store, ctx->ls_store, sp_lo)) {
            for (uint32_t o = 0; o < sp_lo; o++) if (copy->ls_store[o] != ctx->ls_store[o]) { off = (int)o; break; }
        }
        if (off < 0 && sp_entry < SPU_LS_SIZE &&
            memcmp(copy->ls_store + sp_entry, ctx->ls_store + sp_entry, SPU_LS_SIZE - sp_entry)) {
            for (uint32_t o = sp_entry; o < SPU_LS_SIZE; o++)
                if (copy->ls_store[o] != ctx->ls_store[o]) { off = (int)o; break; }
        }
        if (off < 0) {
            /* Only ABI-live registers: LR (r0), SP (r1), return value (r3 if
             * non-void: 1 = full 16B, 2 = scalar word 0), and callee-saved
             * r80..r127. Caller-saved r2, r4..r79 (and r3 for void) are dead. */
            if (memcmp(&copy->gpr[0], &ctx->gpr[0], 16)) off = 0x40000 + 0;
            else if (memcmp(&copy->gpr[1], &ctx->gpr[1], 16)) off = 0x40000 + 1;
            else if (k_has_ret[id] == 1 && memcmp(&copy->gpr[3], &ctx->gpr[3], 16)) off = 0x40000 + 3;
            else if (k_has_ret[id] == 2 && copy->gpr[3]._u32[0] != ctx->gpr[3]._u32[0]) off = 0x40000 + 3;
            for (int r = 80; off < 0 && r < 128; r++)
                if (memcmp(&copy->gpr[r], &ctx->gpr[r], 16)) { off = 0x40000 + r; break; }
        }
        if (off >= 0) {
            if (__atomic_fetch_add(&s_diff[id], 1ull, __ATOMIC_RELAXED) == 0) s_first_off[id] = off;
        }
    }
    free(copy);
    check_report();
    return 1;   /* the lifted function already ran on ctx */
}
