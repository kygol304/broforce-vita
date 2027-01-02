/*
 * Broforce, from NFH2Vita (MIT) — PS Vita loader.
 * bionic pthread / semaphore ABI on top of Vita kernel primitives, plus the
 * cooperative stop-the-world that lets Mono's Boehm GC run without signals.
 *
 * bionic (API < 21, 32 bit) mutexes and condition variables are ONE word. The
 * word holds a static initialiser (0 / 0x4000 / 0x8000) or, once used, a
 * pointer to our own object, so no side table is needed.
 *
 * Stop-the-world: Boehm calls tkill(thread, 30) for every registered thread,
 * waits for one sem_post per thread, marks, then tkill(thread, 24) and waits
 * again. The Vita has no signals, so:
 *   - a thread inside a blocking shim is "parked": its callee-saved registers
 *     are on its stack and its sp is published. The stopping thread fills in
 *     GC_thread.stop_info.stack_ptr and posts the ack on its behalf. If the
 *     wait ends meanwhile, the thread stays in gc_leave_blocking().
 *   - a running thread sees the pending request at its next shim call.
 * See docs/PATCHES.md P9.
 */
#include "reimpl/apkfile.h"
#include "reimpl/pthr.h"
#include "reimpl/sys.h"
#include "so_loader.h"
#include "utils/logger.h"

#include <errno.h>
#include <malloc.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#define GC_SIG_SUSPEND 30
#define GC_SIG_RESTART 24
#define DEFAULT_STACK (512 * 1024)
#define MIN_STACK     (128 * 1024)

/* bionic errno values that differ from newlib's. */
#define B_EBUSY     16
#define B_EINVAL    22
#define B_EDEADLK   35
#define B_ETIMEDOUT 110
#define B_ESRCH     3
#define B_EPERM     1

/* ---------------------------------------------------------------- threads */

typedef struct vthread {
    volatile SceUID tid;          /* 0 = free slot */
    pthread_t pt;
    volatile int parked;
    volatile int depth;
    volatile int pending;         /* suspend requested while running */
    volatile int stopped;         /* world is stopped, stay parked */
    void *sp;
    void *stack_base;
    size_t stack_size;
    SceUID cv_sema;
    int berrno;
    struct cleanup *cleanup;      /* pthread_cleanup_push, innermost first */
    char name[16];
    void *key[128];               /* pthread_getspecific: Mono asks tens of thousands of times per image */
} vthread;

/* bionic's __pthread_cleanup_t, on the stack of the caller. libgc takes an ending thread off its list this way: without it the next
 * collection signals a thread that is gone and aborts. */
typedef struct cleanup { struct cleanup *prev; void (*func)(void *); void *arg; } cleanup;

#define MAX_VTHREADS 128
static vthread g_threads[MAX_VTHREADS];
static volatile int g_threads_lock;
static volatile int g_world_lock;
static int *g_last_sem;
static int *g_gc_ack_sem;

static void spin_lock(volatile int *l) {
    int n = 0;
    while (__sync_lock_test_and_set(l, 1)) {
        /* Strict priority scheduling: a spinner could starve the holder. */
        if (++n > 64)
            sceKernelDelayThread(20);
    }
}
static void spin_unlock(volatile int *l) { __sync_lock_release(l); }

static vthread *find_tid(SceUID tid) {
    unsigned h = ((unsigned) tid >> 1) % MAX_VTHREADS;
    for (unsigned i = 0; i < MAX_VTHREADS; i++) {
        vthread *t = &g_threads[(h + i) % MAX_VTHREADS];
        if (t->tid == tid)
            return t;
    }
    return NULL;
}

/* The record of this thread is kept in one word of the thread's own storage, whose address is in a processor register: found in three
 * instructions. g_tls_off: from that register to our word, asked from the kernel library once; 0 = not usable, search by thread id. */
#define TLS_WORD 0x9c
static int g_tls_off;
static inline uintptr_t thread_reg(void) { uintptr_t r; __asm__("mrc p15, 0, %0, c13, c0, 3" : "=r"(r)); return r; }
static __attribute__((constructor)) void tls_find(void) {
    uintptr_t r = thread_reg(), w = (uintptr_t) sceKernelGetTLSAddr(TLS_WORD);
    if (r && w && w - r + 0x1000 < 0x2000 && *(void **) w == NULL) g_tls_off = (int) (w - r);
}
static inline vthread **tls_word(void) { return (vthread **) (thread_reg() + g_tls_off); }

