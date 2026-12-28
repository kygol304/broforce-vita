/*
 * Broforce, from NFH2Vita (MIT) — PS Vita loader.
 * Memory-related bionic wrappers: mmap/munmap over the JIT pool or heap.
 */
#include "reimpl/mem.h"
#include "reimpl/jit.h"
#include "config.h"
#include "reimpl/libc_ext.h"
#include "utils/logger.h"
int mmap_refused;                          /* read by so_loader.c: is it wise to keep the scenery of the theme? */

#include <string.h>
#include <stdlib.h>
#include <malloc.h>
#include <unistd.h>
#ifndef PROT_NONE
#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4
#endif
#include <psp2/kernel/clib.h>

void *sceClibMemclr(void *dst, size_t len) {
    return sceClibMemset(dst, 0, len);
}

/* Mono maps JIT code with PROT_READ|PROT_WRITE|PROT_EXEC. The pool is bump
 * allocated and never recycled; Mono's code manager owns the chunks for the
 * life of the process. */
#define B_MAP_FIXED 0x10
#define B_MAP_ANON  0x20

/* The C# heap takes 2 MB more whenever it is full, rather than look first for what is no longer used, and never gives them back: 60 MB in the heaviest levels, for 25
 * really used, until the engine finds nothing left, and the engine does not survive that. The C# heap does: refused, it collects and goes on. So one refusal, then what it
 * asks for, when it is already large or when little is left. The two requests of the same attempt (2 MB, then what is needed) are refused together. */
#include <psp2/kernel/processmgr.h>
static size_t g_managed; unsigned mmap_put_off;
static int put_off(size_t size) {
    static uint64_t last; uint64_t now = sceKernelGetProcessTimeWide();
    if (now - last < 4000) return 1;                                 /* the second request of the pair; a collection takes longer than that */
    if (now - last < 1500000) return 0;
    struct mallinfo m = mallinfo(); size_t left = NEWLIB_HEAP_SIZE_USER > (size_t) m.uordblks ? NEWLIB_HEAP_SIZE_USER - (size_t) m.uordblks : 0;
    if (size < 256 * 1024 || (g_managed < 44u << 20 && left > 18u << 20) || g_managed < 24u << 20) return 0;
    /* In play: full again soon after a collection means that nearly everything is still used. Collecting again gives a second of play and stops the picture for 340 ms
     * (console, 27/12: seven times in 14 s, with 29 MB free). Then the C# heap may grow, as long as the rest keeps its share. */
    extern int level_running(void);
    if (level_running() && last && now - last < 25000000 && left > 14u << 20 && g_managed < 68u << 20) { static unsigned said; if (said++ < 20) l_info("C# memory: %u KB, %u KB left in the heap: grows", (unsigned) g_managed / 1024, (unsigned) left / 1024); return 0; }
    /* While a level is being built, four such collections of 340 ms, and hardly anything to free: everything has just been made. */
    extern int level_loading(void);
    if (level_loading() && left > 26u << 20 && g_managed < 56u << 20) return 0;
    last = now; if (mmap_put_off++ < 60) l_info("C# memory: %u KB, %u KB left in the heap: collect first", (unsigned) g_managed / 1024, (unsigned) left / 1024);
    return 1;
}
void *managed_alloc(size_t n);
void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offs) {
    if (length == 0)
        return MAP_FAILED;
    /* A non-NULL addr is only a hint (Boehm passes the end of its last block)
     * unless MAP_FIXED is given. */
    if (flags & B_MAP_FIXED) {
        l_warn("mmap(%p, %u, MAP_FIXED): keeping existing memory", addr, (unsigned) length);
        return addr;
    }
    size_t size = (length + 0xfff) & ~(size_t) 0xfff;
    if (!(prot & PROT_EXEC) && (flags & B_MAP_ANON) && put_off(size)) return MAP_FAILED;
    void *p = (prot & PROT_EXEC) ? jit_pool_alloc(size) : (flags & B_MAP_ANON) ? managed_alloc(size) : memalign_soloader(4096, size);
#ifdef BRO_GCFAIL      /* Debug: refuse the C# heap its usual step, to see it take smaller ones */
    if (p && !(prot & PROT_EXEC)) {
        extern volatile unsigned pthr_frames;
        if (size >= 2048 * 1024 && pthr_frames > 600) { free_soloader(p); p = NULL; }
        else if (pthr_frames > 600) l_info("gcfail: %u KB given", (unsigned) size / 1024);
    }
#endif
    if (!p) {
        { extern int mmap_refused; mmap_refused++; }
        l_error("mmap(%u, prot %d): out of memory", (unsigned) length, prot);
        return MAP_FAILED;
    }
    memset(p, 0, size);
    if (!(prot & PROT_EXEC)) g_managed += size;
    if (!(flags & B_MAP_ANON) && fd >= 0) {
        off_t old = lseek(fd, 0, SEEK_CUR);
        lseek(fd, offs, SEEK_SET);
        size_t got = 0;
        while (got < length) {
            int n = read(fd, (char *) p + got, length - got);
            if (n <= 0) break;
            got += n;
        }
        lseek(fd, old, SEEK_SET);
        l_debug("mmap(fd %d, off 0x%x, %u) -> %p (%u read)", fd, (unsigned) offs,
                (unsigned) length, p, (unsigned) got);
    }
    return p;
}

/* Blocks handed out above are whole; a partial unmap keeps the memory. */
int munmap(void *addr, size_t length) {
    (void) length;
    if (!addr || jit_pool_contains(addr))
        return 0;
    free_soloader(addr);
    return 0;
}
