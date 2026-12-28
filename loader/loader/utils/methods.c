/* methods.c -- emulator test (BRO_CHRONO, profil.txt = 6): time and number of calls of every C# method on the game's thread, through Mono's own profiler. */
#ifdef BRO_CHRONO
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <so_util/so_util.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "utils/logger.h"
#include "utils/scenelog.h"
extern so_module so_mod_mono; extern int g_draw_thread;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
#define N 16384
static struct { void *m; uint32_t us, calls, under; uint8_t kind; uint32_t hero[3]; } h[N]; static int in_hero;     /* what is done under the update of the hero, apart */
static struct { void *m; uint32_t t0, child; int k; } st[512]; static int depth, on;
static int slot(void *m) { unsigned k = ((uintptr_t) m >> 3) * 2654435761u >> 18; while (h[k].m && h[k].m != m) k = (k + 1) % N; h[k].m = m; return (int) k; }
static void enter(void *p, void *m) {
    (void) p;
    if (!on || sceKernelGetThreadId() != g_draw_thread || depth >= 511) return;
    int k = slot(m); if (!h[k].kind) { char *n = M(char *(*)(void *, int), "mono_method_full_name")(m, 0); h[k].kind = n && strstr(n, "BroBase:Update") ? 2 : 1; }
    if (h[k].kind == 2 && !in_hero) in_hero = depth + 1;
    if (in_hero) h[k].hero[2]++;
    st[depth].m = m; st[depth].k = k; st[depth].child = 0; h[k].calls++; st[depth].t0 = sceKernelGetProcessTimeLow(); depth++;
}
static void leave(void *p, void *m) {
    (void) p;
    if (!on || !depth || sceKernelGetThreadId() != g_draw_thread) return;
    uint32_t now = sceKernelGetProcessTimeLow();
    int d = depth - 1; while (d >= 0 && st[d].m != m) d--;
    if (d < 0) return;
    depth = d;
    uint32_t t = now - st[d].t0; h[st[d].k].us += t > st[d].child ? t - st[d].child : 0; h[st[d].k].under += t;
    if (in_hero) { h[st[d].k].hero[0] += t > st[d].child ? t - st[d].child : 0; h[st[d].k].hero[1] += t; if (d + 1 <= in_hero) in_hero = 0; }
    if (d) st[d - 1].child += t;
    static void *trig, *snd, *expl[4]; if (!trig && !strncmp(scene_name, "Test", 4)) { void *(*im)(const char *) = M(void *(*)(const char *), "mono_image_loaded"), *(*cl)(void *, const char *, const char *) = M(void *(*)(void *, const char *, const char *), "mono_class_from_name"), *(*me)(void *, const char *, int) = M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name"); void *i = im("Assembly-CSharp");
        trig = me(cl(i, "", "TriggerManager"), "Update", 0); snd = me(cl(i, "", "Sound"), "LateUpdate", 0); expl[0] = me(cl(i, "", "ShellBombardment"), "MakeEffects", 6); expl[1] = me(cl(i, "", "Mine"), "Explode", 1); expl[2] = me(cl(i, "", "MookSuicide"), "MakeEffects", 0); expl[3] = me(cl(i, "", "GameModeController"), "Update", 0); }
    int inside = 0; for (int i = 0; i < d; i++) if (st[i].m == trig || st[i].m == snd || st[i].m == expl[0] || st[i].m == expl[1] || st[i].m == expl[2] || st[i].m == expl[3]) inside = 1;
    if (t > (inside ? 1200 : 12000) && !strncmp(scene_name, "Test", 4)) { static int left = 3000; extern volatile unsigned pthr_frames; if (left && left--) { char *n = M(char *(*)(void *, int), "mono_method_full_name")(m, 0); l_info("long: %6u us, depth %d, image %u  %s", (unsigned) t, d, pthr_frames, n ? n : "?"); } }
}
/* profil.txt = 9: how many bytes of C# memory, by which function (and the one that called it), of which class */
static struct { void *m, *up, *k; uint32_t bytes, n; } al[4096]; static uint32_t al_all; static int al_on;
static void *g_walk[3]; static int g_walked;
static int walked(void *m, int native, int il, int managed, void *data) { (void) native; (void) il; (void) managed; (void) data; if (m && managed) { char *n = M(char *(*)(void *), "mono_method_get_name")(m); if (g_walked || !n || (strncmp(n, "__icall", 7) && strcmp(n, "AllocString") && strcmp(n, "InternalAllocateStr") && strncmp(n, "CreateString", 12))) g_walk[g_walked++] = m; } return g_walked == 2; }
static void made(void *p, void *obj, void *klass) {
    (void) p; if (!on || !al_on || !obj || sceKernelGetThreadId() != g_draw_thread) return;
    static unsigned (*size)(void *); if (!size) size = M(unsigned (*)(void *), "mono_object_get_size");
    uint32_t b = (size(obj) + 7) & ~7u; void *m = depth ? st[depth - 1].m : NULL, *up = depth > 1 ? st[depth - 2].m : NULL;
    if (!m) { g_walked = 0; g_walk[0] = g_walk[1] = NULL; M(void (*)(int (*)(void *, int, int, int, void *), void *), "mono_stack_walk_no_il")(walked, NULL); m = g_walk[0]; up = g_walk[1]; }
    unsigned h0 = (((uintptr_t) m >> 3) * 2654435761u ^ ((uintptr_t) up >> 3) * 40503u ^ ((uintptr_t) klass >> 3) * 97u) >> 7 & 4095, i = h0;
    while (al[i].k && (al[i].m != m || al[i].up != up || al[i].k != klass)) { i = (i + 1) & 4095; if (i == h0) return; }
    al[i].m = m; al[i].up = up; al[i].k = klass; al[i].bytes += b; al[i].n++; al_all += b;
}
static void made_print(void) {
    char *(*name)(void *, int) = M(char *(*)(void *, int), "mono_method_full_name"); const char *(*kn)(void *) = M(const char *(*)(void *), "mono_class_get_name");
    l_info("alloc: ===== %u bytes per image", (unsigned) al_all / 99);
    for (int j = 0; j < 45; j++) { int b = 0; for (int i = 1; i < 4096; i++) if (al[i].bytes > al[b].bytes) b = i; if (al[b].bytes < 99 * 60) break;
        l_info("alloc: %6u bytes %4u.%u times %s | %.80s < %.80s", (unsigned) al[b].bytes / 99, (unsigned) al[b].n / 99, (unsigned) al[b].n * 10 / 99 % 10, kn(al[b].k), al[b].m ? name(al[b].m, 0) : "-", al[b].up ? name(al[b].up, 0) : "-"); al[b].bytes = 0; }
    memset(al, 0, sizeof al); al_all = 0;
}
static void done(void *p) { (void) p; }
void methods_allocs(void) { al_on = 1; }
/* Mono decides once, at its very start, whether it tells about each object: before that */
void methods_early(void) {
    FILE *f = fopen(DATA_PATH "profil.txt", "r"); int c = f ? fgetc(f) : 0; if (f) fclose(f);
    if (c != '9') return;
    al_on = 1; M(void (*)(void *, void *), "mono_profiler_install")(NULL, (void *) done);
    M(void (*)(void *), "mono_profiler_install_allocation")((void *) made); M(void (*)(int), "mono_profiler_set_events")(1 << 7);
}
void methods_install(void) {
    M(void (*)(void *, void *), "mono_profiler_install")(NULL, (void *) done);
    M(void (*)(void *, void *), "mono_profiler_install_enter_leave")((void *) enter, (void *) leave);
    M(void (*)(int), "mono_profiler_set_events")(1 << 12 | (al_on ? 1 << 7 : 0));
    if (al_on) M(void (*)(void *), "mono_profiler_install_allocation")((void *) made);
    l_info("methods: timed");
}
void methods_frame(unsigned frame) {
    static unsigned from;
    if (strncmp(scene_name, "Test", 4)) { on = 0; from = 0; return; }
    if (!from) from = frame;
    unsigned n = frame - from;
    if (n % 150 == 50) { depth = in_hero = 0; memset(h, 0, sizeof h); on = 1; return; }
    if (n % 150 != 149) return;
    on = 0;
    if (al_on) { made_print(); return; }
    char *(*name)(void *, int) = M(char *(*)(void *, int), "mono_method_full_name");
    l_info("methods: ===== 99 images up to %u", frame);
    for (int j = 0; j < 90; j++) {
        int b = 0; for (int i = 1; i < N; i++) if (h[i].us > h[b].us) b = i;
        if (h[b].us < 500) break;
        l_info("methods: self %5u us total %6u us calls %6u  %.110s", (unsigned) h[b].us / 99, (unsigned) h[b].under / 99, (unsigned) h[b].calls / 99, name(h[b].m, 0)); h[b].us = 0;
    }
    l_info("methods: ----- under the hero");
    for (int j = 0; j < 90; j++) { int b = 0; for (int i = 1; i < N; i++) if (h[i].hero[1] > h[b].hero[1]) b = i; if (h[b].hero[1] < 500) break;
        l_info("methods: hero total %5u us self %5u us calls %4u.%u  %.110s", (unsigned) h[b].hero[1] / 99, (unsigned) h[b].hero[0] / 99, (unsigned) h[b].hero[2] / 99, (unsigned) h[b].hero[2] * 10 / 99 % 10, name(h[b].m, 0)); h[b].hero[1] = 0; }
    l_info("methods: ----- by calls");
    for (int j = 0; j < 60; j++) { int b = 0; for (int i = 1; i < N; i++) if (h[i].calls > h[b].calls) b = i; if (h[b].calls < 2000) break; l_info("methods: calls %6u  %.110s", (unsigned) h[b].calls / 99, name(h[b].m, 0)); h[b].calls = 0; }
}
void methods_load(void) {
    static int in, after;
    if (!in && !strcmp(scene_name, "LoadingScreen")) { in = 1; after = 0; depth = 0; memset(h, 0, sizeof h); on = 1; }
    if (!in || strncmp(scene_name, "Test", 4) || ++after < 3) return;
    on = in = 0;
    char *(*name)(void *, int) = M(char *(*)(void *, int), "mono_method_full_name");
    l_info("load: ===== level, C#");
    for (int j = 0; j < 80; j++) { int b = 0; for (int i = 1; i < N; i++) if (h[i].us > h[b].us) b = i; if (h[b].us < 5000) break;
        l_info("load: self %5u ms total %6u ms calls %6u  %.110s", (unsigned) h[b].us / 1000, (unsigned) h[b].under / 1000, (unsigned) h[b].calls, name(h[b].m, 0)); h[b].us = 0; }
    l_info("load: ----- by total");
    for (int j = 0; j < 45; j++) { int b = 0; for (int i = 1; i < N; i++) if (h[i].under > h[b].under) b = i; if (h[b].under < 50000) break;
        l_info("load: total %6u ms calls %6u  %.110s", (unsigned) h[b].under / 1000, (unsigned) h[b].calls, name(h[b].m, 0)); h[b].under = 0; }
}
#endif
