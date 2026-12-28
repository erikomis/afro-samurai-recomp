cmake_minimum_required(VERSION 3.20)
project(AfroSamuraiRecomp
    VERSION 0.1.0
    LANGUAGES C CXX
    DESCRIPTION "Recompiled Afro Samurai (PS3 BLUS30264) for macOS/arm64 (ps3recomp)"
)

# ---------------------------------------------------------------------------
# Standards
# ---------------------------------------------------------------------------
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Prefer Ninja if available
if(NOT CMAKE_GENERATOR MATCHES "Ninja" AND NOT DEFINED ENV{CMAKE_GENERATOR})
    message(STATUS "Tip: use -G Ninja for faster builds")
endif()

# ---------------------------------------------------------------------------
# The two directories this project is built from
# ---------------------------------------------------------------------------
# PS3RECOMP_DIR is the toolkit checkout: include/, runtime/, libs/, tools/.
# RECOMP_DIR is where the lifter's output for THIS game lives. They are
# separate on purpose -- a port keeps its generated code in its own tree and
# points at whatever toolkit checkout it is building against:
#
#   cmake -B build -G Ninja \
#         -DPS3RECOMP_DIR=/path/to/ps3recomp \
#         -DRECOMP_DIR=/path/to/my_game/recompiled
#
if(NOT DEFINED PS3RECOMP_DIR)
    # Default: this project is still sitting inside ps3recomp/templates/project/
    get_filename_component(PS3RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../" ABSOLUTE)
endif()
get_filename_component(PS3RECOMP_DIR "${PS3RECOMP_DIR}" ABSOLUTE)

set(RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/recompiled" CACHE PATH
    "Directory holding the lifter's output: ppu_recomp.h and the lifted sources")
get_filename_component(RECOMP_DIR "${RECOMP_DIR}" ABSOLUTE)

message(STATUS "ps3recomp SDK:   ${PS3RECOMP_DIR}")
message(STATUS "Lifted output:   ${RECOMP_DIR}")

if(NOT EXISTS "${RECOMP_DIR}/ppu_recomp.h")
    message(FATAL_ERROR
        "No ppu_recomp.h in ${RECOMP_DIR}.\n"
        "That header and the lifted sources beside it are what "
        "tools/ppu_lifter.py writes. Run the lifter, drop its output there, "
        "or point -DRECOMP_DIR= at wherever it already is.")
endif()

# The lifted translation units. A game's lift is hundreds of generated files,
# so they are globbed rather than listed; re-run CMake after a fresh lift.
file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS
    "${RECOMP_DIR}/*.c"
    "${RECOMP_DIR}/*.cpp"
)
if(NOT RECOMP_SOURCES)
    message(FATAL_ERROR
        "${RECOMP_DIR} has a ppu_recomp.h but no .c or .cpp beside it. The "
        "lifted functions and the function table live in those; without them "
        "there is nothing to run.")
endif()
list(LENGTH RECOMP_SOURCES RECOMP_SOURCE_COUNT)
message(STATUS "Lifted sources:  ${RECOMP_SOURCE_COUNT} file(s)")

# Android: the hot PPU functions at -O3 (tools/ppu_hot_split.py, run by
# tools/android/build.sh when AFRO_PPU_HOT_LIST names some). It writes
# ${RECOMP_DIR}/hot/: ppu_recomp_hot.cpp (the hot bodies and their
# dispatchers) and a copy of each chunk that holds one, with only those
# definitions renamed. The copies are compiled in place of the chunks of the
# same name, with the same flags; the hot file too, -O3 below. Without
# hot/ppu_recomp_hot.cpp nothing changes. Globbed, so a split appearing or
# going away reconfigures by itself.
set(AFRO_PPU_HOT_TU "")
if(ANDROID)
    file(GLOB AFRO_PPU_HOT_SOURCES CONFIGURE_DEPENDS "${RECOMP_DIR}/hot/*.cpp")
    if(EXISTS "${RECOMP_DIR}/hot/ppu_recomp_hot.cpp")
        set(AFRO_PPU_HOT_TU "${RECOMP_DIR}/hot/ppu_recomp_hot.cpp")
        foreach(_hot ${AFRO_PPU_HOT_SOURCES})
            get_filename_component(_hot_name "${_hot}" NAME)
            list(REMOVE_ITEM RECOMP_SOURCES "${RECOMP_DIR}/${_hot_name}")
        endforeach()
        list(APPEND RECOMP_SOURCES ${AFRO_PPU_HOT_SOURCES})
        list(LENGTH AFRO_PPU_HOT_SOURCES _hot_n)
        math(EXPR _hot_n "${_hot_n} - 1")
        message(STATUS "Hot PPU split:   ${RECOMP_DIR}/hot (-O3 file, ${_hot_n} chunk copies)")
    endif()
