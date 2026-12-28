/* chrono.c -- emulator test (BRO_CHRONO): which functions does the game's thread spend its time in?
 * Timed on the game's thread: some of Unity's own functions, the Update/LateUpdate of every class of the game, and every function
 * C# calls in Unity (icalls). Counted: every call libunity and libmono make to the system. Logged every 300 frames in a level. */
#ifdef BRO_CHRONO
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <kubridge.h>
#include <so_util/so_util.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "reimpl/jit.h"
#include "config.h"
#include "utils/logger.h"
#include "utils/scenelog.h"
extern so_module so_mod_unity;
extern int g_draw_thread;

#define TIMED 4096
#define COUNTED 1024
#define CLASSES 512
#define N (TIMED + CLASSES)
static const char *t_name[N]; static uintptr_t t_real[TIMED]; static uint32_t t_us[N], t_self[N], t_calls[N]; static int t_n;
static const char *c_name[COUNTED]; uintptr_t chrono_real[COUNTED]; uint32_t chrono_count[COUNTED]; static int c_n;
static int id_update = -1; static int cl_n;
static struct { uint32_t sp, lr, t0, child; int id; } st[256]; static int depth;

/* Who calls the most frequent ones: thunks that note the caller. */
#define WHO 8
static const char *const w_name[WHO] = { "pthread_getspecific", "pthread_mutex_lock", "poll", "pthread_self", "clock_gettime", "memcmp", "strcmp", "calloc" };
uintptr_t chrono_who_real[WHO]; static struct { uint32_t lr, n; } w_tab[WHO][256];
extern char chrono_whos[];
__attribute__((used)) void chrono_who(int k, uint32_t lr) {
    for (unsigned h = (lr >> 2) % 256, i = 0; i < 256; i++, h = (h + 1) % 256) {
        if (w_tab[k][h].lr == lr) { w_tab[k][h].n++; return; }
        if (!w_tab[k][h].lr) { w_tab[k][h].lr = lr; w_tab[k][h].n = 1; return; }
    }
}
__asm__(".arm\n.balign 16\n.global chrono_whos\nchrono_whos:\n.set i, 0\n.rept 8\n"
    "push {r0-r3, ip, lr}\nmov r0, #i\nmov r1, lr\nbl chrono_who\npop {r0-r3, ip, lr}\nldr ip, [pc, #4]\nldr pc, [ip]\nnop\n.word chrono_who_real + 4 * i\nnop\nnop\nnop\n.set i, i + 1\n.endr\n");
extern char chrono_thunks[], chrono_counters[], chrono_exit[];
__asm__(".arm\n.balign 16\n.global chrono_thunks\nchrono_thunks:\n.set i, 0\n.rept 4096\n"
    "push {r0-r3, ip, lr}\nmovw r0, #i\nmov r1, lr\nadd r2, sp, #24\nbl chrono_enter\nstr r0, [sp, #16]\nstr r1, [sp, #20]\npop {r0-r3, ip, lr}\nbx ip\nnop\nnop\nnop\n.set i, i + 1\n.endr\n"
    ".global chrono_exit\nchrono_exit:\npush {r0-r3}\nadd r0, sp, #16\nbl chrono_leave\nmov lr, r0\npop {r0-r3}\nbx lr\n"
    ".balign 16\n.global chrono_counters\nchrono_counters:\n.set i, 0\n.rept 1024\n"
    "push {r0, r1}\nldr r0, [pc, #20]\nldr r1, [r0]\nadd r1, r1, #1\nstr r1, [r0]\npop {r0, r1}\nldr ip, [pc, #4]\nldr pc, [ip]\n"
    ".word chrono_count + 4 * i\n.word chrono_real + 4 * i\nnop\nnop\n.set i, i + 1\n.endr\n");

