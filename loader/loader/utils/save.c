/* save.c -- the progress of the player, written while the game goes on.
 * Each freed prisoner saves everything: the whole progress turned into XML through a serializer made anew each time, enciphered, then written: 53 to 155 ms on the console, on the
 * game's own thread, at the very moment a new hero appears. Here a C# thread of its own does it, with the game's own function (FileIO.SaveProgress), so the file is the same.
 * If the progress changes meanwhile the game asks for another save, which starts again after this one: the last file always holds what was there at the last request. A list
 * that changes while it is read makes the original throw: tried again. Saves the game wants at once (end of a level, menus, before leaving) are done at once, after the one under way.
 * File ux0:data/broforce/sauver.txt: as in the original. */
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <so_util/so_util.h>
#include <stdint.h>
#include <stdio.h>
#include "config.h"
#include "reimpl/pthr.h"
#include "utils/logger.h"
extern so_module so_mod_mono; extern int level_running(void);
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
static volatile int g_state;                            /* 0: at rest, 1: a save under way, 2: and one more asked for */
static void *g_method; void (*save_way)(int); static int g_off;
static uint32_t worker(void *none) {
    (void) none; sceKernelChangeThreadPriority(sceKernelGetThreadId(), 0xb0);
    for (int tries = 0;;) {
        void *exc = NULL; uint32_t t = sceKernelGetProcessTimeLow(); M(void *(*)(void *, void *, void **, void **), "mono_runtime_invoke")(g_method, NULL, NULL, &exc); t = sceKernelGetProcessTimeLow() - t;
        if (exc && ++tries < 6) { GC_BLOCK_BEGIN(); sceKernelDelayThread(30000); GC_BLOCK_END(); continue; }
        if (exc) l_warn("save: failed %d times", tries); else l_info("save: written beside the game in %u ms, %d tries", (unsigned) t / 1000, tries + 1);
        tries = 0; __sync_synchronize();
        if (__sync_bool_compare_and_swap(&g_state, 1, 0)) return 0;
        g_state = 1;
    }
}
static int aside(int now) {                             /* 1: done here */
    if (g_off || !g_method) return 0;
    if (now || !level_running()) {
        if (g_state) { uint32_t t = sceKernelGetProcessTimeLow(); GC_BLOCK_BEGIN(); while (g_state) sceKernelDelayThread(1000); GC_BLOCK_END(); l_info("save: waited %u ms for the one under way", (unsigned) (sceKernelGetProcessTimeLow() - t) / 1000); }
        return 0;
    }
    for (;;) {
        if (__sync_bool_compare_and_swap(&g_state, 0, 1)) break;
        if (g_state == 2 || __sync_bool_compare_and_swap(&g_state, 1, 2)) return 1;
    }
    M(void (*)(void *, void *, void *), "mono_thread_create")(M(void *(*)(void), "mono_domain_get")(), (void *) worker, NULL);
    return 1;
}
/* the original through a jump, not a call: it may throw */
void save_progress(int now) { if (aside(now & 0xff)) return; save_way(now); }
int save_install(void *file_io) {
    FILE *f = fopen(DATA_PATH "sauver.txt", "r"); if (f) { fclose(f); g_off = 1; return 0; }
    g_method = file_io ? M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name")(file_io, "SaveProgress", 0) : NULL;
    if (!g_method) l_warn("save: FileIO.SaveProgress not found"); return g_method != NULL;
}
