/* profile.c -- where does the time of a frame go?
 * Always: average, slowest frame and time spent in the swap, every 300 frames (one line).
 * With a file ux0:data/broforce/profil.txt: processor time of every thread, time of every stage of Unity's frame, and a sampler that
 * notes where the game thread is about 250 times a second in ux0:data/broforce/profil.bin (read by scripts/profil.py). The sampler
 * stops the game thread for a moment through calls meant for Sony's own virtual machines: the file is emptied when it starts, so that
 * if the game hangs because of it, the next launch does without. */
#include <psp2/io/fcntl.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <so_util/so_util.h>
#include <vitaGL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "reimpl/jit.h"
#include "reimpl/pthr.h"
#include "utils/logger.h"
#include "utils/worst.h"
#include "utils/scenelog.h"

extern so_module so_mod_mono, so_mod_unity;
extern int g_draw_thread;
#define FLAG DATA_PATH "profil.txt"
#define OUT  DATA_PATH "profil.bin"

static uint32_t g_swap;
void profile_swap(uint32_t us) { g_swap += us; extern uint32_t pthr_waited; pthr_waited += us; }

/* ---- stages of the frame: gPlayerLoopCallbacks is a table of functions, each one is replaced by a relay that times it */
#define STAGES 132
#ifdef BRO_AUTOPAD
#define SLOW_IMAGE 45000u
#else
#define SLOW_IMAGE 70000u
#endif
typedef uint64_t (*stage_f)(uint32_t, uint32_t, uint32_t, uint32_t);       /* some take arguments (display number...) */
static stage_f *g_table, g_orig[STAGES];
static uint32_t g_us[STAGES], g_max[STAGES];
#ifdef BRO_LENT
/* Emulator test: as slow as the console. Each stage of the image is made to last as many times longer as was measured between the PSTV and this
 * computer (scripts/etalon.py, same functions, same work), by waiting at its end. BRO_LENT: correction for everything, in hundredths. */
static uint32_t g_waited, g_inner;
extern uint32_t pthr_waited;                             /* standing still is not work: this computer's graphics card must not count */
static float slowness(int i) {
    switch (i) { case 0: case 20: return 1; case 95: return 3.7f; case 61: return 3.1f; case 74: return 3.5f; case 45: return 2.9f; case 87: return 4.3f; case 41: return 7.5f; case 77: case 118: case 78: return 3.3f; case 63: return 4.2f;
                 case 73: return 2.2f; case 83: return 10; case 28: return 6.2f; }
    return 3.6f;
}
static void lag(uint32_t us) { uint32_t t = sceKernelGetProcessTimeLow(); if (us > 1500) sceKernelDelayThread(us - 1000); while (sceKernelGetProcessTimeLow() - t < us) ; g_waited += sceKernelGetProcessTimeLow() - t; }
static void as_slow(int i, uint32_t t0, uint32_t w0, uint32_t in0) {
    uint32_t took = sceKernelGetProcessTimeLow() - t0, still = g_waited + pthr_waited - w0, work = took > still ? took - still : 0, own = work > g_inner - in0 ? work - (g_inner - in0) : 0;
    g_inner = in0 + work;
    float k = slowness(i) * BRO_LENT / 100.0f; if (k > 1) lag((uint32_t) ((float) own * (k - 1)));
}
#endif
static uint64_t stage(int i, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    uint32_t t = sceKernelGetProcessTimeLow();
#ifdef BRO_LENT
    uint32_t w0 = g_waited + pthr_waited, in0 = g_inner;
#endif
    uint64_t r = g_orig[i](a, b, c, d);
#ifdef BRO_LENT
    if (i != 0 && i != 20) as_slow(i, t, w0, in0);
#endif
    t = sceKernelGetProcessTimeLow() - t;
    g_us[i] += t;
    if (t > g_max[i]) g_max[i] = t;
    return r;
}
#define R1(n) static uint64_t s##n(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return stage(n - 1000, a, b, c, d); }
#define R4(n) R1(n##0) R1(n##1) R1(n##2) R1(n##3) R1(n##4) R1(n##5) R1(n##6) R1(n##7) R1(n##8) R1(n##9)
R4(100) R4(101) R4(102) R4(103) R4(104) R4(105) R4(106) R4(107) R4(108) R4(109) R4(110) R4(111) R4(112) R1(1130) R1(1131)
#define N4(n) s##n##0, s##n##1, s##n##2, s##n##3, s##n##4, s##n##5, s##n##6, s##n##7, s##n##8, s##n##9,
static const stage_f g_relay[STAGES] = { N4(100) N4(101) N4(102) N4(103) N4(104) N4(105) N4(106) N4(107) N4(108) N4(109) N4(110) N4(111) N4(112) s1130, s1131 };
static void stages_install(void) {
    g_table = (stage_f *) (so_mod_unity.load_addr + 0x1132720u);     /* 132 words up to the next symbol */
    int n = 0;
    for (int i = 0; i < STAGES; i++) {
        uintptr_t f = (uintptr_t) g_table[i];
        if (f < so_mod_unity.text_base || f >= so_mod_unity.text_base + so_mod_unity.text_size) continue;
        g_orig[i] = g_table[i]; g_table[i] = g_relay[i]; n++;
    }
    l_info("profile: %d stages timed", n);
}
static void stages_log(unsigned frames) {
    for (int k = 0; k < 14; k++) {
        int b = -1;
        for (int i = 0; i < STAGES; i++) if (g_us[i] && (b < 0 || g_us[i] > g_us[b])) b = i;
        if (b < 0 || g_us[b] / frames < 50) break;
        l_info("profile: stage %3d unity+%06x %6u us per frame, longest %u us", b, (unsigned) ((uintptr_t) g_orig[b] - so_mod_unity.load_addr), (unsigned) (g_us[b] / frames), (unsigned) g_max[b]);
        g_us[b] = 0;
    }
    memset(g_us, 0, sizeof g_us); memset(g_max, 0, sizeof g_max);
}

