/*
 * Broforce, from NFH2Vita (MIT) — PS Vita loader — entry point.
 *
 * Phase 3: JIT code pool, FalsoJNI, libunity JNI_OnLoad, native init calls,
 * Mono starts through nativeRender(), and a heartbeat with Mono heap/JIT/free
 * memory counters.
 */
#include <stdio.h>
#include <psp2/ctrl.h>
#include <psp2/power.h>
#include <vitaGL.h>
#include "utils/scenelog.h"
#include "utils/loading.h"
#include "config.h"
#include "reimpl/pthr.h"
#include "so_loader.h"
#include "java.h"
#include "input.h"
#include "utils/glutil.h"
#include "utils/init.h"
#include "utils/memlog.h"
#include "utils/logger.h"
#include "utils/dialog.h"
#include "utils/utils.h"
#include "reimpl/jit.h"

#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <vitaGL.h>

int _newlib_heap_size_user = NEWLIB_HEAP_SIZE_USER;
unsigned int sceUserMainThreadStackSize = MAIN_THREAD_STACK_SIZE;

static void show_file_error(const char *msg) {
    l_error("%s", msg);
    vglInit(0x800000);
    init_msg_dialog(msg);
    while (!get_msg_dialog_result())
        vglSwapBuffers(GL_TRUE);
}

static void log_heartbeat(unsigned frames) {
    memlog("frame");
    typedef size_t (*fn_hs)(void);
    static fn_hs heap_fn, used_fn;
    if (!heap_fn)
        heap_fn = (fn_hs) so_symbol(&so_mod_mono, "mono_gc_get_heap_size");
    if (!used_fn)
        used_fn = (fn_hs) so_symbol(&so_mod_mono, "mono_gc_get_used_size");
    size_t heap_kb = heap_fn ? heap_fn() / 1024 : 0;
    size_t used_kb = used_fn ? used_fn() / 1024 : 0;
    SceKernelFreeMemorySizeInfo mem = { .size = sizeof(mem) };
    memset(&mem, 0, sizeof(mem));
    mem.size = sizeof(mem);
    sceKernelGetFreeMemorySize(&mem);
    { extern unsigned vgl_shaders_card, vgl_shaders_vpk, vgl_shaders_new; static unsigned was; unsigned n = vgl_shaders_card + vgl_shaders_vpk + vgl_shaders_new;
      if (n != was) { was = n; l_info("shaders: %u from the card, %u from the program, %u compiled here", vgl_shaders_card, vgl_shaders_vpk, vgl_shaders_new); } }
    l_info("[P3] heartbeat frames=%u mono heap=%uKB used=%uKB jit=%u/%uKB free=%uKB cdram=%uKB",
           frames, (unsigned) heap_kb, (unsigned) used_kb,
           (unsigned) (jit_pool_used() / 1024),
           (unsigned) (jit_pool_size() / 1024),
           (unsigned) (mem.size_user / 1024), (unsigned) (mem.size_cdram / 1024));
}

typedef void (*fn_native_v)(JNIEnv *, jobject);
typedef void (*fn_native_vi_s)(JNIEnv *, jobject, jint, jobject);
typedef jboolean (*fn_native_z)(JNIEnv *, jobject);
typedef void (*fn_native_vj)(JNIEnv *, jobject, jobject);
typedef void (*fn_native_vz)(JNIEnv *, jobject, jboolean);

static volatile int g_exit;
void java_request_exit(void) { g_exit = 1; }

/* Leaving. Closing the game from the home screen while it draws made the console restart once (26/12): START + SELECT held for two
 * seconds leaves by the front door, with the graphics processor idle. The log also notes when the PS button puts the game aside. */
static volatile int g_aside, g_idle;
/* PS button: the system freezes every thread wherever it is, the drawing one included, and closing the game then kills it there. Hold the
 * notice back (half a second at most) until the game thread has stopped between two images with the graphics processor idle. */