static __attribute__((noinline)) vthread *self_slow(void);
static inline vthread *self(void) {
    if (g_tls_off) { vthread *t = *tls_word(); if (t) return t; }
    return self_slow();
}
static vthread *self_slow(void) {
    SceUID tid = sceKernelGetThreadId();
    vthread *t = find_tid(tid);
    if (t) {
        if (g_tls_off) *tls_word() = t;
        return t;
    }
    spin_lock(&g_threads_lock);
    unsigned h = ((unsigned) tid >> 1) % MAX_VTHREADS, used = 0;
    /* A key destructor that runs after forget_self() registers its dying thread again: free those entries. */
    for (unsigned i = 0; i < MAX_VTHREADS; i++) used += g_threads[i].tid != 0;
    if (used > MAX_VTHREADS * 3 / 4)
        for (unsigned i = 0; i < MAX_VTHREADS; i++) {
            SceKernelThreadInfo info;
            memset(&info, 0, sizeof(info));
            info.size = sizeof(info);
            if (g_threads[i].tid && sceKernelGetThreadInfo(g_threads[i].tid, &info) < 0) {
                sceKernelDeleteSema(g_threads[i].cv_sema);
                g_threads[i].tid = 0;
            }
        }
    for (unsigned i = 0; i < MAX_VTHREADS; i++) {
        vthread *c = &g_threads[(h + i) % MAX_VTHREADS];
        if (c->tid == 0) {
            memset(c, 0, sizeof(*c));
            c->cv_sema = sceKernelCreateSema("nfh2_cv", 0, 0, 0x7fffffff, NULL);
            c->pt = pthread_self();
            SceKernelThreadInfo info;
            memset(&info, 0, sizeof(info));
            info.size = sizeof(info);
            if (sceKernelGetThreadInfo(tid, &info) >= 0) {
                c->stack_base = info.stack;
                c->stack_size = info.stackSize;
            }
            __sync_synchronize();
            c->tid = tid;
            t = c;
            break;
        }
    }
    spin_unlock(&g_threads_lock);
    if (!t) {
        l_fatal("pthr: more than %d threads", MAX_VTHREADS);
        abort();
    }
    static int said;
    if (!said++) l_info("pthr: thread storage %s (offset %d)", g_tls_off ? "direct" : "by search", g_tls_off);
    if (g_tls_off) *tls_word() = t;
    return t;
}

uintptr_t pthr_stack_end(void) { vthread *t = find_tid(sceKernelGetThreadId()); return t ? (uintptr_t) t->stack_base + t->stack_size : 0; }

/* ------------------------------------------------- pthread_getspecific */
static struct { volatile int used; void (*end)(void *); } g_keys[128];

int pthread_key_create_soloader(int *key, void (*end)(void *)) {
    for (int k = 1; k < 128; k++)
        if (__sync_bool_compare_and_swap(&g_keys[k].used, 0, 1)) {
            for (int i = 0; i < MAX_VTHREADS; i++) g_threads[i].key[k] = NULL;
            g_keys[k].end = end;
            *key = k;
            return 0;
        }
    l_error("pthr: no thread key left");
    return 11; /* EAGAIN */
}
int pthread_key_delete_soloader(int key) {
    if (key < 1 || key > 127 || !g_keys[key].used) return B_EINVAL;
    g_keys[key].end = NULL;
    __sync_lock_release(&g_keys[key].used);
    return 0;
}
void *pthread_getspecific_soloader(int key) { return self()->key[key & 127]; }
int pthread_setspecific_soloader(int key, const void *v) {
    if (key < 1 || key > 127) return B_EINVAL;
    self()->key[key] = (void *) v;
    return 0;
}
static void end_keys(void) {
    vthread *t = self();
    for (int round = 0, again = 1; again && round < 4; round++) {
        again = 0;
        for (int k = 1; k < 128; k++) {
            void *v = t->key[k], (*end)(void *) = g_keys[k].end;
            if (!v || !end) continue;
            t->key[k] = NULL; again = 1;
            end(v);
        }
    }
}

static void forget_self(void) {
    end_keys();
    vthread *t = find_tid(sceKernelGetThreadId());
    if (g_tls_off) *tls_word() = NULL;
    if (!t)
        return;
    spin_lock(&g_threads_lock);
    sceKernelDeleteSema(t->cv_sema);
    t->tid = 0;
    spin_unlock(&g_threads_lock);
}

/* ---------------------------------------------------------- stop the world */

typedef struct {               /* libmono GC_Thread_Rep, checked in 0x2bb79c */
    void *next;
    pthread_t id;
    int kernel_id;
    int signal;
    unsigned last_stop_count;
    void *stack_ptr;
} gc_thread_rep;

static void gc_ack(void) {
    if (g_gc_ack_sem)
        sceKernelSignalSema(*g_gc_ack_sem, 1);
}

/* world lock held, t parked */
static void gc_mark_stopped(vthread *t) {
    static gc_thread_rep *(*lookup)(pthread_t);
    if (!lookup)
        lookup = (void *) so_symbol(&so_mod_mono, "GC_lookup_thread");
    gc_thread_rep *rep = lookup ? lookup(t->pt) : NULL;
    if (rep)
        rep->stack_ptr = t->sp;
    else
        l_error("gc: no GC record for thread 0x%x", t->tid);
    t->pending = 0;
    t->stopped = 1;
    gc_ack();
}

static void __attribute__((noinline)) park(vthread *t, void *sp) {
    spin_lock(&g_world_lock);
    t->sp = sp;
    t->parked = 1;
    if (t->pending)
        gc_mark_stopped(t);
    spin_unlock(&g_world_lock);
}

