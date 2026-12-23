/*
 * Afro Samurai recomp, Android: clocks, heat and frame pacing.
 *
 * The owner's goal (2026-12-22): a steady 30 where it is within reach, and
 * less heat on every port (100-105 C on the tablet is not acceptable), with
 * no graphics cuts. The other ports on the same tablet boost everything: GPU
 * clock held, one ADPF session of every thread with a target under the frame,
 * 1 us timer slack for the whole process. This file starts from the opposite
 * end, after the shared report
 * /Users/Shared/r1android/research/reports/android-cpu-heat-ideas-2026-12-22.md
 * (sections 0-4, 10, 11). Every item has its own switch for an A/B; the
 * values below are the defaults, none measured on Afro yet:
 *
 *   AFRO_ADRENO_TURBO=1     hold the GPU clock (KGSL_PROP_PWRCTRL). Default
 *                           off: the GPU needs a fraction of the frame and
 *                           shares the SoC's thermal budget with the CPU.
 *   AFRO_ADPF=0             no performance-hint sessions at all.
 *   AFRO_ADPF_TARGET_MS     the critical session's target (main.cpp), 33.3:
 *                           the real 30 fps period, not 85% of it.
 *   AFRO_ADPF_ACTUAL=wall   report the wall time between presents (the other
 *                           ports' way) instead of the main PPU thread's CPU
 *                           time over the frame, which keeps waits from
 *                           reading as work.
 *   AFRO_ADPF_WD2=0         plain reportActualWorkDuration instead of
 *                           reportActualWorkDuration2 (API 35: start, total,
 *                           CPU and GPU parts; the GPU part from the Vulkan
 *                           backend's timestamps, rsx_vk_gpu_frame_ns, with
 *                           PS3RECOMP_VK_GPU_TIME=1, set in afro_android.cpp).
 *   AFRO_ADPF_HELPERS       where the toolkit's other workers (SPU, audio,
 *                           I/O, shader compiles: host_worker_qos.h) go:
 *                           efficient (default): a second session with
 *                             setPreferPowerEfficiency (API 35), and their
 *                             timer slack back to Android's default;
 *                           critical: the critical session with 1 us slack
 *                             (the other ports' setup);
 *                           off: no session, default slack.
 *                           AFRO_ADPF_ALL=1 is the old spelling of critical.
 *   AFRO_LOAD_HINTS=0       no notifyWorkloadSpike/Reset (API 36) around
 *                           loads. A load is a present gap over 300 ms; it
 *                           ends after 10 presents under 100 ms apart.
 *   AFRO_GAME_STATE=0       no GameManager.setGameState (API 33) for the same
 *                           load / gameplay edges.
 *   AFRO_THERMAL=0          no thermal headroom check. Once a second the
 *                           forecast headroom 10 s ahead (AThermal, API 31;
 *                           1.0 = severe throttling) is read; at or above
 *                           AFRO_THERMAL_EASE (0.85) the critical target is
 *                           raised by AFRO_THERMAL_EASE_PCT (10%) so the
 *                           governor stops pushing clocks before the throttle
 *                           cuts them; below 0.75 it goes back.
 *   AFRO_FPS_VOTE           auto (default): vote 30 Hz on the surface while
 *                           the game holds 30 (2 s at 29.5 or more), clear the
 *                           vote when it falls under 27.5 for 2 s; a number:
 *                           always that rate; 0: never.
 *   AFRO_PRESENT=mailbox    the backend's MAILBOX present (no vsync wait)
 *                           instead of FIFO (PS3_VSYNC=1, set in
 *                           afro_android.cpp): Qualcomm calls MAILBOX a heat
 *                           cost for no benefit when the game holds its rate.
 *
 * Core pinning is not used: it measured worse on this SoC in the Resistance 2
 * port (8.5 against 12.5 fps).
 */
#include <SDL2/SDL.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <mutex>

