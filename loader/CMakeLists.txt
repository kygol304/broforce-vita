cmake_minimum_required(VERSION 3.14)

if (NOT DEFINED ENV{VITASDK} AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  message(FATAL_ERROR "Please define VITASDK env var to point to your SDK path or set CMAKE_TOOLCHAIN_FILE.")
endif ()

set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "Toolchain file")

project(broforce_vita C CXX)

include("${VITASDK}/share/vita.cmake" REQUIRED)

# ---------------------------------------------------------------------------
# Vita application configuration
# ---------------------------------------------------------------------------
set(VITA_APP_NAME "Broforce")
set(VITA_TITLEID  "BROF00001")
set(VITA_VPKNAME "broforce")
set(VITA_VERSION "01.00")
# CONTENT_ID must be unique (the SDK default is shared by many homebrew builds and
# installing one replaces another app's bubble). Gate 0 confirmed this pair.
set(VITA_MKSFOEX_FLAGS "-d ATTRIBUTE2=12 -s CONTENT_ID=HB0001-${VITA_TITLEID}_00-0000000000000000")

# Optional: used for the "send" target (FTP + launch over network)
set(PSVITAIP "127.0.0.1" CACHE STRING "PSVita IP (for FTP access)")

# ---------------------------------------------------------------------------
# Game paths and compile definitions
# ---------------------------------------------------------------------------
set(DATA_PATH "ux0:data/broforce/")
add_definitions(-DDATA_PATH="${DATA_PATH}" -D_GNU_SOURCE -DUSE_GLSL_SHADERS)

# -DNFH2_DEBUG=ON: verbose log.txt (l_debug), per-line log flush (survives a hang
# or crash), early-stage prints. Builds debug/release are otherwise identical.
option(NFH2_DEBUG "Verbose loader logging, per-line flush" OFF)
if(NFH2_DEBUG)
  add_definitions(-DNFH2_DEBUG)
endif()
option(BRO_VERBOSE "Log every file access (slows the start on the console)" OFF)
if(BRO_VERBOSE)
  add_definitions(-DDEBUG_SOLOADER)
endif()
set(BRO_TERR "" CACHE STRING "Emulator test: first territory of the world map")
if(BRO_TERR)
  add_definitions(-DBRO_TERR=${BRO_TERR})
endif()
option(BRO_ROOTS "Emulator test: which static field holds how much at each level change" OFF)
if(BRO_ROOTS)
  add_definitions(-DBRO_ROOTS)
endif()
option(BRO_SPILL "Debug: who allocates graphics memory in the main heap" OFF)
if(BRO_SPILL)
  add_definitions(-DBRO_SPILL)
endif()
set(BRO_CAMP "" CACHE STRING "Emulator test: campaigns to force, C string list")
if(BRO_CAMP)
  file(WRITE ${CMAKE_BINARY_DIR}/bro_camp.h "#define BRO_CAMP ${BRO_CAMP}\n")
  add_definitions(-include ${CMAKE_BINARY_DIR}/bro_camp.h)
endif()
option(BRO_MOVED_CHECK "Emulator test: the moved objects found in a straight line and step by step, compared" OFF)
if(BRO_MOVED_CHECK)
  add_definitions(-DBRO_MOVED_CHECK)
endif()
option(BRO_CHRONO "Emulator test: time the functions of the game thread, count the system calls (chrono.c)" OFF)
if(BRO_CHRONO)
  add_definitions(-DBRO_CHRONO)
endif()
option(BRO_HEAPMAP "Debug: log a map of the heap at each scene" OFF)
if(BRO_HEAPMAP)
  add_definitions(-DBRO_HEAPMAP)
endif()
option(BRO_SLABCHECK "Debug: check the small blocks (slow)" OFF)
if(BRO_SLABCHECK)
  add_definitions(-DBRO_SLABCHECK)
endif()
option(BRO_GCFAIL "Emulator test: refuse the C# heap its usual 2 MB step" OFF)
if(BRO_GCFAIL)
  add_definitions(-DBRO_GCFAIL)
endif()
set(BRO_FIN "" CACHE STRING "Emulator test: win each level after this many frames")
if(BRO_FIN)
  add_definitions(-DBRO_FIN=${BRO_FIN})
endif()

# -DNFH2_VITA3K=ON: build for the Vita3K emulator only (no kubridge memory APIs,
# so_util VM domain path, etaHEN/sceAppMgr system event guard). Never install
# this build on a real Vita.
option(BRO_HEAPCHECK "Debug: guard bytes after every malloc block (slow)" OFF)
if(BRO_HEAPCHECK)
  add_definitions(-DBRO_HEAPCHECK)
  set(NFH2_WRAP "${NFH2_WRAP} -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=memalign,--wrap=free")
