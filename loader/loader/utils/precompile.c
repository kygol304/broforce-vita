/* precompile.c -- the C# functions of the levels, compiled before they are needed.
 * Mono compiles each function the first time it is called: 0.55 s of the first level's loading in the emulator, several times that on the console, then a small stop at the
 * first shot, the first explosion, the first enemy. Which ones a level calls is known (noted with BRO_ORDRE; numbers only, app0:ordre/methodes.bin). They are compiled on the
 * game's own thread, a few per image, in the menus and the loading screens, where it has nothing to do most of the time.
 * Compiling also runs the initialisation of the static fields of the classes concerned: in the game's own assembly these are constants, lists and numbers (all read, 27/12), the same
 * at any time. Left out: classes with a static constructor written out as code, and in the other assemblies any initialisation at all. File ux0:data/broforce/methodes.txt: not used. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <so_util/so_util.h>
#include "utils/logger.h"
#include "config.h"
#include "reimpl/jit.h"
extern so_module so_mod_mono; extern char scene_name[];
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
#define IMAGES 24
#ifdef BRO_ORDRE
static FILE *g_out;
static void compiled(void *p, void *m, int r) {
    (void) p; (void) r;
    if (!g_out || !strncmp(scene_name, "Intro", 5) || !scene_name[0]) return;
    void *k = M(void *(*)(void *), "mono_method_get_class")(m), *img = k ? M(void *(*)(void *), "mono_class_get_image")(k) : NULL; uint32_t token = M(uint32_t (*)(void *), "mono_method_get_token")(m);
    if (!img || (token >> 24) != 6 || M(void *(*)(void *, uint32_t, void *), "mono_get_method")(img, token, NULL) != m) return;
    fprintf(g_out, "%s %08x %s\n", M(const char *(*)(void *), "mono_image_get_name")(img), (unsigned) token, scene_name); fflush(g_out);
}
void precompile_frame(void) {
    static int in; if (in || !scene_name[0]) return;
    in = 1; g_out = fopen(DATA_PATH "methodes-notees.txt", "w");
    M(void (*)(void *, void *), "mono_profiler_install")(NULL, NULL); M(void (*)(void *, void *), "mono_profiler_install_jit_compile")(NULL, (void *) compiled); M(void (*)(int), "mono_profiler_set_events")(1 << 4);
}
#else
static uint32_t *g_list, g_n, g_at, g_done, g_left_out, g_us; static char g_name[IMAGES][48]; static void *g_img[IMAGES];
static int state;                                       /* 0: not read, 1: under way, 2: over */
static void end(const char *why) {
    l_info("compiled ahead: %u functions in %u ms, %u left out, %u of %u seen (%s); %u KB of code", (unsigned) g_done, (unsigned) g_us / 1000, (unsigned) g_left_out, (unsigned) g_at, (unsigned) g_n, why, (unsigned) jit_pool_used() / 1024);
    free(g_list); g_list = NULL; state = 2;
}
void precompile_frame(void) {
    if (state == 2) return;
    int loading = !strcmp(scene_name, "LoadingScreen"), menu = !strcmp(scene_name, "MainMenu") || !strcmp(scene_name, "newJoin") || strstr(scene_name, "Intro") != NULL;
    if (state && !strncmp(scene_name, "Test", 4)) { end("level running"); return; }
    static unsigned quiet; static char scene[24]; if (strncmp(scene, scene_name, sizeof scene - 1)) { strncpy(scene, scene_name, sizeof scene - 1); quiet = 0; }
    if ((!loading && !menu) || quiet++ < (loading ? 2u : 40u)) return;
    if (!state) {
        FILE *f = fopen(DATA_PATH "methodes.txt", "r"); if (f) { fclose(f); state = 2; return; }
        f = fopen("app0:ordre/methodes.bin", "rb"); uint32_t h[2]; state = 2; if (!f) return;
        if (fread(h, sizeof h, 1, f) == 1 && h[0] == 0x314d4f42u && h[1] < 20000 && fread(g_name, sizeof g_name, 1, f) == 1 && (g_list = malloc(h[1] * 4)) && fread(g_list, 4, h[1], f) == h[1]) { g_n = h[1]; state = 1; }
        fclose(f); if (state != 1) { free(g_list); g_list = NULL; return; }
        for (int i = 0; i < IMAGES; i++) { g_name[i][47] = 0; g_img[i] = g_name[i][0] ? M(void *(*)(const char *), "mono_image_loaded")(g_name[i]) : NULL; }
    }
    static void *(*get)(void *, uint32_t, void *), *(*of)(void *), *(*find)(void *, const char *, int), *(*compile)(void *); static uint32_t (*flags)(void *); static int own = -1;
    if (!get) { get = M(void *(*)(void *, uint32_t, void *), "mono_get_method"); of = M(void *(*)(void *), "mono_method_get_class"); find = M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name"); compile = M(void *(*)(void *), "mono_compile_method"); flags = M(uint32_t (*)(void *), "mono_class_get_flags"); for (int i = 0; i < IMAGES; i++) if (!strcmp(g_name[i], "Assembly-CSharp")) own = i; }
    if (!get || !of || !find || !compile || !flags) { end("missing"); return; }
    uint32_t t = sceKernelGetProcessTimeLow(), budget = loading ? 14000 : 7000, spent = 0;
    while (g_at < g_n && spent < budget) {
        uint32_t e = g_list[g_at++]; void *img = g_img[e >> 24 < IMAGES ? e >> 24 : 0], *m = img ? get(img, 0x06000000u | (e & 0xffffffu), NULL) : NULL, *k = m ? of(m) : NULL;
        if (!k || (((int) (e >> 24) != own || !(flags(k) & 0x100000u /* BeforeFieldInit */)) && find(k, ".cctor", 0))) g_left_out++; else { compile(m); g_done++; }
        spent = sceKernelGetProcessTimeLow() - t;
    }
    g_us += spent;
    if (jit_pool_used() > 6400u * 1024) end("enough code"); else if (g_at >= g_n) end("all");
}
#endif
