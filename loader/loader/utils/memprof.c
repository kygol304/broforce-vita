/* Debug builds with -DBRO_MEMPROF=ON only: who holds the heap. Every live block is counted under the libunity/libmono
 * return addresses found on the stack when it was allocated. Written to memprof-<n>.txt, read by scripts/memoire.py. */
#ifdef BRO_MEMPROF
#include "config.h"
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/threadmgr.h>
#include <so_util/so_util.h>
uintptr_t pthr_stack_end(void);
extern so_module so_mod_mono, so_mod_unity;
#define N (1u << 20)
#define S 65536
#define D 12
static struct { uint32_t p; uint32_t sig; } g_t[N];
static struct { uint32_t h, bytes, count; uint32_t a[D]; } g_s[S + 1];   /* last: no room */
static volatile int g_l;
void *__real_malloc(size_t n);
void *__real_calloc(size_t a, size_t n);
void *__real_realloc(void *p, size_t n);
void *__real_memalign(size_t a, size_t n);
void __real_free(void *p);
static void lock(void) { while (__sync_lock_test_and_set(&g_l, 1)) sceKernelDelayThread(50); }
static void unlock(void) { __sync_lock_release(&g_l); }
static uint32_t slot(void *p) { return ((uintptr_t) p >> 3) * 2654435761u >> 12; }
static int ret(uint32_t v) {
    if (v & 3) return 0;
    const so_module *m = v >= so_mod_unity.text_base && v < so_mod_unity.text_base + so_mod_unity.text_size ? &so_mod_unity :
                         v >= so_mod_mono.text_base && v < so_mod_mono.text_base + so_mod_mono.text_size ? &so_mod_mono : NULL;
    if (!m || v <= m->text_base + 4) return 0;
    uint32_t w = ((uint32_t *) (uintptr_t) v)[-1];
    return (w & 0x0f000000u) == 0x0b000000u || (w & 0xfe000000u) == 0xfa000000u || (w & 0x0ffffff0u) == 0x012fff30u;
}
static const uint32_t g_r[][2] = {{0xdd64c,0xdd6a4}, {0xdd740,0xdd894}, {0xef1c8,0xef200}, {0x11b334,0x11b478}, {0x1921b8,0x192228}, {0x1af9b0,0x1afa24}, {0x1c3e04,0x1c4060}, {0x2cc148,0x2cc244}, {0x2d3ee4,0x2d3f10}, {0x2f1ea8,0x2f1f2c}, {0x35561c,0x355664}, {0x3557c0,0x355934}, {0x355950,0x356a7c}, {0x356a80,0x356bb0}, {0x356c00,0x356d0c}, {0x356d78,0x357194}, {0x3571b0,0x357230}, {0x357268,0x358490}, {0x3586ec,0x358c54}, {0x359758,0x359c48}, {0x359c68,0x35a038}, {0x35a094,0x35a0a0}, {0x35a3f0,0x35a44c}, {0x35a464,0x35a4c8}, {0x35a7fc,0x35a830}};
static int alloc_fn(uint32_t v) {      /* inside an allocator of libunity (table above) or Mono's g_malloc family */
    if (v >= so_mod_mono.load_addr + 0x2a46e8u && v < so_mod_mono.load_addr + 0x2a4a00u) return 1;
    if (v < so_mod_unity.text_base || v >= so_mod_unity.text_base + so_mod_unity.text_size) return 0;
    v -= so_mod_unity.load_addr;
    for (unsigned i = 0; i < sizeof g_r / sizeof g_r[0]; i++) if (v >= g_r[i][0] && v < g_r[i][1]) return 1;
    return 0;
}
static void add(void *p, uint32_t *sp) {
    uint32_t a[D] = { 0 }, h = 2166136261u, end = pthr_stack_end(); int n = 0, from = 0;
    for (int i = 0; i < 110 && (uint32_t) (sp + i) < end; i++) if (ret(sp[i]) && alloc_fn(sp[i])) from = i + 1;
    for (int i = from; i < from + 200 && n < D && (uint32_t) (sp + i) < end; i++) if (ret(sp[i])) { a[n++] = sp[i]; if (n <= 2) h = (h ^ sp[i]) * 16777619u; }
    uint32_t bytes = malloc_usable_size(p) + 8;
    lock();
    uint32_t s = h % S, k = 0;
    while (g_s[s].count | g_s[s].h) { if (g_s[s].h == h) break; if (++k == 100) { s = S; break; } s = (s + 1) % S; }
    if (s < S && !g_s[s].h) { g_s[s].h = h; memcpy(g_s[s].a, a, sizeof a); }
    g_s[s].bytes += bytes; g_s[s].count++;
    for (uint32_t i = slot(p), c = 0; c < N; c++, i = (i + 1) % N) if (!g_t[i].p) { g_t[i].sig = s; g_t[i].p = (uint32_t) p; break; }
    unlock();
}
static void del(void *p) {
    uint32_t bytes = malloc_usable_size(p) + 8;
    lock();
    for (uint32_t i = slot(p), c = 0; c < N && g_t[i].p; c++, i = (i + 1) % N)
        if (g_t[i].p == (uint32_t) p) {
            g_s[g_t[i].sig].bytes -= bytes; g_s[g_t[i].sig].count--;
            for (uint32_t j = i;;) {              /* close the gap, so searches stay short */
                g_t[i].p = 0;
                do { j = (j + 1) % N; if (!g_t[j].p) goto done; } while (((j - slot((void *) g_t[j].p)) % N) < ((j - i) % N));
                g_t[i] = g_t[j]; i = j;
            }
        }
done:
    unlock();
}
void memprof_dump(const char *why) {
    static int n;
    char b[320];
    if (n >= 8) return;
    sceClibSnprintf(b, sizeof b, DATA_PATH "memprof-%d.txt", n++);
    SceUID f = sceIoOpen(b, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (f < 0) return;
    sceIoWrite(f, b, sceClibSnprintf(b, sizeof b, "# %s libmono=0x%x libunity=0x%x\n", why, (unsigned) so_mod_mono.load_addr, (unsigned) so_mod_unity.load_addr));
    for (int i = 0; i <= S; i++)
        if (g_s[i].bytes > 1024) {
            int k = sceClibSnprintf(b, sizeof b, "%u %u", (unsigned) g_s[i].bytes, (unsigned) g_s[i].count);
            for (int j = 0; j < D && g_s[i].a[j]; j++) k += sceClibSnprintf(b + k, sizeof b - k, " %x", (unsigned) g_s[i].a[j]);
            b[k++] = '\n';
            sceIoWrite(f, b, k);
        }
    sceIoClose(f);
}
#define SP ((uint32_t *) __builtin_frame_address(0))
static void *fail(void *p, size_t n) { static int once; if (!p && n && !once++) memprof_dump("first failure"); return p; }
void *__wrap_malloc(size_t n) { void *p = __real_malloc(n); if (p) add(p, SP); return fail(p, n); }
void *__wrap_calloc(size_t a, size_t n) { void *p = __real_malloc(a * n); if (p) { memset(p, 0, a * n); add(p, SP); } return fail(p, a * n); }
void *__wrap_memalign(size_t a, size_t n) { void *p = __real_memalign(a, n); if (p) add(p, SP); return fail(p, n); }
void *__wrap_realloc(void *p, size_t n) { if (p) del(p); void *q = __real_realloc(p, n); if (q) add(q, SP); else if (p && n) add(p, SP); return fail(q, n); }
void __wrap_free(void *p) { if (!p) return; del(p); __real_free(p); }
#endif
