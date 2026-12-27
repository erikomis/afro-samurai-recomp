# Android port: scaffolding

**State: scaffolding only. Nothing here has been built or run yet.** No NDK
configure, no compile, no APK, no run on a tablet. The files are the Heavenly
Sword port's Android build (`../Heavenly-Sword-recomp`, `docs/ANDROID.md`
there), adapted to this port's names and tools, so that the first build has
somewhere to start.

The goal is the one HS has: a native arm64 build of the same lift as the Mac
port, drawn with Vulkan, built on the player's Mac from their own disc. The
APK carries no game data and no keys and is never published. First target:
the tablet the other ports test on (Lenovo Idea Tab Pro TB390FU, Snapdragon
8s Gen 4, Adreno 825, Android 16), at a steady 30 fps.

## What came from Heavenly Sword

| here | from HS | changes |
|---|---|---|
| `android/CMakeLists.txt` | same file | `HS_*` -> `AFRO_*` |
| `android/app/` | same tree | package `io.github.afrosamurairecomp`, `AfroActivity` (was `HSActivity`), app name "Afro Samurai"; `AFRO_TOUCH*`, `AFRO_TILT*` in `env.txt`; tilt (the tablet as the SIXAXIS) is opt-in, `AFRO_TILT=1`, as nobody has checked whether Afro reads the DS3's tilt |
| `port/afro_android.cpp` | `port/hs_android.cpp` | see below |
| `port/CMakeLists.txt` | its `ANDROID` branches | `libmain.so`, `AFRO_ANDROID_CPU`, `AFRO_ANDROID_SSP`, `AFRO_SPU_LS_DIAG`, `AFRO_PGO*`, `AFRO_PPU_OPT` (default `-O1`, as on the Mac: Afro's chunks are far bigger than HS's) |
| `port/main.cpp` | its `__ANDROID__` branches | Vulkan backend selection, `SDL_main`, the guest on a 256 MB thread, ADPF frame reports (`AFRO_ADPF_TARGET_MS`, default 28) |
| `tools/android/*.sh`, `tar_stream.py` | same scripts | `AFRO_*` names, the v20 toolkit forced, Afro's disc and saves, `tools/slot.sh` |
| `tools/lift_opt.py` (+ `.LICENSE`) | same file, unchanged | vendored by HS from the Demon's Souls recomp (MIT) |

The Mac build does not change: every addition is under `if(ANDROID)` /
`#ifdef __ANDROID__`, except `glyphs.cpp`, whose Android branch keeps the
PlayStation prompts with no controller connected (the touch pad shows them).

### `afro_android.cpp`

Kept from `hs_android.cpp`: the folders and symlinks `tools/run.sh` makes,
`env.txt` (`VAR=value` per line, wins over every default), the log
(`files/log/boot-last.log` and logcat tag `AfroSamurai`), the ADPF session
(`AFRO_ADPF=0` off), the Adreno clock hold (`AFRO_ADRENO_TURBO=0` off), 1 us
timer slack, the PGO counter writer, the touch-pad and tilt JNI entries.

Generic defaults kept, each marked `[HS]` in the source because it was
measured on Heavenly Sword, not here: `PS3RECOMP_VK_SWAPCHAIN_MAX_H=720`,
`PS3_FRAMECLOCK_US=250`, `VK_DRAW_BATCH_ASYNC=1`, `VK_NARROW_BARRIERS=1`,
`AUDIO_ELASTIC=16` (the Mac runs Afro at 1), `PS3_AUDIO_DOWNMIX=itu`,
`PPU_HOTREAD=0`, `SPU_SPIN_WATCH=0`, `SPU_DMA_REPEAT_LIMIT=0`,
`SPU_RECENT_PC=0`, `SPU_LOCKLINE_SPIN=512`, `PS3RECOMP_ENG_TEXHASH_EVERY=32`.
`SPU_LLAR_PARK` is not set: the v20 toolkit has no such knob.
`PS3_FRAMECLOCK_US=250` deserves a measurement first: HS relies on a
`put` doorbell that the v20 toolkit does not have, and Afro's Mac default is
1000.

