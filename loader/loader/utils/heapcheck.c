/*
 * Broforce Vita loader. Debug builds with -DBRO_HEAPCHECK=ON only: finds who writes past a malloc block.
 * Every block from malloc/calloc/realloc/memalign gets 16 guard bytes at its end.
 */
#ifdef BRO_HEAPCHECK
#include <malloc.h>
#include <stdint.h>
#include <string.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/threadmgr.h>

#define N (1u << 18)
#define GUARD 16
#define DEAD ((void *) 1)
static struct { void *p; uint32_t n; void *who; } g_t[N];
static volatile int g_lock;
static uint32_t g_bad;
#define Q 2048                       /* freed blocks kept a while */
static struct { void *p; uint32_t n; void *who; } g_q[Q];
static unsigned g_qi;

void *__real_malloc(size_t n);
void *__real_realloc(void *p, size_t n);
void *__real_memalign(size_t a, size_t n);
void __real_free(void *p);

static void lock(void) { while (__sync_lock_test_and_set(&g_lock, 1)) sceKernelDelayThread(50); }
static void unlock(void) { __sync_lock_release(&g_lock); }
static uint32_t slot(void *p) { return ((uintptr_t) p >> 3) * 2654435761u >> 14; }

static void add(void *p, size_t n, void *who) {
    memset((char *) p + n, 0xA5, GUARD);
    lock();
    for (uint32_t i = slot(p), k = 0; k < N; k++, i = (i + 1) % N)
        if (!g_t[i].p || g_t[i].p == DEAD) { g_t[i].who = who; g_t[i].n = n; g_t[i].p = p; break; }
    unlock();
}
static int bad(uint32_t i) {
    const uint8_t *e = (uint8_t *) g_t[i].p + g_t[i].n;
    for (int k = 0; k < GUARD; k++) if (e[k] != 0xA5) return 1;
    return 0;
}
static void report(uint32_t i, const char *where) {
    const uint32_t *e = (uint32_t *) (((uintptr_t) g_t[i].p + g_t[i].n + 3) & ~3u);
    sceClibPrintf("HEAPCHECK overrun: block %p size %u allocated from %p, seen at %s, after: %08x %08x %08x\n",
                  g_t[i].p, (unsigned) g_t[i].n, g_t[i].who, where, (unsigned) e[0], (unsigned) e[1], (unsigned) e[2]);
    g_bad++;
}
void heapcheck_all(const char *where) {
    if (g_bad > 20) return;
    lock();
    for (uint32_t i = 0; i < N; i++)
        if (g_t[i].p && g_t[i].p != DEAD && bad(i)) { report(i, where); memset((char *) g_t[i].p + g_t[i].n, 0xA5, GUARD); }
    unlock();
}
static uint32_t del(void *p, const char *where, void *who) {
    uint32_t n = ~0u;
    lock();
    for (uint32_t i = slot(p), k = 0; k < N && g_t[i].p; k++, i = (i + 1) % N)
        if (g_t[i].p == p) { if (bad(i)) report(i, where); n = g_t[i].n; g_t[i].p = DEAD; break; }
    unlock();
    (void) who;
    return n;
}
void *__wrap_malloc(size_t n) {
    void *p = __real_malloc(n + GUARD);
    if (p) { memset(p, 0xCD, n); add(p, n, __builtin_return_address(0)); }
    return p;
}
void *__wrap_calloc(size_t a, size_t b) {
    void *p = __real_malloc(a * b + GUARD);
    if (p) { memset(p, 0, a * b); add(p, a * b, __builtin_return_address(0)); }
    return p;
}
void *__wrap_memalign(size_t a, size_t n) {
    void *p = __real_memalign(a, n + GUARD);
    if (p) add(p, n, __builtin_return_address(0));
    return p;
}
void __wrap_free(void *p) {
    if (!p) return;
    uint32_t n = del(p, "free", __builtin_return_address(0));
    if (n == ~0u) {
        for (int i = 0; i < Q; i++)
            if (g_q[i].p == p) {
                sceClibPrintf("HEAPCHECK double free: %p size %u, first by %p, again by %p\n", p, (unsigned) g_q[i].n, g_q[i].who, __builtin_return_address(0));
                return;
            }
        __real_free(p);          /* strdup and friends: allocated inside newlib */
        return;
    }
    memset(p, 0xDD, n);
    lock();
    unsigned i = g_qi++ % Q;
    void *old = g_q[i].p;
    uint32_t on = g_q[i].n;
    void *ow = g_q[i].who;
    g_q[i].p = p; g_q[i].n = n; g_q[i].who = __builtin_return_address(0);
    unlock();
    if (old) {
        for (uint32_t k = 0; k < on; k++)
            if (((uint8_t *) old)[k] != 0xDD) {
                sceClibPrintf("HEAPCHECK write after free: block %p size %u at +%u, freed by %p\n", old, (unsigned) on, (unsigned) k, ow);
                break;
            }
        __real_free(old);
    }
}
void *__wrap_realloc(void *p, size_t n) {
    if (!p) return __wrap_malloc(n);
    del(p, "realloc", __builtin_return_address(0));
    void *q = __real_realloc(p, n + GUARD);
    if (q) add(q, n, __builtin_return_address(0));
    return q;
}
#endif

