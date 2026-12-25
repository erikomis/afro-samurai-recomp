# Roadmap

🌐 **English** · [Português (BR)](ROADMAP.pt-BR.md)

Status of the native Afro Samurai (`BLUS30264`) port to macOS/arm64 and what
comes next. Same layout as the inFAMOUS 2 and Resistance roadmaps.
`[x]` = done and verified; `[ ]` = to do; "(in progress)" = being worked on.

## Status at a glance (2026-12-23)

- **Mac, v0.20 toolkit (`AFRO_TOOLKIT=v20`):** a steady 30 in the village
  fight (29.85 fps, p99 43 ms; the few slow frames left were the host
  pausing the process). 30 minutes without a leak. All 14 level files open
  from moved saves with no error and no unresolved call.
- **New game options (2026-12-23), in the launcher's Assist section, all
  off by default:** chase camera distance, damage dealt, damage taken (in
  the v20 lift), and skippable cutscenes (the game's own shot skip turned on
  for every shot: control at 60 s instead of 108 on New Game).
- **Android (in progress):** the first APK runs on the Lenovo tablet at
  19-25 fps in the village fight (worst 5 s 13-18), 92 °C on average and
  near 100 at the peak. The heat holds the big core at about half its clock.
  Short of the goal (720p, a steady 30, cooler). Every env switch has now
  been tried on the tablet; only `SPU_LLAR_MULTI=1` won. A first cut of
  per-frame work did win: `PS3RECOMP_VK_HOST_ALLOC=2`, a cache for the Vulkan
  driver's ~250k memory allocations a second, gave +10% (docs/ANDROID.md).
  With the tablet too hot for A/B between runs, switches are now measured
  inside one run (`PS3RECOMP_AB_PERIOD`: on and off every few seconds,
  against a null control). Two more became defaults: the vertex fetch plan
  decodes only the attributes the program reads (+1.1 to +1.8 fps), and
  released colour targets are reused (-4% of the FIFO thread's CPU per
  frame).
- **Next:** less work per frame on Android (the RSX FIFO thread is about
  75% of a core, then the SPU emulation), then the per-level sweep; extra checkpoints, camera collision and jump
  response on the Mac.

Earlier status (2026-12-08):

- **Gameplay renders correctly:** boot → menus → New Game or Continue → the
  3D loading screen → the opening cutscene and the combat tutorial, with
  Afro, Ninja Ninja and the village textured and lit, played in a window
  with a controller without a crash. RPCS3 on the same disc was the visual
  reference.
- **Frame pacing fixed:** gameplay runs at 30 frames a second like the PS3
  and RPCS3 (29.5-30.1 measured over 260 s, headless New Game run to the
  combat tutorial; it was ~45-48). The title paces itself with libgcm's
  prepare-flip + flip-immediate scheme; the toolkit's HLE now returns the
  real buffer id from `cellGcmSetPrepareFlip`, runs the flip handler at the
  flip and blocks the RSX on `SEMAPHORE_ACQUIRE` (250 ms bound).
- **In-game audio fixed:** it was slow, smeared and unintelligible in
  windowed play. FMOD's 18 codec/DSP plugins (SPU images 2-19) were run by
  the SPU interpreter (84% of the mixer thread) because the mixer copies
  their text to a different local-store address than the one they were
  lifted at; `tools/lift_fmod_plugins.sh` (run by `rebuild.sh spu`) now
  lifts them as relocatable overlays. Confirmed by ear.
- **Broken textures, two causes fixed:** alpha-to-coverage (`0x1D7C`) was
  unsupported and is now emulated as an alpha test at 0.5; and the draw
  engine mixed the title's 2D blit methods (NV3089, subchannel 5) into the
  3D register file, wiping the alpha-test state, so grass and foliage cards
  drew as dark rectangles. Only 3D subchannels reach the engine now
  (`GCM_ENGINE_3D_SUBCH=1`, the port default).
- **Faster again (2026-11-14):** a vertex cache took the village from
  23.0-25.4 to 28.2-29.3 fps on a Mac loaded by other work, and each frame
  is presented once instead of twice.
- **Textures shown up to 8 frames late, fixed (2026-11-14).**
- **New options (2026-11-13/14):** the in-game menu and HUD, DualSense,
  button icons, supersampling and 5K, frame generation (experimental), the
  game speed assist. Checked mostly by scripts and tests, not by hand.
- **Texture packs and tone controls (2026-12-08):** `PS3_MODS` replaces
  the game's textures with PNGs (any size) and `PS3_MODS_DUMP` writes them
  out to edit; shadows, midtones, highlights and clarity join the picture
  filters. Both in the launcher and the in-game menu.
- **Stability:** 25 minutes headless in the village with no hang; no GPU
  memory growth.