Dropped as Heavenly Sword's own: the job-wait WFE (`HS_JOBWAIT_WFE`,
`tools/ppu_spin_wfe.py` on `func_00CAE0E8`/`13C`), the gamma lift
(`PS3_GAMMA=1.22`), and the thread placer (FMOD's threads by HS's names to
chosen clusters at nice -16; neutral for HS's frame rate).

## Device layout

Everything lives in the app's internal storage (`files/`), as on HS:

    disc/PS3_DISC.SFB, disc/PS3_GAME/   the disc, streamed from the ISO
    elf/EBOOT.elf                       the EBOOT decrypted on the Mac
    input.toml                          port/input.toml
    rpcs3/dev_hdd0/home/00000001/savedata, rpcs3/dev_hdd1/cache
    rpcs3/{overlay.ini,input.toml}      optional (push_data.sh settings)
    dev_flash/                          optional: RPCS3's firmware tree
    vfs/                                symlinks into disc/, made by the app
    cache/{spirv,pipeguard}, cache/vk_pipelines2.bin
    env.txt, log/

## How to build (when it is time)

On the Mac, with the v20 toolkit (`../ps3recomp-afro20`) and its lift made
first (`AFRO_TOOLKIT=v20 tools/rebuild.sh analyse lift spu`); the Android
scripts set `AFRO_TOOLKIT=v20` themselves.

    tools/android/build.sh --configure   # NDK configure into build/android-arm64
    BUILD_ALLOW_FULL=1 tools/android/build.sh   # libSDL2.so + libmain.so
    tools/android/package_apk.sh         # build/android-arm64/afrosamurai.apk
    tools/android/install.sh             # install, then push_data.sh: disc elf input saves flash
    tools/android/probe.sh first 120     # a timed run: log, logcat, screenshots

Needs: an SDK with an NDK (`ANDROID_HOME`, or the shared
`/Users/Shared/r1android/toolchains/sdk` when this user owns it), SDL 2.32
and glslang 15 sources under `~/Android/src` (or `AFRO_ANDROID_SRC`; glslang
with SPIRV-Tools and SPIRV-Headers in `External/`), a JDK 17. HS's launcher
fetches these with `tools/android_apk.sh`; that script is not ported yet.

`build.sh` takes `cache/build.lock` (one build per checkout, shared with
`tools/build.sh`) and the Mac's shared build slot (`tools/slot.sh`;
`BUILD_SLOT_WAIT=1` waits for it), refuses more than 6 lifted chunks unless
`BUILD_ALLOW_FULL=1`, and stops on low memory or disk. The PPU lift is
compiled from `tools/lift_opt.py`'s copy in `cache/lift_opt/BLUS30264-v20`
(`AFRO_LIFT_OPT=0`: the plain lift) with the passes
`drain,cr,noalias,nan,tail,cs`. Not `so`, which HS uses: Afro's lift has
overflow-enabled instructions that set XER.SO (775 writes in the v0.19 lift),
so dropping SO from the compares would be wrong.

PGO, as on HS (worth about a fifth there, and opt-in because HS saw
profile-only guest corruption): `tools/android/pgo.sh generate`, play with
that APK, `pgo.sh pull`, `pgo.sh use`.

Every script that touches the tablet takes the shared lock
`/Users/Shared/r1android/device-<serial>.lock` (`tools/android/device.sh`,
HS's protocol unchanged: owner line, `.want` queue, 15 min stale rule,
livelock guard), and never takes over a lock whose owner line starts with
"erik". `package_apk.sh --install` goes through `install.sh` for that
reason.

## Heat: this port starts without the boost-everything defaults

The owner's goal (2026-12-22): a steady 30 where it is within reach, then less
heat on every port; 100-105 C is not acceptable. From the shared report
(/Users/Shared/r1android/research/reports/android-cpu-heat-ideas-2026-12-22.md),
Afro's defaults differ from the other ports' from the first build:

