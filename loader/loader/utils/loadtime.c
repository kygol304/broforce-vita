/* loadtime.c -- where the time of a loading goes (see loadtime.h). */
#include <stdio.h>
#include "utils/loadtime.h"
#include <string.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <so_util/so_util.h>
#include "config.h"
#include "utils/logger.h"
extern so_module so_mod_mono; extern int g_draw_thread; extern char scene_name[]; extern volatile unsigned pthr_frames;
uint32_t lt_us[TM_N], lt_n[TM_N];
void loadtime_add(int what, uint32_t from) {
    if (sceKernelGetThreadId() != g_draw_thread) return;
    lt_us[what] += sceKernelGetProcessTimeLow() - from; lt_n[what]++;
}
void loadtime_log(const char *where) {
    static uint32_t us[TM_N], n[TM_N], gc_n, gc_us, last; static unsigned frames;
    static const char *const name[TM_N] = { "reading", "unpacking", "waiting for the reader", "pictures", "compiling C#" };
    uint32_t now = sceKernelGetProcessTimeLow();
    char b[320]; int k = 0;
    for (int i = 0; i < TM_N; i++) { k += sceClibSnprintf(b + k, sizeof b - k, ", %s %u ms (%u)", name[i], (unsigned) (lt_us[i] - us[i]) / 1000, (unsigned) (lt_n[i] - n[i])); us[i] = lt_us[i]; n[i] = lt_n[i]; }
    extern uint32_t mono_gc_total_n, mono_gc_total_us;
    l_info("time: %s: %u ms, %u images%s, C# memory %u ms (%u)", where, (unsigned) (now - last) / 1000, pthr_frames - frames, b, (unsigned) (mono_gc_total_us - gc_us) / 1000, (unsigned) (mono_gc_total_n - gc_n));
    gc_us = mono_gc_total_us; gc_n = mono_gc_total_n; last = now; frames = pthr_frames;
}
/* The counters of the C# memory start again from zero every 300 images (profile.c): followed here. */
uint32_t mono_gc_total_n, mono_gc_total_us;
void loadtime_frame(void) {
    static uint32_t *gc, n, us; static char scene[32]; static int after;
    if (!gc && !(gc = (uint32_t *) so_symbol(&so_mod_mono, "mono_bro_gc"))) return;
    if (gc[0] < n) n = us = 0;
    /* our Mono of 27/12, evening: the marking shared between the three cores. While loading, one collection in two without, to compare. File coeurs.txt: never. */
    {   static unsigned *help, *sums, before; static int alone = -1; extern int level_running(void);
        if (alone < 0) { FILE *f = fopen(DATA_PATH "coeurs.txt", "r"); alone = f != NULL; if (f) fclose(f); help = (unsigned *) so_symbol(&so_mod_mono, "mono_bro_gc_helpers"); sums = (unsigned *) so_symbol(&so_mod_mono, "mono_bro_gc_sums"); }
        if (help && sums) {
            *help = alone ? 0 : level_running() && sums[0] > 5 && sums[3] > 5 ? sums[4] / sums[3] < sums[1] / sums[0] : 2;            /* in play: whatever was the fastest while loading */
            if (sums[0] + sums[3] >= before + 5) { before = sums[0] + sums[3];
                l_info("C# memory: one core: %u collections, marking %u ms each, whole %u ms; three cores: %u, marking %u ms, whole %u ms", sums[0], sums[0] ? sums[1] / sums[0] / 1000 : 0, sums[0] ? sums[2] / sums[0] / 1000 : 0,
                       sums[3], sums[3] ? sums[4] / sums[3] / 1000 : 0, sums[3] ? sums[5] / sums[3] / 1000 : 0); }
        } }
    mono_gc_total_n += gc[0] - n; mono_gc_total_us += gc[1] - us; n = gc[0]; us = gc[1];
    if (strncmp(scene, scene_name, sizeof scene - 1)) { char w[80]; sceClibSnprintf(w, sizeof w, "%s until %s", scene, scene_name); loadtime_log(w); strncpy(scene, scene_name, sizeof scene - 1); after = 60; }
    else if (after && !--after) loadtime_log("60 images after");
}
/* mono_jit_compile_method_with_opt of our own Mono (scripts/compiler_mono.sh), by its place: checked by its first instructions, replaced by a jump. */
uint32_t g_compile_rest; static int g_deep;
__attribute__((naked)) static void *compile_original(void *m, uint32_t opt, void *c, void *d) {
    (void) m; (void) opt; (void) c; (void) d;
    __asm__ volatile("push {r4, r5, r6, r7, r8, r9, sl, fp, lr}\n mov r4, r0\n ldr ip, 1f\n ldr pc, [ip]\n 1: .word g_compile_rest\n");
}
static void *compile(void *m, uint32_t opt, void *c, void *d) {
    if (sceKernelGetThreadId() != g_draw_thread || g_deep) return compile_original(m, opt, c, d);
    uint32_t t = sceKernelGetProcessTimeLow(); g_deep = 1; void *r = compile_original(m, opt, c, d); g_deep = 0;
    loadtime_add(TM_COMPILE, t); return r;
}
void loadtime_install(void) {
    void **ours = (void **) so_symbol(&so_mod_mono, "mono_bro_compile");      /* from 27/12, evening: the source says where it is */
    uint32_t *f = ours ? (uint32_t *) *ours : (uint32_t *) (so_mod_mono.load_addr + 0x22cecu);
    if (!so_symbol(&so_mod_mono, "mono_bro_version") || f[0] != 0xe92d4ff0u || f[1] != 0xe1a04000u || (!ours && f[2] != 0xe24dd034u)) { l_info("time: compilation not measured: %08x %08x", (unsigned) f[0], (unsigned) f[1]); return; }
    g_compile_rest = (uint32_t) (uintptr_t) (f + 2);
    hook_arm((uintptr_t) f, (uintptr_t) &compile);
}