endif()
option(BRO_AUTOPAD "Emulator test: simulated button presses" OFF)
if(BRO_AUTOPAD)
  add_definitions(-DBRO_AUTOPAD)
endif()
option(BRO_RAYS_CHECK "Emulator test: every answer of rays.c compared with PhysX" OFF)
if(BRO_RAYS_CHECK)
  add_definitions(-DBRO_RAYS_CHECK)
endif()
set(BRO_LENT "" CACHE STRING "Emulator test: as slow as the console, correction in hundredths (100)")
if(BRO_LENT)
  add_definitions(-DBRO_LENT=${BRO_LENT})
endif()
set(BRO_ARCADE "" CACHE STRING "Emulator test (with BRO_AUTOPAD): plays the arcade campaign from this level (0: the first)")
if(NOT BRO_ARCADE STREQUAL "")
  add_definitions(-DBRO_ARCADE=${BRO_ARCADE})
endif()
option(BRO_CARTE "Emulator test: the bundles are read as slowly as from the memory card of the console" OFF)
if(BRO_CARTE)
  add_definitions(-DBRO_CARTE)
endif()
option(BRO_ORDRE "Emulator: notes the order in which the large assets are read (ordre-*.bin, see lzcache.c)" OFF)
if(BRO_ORDRE)
  add_definitions(-DBRO_ORDRE)
endif()
option(BRO_TIR "Emulator test (with BRO_AUTOPAD): standing still, 100 images without shooting then 100 with, compared by profile.c" OFF)
if(BRO_TIR)
  add_definitions(-DBRO_TIR)
endif()
set(BRO_RESTART "" CACHE STRING "Emulator test (with BRO_AUTOPAD): in the first two levels, the pause after this many images, then restart level")
if(NOT BRO_RESTART STREQUAL "")
  add_definitions(-DBRO_RESTART=${BRO_RESTART})
endif()
option(BRO_VERIF "Emulator test: the scripts answered by idle.c checked against the original" OFF)
if(BRO_VERIF)
  add_definitions(-DBRO_VERIF)
endif()
option(BRO_ESSAI13 "Trials (ab.txt = 9): only with and without quick.c" OFF)
if(BRO_ESSAI13)
  add_definitions(-DBRO_ESSAI13)
endif()
option(BRO_BOMBES "Emulator test (with BRO_TIR, BRO_GRENADE): bombs of the Mammoth helicopter instead of grenades" OFF)
if(BRO_BOMBES)
  add_definitions(-DBRO_BOMBES)
endif()
option(BRO_GRENADE "Emulator test (with BRO_TIR): grenades of the grenadiers in flight instead of shots" OFF)
if(BRO_GRENADE)
  add_definitions(-DBRO_GRENADE)
endif()
option(BRO_RDTRACE "Emulator test: write every file read to lectures.txt" OFF)
if(BRO_RDTRACE)
  add_definitions(-DBRO_RDTRACE)
endif()
option(BRO_HASHCHECK "Debug: report damaged Mono hash tables" OFF)
if(BRO_HASHCHECK)
  add_definitions(-DBRO_HASHCHECK)
endif()
option(BRO_TEXLOG "Emulator test: list the textures in memory" OFF)
if(BRO_TEXLOG)
  add_definitions(-DBRO_TEXLOG)
endif()
option(BRO_MEMPROF "Debug: write who holds the heap (slow)" OFF)
if(BRO_MEMPROF)
  add_definitions(-DBRO_MEMPROF)
  set(NFH2_WRAP "${NFH2_WRAP} -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=memalign,--wrap=free")
endif()
option(BRO_TYPECHECK "Debug: report types stored with another layout" OFF)
if(BRO_TYPECHECK)
  add_definitions(-DBRO_TYPECHECK)
endif()
set(BRO_HEAP_MB "" CACHE STRING "Main heap in MB (default in config.h)")
if(BRO_HEAP_MB)
  add_definitions(-DBRO_HEAP_MB=${BRO_HEAP_MB})
endif()
option(BRO_GPUCHECK "Debug: guard bytes after every vitaGL block (slow)" OFF)
if(BRO_GPUCHECK)
  add_definitions(-DBRO_GPUCHECK)
  set(NFH2_WRAP "${NFH2_WRAP} -Wl,--wrap=vgl_malloc,--wrap=vgl_calloc,--wrap=vgl_memalign,--wrap=vgl_realloc,--wrap=vgl_free,--wrap=vgl_malloc_usable_size")
