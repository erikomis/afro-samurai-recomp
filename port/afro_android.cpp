/* Android: what tools/run.sh does on the Mac before the game starts, done
 * inside the app. Taken from the Heavenly Sword port's port/hs_android.cpp,
 * whose layout follows the PES 2013 and Resistance ports on the same tablet.
 * SCAFFOLDING: not yet built or run for Afro Samurai (docs/ANDROID.md).
 *
 * Every default below that is marked [HS] was chosen and measured on
 * Heavenly Sword's Android build (TB390FU tablet, its chapter 1 fight), not
 * on Afro Samurai. They are kept because they are generic (toolkit knobs, not
 * title code), but each has to be measured again here.
 *
 * Left out from hs_android.cpp, as Heavenly Sword's own: the WWS job-wait WFE
 * (HS_JOBWAIT_WFE, ldaxr+wfe in func_00CAE0E8/13C), the display gamma lift
 * (PS3_GAMMA=1.22 for HS's dark scenes), and the thread placer (FMOD's
 * "spu FMOD"/"ppu FMOD" threads to given clusters at nice -16, measured
 * neutral for the frame rate on HS and tied to its thread names).
 *
 * Everything lives in the app's internal storage (filesDir). Symlinks work
 * there, and reads do not go through the shared-storage FUSE layer:
 *
 *   <root>/disc/PS3_DISC.SFB, disc/PS3_GAME/...   the disc, streamed from the ISO
 *   <root>/elf/EBOOT.elf                           the EBOOT, decrypted on the Mac
 *   <root>/input.toml                              optional: the controls (port/input.toml)
 *   <root>/rpcs3/{overlay.ini,input.toml}          optional: the in-game menu's settings
 *   <root>/dev_flash/                              optional: firmware tree (FMOD's codecs)
 *   <root>/env.txt                                 optional: VAR=value per line, wins
 *
 * and the app makes, as run.sh does:
 *
 *   <root>/vfs/{PS3_DISC.SFB,PS3_GAME}             the disc VFS, symlinks only
 *   <root>/rpcs3/dev_hdd0/home/00000001/savedata   saves
 *   <root>/rpcs3/dev_hdd1/cache                    the title's cache partition
 *   <root>/cache/{spirv,pipeguard}, cache/vk_pipelines.bin
 *   <root>/log/boot-last.log                       all of stdout/stderr (also logcat, tag AfroSamurai)
 *
 * tools/android/push_data.sh fills in the inputs from the Mac. */
#ifdef __ANDROID__

#include <SDL2/SDL.h>
#include <android/log.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <jni.h>

#include <atomic>
#include <mutex>
#include <string>

static std::string s_root;
static FILE* s_logf = nullptr;
static int s_log_pipe[2] = { -1, -1 };

static void* log_pump(void*)
{
    char buf[4096];
    std::string line;
    for (;;) {
        const ssize_t n = read(s_log_pipe[0], buf, sizeof buf);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        if (s_logf) { fwrite(buf, 1, (size_t)n, s_logf); fflush(s_logf); }
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                __android_log_write(ANDROID_LOG_INFO, "AfroSamurai", line.c_str());
                line.clear();
            } else if (line.size() < 2000) {
                line.push_back(buf[i]);
            }
        }
    }
    return nullptr;
}

/* stdout and stderr go nowhere in an app: both go through a pipe to logcat
 * and to <root>/log/boot-last.log. The previous one is kept as boot-prev.log. */
static void log_start(void)
{
    const std::string dir = s_root + "/log";
    mkdir(dir.c_str(), 0755);
    rename((dir + "/boot-last.log").c_str(), (dir + "/boot-prev.log").c_str());
    s_logf = fopen((dir + "/boot-last.log").c_str(), "w");
    if (pipe(s_log_pipe) != 0) return;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    dup2(s_log_pipe[1], STDOUT_FILENO);
    dup2(s_log_pipe[1], STDERR_FILENO);
    pthread_t th;
    pthread_create(&th, nullptr, log_pump, nullptr);
    pthread_detach(th);
}

static void mkdirs(const std::string& path)
{
    std::string cur;
    size_t i = 0;
    while (i <= path.size()) {
        const size_t j = path.find('/', i);
        cur = path.substr(0, j == std::string::npos ? path.size() : j);
        if (!cur.empty()) mkdir(cur.c_str(), 0755);
        if (j == std::string::npos) break;
        i = j + 1;
    }
}