/* ---- threads */
extern int pthr_list(SceUID *out, int max);
extern const char *pthr_name(SceUID id);
static void threads_log(uint64_t span) {
    static struct { SceUID id; uint64_t run; uint32_t pre; } old[160];
    SceUID ids[128];
    int n = pthr_list(ids, 128);
    for (int i = 0; i < n; i++) {
        SceKernelThreadInfo t;
        memset(&t, 0, sizeof t); t.size = sizeof t;
        if (sceKernelGetThreadInfo(ids[i], &t) < 0) continue;
        uint64_t run; memcpy(&run, &t.runClocks, 8);
        int k = 0;
        while (k < 159 && old[k].id && old[k].id != ids[i]) k++;
        uint64_t d = old[k].id == ids[i] ? run - old[k].run : run;
        unsigned pre = t.threadPreemptCount - (old[k].id == ids[i] ? old[k].pre : 0);
        old[k].id = ids[i]; old[k].run = run; old[k].pre = t.threadPreemptCount;
        unsigned pm = (unsigned) (d * 1000 / (span ? span : 1));
        if (pm >= 5 || ids[i] == g_draw_thread)
            l_info("profile: thread 0x%x %-14s %3u.%u%% of a core, priority %d, cores %x, last on %d, preempted %u%s", (unsigned) ids[i], pthr_name(ids[i]) ? pthr_name(ids[i]) : t.name, pm / 10, pm % 10,
                   (int) t.currentPriority, (unsigned) t.currentCpuAffinityMask, (int) t.lastExecutedCpuId, pre, ids[i] == g_draw_thread ? "  <- game" : "");
    }
}

