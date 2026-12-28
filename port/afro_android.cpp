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
 *   <root>/cache/{spirv,pipeguard}, cache/vk_pipelines2.bin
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
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <jni.h>
#include <malloc.h>

#include <atomic>
#include <mutex>
#include <string>

static std::string s_root;
static FILE* s_logf = nullptr;
static int s_log_pipe[2] = { -1, -1 };

static int64_t log_mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static bool log_is_flip_spam(const std::string& line)
{
    return line.compare(0, 28, "[cellGcmSys] SetPrepareFlip(") == 0 ||
           line.compare(0, 30, "[cellGcmSys] SetFlipImmediate(") == 0;
}

static bool log_is_urgent(const std::string& line)
{
    return line.find("ERROR") != std::string::npos ||
           line.find("FATAL") != std::string::npos ||
           line.find("FAULT") != std::string::npos ||
           line.find("HALT") != std::string::npos ||
           line.find("HANG") != std::string::npos ||
           line.find("crash") != std::string::npos ||
           line.compare(0, 5, "[ab] ") == 0 ||
           line.compare(0, 7, "[heat] ") == 0 ||
           line.compare(0, 8, "[spike] ") == 0 ||
           line.compare(0, 10, "[RSX FPS] ") == 0 ||
           line.compare(0, 13, "[spu-native] ") == 0;
}

static void* log_pump(void*)
{
    prctl(PR_SET_NAME, "afro log", 0, 0, 0);
    setpriority(PRIO_PROCESS, 0, 10);
    char buf[4096];
    std::string line;
    line.reserve(256);
    unsigned flip_lines = 0;
    int keep_all = -1;
    bool dirty = false;
    int64_t last_flush_ms = log_mono_ms();

    auto emit_line = [&](const std::string& s) {
        if (log_is_flip_spam(s)) {
            if (++flip_lines > 20) {
                if (keep_all < 0) {
                    const char* e = getenv("AFRO_LOG_ALL");
                    keep_all = (e && *e && strcmp(e, "0") != 0) ? 1 : 0;
                    if (!keep_all) {
                        static const char note[] =
                            "[android] suppressing per-frame SetPrepareFlip/SetFlipImmediate logs (AFRO_LOG_ALL=1 to keep)\n";
                        if (s_logf) { fwrite(note, 1, sizeof(note) - 1, s_logf); dirty = true; }
                        __android_log_write(ANDROID_LOG_INFO, "AfroSamurai",
                            "[android] suppressing per-frame SetPrepareFlip/SetFlipImmediate logs (AFRO_LOG_ALL=1 to keep)");
                    }
                }
                if (!keep_all) return;
            }
        }
        if (s_logf) {
            fwrite(s.data(), 1, s.size(), s_logf);
            fputc('\n', s_logf);
            dirty = true;
            if (log_is_urgent(s)) { fflush(s_logf); dirty = false; last_flush_ms = log_mono_ms(); }
        }
        __android_log_write(ANDROID_LOG_INFO, "AfroSamurai", s.c_str());
    };

    for (;;) {
        const ssize_t n = read(s_log_pipe[0], buf, sizeof buf);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                emit_line(line);
                line.clear();
            } else if (line.size() < 2000) {
                line.push_back(buf[i]);
            }
        }
        if (dirty && s_logf) {
            const int64_t now_ms = log_mono_ms();
            if (now_ms - last_flush_ms >= 500) {
                fflush(s_logf);
                dirty = false;
                last_flush_ms = now_ms;
            }
        }
    }
    if (!line.empty()) emit_line(line);
    if (s_logf && dirty) fflush(s_logf);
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
    setvbuf(stderr, nullptr, _IOLBF, 0);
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
 * Clocks, heat and frame pacing live in afro_heat.cpp (turbo, the ADPF
 * sessions, load hints, thermal headroom, the frame-rate vote, the thread
 * names of the critical path).
 * -----------------------------------------------------------------------*/