/* The Vulkan backend's GPU time of the last measured frame (toolkit, with
 * PS3RECOMP_VK_GPU_TIME=1); weak, so a toolkit without it links too. */
extern "C" __attribute__((weak)) int64_t rsx_vk_gpu_frame_ns(void);

namespace {

bool env_is(const char* name, const char* value)
{
    const char* e = getenv(name);
    return e && strcasecmp(e, value) == 0;
}

bool env_off(const char* name)
{
    return env_is(name, "0") || env_is(name, "off");
}

double env_num(const char* name, double def)
{
    const char* e = getenv(name);
    return e && *e ? atof(e) : def;
}

int64_t mono_ns()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* ---------------------------------------------------------------------------
 * Adreno turbo
 * -----------------------------------------------------------------------*/
#define AFRO_KGSL_IOC_TYPE      0x09
#define AFRO_KGSL_PROP_PWRCTRL  0xE
struct afro_kgsl_prop { unsigned int type; void* value; size_t sizebytes; };
#define AFRO_IOCTL_KGSL_SETPROPERTY _IOW(AFRO_KGSL_IOC_TYPE, 0x32, struct afro_kgsl_prop)

std::atomic<int> s_turbo{0};

/* ---------------------------------------------------------------------------
 * ADPF (APerformanceHint), resolved with dlsym: API 33 to 36.
 * -----------------------------------------------------------------------*/
struct Mgr;
struct Sess;
struct WorkDur;

struct Api {
    Mgr* (*getManager)(void);
    Sess* (*createSession)(Mgr*, const int32_t*, size_t, int64_t);
    int64_t (*getPreferredUpdateRateNanos)(Mgr*);
    int (*updateTargetWorkDuration)(Sess*, int64_t);
    int (*reportActualWorkDuration)(Sess*, int64_t);
    void (*closeSession)(Sess*);
    int (*setThreads)(Sess*, const pid_t*, size_t);                      /* 34 */
    int (*setPreferPowerEfficiency)(Sess*, bool);                        /* 35 */
    int (*reportActualWorkDuration2)(Sess*, WorkDur*);                   /* 35 */
    WorkDur* (*wdCreate)(void);                                          /* 35 */
    void (*wdRelease)(WorkDur*);
    void (*wdSetStart)(WorkDur*, int64_t);
    void (*wdSetTotal)(WorkDur*, int64_t);
    void (*wdSetCpu)(WorkDur*, int64_t);
    void (*wdSetGpu)(WorkDur*, int64_t);
    int (*notifyWorkloadSpike)(Sess*, bool, bool, const char*);          /* 36 */
    int (*notifyWorkloadReset)(Sess*, bool, bool, const char*);          /* 36 */
};

constexpr int kMaxTids = 32;

/* One session: its threads, created on the first report. */
struct Group {
    const char* name;
    int32_t tids[kMaxTids];
    int ntids;
    Sess* sess;
    bool failed, dirty;
    int64_t target_ns;
};

std::mutex s_mu;
Api s_api;
Mgr* s_mgr;
bool s_tried, s_down;
Group s_crit = { "critical" }, s_help = { "helpers" };
int64_t s_rate_ns, s_last_report_ns, s_pending_max_ns;
enum { HELP_EFFICIENT, HELP_CRITICAL, HELP_OFF } s_help_mode = HELP_EFFICIENT;
bool s_help_mode_read;
/* The main PPU thread's CPU clock, and its reading at the last frame. */
clockid_t s_main_clock;
bool s_main_clock_ok, s_actual_wall, s_wd2 = true;
int64_t s_main_cpu_prev, s_frame_start_ns;
/* The thermal ease factor on the critical target (1.0: none). */
double s_ease = 1.0;
WorkDur* s_wd;
int32_t s_rsx_tid;   /* the frame clock's thread keeps its 1 us slack */

void read_help_mode()
{
    if (s_help_mode_read) return;
    s_help_mode_read = true;
    if (env_is("AFRO_ADPF_HELPERS", "critical") || env_is("AFRO_ADPF_ALL", "1")) s_help_mode = HELP_CRITICAL;
    else if (env_is("AFRO_ADPF_HELPERS", "off")) s_help_mode = HELP_OFF;
    else s_help_mode = HELP_EFFICIENT;
}

void prune(Group& g)
{
    const pid_t pid = getpid();
    int keep = 0;
    for (int i = 0; i < g.ntids; i++)
        if (syscall(SYS_tgkill, pid, (pid_t)g.tids[i], 0) == 0) g.tids[keep++] = g.tids[i];
    if (keep != g.ntids) g.dirty = true;
    g.ntids = keep;
}

void add(Group& g, int32_t tid)
{
    for (int i = 0; i < g.ntids; i++)
        if (g.tids[i] == tid) return;
    if (g.ntids >= kMaxTids) prune(g);
    if (g.ntids >= kMaxTids) return;
    g.tids[g.ntids++] = tid;
    g.dirty = true;
}

void close_group(Group& g, const char* why, int rc)
{
    fprintf(stderr, "[adpf] %s: %s failed (%d): session closed\n", g.name, why, rc);
    if (g.sess && s_api.closeSession) s_api.closeSession(g.sess);
    g.sess = nullptr;
    g.failed = true;
}

void init_locked()
{
    s_tried = true;
    read_help_mode();
    s_actual_wall = env_is("AFRO_ADPF_ACTUAL", "wall");
    s_wd2 = !env_off("AFRO_ADPF_WD2");
    if (env_off("AFRO_ADPF")) { fprintf(stderr, "[adpf] off (AFRO_ADPF)\n"); return; }
    void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return;
#define AFRO_SYM(f, n) s_api.f = reinterpret_cast<decltype(s_api.f)>(dlsym(lib, n))
    AFRO_SYM(getManager, "APerformanceHint_getManager");
    AFRO_SYM(createSession, "APerformanceHint_createSession");
    AFRO_SYM(getPreferredUpdateRateNanos, "APerformanceHint_getPreferredUpdateRateNanos");
    AFRO_SYM(updateTargetWorkDuration, "APerformanceHint_updateTargetWorkDuration");
    AFRO_SYM(reportActualWorkDuration, "APerformanceHint_reportActualWorkDuration");
    AFRO_SYM(closeSession, "APerformanceHint_closeSession");
    AFRO_SYM(setThreads, "APerformanceHint_setThreads");
    AFRO_SYM(setPreferPowerEfficiency, "APerformanceHint_setPreferPowerEfficiency");
    AFRO_SYM(reportActualWorkDuration2, "APerformanceHint_reportActualWorkDuration2");
    AFRO_SYM(wdCreate, "AWorkDuration_create");
    AFRO_SYM(wdRelease, "AWorkDuration_release");
    AFRO_SYM(wdSetStart, "AWorkDuration_setWorkPeriodStartTimestampNanos");
    AFRO_SYM(wdSetTotal, "AWorkDuration_setActualTotalDurationNanos");
    AFRO_SYM(wdSetCpu, "AWorkDuration_setActualCpuDurationNanos");
    AFRO_SYM(wdSetGpu, "AWorkDuration_setActualGpuDurationNanos");
    AFRO_SYM(notifyWorkloadSpike, "APerformanceHint_notifyWorkloadSpike");
    AFRO_SYM(notifyWorkloadReset, "APerformanceHint_notifyWorkloadReset");
#undef AFRO_SYM
    if (!s_api.getManager || !s_api.createSession || !s_api.updateTargetWorkDuration ||
        !s_api.reportActualWorkDuration || !s_api.closeSession || !(s_mgr = s_api.getManager())) {
        dlclose(lib);
        s_api = {};
        s_mgr = nullptr;
        return;
    }
    if (s_api.getPreferredUpdateRateNanos) s_rate_ns = s_api.getPreferredUpdateRateNanos(s_mgr);
    if (!(s_api.reportActualWorkDuration2 && s_api.wdCreate && s_api.wdSetStart && s_api.wdSetTotal &&
          s_api.wdSetCpu && s_api.wdSetGpu))
        s_wd2 = false;
    if (s_wd2) s_wd = s_api.wdCreate();
    if (!s_wd) s_wd2 = false;
    fprintf(stderr, "[adpf] actual = %s, report%s, helpers %s, load hints %s\n",
            s_actual_wall || !s_main_clock_ok ? "wall time between presents" : "main PPU thread CPU time",
            s_wd2 ? (rsx_vk_gpu_frame_ns ? "ActualWorkDuration2 (cpu, gpu from timestamps)"
                                         : "ActualWorkDuration2 (cpu, gpu 0)") : "ActualWorkDuration",
            s_help_mode == HELP_EFFICIENT ? (s_api.setPreferPowerEfficiency ? "power-efficient session"
                                                                              : "session (no power-efficiency API)")
            : s_help_mode == HELP_CRITICAL ? "in the critical session" : "none",
            s_api.notifyWorkloadSpike ? "yes" : "no (API < 36)");
}

/* Create the session, or give it its current threads. */
bool ensure(Group& g, int64_t target_ns)
{
    if (g.failed || !s_mgr) return false;
    prune(g);
    if (!g.sess) {
        if (g.ntids <= 0) return false;
        g.sess = s_api.createSession(s_mgr, g.tids, (size_t)g.ntids, target_ns);
        if (!g.sess) {
            fprintf(stderr, "[adpf] %s: createSession failed (%d threads): off\n", g.name, g.ntids);
            g.failed = true;
            return false;
        }
        g.target_ns = target_ns;
        g.dirty = false;
        if (&g == &s_help && s_api.setPreferPowerEfficiency)
            s_api.setPreferPowerEfficiency(g.sess, true);
        fprintf(stderr, "[adpf] %s session: %d threads, target %.1f ms%s\n", g.name, g.ntids,
                target_ns / 1e6, &g == &s_help ? ", prefers power efficiency" : "");
    } else if (g.dirty && s_api.setThreads && g.ntids > 0) {
        pid_t pids[kMaxTids];
        for (int i = 0; i < g.ntids; i++) pids[i] = g.tids[i];
        s_api.setThreads(g.sess, pids, (size_t)g.ntids);
        g.dirty = false;
    }
    if (target_ns != g.target_ns) {
        const int rc = s_api.updateTargetWorkDuration(g.sess, target_ns);
        if (rc) { close_group(g, "updateTargetWorkDuration", rc); return false; }
        g.target_ns = target_ns;
    }
    return true;
}

/* ---------------------------------------------------------------------------
 * Present bookkeeping, read by the monitor thread.
 * -----------------------------------------------------------------------*/
std::atomic<int64_t> s_last_present_ns{0};
std::atomic<uint32_t> s_presents{0};

/* ---------------------------------------------------------------------------
 * Java calls (AfroActivity.afroFrameRateVote / afroGameState), from the
 * monitor thread. SDL_AndroidGetJNIEnv attaches the calling thread.
 * -----------------------------------------------------------------------*/
void java_call(const char* method, const char* sig, jvalue arg)
{
    JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();
    if (!env) return;
    jobject act = (jobject)SDL_AndroidGetActivity();
    if (!act) return;
    jclass cls = env->GetObjectClass(act);
    jmethodID m = cls ? env->GetMethodID(cls, method, sig) : nullptr;
    if (m) env->CallVoidMethodA(act, m, &arg);
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (cls) env->DeleteLocalRef(cls);
    env->DeleteLocalRef(act);
}

void vote(float hz)
{
    jvalue v; v.f = hz;
    java_call("afroFrameRateVote", "(F)V", v);
    fprintf(stderr, "[heat] frame-rate vote %s\n", hz > 0 ? "30 Hz" : "cleared");
}

void game_state(bool loading)
{
    jvalue v; v.z = loading ? JNI_TRUE : JNI_FALSE;
    java_call("afroGameState", "(Z)V", v);
}

/* ---------------------------------------------------------------------------
 * Thermal headroom (AThermal, API 31), dlsym'd.
 * -----------------------------------------------------------------------*/
struct ThermalMgr;
struct ThermalApi {
    ThermalMgr* (*acquire)(void);
    float (*headroom)(ThermalMgr*, int);
};
ThermalApi s_th;
ThermalMgr* s_thm;

/* ---------------------------------------------------------------------------
 * The monitor: loads, the frame-rate vote, thermal headroom. Ten wakeups a
 * second with the default timer slack; it does no work between them.
 * -----------------------------------------------------------------------*/
void* monitor(void*)
{
    prctl(PR_SET_NAME, "afro heat", 0, 0, 0);
    const bool load_hints = !env_off("AFRO_LOAD_HINTS");
    const bool gstate = !env_off("AFRO_GAME_STATE");
    const bool thermal = !env_off("AFRO_THERMAL");
    const double ease_at = env_num("AFRO_THERMAL_EASE", 0.85);
    const double ease_pct = env_num("AFRO_THERMAL_EASE_PCT", 10.0);
    const char* fv = getenv("AFRO_FPS_VOTE");
    const bool vote_auto = !fv || !*fv || strcasecmp(fv, "auto") == 0;
    const float vote_fixed = vote_auto ? 0.f : (float)atof(fv);
    if (vote_fixed > 0.f) vote(vote_fixed);
    if (thermal) {
        void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (lib) {
            s_th.acquire = reinterpret_cast<decltype(s_th.acquire)>(dlsym(lib, "AThermal_acquireManager"));
            s_th.headroom = reinterpret_cast<decltype(s_th.headroom)>(dlsym(lib, "AThermal_getThermalHeadroom"));
            if (s_th.acquire && s_th.headroom) s_thm = s_th.acquire();
        }
        fprintf(stderr, "[heat] thermal headroom %s (ease at %.2f, +%.0f%%)\n",
                s_thm ? "watched" : "not available", ease_at, ease_pct);
    }

    bool loading = false, voted = false;
    int calm = 0, tick = 0;
    uint32_t prev_presents = s_presents.load();
    int64_t prev_t = mono_ns();
    int above = 0, below = 0;   /* consecutive 1 s windows over / under the vote limits */
    for (;;) {
        usleep(100000);
        if (s_down) break;
        const int64_t now = mono_ns();
        const int64_t last = s_last_present_ns.load();

        /* A load: no present for 300 ms. It ends after 10 calm presents. */
        if (last) {
            if (!loading && now - last > 300000000LL) {
                loading = true; calm = 0;
                if (load_hints) {
                    std::lock_guard<std::mutex> lk(s_mu);
                    if (s_crit.sess && s_api.notifyWorkloadSpike)
                        s_api.notifyWorkloadSpike(s_crit.sess, true, false, "afro_load");
                }
                if (gstate) game_state(true);
            } else if (loading && now - last < 100000000LL) {
                const uint32_t p = s_presents.load();
                static uint32_t seen;
                if (p != seen) { calm += (int)(p - seen); seen = p; }
                if (calm >= 10) {
                    loading = false;
                    if (load_hints) {
                        std::lock_guard<std::mutex> lk(s_mu);
                        if (s_crit.sess && s_api.notifyWorkloadReset)
                            s_api.notifyWorkloadReset(s_crit.sess, true, false, "afro_play");
                    }
                    if (gstate) game_state(false);
                }
            }
        }

        if (++tick % 10) continue;   /* once a second from here */
        const uint32_t p = s_presents.load();
        const double fps = (p - prev_presents) * 1e9 / (double)(now - prev_t);
        prev_presents = p; prev_t = now;

        if (vote_auto) {
            above = fps >= 29.5 ? above + 1 : 0;
            below = fps < 27.5 ? below + 1 : 0;
            if (!voted && above >= 2) { vote(30.f); voted = true; }
            else if (voted && below >= 2) { vote(0.f); voted = false; }
        }

        if (s_thm) {
            const float h = s_th.headroom(s_thm, 10);
            if (h == h) {   /* NaN when asked too often or unsupported */
                std::lock_guard<std::mutex> lk(s_mu);
                const double want = h >= ease_at ? 1.0 + ease_pct / 100.0 : h < 0.75 ? 1.0 : s_ease;
                if (want != s_ease) {
                    fprintf(stderr, "[heat] headroom %.2f (10 s forecast): critical target x%.2f\n", h, want);
                    s_ease = want;
                }
            }
        }
    }
    return nullptr;
}

}  // namespace

