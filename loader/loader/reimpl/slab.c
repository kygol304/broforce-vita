/* Small blocks of the game (up to 1 KB) in pages of their own, one size per page. A level makes 700 000 of them; mixed with the
 * others in the ordinary heap, the few that outlive the level keep its free space in pieces: after 16 levels, 36 MB free and no
 * room for 800 KB. This also saves their headers. Pages come from the heap by lots of 256 KB, given back once all their pages are
 * empty; meanwhile an empty page can serve another size. */
#include "reimpl/slab.h"
#ifdef BRO_SLABCHECK
#define SLAB_EXTRA 16
#else
#define SLAB_EXTRA 0
#endif
#include <string.h>
#ifndef SLAB_TEST
#include <malloc.h>
#include <stdlib.h>
#include <psp2/kernel/threadmgr.h>
static SceKernelLwMutexWork g_lock __attribute__((aligned(8)));
#define LOCK()   sceKernelLockLwMutex(&g_lock, 1, NULL)
#define UNLOCK() sceKernelUnlockLwMutex(&g_lock, 1)
#define GET(n)   memalign(PAGE, n)
#define PUT(p)   free(p)
#endif
#define PAGE    32768u
#define SHIFT   15
#define CLASSES 40
typedef struct page { struct page *prev, *next; void *free; uint16_t cls, used, cap, bump; uint32_t size; uint8_t at, lot, empty, pad[5]; } page;   /* 32 bytes in 32-bit code. at, lot: place in its lot, pages of the lot; empty: in the first page, empty pages of the lot */
_Static_assert(sizeof(page) % 8 == 0, "blocks are aligned to 8");
static uint8_t g_map[(1u << (32 - SHIFT)) / 8];      /* one bit per page of the address space: ours? */
static page *g_part[CLASSES], *g_empty;              /* pages with room, by size; pages with nothing in them */
static int g_ready;
unsigned slab_pages, slab_used, slab_empty;
#define SPARE 64                                      /* empty pages kept: 2 MB */

static unsigned size_of(unsigned c) { return c < 32 ? (c + 1) * 8 : c < 36 ? 256 + (c - 31) * 64 : 512 + (c - 35) * 128; }
static unsigned class_of(size_t n) { return n <= 256 ? (n ? (n - 1) / 8 : 0) : n <= 512 ? 32 + (n - 257) / 64 : 36 + (n - 513) / 128; }
uintptr_t slab_by;      /* debug: who is releasing */
int slab_owns(const void *p) { uintptr_t k = (uintptr_t) p >> SHIFT; return g_map[k >> 3] >> (k & 7) & 1; }
size_t slab_size(const void *p) { return size_of(((page *) ((uintptr_t) p & ~(uintptr_t) (PAGE - 1)))->cls) - SLAB_EXTRA; }

void slab_init(void) {
#ifndef SLAB_TEST
    if (sceKernelCreateLwMutex(&g_lock, "bro_slab", 0, 0, NULL) < 0) return;
#endif
    g_ready = 1;
}
static page *first(page *g) { return (page *) ((char *) g - g->at * PAGE); }
static void link_page(page **l, page *g) { g->prev = NULL; g->next = *l; if (*l) (*l)->prev = g; *l = g; }
static void unlink_page(page **l, page *g) { if (g->prev) g->prev->next = g->next; else *l = g->next; if (g->next) g->next->prev = g->prev; }
/* The last page of each lot is 8 bytes short, the header of the heap's next block: that one then starts on the next page. Any more
 * and the heap would put a small block of its own there, in a page marked as ours. */
