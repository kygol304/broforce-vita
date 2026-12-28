/*
 * memlog.c -- log free memory and newlib heap figures at named stages.
 *
 * Gate 1 asks for free memory at every stage so the real numbers on hardware
 * can guide the Phase 3+ heap decisions (JIT pool, GC heap, newlib heap).
 * sceKernelGetFreeMemorySize reports the kernel's current free block bytes
 * per memory class; mallinfo reports this process's newlib heap usage.
 */

#include "utils/memlog.h"
#include "utils/logger.h"

#include <psp2/kernel/sysmem.h>
#include <malloc.h>
#include <stddef.h>
#include <string.h>
#include <vitaGL.h>

/* What vitaGL uses for textures and buffers: now / most so far / total. */
extern int vgl_mem_used[], vgl_mem_peak[];
#ifdef BRO_SPILL
#include <psp2/kernel/processmgr.h>
extern void (*vgl_spill_hook)(size_t size, void *caller);
static void spill(size_t size, void *caller) {
    static struct { void *c; unsigned n, b; } t[32]; static unsigned k;
    for (int i = 0; i < 32; i++) if (!t[i].c || t[i].c == caller) { t[i].c = caller; t[i].n++; t[i].b += size; break; }
    if (++k % 50 == 0) for (int i = 0; i < 32 && t[i].c; i++) l_info("spill: caller %p, %u blocks, %u KB", t[i].c, t[i].n, t[i].b / 1024);
}
#endif
extern GLboolean (*vgl_fail_hook)(size_t size, void *caller);
static GLboolean gpu_failed(size_t size, void *caller) {
    extern int heap_reserve_spend(size_t n);
    /* The picture of the game itself, or a very large texture: the one of the world map, all black without it. */
    extern int lzcache_drop(const char *); if (lzcache_drop("graphics memory")) return GL_TRUE;
    if ((size == 960 * 544 * 4 || size >= 4u << 20) && heap_reserve_spend(size)) return GL_TRUE;
    static int n; if (++n > 40) return GL_FALSE;
#define F(t) (int) ((vglMemTotal(t) - vgl_mem_used[t]) / 1024)
    l_warn("graphics block of %u KB refused (free, in pieces: vram %d, ram %d, phycont %d KB), caller %p", (unsigned) size / 1024, F(VGL_MEM_VRAM), F(VGL_MEM_RAM), F(VGL_MEM_PHYCONT), caller);
#undef F
    return GL_FALSE;
}
static void gpulog(const char *stage) {
    if (!vglMemTotal(VGL_MEM_VRAM)) return;       /* not started yet */
    vgl_fail_hook = gpu_failed;
#ifdef BRO_SPILL
    vgl_spill_hook = spill;
    extern int vgl_prof_on; extern struct vgl_prof { void *p, *caller; int size; unsigned char type; } vgl_prof[8192];
    { static struct { void *c; int t, n, b; } a[64]; memset(a, 0, sizeof a);
      for (int i = 0; i < 8192; i++) if (vgl_prof[i].p) for (int j = 0; j < 64; j++) if (!a[j].n || (a[j].c == vgl_prof[i].caller && a[j].t == vgl_prof[i].type)) {
          a[j].c = vgl_prof[i].caller; a[j].t = vgl_prof[i].type; a[j].n++; a[j].b += vgl_prof[i].size; break; }
      for (int j = 0; j < 64 && a[j].n; j++) if (a[j].b > 200000) l_info("pool: caller %p type %d: %d blocks %d KB", a[j].c, a[j].t, a[j].n, a[j].b / 1024); }
#endif
    { extern int vgl_top_up_surfaces(int); l_info("gpu[%s]: %d surfaces set aside", stage, vgl_top_up_surfaces(0)); }
#define K(t) vgl_mem_used[t] / 1024, vgl_mem_peak[t] / 1024, (int) (vglMemTotal(t) / 1024)
    l_info("gpu[%s]: vram=%d/%d/%dKB ram=%d/%d/%dKB phycont=%d/%d/%dKB", stage, K(VGL_MEM_VRAM), K(VGL_MEM_RAM), K(VGL_MEM_PHYCONT));
#undef K
    extern int vgl_ext_bytes, vgl_ext_count, vgl_forced_gc, vgl_alloc_failed;
    l_info("gpu[%s]: spilled to the heap so far %d blocks %d KB, forced drains %d, failures %d", stage, vgl_ext_count, vgl_ext_bytes / 1024, vgl_forced_gc, vgl_alloc_failed);
    extern int vgl_vbo_bytes, vgl_pool_peak; int vgl_texture_usage(int *bytes); int b[8] = {0}, n = vgl_texture_usage(b);
    l_info("gpu[%s]: %d textures: vram=%d ram=%d phycont=%d heap=%d KB | buffers=%d KB, per frame %d KB at most", stage, n, b[VGL_MEM_VRAM] / 1024, b[VGL_MEM_RAM] / 1024, b[VGL_MEM_PHYCONT] / 1024, b[VGL_MEM_EXTERNAL] / 1024, vgl_vbo_bytes / 1024, vgl_pool_peak / 1024);
}

void memlog(const char *stage) {
    SceKernelFreeMemorySizeInfo fi = { .size = sizeof(fi) };
    int r = sceKernelGetFreeMemorySize(&fi);
    struct mallinfo mi = mallinfo();
    if (r >= 0) {
        l_info("mem[%s]: free_user=%uKB free_cdram=%uKB free_phycont=%uKB | newlib arena=%uKB used=%uKB free=%uKB",
               stage,
               (unsigned) (fi.size_user / 1024),
               (unsigned) (fi.size_cdram / 1024),
               (unsigned) (fi.size_phycont / 1024),
               (unsigned) (mi.arena / 1024),
               (unsigned) (mi.uordblks / 1024),
               (unsigned) (mi.fordblks / 1024));
    } else {
        l_warn("mem[%s]: sceKernelGetFreeMemorySize failed 0x%08x | newlib arena=%uKB used=%uKB free=%uKB",
               stage, (unsigned) r,
               (unsigned) (mi.arena / 1024),
               (unsigned) (mi.uordblks / 1024),
               (unsigned) (mi.fordblks / 1024));
    }
    { extern unsigned slab_pages, slab_used, slab_empty; l_info("mem[%s]: small blocks %u KB in %u KB of pages, %u KB empty", stage, slab_used / 1024, slab_pages * 32, slab_empty * 32); }
    gpulog(stage);
#ifdef BRO_HEAPMAP
    { extern void heapmap(const char *); if (strcmp(stage, "frame")) heapmap(stage); }
#endif
}