/* ---- sampler */
int sceKernelSuspendThreadForVM(SceUID);
int sceKernelResumeThreadForVM(SceUID);
int _sceKernelGetThreadContextForVM(SceUID, void *cpu, void *vfp);
typedef struct { uint32_t pc, lr, frame, st[5]; } sample;
#define RING 2048
static sample g_ring[RING];
static volatile unsigned g_w, g_r;
static volatile int g_sampling;
static int is_code(uint32_t v) {
    if ((v & 3) || v < 0x81000000u) return 0;
    if (v > so_mod_mono.text_base + 4 && v < so_mod_mono.text_base + so_mod_mono.text_size) ;
    else if (v > so_mod_unity.text_base + 4 && v < so_mod_unity.text_base + so_mod_unity.text_size) ;
    else if (!jit_pool_contains((const void *) (uintptr_t) (v - 4))) return 0;
    uint32_t w = *(const uint32_t *) (uintptr_t) (v - 4);
    return (w & 0x0f000000u) == 0x0b000000u || (w & 0xfe000000u) == 0xfa000000u || (w & 0x0ffffff0u) == 0x012fff30u || (w & 0x0e10f000u) == 0x0410f000u;
}
static int sampler(SceSize n, void *a) {
    (void) n; (void) a;
    static uint32_t cpu[1024] __attribute__((aligned(256))), vfp[1024] __attribute__((aligned(256)));
    int way = 0;      /* the console refused the first try (0x80022005, invalid memory access): other forms of the call */
    SceUID me = g_draw_thread;
    SceKernelThreadInfo ti; memset(&ti, 0, sizeof ti); ti.size = sizeof ti;
    if (sceKernelGetThreadInfo(me, &ti) < 0) return 0;
    uint32_t top = (uint32_t) (uintptr_t) ti.stack + ti.stackSize, low = (uint32_t) (uintptr_t) ti.stack;
    unsigned bad = 0;
    for (unsigned k = 0; g_sampling; k++) {
        sceKernelDelayThread(3700 + (k * 37) % 600);
        if (g_w - g_r >= RING) continue;
        sample *s = &g_ring[g_w % RING];
        int e = sceKernelSuspendThreadForVM(me), c = 0;
        if (e >= 0) {
            static uint32_t *stack_cpu; uint32_t on_stack[256] __attribute__((aligned(64)));
            stack_cpu = on_stack;
            switch (way) {
                case 0: c = _sceKernelGetThreadContextForVM(me, cpu, vfp); break;
                case 1: c = _sceKernelGetThreadContextForVM(me, cpu, NULL); break;
                case 2: c = _sceKernelGetThreadContextForVM(me, stack_cpu, stack_cpu + 64); if (c >= 0) memcpy(cpu, stack_cpu, 256); break;
                default: sceKernelDelayThread(200); c = _sceKernelGetThreadContextForVM(me, cpu, vfp); break;
            }
            if (c >= 0) {
                s->pc = cpu[15]; s->lr = cpu[14]; s->frame = pthr_frames;
                memset(s->st, 0, sizeof s->st);
                uint32_t sp = cpu[13];
                int f = 0;
                if (sp >= low && sp < top) for (uint32_t p = sp & ~3u; p + 4 <= top && p < sp + 1200 && f < 5; p += 4) { uint32_t v = *(uint32_t *) (uintptr_t) p; if (is_code(v)) s->st[f++] = v; }
            }
            int r = sceKernelResumeThreadForVM(me);
            if (r < 0) { l_error("profile: resume 0x%x", r); break; }
        }
        if (e < 0 || c < 0) { if (bad++ < 24 && bad % 5 == 1) l_warn("profile: sampler refused, way %d, suspend 0x%x context 0x%x", way, e, c); if (bad % 5 == 0) way++; if (bad > 20) break; continue; }
        if (!g_w) l_info("profile: first sample, way %d, pc %08x lr %08x sp %08x cpsr %08x", way, (unsigned) s->pc, (unsigned) s->lr, (unsigned) cpu[13], (unsigned) cpu[16]);
        __sync_synchronize(); g_w++;
    }
    g_sampling = 0;
    return 0;
}
/* Game thread: names of the C# functions met (Mono only answers from a thread it knows). */
static int g_fd = -1;
static void name_jit(uint32_t pc) {
    static uint32_t seen[2048][2]; static int n;
    typedef void *(*f0)(void); typedef void *(*f2)(void *, void *); typedef void *(*f1)(void *); typedef int (*fi)(void *); typedef char *(*fn)(void *, int);
    static f0 dom; static f2 find; static f1 meth, start; static fi size; static fn name; static void (*rel)(void *);
    if (!dom) {
#define M(v, t, s) v = (t) so_symbol(&so_mod_mono, s)
        M(dom, f0, "mono_domain_get"); M(find, f2, "mono_jit_info_table_find"); M(meth, f1, "mono_jit_info_get_method"); M(start, f1, "mono_jit_info_get_code_start");
        M(size, fi, "mono_jit_info_get_code_size"); M(name, fn, "mono_method_full_name"); M(rel, void (*)(void *), "g_free");
#undef M
    }
    if (!dom || !find || !meth || !start || !size || !name || !jit_pool_contains((const void *) (uintptr_t) pc)) return;
    for (int i = 0; i < n; i++) if (pc >= seen[i][0] && pc < seen[i][1]) return;
    if (n >= 2048) return;
    void *ji = find(dom(), (void *) (uintptr_t) pc);
    if (!ji) { seen[n][0] = pc & ~63u; seen[n][1] = (pc & ~63u) + 64; n++; return; }
    seen[n][0] = (uint32_t) (uintptr_t) start(ji); seen[n][1] = seen[n][0] + size(ji);
    char *s = name(meth(ji), 1), b[300];
    int k = snprintf(b, sizeof b, "\nJIT %08x %08x %s\n", (unsigned) seen[n][0], (unsigned) seen[n][1], s ? s : "?");
    if (k >= (int) sizeof b) { k = sizeof b - 1; b[k - 1] = '\n'; }
    static char pad[320]; memset(pad, 0, sizeof pad); memcpy(pad, b, k);    /* whole samples: the file stays aligned on 32 bytes */
    sceIoWrite(g_fd, pad, (k + 31) & ~31);
    n++;
    if (s && rel) rel(s);
}
static void samples_write(void) {
    while (g_r != g_w && g_fd >= 0) {
        unsigned n = g_w - g_r, at = g_r % RING;
        if (at + n > RING) n = RING - at;
        for (unsigned i = 0; i < n; i++) { name_jit(g_ring[at + i].pc); name_jit(g_ring[at + i].lr); for (int j = 0; j < 5; j++) if (g_ring[at + i].st[j]) name_jit(g_ring[at + i].st[j]); }
        sceIoWrite(g_fd, &g_ring[at], n * sizeof(sample));
        g_r += n;
    }
}
static void modules_log(void) {
    SceUID ids[128]; SceSize n = 128;
    if (sceKernelGetModuleList(0xff, ids, &n) < 0) return;
    for (unsigned i = 0; i < n; i++) {
        SceKernelModuleInfo m; memset(&m, 0, sizeof m); m.size = sizeof m;
        if (sceKernelGetModuleInfo(ids[i], &m) >= 0) l_info("profile: module %s %08x %08x", m.module_name, (unsigned) (uintptr_t) m.segments[0].vaddr, (unsigned) m.segments[0].memsz);
    }
    l_info("profile: module libunity.so %08x %08x", (unsigned) so_mod_unity.load_addr, (unsigned) (so_mod_unity.text_base + so_mod_unity.text_size - so_mod_unity.load_addr));
    l_info("profile: module libmono.so %08x %08x", (unsigned) so_mod_mono.load_addr, (unsigned) (so_mod_mono.text_base + so_mod_mono.text_size - so_mod_mono.load_addr));
}

/* One word in each of N pages, in a scattered order, and the same number of words side by side: the difference is what finding a page costs (the
 * processor remembers 128 of them; the game has 60000). Are some kinds of memory mapped in larger pages? */