endif()

# ---------------------------------------------------------------------------
# ps3recomp runtime library
# ---------------------------------------------------------------------------
# Built from source as a subdirectory rather than imported as a prebuilt
# archive. A static library carries none of its own link requirements, so an
# imported one arrives without SDL2, pthreads, the Metal frameworks or the
# Winsock/XInput imports -- the link then fails on every platform for a
# different reason. add_subdirectory hands all of that over with the target.
add_subdirectory("${PS3RECOMP_DIR}" "${CMAKE_BINARY_DIR}/ps3recomp_sdk"
                 EXCLUDE_FROM_ALL)
# CMAKE_BUILD_TYPE is empty, so nothing here is optimized unless it says so. The
# runtime holds the draw engine, the SPU channels and the MFC; its own target only,
# because a flag on the game target would recompile every lifted chunk.
# Android [HS]: -O3 and no semantic interposition (libmain.so's own calls
# bind inside it), as the Heavenly Sword port measured on the same tablet.
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    if(ANDROID)
        target_compile_options(ps3recomp_runtime PRIVATE -O3 -fno-semantic-interposition -fomit-frame-pointer)
    else()
        target_compile_options(ps3recomp_runtime PRIVATE -O2)
    endif()
endif()

# ---------------------------------------------------------------------------
# The HLE NID table
# ---------------------------------------------------------------------------
# Maps each firmware import NID onto the handler in the runtime that answers
# it. A port may keep a hand-curated one beside its lift; otherwise generate
# the canonical every-module table, which is what the toolkit's own boot
# harness uses.
if(EXISTS "${RECOMP_DIR}/ppu_hle_nids.cpp")
    set(HLE_NID_TABLE "${RECOMP_DIR}/ppu_hle_nids.cpp")
    message(STATUS "HLE NID table:   ${HLE_NID_TABLE}")
else()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(HLE_NID_TABLE "${CMAKE_CURRENT_BINARY_DIR}/ppu_hle_nids.cpp")
    # The generator discovers handlers from library definitions. Rebuild when
    # an existing module changes, and reconfigure when a new module is added.
    file(GLOB_RECURSE HLE_NID_SOURCES CONFIGURE_DEPENDS
        "${PS3RECOMP_DIR}/libs/*.c")
    # A removed input cannot make the output older than a remaining dependency.
    # Track the list itself so deletions also remove stale handler references.
    set(HLE_NID_SOURCE_LIST "${CMAKE_CURRENT_BINARY_DIR}/hle_nid_sources.txt")
    file(GENERATE OUTPUT "${HLE_NID_SOURCE_LIST}" CONTENT "${HLE_NID_SOURCES}\n")
    add_custom_command(
        OUTPUT "${HLE_NID_TABLE}"
        COMMAND "${Python3_EXECUTABLE}"
                "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                --out "${HLE_NID_TABLE}" --all
        DEPENDS "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                "${PS3RECOMP_DIR}/tools/nid_database.py"
                ${HLE_NID_SOURCES} "${HLE_NID_SOURCE_LIST}"
        COMMENT "Generating the HLE NID -> handler table")
    message(STATUS "HLE NID table:   generated (every module)")
endif()

# ---------------------------------------------------------------------------
# The game executable
# ---------------------------------------------------------------------------
# The PPU boot scaffold is compiled here rather than taken from the runtime
# library: every one of these files #includes the lifter's per-game
# ppu_recomp.h, so they can only be built against a particular lift.
set(PS3RECOMP_SCAFFOLD
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_loader.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_hle.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_fs.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_sysprx.cpp"
)