static void unpark(vthread *t) {
    for (;;) {
        spin_lock(&g_world_lock);
        if (!t->stopped) {
            t->parked = 0;
            spin_unlock(&g_world_lock);
            return;
        }
        spin_unlock(&g_world_lock);
        sceKernelDelayThread(100);
    }
}

/* r4-r11 may hold the only reference to an object, so GC_BLOCK_BEGIN stores
 * them in the shim's own (live) frame and that address becomes the scan start:
 * every caller frame lies above it. */
void gc_enter_blocking(void *regs) {
    vthread *t = self();
    if (t->depth++)
        return;
    park(t, (void *) ((uintptr_t) regs & ~7u));
}

void gc_leave_blocking(void) {
    vthread *t = self();
    if (--t->depth)
        return;
    unpark(t);
}

void gc_safepoint(void) {
    vthread *t = self();
    if (!t->pending || t->depth)
        return;
    GC_BLOCK_BEGIN();
    GC_BLOCK_END();
}

int *pthr_errno_slot(void) { return &self()->berrno; }

/* The GC initialises its ack semaphore immediately before it installs the
 * suspend handler (pthread_stop_init), which identifies it. */
void pthr_note_sigaction(int sig) {
    if (sig == GC_SIG_SUSPEND && g_last_sem) {
        g_gc_ack_sem = g_last_sem;
        l_info("gc: cooperative stop-the-world ready (ack sem %p)", g_gc_ack_sem);
    }
}

int tkill_soloader(int tid, int sig) {
    vthread *t = find_tid(tid);
    if (!t) {
        l_warn("tkill(0x%x, %d): no such thread", tid, sig);
        errno = 0; *pthr_errno_slot() = B_ESRCH;          /* libgc carries on if told so */
        return -1;
    }
    if (sig == GC_SIG_SUSPEND) {
        spin_lock(&g_world_lock);
        if (t->parked)
            gc_mark_stopped(t);
        else
            t->pending = 1;
        spin_unlock(&g_world_lock);
        return 0;
    }
    if (sig == GC_SIG_RESTART) {
        spin_lock(&g_world_lock);
        t->stopped = 0;
        gc_ack();
        spin_unlock(&g_world_lock);
        return 0;
    }
    l_warn("tkill(0x%x, %d): signal ignored", tid, sig);
    return 0;
}

int pthread_kill_soloader(pthread_t thread, int sig) {
    if (sig == 0)
        return 0;
    for (int i = 0; i < MAX_VTHREADS; i++)
        if (g_threads[i].tid && g_threads[i].pt == thread)
            return tkill_soloader(g_threads[i].tid, sig) ? B_ESRCH : 0;
    return B_ESRCH;
}

/* ---------------------------------------------------------------- mutexes */

typedef struct {
    volatile int state;    /* 0 free, 1 locked, 2 locked + waiters */
    volatile SceUID owner;
    int count;
    int kind;              /* bionic: 0 normal, 1 recursive, 2 errorcheck */
    SceUID sema;
} vmutex;

static vmutex *mutex_new(int kind) {
    vmutex *m = calloc(1, sizeof(*m));
    if (!m)
        return NULL;
    m->kind = kind;
    m->sema = sceKernelCreateSema("nfh2_mtx", 0, 0, 0x7fffffff, NULL);
    if (m->sema < 0)
        l_error("mutex: sceKernelCreateSema 0x%x", m->sema);
    return m;
}
/* Android keeps the lock words inside the object, so a thread may still be on its
 * way out of signal() or unlock() when another one destroys and frees the object.
 * Here the state lives in its own block: keep destroyed blocks for a while. */
#define GRAVE 512
static void *retire(void **ring, volatile unsigned *at, void *p) {
    return __atomic_exchange_n(&ring[__sync_fetch_and_add(at, 1) % GRAVE], p, __ATOMIC_ACQ_REL);
}

static void mutex_free(vmutex *m) {
    sceKernelDeleteSema(m->sema);
    free(m);
}

static vmutex *mutex_get(pthread_mutex_t_bionic *b) {
    uintptr_t v = (uintptr_t) b->real_ptr;
    if (v > 0xffff)
        return (vmutex *) v;
    vmutex *m = mutex_new((v & 0xc000) >> 14);
    if (!__sync_bool_compare_and_swap(&b->real_ptr, (void *) v, m)) {
        mutex_free(m);
        return (vmutex *) b->real_ptr;
    }
    return m;
}