/* ---------------------------------------------------------------------------
 * Entry points (afro_android.cpp, main.cpp, the toolkit)
 * -----------------------------------------------------------------------*/
extern "C" void afro_heat_set_turbo(int enable)
{
    if (enable && !env_is("AFRO_ADRENO_TURBO", "1")) return;
    const int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return;
    uint32_t pwrctrl = enable ? 0u : 1u;   /* 0: no idle power control, clocks held */
    afro_kgsl_prop prop = { AFRO_KGSL_PROP_PWRCTRL, &pwrctrl, sizeof pwrctrl };
    const int rc = ioctl(fd, AFRO_IOCTL_KGSL_SETPROPERTY, &prop);
    close(fd);
    if (rc == 0 && s_turbo.exchange(enable ? 1 : 0) != (enable ? 1 : 0))
        printf("[android] Adreno turbo %s\n", enable ? "on" : "off");
}

/* The toolkit's workers, from host_worker_qos.h as each starts: it has just
 * set 1 us timer slack on the calling thread. */
extern "C" void ps3_android_adpf_register_thread(int32_t tid)
{
    if (tid <= 0) return;
    std::lock_guard<std::mutex> lk(s_mu);
    read_help_mode();
    if (s_down) return;
    if (s_help_mode == HELP_CRITICAL) { add(s_crit, tid); return; }
    /* The main PPU thread passes here too (main.cpp): it stays critical. */
    for (int i = 0; i < s_crit.ntids; i++)
        if (s_crit.tids[i] == tid) {
            if (tid != s_rsx_tid && tid == (int32_t)syscall(SYS_gettid)) prctl(PR_SET_TIMERSLACK, 0UL, 0, 0, 0);
            return;
        }
    /* Not on the frame's critical path: Android's default slack (50 us) back,
     * so their sleeps and timed waits coalesce. */
    if (tid == (int32_t)syscall(SYS_gettid)) prctl(PR_SET_TIMERSLACK, 0UL, 0, 0, 0);
    if (s_help_mode == HELP_EFFICIENT) add(s_help, tid);
}

