/* rdcache.c -- keeps the pieces of the asset bundles read last.
 * Unity remembers a single unpacked block per bundle: when a load jumps from object to object it reads the same blocks again and again
 * (194 MB read before the main menu, 0.9 MB of one bundle read 130 times over). About 3 ms each on the console's card.
 * 6 MB of the system's free memory, given back as soon as the game asks for a large block (big_alloc, libc_ext.c) and taken again
 * at a later load when there is room. Pages of 8 KB, the least recently used one is replaced. */
#include "reimpl/rdcache.h"
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include "utils/logger.h"

#define PAGE   8192
#define PAGES  736                     /* 5.75 MB, the rest of the block holds what a disk read brings */
#define SPAN   32                      /* pages read at once at most: 256 KB */
#define TOTAL  ((PAGES + SPAN) * PAGE)
#define HASH   1024
#define AHEAD  4                       /* pages read at least: 32 KB. More pushes useful ones out (simulated on two recorded sessions) */
#define LEFT   (1536 * 1024)           /* left to the system: thread stacks */

typedef struct { uint32_t file, page; int len; short next, older, newer; } entry;
static entry g_e[PAGES];
static short g_hash[HASH], g_oldest, g_newest;
static uint8_t *g_mem;
static SceUID g_id = -1;
static SceKernelLwMutexWork g_lock;
static volatile int g_ready;
unsigned rdcache_hits, rdcache_reads, rdcache_kb;

static void lock(void) { sceKernelLockLwMutex(&g_lock, 1, NULL); }
static void unlock(void) { sceKernelUnlockLwMutex(&g_lock, 1); }
void rdcache_init(void) { if (!g_ready && sceKernelCreateLwMutex(&g_lock, "bro_rdcache", 0, 0, NULL) >= 0) g_ready = 1; }

static unsigned slot(uint32_t file, uint32_t page) { return (file ^ page * 2654435761u >> 7) % HASH; }
static void list_out(int i) {
    entry *e = &g_e[i];
    if (e->older >= 0) g_e[e->older].newer = e->newer; else g_oldest = e->newer;
    if (e->newer >= 0) g_e[e->newer].older = e->older; else g_newest = e->older;
}
static void list_new(int i) {
    g_e[i].older = g_newest; g_e[i].newer = -1;
    if (g_newest >= 0) g_e[g_newest].newer = i; else g_oldest = i;
    g_newest = i;
}
static int find(uint32_t file, uint32_t page) {
    for (int i = g_hash[slot(file, page)]; i >= 0; i = g_e[i].next) if (g_e[i].file == file && g_e[i].page == page) return i;
    return -1;
}
static int take(uint32_t file, uint32_t page) {          /* the oldest page changes hands */
    int i = g_oldest;
    entry *e = &g_e[i];
    if (e->len >= 0) {
        short *p = &g_hash[slot(e->file, e->page)];
        while (*p != i) p = &g_e[*p].next;
        *p = e->next;
    }
    list_out(i); list_new(i);
    e->file = file; e->page = page;
    short *h = &g_hash[slot(file, page)];
    e->next = *h; *h = i;
    return i;
}

/* lock held */
static unsigned now_s(void) { return (unsigned) (sceKernelGetProcessTimeWide() / 1000000); }
static unsigned g_dropped;               /* second of the last time the memory was given back */
static int have_memory(void) {
    if (g_mem) return 1;
    unsigned now = now_s();
    if (g_dropped && now < g_dropped + 15) return 0;      /* the game is short of memory: not back and forth */
    SceKernelFreeMemorySizeInfo m; memset(&m, 0, sizeof m); m.size = sizeof m;
    if (sceKernelGetFreeMemorySize(&m) < 0 || m.size_user < TOTAL + (g_dropped ? 2 * LEFT : LEFT)) return 0;
    void *base = NULL;
    g_id = sceKernelAllocMemBlock("bro_rdcache", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, TOTAL, NULL);
    if (g_id < 0) return 0;
    if (sceKernelGetMemBlockBase(g_id, &base) < 0 || !base) { sceKernelFreeMemBlock(g_id); g_id = -1; return 0; }
    memset(g_hash, 0xff, sizeof g_hash);
    g_oldest = g_newest = -1;
    for (int i = 0; i < PAGES; i++) { g_e[i].len = -1; list_new(i); }
    g_mem = base;
    l_info("bundles: %u KB set aside for the pieces read last", TOTAL / 1024);
    return 1;
}
int rdcache_drop(void) {
    if (!g_ready || !g_mem) return 0;
    lock();
    int had = g_mem != NULL;
    if (had) { g_mem = NULL; sceKernelFreeMemBlock(g_id); g_id = -1; g_dropped = now_s() + 1; }
    unlock();
    if (had) l_info("bundles: memory given back to the game (%u reads answered, %u done, %u KB)", rdcache_hits, rdcache_reads, rdcache_kb);
    return had;
}

