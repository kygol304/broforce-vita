/*
 * Broforce, from NFH2Vita (MIT) — PS Vita loader.
 * printf family (this newlib prints "%zu" literally and does not consume the
 * argument, which shifts every later one) and allocator failure reporting.
 */
#include "reimpl/libc_ext.h"
#include "utils/logger.h"
#include "utils/memlog.h"
#include <psp2/kernel/processmgr.h>
#include "so_loader.h"

#include <psp2/kernel/clib.h>
#include <psp2/kernel/threadmgr.h>

#include <errno.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Returns fmt itself, or a copy without the z, j, t and hh modifiers. On this
 * ABI size_t and ptrdiff_t are 32 bit; char arguments are promoted anyway. */
static const char *fix(const char *fmt, char *buf, size_t n) {
    if (!fmt || (!strstr(fmt, "%") || strlen(fmt) >= n))
        return fmt;
    char *w = buf;
    int changed = 0;
    for (const char *p = fmt; *p;) {
        if (*p != '%') { *w++ = *p++; continue; }
        *w++ = *p++;
        while (*p && strchr("-+ #0123456789.*", *p)) *w++ = *p++;
        if ((*p == 'z' || *p == 't') && p[1] && strchr("diuxX", p[1])) { p++; changed = 1; }
        else if (p[0] == 'h' && p[1] == 'h') { p += 2; changed = 1; }
        if (*p) *w++ = *p++;
    }
    *w = 0;
    return changed ? buf : fmt;
}
#define FIX char _fb[2048]; fmt = fix(fmt, _fb, sizeof(_fb))

int vsnprintf_soloader(char *s, size_t n, const char *fmt, va_list ap) { FIX; return vsnprintf(s, n, fmt, ap); }
int vsprintf_soloader(char *s, const char *fmt, va_list ap) { FIX; return vsprintf(s, fmt, ap); }
int vasprintf_soloader(char **s, const char *fmt, va_list ap) { FIX; return vasprintf(s, fmt, ap); }
int snprintf_soloader(char *s, size_t n, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf_soloader(s, n, fmt, ap);
    va_end(ap);
    return r;
}
int sprintf_soloader(char *s, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsprintf_soloader(s, fmt, ap);
    va_end(ap);
    return r;
}

/* Return addresses found on the stack, as offsets into the game libraries. */
void log_stack_trace(void) {
    uint32_t mark;
    SceKernelThreadInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &info) < 0) return;
    uint32_t *top = (uint32_t *) ((uintptr_t) info.stack + info.stackSize);
    int n = 0;
    for (uint32_t *p = &mark; p < top && n < 40; p++) {
        so_module *m[2] = { &so_mod_unity, &so_mod_mono };
        for (int i = 0; i < 2; i++) {
            uint32_t off = *p - m[i]->text_base;
            if ((*p & 3) || off < 4 || off >= m[i]->text_size) continue;
            uint32_t ins = *(uint32_t *) (*p - 4);
            if ((ins & 0x0f000000) != 0x0b000000 && (ins & 0x0ffffff0) != 0x012fff30) continue;
            l_info("  stack: %s+0x%x", i ? "libmono" : "libunity", (unsigned) off);
            n++;
        }
    }
}

static void *failed(const char *fn, size_t size) {
    struct mallinfo m = mallinfo();
    l_error("%s(%u) failed, caller %p: heap arena %u KB, in use %u KB", fn, (unsigned) size,
            __builtin_return_address(0), (unsigned) m.arena / 1024, (unsigned) m.uordblks / 1024);
    static unsigned last;                       /* one report a second: the collector tries again hundreds of times */
    unsigned now = (unsigned) (sceKernelGetProcessTimeWide() / 1000000);
    if (now == last) return NULL;
    last = now;
    log_stack_trace();
    memlog("no memory");
    typedef unsigned (*fn_hs)(void); fn_hs h = (fn_hs) so_symbol(&so_mod_mono, "mono_gc_get_heap_size"), u = (fn_hs) so_symbol(&so_mod_mono, "mono_gc_get_used_size");
    if (h && u) l_info("mono heap %u KB, used %u KB", h() / 1024, u() / 1024);
    return NULL;
}
/* Large blocks the heap cannot hold in one piece (it is full of holes after a few levels) come from the system's own free
 * memory, given back as soon as they are freed. Unity's asset clean-up between levels needs 6 MB this way for a moment. */