# ---------------------------------------------------------------------------
# Lifted SPU images (optional)
# ---------------------------------------------------------------------------
# A title that runs SPU work gets its images lifted into <SPU_DIR>/<image>/ by
# tools/spu_lifter.py, with a registration TU generated by
# tools/build_spu_workloads.py. cellSpurs dispatches them by content
# fingerprint, so the generated table is keyed to the images THIS build ships:
# a table generated from another release registers signatures that can never
# match, which is worse than shipping none. Both the table and the job-module
# registry self-register from constructors and are therefore optional -- a tree
# that has not lifted its SPU images yet configures and links without them.
set(SPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/spu" CACHE PATH
    "Directory holding the lifted SPU images (<SPU_DIR>/<image>/spu_recomp.c)")
option(PORT_ENABLE_SPU "Compile and register the title's lifted SPU images" ON)

set(PORT_SPU_INPUTS "" CACHE STRING
    "Input files to scan for all embedded SPU ELF programs (semicolon-separated decrypted ELF/PRX/data paths)")
set(SPU_SOURCES "")
if(PORT_ENABLE_SPU AND PORT_SPU_INPUTS)
    include("${PS3RECOMP_DIR}/cmake/PS3RecompSPU.cmake")
    ps3recomp_generate_spu("${CMAKE_CURRENT_BINARY_DIR}/generated_spu" ${PORT_SPU_INPUTS})
    list(APPEND SPU_SOURCES ${SPU_GENERATED_SOURCES}
         "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
elseif(PORT_ENABLE_SPU)
    file(GLOB SPU_LIFTED CONFIGURE_DEPENDS "${SPU_DIR}/*/spu_recomp.c")
    if(SPU_LIFTED)
        list(LENGTH SPU_LIFTED SPU_IMAGE_COUNT)
        message(STATUS "Lifted SPU:      ${SPU_IMAGE_COUNT} image(s)")
        # The musttail indirect-branch fast path. Excluded from the runtime
        # library on purpose (see the SDK root CMakeLists): it must be built
        # here, by clang, or the tail call degrades to a plain call and a guest
        # loop that branches indirectly walks the thread stack off its guard
        # page a few thousand iterations in.
        list(APPEND SPU_SOURCES ${SPU_LIFTED}
             "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
        # Generated beside the lift; each is present only once its generator
        # has been run, so each is included only if it is actually here.
        foreach(gen IN ITEMS spu_workloads.c jobmods_register.c fmodplug_register.c taskset_policy_bytes.c)
            if(EXISTS "${SPU_DIR}/${gen}")
                list(APPEND SPU_SOURCES "${SPU_DIR}/${gen}")
            else()
                message(STATUS "  (no ${gen} -- not registered)")
            endif()
        endforeach()
        # Native C/NEON replacements for the heaviest lifted SPU functions
        # (port/afro_spu_native.c + port/native/*.c, switched by AFRO_SPU_NATIVE).
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/afro_spu_native.c")
            list(APPEND SPU_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/afro_spu_native.c")
            file(GLOB AFRO_SPU_NATIVE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/native/*.c")
            if(AFRO_SPU_NATIVE_SOURCES)
                list(APPEND SPU_SOURCES ${AFRO_SPU_NATIVE_SOURCES})
                list(LENGTH AFRO_SPU_NATIVE_SOURCES _sn_n)
                message(STATUS "SPU native:      ${_sn_n} routine(s) in port/native/")
            endif()
        endif()
    else()
        message(STATUS "Lifted SPU:      none found in ${SPU_DIR}")
    endif()
endif()

set(AFRO_PORT_SOURCES
    main.cpp
    stubs.cpp
    memscan.cpp
    gameplay.cpp
    glyphs.cpp
    ${PS3RECOMP_SCAFFOLD}
    ${HLE_NID_TABLE}
    ${RECOMP_SOURCES}
    ${SPU_SOURCES}
)
if(ANDROID)
    # Android (android/CMakeLists.txt, tools/android/build.sh; from the Heavenly
    # Sword port): the game is libmain.so, which SDLActivity loads after
    # libSDL2.so and enters through SDL_main. afro_android.cpp makes the
    # folders, the environment and the log that tools/run.sh makes on the Mac.
    add_library(${PROJECT_NAME} SHARED ${AFRO_PORT_SOURCES} afro_android.cpp afro_heat.cpp)
    set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME main)
    target_link_libraries(${PROJECT_NAME} PRIVATE SDL2::SDL2 log android)
    # Android 15 devices may use 16 KB pages: every LOAD segment is aligned to
    # it. -Bsymbolic-functions binds the library's own calls inside it (no PLT
    # hop through the dynamic linker for the glue every guest access uses).
    target_link_options(${PROJECT_NAME} PRIVATE
        "-Wl,-z,max-page-size=16384" "-Wl,--gc-sections" "-Wl,-Bsymbolic-functions")
else()
    add_executable(${PROJECT_NAME} ${AFRO_PORT_SOURCES})
endif()

# The lifted SPU sources use bare #include "spu_context.h". Scope that include
# directory (and their flags) to those TUs alone: adding it to the whole target
# changes the compile command of every lifted PPU TU, and those are large enough
# that the needless rebuild is measured in tens of minutes.
#   SPU_USE_DISPATCH_MT -- route SPU_IB_DISPATCH through the musttail path.
#   -O2                 -- the target-wide -O1 exists for the huge PPU TUs; the
#                          SPU sources are small and decode-hot, so they get
#                          full optimization. The last -O on the line wins.
if(SPU_SOURCES)
    set_source_files_properties(${SPU_SOURCES} PROPERTIES
        INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/runtime/spu"
        COMPILE_DEFINITIONS SPU_USE_DISPATCH_MT)
    # [HS] SPU_LS_NO_DIAG: no local-store debug probes (SPU_LS_WATCH & co.)
    # in the lifted SPU code; each is a load and test of a weak global after
    # every LS access (through the GOT in a shared object), and even never
    # taken it splits the scheduled block around it. On the Mac too since
    # v0.20: a debugging session builds with -DAFRO_SPU_LS_DIAG=ON.
    option(AFRO_SPU_LS_DIAG "Keep the SPU local-store probes in the lifted code" OFF)
    if(NOT AFRO_SPU_LS_DIAG)
        set_property(SOURCE ${SPU_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS SPU_LS_NO_DIAG)
    endif()
    # native_powf4_0001.c only needs to return r3 (caller never reads r2,
    # r4..r79, and afro_spu_native.c check mode only compares ABI-live regs).
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/native/native_powf4_0001.c")
        set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/native/native_powf4_0001.c"
            APPEND PROPERTY COMPILE_DEFINITIONS AFRO_NATIVE_POWF4_R3_ONLY)
    endif()
    if(ANDROID)
        set_source_files_properties(${SPU_SOURCES} PROPERTIES
            COMPILE_OPTIONS "-O3;-fno-semantic-interposition;-fomit-frame-pointer")
    elseif(NOT MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set_source_files_properties(${SPU_SOURCES} PROPERTIES COMPILE_OPTIONS "-O2")
    endif()
endif()

# app.rc carries the icon, the version block and the manifest, and needs a
# resource compiler. Listing it as a source on a host that has none is not a
# link error, it is a "no rule to make" for a file nothing can consume.
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app.rc")
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/app.rc")
endif()

target_include_directories(${PROJECT_NAME} PRIVATE
    "${RECOMP_DIR}"                            # the generated ppu_recomp.h
    "${PS3RECOMP_DIR}/include"
    "${PS3RECOMP_DIR}/runtime/ppu"
    "${PS3RECOMP_DIR}/runtime/spu"
    "${PS3RECOMP_DIR}/runtime/memory"
    "${PS3RECOMP_DIR}/runtime/syscalls"
    "${PS3RECOMP_DIR}/runtime/platform"        # win32_compat.h and friends
    "${PS3RECOMP_DIR}/libs/video"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ps3recomp_runtime
)

# The runtime is C++, and on Apple also Objective-C. Letting CMake infer the
# link language from the generated C would leave the C++ standard library out.
set_target_properties(${PROJECT_NAME} PROPERTIES LINKER_LANGUAGE CXX)

# Windows system import libraries. dbghelp symbolizes crash-handler addresses
# against the PDB, user32 and gdi32 are what the backend's window and its GDI
# present are made of, and winmm is timeBeginPeriod. None of the four names
# anything a POSIX linker can find; the D3D12 backend's own imports come in
# through the #pragma comment(lib) in libs/video/rsx_d3d12_backend.c.
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        dbghelp
        user32
        gdi32
        winmm
    )
endif()

# ---------------------------------------------------------------------------
# Compiler-specific flags
# ---------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${PROJECT_NAME} PRIVATE
        -Wall -Wextra -Wno-unused-parameter
        -fno-strict-aliasing
        # The lift spells PPC arithmetic as signed C arithmetic, which must wrap;
        # without this, clang exploits overflow UB (e.g. folds "x*x < 0" to false).
        -fwrapv
    )
elseif(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /W3 /wd4100 /wd4244 /wd4267
        /Zc:__cplusplus         # report correct __cplusplus value
        # ppu_recomp.h defines PPU_FENCE, the lowering of the guest's
        # sync/lwsync/eieio/isync, and in C that is <stdatomic.h>. The lifter
        # writes C++ by default, but --single-file writes ppu_recomp.c, and a
        # port that took it would not compile without this. The runtime's own
        # build already carries the same flag for the same reason.
        /experimental:c11atomics
    )
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        _CRT_SECURE_NO_WARNINGS
    )
endif()

# The lifted translation units are machine-generated and can run to hundreds of
# thousands of lines each, so they get their own flags:
#
#   - warnings off. They are about generated code and nobody will act on them,
#     and at this volume they bury the diagnostics that matter.
#   - no floating-point contraction. arm64 fuses a multiply and an add by
#     default; a PPC fmadd is spelt as one where the lifter means one.
#   - /bigobj on MSVC. A single lifted file routinely passes the 65,536-section
#     limit of the default object format.
if(MSVC)
    set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
        COMPILE_OPTIONS "/w;/bigobj")
else()
    set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
        COMPILE_OPTIONS "-w;-ffp-contract=off")
endif()

# Without -O every guest load and store in the lifted code is a real call. -O1, not
# higher: these are 170 MB of C++ each, and tools/build.sh still limits how many
# compile at once and stops on low memory.
# AFRO_PPU_OPT (Android only, default -O1 as on the Mac) tries another level
# there; the Mac build keeps -O1 as written.
if(ANDROID)
    set(AFRO_PPU_OPT "-O1" CACHE STRING "Android: optimization level for the lifted PPU chunks")
    set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "${AFRO_PPU_OPT}")
    # The hot file (above): -O3 after AFRO_PPU_OPT, so it wins; -w and
    # -ffp-contract=off (exact PPC float results) stay, as on every chunk.
    if(AFRO_PPU_HOT_TU)
        set_property(SOURCE "${AFRO_PPU_HOT_TU}" APPEND PROPERTY COMPILE_OPTIONS "-O3")
    endif()
elseif(NOT MSVC)
    set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "-O1")
endif()

# The glue every guest load, store and import goes through. Unoptimized, each one is
# a call that costs every guest thread; per source, so the lifted chunks do not rebuild.
if(NOT MSVC)
    set_property(SOURCE ${PS3RECOMP_SCAFFOLD} ${HLE_NID_TABLE} APPEND PROPERTY COMPILE_OPTIONS "-O2")
endif()

# Android, from the Heavenly Sword port (its flags, measured there): the NDK
# puts -g on every compile; on the lifted chunks that multiplies the
# compiler's memory and the object size for symbols nobody reads.
# AFRO_ANDROID_CPU is the target CPU for the whole game: the NDK default is
# plain armv8-a, whose atomics go through outline helpers (LSE checked at run
# time) and which leaves out dot product and half floats. armv8.2-a is every
# phone since about 2018 (Snapdragon 845); the tuning is the Snapdragon 8s
# Gen 4's cores (Cortex-X4 and A720), the tablet HS was measured on.
if(ANDROID)
    set(AFRO_ANDROID_CPU "-march=armv8.2-a+fp16+dotprod;-mtune=cortex-a720" CACHE STRING
        "Target CPU flags for the Android build")
    target_compile_options(${PROJECT_NAME} PRIVATE ${AFRO_ANDROID_CPU})
    target_compile_options(ps3recomp_runtime PRIVATE ${AFRO_ANDROID_CPU})
    set_property(SOURCE ${RECOMP_SOURCES} ${PS3RECOMP_SCAFFOLD} APPEND PROPERTY
        COMPILE_OPTIONS "-g0;-fno-semantic-interposition;-fomit-frame-pointer")
    # The NDK also puts -fstack-protector-strong and _FORTIFY_SOURCE=2 on
    # every compile: a canary load and check in each of the lifted code's
    # small functions that keeps a local by address, and checked string
    # calls. The macOS build has neither. AFRO_ANDROID_SSP=ON keeps the NDK's
    # defaults.
    option(AFRO_ANDROID_SSP "Android: keep the NDK's stack protector and fortify" OFF)
    if(NOT AFRO_ANDROID_SSP)
        target_compile_options(${PROJECT_NAME} PRIVATE -fno-stack-protector -U_FORTIFY_SOURCE)
        target_compile_options(ps3recomp_runtime PRIVATE -fno-stack-protector -U_FORTIFY_SOURCE)
    endif()

    # ThinLTO on the runtime and SPU TUs only (never the huge PPU chunks):
    # enables cross-TU inlining across RSX draw engine, Vulkan backend, SPU MFC
    # and channel helpers without multi-hour PPU rebuilds.
    option(AFRO_ANDROID_LTO "Android: ThinLTO on ps3recomp_runtime and SPU sources" OFF)
    if(AFRO_ANDROID_LTO)
        target_compile_options(ps3recomp_runtime PRIVATE -flto=thin)
        if(SPU_SOURCES)
            set_property(SOURCE ${SPU_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "-flto=thin")
        endif()
        target_link_options(${PROJECT_NAME} PRIVATE -flto=thin)
        message(STATUS "ThinLTO:         on (runtime + SPU)")
    endif()

    # Profile-guided optimization (tools/android/pgo.sh). The lifted code is
    # thousands of small functions with no hot spot of its own, so the
    # compiler's guesses about which branch is taken and what to inline are
    # what profile data improves (about a fifth on Heavenly Sword).
    # AFRO_PGO=generate builds an instrumented game that writes its counters
    # to the app's files/pgo/; AFRO_PGO=use builds with the merged profile
    # AFRO_PGO_PROFILE (a .profdata), on the sides AFRO_PGO_SCOPE names.
    set(AFRO_PGO "" CACHE STRING "PGO: '', generate or use")
    set(AFRO_PGO_PROFILE "" CACHE FILEPATH "Merged .profdata for AFRO_PGO=use")
    # AFRO_PGO_SCOPE=game or runtime: one side only, to tell which side a
    # profile-only failure comes from, and (runtime) to instrument and
    # optimize the toolkit (the RSX/FIFO thread, Afro's bottleneck on the
    # tablet) without recompiling the lifted game.
    set(AFRO_PGO_SCOPE "all" CACHE STRING "PGO on: all, game or runtime")
    set(_pgo_targets ${PROJECT_NAME} ps3recomp_runtime)
    if(AFRO_PGO_SCOPE STREQUAL "game")
        set(_pgo_targets ${PROJECT_NAME})
    elseif(AFRO_PGO_SCOPE STREQUAL "runtime")
        set(_pgo_targets ps3recomp_runtime)
    endif()
    if(AFRO_PGO STREQUAL "generate")
        foreach(t ${_pgo_targets})
            target_compile_options(${t} PRIVATE -fprofile-generate)
        endforeach()
        # The counter writer: on afro_android.cpp alone, so a runtime-only
        # profile leaves every other game object's command line unchanged.
        set_source_files_properties(afro_android.cpp PROPERTIES COMPILE_DEFINITIONS AFRO_PGO_GENERATE=1)
        target_link_options(${PROJECT_NAME} PRIVATE -fprofile-generate)
        message(STATUS "PGO:             instrumented (generate, ${AFRO_PGO_SCOPE})")
    elseif(AFRO_PGO STREQUAL "use")
        if(NOT EXISTS "${AFRO_PGO_PROFILE}")
            message(FATAL_ERROR "AFRO_PGO=use needs AFRO_PGO_PROFILE=<file.profdata> (${AFRO_PGO_PROFILE})")
        endif()
        foreach(t ${_pgo_targets})
            target_compile_options(${t} PRIVATE "-fprofile-use=${AFRO_PGO_PROFILE}"
                -Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled -Wno-profile-instr-missing)
        endforeach()
        message(STATUS "PGO:             using ${AFRO_PGO_PROFILE} (${AFRO_PGO_SCOPE})")
    endif()
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
if(NOT ANDROID)
    install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION bin)
endif()