#include <psp2/kernel/sysmem.h>
static uint32_t hop(const volatile uint8_t *p, unsigned pages, unsigned size) {
    uint32_t s = 0, best = ~0u;
    for (int r = 0; r < 5; r++) {
        uint32_t t = sceKernelGetProcessTimeLow();
        for (int k = 0; k < 16; k++) for (unsigned i = 0, j = 0; i < pages; i++, j = (j + 167) & (pages - 1)) s += *(const volatile uint32_t *) (p + j * size + (size > 64 ? (j & 127) * 32 : 0));
        t = sceKernelGetProcessTimeLow() - t; if (t < best) best = t;
    }
    (void) s;
    return best * 1000 / (16 * pages);
}
static void pages_log(void) {
    extern void *jit_pool_base(void);
    static const struct { const char *n; int type; } k[] = { { "ordinary", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW }, { "contiguous", 0x0C80D060 }, { "video", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW } };
    const struct { const char *n; const void *at; } z[] = { { "libunity code", (void *) (uintptr_t) ((so_mod_unity.text_base + 0xfffu) & ~0xfffu) }, { "C# code", jit_pool_base() }, { "libunity file data", (void *) (uintptr_t) (so_mod_unity.load_addr + 0x10b2000u) } };
    for (unsigned i = 0; i < 3; i++) l_info("pages: %s: ns per word, 64 pages %u, 256 pages %u; side by side %u", z[i].n, (unsigned) hop(z[i].at, 64, 4096), i < 2 ? (unsigned) hop(z[i].at, 256, 4096) : 0, (unsigned) hop(z[i].at, 256, 32));
    for (unsigned i = 0; i < 3; i++) {
        void *b = NULL; SceUID id = sceKernelAllocMemBlock("bro_probe", k[i].type, 1024 * 1024, NULL);
        if (id < 0 || sceKernelGetMemBlockBase(id, &b) < 0) { l_info("pages: %s memory refused 0x%x", k[i].n, (unsigned) id); if (id >= 0) sceKernelFreeMemBlock(id); continue; }
        memset(b, 1, 1024 * 1024);
        l_info("pages: %s memory at %p: ns per word, 64 pages %u, 256 pages %u; side by side %u", k[i].n, b, (unsigned) hop(b, 64, 4096), (unsigned) hop(b, 256, 4096), (unsigned) hop(b, 256, 32));
        sceKernelFreeMemBlock(id);
    }
}
void profile_start(void) { FILE *f = fopen(FLAG, "r"); if (f) { fclose(f); pages_log(); } }
/* Is the memory the game runs from read through the processor's caches? About 1 us per KB if so, 20 times more otherwise. */
static void memory_log(void) {
    extern void *jit_pool_base(void);
    static uint32_t here[8192];
    const struct { const char *name; const void *at; } z[] = { { "loader data", here }, { "C# code", jit_pool_base() }, { "libunity code", (void *) so_mod_unity.text_base },
        { "libunity data", (void *) (so_mod_unity.load_addr + 0x1120000u) }, { "libmono code", (void *) so_mod_mono.text_base }, { "heap", malloc(40000) } };
    for (unsigned i = 0; i < sizeof z / sizeof *z; i++) {
        if (!z[i].at) continue;
        volatile uint32_t sum = 0; uint32_t s = 0, t = sceKernelGetProcessTimeLow();
        for (int k = 0; k < 32; k++) { const volatile uint32_t *p = z[i].at; for (int j = 0; j < 8192; j += 4) s += p[j] + p[j + 1] + p[j + 2] + p[j + 3]; }
        sum = s; (void) sum;
        l_info("profile: 1 MB read from %s: %u us", z[i].name, (unsigned) (sceKernelGetProcessTimeLow() - t));
    }
    free((void *) z[5].at);
    extern int scePowerGetArmClockFrequency(void), scePowerGetGpuClockFrequency(void), scePowerGetBusClockFrequency(void), scePowerGetGpuXbarClockFrequency(void);
    l_info("profile: clocks %d %d %d %d", scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency(), scePowerGetGpuClockFrequency(), scePowerGetGpuXbarClockFrequency());
}

/* ab.txt = 9: everything in one session. Blocks of 30 images, one line in the log for each: 0 as the game is, 1 the scenery tile by tile, 2 the empty particle
 * emitters all updated, 3 the moved objects searched by the helper threads, 4 the far background moved too, 5 the drawing passes without objects made too, 6 the physics 50 times per second, 7 the dead enemies at every image, 8 sprites written again though the same, 9 our own loop over the scripts, 10 the input library at every image, 11 every question to the physics asked; and once per block, how long the graphics processor needs for an image: made to finish one image, then the next one
 * timed. The images of chrono.c (its last 150 of 450) are left out. Read by scripts/essais.py. */