#include <psp2/kernel/sysmem.h>
#define BIG_MIN  (32 * 1024)
#define BIG_KEEP (1024 * 1024)       /* left to the system: thread stacks */
#define BIG_N    128
static struct { void *volatile p; size_t n; SceUID id; } g_big[BIG_N];
static volatile int g_big_used;
static int big_find(const void *p) {
    if (!g_big_used || !p || ((uintptr_t) p & 0xfff)) return -1;
    for (int i = 0; i < BIG_N; i++) if (g_big[i].p == p) return i;
    return -1;
}
/* Last resort: the graphics pools often have 10 to 20 MB free (phycont and RAM are ordinary cached memory; vitaGL locks them).
 * If they are full, release first the textures of the last level, deleted but still waiting for the GPU. Then video memory: slow
 * for the processor, and without the exclusive accesses that C# locks need, so never for the C# heap, which asks through the loader; what
 * libmono itself takes with malloc is plain working memory. */
#include "config.h"
#include "reimpl/slab.h"
#include "reimpl/lzcache.h"
#define CALLER ((uintptr_t) __builtin_return_address(0))
#include <vitaGL.h>
#include <psp2/kernel/threadmgr.h>
extern void vgl_free(void *);
extern void *vgl_memalign(size_t alignment, size_t size, vglMemType type);
extern void vgl_release_deleted(void);
int g_draw_thread;
static void *pool_take(size_t n, uintptr_t caller, int quick) {
    if (!g_draw_thread) return NULL;         /* vitaGL not ready */
    for (int i = 0; i < BIG_N; i++) {
        if (!__sync_bool_compare_and_swap(&g_big[i].p, NULL, (void *) 1)) continue;
        void *base = NULL; const char *from = "";
        for (int k = 0; k < (quick ? 1 : 2) && !base; k++) {
            if (k) { from = " after releasing deleted textures"; extern int gl_here(void); if (gl_here()) vgl_release_deleted(); else sceKernelDelayThread(30000); }
            base = vgl_memalign(4096, n, VGL_MEM_PHYCONT);
            if (!base) base = vgl_memalign(4096, n, VGL_MEM_RAM);
        }
        if (!base && (caller - so_mod_mono.text_base < so_mod_mono.text_size || caller - so_mod_unity.text_base < so_mod_unity.text_size)) { base = vgl_memalign(4096, n, VGL_MEM_VRAM); from = " (video memory)"; }
        if (!base) { g_big[i].p = NULL; return NULL; }
        g_big[i].n = n; g_big[i].id = -1;
        __sync_synchronize();
        g_big[i].p = base;
        __sync_fetch_and_add(&g_big_used, 1);
        l_info("large block: %u KB from the graphics pools at %p%s", (unsigned) (n / 1024), base, from);
        return base;
    }
    return NULL;
}
static void *pool_alloc(size_t n, uintptr_t caller) { return pool_take(n, caller, 0); }
/* A large block for the engine, and nowhere a hole of that size: the full screen surfaces kept for the graphics (2 MB each, up to 8) go first. Without them, a level
 * may ask for them again and wait a little; without the block, the game stops. */
static void *last_resort(size_t n, uintptr_t caller) {
    extern unsigned char gpu_drop_one_surface(void);
    if (n < 256 * 1024 || caller - so_mod_unity.text_base >= so_mod_unity.text_size) return NULL;
    for (int i = 0; i < 8 && gpu_drop_one_surface(); i++) { void *p = pool_take(n, caller, 1); if (p) { l_warn("large block: %u KB at the cost of %d surfaces", (unsigned) n / 1024, i + 1); return p; } }
    return NULL;
}
/* The C# memory, by 2 MB at a time. Once the heap has less than 28 MB left, it grows in the graphics pools instead, where 10 to 25 MB lie unused in play: the heap is for
 * the engine, which cannot do with a refusal, however small. */