#ifdef BRO_GPUCHECK
/* Same idea for vitaGL's own pools (textures, buffers). */
#include <malloc.h>
#include <stdint.h>
#include <string.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/threadmgr.h>
#define GN 32768
#define GG 64
static struct { uint8_t *p; uint32_t n; void *who; } g_g[GN];
static volatile int g_gl;
static uint32_t g_gmax;
static int g_reports;
void *__real_vgl_malloc(size_t n, int type);
void *__real_vgl_calloc(size_t a, size_t n, int type);
void *__real_vgl_memalign(size_t a, size_t n, int type);
void *__real_vgl_realloc(void *p, size_t n);
void __real_vgl_free(void *p);
size_t __real_vgl_malloc_usable_size(void *p);
static void gl_lock(void) { while (__sync_lock_test_and_set(&g_gl, 1)) sceKernelDelayThread(50); }
static void gl_unlock(void) { __sync_lock_release(&g_gl); }
static void gadd(void *p, size_t n, void *who) {
    memset((char *) p + n, 0xA5, GG);
    gl_lock();
    for (uint32_t i = 0; i < GN; i++)
        if (!g_g[i].p) { g_g[i].p = p; g_g[i].n = n; g_g[i].who = who; if (i >= g_gmax) g_gmax = i + 1; break; }
    gl_unlock();
}
static int gfind(void *p) { for (uint32_t i = 0; i < g_gmax; i++) if (g_g[i].p == p) return i; return -1; }
static void gcheck(uint32_t i, const char *where) {
    const uint8_t *e = g_g[i].p + g_g[i].n;
    for (int k = 0; k < GG; k++)
        if (e[k] != 0xA5) {
            if (g_reports++ < 20)
                sceClibPrintf("GPUCHECK overrun: block %p size %u allocated from %p, +%d, seen at %s, called from %p\n", g_g[i].p, (unsigned) g_g[i].n, g_g[i].who, k, where, __builtin_return_address(0));
            memset(g_g[i].p + g_g[i].n, 0xA5, GG);
            break;
        }
}
void gpucheck_all(const char *where) {
    gl_lock();
    for (uint32_t i = 0; i < g_gmax; i++) if (g_g[i].p) gcheck(i, where);
    gl_unlock();
}
/* Freed blocks wait here, filled with 0xDD, to catch writes after free. */
#define QN 512
static struct { uint8_t *p; uint32_t n; void *who, *freer; } g_q[QN];
static int g_qi;
static uint32_t g_qbytes;
static void qdrop(int k) {
    uint32_t bad = 0, first = 0, last = 0;
    for (uint32_t i = 0; i < g_q[k].n; i++)
        if (g_q[k].p[i] != 0xDD) { if (!bad) first = i; last = i; bad++; }
    if (bad && g_reports++ < 40)
        sceClibPrintf("GPUCHECK written after free: block %p size %u alloc %p freed %p, %u bytes from +%u to +%u, first %02x\n", g_q[k].p, (unsigned) g_q[k].n, g_q[k].who, g_q[k].freer, (unsigned) bad, (unsigned) first, (unsigned) last, g_q[k].p[first]);
    g_qbytes -= g_q[k].n;
    __real_vgl_free(g_q[k].p);
    g_q[k].p = NULL;
}
static void qadd(void *p, uint32_t n, void *who, void *freer) {
    memset(p, 0xDD, n);
    if (g_q[g_qi].p) qdrop(g_qi);
    g_q[g_qi].p = p; g_q[g_qi].n = n; g_q[g_qi].who = who; g_q[g_qi].freer = freer;
    g_qbytes += n; g_qi = (g_qi + 1) % QN;
    for (int k = 0; k < QN && g_qbytes > 24 * 1024 * 1024; k++) { int j = (g_qi + k) % QN; if (g_q[j].p) qdrop(j); }
}
void *__wrap_vgl_malloc(size_t n, int type) { void *p = __real_vgl_malloc(n + GG, type); if (p) gadd(p, n, __builtin_return_address(0)); return p; }
void *__wrap_vgl_calloc(size_t a, size_t n, int type) { void *p = __real_vgl_calloc(1, a * n + GG, type); if (p) gadd(p, a * n, __builtin_return_address(0)); return p; }
void *__wrap_vgl_memalign(size_t a, size_t n, int type) { void *p = __real_vgl_memalign(a, n + GG, type); if (p) gadd(p, n, __builtin_return_address(0)); return p; }
void __wrap_vgl_free(void *p) {
    if (!p) return;
    gl_lock();
    int i = gfind(p);
    if (i >= 0) {
        gcheck(i, "free"); g_g[i].p = NULL;
        qadd(p, g_g[i].n, g_g[i].who, __builtin_return_address(0));
        gl_unlock();
        return;
    }
    gl_unlock();
    if (i < 0 && g_reports++ < 20) sceClibPrintf("GPUCHECK free of unknown block %p from %p\n", p, __builtin_return_address(0));
    __real_vgl_free(p);
}
void *__wrap_vgl_realloc(void *p, size_t n) {
    gl_lock();
    int i = p ? gfind(p) : -1;
    if (i >= 0) { gcheck(i, "realloc"); g_g[i].p = NULL; }
    gl_unlock();
    void *q = __real_vgl_realloc(p, n + GG);
    if (q) gadd(q, n, __builtin_return_address(0));
    return q;
}
size_t __wrap_vgl_malloc_usable_size(void *p) {
    gl_lock();
    int i = gfind(p);
    size_t n = i >= 0 ? g_g[i].n : 0;
    gl_unlock();
    return i >= 0 ? n : __real_vgl_malloc_usable_size(p);
}
#endif
