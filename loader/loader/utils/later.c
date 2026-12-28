/* later.c -- what an explosion or a scenario creates all at once is spread over the next images.
 * A body that bursts gives five to ten pieces, a wave of enemies three to six soldiers, each one a copy of a model: 1 to 10 ms apiece on the console, all in the same image.
 * The first ones are made at once, the others one or two images later, through the same function with the same arguments. Nothing else reads them in between: these functions return nothing.
 * Held during a pause, forgotten when the scene changes. File ux0:data/broforce/etaler.txt: as the original. */
#include <so_util/so_util.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "utils/logger.h"
#include "utils/scenelog.h"
extern so_module so_mod_mono; extern volatile unsigned pthr_frames;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
#define ROOM 96
enum { GIB9, GIB11, MOOK, SPLINTERS, KINDS };
static struct { void *method; int words, self, refs; unsigned at_once, image, made; } g_kind[KINDS] = { { 0, 9, 0, 2, 1 }, { 0, 11, 0, 2, 1 }, { 0, 4, 1, 2, 1 }, { 0, 8, 0, 1, 0 } };
static struct { int kind; uint32_t v[11], held[2]; } g_q[ROOM]; static unsigned g_from, g_n; static int g_now, g_off;
static uint32_t g_v[11]; static const int *g_pause;
void *later_way[KINDS]; unsigned later_put, later_most;

static int put_off(int k) {                             /* 1: kept for later, the arguments are in g_v */
    if (g_now || g_off || !g_kind[k].method || strncmp(scene_name, "Test", 4) || !g_v[0] || (g_kind[k].refs > 1 && !g_v[1])) return 0;
    if (g_kind[k].image != pthr_frames) { g_kind[k].image = pthr_frames; g_kind[k].made = 0; }
    if (g_kind[k].made < g_kind[k].at_once && !(k == MOOK && g_n)) { g_kind[k].made++; return 0; }
    if (g_n == ROOM) return 0;
    unsigned i = (g_from + g_n++) % ROOM; g_q[i].kind = k; memcpy(g_q[i].v, g_v, sizeof g_v);
    for (int j = 0; j < 2; j++) g_q[i].held[j] = j >= g_kind[k].refs ? 0 : M(uint32_t (*)(void *, int), "mono_gchandle_new")((void *) (uintptr_t) g_v[j], 1);
    later_put++; if (g_n > later_most) later_most = g_n;
    return 1;
}
static void gib9(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t h, uint32_t i) {
    g_v[0] = a; g_v[1] = b; g_v[2] = c; g_v[3] = d; g_v[4] = e; g_v[5] = f; g_v[6] = g; g_v[7] = h; g_v[8] = i;
    if (!put_off(GIB9)) ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)) later_way[GIB9])(a, b, c, d, e, f, g, h, i);
}
static void gib11(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t h, uint32_t i, uint32_t j, uint32_t k) {
    g_v[0] = a; g_v[1] = b; g_v[2] = c; g_v[3] = d; g_v[4] = e; g_v[5] = f; g_v[6] = g; g_v[7] = h; g_v[8] = i; g_v[9] = j; g_v[10] = k;
    if (!put_off(GIB11)) ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)) later_way[GIB11])(a, b, c, d, e, f, g, h, i, j, k);
}
static void mook(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    g_v[0] = a; g_v[1] = b; g_v[2] = c; g_v[3] = d;
    if (!put_off(MOOK)) ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t)) later_way[MOOK])(a, b, c, d);
}
/* CreateShrapnel(model, x, y, radius, force, count, xI, yI): an explosion throws up to forty splinters */
static void splinters(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t h) {
    g_v[0] = a; g_v[1] = b; g_v[2] = c; g_v[3] = d; g_v[4] = e; g_v[5] = f; g_v[6] = g; g_v[7] = h;
    if (f < 0x40a00000u || f > 0x44000000u || !put_off(SPLINTERS)) ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)) later_way[SPLINTERS])(a, b, c, d, e, f, g, h);      /* fewer than five: at once */
}
const void *later_hook[KINDS] = { (const void *) &gib9, (const void *) &gib11, (const void *) &mook, (const void *) &splinters };
void later_ready(int k, void *method, const int *pause) {
    static int known; if (!known) { known = 1; FILE *f = fopen(DATA_PATH "etaler.txt", "r"); g_off = f != NULL; if (f) fclose(f); }
    g_kind[k].method = method; g_pause = pause;
}
static void forget(unsigned i) { for (int j = 0; j < 2; j++) if (g_q[i].held[j]) M(void (*)(uint32_t), "mono_gchandle_free")(g_q[i].held[j]); }
/* In the pause menu nothing moves: the C# memory is collected there, 0.15 s on the console, rather than a little later in the middle of a fight. */
static void rest(void) {
    static unsigned since, last, low; static unsigned (*used)(void); if (!used) used = M(unsigned (*)(void), "mono_gc_get_used_size");
    if (!(pthr_frames & 15)) { unsigned u = used(); if (u < last || !low) low = u; last = u; }
    if (!g_pause || *g_pause != 1 || strncmp(scene_name, "Test", 4)) { since = 0; return; }
    if (++since != 25) return;
    unsigned u = used(); if (u < low + (5u << 20)) return;
    M(void (*)(int), "mono_gc_collect")(0); last = low = used(); l_info("later: C# memory collected during the pause, %u KB to %u", u / 1024, low / 1024);
}
void later_frame(void) {
    rest();
    if (!g_n) return;
    if (strncmp(scene_name, "Test", 4)) { while (g_n) { forget(g_from); g_from = (g_from + 1) % ROOM; g_n--; } return; }
    if (g_pause && *g_pause) return;
    unsigned left = 2 + g_n / 6;                        /* a big heap goes faster */
    while (g_n && left) {
        unsigned i = g_from; int k = g_q[i].kind; g_from = (g_from + 1) % ROOM; g_n--; left -= k >= MOOK && left > 1 ? 2 : 1;
        const uint32_t *o = (const uint32_t *) (uintptr_t) g_q[i].v[0], *p = (const uint32_t *) (uintptr_t) g_q[i].v[1];
        if ((g_kind[k].self || o[2]) && (g_kind[k].refs < 2 || p[2])) {          /* the models still exist */
            void *a[11], *exc = NULL; int self = g_kind[k].self; uint32_t *v = g_q[i].v;
            for (int j = self; j < g_kind[k].words; j++) a[j - self] = j < g_kind[k].refs ? (void *) (uintptr_t) v[j] : (void *) &v[j];
            g_now = 1; M(void *(*)(void *, void *, void **, void **), "mono_runtime_invoke")(g_kind[k].method, self ? (void *) (uintptr_t) v[0] : NULL, a, &exc); g_now = 0;
            if (exc) { static int left_w = 5; if (left_w) { left_w--; l_warn("later: kind %d: exception", k); } }
        }
        forget(i);
    }
}