/* Where does the game's thread stand still? Every wait of that thread, by the chain of functions that led to it. Logged by profile.c every 300 images. */
extern int g_draw_thread;
int pthr_waits_on;
uint32_t pthr_waited;                                  /* all the waits of the game's thread, never put back to zero */
static struct { uint32_t from[5], us, n, longest; } g_waits[96];
static uint32_t g_wait_short, g_wait_shorts;
static int is_return(uintptr_t v);
static void __attribute__((noinline)) waited(uint32_t t0) {
    uint32_t us = sceKernelGetProcessTimeLow() - t0, from[5] = { 0 };
    pthr_waited += us;
    if (us < 60) { g_wait_short += us; g_wait_shorts++; return; }
    vthread *t = self(); uintptr_t end = (uintptr_t) t->stack_base + t->stack_size; int k = 0;
    if (!t->stack_base || (uintptr_t) &us < (uintptr_t) t->stack_base || (uintptr_t) &us > end) { SceKernelThreadInfo i; memset(&i, 0, sizeof i); i.size = sizeof i; if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &i) < 0) return; end = (uintptr_t) i.stack + i.stackSize; }
    for (uintptr_t a = (uintptr_t) &us & ~3u; a + 4 <= end && k < 5; a += 4) if (is_return(*(uint32_t *) a)) from[k++] = *(uint32_t *) a;
    int b = 0; for (; b < 95 && g_waits[b].n && memcmp(g_waits[b].from, from, sizeof from); b++) ;
    if (b == 95) memset(from, 0, sizeof from);
    memcpy(g_waits[b].from, from, sizeof from); g_waits[b].us += us; g_waits[b].n++; if (us > g_waits[b].longest) g_waits[b].longest = us;
}
void pthr_waits_log(unsigned frames) {
    uint32_t all = 0, n = 0; for (int i = 0; i < 96; i++) { all += g_waits[i].us; n += g_waits[i].n; }
    l_info("waits: %u us per image in %u waits, and %u us in %u short ones", (unsigned) (all / frames), (unsigned) (n / frames), (unsigned) (g_wait_short / frames), (unsigned) (g_wait_shorts / frames));
    for (int k = 0; k < 10; k++) {
        int b = 0; for (int i = 1; i < 96; i++) if (g_waits[i].us > g_waits[b].us) b = i;
        if (g_waits[b].us / frames < 40) break;
        char line[200]; int m = 0;
        for (int i = 0; i < 5 && g_waits[b].from[i]; i++) { uint32_t a = g_waits[b].from[i], u = a - so_mod_unity.load_addr; m += snprintf(line + m, sizeof line - m, u < 0x1200000u ? " unity+%x" : " mono+%x", (unsigned) (u < 0x1200000u ? u : a - so_mod_mono.load_addr)); }
        line[m] = 0;
        l_info("waits: %u us per image, %u.%u times, longest %u:%s", (unsigned) (g_waits[b].us / frames), (unsigned) (g_waits[b].n / frames), (unsigned) (g_waits[b].n * 10 / frames % 10), (unsigned) g_waits[b].longest, line);
        g_waits[b].us = 0;
    }
    memset(g_waits, 0, sizeof g_waits); g_wait_short = g_wait_shorts = 0;
}
#define NOTED (pthr_waits_on && sceKernelGetThreadId() == g_draw_thread)
static int wait_sema(SceUID id, SceUInt *to) {
    if (!NOTED) return sceKernelWaitSema(id, 1, to);
    uint32_t t = sceKernelGetProcessTimeLow(); int r = sceKernelWaitSema(id, 1, to); waited(t); return r;
}
static void wait_delay(unsigned us) {
    if (!NOTED) { sceKernelDelayThread(us); return; }
    uint32_t t = sceKernelGetProcessTimeLow(); sceKernelDelayThread(us); waited(t);
}
static int mutex_try(vmutex *m) {
    SceUID me = self()->tid;
    if (m->kind && m->owner == me) {
        if (m->kind == 2)
            return B_EDEADLK;
        m->count++;
        return 0;
    }
    if (__sync_bool_compare_and_swap(&m->state, 0, 1)) {
        m->owner = me;
        m->count = 1;
        return 0;
    }
    return B_EBUSY;
}

static int mutex_lock(vmutex *m) {
    int r = mutex_try(m);
    if (r != B_EBUSY)
        return r;
    GC_BLOCK_BEGIN();
    while (__atomic_exchange_n(&m->state, 2, __ATOMIC_ACQ_REL) != 0)
        wait_sema(m->sema, NULL);
    m->owner = self()->tid;
    m->count = 1;
    GC_BLOCK_END();
    return 0;
}

static int mutex_unlock(vmutex *m) {
    if (m->kind) {
        if (m->owner != self()->tid)
            return B_EPERM;
        if (--m->count > 0)
            return 0;
    }
    m->owner = 0;
    if (__atomic_exchange_n(&m->state, 0, __ATOMIC_ACQ_REL) == 2)
        sceKernelSignalSema(m->sema, 1);
    return 0;
}