extern "C" void afro_heat_set_turbo(int enable);
extern "C" void afro_heat_reset_clock(void);
extern "C" void afro_heat_atexit(void);
extern "C" void afro_heat_start(void);
static void set_turbo(int enable) { afro_heat_set_turbo(enable); }
static void adpf_reset_clock() { afro_heat_reset_clock(); }
static void perf_atexit() { afro_heat_atexit(); }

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
    /* vk_pipelines2.bin: until toolkit 9b4df321 a run kept saving the pipeline
     * cache after the GPU was lost, and that blob made every later run lose
     * the device too (2026-12-26: pc1/pc2 clean for 900 s without it, pc3
     * faulted at 417 s with it restored). A new name drops what older builds
     * left; the old file goes. */
    unlink((r + "/cache/vk_pipelines.bin").c_str());
    unlink((r + "/cache/vk_pipelines.bin.tmp").c_str());
    set_default("PS3RECOMP_VK_PIPELINE_CACHE", r + "/cache/vk_pipelines2.bin");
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
     * SPU GETLLAR/PUTLLC handoffs stay quick without burning cores. */
    set_default("SPU_LOCKLINE_SPIN", "512");
    /* Heat: waits that block instead of spinning or making syscalls, none
     * of them a change to any result (the toolkit's comments; all measured on
     * other ports, not on Afro):
     *  - [HS] SPU_LLAR_BACKOFF=64 + SPU_LLAR_PARK=1: a GETLLAR spinner parks
     *    on a condition variable (HS: sched_yield 4.3% -> 0.06% of samples);
     *  - [inF1] SPU_CH_GENWAIT=1: a blocked SPU channel read sleeps on the
     *    condvar's generation instead of polling every 10 ms (11.8 -> 12.3
     *    fps there);
     *  - [PES] SPU_FLOAT_RZ=1: single-precision SPU float ops run natively in
     *    the round-toward-zero mode the SPU uses, exact, about 3x the float
     *    throughput of the checked helpers (PES: -8% CPU).
     * SPU_APPROX_FLOAT (+5.3% on inF2, results differ for extended-range
     * values) and VK_SET_SPLIT (+4-5% on inF2) stay off until an A/B on the
     * tablet: the owner's rule is no visible change. */
    set_default("SPU_LLAR_BACKOFF", "64");
    set_default("SPU_LLAR_PARK", "1");
    /* SPU_LLAR_MULTI=1: the backoff also sees a poll that walks several
     * lines. The first tablet run had the SPU worker (spu_0001) polling eight
     * workload counters in turn at 99.8% of the prime core; one line at a
     * time, the backoff never started. */
    set_default("SPU_LLAR_MULTI", "1");
    /* PS3RECOMP_VK_HOST_ALLOC=2: the Adreno driver's host memory through the
     * backend's callbacks, with a per-thread cache of freed blocks that never
     * goes back to the kernel. The driver makes ~250k allocations a second in
     * the village fight (=1 counts them), and the cache serves ~70%. Tablet,
     * two interleaved pairs behind the thermal gate: 21.48/20.26 fps against
     * 19.10/18.78 for the defaults (+10%), no error, native heap +33 MB. */
    set_default("PS3RECOMP_VK_HOST_ALLOC", "2");
    /* The draw's fetch plan decodes only the attributes its vertex program
     * reads (tests/test_vertex_fetch_plan_layout.c: same vertices). In-run
     * A/B on the tablet (PS3RECOMP_AB_PERIOD=10, on/off every 10 s in the
     * village fight, so both halves share the heat): +1.81 and +1.14 fps
     * (paired +1.50/+1.30) against a null control of +0.40/-1.03. */
    set_default("PS3RECOMP_ENG_PLAN_LAYOUT", "1");
    /* A released colour target's image, memory and view are reused by the next
     * target of that format and size: the village fight redeclares one
     * address as 2560x720 and 1280x720 every frame (60 creates a second,
     * vkAllocateMemory ~4% of the RSX thread). In-run A/B, 600 s: the FIFO
     * thread's CPU per frame -7.1% against the null control's -2.8% (the pad
     * script's 12 s cycle met the 6 s period), fps +0.3-0.8 in four runs; no
     * Vulkan error, screenshots correct. Less CPU per frame is less heat. */
    set_default("VK_TARGET_POOL", "4");
    /* The vertex cache drops a first-sighting marker (a draw seen once, no
     * vertices kept) after 4 frames instead of 60. Ring-buffer geometry has a
     * new address every frame; its markers filled the 8192-slot table and
     * the trim emptied it, real entries too. In-run A/B, 600 s, period 5:
     * fps +1.27 (paired, t 3.7), the FIFO thread's CPU per frame -8.2%
     * against the null control's +0.4%; no Vulkan error, screenshots
     * correct. */
    set_default("PS3RECOMP_ENG_VCACHE_MARKER_AGE", "4");
    set_default("SPU_CH_GENWAIT", "1");
    set_default("SPU_FLOAT_RZ", "1");
    /* GPU time of each frame's batches (timestamp queries, read without a
     * stall): the GPU part of the ADPF report (afro_heat.cpp). */
    set_default("PS3RECOMP_VK_GPU_TIME", "1");
    /* [R1, inF2] a destroyed texture view evicts only the descriptor sets
     * that name it, instead of the whole cache, which under async batching
     * also forced a wait on every batch in flight. VK_SUBMIT_THREAD (async
     * slot submits off the RSX thread; inF2: RSX busy 92% -> 78%, +0 fps)
     * stays off until an A/B. */
    set_default("VK_DC_EVICT", "1");
    /* The FIFO thread's command words: GCM_ENGINE_RUNS=1 hands method runs to
     * the draw engine whole instead of one word at a time through the
     * diagnostic loop, and GCM_FAST_BURST=1 (needs it) sends a plain
     * incrementing run in one call. VK_DC_LAST=1: a draw with the last draw's
     * views and samplers takes its descriptor set without a lookup. In-run
     * A/Bs on the tablet, 600 s each, period 5, village fight: the FIFO
     * thread's CPU per frame -4.2% (runs), -6.7% (burst on top of runs),
     * -2.6% (desc last), fps paired +0.43/+0.50/+0.41; 300 s with runs on
     * alone at 24.56 fps (worst 5 s 17.3). No Vulkan error, screenshots
     * correct. */
    set_default("GCM_ENGINE_RUNS", "1");
    set_default("GCM_FAST_BURST", "1");
    set_default("VK_DC_LAST", "1");
    /* [inF1] PS3RECOMP_ENG_BE_THREAD=1: the draw engine queues its Vulkan
     * recording to a second thread ("rsx record", in the critical ADPF
     * session through ps3_android_rsx_backend_thread), so the FIFO thread
     * decodes the next draws while the last ones are recorded. Tablet,
     * interleaved boot pairs of 600 s in the village fight: 26.36/25.84 fps
     * against 23.88/23.15 (+2.6), worst 5 s 17.0/16.4 against 14.5/14.1;
     * 3-4 C warmer (one more busy thread, the FIFO thread 58% of a core
     * instead of ~73%). No Vulkan error, screenshots correct. */
    set_default("PS3RECOMP_ENG_BE_THREAD", "1");
    /* PS3RECOMP_ENG_BE_THREAD_SNAPQ=1 (toolkit 983d8daa): a depth or colour
     * snapshot the engine has taken before is queued to the recording thread
     * (colour copies retaken in place) instead of draining the ring for a
     * direct call. Build 26, alternating runs of 600 s in the village fight:
     * on 28.17 / 27.99 fps against off 27.30 / 27.47 (+0.7), worst 5 s
     * 17.4-18.6 either way, same top temperature; 10 screenshots per run
     * correct, no Vulkan error. */
    set_default("PS3RECOMP_ENG_BE_THREAD_SNAPQ", "1");
    /* PS3RECOMP_ENG_BE_THREAD_PRESENTQ=1 (toolkit 759bcc7a): the present is
     * queued to the recording thread too, so the engine's thread goes on to
     * the next frame instead of waiting for the last one to be recorded and
     * submitted. In-run A/B, 600 s, village fight: fps paired +0.56 (t 2.6),
     * FIFO thread CPU per frame -13.8%, worst 5 s no worse, no Vulkan error,
     * screenshots correct. Tested with the 32 MB ring: a frame queues ~16.5 MB
     * and the engine now runs a frame ahead. */
    set_default("PS3RECOMP_ENG_BE_THREAD_PRESENTQ", "1");
    set_default("PS3RECOMP_ENG_BE_THREAD_MB", "32");
    /* Vertex path: PS3RECOMP_ENG_REFS_MEMO=1 keeps a draw's attribute
     * reference list while its registers stay, PS3RECOMP_VTX_FETCH_SIMD=1
     * decodes vertex attributes with NEON (same bytes, the toolkit's tests).
     * In-run A/Bs on the tablet, 600 s, period 5: FIFO thread CPU per frame
     * -5.0% / -7.3%, fps paired +0.47 / +0.58; no Vulkan error, screenshots
     * correct. PS3RECOMP_ENG_VCACHE_RECYCLE measured worse (+5.8% CPU) and
     * stays off. */
    set_default("PS3RECOMP_ENG_REFS_MEMO", "1");
    set_default("PS3RECOMP_VTX_FETCH_SIMD", "1");
    /* Engine decode memos (toolkit 6dc990f2..949e5688): a draw whose surface,
     * render state, texture bindings or texture key words did not change keeps
     * the previous answer. Check run with every memo at 2 (recompute and
     * compare), 300 s: 56.6M kept answers, 0 stale. In-run A/Bs, 600 s, FIFO
     * thread CPU per frame: SURFMEMO -1.6%, RSMEMO -2.6%, TEXSKIP -1.8%,
     * TEXKEY -4.6% (fps paired +0.36), all five together -4.6% (fps +0.48);
     * no Vulkan error, screenshots correct. PS3RECOMP_ENG_VPDRAW measured +2.0%
     * CPU and stays off. */
    set_default("PS3RECOMP_ENG_SURFMEMO", "1");
    set_default("PS3RECOMP_ENG_RSMEMO", "1");
    set_default("PS3RECOMP_ENG_TEXSKIP", "1");
    set_default("PS3RECOMP_ENG_TEXKEY", "1");
    /* Native SPU routines (port/native/, the K2XPC port's technique): exact
     * against the lifted functions in the Mac harnesses; on the tablet the
     * check mode (300 s) compared 93k skin, 232k powf4 and 216 mix8 calls, 0
     * differing (the reverb DMAs, so its proof is the Mac harness). In-run A/B,
     * 600 s: fps +0.10 (noise), FMOD thread 38.9% vs 40-43% of a core and
     * skinning thread 27.4% vs 30-34% in the runs beside it, with the routines
     * on only half the time. Only the verified ones are named: a routine added
     * to port/native/ stays off until it has passed the same check. */
    /* 2026-12-28, build 28: skin2, skin3 and the FMOD synth, dct64, resamp,
     * getbits and biquad routines (docs/native/verification_skin23_fmod5.md)
     * passed the same check: 218k-278k calls each (biquad 2k), 0 differing.
     * In-run A/B of all eleven routines, 600 s: fps paired +0.53 (t 2.5), FIFO
     * thread CPU per frame -8.0%; no Vulkan error. */
    set_default("AFRO_SPU_NATIVE", "skin,reverb,powf4,mix8,skin2,skin3,synth,dct64,resamp,getbits,biquad");
    /* No keyboard on a tablet: SDL controllers (and the touch pad) only. */
    set_default("PAD_NO_KEYBOARD", "1");
    /* AFRO_MALLOC_DECAY=<n>: mallopt(M_DECAY_TIME, n) for scudo. With 0 a
     * freed run of pages goes back to the kernel at once (madvise); with 1
     * scudo keeps it about a second for the next allocation of that size.
     * The first call-graph profile (perfg1) had madvise at 2% of the RSX
     * thread and scudo's allocate/free/lock at ~6% more. Unset: Android's
     * default for the process. A host allocator setting; no guest change. */
    if (const char* md = getenv("AFRO_MALLOC_DECAY"); md && *md) {
        const int rc = mallopt(M_DECAY_TIME, atoi(md));
        fprintf(stderr, "[android] mallopt(M_DECAY_TIME, %d): %s\n", atoi(md), rc == 1 ? "ok" : "refused");
    }

    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    /* A tablet's accelerometer is not a pad: SDL would list it as joystick 0. */
    SDL_SetHint(SDL_HINT_ACCELEROMETER_AS_JOYSTICK, "0");

    /* Heat (afro_heat.cpp): no process-wide 1 us timer slack (HS sets it);
     * the frame clock's thread alone gets it, the toolkit's workers go back
     * to Android's default and into a power-efficient ADPF session. */
    /* FIFO present: the vsync wait instead of MAILBOX, which Qualcomm calls a
     * heat cost for no benefit once the game holds its rate. The panel runs
     * at 120/144 Hz, so a frame that misses waits 7-8 ms, not a whole 30 Hz
     * period. AFRO_PRESENT=mailbox for the A/B. */
    {
        const char* pm = getenv("AFRO_PRESENT");
        if (!(pm && strcasecmp(pm, "mailbox") == 0)) set_default("PS3_VSYNC", "1");
    }
    /* Busy-wait loops the lift marked (tools/spin_waits.txt) wait in WFE on
     * the polled line after 50 us instead of spinning: the core idles until
     * another core writes it. PPU_SPIN_WFE=0 spins as before. */
    set_default("PPU_SPIN_WFE", "1");
    set_turbo(1);   /* a no-op unless AFRO_ADRENO_TURBO=1 */
    afro_heat_start();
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
