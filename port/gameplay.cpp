/* Optional gameplay settings (the roadmap's "Design do jogo"): each one is off
 * unless its variable is set, and the game plays as on the PS3 without them.
 *
 *   AFRO_DAMAGE_DEALT=<percent>  damage Afro's hits do to everyone else
 *                                (default 100; 0-1000)
 *   AFRO_DAMAGE_TAKEN=<percent>  damage Afro takes (default 100; 0-1000).
 *                                Needs the AddHealth hook in the lift
 *                                (tools/apply_ppu_hooks.py), else it says so
 *                                and does nothing.
 *   AFRO_CAMERA_DISTANCE=<percent>  the chase camera's distance from Afro
 *                                (default 100; 50-250)
 *
 * Where the numbers go (mapped 2026-12-08 and 2026-12-23, ROADMAP "Design do
 * jogo"):
 *  - The per-frame hit processing (func_002433D8) hands a hit on any
 *    character but the player to that character's virtual at vtable +0xE4:
 *    func_002249C0(this, target r4, damage f1) for afro::Character and
 *    afro::Player. Nothing calls it directly (every call goes through
 *    ps3_indirect_call), so a wrapper registered over its address sees every
 *    one of them.
 *  - A hit on the player goes through direct calls to
 *    AddHealth(component r3, delta f1) (func_005E5358, 0x24543C among
 *    others). A direct call cannot be redirected at run time, so
 *    tools/apply_ppu_hooks.py puts afro_hook_add_health(ctx) at the top of
 *    the lifted AddHealth. Only negative deltas (damage) are scaled; pickups
 *    and regeneration are not touched.
 */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "ppu_recomp.h"

extern "C" void ppu_register_function(uint64_t addr, void (*fn)(ppu_context*));

namespace {
constexpr uint32_t kPlayerVtable = 0x008C04A8u;   /* afro::Player */
constexpr uint32_t kChaseCamVtable = 0x008A2F50u; /* afro::ChaseCamera */
double s_dealt = 1.0, s_taken = 1.0;
bool   s_taken_on = false;

double pct_env(const char* name, double* out)
{
    const char* e = getenv(name);
    if (!e || !*e) return 0;
    double v = atof(e);
    if (v < 0) v = 0;
    if (v > 1000) v = 1000;
    *out = v / 100.0;
    return 1;
}

uint32_t guest_u32(uint32_t ea)
{
    uint32_t v;
    memcpy(&v, vm_base + ea, 4);
    return __builtin_bswap32(v);
}

void guest_f32_set(uint32_t ea, float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    v = __builtin_bswap32(v);
    memcpy(vm_base + ea, &v, 4);
}
float guest_f32(uint32_t ea)
{
    const uint32_t v = guest_u32(ea);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

/* AFRO_CAMERA_DISTANCE. The chase camera (afro::ChaseCamera, its update
 * func_001999B8 at vtable slot 7, reached only through ps3_indirect_call)
 * keeps the distance it wants from Afro in spherical form at +0x100
 * (radius, yaw at +0x104, pitch at +0x108). Each update sets the radius to a
 * spring (the object at +0x1F4) settling on the base distance at +0x1B8
 * (3.55 in the village), plus |pitch x +0x1CC| (3.5): looking down pulls
 * the camera back. Collision then shortens the real distance (+0xC0).
 * Measured 2026-12-23: base 5.0 gave a wanted radius of 5.34 and a real one
 * of 5.4-5.8 (3.9 before). The wrapper scales the base and the pitch factor
 * before each update; a value the game writes there itself (a new camera
 * setting) is taken as the new original. */
constexpr int kCamSlots = 8;
struct CamBase { uint32_t ea; float base, pitchk, wrote_base, wrote_pitchk; };
CamBase s_cam[kCamSlots];
double s_cam_scale = 1.0;

void chase_camera_update_wrap(ppu_context* ctx)
{
    const uint32_t cam = (uint32_t)ctx->gpr[3];
    if (cam && guest_u32(cam) == kChaseCamVtable) {
        CamBase* c = nullptr;
        for (auto& e : s_cam) if (e.ea == cam) { c = &e; break; }
        if (!c) for (auto& e : s_cam) if (!e.ea) { c = &e; c->ea = cam; c->wrote_base = c->wrote_pitchk = -1.0f; break; }
        if (c) {
            const float b = guest_f32(cam + 0x1B8), k = guest_f32(cam + 0x1CC);
            if (b != c->wrote_base) c->base = b;       /* the game's own value */
            if (k != c->wrote_pitchk) c->pitchk = k;
            c->wrote_base = (float)(c->base * s_cam_scale);
            c->wrote_pitchk = (float)(c->pitchk * s_cam_scale);
            guest_f32_set(cam + 0x1B8, c->wrote_base);
            guest_f32_set(cam + 0x1CC, c->wrote_pitchk);
        }
    }
    func_001999B8(ctx);
}

/* func_002249C0 with the damage of a hit on anyone but the player scaled. */
void damage_dealt_wrap(ppu_context* ctx)
{
    const uint32_t target = (uint32_t)ctx->gpr[4];
    if (target && guest_u32(target) != kPlayerVtable)
        ctx->fpr[1] = (double)(float)(ctx->fpr[1] * s_dealt);
    func_002249C0(ctx);
}
}  // namespace

/* Called by the lifted AddHealth (func_005E5358) before its first
 * instruction, once tools/apply_ppu_hooks.py has put the call there. */
extern "C" void afro_hook_add_health(ppu_context* ctx)
{
    if (s_taken_on && ctx->fpr[1] < 0.0)
        ctx->fpr[1] = (double)(float)(ctx->fpr[1] * s_taken);
}
/* "AFRO_DAMAGE_TAKEN_HOOK" in a lift with the hook (the hooked chunk defines
 * it, and the launcher looks for that text in the build), "" otherwise. */
extern "C" __attribute__((weak)) const char afro_hook_add_health_present[] = "";

void afro_gameplay_register(void)
{
    if (pct_env("AFRO_DAMAGE_DEALT", &s_dealt) && s_dealt != 1.0) {
        ppu_register_function(0x002249C0u, damage_dealt_wrap);
        printf("[gameplay] damage dealt %.0f%%\n", s_dealt * 100.0);
    }
    if (pct_env("AFRO_CAMERA_DISTANCE", &s_cam_scale) && s_cam_scale != 1.0) {
        if (s_cam_scale < 0.5) s_cam_scale = 0.5;
        if (s_cam_scale > 2.5) s_cam_scale = 2.5;
        ppu_register_function(0x001999B8u, chase_camera_update_wrap);
        printf("[gameplay] chase camera distance %.0f%%\n", s_cam_scale * 100.0);
    }
    if (pct_env("AFRO_DAMAGE_TAKEN", &s_taken) && s_taken != 1.0) {
        s_taken_on = true;
        if (afro_hook_add_health_present[0])
            printf("[gameplay] damage taken %.0f%%\n", s_taken * 100.0);
        else
            printf("[gameplay] AFRO_DAMAGE_TAKEN: this build's lift has no AddHealth hook "
                   "(tools/apply_ppu_hooks.py), so nothing changes\n");
    }
}