int pthread_mutexattr_init_soloader(pthread_mutexattr_t *a) { if (!a) return B_EINVAL; *(int *) a = 0; return 0; }
int pthread_mutexattr_destroy_soloader(pthread_mutexattr_t *a) { if (!a) return B_EINVAL; *(int *) a = -1; return 0; }
int pthread_mutexattr_settype_soloader(pthread_mutexattr_t *a, int type) {
    if (!a || type < 0 || type > 2) return B_EINVAL;
    *(int *) a = type;
    return 0;
}
int pthread_mutex_init_soloader(pthread_mutex_t_bionic *b, const pthread_mutexattr_t *attr) {
    if (!b) return B_EINVAL;
    b->real_ptr = mutex_new(attr ? (*(const int *) attr & 3) : 0);
    return b->real_ptr ? 0 : ENOMEM;
}
int pthread_mutex_destroy_soloader(pthread_mutex_t_bionic *b) {
    if (!b) return B_EINVAL;
    static void *ring[GRAVE];
    static volatile unsigned at;
    void *p = b->real_ptr;
    b->real_ptr = NULL;
    if ((uintptr_t) p > 0xffff && (p = retire(ring, &at, p)))
        mutex_free(p);
    return 0;
}
int pthread_mutex_lock_soloader(pthread_mutex_t_bionic *b) {
    if (!b) return B_EINVAL;
    gc_safepoint();
    return mutex_lock(mutex_get(b));
}
int pthread_mutex_trylock_soloader(pthread_mutex_t_bionic *b) {
    if (!b) return B_EINVAL;
    gc_safepoint();
    int r = mutex_try(mutex_get(b));
    return r == B_EDEADLK ? B_EBUSY : r;
}
int pthread_mutex_unlock_soloader(pthread_mutex_t_bionic *b) {
    if (!b) return B_EINVAL;
    return mutex_unlock(mutex_get(b));
}

/* ----------------------------------------------------- condition variables */

typedef struct cv_node {
    struct cv_node *next;
    SceUID sema;
    int queued;
} cv_node;

typedef struct {
    volatile int lock;
    cv_node *head, *tail;
} vcond;

static vcond *cond_get(pthread_cond_t_bionic *b) {
    uintptr_t v = (uintptr_t) b->real_ptr;
    if (v > 0xffff)
        return (vcond *) v;
    vcond *c = calloc(1, sizeof(*c));
    if (!__sync_bool_compare_and_swap(&b->real_ptr, (void *) v, c)) {
        free(c);
        return (vcond *) b->real_ptr;
    }
    return c;
}

int pthread_condattr_init_soloader(pthread_condattr_t *a) { if (a) *(int *) a = 0; return 0; }
int pthread_condattr_destroy_soloader(pthread_condattr_t *a) { (void) a; return 0; }
int pthread_cond_init_soloader(pthread_cond_t_bionic *b, const pthread_condattr_t *attr) {
    (void) attr;
    if (!b) return B_EINVAL;
    b->real_ptr = calloc(1, sizeof(vcond));
    return b->real_ptr ? 0 : ENOMEM;
}
int pthread_cond_destroy_soloader(pthread_cond_t_bionic *b) {
    if (!b) return B_EINVAL;
    static void *ring[GRAVE];
    static volatile unsigned at;
    void *p = b->real_ptr;
    b->real_ptr = NULL;
    if ((uintptr_t) p > 0xffff)
        free(retire(ring, &at, p));
    return 0;
}

static int cond_wake(vcond *c, int all) {
    spin_lock(&c->lock);
    while (c->head) {
        cv_node *n = c->head;
        c->head = n->next;
        if (!c->head)
            c->tail = NULL;
        SceUID s = n->sema;      /* n may vanish once queued is cleared */
        n->queued = 0;
        sceKernelSignalSema(s, 1);
        if (!all)
            break;
    }
    spin_unlock(&c->lock);
    return 0;
}

static int cond_wait_us(vcond *c, vmutex *m, int64_t us) {
    vthread *t = self();
    cv_node n = { NULL, t->cv_sema, 1 };
    int ret = 0;

    spin_lock(&c->lock);
    if (c->tail) c->tail->next = &n; else c->head = &n;
    c->tail = &n;
    spin_unlock(&c->lock);

    int saved = m->count;
    m->count = 1;
    mutex_unlock(m);

    GC_BLOCK_BEGIN();
    int r;
    if (us < 0) {
        r = wait_sema(n.sema, NULL);
    } else {
        SceUInt to = us > 0x7fffffff ? 0x7fffffff : (SceUInt) us;
        r = to ? wait_sema(n.sema, &to) : -1;
    }
    if (r < 0) {
        spin_lock(&c->lock);
        if (n.queued) {
            cv_node *prev = NULL, *i = c->head;
            while (i && i != &n) { prev = i; i = i->next; }
            if (i) {
                if (prev) prev->next = n.next; else c->head = n.next;
                if (c->tail == &n) c->tail = prev;
            }
            spin_unlock(&c->lock);
            ret = B_ETIMEDOUT;
        } else {                 /* signalled while timing out: take it */
            spin_unlock(&c->lock);
            wait_sema(n.sema, NULL);
        }
    }
    GC_BLOCK_END();
    mutex_lock(m);
    m->count = saved;
    return ret;
}

int pthread_cond_wait_soloader(pthread_cond_t_bionic *c, pthread_mutex_t_bionic *m) {
    if (!c || !m) return B_EINVAL;
    return cond_wait_us(cond_get(c), mutex_get(m), -1);
}