/* Once per presented frame (main.cpp's present_guest_frame): the frame budget
 * and the wall time since the previous present. */
extern "C" void afro_android_frame(int64_t target_ns, int64_t wall_ns)
{
    const int64_t now = mono_ns();
    s_last_present_ns.store(now);
    s_presents.fetch_add(1);

    std::lock_guard<std::mutex> lk(s_mu);
    if (s_down) return;
    if (!s_tried) init_locked();
    if (!s_mgr) return;

    int64_t cpu_ns = 0;
    if (s_main_clock_ok) {
        timespec ts;
        if (clock_gettime(s_main_clock, &ts) == 0) {
            const int64_t cpu = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
            cpu_ns = s_main_cpu_prev ? cpu - s_main_cpu_prev : 0;
            s_main_cpu_prev = cpu;
        }
    }
    const int64_t start = s_frame_start_ns;
    s_frame_start_ns = now;
    int64_t actual = s_actual_wall || !s_main_clock_ok ? wall_ns : cpu_ns;
    if (actual <= 0 || !start) return;   /* the first frame */

    const int64_t target = (int64_t)(target_ns * s_ease);
    if (!ensure(s_crit, target)) return;
    if (s_help_mode == HELP_EFFICIENT) ensure(s_help, target_ns);

    if (actual < 100000) actual = 100000;
    if (actual > 250000000) actual = 250000000;
    /* No faster than the manager wants; keep the worst frame in between. */
    if (s_rate_ns > 0 && s_last_report_ns && now - s_last_report_ns < s_rate_ns * 3 / 4) {
        if (actual > s_pending_max_ns) s_pending_max_ns = actual;
        return;
    }
    if (s_pending_max_ns > actual) actual = s_pending_max_ns;
    s_pending_max_ns = 0;
    int rc;
    if (s_wd2) {
        s_api.wdSetStart(s_wd, start);
        s_api.wdSetCpu(s_wd, actual);
        /* The GPU time of a frame one or two frames back (0 when unknown);
         * the total is the longer of the two sides, which run in parallel. */
        const int64_t gpu = rsx_vk_gpu_frame_ns ? rsx_vk_gpu_frame_ns() : 0;
        s_api.wdSetTotal(s_wd, gpu > actual ? gpu : actual);
        s_api.wdSetGpu(s_wd, gpu > 0 ? gpu : 0);
        rc = s_api.reportActualWorkDuration2(s_crit.sess, s_wd);
    } else {
        rc = s_api.reportActualWorkDuration(s_crit.sess, actual);
    }
    if (rc) { close_group(s_crit, s_wd2 ? "reportActualWorkDuration2" : "reportActualWorkDuration", rc); return; }
    s_last_report_ns = now;
}

