/* worst.c -- which script of the game made an image late?
 * profil.txt = 1: every script Unity calls (Update, LateUpdate, FixedUpdate), every step of a coroutine and every delayed call is timed; the three longest of an image are
 * written with it when it is slow, and the most expensive classes every 300 images. One reading of the clock per call. */
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/clib.h>
#include <so_util/so_util.h>
#include <stdint.h>
#include <string.h>
#include "utils/logger.h"
#include "utils/worst.h"
extern so_module so_mod_unity, so_mod_mono;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
uint32_t worst_t0; int worst_on;
static struct { const char *name; uint32_t us; int kind; } g_w[3];
void worst_add(const char *name, int kind, uint32_t us) {
    if (us <= g_w[2].us) return;
    int i = 2; while (i > 0 && us > g_w[i - 1].us) { g_w[i] = g_w[i - 1]; i--; }
    g_w[i].name = name; g_w[i].us = us; g_w[i].kind = kind;
}
void worst_text(char *to, unsigned size) {
    static const char *const kind[5] = { "", " late", " fixed", " coroutine", " delayed" }; unsigned n = 0; to[0] = 0;
    for (int i = 0; i < 3 && n + 48 < size; i++) if (g_w[i].us > 2000) n += (unsigned) sceClibSnprintf(to + n, size - n, "%s%.40s%s %u", n ? ", " : "", g_w[i].name ? g_w[i].name : "?", kind[g_w[i].kind], (unsigned) g_w[i].us / 1000);
}
void worst_image(void) { memset(g_w, 0, sizeof g_w); }
static int (*g_move)(uint32_t *, void *); static int (*g_delayed)(void *, const char *);
static int move_next(uint32_t *co, void *exc) {
    if (!worst_on) return g_move(co, exc);
    void *o = co[3] == 2 ? (void *) (uintptr_t) co[4] : co[2] == 0xffffffffu ? NULL : ((void *(*)(uint32_t)) (so_mod_unity.load_addr + 0x87cca8u))(co[2]);
    const char *name = o ? M(const char *(*)(void *), "mono_class_get_name")(M(void *(*)(void *), "mono_object_get_class")(o)) : NULL;      /* before: the coroutine may end and go away */
    uint32_t t = sceKernelGetProcessTimeLow(); int r = g_move(co, exc);
    worst_add(name, 3, sceKernelGetProcessTimeLow() - t); return r;
}
static int delayed(void *o, const char *method) {
    if (!worst_on) return g_delayed(o, method);
    static char names[4][40]; static unsigned k;
    char here[40]; strncpy(here, method ? method : "?", 39); here[39] = 0;
    uint32_t t = sceKernelGetProcessTimeLow(); int r = g_delayed(o, method); t = sceKernelGetProcessTimeLow() - t;
    if (t > 2000) { char *n = names[k++ % 4]; memcpy(n, here, 40); worst_add(n, 4, t); }
    return r;
}
static int (*g_destroy)(void *, void *);
static int destroy(void *o, void *data) {
    if (!worst_on) return g_destroy(o, data);
    uint32_t t = sceKernelGetProcessTimeLow(); int r = g_destroy(o, data); worst_add("Destroy", 4, sceKernelGetProcessTimeLow() - t); return r;
}
int worst_hook(uint32_t at, uint32_t first, uint32_t second, uintptr_t to, void *original) {
    extern void *jit_pool_alloc(size_t); extern void nfh2_flush_icache(void *, unsigned); static uint32_t *room; static int used;
    uint32_t *q = (uint32_t *) (so_mod_unity.load_addr + at);
    if (q[0] != first || q[1] != second) { l_warn("hook: unexpected code at unity+%06x: %08x %08x", (unsigned) at, (unsigned) q[0], (unsigned) q[1]); return 0; }
    if (!room && !(room = jit_pool_alloc(4096))) { l_warn("hook: no room yet for unity+%06x", (unsigned) at); return 0; }
    uint32_t *w = room + 4 * used++; w[0] = q[0]; w[1] = q[1]; w[2] = 0xe51ff004u; w[3] = (uint32_t) (uintptr_t) (q + 2); nfh2_flush_icache(w, 16);
    *(uint32_t *) original = (uint32_t) (uintptr_t) w; hook_arm((uintptr_t) q, to); nfh2_flush_icache(q, 8);          /* the game may already have run it */ return 1;
}
void worst_install(void) {
    uint32_t t = sceKernelGetProcessTimeLow(); for (int i = 0; i < 1000; i++) (void) sceKernelGetProcessTimeLow();
    t = sceKernelGetProcessTimeLow() - t;
    worst_hook(0x727d48u, 0xe92d48f0u, 0xe24dd0f0u, (uintptr_t) &move_next, &g_move);
    worst_hook(0x86eb3cu, 0xe92d4830u, 0xe1a05000u, (uintptr_t) &delayed, &g_delayed);
    worst_hook(0x4e0a24u, 0xe92d4800u, 0xe3a01000u, (uintptr_t) &destroy, &g_destroy);
    l_info("scripts: a reading of the clock costs %u ns", (unsigned) t);
}