#ifdef BRO_ESSAI13
/* with or without quick.c, drawn at random for each image: levels start again in the same way, blocks of images would always meet the same moments */
static void trial_frame(unsigned frame) {
    extern int quick_as_before; static uint32_t before[STAGES], seed = 12345; static uint64_t sum[2][STAGES]; static unsigned n[2]; static double all[2], square[2]; static unsigned since; static int arm;
    uint32_t us[STAGES], t = 0; for (int i = 0; i < STAGES; i++) { us[i] = g_us[i] - before[i]; before[i] = g_us[i]; if (i != 0 && i != 20) t += us[i]; }
    if (strncmp(scene_name, "Test", 4)) { since = frame; arm = quick_as_before = 0; return; }
    static unsigned images[2]; images[arm]++;
    if (frame - since > 200 && t < 40000) { n[arm]++; all[arm] += t; square[arm] += (double) t * t; for (int i = 0; i < STAGES; i++) sum[arm][i] += us[i]; }
    seed = seed * 1664525u + 1013904223u; arm = quick_as_before = seed >> 30 & 1;
    if ((n[0] + n[1]) % 600 != 599 || !n[0] || !n[1]) return;
    double m[2]; for (int k = 0; k < 2; k++) { m[k] = all[k] / n[k]; square[k] = square[k]; }
    double v = (square[0] / n[0] - m[0] * m[0]) / n[0] + (square[1] / n[1] - m[1] * m[1]) / n[1]; int margin = 0; while ((double) margin * margin < 4 * v) margin++;
    l_info("quick trial: with %u images %u us, without %u images %u us: gain %d us, give or take %d", n[0], (unsigned) m[0], n[1], (unsigned) m[1], (int) (m[1] - m[0]), margin);
    for (int i = 1; i < STAGES; i++) if (i != 20) { int w = (int) (sum[0][i] / n[0]), o = (int) (sum[1][i] / n[1]); if (o - w > 25 || w - o > 25) l_info("quick trial: stage unity+%06x with %d, without %d", (unsigned) ((uintptr_t) g_orig[i] - so_mod_unity.load_addr), w, o); }
    n[0]++;
    { extern void idle_both(unsigned, unsigned); idle_both(images[0], images[1] ? images[1] : 1); images[0] = images[1] = 0; }
}
#elif defined(BRO_CHRONO)
static void trial_frame(unsigned frame) {
    extern int physics_always, moved_step_by_step, merge_off, emitters_as_before, moved_by_helpers, parallax_all_moved, passes_as_before, physics_as_before, corpses_as_before, meshes_as_before, loop_ours, pad_as_before, rays_as_before, quick_as_before; extern unsigned objects_shown; extern void gl_own(void), gl_give(void);
    static const uint8_t what[10] = { 0, 12, 0, 9, 0, 10, 0, 11, 0, 7 }, col[7] = { 95, 61, 74, 83, 45, 87, 41 };
    extern uint32_t idle_out_us; static uint32_t out_before, out;
    static uint32_t before[7], all_before, sum[7], total, n, objects, gpu; static unsigned level; static int arm;
    if (strncmp(scene_name, "Test", 4)) { level = 0; arm = physics_always = moved_step_by_step = merge_off = emitters_as_before = moved_by_helpers = parallax_all_moved = passes_as_before = physics_as_before = corpses_as_before = meshes_as_before = loop_ours = pad_as_before = rays_as_before = quick_as_before = 0; n = 0; return; }
    if (!level) level = frame;
    uint32_t all = 0; for (int i = 0; i < STAGES; i++) if (i != 0 && i != 20) all += g_us[i];
    unsigned at = frame % 30, block = frame / 30; int chrono = frame % 450 >= 300;
    if (at > 3 && at != 16 && at != 17 && at != 18 && all >= all_before && all - all_before < 300000 && !chrono && frame - level > 160) {
        total += all - all_before; n++; objects += objects_shown;
        for (int i = 0; i < 7; i++) sum[i] += g_us[col[i]] - before[i];
        out += idle_out_us - out_before;
    }
    out_before = idle_out_us; all_before = all; for (int i = 0; i < 7; i++) before[i] = g_us[col[i]];
    if (!chrono && (at == 16 || at == 17)) { gl_own(); uint32_t t = sceKernelGetProcessTimeLow(); glFinish(); gpu = sceKernelGetProcessTimeLow() - t; gl_give(); }
    if (at == 29) {
        if (n > 15) l_info("trial: arm %d total %u draw %u scripts %u late %u emitters %u physics %u renderers %u fixed %u objects %u loops %u gpu %u images %u", arm, (unsigned) (total / n), (unsigned) (sum[0] / n), (unsigned) (sum[1] / n), (unsigned) (sum[2] / n),
                           (unsigned) (sum[3] / n), (unsigned) (sum[4] / n), (unsigned) (sum[5] / n), (unsigned) (sum[6] / n), (unsigned) (objects / n), (unsigned) ((sum[1] + sum[2] + sum[6] - out) / n), (unsigned) gpu, (unsigned) n);
        memset(sum, 0, sizeof sum); out = total = n = objects = gpu = 0;
        arm = what[(block + 1) % 10]; merge_off = arm == 1; emitters_as_before = arm == 2; moved_by_helpers = arm == 3; parallax_all_moved = arm == 4; passes_as_before = arm == 5; physics_as_before = arm == 6; corpses_as_before = arm == 7; meshes_as_before = arm == 8; loop_ours = arm == 9; physics_always = arm == 12; moved_step_by_step = arm == 10; rays_as_before = arm == 11; quick_as_before = arm == 13;
    }
}

