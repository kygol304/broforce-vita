/* Debug (BRO_HEAPMAP): walks newlib's heap and logs what the blocks look like, in use and free, by size and by place.
 * The game's other threads may be allocating: a chunk that makes no sense ends the walk. */
#ifdef BRO_HEAPMAP
#include <stdint.h>
#include <malloc.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/clib.h>
#include "utils/logger.h"
void heapmap(const char *stage) {
    static const unsigned lim[] = { 256, 4096, 16384, 65536, 262144, 786432, 2200000, 0xffffffffu };
    static const char *const nm[] = { "<256", "<4K", "<16K", "<64K", "<256K", "<768K", "<2.1M", "more" };
    unsigned un[8] = {0}, ub[8] = {0}, fn[8] = {0}, fb[8] = {0};
    static char *base; static struct { unsigned small, mid, big, fre, hole; } m[256];
    void *probe = malloc(16);
    SceKernelMemBlockInfo mi = { .size = sizeof mi };
    if (!base && sceKernelGetMemBlockInfoByAddr(probe, &mi) >= 0) base = mi.mappedBase;
    free(probe);
    if (!base) return;
    sceClibMemset(m, 0, sizeof m);
    char *end = base + mallinfo().arena, *p = base;
    while (p < end - 16) {
        uint32_t s = *(uint32_t *) (p + 4) & ~7u;
        if (s < 16 || p + s > end) { l_warn("heapmap: stopped at %p, size %u, %u KB before the end", p, (unsigned) s, (unsigned) (end - p) / 1024); break; }
        int used = p + s >= end - 16 ? 0 : *(uint32_t *) (p + s + 4) & 1, k = 0, r = (p - base) >> 20;
        while (s >= lim[k]) k++;
        if (used) { un[k]++; ub[k] += s; } else { fn[k]++; fb[k] += s; }
        for (uint32_t o = 0; o < s; ) {                          /* share out by megabyte */
            uint32_t at = (uint32_t) (p - base) + o, n = (1u << 20) - (at & 0xfffff); if (n > s - o) n = s - o;
            r = at >> 20; if (r < 256) { if (!used) { m[r].fre += n; if (s > m[r].hole) m[r].hole = s; } else if (k < 3) m[r].small += n; else if (k < 5) m[r].mid += n; else m[r].big += n; }
            o += n;
        }
        p += s;
    }
    for (int k = 0; k < 8; k++) l_info("heapmap[%s] %-5s: used %6u = %6u KB, free %5u = %5u KB", stage, nm[k], un[k], ub[k] / 1024, fn[k], fb[k] / 1024);
    char line[140]; int n = 0;                                   /* one letter a megabyte: S small blocks, M medium, B big, digit = tenths free */
    for (int r = 0; r < 256 && base + ((uint32_t) r << 20) < end; r++) {
        unsigned f = m[r].fre * 10 / (1u << 20);
        line[n++] = m[r].hole >= 786432 ? '_' : f >= 2 ? '0' + (f > 9 ? 9 : f) : m[r].big > m[r].small + m[r].mid ? 'B' : m[r].small > m[r].mid ? 'S' : 'M';
        if (n == 128) { line[n] = 0; l_info("heapmap[%s] %s", stage, line); n = 0; }
    }
    line[n] = 0; l_info("heapmap[%s] %s", stage, line);
}
#endif