/* As read(), at the descriptor's position. */
ssize_t rdcache_read(int fd, uint32_t file, uint32_t size, void *to, size_t n) {
    if (!g_ready || !file || !n || n > (SPAN - 1) * PAGE) return read(fd, to, n);
    lock();
    off_t at = have_memory() ? lseek(fd, 0, SEEK_CUR) : -1;
    if (at < 0) { unlock(); return read(fd, to, n); }
    if ((uint32_t) at >= size) { unlock(); return 0; }
    if (n > size - (uint32_t) at) n = size - (uint32_t) at;
    uint32_t p0 = (uint32_t) at / PAGE, p1 = ((uint32_t) at + n - 1) / PAGE, a = p1 + 1, b = p0;
    for (uint32_t p = p0; p <= p1; p++) if (find(file, p) < 0) { if (a > p1) a = p; b = p; }
    uint8_t *disk = g_mem + PAGES * PAGE;
    const uint32_t asked = b;
    if (a <= p1) while (b + 1 < a + AHEAD && b < (size - 1) / PAGE && find(file, b + 1) < 0) b++;      /* the card answers slowly but reads fast */
    if (a <= p1) {                                       /* from the first missing page to the last */
        uint32_t want = (b - a + 1) * PAGE, got = 0;
        if (a * PAGE + want > size) want = size - a * PAGE;
        if (lseek(fd, (off_t) (a * PAGE), SEEK_SET) >= 0)
            while (got < want) { ssize_t r = read(fd, disk + got, want - got); if (r <= 0) break; got += r; }
#ifdef BRO_CARTE
        sceKernelDelayThread(2600 + got / 18);
#endif
        rdcache_reads++; rdcache_kb += got / 1024;
        if (got < want) { lseek(fd, at, SEEK_SET); unlock(); return read(fd, to, n); }     /* let the plain read say what is wrong */
    } else rdcache_hits++;
    /* First the pages already here: storing the new ones may push them out. */
    for (int fresh = 0; fresh < 2; fresh++) for (uint32_t p = p0; p <= p1; p++) {
        if ((p >= a && p <= b) != fresh) continue;
        uint32_t from = p == p0 ? (uint32_t) at % PAGE : 0, end = p == p1 ? ((uint32_t) at + n - 1) % PAGE + 1 : PAGE;
        uint8_t *src;
        int i = find(file, p);
        if (fresh) {
            src = disk + (p - a) * PAGE;
            if (i < 0) { i = take(file, p); g_e[i].len = PAGE; memcpy(g_mem + i * PAGE, src, PAGE); }   /* past the end of the file: never asked for */
        } else { src = g_mem + i * PAGE; list_out(i); list_new(i); }
        memcpy((uint8_t *) to + (p * PAGE + from - (uint32_t) at), src + from, end - from);
    }
    for (uint32_t p = asked + 1; p <= b && a <= p1; p++) if (p > p1 && find(file, p) < 0) { int i = take(file, p); uint32_t left = size - p * PAGE; g_e[i].len = PAGE; memcpy(g_mem + i * PAGE, disk + (p - a) * PAGE, left < PAGE ? left : PAGE); }
    lseek(fd, at + (off_t) n, SEEK_SET);
    unlock();
    return (ssize_t) n;
}