static int64_t until_us(const struct timespec *abst) {
    struct timespec now;
    clock_gettime_soloader(0 /* CLOCK_REALTIME */, &now);
    int64_t d = ((int64_t) abst->tv_sec - now.tv_sec) * 1000000 +
                (abst->tv_nsec - now.tv_nsec) / 1000;
    return d < 0 ? 0 : d;
}

int pthread_cond_timedwait_soloader(pthread_cond_t_bionic *c, pthread_mutex_t_bionic *m, struct timespec *t) {
    if (!c || !m || !t) return B_EINVAL;
    return cond_wait_us(cond_get(c), mutex_get(m), until_us(t));
}
int pthread_cond_timedwait_relative_np_soloader(pthread_cond_t_bionic *c, pthread_mutex_t_bionic *m, const struct timespec *t) {
    if (!c || !m || !t) return B_EINVAL;
    int64_t us = (int64_t) t->tv_sec * 1000000 + t->tv_nsec / 1000;
    return cond_wait_us(cond_get(c), mutex_get(m), us < 0 ? 0 : us);
}
int pthread_cond_signal_soloader(pthread_cond_t_bionic *c) { return c ? ((uintptr_t) c->real_ptr > 0xffff ? cond_wake(c->real_ptr, 0) : 0) : B_EINVAL; }
int pthread_cond_broadcast_soloader(pthread_cond_t_bionic *c) { return c ? ((uintptr_t) c->real_ptr > 0xffff ? cond_wake(c->real_ptr, 1) : 0) : B_EINVAL; }

/* ------------------------------------------------------------- semaphores */

int sem_init_soloader(int *s, int pshared, unsigned int value) {
    (void) pshared;
    *s = sceKernelCreateSema("nfh2_sem", 0, (int) value, 0x7fffffff, NULL);
    g_last_sem = s;
    return *s < 0 ? -1 : 0;
}
int sem_destroy_soloader(int *s) { return sceKernelDeleteSema(*s) < 0 ? -1 : 0; }
int sem_post_soloader(int *s) { return sceKernelSignalSema(*s, 1) < 0 ? -1 : 0; }
int sem_getvalue_soloader(int *s, int *v) {
    SceKernelSemaInfo i;
    memset(&i, 0, sizeof(i));
    i.size = sizeof(i);
    if (sceKernelGetSemaInfo(*s, &i) < 0) return -1;
    if (v) *v = i.currentCount;
    return 0;
}
int sem_trywait_soloader(int *s) {
    gc_safepoint();
    if (sceKernelPollSema(*s, 1) < 0) { errno = EAGAIN; return -1; }
    return 0;
}

static void report_gc_stall(void) {
    for (int i = 0; i < MAX_VTHREADS; i++)
        if (g_threads[i].tid && g_threads[i].pending)
            l_warn("gc: waiting for running thread 0x%x (%s)", g_threads[i].tid, g_threads[i].name);
}

int sem_wait_soloader(int *s) {
    GC_BLOCK_BEGIN();
    int r;
    if (s == g_gc_ack_sem) {
        SceUInt to = 2000000;
        while ((r = wait_sema(*s, &to)) < 0) {
            report_gc_stall();
            to = 2000000;
        }
    } else {
        r = wait_sema(*s, NULL);
    }
    GC_BLOCK_END();
    return r < 0 ? -1 : 0;
}
int sem_timedwait_soloader(int *s, const struct timespec *t) {
    int64_t us = until_us(t);
    SceUInt to = us > 0x7fffffff ? 0x7fffffff : (SceUInt) us;
    GC_BLOCK_BEGIN();
    int r = to ? wait_sema(*s, &to) : sceKernelPollSema(*s, 1);
    GC_BLOCK_END();
    if (r < 0) { errno = ETIMEDOUT; return -1; }
    return 0;
}

/* ---------------------------------------------------------------- threads */

typedef struct { void *(*start)(void *); void *param; } thread_start;

static void *trampoline(void *arg) {
    thread_start s = *(thread_start *) arg;
    free(arg);
    (void) self();
    void *r = s.start(s.param);
    forget_self();
    return r;
}

int pthread_create_soloader(pthread_t *thread, const pthread_attr_t_bionic *attr,
                            void *(*start)(void *), void *param) {
    if (!start) {
        l_error("pthread_create: null start routine, param=%p, called from %p", param, __builtin_return_address(0));
        return B_EINVAL;
    }
    size_t stack = attr && attr->stack_size ? attr->stack_size : DEFAULT_STACK;
    if (stack < MIN_STACK) stack = MIN_STACK;
    stack = (stack + 0xfff) & ~(size_t) 0xfff;

    thread_start *s = malloc(sizeof(*s));
    if (!s) return ENOMEM;
    s->start = start;
    s->param = param;

    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, stack);
    if (attr && (attr->flags & 1))
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t local;
    int r = pthread_create(&local, &a, trampoline, s);
    pthread_attr_destroy(&a);
    if (r) {
        l_error("pthread_create(stack %u KB) failed: %d", (unsigned) (stack / 1024), r);
        free(s);
        return r;
    }
    if (thread) *thread = local;
    l_debug("pthread_create: start=%p stack=%u KB", start, (unsigned) (stack / 1024));
    return 0;
}