static void aside_frame(unsigned frame) {
    extern void gl_own(void), gl_give(void);
    static unsigned test = 1, until;
    if (test == 1) { test = 0; FILE *f = fopen(DATA_PATH "pause.txt", "r"); if (f) { if (fscanf(f, "%u", &test) != 1) test = 0; fclose(f); } }        /* test: as if the button was pressed at that frame */
    if (test > 1 && frame == test) { g_aside = 1; until = sceKernelGetProcessTimeLow() + 1000000; }
    if (g_aside != 1 && g_aside != 2) return;
    gl_own();
    glFinish();
    g_idle = 1;
    l_info("put aside: graphics idle at frame %u", frame);
    for (int i = 0; (g_aside == 1 || g_aside == 2) && i < 300; i++) {      /* frozen by the system in here; three seconds if it never happens */
        sceKernelDelayThread(10000);
        if (until && sceKernelGetProcessTimeLow() > until) g_aside = 3;
    }
    if (g_aside != 3) g_aside = 0;
    g_idle = 0;
    gl_give();
    l_info("put aside: drawing again");
}
static int power_event(int id, int arg, int what, void *common) {
    (void) id; (void) arg; (void) common;
    if (what & SCE_POWER_CB_APP_SUSPEND) { g_aside = 1; for (int i = 0; i < 50 && !g_idle; i++) sceKernelDelayThread(10000); }
    else if (what & SCE_POWER_CB_APP_RESUME) g_aside = 3;
    return 0;
}
static int power_thread(SceSize n, void *a) {
    (void) n; (void) a;
    int cb = sceKernelCreateCallback("bro_power", 0, power_event, NULL);
    scePowerRegisterCallback(cb);
    for (;;) {
        sceKernelDelayThreadCB(100000);
        if (g_aside == 1) { g_aside = 2; l_info("the game is put aside (PS button)"); logger_flush(0); }
        else if (g_aside == 3) { g_aside = 0; l_info("the game is back"); }
    }
    return 0;
}
static int quit_asked(unsigned frame) {
    static unsigned since, test = 1;
    if (test == 1) { test = 0; FILE *f = fopen(DATA_PATH "quitter.txt", "r"); if (f) { if (fscanf(f, "%u", &test) != 1) test = 0; fclose(f); } }    /* test: leave at that frame */
    if (test > 1 && frame >= test) return 1;
    if ((input_buttons() & (SCE_CTRL_START | SCE_CTRL_SELECT)) != (SCE_CTRL_START | SCE_CTRL_SELECT)) { since = 0; return 0; }
    unsigned now = sceKernelGetProcessTimeLow();
    if (!since) since = now | 1;
    return now - since > 2000000;
}
static void quit_cleanly(void) {
    extern void gl_own(void);
    l_info("quit: asked for"); logger_flush(0);
    gl_own();                      /* the drawing thread is done and stays aside */
    glFinish();
    l_info("quit: graphics idle"); logger_flush(0);
    sceKernelDelayThread(100000);
    sceKernelExitProcess(0);
}

