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
 *                           ports' way) instead of the CPU time over the
 *                           frame of the busier critical thread (main PPU
 *                           or RSX FIFO), which keeps waits from reading as
 *                           work; =main: the main PPU thread's alone.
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
 *                           A worker joins its session after 2 s alive
 *                           (kProbationNs): the job-list helpers that live for
 *                           one list never enter, and the monitor thread
 *                           updates the membership at most once a second.
 *   AFRO_ADPF_ACTUAL=late   as the default, but a frame that took over 110%
 *                           of the target reports its wall time: at 24 fps
 *                           the busier thread's CPU time (about 32 ms) reads
 *                           as inside a 33.3 ms target and the session never
 *                           asks for more. Off by default: more clock is more
 *                           heat on a device that is already throttled.
 *   AFRO_LOAD_HINTS=0       no notifyWorkloadSpike/Reset (API 36) around
 *                           loads. A load is a present gap over 300 ms; it
 *                           ends after 10 presents under 100 ms apart.
 *   AFRO_GAME_STATE=0       no GameManager.setGameState (API 33) for the same
 *                           load / gameplay edges.
 *   AFRO_THERMAL=0          no thermal headroom check. Every 5 s the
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
 * Thread placement (CPU affinity), off by default. The evidence on this SoC
 * is split: Resistance 2 measured worse pinned (8.5 against 12.5 fps), Heavenly
 * Sword neutral, inFAMOUS 1 better (17 to 20-21 fps with its SPU and RSX
 * threads off the prime and slow cores) and inFAMOUS 2 adopted RSX on prime,
 * SPU and main on noslow. So it is an A/B, after inFAMOUS 2's patch
 * (/Users/Shared/r1android/inf2_work/threads), on Afro's own thread hooks:
 *   AFRO_THREAD_PLACE=1     inFAMOUS 1's layout: main on fast, every other
 *                           thread off the prime core, audio on the slow ones
 *   AFRO_MAIN_CPUS=<set>    the main PPU thread (default with placement: fast)
 *   AFRO_RSX_CPUS=<set>     the RSX FIFO thread (frame clock)
 *   AFRO_WORKER_CPUS=<set>  the toolkit's workers (SPU threads first of all:
 *                           every thread through host_worker_qos.h)
 *   AFRO_REST_CPUS=<set>    everything else (default: all but prime)
 *   AFRO_THREAD_PLACE=0     off, whatever else is set
 * Any *_CPUS knob turns it on; RSX and workers follow REST unless set; any
 * thread with "audio" in its name goes to the slow cores. <set>: prime, fast
 * (all but the slow cores), noslow (neither), slow, all, or "2-6", "0,1,7".
 * Cores are told apart by cpuinfo_max_freq. The monitor re-applies every 2 s.
 *   AFRO_SCHEDSTAT=1        every 10 s, per busy thread: the share of the
 *                           period it ran and the share it sat runnable with
 *                           no core (/proc/self/task/<tid>/schedstat), and
 *                           its last core; works with placement off.
 *
 * The hot lifted PPU functions at -O3 (tools/ppu_hot_split.py, built when
 * tools/android/build.sh's AFRO_PPU_HOT_LIST names some): each is compiled
 * twice, at -O3 and at the chunks' -O1, and its original name dispatches on
 * g_afro_ppu_hot. Without that build, nothing below reads or prints anything.
 *   AFRO_PPU_HOT=0          the -O1 bodies (default 1: the -O3 ones). With
 *                           the in-run A/B (PS3RECOMP_AB_PERIOD and
 *                           PS3RECOMP_AB_KNOB=AFRO_PPU_HOT) it follows the
 *                           half, set by the monitor within 100 ms of a flip.
 */
#include <SDL2/SDL.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <sched.h>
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

#include "rsx_ab.h"   /* toolkit libs/video, on the include path */

/* The Vulkan backend's GPU time of the last measured frame (toolkit, with
 * PS3RECOMP_VK_GPU_TIME=1); weak, so a toolkit without it links too. */
extern "C" __attribute__((weak)) int64_t rsx_vk_gpu_frame_ns(void);

/* tools/ppu_hot_split.py's dispatchers read this, and only this (no clock,
 * no getenv): 1 = the -O3 bodies, 0 = the -O1 ones. Set before the game's
 * threads start (afro_heat_start) and by the monitor. Hidden: one adrp+ldr.
 * afro_ppu_hot_count is in the generated hot file; weak, so a build without
 * one links, and then none of this runs. */
extern "C" __attribute__((visibility("hidden"))) int g_afro_ppu_hot = 1;
extern "C" __attribute__((weak)) int afro_ppu_hot_count(void);
/* port/afro_spu_native.c's A/B half and skinning call counter; weak so builds
 * without it link too. */
extern "C" __attribute__((weak)) int g_afro_spu_native_ab;
extern "C" __attribute__((weak)) unsigned long long g_afro_skin_calls;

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

constexpr int kMaxTids = 64;
/* A worker is a session member once it has lived this long. Afro's SPURS job
 * lists start up to three helper threads each and drop them when the list is
 * done (SPURS_JC_JOBLIST_PAR=4, 300-550 threads a second in the fight): as
 * members, every one made the list dirty twice, a setThreads call to the
 * system on about every frame (21592 reached the power HAL in the 900 s of
 * pc2), 2137 of them refused because the thread had already ended
 * ("setThreads: failed: Tid... doesn't belong to the calling application"). */
constexpr int64_t kProbationNs = 2000000000LL;
constexpr int kPendMax = 2048;
struct Pending { int32_t tid; int64_t t_ns; };

/* One session: its threads, created on the first report. */
struct Group {
    const char* name;
    int32_t tids[kMaxTids];
    int ntids;
    Sess* sess;
    bool failed, dirty;
    int64_t target_ns;
    unsigned set_calls, set_refused;
};

std::mutex s_mu;
Api s_api;
Mgr* s_mgr;
bool s_tried, s_down;
Group s_crit = { "critical" }, s_help = { "helpers" };
int64_t s_rate_ns, s_last_report_ns, s_pending_max_ns;
enum { HELP_EFFICIENT, HELP_CRITICAL, HELP_OFF } s_help_mode = HELP_EFFICIENT;
bool s_help_mode_read;
/* Workers on probation, oldest first (a ring). */
Pending s_pend[kPendMax];
unsigned s_pend_head, s_pend_n;
bool s_actual_late;
/* The critical threads' CPU clocks, and their readings at the last frame. */
clockid_t s_main_clock, s_rsx_clock, s_be_clock;
bool s_main_clock_ok, s_rsx_clock_ok, s_be_clock_ok, s_actual_wall, s_actual_main, s_wd2 = true;
int64_t s_main_cpu_prev, s_rsx_cpu_prev, s_be_cpu_prev, s_frame_start_ns;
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

bool alive(int32_t tid)
{
    return syscall(SYS_tgkill, getpid(), (pid_t)tid, 0) == 0;
}

void prune(Group& g)
{
    int keep = 0;
    for (int i = 0; i < g.ntids; i++)
        if (alive(g.tids[i])) g.tids[keep++] = g.tids[i];
    if (keep != g.ntids) g.dirty = true;
    g.ntids = keep;
}

void drop(Group& g, int32_t tid)
{
    for (int i = 0; i < g.ntids; i++)
        if (g.tids[i] == tid) {
            g.tids[i] = g.tids[--g.ntids];
            g.dirty = true;
            return;
        }
}

/* A worker starts its probation. A full ring loses its oldest entry: only a
 * burst of over kPendMax thread starts inside the probation does that. */
void pend(int32_t tid, int64_t now)
{
    if (s_pend_n == kPendMax) { s_pend_head = (s_pend_head + 1) % kPendMax; s_pend_n--; }
    s_pend[(s_pend_head + s_pend_n++) % kPendMax] = Pending{ tid, now };
}

void unpend(int32_t tid)
{
    for (unsigned i = 0; i < s_pend_n; i++) {
        Pending& p = s_pend[(s_pend_head + i) % kPendMax];
        if (p.tid == tid) p.tid = 0;
    }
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
    s_actual_main = env_is("AFRO_ADPF_ACTUAL", "main");
    s_actual_late = env_is("AFRO_ADPF_ACTUAL", "late");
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
            s_actual_wall || !s_main_clock_ok ? "wall time between presents"
            : s_actual_main ? "main PPU thread CPU time"
            : s_actual_late ? "busier of main PPU / RSX FIFO / RSX record CPU time, wall time for a late frame"
            : "busier of main PPU / RSX FIFO / RSX record CPU time",
            s_wd2 ? (rsx_vk_gpu_frame_ns ? "ActualWorkDuration2 (cpu, gpu from timestamps)"
                                         : "ActualWorkDuration2 (cpu, gpu 0)") : "ActualWorkDuration",
            s_help_mode == HELP_EFFICIENT ? (s_api.setPreferPowerEfficiency ? "power-efficient session"
                                                                              : "session (no power-efficiency API)")
            : s_help_mode == HELP_CRITICAL ? "in the critical session" : "none",
            s_api.notifyWorkloadSpike ? "yes" : "no (API < 36)");
}