void __pthread_cleanup_push(void *c, void (*func)(void *), void *arg) {
    cleanup *n = c; vthread *t = self();
    n->func = func; n->arg = arg; n->prev = t->cleanup;
    t->cleanup = n;
}
void __pthread_cleanup_pop(void *c, int execute) {
    cleanup *n = c;
    self()->cleanup = n->prev;
    if (execute) n->func(n->arg);
}
void pthread_exit_soloader(void *ret) {
    vthread *t = self();
    while (t->cleanup) { cleanup *n = t->cleanup; t->cleanup = n->prev; n->func(n->arg); }
    forget_self();
    pthread_exit(ret);
    __builtin_unreachable();
}
int pthread_join_soloader(pthread_t t, void **v) {
    GC_BLOCK_BEGIN();
    int r = pthread_join(t, v);
    GC_BLOCK_END();
    return r;
}
int pthread_detach_soloader(pthread_t t) { return pthread_detach(t); }
int pthread_equal_soloader(const pthread_t a, const pthread_t b) { return a == b; }
pthread_t pthread_self_soloader() { return self()->pt; }
int pthread_setschedparam_soloader(pthread_t t, int policy, const struct sched_param *p) {
    (void) t; (void) policy; (void) p;
    return 0;                  /* Linux priorities have no meaning here */
}
int pthread_getschedparam_soloader(pthread_t t, int *policy, struct sched_param *p) {
    (void) t;
    if (policy) *policy = 0;
    if (p) memset(p, 0, 4);
    return 0;
}

int pthread_once_soloader(volatile int *once, void (*init)(void)) {
    if (!once || !init) return B_EINVAL;
    if (*once == 2) return 0;
    if (__sync_bool_compare_and_swap(once, 0, 1)) {
        init();
        __sync_synchronize();
        *once = 2;
        return 0;
    }
    GC_BLOCK_BEGIN();
    while (*once != 2)
        sceKernelDelayThread(100);
    GC_BLOCK_END();
    return 0;
}

const char *pthr_name(SceUID id) { vthread *t = id ? find_tid(id) : NULL; return t && t->name[0] ? t->name : NULL; }

int pthread_setname_np_soloader(pthread_t t, const char *name) {
    for (int i = 0; name && i < MAX_VTHREADS; i++)
        if (g_threads[i].tid && g_threads[i].pt == t)
            sceClibSnprintf(g_threads[i].name, sizeof(g_threads[i].name), "%s", name);
    return 0;
}

/* ------------------------------------------------- attributes (24 bytes) */

int pthread_attr_init_soloader(pthread_attr_t_bionic *a) {
    if (!a) return B_EINVAL;
    memset(a, 0, sizeof(*a));
    a->stack_size = DEFAULT_STACK;
    a->guard_size = 4096;
    return 0;
}
int pthread_attr_destroy_soloader(pthread_attr_t_bionic *a) { (void) a; return 0; }
int pthread_attr_setdetachstate_soloader(pthread_attr_t_bionic *a, int state) {
    if (!a) return B_EINVAL;       /* bionic: JOINABLE 0, DETACHED 1 */
    if (state) a->flags |= 1; else a->flags &= ~1u;
    return 0;
}
int pthread_attr_getdetachstate_bionic(void *attr, int *state) {
    *state = ((pthread_attr_t_bionic *) attr)->flags & 1;
    return 0;
}
int pthread_attr_setstacksize_soloader(pthread_attr_t_bionic *a, size_t s) { if (!a) return B_EINVAL; a->stack_size = s; return 0; }
int pthread_attr_getstacksize_soloader(const pthread_attr_t_bionic *a, size_t *s) { *s = a->stack_size; return 0; }
int pthread_attr_setschedpolicy_soloader(pthread_attr_t_bionic *a, int p) { a->sched_policy = p; return 0; }

int pthread_getattr_np_bionic(pthread_t thread, void *attr) {
    pthread_attr_t_bionic *a = attr;
    vthread *t = self();
    if (thread != t->pt) {
        t = NULL;
        for (int i = 0; i < MAX_VTHREADS; i++)
            if (g_threads[i].tid && g_threads[i].pt == thread) t = &g_threads[i];
        if (!t) return B_ESRCH;
    }
    memset(a, 0, sizeof(*a));
    a->stack_base = t->stack_base;
    a->stack_size = t->stack_size;
    l_debug("pthread_getattr_np: thread 0x%x stack %p+0x%x", t->tid, t->stack_base, (unsigned) t->stack_size);
    return 0;
}
int pthread_attr_getstack_bionic(void *attr, void **base, size_t *size) {
    pthread_attr_t_bionic *a = attr;
    *base = a->stack_base;
    *size = a->stack_size;
    return 0;
}