#else
static void trial_frame(unsigned frame) { (void) frame; }
#endif
#ifdef BRO_TIR
volatile int test_phase;                 /* 1: standing still, 2: shooting too (input.c) */
static void shooting_frame(uint32_t d) {
    static uint32_t before[STAGES]; static uint64_t sum[3][STAGES], work[3]; static unsigned n[3], hist[3][100]; int p = test_phase;
    for (int i = 0; i < STAGES; i++) { uint32_t t = g_us[i] - before[i]; before[i] = g_us[i]; if (p && d && t < 200000) sum[p][i] += t; }
    if (p && d && d < 300000) { work[p] += d; n[p]++; hist[p][d / 1000 < 99 ? d / 1000 : 99]++; }
    if (n[2] < 300 || n[1] < 300) return;
    for (int q = 1; q < 3; q++) { unsigned k = 0, mid = 0, most = 0, over = 0; for (int i = 0; i < 100; i++) { k += hist[q][i]; if (k * 2 <= n[q]) mid = i + 1; if (k * 10 <= n[q] * 9) most = i + 1; if (i >= 33) over += hist[q][i]; }
        l_info("shooting: %s %u images, %u us each, half under %u ms, 9 in 10 under %u ms, %u above 33 ms", q == 1 ? "without" : "with", n[q], (unsigned) (work[q] / n[q]), mid + 1, most + 1, over); }
    for (int k = 0; k < 14; k++) { int b = 0; int64_t w = 0; for (int i = 1; i < STAGES; i++) if (i != 20) { int64_t e = (int64_t) (sum[2][i] / n[2]) - (int64_t) (sum[1][i] / n[1]); if (e > w) { w = e; b = i; } }
        if (w < 30) break;
        l_info("shooting: stage %3d unity+%06x +%u us (%u, %u)", b, (unsigned) ((uintptr_t) g_orig[b] - so_mod_unity.load_addr), (unsigned) w, (unsigned) (sum[1][b] / n[1]), (unsigned) (sum[2][b] / n[2])); sum[2][b] = 0; }
    memset(sum, 0, sizeof sum); memset(work, 0, sizeof work); memset(n, 0, sizeof n); memset(hist, 0, sizeof hist);
}
#endif
void profile_frame(unsigned frame) {
    static int on = -1;
    static uint64_t last, begin, worst; static uint32_t slow;
    uint64_t now = sceKernelGetProcessTimeWide();
    if (on < 0) {
        char c = 0;
        SceUID f = sceIoOpen(FLAG, SCE_O_RDONLY, 0);
        if (f >= 0) { if (sceIoRead(f, &c, 1) < 1) c = '1'; sceIoClose(f); }
        on = c != 0;
        if (on) {
            stages_install(); modules_log(); memory_log();
            if (c == '2') {
                f = sceIoOpen(FLAG, SCE_O_WRONLY | SCE_O_TRUNC, 0777); if (f >= 0) sceIoClose(f);
                sceIoSync("ux0:", 0);
                g_fd = sceIoOpen(OUT, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
                g_sampling = 1;
                SceUID t = sceKernelCreateThread("bro_sampler", sampler, 0x40, 0x4000, 0, 0, NULL);
                if (t < 0 || sceKernelStartThread(t, 0, NULL) < 0) g_sampling = 0;
            }
        }
    }
    /* File ab.txt = 1: with and without the helper threads in turn, 40 images each (console, 26/12: 0 to 5 % better with); 2: with and without the blocks; 3: drawing jobs of 32 or 128 objects; 4: batching, or drawing jobs without it. time of the game thread per image, waiting for the next image apart. */
    { extern int helpers_asleep, hide_test, nodes_per_job, merge_off; static int what = -1; if (what < 0) { FILE *f = fopen(DATA_PATH "ab.txt", "r"); what = 0; if (f) { if (fscanf(f, "%d", &what) != 1) what = 0; fclose(f); } }
      static uint32_t before, before95, sum[2], draw[2], n[2]; static unsigned since, level; static int state;
      uint32_t all = 0; for (int i = 0; i < STAGES; i++) if (i != 0 && i != 20) all += g_us[i];
      uint32_t d95 = g_us[95] - before95, d = all - before; int reset = all < before; before = all; before95 = g_us[95];
      if (what == 9) { if (on > 0) trial_frame(frame); }
      else if (on > 0 && what > 0 && !strncmp(scene_name, "Test", 4)) {
          if (!level) level = frame;
          if (!reset && ++since > 3 && d < 300000 && frame - level > 160) {           /* not the first seconds of a level: they always fall on the same side */ sum[state] += d; draw[state] += d95; n[state]++; }
          if (frame % 40 == 0) { state = what == 5 ? frame / 40 % 5 == 4 : state ^ 1; since = 0; if (what == 1) helpers_asleep = state; else if (what == 2) hide_test = state; else if (what == 3) nodes_per_job = state ? 128 : 32; else if (what == 5) merge_off = state;
              else *(volatile uint32_t *) (so_mod_unity.load_addr + 0x113360cu) = state ? 3 : 2;       /* g_GfxThreadingMode: same device, read again for each batch */ }
          if (n[0] > 280 && n[1] > (what == 5 ? 100u : 280u)) {
              l_info(what == 5 ? "scenery: in large pieces %u us per image (drawing %u), tile by tile %u us (drawing %u)" : what == 4 ? "batches: put together %u us per image (drawing %u), by jobs one by one %u us (drawing %u)" : what == 3 ? "jobs: of 32 objects %u us per image (drawing %u), of 128 %u us (drawing %u)" : what == 1 ? "helpers: with %u us per image (drawing %u), without %u us (drawing %u)" : "blocks: shown %u us per image (drawing %u), hidden %u us (drawing %u)", (unsigned) (sum[0] / n[0]), (unsigned) (draw[0] / n[0]), (unsigned) (sum[1] / n[1]), (unsigned) (draw[1] / n[1])); if (0) l_info("%u %u %u %u per image (drawing %u), without %u us (drawing %u)", (unsigned) (sum[0] / n[0]), (unsigned) (draw[0] / n[0]), (unsigned) (sum[1] / n[1]), (unsigned) (draw[1] / n[1]));
              memset(sum, 0, sizeof sum); memset(draw, 0, sizeof draw); memset(n, 0, sizeof n);
          }
      } else state = helpers_asleep = hide_test = merge_off = level = 0; }
    /* Slow images of a level, one by one: what took the time (the three longest stages), compilation, C# memory, seconds since the level started. */
    if (on > 0) {
        extern int level_loading(void); extern uint32_t lt_us[], mono_gc_total_us, pthr_waited; static uint32_t prev[STAGES], c0, g0, r0, w0, left = 400; static unsigned in, said; static uint64_t t0; uint32_t d = last ? (uint32_t) (now - last) : 0, own[STAGES];
        for (int i = 0; i < STAGES; i++) { own[i] = g_us[i] >= prev[i] ? g_us[i] - prev[i] : g_us[i]; prev[i] = g_us[i]; }
        extern unsigned messages_all; static unsigned m0; unsigned mm = messages_all - m0; m0 = messages_all; uint32_t cc = lt_us[4] - c0, gg = mono_gc_total_us - g0, rr = lt_us[0] - r0, ww = pthr_waited - w0; c0 += cc; g0 += gg; r0 += rr; w0 += ww;
        if (strncmp(scene_name, "Test", 4) || level_loading()) in = 0;
        else { if (!in++) { t0 = now; said = 0; }
            if (in > 1 && d > SLOW_IMAGE && left && said < 60) { left--; said++; int b[3] = { -1, -1, -1 };
                for (int k = 0; k < 3; k++) for (int i = 1; i < STAGES; i++) if (i != 20 && i != b[0] && i != b[1] && (b[k] < 0 || own[i] > own[b[k]])) b[k] = i;
                char wt[160]; worst_text(wt, sizeof wt);
                l_info("slow image: %u ms, image %u of the level (%u.%u s): unity+%06x %u, unity+%06x %u, unity+%06x %u; compiling %u, C# memory %u, reading %u, waiting %u; %u messages; %s", (unsigned) d / 1000, in, (unsigned) ((now - t0) / 1000000), (unsigned) ((now - t0) / 100000 % 10),
                       (unsigned) ((uintptr_t) g_orig[b[0]] - so_mod_unity.load_addr), (unsigned) own[b[0]] / 1000, (unsigned) ((uintptr_t) g_orig[b[1]] - so_mod_unity.load_addr), (unsigned) own[b[1]] / 1000,
                       (unsigned) ((uintptr_t) g_orig[b[2]] - so_mod_unity.load_addr), (unsigned) own[b[2]] / 1000, (unsigned) cc / 1000, (unsigned) gg / 1000, (unsigned) rr / 1000, (unsigned) ww / 1000, mm, wt);
                extern void quick_steps(char *, unsigned, uint32_t); if (d > 60000) { char st[420]; quick_steps(st, sizeof st, (uint32_t) last); if (st[0]) l_info("slow image: steps: %s", st); } } }
    }
    { extern void quick_steps_clear(void); quick_steps_clear(); }
    worst_image(); worst_on = on > 0;
    /* During a level: how much work in each image, standing still left out? More than 33 ms cannot be shown in time at 30 images per second. */
    static uint16_t work[80]; static uint32_t stages_before, still_before;
    if (on > 0) {
        extern int level_running(void); extern uint32_t pthr_waited; uint32_t sum = 0; for (int i = 0; i < STAGES; i++) if (i != 0 && i != 20) sum += g_us[i];
        uint32_t still = pthr_waited - still_before, d = sum >= stages_before ? sum - stages_before : 0; still_before = pthr_waited; stages_before = sum;
        if (d && level_running() && !strncmp(scene_name, "Test", 4)) { d = d > still ? d - still : 0; work[d / 1000 < 79 ? d / 1000 : 79]++;
#ifdef BRO_TIR
            shooting_frame(d);
#endif
        }
        if (frame % 300 == 0) {
            unsigned n = 0, k = 0, mid = 0, most = 0, over = 0; for (int i = 0; i < 80; i++) n += work[i];
            for (int i = 0; i < 80; i++) { k += work[i]; if (k * 2 <= n) mid = i + 1; if (k * 10 <= n * 9) most = i + 1; if (i >= 33) over += work[i]; }
            if (n) l_info("work in play: %u images, half under %u ms, 9 in 10 under %u ms, %u above 33 ms, %u above 50 ms", n, mid + 1, most + 1, over, ({ unsigned o = 0; for (int i = 50; i < 80; i++) o += work[i]; o; }));
            memset(work, 0, sizeof work);
        }
    }
    if (last) { uint64_t d = now - last; if (d > worst) worst = d; if (d > 50000) slow++; }
    last = now;
    if (g_fd >= 0 && frame % 60 == 30) { samples_write(); last = sceKernelGetProcessTimeWide(); }
    if (frame % 300) return;
    if (begin) {
        uint32_t span = (uint32_t) (now - begin);
        l_info("speed: %u.%u images/s over 300 frames, %u us each, slowest %u ms, %u above 50 ms, swap %u us", (unsigned) (300000000ull / span), (unsigned) (3000000000ull / span % 10), (unsigned) (span / 300),
               (unsigned) (worst / 1000), (unsigned) slow, (unsigned) (g_swap / 300));
        { static unsigned *gc; if (!gc) gc = (unsigned *) so_symbol(&so_mod_mono, "mono_bro_gc");
          if (gc) { l_info("C# memory: %u collections, %u ms in all, longest %u ms", gc[0], gc[1] / 1000, gc[2] / 1000); gc[0] = gc[1] = gc[2] = 0; } }
        { extern unsigned effects_kept, effects_left; if (effects_left) l_info("effects: %u particles, %u left out", effects_kept, effects_left); effects_kept = effects_left = 0; }
        { extern unsigned emitters_all, emitters_empty; if (emitters_all) l_info("emitters per image: %u, %u of them empty", emitters_all / 300, emitters_empty / 300); emitters_all = emitters_empty = 0; }
        { extern unsigned parallax_all, parallax_left; if (parallax_all) l_info("background: %u pieces to move per image, %u of them too far to be seen", parallax_all / 300, parallax_left / 300); parallax_all = parallax_left = 0; }
        { extern unsigned passes_all, passes_empty; l_info("passes per image: %u.%u, %u.%u of them without objects", passes_all / 300, passes_all / 30 % 10, passes_empty / 300, passes_empty / 30 % 10); passes_all = passes_empty = 0; }
        { extern unsigned corpses; if (corpses) l_info("dead enemies lying still: %u.%u per image", corpses / 300, corpses / 30 % 10); corpses = 0; }
        { extern unsigned physics_steps, physics_left, physics_bodies, physics_awake; if (physics_steps) l_info("physics: %u steps in 300 images, %u left out, %u bodies, %u.%u awake", physics_steps, physics_left, physics_bodies / physics_steps, physics_awake / physics_steps, physics_awake * 10 / physics_steps % 10); physics_awake = physics_steps = physics_left = physics_bodies = 0; }
        { extern unsigned active_asked, active_same; l_info("objects switched on or off per image: %u, %u of them already so", active_asked / 300, active_same / 300); active_asked = active_same = 0; }
        { extern unsigned meshes_all, meshes_same; l_info("sprites written per image: %u, %u of them the same", meshes_all / 300, meshes_same / 300); meshes_all = meshes_same = 0; }
        { extern unsigned messages_known, messages_all; static unsigned m1; if (messages_all != m1) l_info("messages: %u in 300 images, %u known", messages_all - m1, messages_known); messages_known = 0; m1 = messages_all; }
        { extern unsigned hits_asked, hits_far; if (hits_asked) l_info("bullets: %u questions in 300 images, nobody near in %u", hits_asked, hits_far); hits_asked = hits_far = 0; }
        { extern void idle_costs(unsigned); extern unsigned music_kept, music_waited, music_together; idle_costs(300); if (music_kept || music_waited || music_together) l_info("music: %u stops avoided, %u restarts avoided, %u started together", music_kept, music_waited, music_together); }
        { extern unsigned area_held, area_grown, area_shrunk; if (area_held | area_grown) l_info("blocks: area grown %u times, kept larger %u times, reduced %u times", area_grown, area_held, area_shrunk); area_held = area_grown = area_shrunk = 0; }
        { extern unsigned idle_skipped, idle_called, idle_retired; l_info("scripts per image: %u called, %u with nothing to do; %u taken out for good", idle_called / 300, idle_skipped / 300, idle_retired); idle_called = idle_skipped = idle_retired = 0;
#if defined(BRO_AUTOPAD) || defined(BRO_CHRONO)
          extern void idle_log(unsigned); idle_log(300);
#endif
        }
        if (on) { extern unsigned rd_ms, rd_kb, rd_calls; threads_log(span); stages_log(300); l_info("profile: files read so far: %u KB in %u reads, %u ms", rd_kb, rd_calls, rd_ms); }
    }
    if (on) { extern int pthr_waits_on; extern void pthr_waits_log(unsigned); if (begin && pthr_waits_on) pthr_waits_log(300); pthr_waits_on = 1;
#ifdef BRO_CHRONO
        extern unsigned camera_seen[16][4]; for (int i = 0; begin && i < 16 && camera_seen[i][0]; i++) if (camera_seen[i][1]) { l_info("camera %08x: %u images, %u objects, nothing to draw in %u images", camera_seen[i][0], camera_seen[i][1], camera_seen[i][2] / camera_seen[i][1], camera_seen[i][3]); camera_seen[i][1] = camera_seen[i][2] = camera_seen[i][3] = 0; }
        extern void made_log(unsigned), active_log(unsigned); if (begin) { made_log(300); active_log(300); }
#ifdef BRO_AUTOPAD
        extern void small_log(void); if (!strncmp(scene_name, "Test", 4)) small_log();
#endif
        extern int moved_noted; extern void moved_log(unsigned); if (begin && moved_noted) moved_log(300); moved_noted = 1;
#endif
    }
    if (on && !begin) { memset(g_us, 0, sizeof g_us); memset(g_max, 0, sizeof g_max); }
    begin = sceKernelGetProcessTimeWide(); worst = 0; slow = 0; g_swap = 0;
}