static bool exists(const std::string& p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

/* ln -sfn target link */
static void link_to(const std::string& target, const std::string& link)
{
    const size_t slash = link.rfind('/');
    if (slash != std::string::npos) mkdirs(link.substr(0, slash));
    char cur[4096];
    const ssize_t n = readlink(link.c_str(), cur, sizeof cur - 1);
    if (n >= 0) {
        cur[n] = 0;
        if (target == cur) return;
    }
    unlink(link.c_str());
    if (symlink(target.c_str(), link.c_str()) != 0)
        fprintf(stderr, "[android] symlink %s -> %s failed: %s\n", link.c_str(), target.c_str(),
                strerror(errno));
}

/* ---------------------------------------------------------------------------
 * Keeping the SoC clocked for a frame loop
 *
 * The game is bursty: the main PPU thread and the SPU job threads work a few
 * milliseconds, then wait on each other. Android's governors read the gaps as
 * idle and drop the clocks, and the next burst starts slow. Two native levers,
 * as the Resistance port (same tablet) uses them, after libadrenotools and
 * soyjxck/dod3-recomp:
 *
 *  - ADPF (APerformanceHint): one session told the frame budget and what each
 *    frame actually took, so the scheduler raises clocks ahead of a miss.
 *    Resolved with dlsym: the symbols are API 33/34. AFRO_ADPF=0 turns it off.
 *  - Adreno turbo: KGSL_PROP_PWRCTRL on /dev/kgsl-3d0 holds the GPU clock
 *    while the app is in front (given back in the background and at exit).
 *
 * Heat (2026-12-22, the owner: 100-105 C is not acceptable; the shared report
 * /Users/Shared/r1android/research/reports/android-cpu-heat-ideas-2026-12-22.md
 * sections 0-2 and 11). The other ports' defaults boost everything; this one
 * starts without them:
 *  - turbo OFF unless AFRO_ADRENO_TURBO=1: the GPU needs a fraction of the
 *    frame and shares the SoC's thermal budget with the CPU;
 *  - the session holds the critical path only, the guest's main PPU thread
 *    and the RSX FIFO thread (afro_android_main_thread/_rsx_thread); the
 *    other workers no longer join (PS3RECOMP_WORKER_QOS=0, which also leaves
 *    them Android's default timer slack). AFRO_ADPF_ALL=1 brings back the
 *    old session of every worker with 1 us slack;
 *  - the target is the real frame period (AFRO_ADPF_TARGET_MS, 33.3) and the
 *    actual is the main PPU thread's CPU time over the frame, not the wall
 *    time between presents, so waits do not read as work and a frame under
 *    30 fps does not ask for clocks forever. AFRO_ADPF_ACTUAL=wall reverts;
 *  - 1 us timer slack on the frame clock's thread alone.
 * Core pinning is not used: it measured worse on this SoC in the Resistance 2
 * port (8.5 against 12.5 fps).
 * -----------------------------------------------------------------------*/
#define AFRO_KGSL_IOC_TYPE      0x09
#define AFRO_KGSL_PROP_PWRCTRL  0xE
struct afro_kgsl_prop { unsigned int type; void* value; size_t sizebytes; };
#define AFRO_IOCTL_KGSL_SETPROPERTY _IOW(AFRO_KGSL_IOC_TYPE, 0x32, struct afro_kgsl_prop)

static bool env_off(const char* name)
{
    const char* e = getenv(name);
    return e && (strcmp(e, "0") == 0 || strcasecmp(e, "off") == 0);
}

static std::atomic<int> s_turbo{0};

static void set_turbo(int enable)
{
    if (enable) {   /* off by default (heat, above): AFRO_ADRENO_TURBO=1 holds the clock */
        const char* e = getenv("AFRO_ADRENO_TURBO");
        if (!(e && strcmp(e, "1") == 0)) return;
    }
    const int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return;
    uint32_t pwrctrl = enable ? 0u : 1u;   /* 0: no idle power control, clocks held */
    afro_kgsl_prop prop = { AFRO_KGSL_PROP_PWRCTRL, &pwrctrl, sizeof pwrctrl };
    const int rc = ioctl(fd, AFRO_IOCTL_KGSL_SETPROPERTY, &prop);
    close(fd);
    if (rc == 0 && s_turbo.exchange(enable ? 1 : 0) != (enable ? 1 : 0))
        printf("[android] Adreno turbo %s\n", enable ? "on" : "off");
}

struct APerformanceHintManager;
struct APerformanceHintSession;

namespace {

constexpr int kMaxTids = 32;

struct AdpfApi {
    APerformanceHintManager* (*getManager)(void);
    APerformanceHintSession* (*createSession)(APerformanceHintManager*, const int32_t*, size_t, int64_t);
    int64_t (*getPreferredUpdateRateNanos)(APerformanceHintManager*);
    int (*updateTargetWorkDuration)(APerformanceHintSession*, int64_t);
    int (*reportActualWorkDuration)(APerformanceHintSession*, int64_t);
    void (*closeSession)(APerformanceHintSession*);
    int (*setThreads)(APerformanceHintSession*, const pid_t*, size_t);
};

std::mutex s_mu;
AdpfApi s_api;
APerformanceHintManager* s_mgr;
APerformanceHintSession* s_sess;
bool s_tried, s_down;
int32_t s_tids[kMaxTids];
int s_ntids;
int64_t s_rate_ns, s_target_ns, s_last_report_ns, s_pending_max_ns;
/* The main PPU thread's CPU clock, and its reading at the last frame. */
clockid_t s_main_clock;
bool s_main_clock_ok, s_actual_wall;
int64_t s_main_cpu_prev;

int64_t mono_ns()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void prune_locked()
{
    const pid_t pid = getpid();
    int keep = 0;
    for (int i = 0; i < s_ntids; i++)
        if (syscall(SYS_tgkill, pid, (pid_t)s_tids[i], 0) == 0) s_tids[keep++] = s_tids[i];
    s_ntids = keep;
}

void push_threads_locked()
{
    prune_locked();
    if (!s_sess || !s_api.setThreads || s_ntids <= 0) return;
    pid_t pids[kMaxTids];
    for (int i = 0; i < s_ntids; i++) pids[i] = s_tids[i];
    s_api.setThreads(s_sess, pids, (size_t)s_ntids);
}

void close_locked(const char* why, int rc)
{
    fprintf(stderr, "[adpf] %s failed (%d): session closed\n", why, rc);
    if (s_sess && s_api.closeSession) s_api.closeSession(s_sess);
    s_sess = nullptr;
    s_target_ns = s_last_report_ns = s_pending_max_ns = 0;
}

void init_locked()
{
    s_tried = true;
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
#undef AFRO_SYM
    if (!s_api.getManager || !s_api.createSession || !s_api.getPreferredUpdateRateNanos ||
        !s_api.updateTargetWorkDuration || !s_api.reportActualWorkDuration || !s_api.closeSession ||
        !(s_mgr = s_api.getManager())) {
        dlclose(lib);
        s_api = {};
        s_mgr = nullptr;
        return;
    }
    s_rate_ns = s_api.getPreferredUpdateRateNanos(s_mgr);
}

}  // namespace

static void adpf_add(int32_t tid)
{
    if (tid <= 0) return;
    std::lock_guard<std::mutex> lk(s_mu);
    if (s_down) return;
    for (int i = 0; i < s_ntids; i++)
        if (s_tids[i] == tid) return;
    if (s_ntids >= kMaxTids) prune_locked();
    if (s_ntids >= kMaxTids) return;
    s_tids[s_ntids++] = tid;
    push_threads_locked();
}

/* The toolkit's workers (host_worker_qos.h). With the default
 * PS3RECOMP_WORKER_QOS=0 they never call this; AFRO_ADPF_ALL=1 lets them in. */
extern "C" void ps3_android_adpf_register_thread(int32_t tid)
{
    adpf_add(tid);
}

/* Once per presented frame, from the frame clock (main.cpp): the frame
 * budget and how long this frame took, present to present. */
extern "C" void afro_android_frame(int64_t target_ns, int64_t actual_ns)
{
    std::lock_guard<std::mutex> lk(s_mu);
    if (s_down) return;
    if (!s_tried) {
        init_locked();
        const char* a = getenv("AFRO_ADPF_ACTUAL");
        s_actual_wall = a && strcmp(a, "wall") == 0;
        fprintf(stderr, "[adpf] actual = %s\n", s_actual_wall || !s_main_clock_ok
                ? "wall time between presents" : "main PPU thread CPU time");
    }
    if (!s_mgr) return;
    if (!s_actual_wall && s_main_clock_ok) {
        timespec ts;
        if (clock_gettime(s_main_clock, &ts) == 0) {
            const int64_t cpu = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
            const int64_t d = s_main_cpu_prev ? cpu - s_main_cpu_prev : 0;
            s_main_cpu_prev = cpu;
            if (d <= 0) return;   /* first frame */
            actual_ns = d;
        }
    }
    if (!s_sess) {
        prune_locked();
        if (s_ntids <= 0) return;
        s_sess = s_api.createSession(s_mgr, s_tids, (size_t)s_ntids, target_ns);
        if (!s_sess) {
            fprintf(stderr, "[adpf] createSession failed (%d threads): off\n", s_ntids);
            s_mgr = nullptr;
            return;
        }
        s_target_ns = target_ns;
        fprintf(stderr, "[adpf] session: %d threads, target %.1f ms, setThreads %s\n",
                s_ntids, target_ns / 1e6, s_api.setThreads ? "yes" : "no");
    }
    if (target_ns != s_target_ns) {
        const int rc = s_api.updateTargetWorkDuration(s_sess, target_ns);
        if (rc) { close_locked("updateTargetWorkDuration", rc); return; }
        s_target_ns = target_ns;
    }
    if (actual_ns < 100000) actual_ns = 100000;
    if (actual_ns > 250000000) actual_ns = 250000000;
    /* No faster than the manager wants; keep the worst frame in between. */
    const int64_t now = mono_ns();
    if (s_rate_ns > 0 && s_last_report_ns && now - s_last_report_ns < s_rate_ns * 3 / 4) {
        if (actual_ns > s_pending_max_ns) s_pending_max_ns = actual_ns;
        return;
    }
    if (s_pending_max_ns > actual_ns) actual_ns = s_pending_max_ns;
    s_pending_max_ns = 0;
    const int rc = s_api.reportActualWorkDuration(s_sess, actual_ns);
    if (rc) { close_locked("reportActualWorkDuration", rc); return; }
    s_last_report_ns = now;
}

static void adpf_reset_clock()
{
    std::lock_guard<std::mutex> lk(s_mu);
    s_target_ns = s_last_report_ns = s_pending_max_ns = 0;
}

static void perf_atexit()
{
    set_turbo(0);
    std::lock_guard<std::mutex> lk(s_mu);
    s_down = true;
    if (s_sess && s_api.closeSession) s_api.closeSession(s_sess);
    s_sess = nullptr;
}

#ifdef AFRO_PGO_GENERATE
extern "C" void __llvm_profile_set_filename(const char*);   /* compiler-rt's profile runtime */
extern "C" int __llvm_profile_write_file(void);
#endif

static int lifecycle_watch(void*, SDL_Event* ev)
{
    switch (ev ? ev->type : 0) {
    case SDL_APP_WILLENTERBACKGROUND:
    case SDL_APP_TERMINATING:
#ifdef AFRO_PGO_GENERATE
        __llvm_profile_write_file();
#endif
        set_turbo(0);
        adpf_reset_clock();
        break;
    case SDL_APP_DIDENTERFOREGROUND:
        set_turbo(1);
        adpf_reset_clock();
        break;
    default:
        break;
    }
    return 1;
}

/* ---------------------------------------------------------------------------
 * Thread names
 *
 * The guest's main thread and the RSX FIFO thread named for simpleperf and
 * top -H (main.cpp calls these). Heavenly Sword also moved threads between
 * the core clusters here (a placer loop over /proc/self/task); that is left
 * out: it was neutral for HS's frame rate, and what it did for audio was tied
 * to HS's FMOD thread names. Look at Afro's thread names on the tablet first.
 * -----------------------------------------------------------------------*/
/* The guest's main PPU thread: the frame's critical path. Named for profiles,
 * in the ADPF session, and its CPU clock is the session's actual. */
extern "C" void afro_android_main_thread(void)
{
    prctl(PR_SET_NAME, "ppu main", 0, 0, 0);
    {
        std::lock_guard<std::mutex> lk(s_mu);
        s_main_clock_ok = pthread_getcpuclockid(pthread_self(), &s_main_clock) == 0;
    }
    adpf_add((int32_t)syscall(SYS_gettid));
}

/* The RSX FIFO thread, which runs the frame clock: the one thread that needs
 * microsecond sleeps (1 us timer slack), and in the session. */
extern "C" void afro_android_rsx_thread(void)
{
    prctl(PR_SET_NAME, "rsx fifo", 0, 0, 0);
    prctl(PR_SET_TIMERSLACK, 1000UL, 0, 0, 0);
    adpf_add((int32_t)syscall(SYS_gettid));
}

#ifdef AFRO_PGO_GENERATE
/* The instrumented build (AFRO_PGO=generate): the counters go to
 * files/pgo/afro-<pid>.profraw. Android ends an app without running atexit, so
 * they are written every 30 s and when the app goes to the background;
 * tools/android/pgo.sh pulls them. */
static void* pgo_loop(void*)
{
    prctl(PR_SET_NAME, "afro pgo", 0, 0, 0);
    for (;;) {
        sleep(30);
        __llvm_profile_write_file();
    }
    return nullptr;
}
static void pgo_start(const std::string& root)
{
    mkdir((root + "/pgo").c_str(), 0755);
    static std::string pattern = root + "/pgo/afro-%p.profraw";
    __llvm_profile_set_filename(pattern.c_str());
    pthread_t t;
    if (pthread_create(&t, nullptr, pgo_loop, nullptr) == 0) pthread_detach(t);
    printf("[android] PGO: instrumented build, counters to %s\n", pattern.c_str());
}
#endif

/* ---------------------------------------------------------------------------
 * On-screen controls
 *
 * AfroActivity's TouchControls view draws the pad over the game and sends its
 * state here from the UI thread on every change: buttons as CELL_PAD_CTRL_*
 * bits, the sticks packed lx | ly<<8 | rx<<16 | ry<<24. cellPad merges it
 * into port 0, so a real controller and the touch pad work together.
 * -----------------------------------------------------------------------*/
extern "C" void ps3_pad_touch_set(uint32_t buttons, uint32_t axes);

extern "C" JNIEXPORT void JNICALL
Java_io_github_afrosamurairecomp_AfroActivity_nativeTouchPad(JNIEnv*, jclass, jint buttons, jint axes)
{
    static std::atomic<bool> s_said{false};
    if (buttons && !s_said.exchange(true))
        printf("[touch] on-screen pad: first press (buttons 0x%04X)\n", (unsigned)buttons);
    ps3_pad_touch_set((uint32_t)buttons, (uint32_t)axes);
}

/* Tilt: the tablet's gravity sensor as the SIXAXIS (TiltSensor.java), only
 * with AFRO_TILT=1 in env.txt: Heavenly Sword reads the DS3's tilt, and
 * whether Afro Samurai does has not been checked. Readings in DS3 units,
 * 512 the centre. */
extern "C" void ps3_pad_tilt_set(int on, uint32_t x, uint32_t y, uint32_t z, uint32_t g);

extern "C" JNIEXPORT void JNICALL
Java_io_github_afrosamurairecomp_AfroActivity_nativeTilt(JNIEnv*, jclass, jboolean on,
                                                         jint x, jint y, jint z, jint g)
{
    static std::atomic<int> s_said{-1};
    const int now = on ? 1 : 0;
    if (s_said.exchange(now) != now)
        printf("[tilt] tablet tilt as the SIXAXIS: %s\n", now ? "on" : "off");
    ps3_pad_tilt_set(now, (uint32_t)x, (uint32_t)y, (uint32_t)z, (uint32_t)g);
}

static void set_default(const char* name, const std::string& value)
{
    setenv(name, value.c_str(), 0);
}

/* <root>/env.txt: VAR=value per line, # comments; these override the defaults. */
static void read_env_file(void)
{
    FILE* f = fopen((s_root + "/env.txt").c_str(), "r");
    if (!f) return;
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || !*p) continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* v = eq + 1;
        size_t len = strlen(v);
        while (len && (v[len - 1] == '\n' || v[len - 1] == '\r')) v[--len] = 0;
        setenv(p, v, 1);
        printf("[android] env.txt: %s=%s\n", p, v);
    }
    fclose(f);
}