endif()
# Emulator test on a PC without libshacccg.suprx: engine and scripts run, nothing is drawn.
option(BRO_VERTS "Log the vertices of the last copy to the screen" OFF)
if(BRO_VERTS)
  add_definitions(-DBRO_VERTS)
endif()
option(BRO_SANS_SHADERS "Vita3K only: accept shaders without compiling them" OFF)
if(BRO_SANS_SHADERS)
  if(NOT NFH2_VITA3K)
    message(FATAL_ERROR "BRO_SANS_SHADERS is for the emulator build only")
  endif()
  add_definitions(-DBRO_SANS_SHADERS)
endif()
option(NFH2_VITA3K "Build for the Vita3K emulator (no kubridge)" OFF)
if(NFH2_VITA3K)
  add_definitions(-DNFH2_VITA3K)
  set(NFH2_WRAP "${NFH2_WRAP} -Wl,--wrap=strlen")  # names the caller of a bad strlen()
endif()

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -mfloat-abi=softfp -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -mfloat-abi=softfp -std=gnu++20 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wno-format-truncation -ffile-prefix-map=${CMAKE_SOURCE_DIR}=.")
# The toolchain file sets no optimisation level: without this the loader is built at -O0.
set(BRO_OPT "-O2 -g -mcpu=cortex-a9 -mfpu=neon -fno-strict-aliasing -fno-omit-frame-pointer -fno-delete-null-pointer-checks")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${BRO_OPT}")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${BRO_OPT}")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -mfloat-abi=softfp ${NFH2_WRAP} -Wl,-q -Wl,--section-start=.init_array=0x81200000")

# ---------------------------------------------------------------------------
# vitaGL: built from the vendored sources with the soft-float ABI (matching
# the Android .so). The stamp forces a rebuild when flags or sources change.
# ---------------------------------------------------------------------------
set(VITAGL_DIR ${CMAKE_SOURCE_DIR}/lib/vitagl)
set(VITAGL_LIB ${VITAGL_DIR}/libvitaGL.a)
set(VITAGL_MAKE_ARGS "SOFTFP_ABI=1" "HAVE_SHADER_CACHE=1" "NO_SPLASHSCREEN=1" "NO_DEBUG=1")
if(NFH2_VITA3K)
  list(APPEND VITAGL_MAKE_ARGS "HAVE_VITA3K_SUPPORT=1") # Vita3K cannot sample hardware ETC1
endif()
if(BRO_VGL_ARGS)
  list(APPEND VITAGL_MAKE_ARGS ${BRO_VGL_ARGS})