static int more(void) {
    for (unsigned lot = 8; lot; lot /= 2) {          /* fewer when the heap is short of large pieces */
        char *p = GET(lot * PAGE - 8);
        if (!p) continue;
        for (unsigned i = lot; i--; ) {
            page *g = (page *) (p + i * PAGE); uintptr_t k = (uintptr_t) g >> SHIFT;
            g->size = i == lot - 1 ? PAGE - 8 : PAGE; g->used = 0; g->at = i; g->lot = lot; g->empty = lot;
            g_map[k >> 3] |= 1u << (k & 7);
            link_page(&g_empty, g);
        }
        slab_pages += lot; slab_empty += lot;
        return 1;
    }
    return 0;
}
#ifdef BRO_SLABCHECK    /* Debug: free blocks are filled, and carry the size asked for and who released them in 16 bytes at their end */
#include "utils/logger.h"
extern void log_stack_trace(void);
#define EXTRA 16
typedef struct { uint32_t n, by, magic, pad; } tail;
#define TAIL(p, s) ((tail *) ((char *) (p) + (s) - EXTRA))
static void check_free_block(uint32_t *p, unsigned s) {
    if (TAIL(p, s)->magic != 0xF4EEF4EEu) { l_error("slab: free block %p (%u) has its end overwritten: %08x %08x %08x", p, s, (unsigned) TAIL(p, s)->n, (unsigned) TAIL(p, s)->by, (unsigned) TAIL(p, s)->magic); log_stack_trace(); return; }
    for (unsigned i = 1; i < (s - EXTRA) / 4; i++) if (p[i] != 0xDDDDDDDDu) { l_error("slab: free block %p (%u, asked %u, released by %p) written at +%u: %08x", p, s, (unsigned) TAIL(p, s)->n, (void *) TAIL(p, s)->by, i * 4, (unsigned) p[i]); log_stack_trace(); return; }
    if (p[0] && !slab_owns((void *) p[0])) l_error("slab: free block %p (%u, asked %u, released by %p) written at +0: %08x", p, s, (unsigned) TAIL(p, s)->n, (void *) TAIL(p, s)->by, (unsigned) p[0]);
}
#else
#define EXTRA 0
#endif
void *slab_alloc(size_t n) {
    if (!g_ready || n > SLAB_MAX) return NULL;
    if (n + EXTRA > SLAB_MAX) return NULL;
    unsigned c = class_of(n + EXTRA), s = size_of(c);
    LOCK();
    page *g = g_part[c];
    if (!g) {
        if (!g_empty && !more()) { UNLOCK(); return NULL; }
        g = g_empty;                                 /* from the lot with the fewest empty pages, so that the others can empty and go back */
        { page *o = g->next; for (int i = 0; i < 48 && o; i++, o = o->next) if (first(o)->empty < first(g)->empty) g = o; }
        unlink_page(&g_empty, g); first(g)->empty--; slab_empty--;
        g->cls = c; g->used = g->bump = 0; g->free = NULL; g->cap = (g->size - sizeof(page)) / s;
        link_page(&g_part[c], g);
    }
    void *p = g->free;
#ifdef BRO_SLABCHECK
    if (p) { check_free_block(p, s); if (*(uint32_t *) p && !slab_owns(*(void **) p)) *(void **) p = NULL; }
#endif
    if (p) g->free = *(void **) p; else p = (char *) (g + 1) + s * g->bump++;
    if (++g->used == g->cap) unlink_page(&g_part[c], g);
    slab_used += s;
#ifdef BRO_SLABCHECK
    TAIL(p, s)->n = n; TAIL(p, s)->magic = 0xA110CA7Eu; TAIL(p, s)->by = (uint32_t) (uintptr_t) __builtin_return_address(0);
#endif
    UNLOCK();
    return p;
}
void slab_free(void *p) {
    page *g = (page *) ((uintptr_t) p & ~(uintptr_t) (PAGE - 1));
    LOCK();
    unsigned c = g->cls;
#ifdef BRO_SLABCHECK
    unsigned s = size_of(c); tail *t = TAIL(p, s);
    if (((uintptr_t) p - (uintptr_t) (g + 1)) % s) { l_error("slab: release of %p, inside a block of %u", p, s); log_stack_trace(); UNLOCK(); return; }
    if (t->magic != 0xA110CA7Eu) { l_error("slab: release of %p (%u, asked %u): %s, before by %p", p, s, (unsigned) t->n, t->magic == 0xF4EEF4EEu ? "already released" : "end overwritten", (void *) t->by); log_stack_trace(); if (t->magic == 0xF4EEF4EEu) { UNLOCK(); return; } }
    for (unsigned i = 0; i < (s - EXTRA) / 4; i++) ((uint32_t *) p)[i] = 0xDDDDDDDDu;
    t->magic = 0xF4EEF4EEu; t->by = slab_by ? (uint32_t) slab_by : 0;
#endif
    *(void **) p = g->free; g->free = p;
    if (g->used-- == g->cap) link_page(&g_part[c], g);
    page *f = NULL;
    if (!g->used) {
        unlink_page(&g_part[c], g); link_page(&g_empty, g); slab_empty++;
        f = first(g);
        if (++f->empty == f->lot && slab_empty > SPARE + f->lot) {
            for (unsigned i = 0, n = f->lot; i < n; i++) {
                page *h = (page *) ((char *) f + i * PAGE); uintptr_t k = (uintptr_t) h >> SHIFT;
                unlink_page(&g_empty, h); g_map[k >> 3] &= ~(1u << (k & 7));
            }
            slab_pages -= f->lot; slab_empty -= f->lot;
        } else f = NULL;
    }
    slab_used -= size_of(c);
    UNLOCK();
    if (f) PUT(f);
}