void *managed_alloc(size_t n) {
    struct mallinfo m = mallinfo();
    if (n >= 512 * 1024 && (size_t) m.uordblks + (28u << 20) > NEWLIB_HEAP_SIZE_USER) { void *p = pool_take(n, 0, 1); if (p) return p; }
    return memalign_soloader(4096, n);
}
static void *big_alloc(size_t align, size_t n, uintptr_t caller) {
    if (n < BIG_MIN || align > 4096) return NULL;
    size_t sz = (n + 0xfff) & ~(size_t) 0xfff;
    SceKernelFreeMemorySizeInfo m; memset(&m, 0, sizeof m); m.size = sizeof m;
    extern int rdcache_drop(void);
    if (sceKernelGetFreeMemorySize(&m) >= 0 && (size_t) m.size_user < sz + BIG_KEEP && rdcache_drop()) sceKernelGetFreeMemorySize(&m);
    if ((size_t) m.size_user < sz + BIG_KEEP) return pool_alloc(n, caller);
    for (int i = 0; i < BIG_N; i++) {
        if (!__sync_bool_compare_and_swap(&g_big[i].p, NULL, (void *) 1)) continue;
        void *base = NULL;
        SceUID id = sceKernelAllocMemBlock("bro_big", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, sz, NULL);
        if (id < 0 || sceKernelGetMemBlockBase(id, &base) < 0 || !base) {
            l_warn("large block: %u KB refused (0x%08x), %u KB free", (unsigned) (sz / 1024), (unsigned) id, (unsigned) m.size_user / 1024);
            if (id >= 0) sceKernelFreeMemBlock(id);
            g_big[i].p = NULL;
            return pool_alloc(n, caller);
        }
        g_big[i].n = n; g_big[i].id = id;
        __sync_synchronize();
        g_big[i].p = base;
        __sync_fetch_and_add(&g_big_used, 1);
        l_info("large block: %u KB from the system at %p, caller %p", (unsigned) (sz / 1024), base, (void *) caller);
        return base;
    }
    return NULL;
}
/* The heap is full of holes in a heavy level: 25 MB free, and no room for the single 4 MB block Unity wants for a level's tree of
 * objects, or the 2 MB its clean-up needs for a moment, which it cannot do without. One block is set aside from the start and lent
 * in pieces for such requests, the large ones from its start, the others from its end; it never goes back to the heap, which would cut it up at once and for good. The C# heap has
 * no right to it: refused, it collects and goes on. */
#define LENT (-2)
#define FROM_HEAP (-3)
#define LENDS 8
static char *g_reserve; static size_t g_reserve_n; static struct { size_t at, n; } g_lent[LENDS]; static volatile int g_reserve_lock, g_reserve_pool;
static void rlock(void) { while (__sync_lock_test_and_set(&g_reserve_lock, 1)) sceKernelDelayThread(20); }
static void runlock(void) { __sync_lock_release(&g_reserve_lock); }
#define RESERVE (9600u << 10)
static char *reserve_get(size_t n, int pool) {
    if (!pool) return memalign(4096, n);
    if (!g_draw_thread) return NULL;
    char *p = vgl_memalign(4096, n, VGL_MEM_PHYCONT);
    return p ? p : vgl_memalign(4096, n, VGL_MEM_RAM);
}
static char *reserve_take_out(size_t at_least, size_t *n, int *pool) {     /* the whole block, if nothing is lent */
    rlock();
    char *p = g_reserve_n >= at_least ? g_reserve : NULL;
    for (int i = 0; i < LENDS; i++) if (g_lent[i].n) p = NULL;
    if (p) { *n = g_reserve_n; *pool = g_reserve_pool; g_reserve = NULL; }
    runlock();
    return p;
}
static void reserve_set(char *p, size_t n, int pool) { rlock(); g_reserve_n = n; memset(g_lent, 0, sizeof g_lent); g_reserve_pool = pool; g_reserve = p; runlock(); }
/* At the start, then between two levels: take the block, or a larger one than what is left of it. */
void heap_reserve(void) {
    size_t n, had = 0; int pool = 0, old_pool = 0; char *p = NULL, *old = NULL;
    /* Lent since the last level, nearly whole, and not given back: Unity keeps it (its table of objects). It is no longer a reserve: leave it that block for good,
     * and set another one aside. */
    unsigned given = 0;                       /* said once the lock is given back: writing the log may ask for memory */
    rlock();
    { int one = -1, others = 0; for (int i = 0; i < LENDS; i++) if (g_lent[i].n) { if (!g_lent[i].at && g_lent[i].n >= g_reserve_n / 10 * 9) one = i; else others++; }
      if (g_reserve && one >= 0 && !others) for (int i = 0; i < BIG_N; i++) if (g_big[i].p == g_reserve && g_big[i].id == LENT) {
          g_big[i].id = g_reserve_pool ? -1 : FROM_HEAP; g_lent[one].n = 0; g_reserve = NULL; given = (unsigned) g_reserve_n / 1024; g_reserve_n = 0; break;
      } }
    runlock();
    if (given) l_info("heap reserve: %u KB given away for good", given);
    size_t have = g_reserve ? g_reserve_n : 0;
    if (have >= RESERVE) return;
    for (n = RESERVE; n > have && n >= 2u << 20; n -= 1u << 20)      /* the heap is cut up after a while: then from the graphics pools */
        if ((p = reserve_get(n, pool = 0)) || (p = reserve_get(n, pool = 1))) break;
    if (!p) { l_warn("heap reserve: %s", have ? "left as it is" : "no room"); return; }
    if (g_reserve && !(old = reserve_take_out(0, &had, &old_pool))) { if (pool) vgl_free(p); else free(p); return; }     /* a piece is lent */
    reserve_set(p, n, pool);
    if (old) { if (old_pool) vgl_free(old); else free(old); }
    l_info("heap reserve: %u KB%s", (unsigned) n / 1024, pool ? " from the graphics pools" : "");
}
/* For the picture of the game itself, which vitaGL allocates: give up what it needs, and keep the rest. The last 2 MB stay: the
 * clean-up at the end of the level cannot do without them. */