void afro_android_setup(int* argc, char*** argv)
{
    const char* internal = SDL_AndroidGetInternalStoragePath();
    s_root = internal ? internal : "/data/local/tmp/afrosamurai";
    if (const char* r = getenv("AFRO_ROOT"); r && *r) s_root = r;
    mkdirs(s_root);
    log_start();
    printf("[android] root %s\n", s_root.c_str());

    read_env_file();

    const std::string r = s_root;
    /* run.sh: PS3_GAME is linked into the VFS root, so /dev_bdvd resolves into
     * the disc while the saves and caches stay outside it. */
    link_to(r + "/disc/PS3_DISC.SFB", r + "/vfs/PS3_DISC.SFB");
    link_to(r + "/disc/PS3_GAME", r + "/vfs/PS3_GAME");
    mkdirs(r + "/rpcs3/dev_hdd0/game");
    mkdirs(r + "/rpcs3/dev_hdd0/home/00000001/savedata");
    mkdirs(r + "/rpcs3/dev_hdd1/cache");
    mkdirs(r + "/cache/spirv");
    mkdirs(r + "/cache/pipeguard");

    setenv("AFRO_ROOT", r.c_str(), 1);
    set_default("PS3_VFS_ROOT", r + "/vfs");
    set_default("PS3_HDD0_ROOT", r + "/rpcs3/dev_hdd0");
    set_default("PS3_HDD1_ROOT", r + "/rpcs3/dev_hdd1");
    set_default("PS3_GAMEDATA_ROOT", r + "/rpcs3");
    set_default("PS3_BOOT_PATH", "/dev_bdvd/PS3_GAME/USRDIR/EBOOT.BIN");
    /* The guest shaders' SPIR-V, kept across runs (the Mac keeps MSL in
     * cache/msl for the same reason). */
    set_default("PS3RECOMP_SPIRV_CACHE", r + "/cache/spirv");
    /* Adreno's shader compiler can crash in vkCreateGraphicsPipelines: the
     * pair that killed a run is skipped on the next one (rsx_vulkan_backend.c). */
    set_default("PS3RECOMP_VK_PIPE_GUARD", r + "/cache/pipeguard");
    set_default("PS3RECOMP_VK_PIPELINE_CACHE", r + "/cache/vk_pipelines.bin");
    /* FFmpeg for PAMF movies, in the APK beside libmain.so when the build had
     * it (package_apk.sh); dlopen finds it by name there. Afro's movies seen
     * so far are Bink, which the game's own lifted code decodes. */
    set_default("PS3RECOMP_FFMPEG_AVCODEC", "libavcodec.so");
    set_default("PS3RECOMP_FFMPEG_AVUTIL", "libavutil.so");
    if (exists(r + "/dev_flash/sys")) set_default("PS3_DEV_FLASH", r + "/dev_flash");
    /* run.sh: the in-game menu (L3+R3, the touch pad's MENU) keeps what the
     * player changes in rpcs3/overlay.ini and the bindings it rebinds in
     * rpcs3/input.toml; the controls are what it saved, else the port's own
     * layout (port/input.toml, pushed as <root>/input.toml). In the v20
     * toolkit that menu is drawn by ps3_overlay.mm, on the Metal backend
     * only: on Vulkan there is no menu yet, so overlay.ini and the accent
     * are set for when there is one; cellPad still reads both input maps. */
    set_default("PS3_OVERLAY_INI", r + "/rpcs3/overlay.ini");
    set_default("PS3_INPUT_MAP_SAVE", r + "/rpcs3/input.toml");
    if (exists(r + "/rpcs3/input.toml")) set_default("PS3_INPUT_MAP", r + "/rpcs3/input.toml");
    else if (exists(r + "/input.toml")) set_default("PS3_INPUT_MAP", r + "/input.toml");
    set_default("PS3_OVERLAY_ACCENT", "C8102E");
    set_default("PS3_TITLE", "Afro Samurai");
    set_default("PS3_VERBOSE", "0");
    set_default("PS3_PAD_LIGHT", "D6AA46");
    /* [HS] SDL's AAudio stream asks for more slack than CoreAudio's (PES 2013,
     * the Resistance ports and HS, same tablet; the Mac runs Afro at 1). ITU
     * downmix avoids hard-clipping on loud 7.1 mixes (HS's fights; the Mac's
     * 7.1 -> stereo downmix of Afro's fights clipped 0.05-0.3% of samples). */
    set_default("AUDIO_ELASTIC", "16");
    set_default("PS3_AUDIO_DOWNMIX", "itu");
    /* The Vulkan backend with its SDL window and the guest's own programs
     * through the shared draw engine, draws batched per submission. */
    set_default("PS3RECOMP_VK_WINDOW", "1");
    set_default("PS3RECOMP_FULLSCREEN", "1");
    set_default("PS3RECOMP_VK_GUEST_PROGRAMS", "1");
    set_default("VK_DRAW_BATCH", "1");
    /* [HS] 2-slot async batching: RSX thread 11.6% -> 7.05% of samples on
     * HS, no visual change there. */
    set_default("VK_DRAW_BATCH_ASYNC", "1");
    set_default("VK_DRAW_BATCH_MAX", "1024");
    /* [HS] fragment/attachment/transfer stages in the render-pass
     * dependencies instead of ALL_COMMANDS. */
    set_default("VK_NARROW_BARRIERS", "1");
    /* [HS] a 720-row swapchain (override with 0 or 1080 in env.txt): the
     * display hardware scales it to the panel (3504x2190 on the TB390FU) at
     * no GPU cost, about 8x fewer present pixels than native. Afro renders
     * 1280x720, so nothing of the game's own image is lost. */
    set_default("PS3RECOMP_VK_SWAPCHAIN_MAX_H", "720");
    /* [HS] the frame clock's idle sleep: 250 us. HS went down to it from
     * 100 us to cut wakeups on mobile cores, relying on g_gcm_put_doorbell
     * for instant wakes. Afro's Mac default is 1000 us, and the v20 toolkit
     * has no doorbell (main.cpp's weak one stays null), so here 250 us is
     * four times as many wakeups as on the Mac: measure 250 against 1000. */
    set_default("PS3_FRAMECLOCK_US", "250");
    /* [HS] no per-read TLS counters in vm_read8/16/32/64, the stuck-GETLLAR
     * report, the MFC DMA repeat watchdog and the recent-PC ring: in a
     * dlopen'd library every thread-local access is a __tlsdesc_dynamic call
     * (about 3% of HS's CPU). Set them to 1 in env.txt to debug a hang. */
    set_default("PPU_HOTREAD", "0");
    set_default("SPU_SPIN_WATCH", "0");
    set_default("SPU_DMA_REPEAT_LIMIT", "0");
    set_default("SPU_RECENT_PC", "0");
    /* [HS] full texture rehashes spread over 32 frames instead of 8 (the
     * sparse hash still runs every frame and catches dynamic uploads). */
    set_default("PS3RECOMP_ENG_TEXHASH_EVERY", "32");
    /* [HS] a short lock-line spin (~5 us) before the futex park: contended
     * SPU GETLLAR/PUTLLC handoffs stay quick without burning cores.
     * (SPU_LLAR_PARK, which HS also sets, does not exist in ../ps3recomp-afro20
     * and is not set here.) */
    set_default("SPU_LOCKLINE_SPIN", "512");
    /* No keyboard on a tablet: SDL controllers (and the touch pad) only. */
    set_default("PAD_NO_KEYBOARD", "1");

    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    /* A tablet's accelerometer is not a pad: SDL would list it as joystick 0. */
    SDL_SetHint(SDL_HINT_ACCELEROMETER_AS_JOYSTICK, "0");

    /* Heat: no process-wide 1 us timer slack (HS sets it): only the frame
     * clock's thread gets it (afro_android_rsx_thread). The toolkit's workers
     * neither set it nor join ADPF unless AFRO_ADPF_ALL=1. */
    {
        const char* all = getenv("AFRO_ADPF_ALL");
        if (!(all && strcmp(all, "1") == 0)) set_default("PS3RECOMP_WORKER_QOS", "0");
    }
    set_turbo(1);   /* a no-op unless AFRO_ADRENO_TURBO=1 */
#ifdef AFRO_PGO_GENERATE
    pgo_start(r);
#endif
    std::atexit(perf_atexit);
    SDL_AddEventWatch(lifecycle_watch, nullptr);

    static std::string eboot = r + "/elf/EBOOT.elf";
    if (const char* e = getenv("AFRO_EBOOT"); e && *e) eboot = e;
    if (!exists(eboot))
        fprintf(stderr, "[android] %s is missing: copy the game from the Mac "
                        "(tools/android/push_data.sh)\n", eboot.c_str());
    static char arg0[] = "AfroSamuraiRecomp";
    static char* av[3] = { arg0, (char*)eboot.c_str(), nullptr };
    *argc = 2;
    *argv = av;
}

#endif /* __ANDROID__ */