| | other ports | Afro | switch |
|---|---|---|---|
| Adreno turbo (GPU clock held) | on | off | `AFRO_ADRENO_TURBO=1` |
| critical ADPF session | every worker (up to 32) | main PPU + RSX FIFO | `AFRO_ADPF=0` (none) |
| ADPF target | 28 ms | 33.3 ms, eased +10% when the 10 s thermal forecast reaches 0.85 | `AFRO_ADPF_TARGET_MS`, `AFRO_THERMAL=0`, `AFRO_THERMAL_EASE`, `AFRO_THERMAL_EASE_PCT` |
| ADPF actual | wall time between presents | CPU time of the busier frame thread (main PPU or RSX FIFO, as inF1), through reportActualWorkDuration2 (API 35, GPU part from Vulkan timestamps) | `AFRO_ADPF_ACTUAL=wall` / `main` / `late` (wall time for a frame over 110% of the target), `AFRO_ADPF_WD2=0` |
| other workers (SPU, audio, I/O, compiles) | in the boosted session, 1 us slack | a second session with setPreferPowerEfficiency, default slack | `AFRO_ADPF_HELPERS=critical` (theirs) / `off` |
| 1 us timer slack | whole process | the frame clock's thread | |
| ADPF membership | every thread as it starts | a worker joins after 2 s alive; lists sent by the monitor thread, once a second at most | |
| loads | nothing | notifyWorkloadSpike/Reset (API 36) and GameManager.setGameState (API 33) on a present gap over 300 ms | `AFRO_LOAD_HINTS=0`, `AFRO_GAME_STATE=0` |
| present | MAILBOX | FIFO (`PS3_VSYNC=1`) | `AFRO_PRESENT=mailbox` |
| frame-rate vote | none | 30 Hz while the game holds 30 (2 s at 29.5+), cleared under 27.5 | `AFRO_FPS_VOTE=0` / a fixed rate |
| sustained performance mode | off | on where supported | `AFRO_SUSTAINED=0` |
| Game Mode config | none | performance + battery declared, no OEM downscale/fps override | |
| SPU lock-line waits | spin + sched_yield | park on a condvar (`SPU_LLAR_BACKOFF=64`, `SPU_LLAR_PARK=1`, from HS) | set them to 0 in env.txt |
| blocked SPU channel reads | poll every 10 ms | sleep on the condvar generation (`SPU_CH_GENWAIT=1`, from inF1) | `SPU_CH_GENWAIT=0` |
| SPU single-precision floats | checked helpers | native in round-toward-zero, exact (`SPU_FLOAT_RZ=1`) | `SPU_FLOAT_RZ=0` |
| SPU approximate floats | | off (inF2 +5.3%, differs for extended-range values) | `SPU_APPROX_FLOAT=1` for the A/B |
| UBOs and textures in separate descriptor sets | | off (inF2 +4-5%) | `VK_SET_SPLIT=1` for the A/B |
| descriptor cache on a texture destroy | whole cache emptied (and, async, a wait on every batch) | only the sets naming that view (`VK_DC_EVICT=1`, from inF2/R1) | `VK_DC_EVICT=0` |
| async batch submits | on the RSX thread | | `VK_SUBMIT_THREAD=1` for the A/B (inF2: RSX busy 92% -> 78%, +0 fps) |
| marked busy-wait loops | spin | WFE armed on the polled line after 50 us (`tools/spin_waits.txt`, none marked yet) | `PPU_SPIN_WFE=0`, `PPU_SPIN_NAP_US` |
| Vulkan sub-buffers (one command buffer per 32 draws on Adreno) | on | on (toolkit default) | `VK_SUB_BATCH_MAX=0` for the A/B (inF2 alone: 11 -> 13.35 fps; it was the pacer there). Watch for white silhouettes: R1 needed the sub-buffers on its 2560x720 target |
| thread placement (CPU affinity) | inF2: RSX on prime, SPU and main on noslow | off (R2 measured worse pinned, HS neutral, inF1 +20%) | `AFRO_THREAD_PLACE=1`, `AFRO_MAIN_CPUS`, `AFRO_RSX_CPUS`, `AFRO_WORKER_CPUS`, `AFRO_REST_CPUS` (`prime`, `fast`, `noslow`, `slow`, `all`, `2-6`) |
| scheduler report | | off | `AFRO_SCHEDSTAT=1`: every 10 s, run % and runnable-waiting % per busy thread; tells "short of a core" from "blocked" |
| RSX engine CPU (inF2's rsx_cpu ports) | | `RSX_DSP_DIRECT=1` (digest-exact); the rest off | `PS3RECOMP_ENG_TEX_MEMO=2` first (verify, look for 0 mismatches), then `=1`; `PS3RECOMP_ENG_PLAN_LAYOUT=1`, `_TOPO_FAST=1`, `_TEXHASH_LANES=1`; inF2: RSX thread -13% on its Mac |
| indexed draws in a batch | one index-buffer bind per draw | | `VK_IB_FIRSTINDEX=1` for the A/B |
| SPURS job local store | calloc + 2 copies of 256 KB per job | built in place (exact) | `SPURS_JOB_LS_KEEP=0` also drops the post-run copy (the SPU printf service; Afro never called it in a fight) |
| MFC slot release | every context's lookup cache invalidated | same | `SPU_MFC_RELEASE_LOCAL=1` for the A/B (no gain measured on the Mac) |
| guest usleep polls | | | `PS3_USLEEP_STATS=5`: counts per caller (inF2 found 12k wakeups/s on its main thread) |

The code is port/afro_heat.cpp (sessions, monitor thread "afro heat", ten
wakeups a second) and AfroActivity (sustained mode, the vote, GameState).

Judge heat only after about 5 minutes of warm-up, in the same scene. Report
fps average, worst 5 s, max temperature and game CPU time.

### Measured on the tablet (2026-12-23)

Village fight from the late save, 240 s, the same pad script, `AFRO_SCHEDSTAT=1`
for the CPU split (CPU in % of one core; temperature the hottest CPU zone).
Each group ran on one APK; numbers from different groups are not comparable.

| run | change | fps mean | worst 5 s | CPU (RSX) | max °C |
|---|---|---|---|---|---|
| multi0 | `SPU_LLAR_MULTI=0` | 15.94 | 15.15 | | 102.5 |
| multi1 | `SPU_LLAR_MULTI=1` (now the default) | 20.99 | 17.90 | 181 (76) | 101.3 |
| sub0 | `VK_SUB_BATCH_MAX=0` | 20.95 | 19.26 | 178 (75) | 100.4 |
| mbox1 | `AFRO_PRESENT=mailbox` | 20.45 | 17.89 | 177 (75) | 101.3 |
| plB | `AFRO_THREAD_PLACE=1` | 16.27 | 12.24 | 183 (81) | 96.3 |
| plA | `AFRO_RSX_CPUS=prime` + main/workers off the slow cores | 23.50 | 16.60 | 175 (63) | 102.9 |
| rsxo1 | the draw-engine memos (`ENG_TEX_MEMO`, `PLAN_LAYOUT`, `TOPO_FAST`, `TEXHASH_LANES`, `VK_IB_FIRSTINDEX`) | 24.14 | 17.24 | 194 (66) | 100.3 |
| base2 | the defaults, later the same morning | 25.04 | 17.87 | 192 (64) | 99.9 |

So far only `SPU_LLAR_MULTI=1` won (+32%) and became a default; the thread
placements and the memos lost or ran hotter and stay off. The game is about
25 fps at 92 °C on average, near 100 at the peak: still short of the goal.
Evening group, a new APK with the same defaults (the switches below are
off unless named):

| run | change | fps mean | worst 5 s | CPU (RSX) | max °C |
|---|---|---|---|---|---|
| rm2 | `PS3RECOMP_ENG_REGMEMO=2` (check mode, 150 s): 0 mismatches | 27.27 | 16.55 | 163 (59) | 101.3 |
| opt1 | `ENG_REGMEMO=1` + `RSX_TEX_DECODE_FAST=1` | 23.98 | 16.89 | | 104.5 |
| dec1 | `AFRO_MALLOC_DECAY=1` | 24.18 | 16.73 | | 103.7 |
| base4 | the defaults | 22.07 | 16.17 | 189 (73) | 102.9 |

(rm2 to base4 ran back to back. R1 found on 2026-12-24 that this leaves
the tablet capped: cpu7 held at 2.4 of 3.2 GHz, the battery at 42 °C. Since
then probe.sh waits, without the lock, for the battery to be under 37 °C and
cpu7's cap to be lifted.)
base2 and base4 are the same settings and differ by 3 fps, so a single run
cannot settle a 3 fps change: the tablet's heat when a run starts dominates.
The register memo is safe (no mismatch) and is the one result worth a repeat:
15% less CPU in a shorter run. Queued as interleaved pairs
(memo, default, memo, default). `MALLOC_DECAY` and `TEX_DECODE_FAST` showed
nothing and stay off.
`PS3_AUDIO_OUT_STEREO=1` (report only stereo to the game) was tried on the
Mac first and changes nothing: FMOD still opens both of its cellAudio ports
with 8 channels, and the game CPU over 30 s was 113/123% of a core without
it and 96/123% with it (pairs a and b). It is off and left out of the tablet
queue.
Morning group, 2026-12-24, a new APK (with the cutscene skip and the damage
hook), each run behind the thermal gate ("capped" = the gate gave up after
40 min and the run started hot):

| run | change | fps mean | worst 5 s | CPU (RSX) | cpu7 MHz | max °C |
|---|---|---|---|---|---|---|
| rm1a | `PS3RECOMP_ENG_REGMEMO=1` (capped) | 16.95 | 11.59 | 208 (76) | 1543 | 80.8 |
| base7 | the defaults | 21.43 | 15.31 | 219 (76) | 1642 | 99.5 |
| rm1b | `PS3RECOMP_ENG_REGMEMO=1` (capped) | 20.32 | 13.09 | 204 (77) | 1657 | 97.2 |
| base8 | the defaults (capped) | 21.14 | 13.02 | | 1663 | 102.1 |
| fc1000 | `PS3_FRAMECLOCK_US=1000` | 20.00 | 14.45 | 203 (73) | 1761 | 99.1 |
| sub1 | `VK_SUBMIT_THREAD=1` (capped) | 20.00 | 14.67 | 211 (76) | 1673 | 103.7 |
| slack5 | `PS3_TIMER_SLACK_NS=500000` | 19.55 | 14.14 | | 2099 | 101.3 |
| base9 | the defaults | 19.26 | 13.38 | 206 (78) | 1665 | 93.9 |

None of them wins: the register memo lost both pairs, and the frame clock,
the submit thread and the timer slack land within the defaults' spread. All
stay off. With the slack, the game's short sleeps still run about 330 a
second, but each overshoots to a mean of 1.49 ms. The defaults themselves
read 19-21 fps this morning against 22-25 last evening: the big core
averaged 1.6-1.7 GHz of its 3.2, and the battery barely got under 37 °C even
after 40 min. So the switches are used up. What is left is cutting real
work per frame: the RSX FIFO thread alone is about 75% of a core, and the
SPU emulation is most of the rest.

Then a call-graph profile (perfg2): the RSX thread is 41% of the samples,
and inside it about 20% is the Adreno driver's calloc/free during vkCmd*
recording and vkResetCommandBuffer. About 4% is scudo handing pages back with
madvise. `PS3RECOMP_VK_HOST_ALLOC` (toolkit) passes our own callbacks to the
device and every command and descriptor pool. With `=1` they only count: the
driver makes about 250,000 allocations a second (33k command scope, 220k
object scope). With `=2` a per-thread cache of freed blocks up to 16 KB
serves about 70% of them, and nothing goes back to the kernel:

| run | change | fps mean | worst 5 s | CPU (RSX) | cpu7 MHz | max °C |
|---|---|---|---|---|---|---|
| ha1 | `VK_HOST_ALLOC=1` (counting, 150 s) | 16.59 | 11.17 | 191 (69) | 1478 | 92.4 |
| ha2a | `VK_HOST_ALLOC=2` | 21.48 | 13.94 | 205 (75) | 1703 | 103.3 |
| base10 | the defaults | 19.10 | 13.39 | | 1745 | 93.1 |
| ha2b | `VK_HOST_ALLOC=2` | 20.26 | 13.79 | 208 (76) | 1673 | 94.7 |
| base11 | the defaults | 18.78 | 14.20 | 207 (79) | 1846 | 95.5 |

Both pairs win, by +2.4 and +1.5 fps (+10%), every run passed the thermal
gate, there are no errors, and the native heap is 33 MB larger. It is now an
Android default. The worst 5 s did not move: the drops come from somewhere
else.

In the evening the A/B between runs stopped working. With the tablet
charging, the battery stayed at 38-41 °C after a 40 min wait. The gate, which
now checks every cpu's cap and a CPU sensor under 55 °C, gave up on three of
four runs, and the big cores ran capped at 1.9-2.6 GHz. Runs of the same
build read 14.8 to 23.6 fps. The second depot-allocator pair (hd2a/ha0a,
hd2b/ha0b) is void for that reason.

So the switches now alternate inside one run. With
`PS3RECOMP_AB_PERIOD=10` (toolkit, `libs/video/rsx_ab.h`) every switch that
asks `rsx_ab_on()` is on for 10 s and off for the next 10 s, and each
`[RSX FPS]` line carries `ab=1`, `ab=0` or `ab=-`. Both halves see the same
heat, clock and scene. A run with no switch set is the control. Village
fight, 300 s, first 100 samples dropped:

| run | switch | on fps | off fps | on − off (paired blocks) |
|---|---|---|---|---|
| ab_slr | `VK_SLOT_POOL_RESET=1` | 21.17 | 19.32 | +1.85 (+2.02) |
| ab_slr2 | `VK_SLOT_POOL_RESET=1` | 22.01 | 21.73 | +0.28 (+0.16) |
| ab_tp | `VK_TARGET_POOL=4` | 15.97 | 15.40 | +0.56 (+0.50) |
| ab_tp2 | `VK_TARGET_POOL=4` | 21.59 | 20.76 | +0.83 (+0.64) |
| ab_pl | `PS3RECOMP_ENG_PLAN_LAYOUT=1` | 23.51 | 21.71 | +1.81 (+1.50) |
| ab_pl2 | `PS3RECOMP_ENG_PLAN_LAYOUT=1` | 20.43 | 19.29 | +1.14 (+1.30) |
| ab_both | slot pool reset + plan layout | 17.40 | 16.43 | +0.98 (+0.77) |
| ab_null | nothing | 20.85 | 20.45 | +0.40 (+0.59) |
| ab_null2 | nothing | 18.93 | 19.96 | −1.03 (−1.01) |

The control moves by about ±1 fps, so only a switch that clears it in
every run counts. The plan layout does: the fetch plan decodes only the
attributes the vertex program reads, and the vertices are the same
(`tests/test_vertex_fetch_plan_layout.c`). It is now an Android default.

`VK_SLOT_POOL_RESET` (each async batch slot's commands are reset on a
worker after its fence, not by vkResetCommandBuffer on the RSX thread) and
`VK_TARGET_POOL` (a released colour target's image is reused; the fight
switches one address between 2560x720 and 1280x720 every frame, 60 creates
a second, and the pool serves 2048 of 2050) are within the control's
spread. They stay off until longer runs decide. No run had a Vulkan error,
and the screenshots of each are correct.

Longer runs (600 s, period 6) then logged the FIFO thread's CPU time per
frame in each half (`[ab]` lines; on Android the frame hook runs on the
FIFO thread, "Thread-3", busy about 75%):

| run | switch | on − off fps | FIFO CPU on / off ms per frame |
|---|---|---|---|
| ab_slr3 | `VK_SLOT_POOL_RESET=1` | +0.42 | (no timing yet) |
| ab_tp3 | `VK_TARGET_POOL=4` | +0.33 | (no timing yet) |
| ab_null3 | nothing | −0.30 | (no timing yet) |
| ab_slr4 | `VK_SLOT_POOL_RESET=1` | +0.47 | 37.04 / 37.90 (−2.3%) |
| ab_tp4 | `VK_TARGET_POOL=4` | +0.38 | 34.48 / 37.10 (−7.1%) |
| ab_tpslr | both | +0.93 | 38.93 / 41.96 (−7.2%) |
| ab_null4 | nothing | +0.30 | 37.18 / 38.26 (−2.8%) |

The null control leans −2.8%: the pad script repeats every 12 s, which is
exactly one on/off cycle at a period of 6 s, so later runs use a period of
5. Against it the target pool saves about 4% of the FIFO thread's CPU per
frame, and the slot pool reset saves nothing. `VK_TARGET_POOL=4` is now an
Android default (less CPU per frame is less heat, even where the fps gain
is small). `VK_SLOT_POOL_RESET` stays off.

A profile on that build (perfg4) still had `vkha_new`, the host allocator,
at 6.4% of the RSX thread on its own, against 0.7% for `vkha_del`. Each
allocation read the next link of the free list out of a cold freed block,
and a refill from the depot walked 32 links while holding its lock. The free
lists became stacks of pointers (toolkit wip 7ad36736): an allocation no
longer touches the block it hands out, and a batch moves with one memcpy.
In perfg5 `vkha_new` is at 0.7%. The driver now shows about 3% in memset,
which is the driver zeroing the blocks itself (calloc used to hide that), so
the net gain is about 3% of the RSX thread. The stress test (four threads
allocating, four freeing across threads) is clean under TSan and ASan.

Evening of 2026-12-25, period 5, 600 s each, the vertex cache stats on:

| run | switch | on − off fps (paired, t) | FIFO CPU on / off ms per frame |
|---|---|---|---|
| ab_vcm | `PS3RECOMP_ENG_VCACHE_MARKER_AGE=4` | +1.27 (t 3.7) | 32.10 / 34.96 (−8.2%) |
| ab_lazy | `PS3RECOMP_ENG_VCACHE_LAZY=1` | +0.56 (t 1.6) | 31.94 / 32.82 (−2.7%) |
| ab_null5 | nothing | +0.06 (t 0.2) | 32.26 / 32.11 (+0.4%) |

The village fight makes 15-48 vertex-cache epochs a frame (references,
labels and drains) and rehashes 5,000 pages (about 20 MB) a frame. Ring-buffer
geometry has a new address every frame, and its first-sighting markers
filled the 8192-slot table, so the trim emptied the whole cache 14-17 times
in 300 frames. With markers aged out after 4 frames it empties 4-5 times.
`PS3RECOMP_ENG_VCACHE_MARKER_AGE=4` is now an Android default; screenshots
correct, no Vulkan error. The lazy first sighting (the content is hashed only
when a signature comes back) is not yet clear of the noise.

These runs, and the ones above, also alternated the switches that were
already defaults (plan layout, target pool), because every switch asked the
same A/B clock, so the "null" control was really those defaults' A/B. The
differences between runs still hold, but each run should alternate one
thing: `PS3RECOMP_AB_KNOB=<name>[,..]` (toolkit wip 4b57af6f) names the
switches that alternate, and `PS3RECOMP_AB_KNOB=none` is a true null.

The present profile in the fight (pp1, 240 s, `VK_PRESENT_PROF=1`): about
44 ms a frame, no wait on GPU fences, and 16 ms of GPU time a frame. The GPU
is not the limit at 720p; the FIFO thread's CPU is.

Night of 2026-12-25/26, each run alternating only the switch named in
`PS3RECOMP_AB_KNOB`, period 5, 600 s:

| run | alternates | on − off fps (paired, t) | FIFO CPU on / off ms per frame |
|---|---|---|---|
| ab_sq | `VK_SUBMIT_THREAD=1` | −0.37 (t −1.2) | 29.11 / 28.35 (+2.7%) |
| ab_null6 | nothing (`none`) | +0.39 (t 1.2) | 29.58 / 30.73 (−3.7%) |
| ab_lazy2 | `PS3RECOMP_ENG_VCACHE_LAZY=1` | +0.55 (t 1.8) | 29.65 / 31.11 (−4.7%) |
| ab_def | plan layout + target pool + marker age (the defaults) | +1.18 (t 3.2) | 28.54 / 31.36 (−9.0%) |

The true null puts the noise at about ±0.4 fps and ±4% of the FIFO thread's
CPU. The three defaults together clear it; the submit thread and the lazy
first sighting do not, and stay off. With the defaults the fight runs about
23 fps on a hot tablet (99 °C, the big cores held at 2323 of 3010 MHz).

`PS3RECOMP_VK_DIRECT_PRESENT=1` alternated with read-back presents (ab_dp)
read +1.16 fps for the first 400 s, then the GPU faulted (Adreno-GSL
`log_gpu_snapshot`, every submit failing from then on) and the picture froze
for the rest of the run. Not usable as it is. Whether the fault comes from
switching between the two present paths or from direct presents themselves is
the next run, beside the present thread (`PS3RECOMP_RSX_PRESENT_THREAD=1`,
which the Resistance port uses on this tablet). Both take the 6.3 ms a frame
the FIFO thread waits for the read-back copy off that thread.

### 2026-12-26: the CPU outside the RSX thread (pc2, perfg5)

Read from `cache/android-probe/pc2.*` (900 s fight) and `perfg5.perf.data`
(30 s, 400 Hz, 2.2 cores busy; `simpleperf report` from the NDK reads it on
the Mac). Nothing below has run on the tablet yet.

| share of the process | thread | what |
|---|---|---|
| 37.2% | rsx fifo | the draw path (other work) |
| 21.8% | Thread-4 (tid rsx+1/+2) | the main PPU thread, renamed by the JVM attach: lifted game code, nothing above 8.5% of it |
| 20.8% | Thread-4 (second) | the FMOD mixer SPU thread (spu_0001): 30% of it in one DSP plugin function (fmodplug 0017 LS 0x820, 2500 lines of lifted vector code, no wait in it), 20% in spu_wrch (MFC transfers and the eight-counter GETLLAR poll at LS 0x19848) |
| 5.7% | spurs jc 0 | the skinning chain's walker: 71% job code, 15% starting threads |
| 5.1% | ppu graphics::R | lifted game code |
| 2.7% | 3 fios mediathread + fios scheduler | 60% of each in nanosleep: `sys_lwcond_wait` polls every 1 ms |
| 1.5% | spurs jc list 1-3 | the JOBLIST helpers: 387 different thread ids sampled in 30 s, 23% of their samples munmap and thread teardown |

What was wrong, and what there is to try:

- **ADPF thread lists (fixed, no switch).** Every worker joined a session
  as it started, the JOBLIST helpers included: 300 to 550 short-lived
  threads a second. The list changed on about every frame: 21592 setThreads
  calls reached the power HAL in 900 s (24 a second, each one app ->
  system_server -> HAL), 2137 refused with "Tid... doesn't belong to the
  calling application" because the thread had ended, and 30 liveness
  syscalls ran on the RSX thread per frame. The RSX FIFO thread was also in
  the power-efficient helpers session (the toolkit registers a CreateThread
  thread as a worker before the port names it). Now: 2 s of probation, the
  monitor thread sends a changed list at most once a second, and a critical
  thread leaves the helpers. `[adpf] threads: ...` every 60 s counts the
  calls; a healthy run shows a handful of setThreads and none refused.
- **`SPURS_JC_JOBLIST_POOL=1`** (toolkit, off): the helpers stay, parked.
- **`PS3_LWCOND_WAIT_MS=10`** (toolkit, off): `sys_lwcond_wait` sleeps until
  the signal. Watch the load times as well as the fight: FIOS reads should
  finish sooner, not later.
- **`AFRO_ADPF_ACTUAL=late`** (off): at 24 fps the session reports about
  32 ms of CPU against a 33.3 ms target and never asks for more.
- The frame-rate vote is doing what it says: 11 votes and 11 clears in pc2,
  each clear 2 s after the game left 30 and each vote 2 s after it came back;
  the 19-21 fps stretches continue after the clear, so the vote does not
  cause them.
- Not worth a switch: the spurs kernel thread's 1 ms pass (0.65%), the
  walker's 200 us END poll (0.1%), the mixer's decrementer reads (0.5%).
  The FMOD mixer's cost is real DSP work on 8 channels; only a stereo
  speaker mode inside the game would cut it, and that changes the mix.

### 2026-12-26: the GPU faults, and the two causes found

From that ab_dp fault on, nearly every run with the defaults lost the device
2 to 10 minutes in, direct present or not (8 runs of 8; none in the 60+ runs
before it). Two causes:

- **A poisoned pipeline cache.** The run that lost the device kept saving
  `vk_pipelines.bin` afterwards, and every later run loaded it. pc1 and pc2
  (900 s each, no cache, then the fresh one) ran clean at 23.9 and 24.2 fps;
  pc3, the same build with the old blob restored, faulted at 417 s. Toolkit
  9b4df321 stops the saves after the first `VK_ERROR_DEVICE_LOST`; the port
  now keeps the cache as `vk_pipelines2.bin` and deletes the old file.
- **Deferred releases freed under a batch still on the GPU** (toolkit
  d61a6912, from an audit of the present path). With async batch slots,
  `vk_eb_wait_inflight` ages every queued release by the slot count, also
  those the batch still being recorded names; once that batch was submitted
  they were old enough, and the next `vk_eng_vbuf_create` overwrote vertex
  ranges and indices the GPU had not drawn yet. A read-back present's copy
  wait hid it for a frame's last batch; a direct present does not wait.
  Releases now also need proof that their own batch finished
  (`VK_DQ_BATCH_DONE=0` restores the old rule).

`PS3RECOMP_VK_HANG_TRACE=1|2` logs submits that block, fence waits past 2 s
and, at the first failed submit, the draws of every batch slot. At the faults
the batch in flight was the frame's bloom chain (1280x720 with two targets,
then 320x180, 160x90 and 80x45, then the composites).

### 2026-12-27: the FIFO thread's work, switch by switch

Each switch below went into `set_default` only after a tablet measurement in
the village fight with no Vulkan error and correct screenshots. The in-run
A/B (`PS3RECOMP_AB_PERIOD=5`, `PS3RECOMP_AB_KNOB=<switch>`) gives the FIFO
thread's CPU per frame in each half, which moves with the work a switch
removes when fps also moves with heat and caps.

| switch | FIFO CPU per frame | fps (paired) |
|---|---|---|
| `GCM_ENGINE_RUNS=1` | -4.2% | +0.43 |
| `GCM_FAST_BURST=1` (needs the one above) | -6.7% | +0.50 |
| `VK_DC_LAST=1` | -2.6% | +0.41 |
| `PS3RECOMP_ENG_REFS_MEMO=1` | -5.0% | +0.47 |
| `PS3RECOMP_VTX_FETCH_SIMD=1` | -7.3% | +0.58 |

`PS3RECOMP_ENG_BE_THREAD=1` is a boot switch, so it was measured in
interleaved boot pairs of 600 s: 26.36/25.84 fps against 23.88/23.15, worst
5 s 17.0/16.4 against 14.5/14.1, 3-4 °C warmer. Its stats line
(`PS3RECOMP_ENG_BE_THREAD_STATS=1`) shows the recording thread at 24.3 ms of
CPU a frame and the FIFO thread waiting 6.5 ms a frame at three ring drains:
the depth snapshot, the colour snapshot and the present.

Measured and left off: the present thread (`PS3RECOMP_RSX_PRESENT_THREAD=1`,
22.5 against 23.5 fps by the system's own counter), `VK_IB_FIRSTINDEX`,
`VK_VS_SAME`, `PS3RECOMP_ENG_VCACHE_RECYCLE` (+5.8% FIFO CPU).

### 2026-12-27: where the CPU goes with the recording thread on

Build 25 (all of the above) in the village fight: 27.3 fps, worst 5 s 16.7,
105 °C, the big cores held at 2.3 GHz. `AFRO_SCHEDSTAT=1` gives each
thread's share of one core:

| thread | busy | waiting for a core |
|---|---|---|
| `rsx record` (the backend recording thread) | 66% | 4% |
| the game's main PPU thread | 59% | 1% |
| `rsx fifo` | 56% | 4% |
| `spurs jc 0` (the skinning job) | 35% | 6% |
| FMOD's mixer SPU thread | 35% | 9% |
| `ppu graphics::R` | 28% | 1% |

No thread is saturated: a frame is lost to the hand-overs between them
(the FIFO thread waited 6.5 ms a frame for the recording thread) and to
the clocks the heat allows, so CPU taken off any thread helps. The call
graph profile (prof25, 400 Hz, 30 s) shows:
- `rsx record`: about half in the Adreno driver; `memcpy` 3.3% of the
  process (the staged vertices and constants, copied into the ring and
  out of it again).
- `rsx fifo`: `vc_pages` 3.1% of the process, the vertex cache hashing
  every page a draw touches once an epoch: about 26.5 MB a frame over 34
  epochs (`PS3RECOMP_ENG_VCACHE_STATS=1`, "vcache pages").
- The main PPU thread: flat; FMOD's reverb (plugin 0017, LS 0x820) alone is
  4.6% of the process, about 30% of the mixer thread.
- `[linker]tlsdesc_resolver_dynamic` about 0.7% of the process: libmain is
  loaded with dlopen, so every `_Thread_local` (the Vulkan host allocator's
  lists, lift_opt's drain trampoline test) is dynamic TLS.

What came of it (each off by default until its tablet run):

| change | where | measured so far |
|---|---|---|
| SPU lifts with `SPU_LIFT_PROMOTE_WIDE=1` and `SPU_LIFT_PROMOTE_VEC=1` (`tools/env.sh`, re-lift) | port 8f3de86, 911c117; toolkit wip 7af5a73f, 70359608 | Mac: mixer 0x3A50 0.97 -> 0.46 us, 0x13E50 0.76-0.81 of before; exact (registers, local store, channels). The reverb cannot be helped by promotion: clang spills 128 locals in its 2500 statements. |
| 60 hot PPU functions at `-O3` (`tools/ppu_hot_split.py`, `port/ppu_hot.txt`, in-run knob `AFRO_PPU_HOT`) | port 693b48f | queued (ab_ppuhot) |
| `PS3RECOMP_VC_PAGE_HASH=1`: NEON page hash for the vertex cache | toolkit wip 172a3e9b | Mac: 26.5 MB in 0.67 ms instead of 1.11; queued (ab_vph) |
| `PS3RECOMP_ENG_BE_THREAD_SNAPQ=1`: repeated snapshots queued | toolkit wip 983d8daa; default in port 91242ab | on 28.17 / 27.99 against off 27.30 / 27.47 fps (+0.7), worst 5 s and top temperature the same, screenshots correct: **adopted** |
| `PS3RECOMP_ENG_BE_THREAD_PRESENTQ=1`: the present queued to the recording thread | toolkit wip 759bcc7a | queued (ab_pq) |
| `VK_PRESENT_LAG=1`: a read-back present completed at the next present | toolkit wip 6d2230fb | queued (ab_lag) |
| `[heat] frame work` line: CPU and GPU ms a frame every 10 s | port 8b2cf60 | |
| `spu_wrch` / `spu_rdch` entries without a frame: the six MFC parameter latches and the tag / atomic status reads | toolkit wip b06ee53c, 495ee256 (always on) | `spu_wrch` was 1.2% of the process on the game's busiest thread, mostly a 1.2 KB frame and twelve saved registers before the switch; now a store and a return |
| `PS3_FTRACE` on Vulkan: GPU waits, presents, the FIFO thread waiting for the recorder (`W`) | toolkit wip 98455eaf | first Android timeline queued after build 27 (ft27) |

The present is split in the game: `port/main.cpp` calls
`rsx_vulkan_backend_present()`, which is `present_begin` (the engine's
present with `present_split` set) then `present_finish` (completion on the
FIFO thread). PRESENTQ leaves the split out for a present it queues rather
than moving it to the worker.

With SNAPQ on (sq1b) the threads run: rsx record 72% of a core, rsx fifo
62%, the game's PPU thread 60%, skinning chain 41%, FMOD mixer 37% (10%
more waiting for a core). None is full, so the frames that miss 33 ms miss
it in waits between threads; that is what the PS3_FTRACE timeline is for.
Sleeps are not where the heat goes: the guest's 1 ms poll at lr 0x0067CD40
(`func_00683348`, `while (*flag) usleep(1000)`) and the toolkit's naps are
each under 1% of a thread in prof25.

## Plan (HS's, adapted), each step measured on the tablet before and after

1. **First build.** Configure and compile; fix what v0.20 + this port's
   `main.cpp` need (see below). Boot to the menu with the Vulkan backend.
2. **The game's own requirements on Vulkan.** Afro's Mac fixes are env knobs
   in `afro_defaults()` and toolkit code shared by both backends; anything
   Metal-only (the in-game menu, `ps3_overlay.mm`; frame generation; the
   texture-pack and tone paths if they are Metal-side) is missing on Vulkan.
3. **Frames in flight, shaders compiled on the Mac, pipeline prewarm,
   tiler-friendly passes** (HS's plan items 1-4): these are toolkit work that
   HS and the other ports share.
4. **Compiler flags and lift_opt** (in place), then **PGO**.
5. **Threads**: run once with `AFRO_SCHEDSTAT=1`, then the placement arms,
   inF2's: baseline; `AFRO_RSX_CPUS=prime AFRO_WORKER_CPUS=noslow
   AFRO_MAIN_CPUS=noslow`; `AFRO_THREAD_PLACE=1` (inF1's layout).
6. **SPU code in registers** (`spu_lifter.py --promote-regs`,
   `--defer-float-checks`) for Afro's job modules and FMOD's mixer, as HS did.

## To check at the first NDK build

- `#include "host_worker_qos.h"` is inside `extern "C"` in `main.cpp`, so the
  weak `ps3_android_adpf_register_thread` it declares has C linkage and
  binds to `afro_android.cpp`'s definition.
- `text_ro_arm` (AFRO_TEXT_RO) prints no host backtrace on Android:
  `backtrace()` is API 33 in bionic and the build targets 31.
- `SDL2/SDL.h` and `SDL_AndroidGetInternalStoragePath` from the SDL source
  tree, as on HS.
- The lifted chunks at `-O1` (tens of MB each, far bigger than HS's):
  compiler memory with `-g0`, and the time a full build takes under the
  build guard.
- `rsx_draw_engine_set_texture_hook` (glyphs.cpp) and memscan.cpp in a
  shared object.
- `afro_defaults()`'s knobs are all read somewhere in the v20 toolkit
  (checked by name, 2026-12-22), but their behaviour on v20 has only been
  seen on the Mac, if at all.
