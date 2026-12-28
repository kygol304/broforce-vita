/* music.c -- the two tracks of a level, kept open.
 * The game plays a calm track and a violent one, and changes from one to the other with the fight: it stops the one that has become silent (under 1 %) and, the next time, starts it
 * again and moves it to the place of the other. Both are read from the card as they play: opening one again and looking for the place costs some 75 to 230 ms on the
 * console, on the game's own thread; and at the start of a level, while the volume rises from zero, this can happen at every image. Here the silent one goes on
 * playing, silent, and both start together. Only inside Sound.LateUpdate, only for these two: every other stop is a real one. File musique.txt: as in the original. */
#include <psp2/kernel/processmgr.h>
#include <so_util/so_util.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "utils/logger.h"
#include "utils/worst.h"
extern so_module so_mod_unity, so_mod_mono;
extern void (*g_call_update)(void *, int);
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
#define UN(t, at) ((t) (so_mod_unity.load_addr + (at)))
static void (*g_play)(uint32_t *, uint32_t, uint32_t, uint32_t), (*g_stop)(uint32_t *); static int (*g_playing)(uint32_t *);
static uint32_t at_low, at_high, at_use, at_delay; static int g_ready;
static uint32_t *g_track[2]; static uint32_t g_asked[2]; static int g_inside, g_started, g_pair;      /* g_pair: images during which the other track may still be started: the first takes a moment to open */
unsigned music_kept, music_waited, music_together;
static void note(const char *what, const uint32_t *o, uint32_t t) {          /* which call of Sound.LateUpdate takes long? */
    static int left = 60; t = sceKernelGetProcessTimeLow() - t;
    if (t > 4000 && g_inside && left > 0) { left--; l_info("music: %s of %s: %u us", what, o == g_track[0] ? "the calm track" : o == g_track[1] ? "the violent track" : "another sound", (unsigned) t); }
}
static void (*g_seek)(uint32_t *, float);
static int which(const uint32_t *o) { return o && o == g_track[0] ? 0 : o && o == g_track[1] ? 1 : -1; }
static void play(uint32_t *o, uint32_t pad, uint32_t lo, uint32_t hi) {
    int k = which(o);
    if (k >= 0) { g_asked[k] = sceKernelGetProcessTimeLow() | 1; if (g_inside) g_started = 1; }
    uint32_t t = sceKernelGetProcessTimeLow(); g_play(o, pad, lo, hi); note("start", o, t);
}
static void seek(uint32_t *o, float to) { uint32_t t = sceKernelGetProcessTimeLow(); g_seek(o, to); note("move", o, t); }
static void stop(uint32_t *o) {
    int k = which(o);
    if (k >= 0) {
        if (g_inside && o[2] && UN(float (*)(uint32_t), 0x1a9698u)(o[2]) < 0.0101f) {
            /* just started without a sound and still being opened: "not playing" yet, but it must not be stopped either */
            if ((g_playing(o) & 0xff) || (g_asked[k] && sceKernelGetProcessTimeLow() - g_asked[k] < 3000000u)) { music_kept++; return; }
        }
        else g_asked[k] = 0;
    }
    uint32_t t = sceKernelGetProcessTimeLow(); g_stop(o); note("stop", o, t);
}
static int playing(uint32_t *o) {
    int r = g_playing(o), k;
    if ((r & 0xff) || !g_inside || (k = which(o)) < 0 || !g_asked[k]) return r;
    if (sceKernelGetProcessTimeLow() - g_asked[k] < 1000000u) { music_waited++; return 1; }      /* asked for less than a second ago, still being opened: not again at each image */
    return r;
}
/* taken by name when Unity declares its functions to Mono, before any script runs */
const void *music_icall(const char *name, const void *fn) {
    if (strncmp(name, "UnityEngine.AudioSource::", 25)) return fn;
    static const struct { const char *n; void *old; const void *to; } w[] = { { "Play", &g_play, (const void *) &play }, { "Stop", &g_stop, (const void *) &stop }, { "get_isPlaying", &g_playing, (const void *) &playing }, { "set_time", &g_seek, (const void *) &seek } };
    for (int i = 0; i < 4; i++) if (!strcmp(name + 25, w[i].n)) { *(const void **) w[i].old = fn; return w[i].to; }
    return fn;
}
void music_learn(void *k) {
    static int done; if (done) return;
    done = 1;
    FILE *f = fopen(DATA_PATH "musique.txt", "r"); if (f) { fclose(f); return; }
    static const char *const n[4] = { "lowIntensityMusic", "highIntensityMusic", "useMusicIntensity", "playDelay" }; uint32_t *const to[4] = { &at_low, &at_high, &at_use, &at_delay };
    for (int i = 0; i < 4; i++) { void *d = M(void *(*)(void *, const char *), "mono_class_get_field_from_name")(k, n[i]); if (!d) { l_warn("music: no field %s", n[i]); return; } *to[i] = M(uint32_t (*)(void *), "mono_field_get_offset")(d); }
    if (!g_play || !g_stop || !g_playing || !g_seek) { l_warn("music: a function is missing: %p %p %p %p", (void *) g_play, (void *) g_stop, (void *) g_playing, (void *) g_seek); return; }
    g_ready = 1; l_info("music: both tracks kept open");
}
/* in place of the call of Sound.LateUpdate */
void music_late(void *mb, uint8_t *o) {
    if (!g_ready || !o) { g_call_update(mb, 1); return; }
    g_track[0] = *(uint32_t **) (o + at_low); g_track[1] = *(uint32_t **) (o + at_high);
    /* The music of a level starts 1.5 s after its first image: 140 ms on the console to open both tracks, in full view. At the first image, which is behind the loading picture, nobody sees it. */
    { extern char scene_name[]; extern void quick_level_begins(void); float *delay = (float *) (o + at_delay); if (*delay > 0.034f && !strncmp(scene_name, "Test", 4)) { *delay = 0.001f; quick_level_begins(); l_info("music: with the first image of the level"); } }
    g_inside = 1; g_started = 0; g_call_update(mb, 1);
    if (g_started) g_pair = 90;
    if (g_pair > 0 && o[at_use]) { g_pair--;                        /* one of them has just started: the other one too, without a sound, now rather than in the middle of the first fight */
        for (int i = 0; i < 2; i++) { uint32_t *t = g_track[i], *other = g_track[!i];
            if (t && other && t[2] && other[2] && (g_playing(other) & 0xff) && !(g_playing(t) & 0xff) && (!g_asked[i] || sceKernelGetProcessTimeLow() - g_asked[i] > 1000000u)) {
                UN(void (*)(uint32_t, float), 0x1a5388u)(t[2], 0.0f); g_asked[i] = sceKernelGetProcessTimeLow() | 1; { uint32_t now = sceKernelGetProcessTimeLow(); g_play(t, 0, 0, 0); note("silent start", t, now); } music_together++; g_pair = 0; } }
    }
    g_inside = 0;
}