int main(int argc, char **argv) {
    (void) argc; (void) argv;

    soloader_init_all();
    memlog("main entry");
    { extern void slab_init(void); slab_init(); }

    char err[1024];
    if (so_loader_check_files(err, sizeof(err)) < 0) {
        l_error("[P2] missing game files");
        show_file_error(err);
        sceKernelExitProcess(1);
        return 0;
    }

    l_info("[P2] loading libraries");
    if (so_loader_load_and_init(err, sizeof(err)) < 0) {
        l_error("[P2] library load failed: %s", err);
        show_file_error(err);
        sceKernelExitProcess(1);
        return 0;
    }
    memlog("after library load");

    if (jit_pool_init(NFH2_JIT_POOL_SIZE) < 0) {
        l_error("[P3] JIT pool allocation failed; cannot start Mono");
        show_file_error("JIT memory allocation failed (kubridge / memory)");
        sceKernelExitProcess(1);
        return 0;
    }

    { extern void worst_install(void), registry_install(void); worst_install(); registry_install(); }      /* they need room in this pool; the engine has not made any object yet */
    { extern void profile_start(void); profile_start(); }
#ifdef BRO_CHRONO
    { extern void chrono_install(void); chrono_install(); }
#endif
    java_platform_init();
    if (java_load_unity() < 0) {
        l_error("[P3] libunity JNI_OnLoad failed");
        sceKernelExitProcess(1);
        return 0;
    }
    l_success("[P3] libunity JNI_OnLoad done");

    fn_native_vj init_jni = (fn_native_vj) java_native_unity("initJni");
    fn_native_vj init_web = (fn_native_vj) java_native_unity("nativeInitWebRequest");
    fn_native_vi_s recreate_gfx = (fn_native_vi_s) java_native_unity("nativeRecreateGfxState");
    fn_native_z native_render = (fn_native_z) java_native_unity("nativeRender");
    fn_native_v native_resume = (fn_native_v) java_native_unity("nativeResume");

    if (!init_jni || !recreate_gfx || !native_render || !native_resume) {
        l_error("[P3] Unity natives not registered (initJni=%p nativeRecreateGfxState=%p nativeRender=%p nativeResume=%p)",
                (void *) init_jni, (void *) recreate_gfx, (void *) native_render, (void *) native_resume);
        sceKernelExitProcess(1);
        return 0;
    }

    fn_native_vz focus = (fn_native_vz) java_native_unity("nativeFocusChanged");
    fn_native_v native_done = (fn_native_v) java_native_unity("nativeDone");
    JNIEnv *env = JENV;
    jobj *player = jnew("com/unity3d/player/UnityPlayer");
    jobj *activity = jnew("com/unity3d/player/UnityPlayerActivity");

    /* Same order as the UnityPlayer constructor and resume(). */
    l_info("UnityPlayer.initJni");
    init_jni(env, player, activity);

    if (init_web)
        init_web(env, player, jclass_get("com/unity3d/player/UnityWebRequest"));

    l_info("start: shader compiler"); gl_preload();
    l_info("start: graphics"); gl_init();
    l_info("start: loading picture"); loading_start();
    memlog("after vitaGL init");
    { extern void heap_reserve(void), lzcache_take(void); heap_reserve(); lzcache_take(); }

    { SceUID t = sceKernelCreateThread("bro_power", power_thread, 0x40, 0x2000, 0, 0, NULL); if (t >= 0) sceKernelStartThread(t, 0, NULL); }
    jobj *surface = jnew("android/view/Surface");
    l_info("UnityPlayer.nativeRecreateGfxState");
    recreate_gfx(env, player, 0, surface);
    l_info("UnityPlayer.nativeResume");
    native_resume(env, player);
    if (focus)
        focus(env, player, JNI_TRUE);
    input_init(player);

    unsigned frames = 0;
    loading_step(1);
    l_info("entering nativeRender loop");
    { extern int g_draw_thread; g_draw_thread = sceKernelGetThreadId(); }
    pthr_watchdog_start();
    while (!g_exit) {
        (*env)->PushLocalFrame(env, 32);
        input_poll();
        jboolean ok = native_render(env, player);
        (*env)->PopLocalFrame(env, NULL);
        pthr_frames = ++frames;
        if (frames == 600) { extern void mt_start_ok(void); mt_start_ok(); }
#ifdef BRO_CHRONO
        { extern void chrono_frame(unsigned); chrono_frame(frames); }
#endif
        { extern void cameras_frame(void), level_watch(void), merge_frame(void), loadtime_frame(void), precompile_frame(void); { extern void quick_frame(void); quick_frame(); } loadtime_frame(); precompile_frame(); cameras_frame(); level_watch(); merge_frame(); extern void idle_no_keyboard(void), idle_better_hash(void); idle_no_keyboard(); idle_better_hash(); { extern void shortcuts_frame(void); shortcuts_frame(); } extern void physics_step_frame(void), frame_rate_frame(void), rays_frame(void); rays_frame(); physics_step_frame(); frame_rate_frame(); }
#ifdef BRO_RESTART
        { static unsigned in; static int times; in = strcmp(scene_name, "Test Evan2") ? 0 : in + 1; if (in == BRO_RESTART + 60 && times < 2) { extern void scenelog_restart(void); times++; scenelog_restart(); } }
#endif
#ifdef BRO_ARCADE
        { static unsigned in; static int done; in = strcmp(scene_name, "MainMenu") ? 0 : in + 1; if (!done && in == 200) { extern void scenelog_arcade(void); scenelog_arcade(); done = 1; } }
#endif
        { extern void profile_frame(unsigned); profile_frame(frames); }
        { extern int so_loader_after_unload; if (so_loader_after_unload > 0) { so_loader_after_unload--; memlog("unload");
            if (!so_loader_after_unload) { extern void heap_reserve(void), lzcache_take(void); heap_reserve(); lzcache_take(); }
#ifdef BRO_ROOTS
            extern void cleanup_census(const char *); extern void cleanup_holders(void); if (so_loader_after_unload == 1) { static int once; cleanup_census("after"); (void) once; }
#endif
#ifdef BRO_MEMPROF
            extern void memprof_dump(const char *); if (!so_loader_after_unload) memprof_dump("after unload");
#endif
        } }
        if (frames % 60 == 0) {
            extern int vgl_textures_to_pools(void);
            extern void gl_own(void), gl_give(void); gl_own(); int moved = vgl_textures_to_pools(); gl_give();
            if (moved) l_info("textures: %d KB moved from the heap back to video memory", moved / 1024);
        }
        if (frames < 600) { if (frames > 2) scenelog_poll(); loading_step(!scene_name[0] ? 2 : 3); loading_frame(!strcmp(scene_name, "Intro") || !strcmp(scene_name, "MainMenu") || frames == 599); }
#ifdef NFH2_DEBUG
        if (frames % 60 == 0) scenelog_poll();
#ifdef BRO_MEMPROF
        extern void memprof_dump(const char *);
        if (!strcmp(scene_name, "MainMenu") || !strcmp(scene_name, "Test Evan2")) { static char last[64]; if (strcmp(last, scene_name)) { strcpy(last, scene_name); memprof_dump(last); } }
#endif
#ifdef BRO_AUTOPAD
        extern void scenelog_enter_mission(void);
        static unsigned on_map;
        on_map = strcmp(scene_name, "WorldMap3D") ? 0 : on_map + 1;
#ifdef BRO_FIN
        extern void scenelog_win(void);
        static unsigned in_level;
        in_level = !scene_name[0] || strstr(scene_name, "Loading") || strstr(scene_name, "Menu") || strstr(scene_name, "Intro") || strstr(scene_name, "Join") || strstr(scene_name, "Map3D") || strstr(scene_name, "MissionScreen") ? 0 : in_level + 1;
        extern void scenelog_census(void); if (in_level % BRO_FIN == 200) scenelog_census();
        { extern void scenelog_heroes(unsigned), scenelog_address(void); scenelog_heroes(in_level); scenelog_address(); }
        if (in_level && in_level % BRO_FIN == 0) scenelog_win();
#endif
        if (on_map > 60 && on_map % 240 == 120) scenelog_enter_mission();
#endif
#endif
        if (frames == 1) l_info("drawing: threading mode %u", (unsigned) *(uint32_t *) (so_mod_unity.load_addr + 0x113360cu));
        if (frames == 1)
            l_success("first nativeRender -> %d", (int) ok);
        if (frames <= 3 || (frames % 300) == 0)
            log_heartbeat(frames);
        aside_frame(frames);
        if (quit_asked(frames)) { quit_cleanly(); break; }
        if (!ok) {
            l_info("nativeRender returned false at frame %u: quit", frames);
            break;
        }
    }

    if (native_done)
        native_done(env, player);
    memlog("exit");
    logger_flush(0);
    sceKernelExitProcess(0);
    return 0;
}