- **Faster play (2026-11-11):** 26.1 -> 28.9 fps over the same 60 s of a
  headless walk, p95 64 -> 42 ms, p99 83 -> 57 ms, frames over 50 ms 12.4%
  -> 2.0%. The skinning JOBLIST runs on four threads instead of one
  (`SPURS_JC_JOBLIST_PAR=4`), and the FIFO drain spends less CPU per draw.
  Shader translations are kept across runs, closing the window or Ctrl+C
  quits cleanly, and a 10-minute run held its memory steady.
- **Current blocker:** none known. The final look at the courtyard grass is
  pending, and other broken textures may remain unreported.
- **Next:** play the story beyond the tutorial level and the village (the
  owner, by hand: every bug found becomes the next work), confirm the grass
  by eye, try the new options by hand, and measure the frame times on an
  idle Mac. Then wide screens (investigated, see Graphics) and finding
  Afro's health for the damage balance.
- **Toolkit:** upstream ps3recomp v0.19.0 (`ae92407b`) plus this port's
  generic, env-gated changes, as one patch
  (`patches/ps3recomp-ae92407b-afro.patch`).

## Done

  Measured again on v20 (2026-12-23, village fight, 45 s, `PS3_FTRACE`):
  p50 33.7 ms (the 30 fps pace), p95 40 ms. The 51 ms frame every 4.0 s
  seen first was the probe's own frame dump (a read-back and a 2.7 MB file
  every 120 presents); with it off (`tools/probe.sh` now turns it off in
  traced runs): 29.85 fps, p99 43 ms, 3 frames over 50 ms in 45 s, all in
  one burst as the fight starts, when every thread (disc, Bink, FMOD, pad,
  render) stopped at once for 100 ms and 45 ms: the host pausing the
  process (swap at 16 GB with other ports running), not the game. The 0.5-0.8 s stalls in the first run
  were the Mac out of memory (swap full from other sessions: every thread
  stopped at once), not the game.
- [x] The disc inventoried ([`docs/game-manifest.md`](docs/game-manifest.md)):
  `BLUS30264` v01.00, no game update, the engine (Namco Bandai's NTG, not
  UE3), the middleware (Bink, FMOD Ex, NavPower, EDGE), 156 imports from 12
  firmware libraries, 20 embedded SPU images, no PRX of its own.
- [x] `EBOOT.BIN` decrypted without RPCS3 (`tools/decrypt_self.py`, a disc
  SELF with `key_rev 0x0001`).
- [x] EBOOT analysed and lifted (12,869 OPD functions, 32,951 emitted, 16
  translation units); builds and links on macOS/arm64 with Metal.
- [x] The 20 embedded SPU ELFs lifted (`tools/lift_spu.sh`): EDGE ZLIB,
  the FMOD Ex SPURS mixer and 18 FMOD codec/DSP plugins.
- [x] The scripts: `rebuild.sh`, `build.sh` with memory and disk guards (two
  kernel panics from unguarded builds on 2026-11-01), `run.sh` with the ISO
  mounted read-only and the HDD folders kept inside the repository,
  `probe.sh` for headless runs with frame dumps and scripted buttons.
- [x] `sys_mempool` implemented (`try_allocate` / `allocate` / `free` /
  `destroy`, big-endian counts, generation-tagged handles): the game creates
  about 3,800 pools in two minutes.
- [x] The tracked memory mapper (`PS3_MMAPPER_TRACK=1`): a page-owner map,
  real map / unmap / free and next-fit per reservation; the cursor no longer
  overlaps the game's heap pages and its pools (the `memset` over live list
  nodes, then the `abort()`).
- [x] Six ascending address reservations, 512 MB + 5 × 256 MB
  (`PS3_MAPPER_WIDE=1`): two used to come back `ENOMEM`, and the game routes
  `free()` by reservation range.
- [x] FMOD's SPU plugin overlays run interpreted where no lifted body exists
  (`SPU_INTERP_UNLIFTED`; now lifted, see the audio item below): the event thread no longer waits for good on the
  mixer while holding the lwmutex the main thread needs.
- [x] First save: a negative stat-callback result answers `ERROR_CBRESULT`,
  as firmware does (`SAVEDATA_CBRESULT_STRICT=1`); the "save data appears to
  be damaged" stop is gone, and `AFRO_0.SAV` is written and loaded back.
- [x] `cellKbRead` (NID `0xFF0A21B7`) answered by `cellKbGetData`; the game
  no longer reads stack garbage as key events.
- [x] `_cellSpursLFQueuePushBody` on the canonical `CellSyncLFQueue` line,
  and the LF-queue lost wake-up in `WAIT_SIGNAL` (both from the Resistance 2
  tree).
- [x] Past the old main-thread null read in `func_002D13B8` (the global
  registry at `[r30-0x7FA0]+4`): the boot now goes on to the terrain loader,
  the save worker, audio and the logo movie.
- [x] The temporary `[afro-memset]` trace taken back out of the lifted code.
- [x] The black frames at boot: the movies open. Bink reads the `cellFs`
  descriptor the game hands it with the raw lv2 syscalls; lv2 read, lseek and
  fstat now fall back to the `cellFs` table.