/* --------------------------------------------------------------- sleeping */

int usleep_soloader(unsigned us) {
    GC_BLOCK_BEGIN();
    wait_delay(us ? us : 1);
    GC_BLOCK_END();
    return 0;
}
unsigned sleep_soloader(unsigned s) {
    while (s--) usleep_soloader(1000000);
    return 0;
}
int nanosleep_soloader(const struct timespec *req, struct timespec *rem) {
    if (rem) memset(rem, 0, 8);
    int64_t us = (int64_t) req->tv_sec * 1000000 + (req->tv_nsec + 999) / 1000;
    while (us > 1000000) { usleep_soloader(1000000); us -= 1000000; }
    return usleep_soloader((unsigned) us);
}
int sched_yield_soloader(void) { return usleep_soloader(1); }

/* ------------------------------------------------------------ freeze report */
#include <malloc.h>
#include "reimpl/jit.h"

/* Logs return addresses found on every thread's stack when the frame counter
 * stops. scripts/plantage.sh on the PC turns them into function names. */
static int is_return(uintptr_t v) {
    const so_module *mods[2] = { &so_mod_mono, &so_mod_unity };
    if (v & 3) return 0;
    for (int i = 0; i < 2; i++)
        if (v > mods[i]->text_base + 4 && v < mods[i]->text_base + mods[i]->text_size) {
            uint32_t w = *(const uint32_t *) (v - 4);
            return (w & 0x0f000000u) == 0x0b000000u || (w & 0xfe000000u) == 0xfa000000u || (w & 0x0ffffff0u) == 0x012fff30u;
        }
    return 0;
}
static void dump_stacks(void) {
    for (int i = 0; i < MAX_VTHREADS; i++) {
        vthread *t = &g_threads[i];
        if (!t->tid || !t->stack_base) continue;
        uintptr_t end = (uintptr_t) t->stack_base + t->stack_size;
        uintptr_t sp = t->parked && t->sp ? (uintptr_t) t->sp : 0;
        if (!sp)                 /* running: start at the deepest word used so far */
            for (sp = (uintptr_t) t->stack_base; sp < end && !*(uint32_t *) sp; sp += 4) { }
        char line[520];
        int n = snprintf(line, sizeof(line), "freeze: thread 0x%x (%s) %s", (unsigned) t->tid, t->name, t->parked ? "waiting" : "running");
        SceKernelThreadInfo info; memset(&info, 0, sizeof info); info.size = sizeof info;
        if (!t->parked && sceKernelGetThreadInfo(t->tid, &info) >= 0)       /* really turning, or waiting inside the system? the time it ran tells, from one report to the next */
            n += snprintf(line + n, sizeof(line) - n, " [status %x, wait %x on %x, priority %x, core %d, ran %u ms]", (unsigned) info.status, (unsigned) info.waitType, (unsigned) info.waitId,
                          (unsigned) info.currentPriority, (int) info.lastExecutedCpuId, (unsigned) (info.runClocks / 1000));
        int k = 0;
        for (uintptr_t a = sp & ~3u; a + 4 <= end && k < 32; a += 4)
            if (is_return(*(uint32_t *) a)) { n += snprintf(line + n, sizeof(line) - n, " %08x", (unsigned) *(uint32_t *) a); k++; }
        l_warn("%s", line);
    }
}
extern unsigned rd_ms, rd_kb, rd_calls;
volatile unsigned pthr_frames;
static int watchdog(SceSize n, void *a) {
    (void) n; (void) a;
    unsigned last = 0, still = 0, reports = 0;
    for (;;) {
        sceKernelDelayThread(1000000);
        if (pthr_frames != last) { last = pthr_frames; still = 0; continue; }
        ++still;
#ifdef NFH2_DEBUG
        if (still % 3 == 0 && still < 60) {
            struct mallinfo mi = mallinfo();
            l_info("busy: %u s in frame %u, heap in use %u KB of %u KB, jit %u KB, apk %u opens %u reads %u KB %u ms, files %u opens %u reads %u KB %u ms", still, last,
                   (unsigned) mi.uordblks / 1024, (unsigned) mi.arena / 1024, (unsigned) (jit_pool_used() / 1024), apk_opens, apk_reads, apk_kb, apk_ms, 0u, rd_calls, rd_kb, rd_ms);
        }
#endif
        if (still % 15 == 0 && reports < 4) {
            reports++;
            l_warn("freeze: no new frame for %u s (frame %u)", still, last);
            dump_stacks();
        }
    }
    return 0;
}
void pthr_watchdog_start(void) {
    SceUID t = sceKernelCreateThread("bro_watchdog", watchdog, 0x40, 0x4000, 0, 0, NULL);
    if (t >= 0) sceKernelStartThread(t, 0, NULL);
}

int pthr_list(SceUID *out, int max) {
    int n = 0;
    for (int i = 0; i < MAX_VTHREADS && n < max; i++) if (g_threads[i].tid) out[n++] = g_threads[i].tid;
    return n;
}