int heap_reserve_spend(size_t n) {
    size_t had; int pool; char *p = reserve_take_out(n + 65536 + (2u << 20), &had, &pool);
    if (!p) return 0;
    if (pool) vgl_free(p); else free(p);
    size_t left = (had - n - 65536) & ~(size_t) 0xfff;
    p = reserve_get(left, pool);
    if (p) reserve_set(p, left, pool);
    l_warn("heap reserve spent on %u KB, %u KB left", (unsigned) (n / 1024), p ? (unsigned) (left / 1024) : 0);
    return 1;
}
static void reserve_back(const void *p) {
    rlock();
    for (int i = 0; i < LENDS; i++) if (g_lent[i].n && g_reserve + g_lent[i].at == p) g_lent[i].n = 0;
    runlock();
}
static int reserve_free_at(size_t at, size_t n) {
    if (at > g_reserve_n || n > g_reserve_n - at) return 0;       /* a negative place is a very large one */
    for (int i = 0; i < LENDS; i++) if (g_lent[i].n && at < g_lent[i].at + g_lent[i].n && g_lent[i].at < at + n) return 0;
    return 1;
}
static void *reserve_lend(size_t n, uintptr_t caller) {
    if (n < BIG_MIN || n > 16u << 20 || (caller - so_mod_mono.text_base >= so_mod_mono.text_size && caller - so_mod_unity.text_base >= so_mod_unity.text_size)) return NULL;
    size_t sz = (n + 0xfff) & ~(size_t) 0xfff;
    char *p = NULL;
    rlock();
    int slot = -1, low = n >= 1u << 20;
    for (int i = 0; i < LENDS; i++) if (!g_lent[i].n) slot = i;
    if (g_reserve && slot >= 0) for (int i = -1; i < LENDS && !p; i++) {      /* against one end, or against a piece already lent */
        if (i >= 0 && !g_lent[i].n) continue;
        size_t at = low ? (i < 0 ? 0 : g_lent[i].at + g_lent[i].n) : (i < 0 ? g_reserve_n : g_lent[i].at) - sz;
        if (!reserve_free_at(at, sz)) continue;
        g_lent[slot].at = at; g_lent[slot].n = sz; p = g_reserve + at;
    }
    runlock();
    if (!p) return NULL;
    for (int i = 0; i < BIG_N; i++) {
        if (!__sync_bool_compare_and_swap(&g_big[i].p, NULL, (void *) 1)) continue;
        g_big[i].n = n; g_big[i].id = LENT;
        __sync_synchronize();
        g_big[i].p = p;
        __sync_fetch_and_add(&g_big_used, 1);
        l_info("large block: %u KB lent from the reserve, caller %p", (unsigned) (n / 1024), (void *) caller);
        return p;
    }
    reserve_back(p);
    return NULL;
}
static void big_free(int i) {
    SceUID id = g_big[i].id; void *p = g_big[i].p;
    if (id == LENT) { g_big[i].p = NULL; __sync_fetch_and_sub(&g_big_used, 1); __sync_synchronize(); reserve_back(p); return; }
    g_big[i].p = NULL;
    __sync_fetch_and_sub(&g_big_used, 1);
    if (id == FROM_HEAP) free(p); else if (id < 0) vgl_free(p); else sceKernelFreeMemBlock(id);
}
static char *_newlib_heap_base, *_newlib_heap_end;
static int foreign(const char *fn, const void *p) {
    if (!_newlib_heap_end) {
        static char *volatile probe; probe = malloc(16);
        SceKernelMemBlockInfo mi; memset(&mi, 0, sizeof mi); mi.size = sizeof mi;
        if (sceKernelGetMemBlockInfoByAddr(probe, &mi) >= 0) { _newlib_heap_base = mi.mappedBase; _newlib_heap_end = (char *) mi.mappedBase + mi.mappedSize; }
        else _newlib_heap_end = (char *) -1;
        l_info("heap: %p-%p", _newlib_heap_base, _newlib_heap_end);
        free(probe);
    }
    if (!p || ((const char *) p >= _newlib_heap_base && (const char *) p < _newlib_heap_end)) return 0;
    l_error("%s(%p): not a block of the heap (%p-%p), caller %p", fn, p, _newlib_heap_base, _newlib_heap_end, __builtin_return_address(0));
    for (int i = 0; i < BIG_N; i++) if (g_big[i].p) l_info("  large block %p + %u", g_big[i].p, (unsigned) g_big[i].n);
    log_stack_trace();
    return 1;
}
void free_soloader(void *p) { if (slab_owns(p)) { extern uintptr_t slab_by; slab_by = CALLER; slab_free(p); return; } int i = big_find(p); if (i >= 0) big_free(i); else if (!foreign("free", p)) free(p); }
#ifdef BRO_ROOTS
static void trace_mono(size_t n, uintptr_t caller) {
    if (n < 1024 * 1024 || caller - so_mod_mono.text_base >= so_mod_mono.text_size) return;
    typedef unsigned (*fn_hs)(void); static fn_hs h, u;
    if (!h) { h = (fn_hs) so_symbol(&so_mod_mono, "mono_gc_get_heap_size"); u = (fn_hs) so_symbol(&so_mod_mono, "mono_gc_get_used_size"); }
    l_info("mono grows: +%u KB, heap %u KB, used %u KB", (unsigned) n / 1024, h() / 1024, u() / 1024);
    log_stack_trace();
}
#else
#define trace_mono(n, c) ((void) 0)
#endif
void *malloc_soloader(size_t n) { trace_mono(n, (uintptr_t) __builtin_return_address(0)); void *p = slab_alloc(n); if (p) return p; p = malloc(n); if (!p && lzcache_drop("memory")) p = malloc(n); if (!p) p = big_alloc(8, n, CALLER); if (!p) p = reserve_lend(n, CALLER); if (!p) p = last_resort(n, CALLER); return p ? p : failed("malloc", n); }
void *calloc_soloader(size_t a, size_t b) {
    void *p; size_t n;
    if (!__builtin_mul_overflow(a, b, &n) && (p = slab_alloc(n))) return memset(p, 0, n);
    p = calloc(a, b);
    if (!p && lzcache_drop("memory")) p = calloc(a, b);
    if (!p && !__builtin_mul_overflow(a, b, &n) && (p = big_alloc(8, n, (uintptr_t) __builtin_return_address(0)))) memset(p, 0, n);
    if (!p && !__builtin_mul_overflow(a, b, &n) && (p = reserve_lend(n, CALLER))) memset(p, 0, n);
    return p ? p : failed("calloc", a * b);
}
void *memalign_soloader(size_t a, size_t n) { void *p = a <= 8 ? slab_alloc(n) : NULL; if (p) return p; p = memalign(a, n); if (!p && lzcache_drop("memory")) p = memalign(a, n); if (!p) p = big_alloc(a, n, CALLER); if (!p && a <= 4096) p = reserve_lend(n, CALLER); if (!p && a <= 4096) p = last_resort(n, CALLER); return p ? p : failed("memalign", n); }
void *realloc_soloader(void *o, size_t n) {
    if (!o) return malloc_soloader(n);
    if (slab_owns(o)) {
        size_t has = slab_size(o);
        if (!n) { slab_free(o); return NULL; }
        if (n <= has && n > has / 2) return o;
        void *p = malloc_soloader(n);
        if (p) { memcpy(p, o, n < has ? n : has); slab_free(o); }
        return p;
    }
    int i = big_find(o);
    if (i < 0) {
        if (foreign("realloc", o)) return NULL;
        void *p = realloc(o, n);
        if (!p && n && lzcache_drop("memory")) p = realloc(o, n);
        if (p || !n) return p;
        if (o && ((p = big_alloc(8, n, CALLER)) || (p = reserve_lend(n, CALLER)))) { size_t old = malloc_usable_size(o); memcpy(p, o, old < n ? old : n); free(o); return p; }
        return failed("realloc", n);
    }
    if (!n) { big_free(i); return NULL; }
    void *p = malloc(n); if (!p && lzcache_drop("memory")) p = malloc(n); if (!p) p = big_alloc(8, n, (uintptr_t) __builtin_return_address(0));
    if (!p) p = reserve_lend(n, CALLER);
    if (!p) return failed("realloc", n);
    memcpy(p, o, g_big[i].n < n ? g_big[i].n : n);
    big_free(i);
    return p;
}