- [x] The logo and credit movies (`bng.bik`, `two_headbands.bik`,
  `afro_credit.bik`) and the main menu over `background_movie.bik`.
- [x] `PAD_SCRIPT` reaches the game: START through the title, CROSS through
  the menu to New Game.
- [x] The SPU skinning chain: its job binaries dumped (`SPU_DUMP_MISS`) and
  lifted (`tools/lift_jobs.sh`); the walker waits on a closed guard instead
  of giving up after 20 s (`SPURS_JG_WAIT_FOREVER`); only the jobs' own
  events posted (`SPURS_JC_EVENT_FROM_JOB`, the depth-1 queue the render
  thread waits on); the older job-context fields the job reads
  (`SPURS_JOB_CTX_V1`, the halt on its guard and the PUT over the game's
  code); DMA PUTs into the read-only segment dropped.
- [x] The `AFRO_TEXT_RO=1` diagnostic: the game's code read-only after load,
  so a host write into it stops with its caller (it caught the skinning job's
  PUT).
- [x] Jump-table case targets lifted as functions (`tools/augment_functions.py`,
  `tools/jumptables.txt`): the message dispatcher's lost case `0x1F079C` and
  New Game spinning on a NULL; no "unresolved indirect call" in four runs.
- [x] New Game reaches the 3D loading screen.
- [x] The in-game audio: FMOD's 18 codec/DSP plugins lifted as relocatable
  overlays (`tools/lift_fmod_plugins.sh`, run by `rebuild.sh spu`) instead of
  interpreted; the interpreter went from 979 of 1162 mixer-thread samples to
  none, and it sounds right by ear (`SPU_RELOC_OFF=1` for A/B).
- [x] Alpha-to-coverage (`0x1D7C`) emulated as an alpha test at 0.5
  (`PS3RECOMP_ENG_A2C`): grass tufts render as blades, not rectangles.
- [x] 2D blit methods no longer reach the 3D register file
  (`GCM_ENGINE_3D_SUBCH=1`): the alpha-test state survives the title's
  NV3089 blits.

## Next: play it through, and make it fast

### Blockers

- [x] **Black, then exploded geometry after the loading screen.** Three
  causes: vertex programs decompiled as if they started at slot 0 (branching
  programs looped 16,384 times per vertex); the SPURS chain walker skipped
  JOBLIST, so the 5 vertex-skinning jobs per frame never ran and the draws
  read another writer's leftovers from the ring; and the skinning jobs' second
  input pointed at the cache buffer in the older job context. All three fixed
  (2026-11-07).
- [ ] Watch the logs for more "unresolved indirect call" targets and add
  their tables to `tools/jumptables.txt` (or let the scan find them). None
  in a 10-minute run into the village (2026-11-11), none in 30 minutes of
  the village fight on v20 (2026-12-23), none and no error in a run of each
  of the 14 levels (2026-12-23, below).
- [x] The two known skinning-chain jobs extracted from the EBOOT at rebuild
  time (`tools/extract_jobs.py`), verified byte-for-byte against runtime dumps.

### The menus, for real

- [ ] The legal and studio screens, the title screen and the menus checked
  against the PS3 (every option, Treasures).
- [x] Input: a controller through the toolkit's SDL pad (with hot-plug,
  rumble and the DualSense's extras), keyboard and mouse with remapping
  (`port/input.toml`). The keyboard and the mouse have not been used by
  hand yet.
- [ ] Menu sound and music (FMOD on SPURS), in sync with the movies.

### Into the first fight

- [x] New Game → the opening cutscene → the tutorial level, controllable
  (2026-11-14, a headless run in a fresh save folder with the stick held
  forward and the attack buttons): the prompts for the heavy hit, the combos
  and kicking doors come up, and Afro fights on. The runs that cross the
  bridge into the village start from Continue.
- [ ] The cel-shaded look and the outlines checked against the PS3: shaders,
  blending, depth/stencil, render targets.
- [ ] Streaming from `ps3.psarc` with EDGE ZLIB on the SPUs, without stalls.

## What is missing to be 100% playable

### Gameplay

