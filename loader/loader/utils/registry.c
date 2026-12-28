/* registry.c -- the list of the scripts (MonoBehaviour) of the game, kept up to date as Unity numbers its objects and takes them away.
 * Unity has only one table for its 85000 objects; looking for "the object of this class" goes through all of it. Every object enters the table through one function and leaves it
 * through another: both are followed here, for the scripts only. Open addressing, by address; a place that has been emptied keeps 1 so that the ones after it are still found. */
#include <psp2/kernel/threadmgr.h>
#include <so_util/so_util.h>
#include <stdint.h>
#include <stdlib.h>
#include "utils/logger.h"
#include "utils/worst.h"
extern so_module so_mod_unity;
#define UNI(t, at) ((t) (so_mod_unity.load_addr + (at)))
volatile unsigned registry_time;           /* moves each time a script comes, goes, or stops being a model kept in a file */
static uint32_t *g_slot; static unsigned g_cap, g_used, g_gone; static volatile int g_lock; static int g_lost;       /* g_lost: no memory for it, the list is not complete */
static void (*g_insert)(void *, uint32_t *, const uint32_t *), (*g_delete)(uint32_t *);
void registry_lock(void) { while (__sync_lock_test_and_set(&g_lock, 1)) sceKernelDelayThread(30); }
void registry_unlock(void) { __sync_lock_release(&g_lock); }
static inline unsigned at(uint32_t p) { return (p >> 3) * 2654435761u >> 8; }
static int grow(void) {
    unsigned cap = g_cap ? g_used * 2 > g_cap / 2 ? g_cap * 2 : g_cap : 4096;      /* mostly emptied places: the same size again */
    uint32_t *n = calloc(cap, 4); if (!n) return 0;
    for (unsigned i = 0; i < g_cap; i++) if (g_slot[i] > 1) { unsigned h = at(g_slot[i]); while (n[h & (cap - 1)]) h++; n[h & (cap - 1)] = g_slot[i]; }
    free(g_slot); g_slot = n; g_cap = cap; g_gone = 0; return 1;
}
static void insert(void *to, uint32_t *table, const uint32_t *pair) {
    g_insert(to, table, pair);
    const uint32_t *rtti = UNI(const uint32_t *, 0x10b22a0u), *o = (const uint32_t *) (uintptr_t) pair[1];
    if (g_lost || !o || (o[2] >> 21) - rtti[7] >= rtti[8]) return;
    registry_lock();
    if ((g_used + g_gone + 1) * 4 > g_cap * 3 && !grow()) { g_lost = 1; l_warn("scripts of the game: no memory for the list; the engine searches as before"); }
    else {
        unsigned h = at(pair[1]), hole = ~0u;
        for (;; h++) { uint32_t v = g_slot[h & (g_cap - 1)]; if (v == pair[1]) { hole = ~0u - 1; break; } if (v == 1 && hole == ~0u) hole = h & (g_cap - 1); if (!v) { if (hole == ~0u) hole = h & (g_cap - 1); break; } }
        if (hole != ~0u - 1) { if (g_slot[hole] == 1) g_gone--; g_slot[hole] = pair[1]; g_used++; registry_time++; }
    }
    registry_unlock();
}
static void taken_away(uint32_t *o) {
    const uint32_t *rtti = UNI(const uint32_t *, 0x10b22a0u);
    if (o && !g_lost && g_cap && (o[2] >> 21) - rtti[7] < rtti[8]) {
        registry_lock();
        for (unsigned h = at((uint32_t) (uintptr_t) o);; h++) { uint32_t *v = &g_slot[h & (g_cap - 1)]; if (*v == (uint32_t) (uintptr_t) o) { *v = 1; g_used--; g_gone++; registry_time++; break; } if (!*v) break; }
        registry_unlock();
    }
    g_delete(o);
}
static void (*g_kept)(uint32_t *, int);
static void kept(uint32_t *o, int yes) { g_kept(o, yes); registry_time++; }
const uint32_t *registry_slots(unsigned *cap, unsigned *used) { *cap = g_cap; *used = g_used; return g_lost ? NULL : g_slot; }
/* is this object still the one the table of Unity gives for its number? */
int registry_listed(const uint32_t *o) {
    const uint32_t *t = *UNI(const uint32_t **, 0x1124a38u); if (!t) return 0;
    int32_t id = (int32_t) o[1]; const uint32_t *b = UNI(const uint32_t *(*)(const uint32_t *, const int32_t *), 0xe7f4cu)(t, &id);
    return (const char *) b != (const char *) (uintptr_t) t[0] + t[1] * 3 + 12 && b[2] == (uint32_t) (uintptr_t) o;
}
void registry_install(void) {
    if (!worst_hook(0x3e5320u, 0xe5902008u, 0xe7d42a1fu, (uintptr_t) &kept, &g_kept) || !worst_hook(0x3e51bcu, 0xe92d48f0u, 0xe24dd008u, (uintptr_t) &taken_away, &g_delete) || !worst_hook(0x3e4e3cu, 0xe92d47f0u, 0xe1a0a001u, (uintptr_t) &insert, &g_insert)) { g_lost = 1; l_warn("scripts of the game: the engine searches as before"); }
}