/* Create the session and keep its target. Its threads after that are the
 * monitor's work (sync_threads): once a second, not on every frame. */
bool ensure(Group& g, int64_t target_ns)
{
    if (g.failed || !s_mgr) return false;
    if (!g.sess) {
        prune(g);   /* createSession refuses a list with an ended thread */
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
    }
    if (target_ns != g.target_ns) {
        const int rc = s_api.updateTargetWorkDuration(g.sess, target_ns);
        if (rc) { close_group(g, "updateTargetWorkDuration", rc); return false; }
        g.target_ns = target_ns;
    }
    return true;
}

/* Once a second, from the monitor thread: workers past their probation join
 * the helpers, ended threads leave, and a session whose list changed is told
 * (setThreads, API 34: a call into the system, so never on the frame's own
 * threads and never more than once a second). Alive checks on expired
 * probation TIDs run outside s_mu so a burst of short-lived SPURS helpers
 * never stalls afro_android_frame. */
void sync_threads(int64_t now)
{
    int32_t expired[kPendMax];
    int n_exp = 0;
    {
        std::lock_guard<std::mutex> lk(s_mu);
        if (s_down) return;
        while (s_pend_n && now - s_pend[s_pend_head].t_ns >= kProbationNs) {
            const int32_t tid = s_pend[s_pend_head].tid;
            s_pend_head = (s_pend_head + 1) % kPendMax;
            s_pend_n--;
            if (tid > 0 && n_exp < kPendMax) expired[n_exp++] = tid;
        }
    }
    int n_alive = 0;
    for (int i = 0; i < n_exp; i++)
        if (alive(expired[i])) expired[n_alive++] = expired[i];

    std::lock_guard<std::mutex> lk(s_mu);
    if (s_down) return;
    for (int i = 0; i < n_alive; i++) {
        const int32_t tid = expired[i];
        bool crit = false;
        for (int j = 0; j < s_crit.ntids; j++) crit |= s_crit.tids[j] == tid;
        if (!crit) add(s_help_mode == HELP_CRITICAL ? s_crit : s_help, tid);
    }
    for (Group* g : { &s_crit, &s_help }) {
        prune(*g);
        if (!g->sess || !g->dirty || !s_api.setThreads || g->ntids <= 0) continue;
        pid_t pids[kMaxTids];
        for (int i = 0; i < g->ntids; i++) pids[i] = g->tids[i];
        const int rc = s_api.setThreads(g->sess, pids, (size_t)g->ntids);
        g->set_calls++;
        if (rc == 0) { g->dirty = false; continue; }
        if (g->set_refused++ < 4)
            fprintf(stderr, "[adpf] %s: setThreads refused (%d, %d threads), sent again in 1 s\n",
                    g->name, rc, g->ntids);
    }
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
    /* Attaching to the JVM renamed this thread "Thread-N". */
    prctl(PR_SET_NAME, "afro heat", 0, 0, 0);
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
 * Thread placement and schedstat (see the top of the file).
 * -----------------------------------------------------------------------*/
enum PlaceKind : uint8_t { PK_NONE, PK_MAIN, PK_RSX, PK_BE, PK_WORKER };
const char* const kKindName[] = { "rest", "ppu main", "rsx fifo", "rsx record", "worker" };
constexpr int kPlMaxCpus = 64, kPlMaxThreads = 256;
struct PlThread { int tid; PlaceKind kind; };

bool s_pl_on, s_pl_read, s_schedstat;
int s_pl_ncpu;
long s_pl_freq[kPlMaxCpus], s_pl_hi, s_pl_lo;
cpu_set_t s_pl_main, s_pl_rsx, s_pl_be, s_pl_worker, s_pl_rest, s_pl_slow, s_pl_all;
/* The in-run A/B (PS3RECOMP_AB_PERIOD, PS3RECOMP_AB_KNOB=AFRO_THREAD_PLACE):
 * in the off half every thread may run on every core, as with placement
 * off; the monitor re-applies the sets within 100 ms of a flip. */
int s_pl_ab = -1;
bool pl_phase_on() { return rsx_ab_on_knob("AFRO_THREAD_PLACE", &s_pl_ab) != 0; }

/* AFRO_PPU_HOT (see the top): the env once, the A/B half at each call. */
bool s_ppu_hot_env = true;
int s_ppu_hot_ab = -1;
void ppu_hot_refresh()
{
    const int v = s_ppu_hot_env && rsx_ab_on_knob("AFRO_PPU_HOT", &s_ppu_hot_ab) ? 1 : 0;
    if (__atomic_load_n(&g_afro_ppu_hot, __ATOMIC_RELAXED) != v)
        __atomic_store_n(&g_afro_ppu_hot, v, __ATOMIC_RELAXED);
}

int s_spu_native_ab = -1;
void spu_native_refresh()
{
    const int v = rsx_ab_on_knob("AFRO_SPU_NATIVE", &s_spu_native_ab) ? 1 : 0;
    if (__atomic_load_n(&g_afro_spu_native_ab, __ATOMIC_RELAXED) != v)
        __atomic_store_n(&g_afro_spu_native_ab, v, __ATOMIC_RELAXED);
}
std::mutex s_pl_mu;
PlThread s_pl_threads[kPlMaxThreads];
int s_pl_n;

int gettid_() { return (int)syscall(SYS_gettid); }

const char* pl_str(const cpu_set_t* set, char* buf, size_t cap)
{
    size_t p = 0;
    buf[0] = 0;
    for (int i = 0; i < s_pl_ncpu; i++) {
        if (!CPU_ISSET(i, set)) continue;
        int j = i;
        while (j + 1 < s_pl_ncpu && CPU_ISSET(j + 1, set)) j++;
        const int w = snprintf(buf + p, cap - p, j > i ? "%s%d-%d" : "%s%d", p ? "," : "", i, j);
        if (w < 0 || (size_t)w >= cap - p) break;
        p += (size_t)w;
        i = j;
    }
    if (!p) snprintf(buf, cap, "none");
    return buf;
}

/* A <set> knob into `out`; false (out untouched) when unset or no core. */
bool pl_parse(const char* knob, cpu_set_t* out)
{
    const char* e = getenv(knob);
    if (!e || !*e) return false;
    cpu_set_t set;
    CPU_ZERO(&set);
    const bool all = !strcmp(e, "all"), prime = !strcmp(e, "prime"), fast = !strcmp(e, "fast"),
               noslow = !strcmp(e, "noslow"), slow = !strcmp(e, "slow");
    if (all || prime || fast || noslow || slow) {
        for (int i = 0; i < s_pl_ncpu; i++) {
            const bool is_p = s_pl_freq[i] == s_pl_hi, is_s = s_pl_freq[i] == s_pl_lo;
            if (all || (prime && is_p) || (fast && !is_s) || (noslow && !is_p && !is_s) || (slow && is_s))
                CPU_SET(i, &set);
        }
    } else {
        for (const char* q = e; *q;) {
            char* end;
            const long a = strtol(q, &end, 10);
            if (end == q) { CPU_ZERO(&set); break; }
            long b = a;
            if (*end == '-') { const char* r = end + 1; b = strtol(r, &end, 10); if (end == r) { CPU_ZERO(&set); break; } }
            for (long c = a; c <= b; c++) if (c >= 0 && c < s_pl_ncpu) CPU_SET((int)c, &set);
            if (*end == ',') end++;
            else if (*end) { CPU_ZERO(&set); break; }
            q = end;
        }
    }
    if (CPU_COUNT(&set) == 0) {
        fprintf(stderr, "[heat] placement: %s=%s not understood, ignored\n", knob, e);
        return false;
    }
    *out = set;
    return true;
}

/* Reads the knobs once, on the first hook (before the game's threads run). */
void pl_init()
{
    std::lock_guard<std::mutex> lk(s_pl_mu);
    if (s_pl_read) return;
    s_pl_read = true;
    s_schedstat = env_is("AFRO_SCHEDSTAT", "1");
    const bool any = env_is("AFRO_THREAD_PLACE", "1") || getenv("AFRO_MAIN_CPUS") || getenv("AFRO_RSX_CPUS") ||
                     getenv("AFRO_BE_CPUS") || getenv("AFRO_WORKER_CPUS") || getenv("AFRO_REST_CPUS");
    if (!any || env_off("AFRO_THREAD_PLACE")) { fprintf(stderr, "[heat] placement: off\n"); return; }
    s_pl_ncpu = (int)sysconf(_SC_NPROCESSORS_CONF);
    if (s_pl_ncpu > kPlMaxCpus) s_pl_ncpu = kPlMaxCpus;
    s_pl_hi = 0; s_pl_lo = 0;
    for (int i = 0; i < s_pl_ncpu; i++) {
        char path[96];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
        FILE* f = fopen(path, "r");
        long v = 0;
        if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
        s_pl_freq[i] = v;
        if (v > s_pl_hi) s_pl_hi = v;
        if (v && (!s_pl_lo || v < s_pl_lo)) s_pl_lo = v;
    }
    if (s_pl_ncpu < 3 || !s_pl_hi || s_pl_hi == s_pl_lo) {
        fprintf(stderr, "[heat] placement: not on this device (%d cores)\n", s_pl_ncpu);
        return;
    }
    CPU_ZERO(&s_pl_slow);
    CPU_ZERO(&s_pl_rest);
    CPU_ZERO(&s_pl_all);
    for (int i = 0; i < s_pl_ncpu; i++) CPU_SET(i, &s_pl_all);
    cpu_set_t fast;
    CPU_ZERO(&fast);
    for (int i = 0; i < s_pl_ncpu; i++) {
        if (s_pl_freq[i] == s_pl_lo) CPU_SET(i, &s_pl_slow); else CPU_SET(i, &fast);
        if (s_pl_freq[i] != s_pl_hi) CPU_SET(i, &s_pl_rest);
    }
    pl_parse("AFRO_REST_CPUS", &s_pl_rest);
    s_pl_main = fast;
    pl_parse("AFRO_MAIN_CPUS", &s_pl_main);
    s_pl_rsx = s_pl_rest;
    pl_parse("AFRO_RSX_CPUS", &s_pl_rsx);
    s_pl_be = s_pl_rsx;
    pl_parse("AFRO_BE_CPUS", &s_pl_be);
    s_pl_worker = s_pl_rest;
    pl_parse("AFRO_WORKER_CPUS", &s_pl_worker);
    s_pl_on = true;
    char a[64], b[64], be[64], c[64], d[64], e[64];
    fprintf(stderr, "[heat] placement: on, %d cores, prime %.0f MHz, slow %.0f MHz | main=%s rsx=%s be=%s workers=%s rest=%s audio=%s\n",
            s_pl_ncpu, s_pl_hi / 1e3, s_pl_lo / 1e3, pl_str(&s_pl_main, a, sizeof a), pl_str(&s_pl_rsx, b, sizeof b),
            pl_str(&s_pl_be, be, sizeof be), pl_str(&s_pl_worker, c, sizeof c), pl_str(&s_pl_rest, d, sizeof d),
            pl_str(&s_pl_slow, e, sizeof e));
}

const cpu_set_t* pl_set(PlaceKind k, const char* comm)
{
    if (!pl_phase_on()) return &s_pl_all;
    switch (k) {
    case PK_MAIN:   return &s_pl_main;
    case PK_RSX:    return &s_pl_rsx;
    case PK_BE:     return &s_pl_be;
    case PK_WORKER: return &s_pl_worker;
    default:        return comm && (strstr(comm, "audio") || strstr(comm, "Audio")) ? &s_pl_slow : &s_pl_rest;
    }
}

/* A known thread, on itself (the hooks). */
void pl_note(PlaceKind k)
{
    pl_init();
    if (!s_pl_on) return;
    const int tid = gettid_();
    {
        std::lock_guard<std::mutex> lk(s_pl_mu);
        int i = 0;
        while (i < s_pl_n && s_pl_threads[i].tid != tid) i++;
        if (i == s_pl_n) {
            if (s_pl_n >= kPlMaxThreads) {   /* drop the threads that ended */
                int keep = 0;
                for (int j = 0; j < s_pl_n; j++)
                    if (syscall(SYS_tgkill, getpid(), (pid_t)s_pl_threads[j].tid, 0) == 0) s_pl_threads[keep++] = s_pl_threads[j];
                s_pl_n = keep;
            }
            if (s_pl_n >= kPlMaxThreads) return;
            i = s_pl_n++;
        } else if (s_pl_threads[i].kind == PK_MAIN || s_pl_threads[i].kind == PK_RSX ||
                   s_pl_threads[i].kind == PK_BE) {
            return;   /* critical threads also pass the worker hook */
        }
        s_pl_threads[i] = PlThread{ tid, k };
    }
    char b[64];
    if (sched_setaffinity(tid, sizeof(cpu_set_t), pl_set(k, nullptr)) == 0)
        fprintf(stderr, "[heat] placement: %d '%s' -> cpu %s\n", tid, kKindName[k], pl_str(pl_set(k, nullptr), b, sizeof b));
    else
        fprintf(stderr, "[heat] placement: %d '%s' refused (errno %d)\n", tid, kKindName[k], errno);
}

bool read_small(const char* path, char* buf, size_t cap)
{
    buf[0] = 0;
    FILE* f = fopen(path, "r");
    if (!f) return false;
    const size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    return n > 0;
}

/* Every 2 s from the monitor: each thread of the process to its set (a known
 * thread's mask can be reset by a cgroup move; new threads go to REST). */
void pl_sweep()
{
    if (!s_pl_on) return;
    DIR* d = opendir("/proc/self/task");
    if (!d) return;
    while (dirent* e = readdir(d)) {
        const int tid = atoi(e->d_name);
        if (tid <= 0) continue;
        PlaceKind k = PK_NONE;
        {
            std::lock_guard<std::mutex> lk(s_pl_mu);
            for (int i = 0; i < s_pl_n; i++) if (s_pl_threads[i].tid == tid) { k = s_pl_threads[i].kind; break; }
        }
        char path[64], comm[32];
        snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
        read_small(path, comm, sizeof comm);
        const cpu_set_t* want = pl_set(k, comm);
        cpu_set_t have;
        if (sched_getaffinity(tid, sizeof have, &have) == 0 && CPU_EQUAL(&have, want)) continue;
        sched_setaffinity(tid, sizeof(cpu_set_t), want);
    }
    closedir(d);
}

/* AFRO_SCHEDSTAT=1, every 10 s: threads that ran over 2% of the period. */
void schedstat_report(double period_s)
{
    struct Prev { int tid; unsigned long long run, wait; };
    static Prev prev[512];
    static int nprev;
    static bool first = true;
    DIR* d = opendir("/proc/self/task");
    if (!d) return;
    Prev cur[512];
    int ncur = 0;
    while (dirent* e = readdir(d)) {
        const int tid = atoi(e->d_name);
        if (tid <= 0 || ncur >= 512) continue;
        char path[64], buf[1024], comm[32];
        unsigned long long run = 0, wait = 0;
        snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", tid);
        if (!read_small(path, buf, sizeof buf) || sscanf(buf, "%llu %llu", &run, &wait) != 2) continue;
        cur[ncur++] = Prev{ tid, run, wait };
        if (first) continue;
        unsigned long long run0 = 0, wait0 = 0;
        bool found = false;
        for (int i = 0; i < nprev; i++) if (prev[i].tid == tid) { run0 = prev[i].run; wait0 = prev[i].wait; found = true; break; }
        if (!found) continue;
        const double runp = (run - run0) / (period_s * 1e7), waitp = (wait - wait0) / (period_s * 1e7);
        if (runp < 2.0) continue;
        snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
        read_small(path, comm, sizeof comm);
        if (char* nl = strchr(comm, '\n')) *nl = 0;
        int cpu = -1;
        snprintf(path, sizeof path, "/proc/self/task/%d/stat", tid);
        if (read_small(path, buf, sizeof buf)) {   /* field 39, after the ")" of comm */
            const char* q = strrchr(buf, ')');
            for (int f = 2; q && f < 39; f++) q = strchr(q + 1, ' ');
            if (q) cpu = atoi(q + 1);
        }
        fprintf(stderr, "[sched] %5d %-16s run %5.1f%%  runnable-waiting %5.1f%%  cpu %d\n", tid, comm, runp, waitp, cpu);
    }
    closedir(d);
    memcpy(prev, cur, sizeof(Prev) * (size_t)ncur);
    nprev = ncur;
    first = false;
}

/* ---------------------------------------------------------------------------
 * The monitor: loads, the frame-rate vote, thermal headroom. Ten wakeups a
 * second with the default timer slack; it does no work between them.
 * -----------------------------------------------------------------------*/
void* monitor(void*)
{
    prctl(PR_SET_NAME, "afro heat", 0, 0, 0);
    pl_init();
    const bool load_hints = !env_off("AFRO_LOAD_HINTS");
    const bool gstate = !env_off("AFRO_GAME_STATE");
    const bool thermal = !env_off("AFRO_THERMAL");
    const bool adpf_render = env_is("AFRO_ADPF_RENDER", "1");
    int32_t render_tid = 0;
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
    float last_headroom = -1.f;
    unsigned headroom_nans = 0;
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

        {   /* placement A/B: re-apply at once when the half flips */
            static int pl_last = -1;
            const int ph = pl_phase_on() ? 1 : 0;
            if (ph != pl_last) { if (pl_last >= 0) pl_sweep(); pl_last = ph; }
        }
        if (afro_ppu_hot_count) ppu_hot_refresh();   /* AFRO_PPU_HOT's A/B half */
        if (&g_afro_spu_native_ab) spu_native_refresh();
        if (++tick % 10) continue;   /* once a second from here */
        /* Opt-in AFRO_ADPF_RENDER=1: promote Afro's PPU render thread
         * ("ppu graphics::R") out of the power-efficient helpers session into
         * the critical ADPF session once it appears. */
        if (adpf_render && !render_tid) {
            DIR* d = opendir("/proc/self/task");
            if (d) {
                while (dirent* e = readdir(d)) {
                    const int tid = atoi(e->d_name);
                    if (tid <= 0) continue;
                    char path[64], comm[32];
                    snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
                    if (read_small(path, comm, sizeof comm) && strncmp(comm, "ppu graphics::R", 15) == 0) {
                        render_tid = tid;
                        std::lock_guard<std::mutex> lk(s_mu);
                        add(s_crit, render_tid);
                        drop(s_help, render_tid);
                        unpend(render_tid);
                        fprintf(stderr, "[adpf] promoted ppu graphics::R (tid %d) to critical\n", render_tid);
                        break;
                    }
                }
                closedir(d);
            }
        }
        sync_threads(now);
        if (tick % 600 == 0) {
            std::lock_guard<std::mutex> lk(s_mu);
            fprintf(stderr, "[adpf] threads: critical %d, helpers %d, on probation %u | setThreads %u+%u (refused %u+%u) | headroom %.2f (nan %u)\n",
                    s_crit.ntids, s_help.ntids, s_pend_n, s_crit.set_calls, s_help.set_calls,
                    s_crit.set_refused, s_help.set_refused, last_headroom, headroom_nans);
        }
        if (tick % 20 == 0) pl_sweep();
        if (s_schedstat && tick % 100 == 0) schedstat_report(10.0);
        const uint32_t p = s_presents.load();
        const double fps = (p - prev_presents) * 1e9 / (double)(now - prev_t);
        prev_presents = p; prev_t = now;

        if (vote_auto) {
            above = fps >= 29.5 ? above + 1 : 0;
            below = fps < 27.0 ? below + 1 : 0;
            if (!voted && above >= 3) { vote(30.f); voted = true; }
            else if (voted && below >= 4) { vote(0.f); voted = false; }
        }

        /* AThermal_getThermalHeadroom rate-limits callers at ~1 s (returning
         * NaN if called too often); poll every 5 s so readings stay valid. */
        if (s_thm && tick % 50 == 0) {
            const float h = s_th.headroom(s_thm, 10);
            if (h == h) {   /* NaN when asked too often or unsupported */
                last_headroom = h;
                std::lock_guard<std::mutex> lk(s_mu);
                const double want = h >= ease_at ? 1.0 + ease_pct / 100.0 : h < 0.75 ? 1.0 : s_ease;
                if (want != s_ease) {
                    fprintf(stderr, "[heat] headroom %.2f (10 s forecast): critical target x%.2f\n", h, want);
                    s_ease = want;
                }
            } else {
                headroom_nans++;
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
    if (tid == (int32_t)syscall(SYS_gettid)) pl_note(PK_WORKER);
    std::lock_guard<std::mutex> lk(s_mu);
    read_help_mode();
    if (s_down) return;
    if (s_help_mode == HELP_CRITICAL) {
        /* The whole-process session of the other ports: the same probation,
         * a short-lived thread is no better a member there. The main and
         * RSX threads are added by their own hooks. */
        for (int i = 0; i < s_crit.ntids; i++) if (s_crit.tids[i] == tid) return;
        pend(tid, mono_ns());
        return;
    }
    /* The main PPU thread passes here too (main.cpp): it stays critical. */
    for (int i = 0; i < s_crit.ntids; i++)
        if (s_crit.tids[i] == tid) {
            if (tid != s_rsx_tid && tid == (int32_t)syscall(SYS_gettid)) prctl(PR_SET_TIMERSLACK, 0UL, 0, 0, 0);
            return;
        }
    /* Not on the frame's critical path: Android's default slack (50 us) back,
     * so their sleeps and timed waits coalesce. */
    if (tid == (int32_t)syscall(SYS_gettid)) prctl(PR_SET_TIMERSLACK, 0UL, 0, 0, 0);
    if (s_help_mode == HELP_EFFICIENT) pend(tid, mono_ns());
}

/* Once per presented frame (main.cpp's present_guest_frame): the frame budget,
 * the wall time since the previous present, and how long rsx_backend_present()
 * itself blocked the RSX FIFO thread. */
extern "C" void afro_android_frame_detail(int64_t target_ns, int64_t wall_ns, int64_t present_ns)
{
    const int64_t now = mono_ns();
    s_last_present_ns.store(now);
    s_presents.fetch_add(1);
    /* The RSX thread named itself before rsx_backend_init, whose window and
     * surface calls attach it to the JVM, which renames it "Thread-N": the
     * first tablet run's profiles showed only Thread-3/Thread-4. Put the
     * name back once, from the first present on that thread. */
    { static std::atomic<int> renamed{0};
      if (!renamed.load(std::memory_order_relaxed) && s_rsx_tid == (int32_t)syscall(SYS_gettid)) {
          prctl(PR_SET_NAME, "rsx fifo", 0, 0, 0);
          renamed.store(1, std::memory_order_relaxed);
      } }

    std::lock_guard<std::mutex> lk(s_mu);
    if (s_down) return;
    if (!s_tried) init_locked();
    if (!s_mgr) return;

    /* The CPU time of the critical threads over the frame: the busier of
     * the main PPU, RSX FIFO, and RSX recording thread (inFAMOUS 1's
     * busiest-thread actual). Also keep each thread's own delta for the
     * 10 s breakdown and spike attribution. */
    auto delta = [](clockid_t c, int64_t& prev) -> int64_t {
        timespec ts;
        if (clock_gettime(c, &ts) != 0) return 0;
        const int64_t cpu = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
        const int64_t d = prev ? cpu - prev : 0;
        prev = cpu;
        return d;
    };
    const int64_t main_ns = s_main_clock_ok ? delta(s_main_clock, s_main_cpu_prev) : 0;
    const int64_t fifo_ns = s_rsx_clock_ok  ? delta(s_rsx_clock, s_rsx_cpu_prev)   : 0;
    const int64_t rec_ns  = s_be_clock_ok   ? delta(s_be_clock, s_be_cpu_prev)     : 0;
    int64_t cpu_ns = main_ns;
    if (!s_actual_main) {
        if (fifo_ns > cpu_ns) cpu_ns = fifo_ns;
        if (rec_ns > cpu_ns)  cpu_ns = rec_ns;
    }
    const int64_t start = s_frame_start_ns;
    s_frame_start_ns = now;
    int64_t actual = s_actual_wall || !s_main_clock_ok ? wall_ns : cpu_ns;
    /* AFRO_ADPF_ACTUAL=late: a frame that missed its slot was not waiting. */
    if (s_actual_late && wall_ns > target_ns + target_ns / 10 && wall_ns > actual) actual = wall_ns;
    if (actual <= 0 || !start) return;   /* the first frame */

    const int64_t target = (int64_t)(target_ns * s_ease);
    if (!ensure(s_crit, target)) return;
    if (s_help_mode == HELP_EFFICIENT) ensure(s_help, target_ns);

    if (actual < 100000) actual = 100000;
    if (actual > 250000000) actual = 250000000;
    /* Per-frame spike attribution (AFRO_SPIKE_MS, default 55 ms, 0 = off) and
     * 10 s per-thread summary: shows which thread spiked (main, fifo, rec,
     * gpu, present block, skinning burst, or cross-thread wait). */
    const int64_t g = rsx_vk_gpu_frame_ns ? rsx_vk_gpu_frame_ns() : 0;
    {
        static int64_t spike_ns = -1;
        static unsigned long long prev_skin = 0;
        if (spike_ns < 0) {
            const double ms = env_num("AFRO_SPIKE_MS", 55.0);
            spike_ns = ms > 0.0 ? (int64_t)(ms * 1e6) : 0;
        }
        const unsigned long long skin_now = &g_afro_skin_calls
            ? __atomic_load_n(&g_afro_skin_calls, __ATOMIC_RELAXED) : 0ull;
        const unsigned long long skin_d = skin_now - prev_skin;
        prev_skin = skin_now;

        static int64_t w_t0, w_cpu, w_cpu_max, w_gpu, w_gpu_max, w_wall, w_wall_max;
        static int64_t w_main, w_main_max, w_fifo, w_fifo_max, w_rec, w_rec_max, w_pres_max;
        static int w_n, w_gn, w_spikes;
        w_cpu += actual;   if (actual > w_cpu_max)     w_cpu_max = actual;
        w_main += main_ns; if (main_ns > w_main_max)   w_main_max = main_ns;
        w_fifo += fifo_ns; if (fifo_ns > w_fifo_max)   w_fifo_max = fifo_ns;
        w_rec += rec_ns;   if (rec_ns > w_rec_max)     w_rec_max = rec_ns;
        if (present_ns > w_pres_max) w_pres_max = present_ns;
        w_wall += wall_ns; if (wall_ns > w_wall_max)   w_wall_max = wall_ns;
        w_n++;
        if (g > 0) { w_gpu += g; if (g > w_gpu_max) w_gpu_max = g; w_gn++; }
        if (spike_ns > 0 && wall_ns >= spike_ns && wall_ns < 250000000LL) {
            if (++w_spikes <= 8) {
                fprintf(stderr, "[spike] wall %.1f ms (pres %.1f) | main %.1f fifo %.1f rec %.1f gpu %.1f ms | skin %llu\n",
                        wall_ns / 1e6, present_ns / 1e6, main_ns / 1e6, fifo_ns / 1e6,
                        rec_ns / 1e6, g > 0 ? g / 1e6 : 0.0, skin_d);
            }
        }
        if (!w_t0) w_t0 = now;
        if (now - w_t0 >= 10000000000LL) {
            fprintf(stderr, "[heat] frame work over %d frames: cpu %.2f ms (worst %.2f) [main %.1f/%.1f fifo %.1f/%.1f rec %.1f/%.1f pres max %.1f], gpu %.2f ms (worst %.2f, %d measured), wall %.2f ms (worst %.2f, spikes %d)\n",
                    w_n, w_cpu / 1e6 / w_n, w_cpu_max / 1e6,
                    w_main / 1e6 / w_n, w_main_max / 1e6,
                    w_fifo / 1e6 / w_n, w_fifo_max / 1e6,
                    w_rec / 1e6 / w_n, w_rec_max / 1e6,
                    w_pres_max / 1e6,
                    w_gn ? w_gpu / 1e6 / w_gn : 0.0, w_gpu_max / 1e6, w_gn,
                    w_wall / 1e6 / w_n, w_wall_max / 1e6, w_spikes);
            w_t0 = now;
            w_cpu = w_cpu_max = w_gpu = w_gpu_max = w_wall = w_wall_max = 0;
            w_main = w_main_max = w_fifo = w_fifo_max = w_rec = w_rec_max = w_pres_max = 0;
            w_n = w_gn = w_spikes = 0;
        }
    }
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
        s_api.wdSetTotal(s_wd, g > actual ? g : actual);
        s_api.wdSetGpu(s_wd, g > 0 ? g : 0);
        rc = s_api.reportActualWorkDuration2(s_crit.sess, s_wd);
    } else {
        rc = s_api.reportActualWorkDuration(s_crit.sess, actual);
    }
    if (rc) { close_group(s_crit, s_wd2 ? "reportActualWorkDuration2" : "reportActualWorkDuration", rc); return; }
    s_last_report_ns = now;
}

extern "C" void afro_android_frame(int64_t target_ns, int64_t wall_ns)
{
    afro_android_frame_detail(target_ns, wall_ns, 0);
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
    if (afro_ppu_hot_count) {
        s_ppu_hot_env = !env_off("AFRO_PPU_HOT");
        ppu_hot_refresh();
        const bool ab = rsx_ab_period() > 0.0 && rsx_ab_knob_listed("AFRO_PPU_HOT");
        fprintf(stderr, "[ppu-hot] %d functions at -O3, A/B %s%s\n", afro_ppu_hot_count(), ab ? "on" : "off",
                s_ppu_hot_env ? "" : " (AFRO_PPU_HOT=0: the -O1 bodies)");
    }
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
 * Placement (AFRO_*_CPUS) hooks in here too; see the top of the file.
 * -----------------------------------------------------------------------*/
/* The guest's main PPU thread: the frame's critical path. Named for profiles,
 * in the critical session, and its CPU clock is the session's actual. */
extern "C" void afro_android_main_thread(void)
{
    prctl(PR_SET_NAME, "ppu main", 0, 0, 0);
    pl_note(PK_MAIN);
    std::lock_guard<std::mutex> lk(s_mu);
    s_main_clock_ok = pthread_getcpuclockid(pthread_self(), &s_main_clock) == 0;
    const int32_t tid = (int32_t)syscall(SYS_gettid);
    add(s_crit, tid);
    drop(s_help, tid);
    unpend(tid);
}

/* The RSX FIFO thread, which runs the frame clock: the one thread that needs
 * microsecond sleeps (1 us timer slack), and in the critical session. It is a
 * CreateThread thread, so the toolkit's trampoline has already passed it
 * through ps3_android_adpf_register_thread as a worker: until 2026-12-26 that
 * left the busiest thread of the frame in the power-efficient helpers session
 * as well (first in every list of pc2's setThreads lines). */
extern "C" void afro_android_rsx_thread(void)
{
    prctl(PR_SET_NAME, "rsx fifo", 0, 0, 0);
    prctl(PR_SET_TIMERSLACK, 1000UL, 0, 0, 0);
    pl_note(PK_RSX);
    std::lock_guard<std::mutex> lk(s_mu);
    s_rsx_tid = (int32_t)syscall(SYS_gettid);
    s_rsx_clock_ok = pthread_getcpuclockid(pthread_self(), &s_rsx_clock) == 0;
    add(s_crit, s_rsx_tid);
    drop(s_help, s_rsx_tid);
    unpend(s_rsx_tid);
}

/* PS3RECOMP_ENG_BE_THREAD=1: the worker that replays the draw engine's
 * backend calls (libs/video/rsx_be_thread.h) is half of the RSX thread's
 * work, so it goes where that thread goes: the critical session, 1 us timer
 * slack (its idle naps are 20 us), and PK_BE placement (AFRO_BE_CPUS, defaults
 * to AFRO_RSX_CPUS when placement is enabled). */
extern "C" void ps3_android_rsx_backend_thread(void)
{
    prctl(PR_SET_NAME, "rsx record", 0, 0, 0);
    prctl(PR_SET_TIMERSLACK, 1000UL, 0, 0, 0);
    pl_note(PK_BE);
    std::lock_guard<std::mutex> lk(s_mu);
    s_be_clock_ok = pthread_getcpuclockid(pthread_self(), &s_be_clock) == 0;
    const int32_t tid = (int32_t)syscall(SYS_gettid);
    add(s_crit, tid);
    drop(s_help, tid);
    unpend(tid);
}