/* Going to the background and back: start the report rate limiter afresh. */
extern "C" void afro_heat_reset_clock(void)
{
    std::lock_guard<std::mutex> lk(s_mu);
    s_last_report_ns = s_pending_max_ns = 0;
    s_frame_start_ns = 0;
}

extern "C" void afro_heat_atexit(void)
{
    afro_heat_set_turbo(0);
    std::lock_guard<std::mutex> lk(s_mu);
    s_down = true;
    for (Group* g : { &s_crit, &s_help })
        if (g->sess && s_api.closeSession) { s_api.closeSession(g->sess); g->sess = nullptr; }
    if (s_wd && s_api.wdRelease) { s_api.wdRelease(s_wd); s_wd = nullptr; }
}

/* Starts the monitor thread (afro_android_setup). */
extern "C" void afro_heat_start(void)
{
    pthread_t th;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &a, monitor, nullptr) != 0)
        fprintf(stderr, "[heat] could not start the monitor thread\n");
    pthread_attr_destroy(&a);
}

/* ---------------------------------------------------------------------------
 * Thread names and the critical session's members (main.cpp calls these).
 * Heavenly Sword also moved threads between the core clusters (a placer loop
 * over /proc/self/task); left out: it was neutral for HS's frame rate, and
 * what it did for audio was tied to HS's FMOD thread names.
 * -----------------------------------------------------------------------*/
/* The guest's main PPU thread: the frame's critical path. Named for profiles,
 * in the critical session, and its CPU clock is the session's actual. */
extern "C" void afro_android_main_thread(void)
{
    prctl(PR_SET_NAME, "ppu main", 0, 0, 0);
    std::lock_guard<std::mutex> lk(s_mu);
    s_main_clock_ok = pthread_getcpuclockid(pthread_self(), &s_main_clock) == 0;
    add(s_crit, (int32_t)syscall(SYS_gettid));
}

/* The RSX FIFO thread, which runs the frame clock: the one thread that needs
 * microsecond sleeps (1 us timer slack), and in the critical session. */
extern "C" void afro_android_rsx_thread(void)
{
    prctl(PR_SET_NAME, "rsx fifo", 0, 0, 0);
    prctl(PR_SET_TIMERSLACK, 1000UL, 0, 0, 0);
    std::lock_guard<std::mutex> lk(s_mu);
    s_rsx_tid = (int32_t)syscall(SYS_gettid);
    add(s_crit, s_rsx_tid);
}