static int g_active;                                    /* on for 150 frames out of 450: the others tell the real speed */
static int class_id(void *mb, int which) {
    static struct { void *k; int w, id; } h[2048];
    void *k = *(void **) ((char *) mb + 72);                          /* what Unity keeps per script class */
    for (unsigned j = (((uintptr_t) k >> 4) * 31 + which) % 2048;; j = (j + 1) % 2048) {
        if (h[j].id && h[j].k == k && h[j].w == which) return h[j].id;
        if (h[j].id) continue;
        if (cl_n >= CLASSES - 1) return id_update;
        struct { char *data; char in[60]; } str; memset(&str, 0, sizeof str);
        ((void (*)(void *, void *)) (so_mod_unity.load_addr + 0x72a348u))(&str, mb);       /* GetScriptClassName(), a string by value */
        const char *n = str.data ? str.data : str.in;
        char *t = malloc(80); snprintf(t, 80, "%.60s.%s", n, which == 0 ? "Update" : which == 1 ? "Fixed" : which == 2 ? "Late" : "other");
        h[j].k = k; h[j].w = which; h[j].id = TIMED + cl_n++; t_name[h[j].id] = t; return h[j].id;
    }
}
static int id_fence = -1;
static int fence_id(uint32_t lr) {                                  /* CompleteFenceInternal: one line for each place it is called from */
    static struct { uint32_t lr; int id; } h[64];
    for (unsigned j = (lr >> 2) % 64, i = 0; i < 64; i++, j = (j + 1) % 64) {
        if (h[j].id && h[j].lr == lr) return h[j].id;
        if (h[j].id) continue;
        if (cl_n >= CLASSES - 1) break;
        char *t = malloc(48); snprintf(t, 48, "fence from unity+%x", (unsigned) (lr - so_mod_unity.load_addr));
        h[j].lr = lr; h[j].id = TIMED + cl_n++; t_name[h[j].id] = t; return h[j].id;
    }
    return id_fence;
}
__attribute__((used)) uint64_t chrono_enter(int id, uint32_t lr, uint32_t sp, uint32_t *regs) {
    uint64_t real = t_real[id];
    regs = (uint32_t *) (sp - 24);
    if (!g_active || sceKernelGetThreadId() != g_draw_thread || depth >= 255) return real | (uint64_t) lr << 32;
    int k = id;
    if (id == id_update) k = class_id((void *) regs[0], (int) regs[1]);
    else if (id == id_fence) k = fence_id(lr);
    st[depth].sp = sp; st[depth].lr = lr; st[depth].id = k; st[depth].child = 0; st[depth].t0 = sceKernelGetProcessTimeLow(); depth++;
    return real | (uint64_t) (uintptr_t) chrono_exit << 32;
}
__attribute__((used)) uint32_t chrono_leave(uint32_t sp) {
    uint32_t now = sceKernelGetProcessTimeLow();
    while (depth > 1 && st[depth - 1].sp != sp) depth--;             /* a C# exception went over some of them */
    depth--;
    uint32_t d = now - st[depth].t0; int id = st[depth].id;
    t_calls[id]++; t_us[id] += d; t_self[id] += d > st[depth].child ? d - st[depth].child : 0;
    if (depth) st[depth - 1].child += d;
    return st[depth].lr;
}
static uintptr_t timed(const char *name, uintptr_t real) {
    if (t_n >= TIMED) return real;
    t_name[t_n] = name; t_real[t_n] = real;
    return (uintptr_t) chrono_thunks + 48u * t_n++;
}
/* profil.txt: 9 = the session that measures everything, see trial_frame() in profile.c; 3 = times, 4 = times and counts; anything else: nothing is changed in the engine. */
static int mode(void) {
    static int m = -1;
    if (m < 0) { m = 0; FILE *f = fopen(DATA_PATH "profil.txt", "r"); if (f) { if (fscanf(f, "%d", &m) != 1) m = 0; fclose(f); } }
    return m;
}
uintptr_t chrono_import(const char *name, uintptr_t fn) {
    if (mode() != 4) return fn;
    if (c_n >= COUNTED || !fn) return fn;
    for (int i = 0; i < c_n; i++) if (!strcmp(c_name[i], name)) return fn;
    static const char *const data[] = { "__sF", "_ctype_", "_tolower_tab_", "_toupper_tab_", "environ", "__stack_chk_guard", "in6addr_any", "__progname", "setjmp", "sigsetjmp", "_setjmp" };
    for (unsigned i = 0; i < sizeof data / sizeof *data; i++) if (!strcmp(name, data[i])) return fn;
    if (!strncmp(name, "_ZT", 3) || strstr(name, "page_s") || strstr(name, "PAGE_S")) return fn;
    for (int k = 0; k < WHO; k++) if (!strcmp(name, w_name[k])) { chrono_who_real[k] = fn; fn = (uintptr_t) chrono_whos + 48u * k; }
    c_name[c_n] = name; chrono_real[c_n] = fn;
    return (uintptr_t) chrono_counters + 48u * c_n++;
}
static void (*g_add)(const char *, const void *);
static void add_icall(const char *name, const void *fn) { g_add(name, t_n < TIMED - 64 ? (const void *) timed(strdup(name), (uintptr_t) fn) : fn); }
static void nothing(void) { }
void *chrono_dlsym(const char *name, void *own) {
    if ((mode() == 6 || mode() == 8) && !strncmp(name, "mono_profiler_", 14)) return (void *) nothing;       /* methods.c has the profiler */
    if (mode() == 6 || mode() == 8) return own;
    if (mode() < 3 || strcmp(name, "mono_add_internal_call")) return own;
    g_add = (void (*)(const char *, const void *)) own; return (void *) add_icall;
}
/* Ray casts: how many, how long, how many asked twice (same frame, or the frame before) and does the answer change? */
typedef struct { uint32_t k[8]; uint32_t frame, res, hit[10]; } ray_t;
static ray_t rays[4096]; static uint32_t r_n, r_us, r_same, r_prev, r_diff, r_prev_diff, r_frame, r_seen; static int (*g_ray)(void *, const uint32_t *, uint32_t, uint32_t *, uint32_t, uint32_t);
static int ray(void *q, const uint32_t *r, uint32_t dist, uint32_t *hit, uint32_t mask, uint32_t qti) {
    if (mode() == 9 && !g_active) return g_ray(q, r, dist, hit, mask, qti);
    uint32_t t = sceKernelGetProcessTimeLow();
    int res = g_ray(q, r, dist, hit, mask, qti);
    r_us += sceKernelGetProcessTimeLow() - t; r_n++;
    uint32_t k[8] = { r[0], r[1], r[2], r[3], r[4], r[5], dist, mask }, h = 0;
    for (int i = 0; i < 8; i++) h = (h ^ k[i]) * 16777619u;
    ray_t *e = &rays[(h ^ h >> 15) % 4096];
    if (!memcmp(e->k, k, 32)) {
        int d = e->res != (uint32_t) res || (res && memcmp(e->hit, hit, 40));
        if (e->frame == r_frame) { r_same++; r_diff += d; } else if (e->frame + 1 == r_frame) { r_prev++; r_prev_diff += d; }
    }
    memcpy(e->k, k, 32); e->frame = r_frame; e->res = res; if (res) memcpy(e->hit, hit, 40);
    return res;
}
static void ray_frame(void) {
    r_frame++;
    if (mode() == 9 && !g_active) { r_seen = 0; return; }
    if (++r_seen < 100) return;
    r_seen = 0;
    if (!strncmp(scene_name, "Test", 4)) l_info("rays: %u per frame, %u us; asked again in the frame %u (%u changed), same as the frame before %u (%u changed)", (unsigned) r_n / 100, (unsigned) r_us / 100, (unsigned) r_same / 100, (unsigned) r_diff, (unsigned) r_prev / 100, (unsigned) r_prev_diff);
    r_n = r_us = r_same = r_prev = r_diff = r_prev_diff = 0;
}
/* Unity's jobs, each by its function: most run on the game's thread, inside CompleteFenceInternal. */
static struct { uintptr_t f; uint32_t us, n; } g_jobs[256];
static void job_note(uintptr_t f, uint32_t t0) {
    uint32_t t = sceKernelGetProcessTimeLow() - t0; int i = (int) (f >> 2) % 256;
    for (int k = 0; k < 256 && g_jobs[i].f && g_jobs[i].f != f; k++) i = (i + 1) % 256;
    g_jobs[i].f = f; g_jobs[i].us += t; g_jobs[i].n++;
}
static void job1(void *arg, void (*f)(void *)) { if (!g_active || sceKernelGetThreadId() != g_draw_thread) { f(arg); return; } uint32_t t = sceKernelGetProcessTimeLow(); f(arg); job_note((uintptr_t) f, t); }
static void job2(void *arg, uint32_t i, void (*f)(void *, uint32_t)) { if (!g_active || sceKernelGetThreadId() != g_draw_thread) { f(arg, i); return; } uint32_t t = sceKernelGetProcessTimeLow(); f(arg, i); job_note((uintptr_t) f, t); }
static void jobs_install(void) {
    uint32_t *a = (uint32_t *) (so_mod_unity.load_addr + 0x6b3e74u), *b = (uint32_t *) (so_mod_unity.load_addr + 0x6b3e88u), *v = (uint32_t *) (so_mod_unity.load_addr + 0x9a5cb0u) + 16;
    if (*a != 0xe12fff31u || *b != 0xe12fff32u) { l_warn("chrono: jobs: %08x %08x", (unsigned) *a, (unsigned) *b); return; }
    v[0] = 0xe51ff004u; v[1] = (uint32_t) (uintptr_t) job1; v[2] = 0xe51ff004u; v[3] = (uint32_t) (uintptr_t) job2;
    *a = 0xeb000000u | (((uint32_t) (uintptr_t) v - (uint32_t) (uintptr_t) a - 8) >> 2 & 0xffffffu);
    *b = 0xeb000000u | (((uint32_t) (uintptr_t) (v + 2) - (uint32_t) (uintptr_t) b - 8) >> 2 & 0xffffffu);
}
static void jobs_log(int div) {
    for (int k = 0; k < 16; k++) {
        int b = 0; for (int i = 1; i < 256; i++) if (g_jobs[i].us > g_jobs[b].us) b = i;
        if (g_jobs[b].us / div < 15) break;
        l_info("chrono: job %6u us, %u.%u times: unity+%x", (unsigned) g_jobs[b].us / div, (unsigned) g_jobs[b].n / div, (unsigned) g_jobs[b].n * 10 / div % 10, (unsigned) (g_jobs[b].f - so_mod_unity.load_addr)); g_jobs[b].us = 0;
    }
}
void chrono_install(void) {
    if (mode() < 3) return;
    if (mode() == 9) { extern void methods_allocs(void); methods_allocs(); }
    if (mode() != 6 && mode() < 8) jobs_install();
    if (mode() == 6 || mode() >= 8) { extern void methods_install(void); methods_install(); return; }
    if (mode() == 5) { extern void moved_test(void); moved_test(); }
    static const struct { uint32_t at; const char *n; } f[] = {
        { 0x7297b8, "CallUpdateMethod" }, { 0x426630, "RenderManager::RenderCameras" }, { 0x425b30, "RenderOffscreenCameras" }, { 0x3fdcc4, "UpdateAllRenderers" },
        { 0x3fad20, "CullScene" }, { 0x408e74, "PrepareSceneNodes" }, { 0x4095bc, "ScheduleSceneNodesJobs" }, { 0x452b74, "CullDynamicScene" }, { 0x478830, "DoForwardShaderRenderLoop" }, { 0x476da0, "ForwardRenderLoopJob" },
        { 0x480594, "RenderImageFilters" }, { 0x46e144, "BatchRenderer::Flush" }, { 0x46e26c, "RenderSingleWithPass" }, { 0x6b2e38, "CompleteFenceInternal" }, { 0x53c414, "Client::DrawBuffers" }, { 0x53c104, "Client::UpdateBuffer" },
        { 0x4be5d4, "Physics SyncTransforms" }, { 0x4bd814, "Physics Simulate" }, { 0x366d80, "AnimationManager::Update" }, { 0x5fb6f4, "RenderTexture::SetActive" }, { 0x6ffa28, "SendMessageToEveryone" },
        { 0x729e14, "InvokeMethodOrCoroutine" }, { 0x72906c, "CallMethodInactive" }, { 0x729604, "DoGUI" }, { 0x72afe0, "CallAwake" }, { 0x541e50, "Client::AcquireThreadOwnership" }, { 0x54194c, "Client::PresentFrame" }, { 0x5381a8, "Client::submit" },
        { 0x3fa0e0, "Camera::CustomCull" }, { 0x3fe1cc, "Camera::CustomRender" }, { 0x406330, "BeginRenderingStack" }, { 0x4065d4, "EndStereoRendering" }, { 0x425894, "ApplyPendingAddRemoveNodes" }, { 0x5dee68, "ClearIntermediateRenderers" }, { 0x40a688, "~CullResults" },
        { 0x452d10, "CullDynamicObjectsJob" }, { 0x452fb4, "CullDynamicSceneCombineJob" }, { 0x429624, "PrepareSceneNodesJob" }, { 0x409800, "PrepareSceneNodesJobCombine" }, { 0x473a24, "CollectForwardObjectsJob" }, { 0x476b5c, "AssignProjectorQueuesJob" },
        { 0x64e750, "MeshRendererTransformChangedJob" }, { 0x9001a0, "GetAndClearChangedTransformsForMultipleSystemsJob" }, { 0x900040, "GetAndClearChangedTransformsJob" }, { 0x8ff9dc, "BatchJob" }, { 0x4551dc, "GenerateCombinedDynamicVisibleListJob" }, { 0x427524, "ExecuteRenderQueueJob" },
        { 0x40944c, "PresizeOutputJob" }, { 0x487a40, "SortJob forward 1" }, { 0x486d28, "SortJob forward 2" }, { 0x65ee70, "SpriteRendererTransformChangedJob" }, { 0x2034d0, "ParticleRenderer::CalculateWorldMatrixAndBoundsJob" }, { 0x5f1e50, "LineRenderer::CalculateWorldMatrixAndBoundsJob" }, { 0x677ba4, "DeformSkinnedMeshJob" }, { 0x468228, "CullAllPerObjectLightsJob" }, { 0x4196d8, "BlendLightProbesJob" }, { 0x4be2fc, "StoreInterpolationPosesJob" },
        { 0x812450, "ParticleSystem::UpdateFunction" }, { 0x8120d8, "ParticleSystem::Update2" }, { 0x426d58, "UpdatePreviousFrameMatrices" }, { 0x3fc468, "InvokeOnRenderObject" } };
    uint32_t *relay = (uint32_t *) ((uintptr_t) jit_pool_base() + 8 * 1024 * 1024 - 2048);
    for (unsigned i = 0; i < sizeof f / sizeof *f; i++) {
        if (!i) { extern void (*g_call_update)(void *, int); g_call_update = (void (*)(void *, int)) timed(f[i].n, (uintptr_t) g_call_update); id_update = t_n - 1; continue; }     /* behind idle.c */
        uint32_t *p = (uint32_t *) (so_mod_unity.load_addr + f[i].at); int bad = 0;
        for (int k = 0; k < 2; k++) if ((p[k] & 0x0e000000u) == 0x0a000000u || ((p[k] >> 16 & 15) == 15 && (p[k] & 0x0ff00000u) != 0x03000000u && (p[k] & 0x0fff0000u) != 0x092d0000u)) bad = 1;
        if (bad) { l_warn("chrono: %s starts with %08x %08x: left out", f[i].n, (unsigned) p[0], (unsigned) p[1]); continue; }
        relay[0] = p[0]; relay[1] = p[1]; relay[2] = 0xe51ff004u; relay[3] = (uint32_t) (p + 2);
        uintptr_t t = timed(f[i].n, (uintptr_t) relay); if (!i) id_update = t_n - 1;
        if (!strcmp(f[i].n, "CompleteFenceInternal")) id_fence = t_n - 1;
        hook_arm((uintptr_t) p, t); relay += 4;
    }
    if (mode() == 5) { uint32_t *p = (uint32_t *) (so_mod_unity.load_addr + 0x4c2c48);
      relay[0] = p[0]; relay[1] = p[1]; relay[2] = 0xe51ff004u; relay[3] = (uint32_t) (p + 2); g_ray = (void *) relay; hook_arm((uintptr_t) p, (uintptr_t) ray); relay += 4; }
    so_flush_caches(&so_mod_unity);
    kuKernelFlushCaches((void *) ((uintptr_t) jit_pool_base() + 8 * 1024 * 1024 - 2048), 2048);
    l_info("chrono: %d functions timed, %d counted", t_n, c_n);
}
void chrono_frame(unsigned frame) {
    if (mode() < 3) return;
    if (mode() == 6 || mode() == 9) { extern void methods_frame(unsigned); methods_frame(frame); return; }
    if (mode() == 8) { extern void methods_load(void); methods_load(); return; }
    if (mode() == 7) {                                              /* the loading of a level, from the loading screen to its first images */
        static int in, after;
        if (!in && !strcmp(scene_name, "LoadingScreen")) { in = 1; after = 0; memset(t_self, 0, sizeof t_self); memset(t_us, 0, sizeof t_us); memset(t_calls, 0, sizeof t_calls); depth = 0; g_active = 1; }
        if (in && !strncmp(scene_name, "Test", 4) && ++after == 3) {
            g_active = in = 0;
            l_info("load: ===== level");
            for (int k = 0; k < 90; k++) {
                int b = 0; for (int i = 1; i < N; i++) if (t_self[i] > t_self[b]) b = i;
                if (t_self[b] < 4000) break;
                l_info("load: self %6u ms total %6u ms calls %7u  %s", (unsigned) t_self[b] / 1000, (unsigned) t_us[b] / 1000, (unsigned) t_calls[b], t_name[b]); t_self[b] = 0;
            }
        }
        return;
    }
    if (mode() == 5 || mode() == 9) ray_frame();
    static int now, frames;
    int want = mode() == 4 || frame % 450 >= 300;
    if (now) frames++;
    if (!(now && frames >= 300) && want == now) return;           /* nothing starts or ends */
    if (now && !want) g_active = 0;
    int ended = now; now = want;
    int div = frames ? frames : 1; frames = 0;
    if (!ended) goto clear;
    if (!strncmp(scene_name, "Test", 4)) {
        l_info("chrono: ===== frames up to %u, per frame", frame);
        jobs_log(div);
        for (int k = 0; k < 70; k++) {
            int b = 0; for (int i = 1; i < N; i++) if (t_self[i] > t_self[b]) b = i;
            if (t_self[b] / div < 8) break;
            l_info("chrono: self %6u us total %6u us calls %5u.%u  %s", (unsigned) t_self[b] / div, (unsigned) t_us[b] / div, (unsigned) t_calls[b] / div, (unsigned) t_calls[b] * 10 / div % 10, t_name[b]);
            t_self[b] = 0;
        }
        for (int k = 0; k < 45; k++) {
            int b = 0; for (int i = 1; i < c_n; i++) if (chrono_count[i] > chrono_count[b]) b = i;
            if (chrono_count[b] < 10u * div) break;
            l_info("chrono: count %7u  %s", (unsigned) chrono_count[b] / div, c_name[b]);
            chrono_count[b] = 0;
        }
        extern so_module so_mod_mono;
        for (int k = 0; k < WHO; k++) for (int j = 0; j < 12; j++) {
            int b = 0; for (int i = 1; i < 256; i++) if (w_tab[k][i].n > w_tab[k][b].n) b = i;
            if (w_tab[k][b].n < 15u * div) break;
            uint32_t a = w_tab[k][b].lr, m = a - so_mod_mono.load_addr, u = a - so_mod_unity.load_addr;
            l_info("chrono: who %6u  %s from %s+0x%x", (unsigned) w_tab[k][b].n / div, w_name[k], m < 0x400000 ? "mono" : u < 0x1200000 ? "unity" : "?", (unsigned) (m < 0x400000 ? m : u < 0x1200000 ? u : a));
            w_tab[k][b].n = 0;
        }
    }
        { extern void chrono_cameras(void); static int c; if (!strncmp(scene_name, "Test", 4) && c++ < 4) chrono_cameras(); }
clear:
    memset(g_jobs, 0, sizeof g_jobs);
    if (want && !g_active) { depth = 0; g_active = 1; }
    memset(w_tab, 0, sizeof w_tab);
    memset(t_self, 0, sizeof t_self); memset(t_us, 0, sizeof t_us); memset(t_calls, 0, sizeof t_calls); memset(chrono_count, 0, sizeof chrono_count);
}
#endif
#ifdef BRO_CHRONO
/* Every active camera, once per 300 frames: what does it draw, where to? */
void chrono_cameras(void) {
    extern so_module so_mod_mono;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
    typedef void *(*p1)(const void *); typedef void *(*p3)(void *, const char *, const char *); typedef void *(*pm)(void *, const char *, int);
    typedef void *(*pi)(void *, void *, void **, void **);
    p1 image = M(p1, "mono_image_loaded"), unbox = M(p1, "mono_object_unbox"), utf = M(p1, "mono_string_to_utf8"); p3 cls = M(p3, "mono_class_from_name"); pm meth = M(pm, "mono_class_get_method_from_name"); pi inv = M(pi, "mono_runtime_invoke");
    void *im = image("UnityEngine.CoreModule"); if (!im) return;
    void *cam = cls(im, "UnityEngine", "Camera"), *obj = cls(im, "UnityEngine", "Object"), *beh = cls(im, "UnityEngine", "Component"), *go = cls(im, "UnityEngine", "GameObject"), *tex = cls(im, "UnityEngine", "Texture");
    void *exc = NULL; uint32_t *arr = inv(meth(cam, "get_allCameras", 0), NULL, NULL, &exc);
    if (!arr) return;
    unsigned n = arr[3]; void **e = (void **) (arr + 4);
#define I(c, m, o) inv(meth(c, m, 0), o, NULL, &exc)
    for (unsigned i = 0; i < n && i < 32; i++) {
        void *g = I(beh, "get_gameObject", e[i]), *t = I(cam, "get_targetTexture", e[i]);
        const char *nm = utf(I(obj, "get_name", e[i])); (void) go;
        void *cf = I(cam, "get_clearFlags", e[i]); int w = 0, h = 0;
        if (t) { w = *(int *) unbox(I(cam, "get_pixelWidth", e[i])); h = *(int *) unbox(I(cam, "get_pixelHeight", e[i])); }
        l_info("camera %u: %s mask %08x depth %d.%d clear %d ortho %d target %s %dx%d", i, nm, *(unsigned *) unbox(I(cam, "get_cullingMask", e[i])), (int) *(float *) unbox(I(cam, "get_depth", e[i])), 0,
               *(int *) unbox(cf), *(uint8_t *) unbox(I(cam, "get_orthographic", e[i])), t ? "texture" : "screen", w, h);
        (void) tex;
        void *mb = cls(im, "UnityEngine", "MonoBehaviour"), *bh = cls(im, "UnityEngine", "Behaviour");
        void *a[1] = { M(void *(*)(void *, void *), "mono_type_get_object")(M(void *(*)(void), "mono_domain_get")(), M(p1, "mono_class_get_type")(mb)) };
        uint32_t *cs = inv(meth(go, "GetComponents", 1), g, a, &exc);
        for (unsigned j = 0; cs && j < cs[3]; j++) { void *c = ((void **) (cs + 4))[j]; if (c) l_info("camera %u:   script %s enabled %d", i, M(const char *(*)(void *), "mono_class_get_name")(M(p1, "mono_object_get_class")(c)), *(uint8_t *) unbox(I(bh, "get_enabled", c))); }
        l_info("camera %u:   near %d far %d size %d z %d", i, (int) *(float *) unbox(I(cam, "get_nearClipPlane", e[i])), (int) *(float *) unbox(I(cam, "get_farClipPlane", e[i])), (int) *(float *) unbox(I(cam, "get_orthographicSize", e[i])),
               (int) ((float *) unbox(inv(meth(cls(im, "UnityEngine", "Transform"), "get_position", 0), I(beh, "get_transform", e[i]), NULL, &exc)))[2]);
    }
#undef I
#undef M
}
#endif