- [ ] The whole story played through, level by level: bosses, QTEs, deaths,
  checkpoints, the ending. Every level opens (2026-12-23): a save made on a
  PS3 (Apollo's "All Treasures Unlocked", near the end) pointed at each of
  the 14 level files in `ps3.psarc` with `tools/install_savedata.py --level`
  (the save's CRC rewritten) loads with Continue on the Mac, v20: in 95 s
  afrodroid, corrupt_lord_b, eastpass, empty_seven, empty_seven_b,
  kumagate, level_school2, level_school3 and ninja_ninja are in a fight;
  combatintro, justicearena, level_okiku1, level_okiku2 and level_school1
  are in their opening scene. No unresolved indirect call and no error in
  any of the 14 logs. Bosses and the ending not reached by hand yet.
- [ ] Saves across sessions (checkpoint, quit, Continue). Checked
  (2026-11-14): with a save on disk the menu opens on Continue, and it
  loads the checkpoint into the game. Still to see: the game writing a new
  checkpoint further on, and loading that.

### Graphics

- [x] Grass and foliage cut-outs: alpha-to-coverage emulated, and the 2D
  blits kept out of the 3D alpha-test state.
- [ ] The grass in the courtyard confirmed by eye in a windowed session.
- [x] Textures that reached the screen late (2026-11-14). Confirmed: the
  texture cache checked the whole texture only every 8 frames, and the
  game updates some a little at a time, in places the quick check does not
  read (first two 640x360 B8 maps in main memory; 16 textures in 9 minutes
  of play). Each showed up to 8 frames late, every time. A texture caught
  like that is now checked in full on every use
  (`PS3RECOMP_ENG_TEXHASH_STATS=1` names them).
- [ ] Look for other broken textures in play.
- [ ] Every rendering bug found in play fixed, each compared with a capture
  from the PS3 in the same scene.

### Performance

- [x] The flip-pacing fix: real prepare-flip ids, the flip handler run at
  the flip, the RSX waiting on the display buffer (`GCM_PREPAREFLIP_FIFO=2`,
  `GCM_FLIPCB_ONTICK=1`, `GCM_SEMA_ACQUIRE=1`). Gameplay at 29.5-30.1 frames
  a second over 260 s, no acquire timed out.
- [x] The in-game audio checked by ear: it sounds right (see the FMOD
  plugin fix above). A comparison against RPCS3 and the optional
  `PS3_AUDIO_DOWNMIX=itu` fold-down are left for later.
- [x] Frame times measured: `tools/frametimes.py` reads a `PS3_FTRACE`
  timeline and prints p50/p95/p99 and the share of slow frames.
- [x] The skinning JOBLIST on four threads (`SPURS_JC_JOBLIST_PAR=4`): it
  kept one host thread 94% busy and the render thread waited on it.
- [x] Less CPU per draw in the FIFO drain (direct-map vertex dedupe, a
  `CMP32` loop, a four-lane texture hash): 17.8 -> 14.3 ms a frame.
- [x] A vertex cache in the draw engine (2026-11-14,
  `PS3RECOMP_ENG_VCACHE=0` turns it off): a draw with the same signature
  and the same source bytes reuses its converted vertices and index list.
  86% of the village's draws hit; the fetch, the de-duplication and the
  index write went from 504 to 92 samples in 6 s of the RSX thread,
  against 145 for the check (each memory page is read once a frame). In
  the village, headless, on a Mac loaded by other work: 23.0 / 23.4 /
  24.4 / 25.4 fps without the cache, 28.2 / 29.1 / 29.3 with it. Checked
  with `PS3RECOMP_ENG_VCACHE_VERIFY=1` over 9 minutes of fighting: 10.6
  million hits identical to the old path, none different.
- [ ] A steady 30 fps with even frame pacing (the game's target on PS3)
  (in progress): with the vertex cache, 29.3 fps, p50 33.4 ms, p95 41 ms,
  p99 54 ms over 40 s in the village, headless, on a loaded Mac. Still to
  measure on an idle Mac and in other levels. Next costs on the RSX
  thread: the copy of the vertices into the frame's buffer and the texture
  binding; FMOD's mixer takes most of a core; streaming not profiled yet.
- [x] The v0.20 toolkit (`AFRO_TOOLKIT=v20`, 2026-12-23): in the village
  fight on the Mac, a steady 30 (29.85-29.96 average over 90 s, no second
  under 29). The heaviest code is the skinning job (`job_8B2B4776E3A079D8`,
  SPU float work); `SPU_FLOAT_RZ=1` (exact) took the game from 217% to
  180% of a core at the same 30. Each SPURS job no longer allocates and
  copies 256 KB of local store twice (`SPURS_JOB_LS_KEEP=0` drops the
  last copy too). The local SPU stores build without their debug probes
  (`SPU_LS_NO_DIAG`, `-DAFRO_SPU_LS_DIAG=ON` brings them back).
- [x] The shader translation cache kept across runs (`run.sh` set a
  variable nothing read; now `PS3RECOMP_MSL_CACHE=cache/msl`): the worst
  frame of the first minutes 481 -> 261 ms.
- [x] The shaders' cost measured (2026-11-14, `PS3_SHADER_TIMING=1`): from
  boot to the village there are 428 pipelines over 54 functions. With the
  translation cache warm, 58 ms in all and 5 ms the worst. With it empty
  (a first run), 595 ms in all, 45 ms the worst, 10 over 16 ms and 4 over
  33 ms, almost all on loading screens. The other ports' background
  compilation trades that hitch for objects that appear late; for four
  slow frames once, it is not worth it. Left as it is; if a later level
  shows a shader hitch, measure again.

### Stability

- [ ] Long sessions without a hang or a leak (the game churns thousands of
  mempools; watch that the tracked mapper does not run out of room).
  Twenty-five minutes headless in the village, walking and attacking
  (2026-11-14): no hang, no error in the log, memory between 1.4 and
  1.5 GB and GPU memory between 716 and 733 MB from start to end. The GPU
  memory leak the inFAMOUS 2 port had does not show here (measured
  headless and in a window). Thirty minutes of the village fight on the
  v20 toolkit (2026-12-23, `PROBE_MEM=30 PROBE_LEAKS=1740`): after the
  load, footprint flat at 1.34-1.36 GB, malloc 124-151 MB (it peaks at
  354 MB while the level loads and gives it back), GPU heaps 698-708 MB,
  the guest's VM 367 MB from minute 3 to minute 30. macOS `leaks` finds
  13 KB unreferenced, all of it in a system XPC connection (App Intents),
  none in the game; no "unresolved indirect call" and no error in 117k log
  lines. An hour of real play across several levels is the next check.
- [x] A clean shutdown: closing the window, Ctrl+C and SIGTERM quit like
  Cmd+Q and Quit Game (REQUEST_EXITGAME, exit 0 after
  `PS3_QUIT_GRACE_MS`, never during a save); before, a closed window left
  the game running.

### Rebuild

- [x] The toolkit changes exported as one patch,
  `patches/ps3recomp-ae92407b-afro.patch` (checked to apply to a clean
  `ae92407b`).
- [x] `tools/setup_toolkit.sh` clones v0.19.0 and applies the patch;
  `tools/export_toolkit_patch.sh` turns a toolkit folder back into it
  (new files included).
- [x] Self-contained: `tools/setup.sh` makes its own venv (`.venv`) and
  `tools/fetch_keys.py` writes the APP keys from RPCS3's pinned
  `key_vault.cpp` (the EBOOT it decrypts is byte for byte the old one).

## After it is playable (improvements)

The Enhanced Edition ideas from
[`afro_samurai_ps3_recomp_enhanced.md`](afro_samurai_ps3_recomp_enhanced.md),
each as an option, with the original behaviour kept as the default. Each
complaint from the 2009 reviews has to be reproduced on this build first:
a port bug and a bug of the original game are different things.

### Graphics and resolution

- [x] Internal resolution: 1080p, 1440p, 4K and 5K (`PS3_RES_SCALE`), with
  supersampling above the window's size. Experimental: not yet played
  through a whole session.
- [x] SMAA / FXAA, anisotropic filtering and sharpening as options
  (`PS3_AA`, `PS3_ANISO`, `PS3_SHARPEN`). Still to look at: whether they
  spoil the cel shading and the outlines.
- [ ] Ultrawide, if the camera and the HUD allow it. Investigated
  (2026-12-08), not done. The game takes its projection's aspect from a
  table of the video modes in its data (`0x8DB100`: 16:9, then 4:3 at
  `0x8DB108`, after the refresh rates), read once at boot. Set to 21:9
  from the start (`AFRO_MEMSCAN` freeze) the frame keeps its width and
  loses height (vert-): the camera holds a **horizontal** field of view.
  That field is found: the `afro::ChaseCamera` object (vtable `0x8A2F50`)
  keeps it in degrees at **+0x60** (83.27 by default; near 0.1 at +0x64,
  far 10000 at +0x68, position at +0x30, look-at point at +0x40), written
  once when the camera is set up (`func_00188290`), not every frame. The
  hor+ recipe was checked on the bridge: aspect 2.333 plus that field at
  98.8 degrees (2·atan(tan(83.27°/2)·2.333/1.778)) gives the 16:9 frame's
  height with more at the sides. Still to do: apply it to every camera
  (locked, animated and cutscene cameras have their own objects), anamorphic
  render targets in the backend (`PS3_RES_SCALE`'s path with x and y apart),
  and the HUD kept 16:9. The static default (`0x8C6AA8`, 83.27 / 0.1 /
  10000) is not where the chase camera takes its value from.

### Frame rate

- [ ] 60 fps as an experimental mode. There was no room for it when
  measured (2026-11-13, before the vertex cache): with the clock doubled the
  village reached 23.5 fps. Frame generation, in the launcher section
  below, shows 60 without touching the game's logic. Mapped (2026-12-08):
  the game's own clocks follow the vblank, not the frames drawn. A game-time
  float (with a few hundred copies around `0x00A7DC4C`) advanced 0.99 s per
  second at 15-20 fps, before and after the flip interval word (`0x967570`)
  went from 2 to 1. So the logic steps by elapsed time, and running at 60
  should not speed the game up. What is left is headroom, and checking the
  parts that may still count frames (animation blends, QTE windows).

### Camera and controls

- [ ] A better camera: distance, collision, no losing Afro behind geometry.
  Distance done (2026-12-23): `AFRO_CAMERA_DISTANCE=50-250` (percent,
  Game > Assist in the launcher). The chase camera (`afro::ChaseCamera`,
  vtable `0x8A2F50`, update `func_001999B8` = vtable slot 7, reached only
  through the vtable) wants a radius at +0x100 = a spring settling on the
  base at +0x1B8 (3.55) + |pitch (+0x108) × +0x1CC (3.5)|; the distance it
  reaches is at +0xC0. The option wraps the update through
  `ppu_register_function` and scales the base and the pitch factor from the
  game's own values each frame (`port/gameplay.cpp`). At 150% in the
  village: wanted radius 5.85, actual 5.85-6.25 (5.4 by default), a
  visibly wider frame. Collision and thin geometry are still open: the
  game's own tunables (minLength, maxLength, sphereRadius, capsuleRadius,
  playerBackOff) are named in a table at `0x8C7378`.
- [x] Independent X/Y inversion and sensitivity (mouse camera and gyro)
  and remapping for DualSense, DualShock 4 and Xbox. An adjustable dead
  zone only for the mouse; the sticks' is the game's own.
- [ ] Jump and movement response (input buffering, tolerances).

### Game design (optional)

- [ ] Extra checkpoints that restore health, enemies, scripts and flags
  without softlocks. Mapped (2026-12-08): checkpoints are level entities,
  `afro::ent::EntCheckPoint` (vtable `0x8B4D18`, its own methods at
  `0x3B3370`-`0x3B3D48`), ten of them in the village, each with an id at
  +0x20 (9, 20, 21...). Dying reloads the level from the last one without
  touching the disc (no `cellSaveData` call). The save (`AFRO_0.SAV`, 2849
  bytes, `cellSaveDataAutoSave2` from the save manager `func_0046B100`,
  reached only through a pointer) holds the level path and, at 0x94, 20:
  the id of the checkpoint the Continue starts from.
- [ ] An optional boss balance (telegraphs, damage, timing). First step
  (2026-11-14): **game speed** (`AFRO_GAME_SPEED=50-100`, the slider under
  Game > Assist in the launcher). Below 100% everything slows alike, the
  attack tells and the window to answer them included; the sound keeps its
  pitch. Measured in the village: 29.3 fps at 100%, 22.4 at 75% (p50
  44.5 ms, deviation 2.9). It is a blunt tool: it changes no damage and no
  single boss. Afro's health is found (2026-12-08). It lives in a
  component at `0x900AEE00` (same address every run): +0 is current health
  (100 full), +4 a meter that grows with play. `afro::Player` (vtable
  `0x8C04A8`) points to it at +0x7AC and copies it every frame into
  +0x264 (current), +0x268 (max) and +0x26C (previous), clamped to the
  max (`func_005E0348`). The HUD gets it through `func_00428348`. Every
  change goes through `AddHealth(component, delta)` (`func_005E5358`,
  clamped to a max that grows with level). The hits Afro takes come from
  the per-frame hit processing `func_002433D8`, which calls it with
  `-(f29 · multiplier)` at `0x24543C`. Wrapping the virtual take-damage
  `0x623288` does nothing: nothing calls it. No boss has been reached in
  this port yet. Damage options (2026-12-23, Game > Assist in the
  launcher): **damage dealt** (`AFRO_DAMAGE_DEALT=50-400`) wraps the hit
  handler of the other characters, `func_002249C0(this, target, damage)`,
  reached through vtable +0xE4 only, and scales the damage unless the
  target is the player. Measured in the village fight (memscan `obj` on
  `afro::Character`, vtable `0x8A3B08`, every 3 s while Afro attacks; an
  enemy's health is at +0x264, its max at +0x268, 80 there): at 100% the
  hits take 5, 15 or 25 and no enemy falls in 60 s; at 1000% a 5 becomes
  50 (80 → 30), others go 80 → 0 at once and four enemies are gone. **Damage taken** (`AFRO_DAMAGE_TAKEN=0-200`) scales
  the negative deltas of AddHealth, so healing is untouched. AddHealth
  has 11 direct callers, so it needs a call put into the lift:
  `tools/apply_ppu_hooks.py` (the post-lift hook from the inFAMOUS port)
  adds one at `0x005E5378` and `tools/rebuild.sh` runs it after the
  lifter. Built and measured (2026-12-23, the v20 lift, Mac): in the
  village fight, read every 2 s from the health component, Afro goes from
  100 to 0 in about 40 s at 100% (hits of 20 and 40), stays at 100 the
  whole fight at 0%, and ends at 55 at 50% (hits of 5, 10 and 15). Without
  the hook (a lift made before it) the launcher labels the slider
  "rebuild" and the port says so in the log.
- [ ] A move list and combo feedback; skippable cutscenes where the state
  after them is safe to set up. The boot movies already skip with START (the
  menu in about 18 s instead of 85 or more); the in-level cutscenes have not
  been tried. Found (2026-12-23): the in-level cutscenes are real time in
  the engine (subtitle files `e00a`…`e15a`), not movies, so skipping one
  means running its script to the end, not cutting a video. Tried on New
  Game from an empty save (2026-12-23, a frame a second): the flashback
  runs 45-90 s, Ninja Ninja 95-107 s, control at 108 s. START advances the
  dialogue line (`EntDialog`: the subtitle jumps to the last one) but the
  camera sequence (`EntSequencer`) keeps its pace: control at 107 s with
  START, 108 without; START in the flashback does nothing. Dying in the
  tutorial plays the Ninja Ninja scene again. Skip done (2026-12-23):
  `AFRO_SKIP_CUTSCENES=1` (Game > Assist in the launcher, "Skippable
  cutscenes"). The game has its own skip: each cinematic entity's update,
  once its shot has run 0.25 s, reads the pad and on START or a face
  button (mask `0xF008`) ends the shot the way it ends when its time runs
  out, but only if the shot's data says `skipable` (next to
  `skipableInDevelopment` and `stopPlayerControl` in the attribute
  tables), and few shots have it. The option sets that flag before each
  update of the seven classes that check it (`EntCameraTarget`,
  `EntCameraAnim`, `EntMoviePlayer`, `EntSimpleHierarchyPlayer`,
  `EntPaneMoviePlayer` and the comic-panel players `EntSimplePanePlayer`,
  `EntSimplePaneCameraAnim`, `EntSimplePaneSetCamera`), all reached through
  their vtables, so no rebuild of the lift (`port/gameplay.cpp`). Measured
  on New Game, Mac: the 45 s flashback (comic panels) goes at the first
  button, the village scene after it too, and Afro is on the bridge with
  control at 60 s instead of 108 s. A 300 s New Game with the option and
  the buttons mashed played on as usual (the village fight, deaths and
  restarts from the checkpoint, the save written at `combatintro`
  `CP_start` as without it), no error in the log. The game
  already has a move list: a skills menu (class `SkillMenu`) with a video
  for each move (`skill_001`…), so the open part is the combo feedback.

### App to install and play (launcher)

- [x] The desktop launcher from the inFAMOUS 2 and Resistance ports, in the
  game's colours (`launcher/`, 2026-11-11): one-button install from the disc
  (`tools/install.sh`, resumable), the settings this runtime has, saves
  manager, debug mode, Play shortcut, Add to Steam, Stop that quits cleanly,
  the running game's Dock icon from the player's disc (`PS3_APP_ICON`).
- [x] The other launchers' options, in the runtime and in the app
  (2026-11-11): internal resolution (`PS3_RES_SCALE`, experimental: 1.5x
  checked in play, -3% frame rate), MetalFX, vignette, grain and LUTs, window
  modes, screen and vsync, volume and output device, remapping
  (`port/input.toml` keeps this port's layout as the default), mouse camera,
  rumble.
- [ ] Play-test them by hand: 2x and 3x, borderless and a second screen, the
  mouse camera, remapped keys, rumble strength, the volume by ear.
- [x] DualSense (2026-11-13), from the Resistance and inFAMOUS ports:
  adaptive triggers (a light resistance, a held trigger buzzes with the
  rumble; the press point does not move), the light bar in the port's gold
  glowing red on hits, the player light, the gyro on the camera stick, and
  `PS3_PAD_SDL=0`. Checked against a fake controller
  (`test_pad_dualsense.c`); not yet felt on a real DualSense.
- [x] The in-game menu and HUD (2026-11-13), from the Resistance port
  (Dear ImGui): F1, Cmd+, or L3+R3; picture, sound, controls with
  rebinding, performance, Quit. The picture filters, AA, MetalFX, vsync,
  the window's mode, volume, rumble, the mouse camera and the bindings
  change while the game runs; the menu keeps them in `PS3_OVERLAY_INI`.
  Checked with its scripted test headless (every tab, the HUD, a filter and
  the volume set live, the saved file, Quit ending with status 0) and in a
  window (MetalFX on, borderless and back, vsync off). Not yet driven by
  hand with the keyboard, the mouse or a controller.
- [x] Supersampling (2026-11-13), from the Resistance port's window host:
  a picture larger than the window is reduced into it with a Lanczos
  filter (`PS3_DOWNSCALE=0` turns it off), edges clamped, the sharpening
  after it; a 5K (4x) step. `test_metal_downscale.m`; in a 1280x720 window
  (2560x1440 pixels) 3x and 4x ran the intro at 59 presents a
  second, measured before the double-present fix: each frame counted twice,
  so about 30 frames a second. Not yet looked at in gameplay.
- [x] Frame generation (2026-11-14, `PS3_FRAMEGEN=1`, experimental, off
  by default, macOS 26+), from the inFAMOUS 2 and Resistance 2 ports:
  MetalFX makes a picture between every two of the game's frames and the
  screen shows 60 a second. The camera comes from the game's vertex
  constants c0-c3 (transposed; the scenery in world space shares one matrix
  a frame) and the 3D target's depth, which is reversed here. In a window:
  300 game frames, 300 generated and 300 real ones presented every 10 s;
  2.5 ms of GPU a frame. In the self-test (a real frame withheld and
  rebuilt from its neighbours, with the camera turning): mean error 2.5
  and 5.6 against 5.4 and 13.0 for a plain blend and 7.1 and 15.8 for
  repeating the previous frame. The scenery follows the camera; fast-moving
  characters smear, and the game's HUD is interpolated with the rest (not
  separated yet). Still to be looked at by eye, in play.
- [x] Button icons that follow the controller (2026-11-14,
  `AFRO_BUTTON_ICONS=auto|playstation|xbox|keyboard`, the inFAMOUS 2 port's
  idea redone for this game). The game draws each button of its prompts
  from a 64x64 texture of its own; the port recognises the four face
  buttons (cross, circle, square, triangle) and redraws them in place:
  A B X Y with an Xbox controller, the bound key with none. With a
  PlayStation controller nothing changes. Seen in the menu (Select / Back)
  in both modes. The shoulder buttons have not shown up in any prompt yet;
  a controller connected after the game started does not change the icons
  already drawn.
- [x] Texture packs (2026-12-08, from the Resistance port): `PS3_MODS`
  (packs in `PS3_MODS_DIR`, first wins) replaces a texture by its content
  (a PNG named by a 16-digit key: the texture's bytes, base format and
  size, so it follows the texture wherever it is streamed), at any size,
  with mips when the original has them; `PS3_MODS_DUMP=<dir>` writes every
  colour texture once as `<key>.png` plus `textures.txt`. The launcher's
  Graphics page lists the packs in `<data>/mods`, in order, and switches
  the dump on. Checked headless at the main menu: 13 textures dumped; a
  pack with the menu font in yellow and the cross button in green, both at
  twice their size, shows them so. Afro's engine refreshes a changed
  texture in place; a pack's image is kept out of that path
  (`test_texture_packs` has the case).
- [x] Tone controls (2026-12-08, from the inFAMOUS 2 port): `PS3_SHADOWS`,
  `PS3_MIDTONES`, `PS3_HIGHLIGHTS` (a tone curve; black and white stay put)
  and `PS3_CLARITY` (local contrast), -1..1, off at 0; live in the in-game
  menu and in Graphics > Filters, with the built-in colour presets
  (`PS3_LUT_PRESET`, warm / cool / film / vivid) now offered there too.
  Checked headless at the menu, set live through the menu: shadows +1 lifts
  the dark panel from 22 to 37 (of 255), highlights -1 takes the title text
  from 95 to 85, white stays white.
- [ ] Still to bring from the other ports: wide screens (see Ultrawide
  above). (The clean exit was already here: `PS3_QUIT_GRACE_MS`.)
- [ ] Signed in-place app updates (needs an updater key; `launcher/README.md`).

### Other platforms

- [ ] Android (in progress, docs/ANDROID.md): the v0.20 toolkit with the
  Vulkan backend. The first NDK build links (2026-12-23, libmain.so, APK
  172 MB). Heat-first defaults (no GPU clock hold, ADPF on the two frame
  threads only, FIFO present, a 30 Hz vote, thermal easing); every lever
  has its own switch for the tablet A/B. Goal: 720p at a steady 30 without
  reaching 100 C. First tablet runs (2026-12-23, village fight, 240 s):
  25.04 fps, worst 5 s 17.9, 192% of a core (the RSX thread 64), 99.9 C at
  the peak. `SPU_LLAR_MULTI=1` won (+32%, now a default); thread
  placements, mailbox present and the draw-engine memos lost and stay off.
  Table and the queue in docs/ANDROID.md.
- [ ] Windows and Linux, after macOS is playable.

### Out of scope for now

- Online features, trophies, and texture or asset packs that would need
  someone else's content.

## Giving back

- [ ] Send the generic toolkit fixes upstream to
  [sp00nznet/ps3recomp](https://github.com/sp00nznet/ps3recomp), each with a
  test: `sys_mempool`, the tracked mapper and the ascending reservations,
  `ERROR_CBRESULT` for a negative stat callback, `cellKbRead`, lv2 read /
  lseek / fstat on a `cellFs` descriptor, the job-chain walker's guard wait
  and job-sent events, the older job-context fields, DMA PUTs into the
  read-only segment dropped.
- [ ] The jump-table case split (`augment_functions.py`) as a lifter option
  upstream, so every port gets it.
- [x] Its own git repository (`afro-samurai-recomp`): the port sources, the
  toolkit patch, README, the license and a `.gitignore` that blocks game
  data, firmware, keys and saves.
- [x] `CREDITS.md` (en + pt-BR).
- [x] The repository published on GitHub:
  [erikomis/afro-samurai-recomp](https://github.com/erikomis/afro-samurai-recomp).