endif()
set(VITAGL_FLAGS_STAMP ${CMAKE_BINARY_DIR}/vitagl_flags.stamp)
# The Makefile does not follow headers: a changed one rebuilds everything
file(GLOB_RECURSE vitagl_headers ${VITAGL_DIR}/source/*.h)
set(vitagl_headers_hash "")
foreach(h ${vitagl_headers})
  file(MD5 ${h} hh)
  string(MD5 vitagl_headers_hash "${vitagl_headers_hash}${hh}")
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${vitagl_headers})
set(VITAGL_STAMP_CONTENT "${VITAGL_MAKE_ARGS} ${vitagl_headers_hash}")

if (EXISTS ${VITAGL_FLAGS_STAMP} AND NOT EXISTS ${VITAGL_LIB})
  file(REMOVE ${VITAGL_FLAGS_STAMP})
endif()
if (EXISTS ${VITAGL_FLAGS_STAMP})
  file(READ ${VITAGL_FLAGS_STAMP} vitagl_old_flags)
else()
  set(vitagl_old_flags "")
endif()
if (NOT vitagl_old_flags STREQUAL VITAGL_STAMP_CONTENT)
  file(GLOB_RECURSE vitagl_stale_objs ${VITAGL_DIR}/source/*.o)
  if (vitagl_stale_objs)
    file(REMOVE ${vitagl_stale_objs})
  endif()
  if (EXISTS ${VITAGL_LIB})
    file(REMOVE ${VITAGL_LIB})
  endif()
  file(WRITE ${VITAGL_FLAGS_STAMP} "${VITAGL_STAMP_CONTENT}")
endif()

include(ProcessorCount)
ProcessorCount(VITAGL_NPROC)
if (VITAGL_NPROC EQUAL 0)
  set(VITAGL_NPROC 4)
endif()

add_custom_target(vitaGL_build
                  COMMAND make -C ${VITAGL_DIR} -j${VITAGL_NPROC} ${VITAGL_MAKE_ARGS}
                  BYPRODUCTS ${VITAGL_LIB}
                  COMMENT "Building vitaGL (softfp)"
                  VERBATIM)

add_library(vitaGL STATIC IMPORTED)
set_target_properties(vitaGL PROPERTIES
                      IMPORTED_LOCATION ${VITAGL_LIB}
                      INTERFACE_INCLUDE_DIRECTORIES ${VITAGL_DIR}/source)

# ---------------------------------------------------------------------------
# SceLibcBridge stubs (generated by the vendored lib/libc_bridge nids list)
# ---------------------------------------------------------------------------
add_custom_target(SceLibcBridge_build ALL
                  COMMAND vita-libs-gen ${CMAKE_SOURCE_DIR}/lib/libc_bridge/nids.yml ${CMAKE_BINARY_DIR}/libc_bridge_stubs
                  COMMAND make -C ${CMAKE_BINARY_DIR}/libc_bridge_stubs
                  BYPRODUCTS ${CMAKE_BINARY_DIR}/libc_bridge_stubs/libSceLibcBridge_stub.a
                  COMMENT "Generating SceLibcBridge stubs"
                  VERBATIM)

add_library(SceLibcBridge STATIC IMPORTED)
set_target_properties(SceLibcBridge PROPERTIES
                      IMPORTED_LOCATION ${CMAKE_BINARY_DIR}/libc_bridge_stubs/libSceLibcBridge_stub.a)
add_dependencies(SceLibcBridge SceLibcBridge_build)

# ---------------------------------------------------------------------------
# Loader sources (Phase 1: skeleton, logging, crash logger, file checks)
# ---------------------------------------------------------------------------
set(LOADER_SOURCES
    loader/main.c
    loader/so_loader.c
    loader/imports.c
    loader/java.c
    loader/input.c
    loader/jni/jcore.c
    loader/jni/jclasses.c
    loader/utils/kvstore.c
    loader/opensl.c
    loader/reimpl/android_ndk.c
    loader/reimpl/jit.c
    loader/reimpl/asset_manager.cpp
    loader/reimpl/errno.c
    loader/reimpl/io.c
    loader/reimpl/apkfile.c
    loader/reimpl/kuser.S
    loader/reimpl/log.c
    loader/reimpl/slab.c
    loader/reimpl/rdcache.c
    loader/reimpl/lzcache.c
    loader/reimpl/libc_ext.c
    loader/reimpl/mem.c
    loader/reimpl/missing.c
    loader/reimpl/net.c
    loader/reimpl/pthr.c
    loader/reimpl/sys.c
    loader/reimpl/time64.c
    loader/reimpl/bits/_ctype.c
    loader/utils/crashlog.c
    loader/utils/alignfix.c
    loader/utils/dialog.c
    loader/utils/glutil.c
    loader/utils/heapcheck.c
    loader/utils/scenelog.c
    loader/utils/memprof.c
    loader/utils/profile.c
    loader/utils/chrono.c
    loader/utils/cameras.c
    loader/utils/merge.c
    loader/utils/rays.c
    loader/utils/shortcuts.c
    loader/utils/quick.c
    loader/utils/moved.c
    loader/utils/methods.c
    loader/utils/idle.c
    loader/utils/worst.c
    loader/utils/save.c
  loader/utils/later.c
    loader/utils/registry.c
    loader/utils/music.c
    loader/utils/heapmap.c
    loader/utils/gltrace.c
    loader/utils/init.c
    loader/utils/logger.c
    loader/utils/loading.c
    loader/utils/loadtime.c
    loader/utils/precompile.c
    loader/utils/memlog.c
    loader/utils/cleanup.c
    loader/utils/paths.c
    loader/utils/utils.c
    lib/so_util/so_util.c
    lib/sha1/sha1.c
)

# Code that only runs on a real console: kept as it was when it was first run there.
set_source_files_properties(loader/utils/crashlog.c loader/utils/alignfix.c loader/utils/init.c lib/so_util/so_util.c
    PROPERTIES COMPILE_OPTIONS "-O0")
add_executable(${CMAKE_PROJECT_NAME} ${LOADER_SOURCES})

target_include_directories(${CMAKE_PROJECT_NAME}
    PUBLIC ${CMAKE_SOURCE_DIR}/loader
    PUBLIC ${CMAKE_SOURCE_DIR}/lib
    PUBLIC ${CMAKE_SOURCE_DIR}/lib/kubridge
    PUBLIC ${CMAKE_SOURCE_DIR}/lib/vitagl/source
    PUBLIC ${CMAKE_SOURCE_DIR}/lib/opensles/include
    PUBLIC ${CMAKE_SOURCE_DIR}/lib/falso_jni
)

# Kubridge stubs are vendored as prebuilt archives (soft-float compatible; no
# FP arguments cross the boundary of any of these functions).
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/lib/kubridge
    ${CMAKE_BINARY_DIR}/libc_bridge_stubs
)

target_link_libraries(${CMAKE_PROJECT_NAME}
    -Wl,--whole-archive pthread -Wl,--no-whole-archive
    vitaGL
    vitashark
    SceShaccCgExt
    kubridge_stub
    SceLibcBridge
    taihen_stub
    ScePower_stub
    SceAppUtil_stub
    SceAppMgr_stub
    SceCommonDialog_stub
    SceCtrl_stub
    SceTouch_stub
    SceMotion_stub
    SceAudio_stub
    SceIofilemgr_stub
    SceDisplay_stub
    SceVshBridge_stub
    SceSysmodule_stub
    SceKernelThreadMgr_stub
    SceKernelModulemgr_stub
    SceSysmem_stub
    SceGxm_stub
    SceFios2_stub
    SceKernelDmacMgr_stub
    SceDmacmgrForDriver_stub
    SceShaccCg_stub
    mathneon
    c
    stdc++
    m
    pthread
    z
)

add_dependencies(${CMAKE_PROJECT_NAME} vitaGL_build SceLibcBridge_build)

vita_create_self(eboot.bin ${CMAKE_PROJECT_NAME} UNSAFE NOASLR)

# sce_sys_local/ is generated from the user's own APK by tools/make_livearea.py and is
# git-ignored (game art). Fall back to the committed neutral placeholders when absent.
if(EXISTS ${CMAKE_SOURCE_DIR}/sce_sys_local/icon0.png)
  set(LIVEAREA_DIR ${CMAKE_SOURCE_DIR}/sce_sys_local)
else()
  set(LIVEAREA_DIR ${CMAKE_SOURCE_DIR}/sce_sys)
endif()
set(LIVEAREA_PIC0)
if(EXISTS ${LIVEAREA_DIR}/pic0.png)
  set(LIVEAREA_PIC0 FILE ${LIVEAREA_DIR}/pic0.png sce_sys/pic0.png)
endif()
if(EXISTS ${LIVEAREA_DIR}/chargement.bin)     # the picture of the loading screen (utils/loading.c)
  list(APPEND LIVEAREA_PIC0 FILE ${LIVEAREA_DIR}/chargement.bin chargement.bin)
endif()
file(GLOB BRO_ORDERS ${CMAKE_SOURCE_DIR}/ordre/*.bin)      # places in the files only, nothing of what they hold (reimpl/lzcache.c)
foreach(o ${BRO_ORDERS})
  get_filename_component(n ${o} NAME)
  list(APPEND LIVEAREA_PIC0 FILE ${o} ordre/${n})
endforeach()
message(STATUS "LiveArea images from: ${LIVEAREA_DIR}")
vita_create_vpk(${VITA_VPKNAME}.vpk ${VITA_TITLEID} eboot.bin
                VERSION ${VITA_VERSION}
                NAME ${VITA_APP_NAME}
                FILE ${LIVEAREA_DIR}/icon0.png sce_sys/icon0.png
                FILE ${CMAKE_SOURCE_DIR}/extras/cpuinfo cpuinfo
                FILE ${CMAKE_SOURCE_DIR}/extras/meminfo meminfo
                FILE ${CMAKE_SOURCE_DIR}/extras/urandom urandom
                FILE ${CMAKE_SOURCE_DIR}/extras/fonts/DejaVuSans.ttf fonts/DejaVuSans.ttf
                FILE ${CMAKE_SOURCE_DIR}/extras/fonts/DroidSansFallback.ttf fonts/DroidSansFallback.ttf
                FILE ${CMAKE_SOURCE_DIR}/extras/fonts/system_fonts.xml fonts/system_fonts.xml
                FILE ${CMAKE_SOURCE_DIR}/extras/fonts/fallback_fonts.xml fonts/fallback_fonts.xml
                FILE ${CMAKE_SOURCE_DIR}/extras/fonts/LICENSES.txt fonts/LICENSES.txt
                FILE ${LIVEAREA_DIR}/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
                FILE ${LIVEAREA_DIR}/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
                FILE ${LIVEAREA_DIR}/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
                ${LIVEAREA_PIC0})

add_custom_target(send
                  COMMAND curl -T eboot.bin ftp://${PSVITAIP}:1337/ux0:/app/${VITA_TITLEID}/
                  COMMAND echo launch ux0:/app/${VITA_TITLEID}/eboot.bin | nc ${PSVITAIP} 1338
                  DEPENDS ${VITA_VPKNAME}.vpk)
