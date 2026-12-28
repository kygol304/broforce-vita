/* moved.c -- Unity's BatchJob(BatchJobDataSingle*), rewritten.
 * Whenever something moved, each part of the engine that wants to know (drawing, physics...) gets the list from the changed groups of objects. Unity
 * walks every object of the group one after the other: Broforce keeps a whole level, 15000 objects, under one parent, and 50000 were
 * looked at per image for 500 that had moved, several milliseconds on the console. Same walk and same order here, in fewer instructions,
 * and with the next ones already on their way from memory (they follow each other five times out of six). */
#include <stdint.h>
#include <string.h>
#include "utils/logger.h"
#include <arm_neon.h>
typedef struct { uint32_t capacity, w1[7]; uint32_t changed[2]; uint32_t w10[6]; uint32_t *masks, *wanted; uint32_t w18[2]; int32_t *next; } group;   /* TransformHierarchy */
_Static_assert(__builtin_offsetof(group, changed) == 32 && __builtin_offsetof(group, masks) == 64 && __builtin_offsetof(group, next) == 80, "TransformHierarchy");
typedef void (*found_f)(uint32_t arg, uint32_t part, uint32_t (*who)[2], uint32_t (*what)[2], uint32_t n);

/* The places of a group nobody uses form a pile: 'w1[0]' is its top, 'next' leads down. Taking one writes all of it, giving one back leaves the old marks
 * there. Wipe them, and note in 'wanted' (which has no meaning there) how far down this has been done: usually nothing or a few places to do. */
static void __attribute__((noinline)) wipe_unused(group *g) {
    for (int32_t k = (int32_t) g->w1[0]; k != -1; k = g->next[k]) {
        uint32_t *w = g->wanted + k * 2; if ((w[0] & w[1]) == 0xffffffffu) break;
        g->masks[k * 2] = g->masks[k * 2 + 1] = 0; w[0] = w[1] = 0xffffffffu;
    }
}
/* A new group: all its places are unused, and its memory may be the one of an older group. */
void moved_new_group(void *p) {
    group *g = p; if (!g || g->capacity < 256) return;
    memset(g->masks, 0, g->capacity * 8); memset(g->wanted, 0xff, g->capacity * 8);
}
int moved_no_mark;                           /* new groups are not announced: step by step only */
int moved_step_by_step;                      /* for the comparison of profile.c */
#ifdef BRO_MOVED_CHECK
#include <psp2/kernel/processmgr.h>
static void check(group *g, uint32_t lo, uint32_t hi, uint32_t found) {
    static unsigned n, bad, all; uint32_t c = 0; for (int32_t k = 0; k != -1; k = g->next[k]) c += ((g->masks[k * 2] & lo) | (g->masks[k * 2 + 1] & hi)) != 0;
    n++; all += c; if (c != found) { if (++bad < 20) l_warn("moved: %u found in a straight line, %u step by step", (unsigned) found, (unsigned) c); }
    if (n % 20000 == 0) l_info("moved: %u walks compared, %u objects, %u different", n, all, bad);
}
#endif

static uint32_t batch(uint32_t *job) {
    uint32_t hits = 0;
    uint32_t *d = (uint32_t *) job[0], part = job[1], *range = d + part * 3 + 5, kept = 0, n = 0;
    uint32_t from = range[0], to = from + range[1];
    if (from >= to) { range[1] = 0; return 0; }
    const uint32_t lo = d[2], hi = d[3];
    group **list = *(group ***) d[4];
    found_f found = (found_f) d[56];
    uint32_t who[32][2], what[32][2];
    for (uint32_t i = from; i < to; i++) {
        group *g = list[i];
        uint32_t a = g->changed[0] & ~d[58], b = g->changed[1] & ~d[59];
        if ((a & lo) | (b & hi)) {
            uint32_t *m = g->masks; const int32_t *next = g->next; const uint32_t cap = g->capacity;
#define HIT(k) do { q[0] &= ~lo; q[1] &= ~hi; who[n][0] = (uint32_t) g; who[n][1] = (uint32_t) (k); what[n][0] = x; what[n][1] = y; hits++; \
                    if (++n == 32) { found(d[55], part, who, what, 32); n = 0; } } while (0)
            if (cap >= 256 && !moved_step_by_step && !moved_no_mark) {
                /* a big group: its marks lie side by side, 8 bytes each. In a straight line, 32 objects at a time, without following the order of the objects */
                wipe_unused(g);
#ifdef BRO_MOVED_CHECK
                uint32_t c0 = 0; for (uint32_t k = 0; k < cap; k++) c0 += ((m[k * 2] & lo) | (m[k * 2 + 1] & hi)) != 0;
                check(g, lo, hi, c0);
#endif
                const uint32x4_t want = vcombine_u32(vset_lane_u32(hi, vdup_n_u32(lo), 1), vset_lane_u32(hi, vdup_n_u32(lo), 1));
                for (uint32_t k = 0; k < cap; k += 32) {
                    uint32_t *r = m + k * 2, end = 32;
                    if (k + 32 <= cap) {
                        __builtin_prefetch(r + 128); __builtin_prefetch(r + 136); __builtin_prefetch(r + 144); __builtin_prefetch(r + 152);
                        __builtin_prefetch(r + 160); __builtin_prefetch(r + 168); __builtin_prefetch(r + 176); __builtin_prefetch(r + 184);
                        uint32x4_t z = vld1q_u32(r); for (int j = 4; j < 64; j += 4) z = vorrq_u32(z, vld1q_u32(r + j));
                        z = vandq_u32(z, want); uint32x2_t h = vorr_u32(vget_low_u32(z), vget_high_u32(z));
                        if (!vget_lane_u64(vreinterpret_u64_u32(h), 0)) continue;
                    } else end = cap - k;
                    for (uint32_t j = 0; j < end; j++) { uint32_t *q = r + j * 2, x = q[0] & lo, y = q[1] & hi; if (x | y) HIT(k + j); }
                }
            } else {
                int32_t k = 0;
                do {
                    uint32_t *q = m + k * 2, x = q[0] & lo, y = q[1] & hi;
                    __builtin_prefetch(q + 24); __builtin_prefetch(next + k + 24);       /* three and two and a half cache lines ahead */
                    if (__builtin_expect(x | y, 0)) HIT(k);
                    k = next[k];
                } while (k != -1);
            }
            a &= ~lo; b &= ~hi;
            g->changed[0] = a; g->changed[1] = b;
        }
        if (a | b) { g->w1[6] = (uint32_t) -2; list[from + kept++] = g; }
        else g->w1[6] = (uint32_t) -1;
    }
    if (n) found(d[55], part, who, what, n);
    range[1] = kept;
    return hits;
}

#ifdef BRO_CHRONO
#include <psp2/kernel/processmgr.h>
/* who asks, for how many objects, and how many had moved? */
int moved_noted;
static struct { uint32_t lo, hi, n, seen, us, big; } g_ask[48];
static uint32_t g_hits[48];
void moved_batch(uint32_t *job) {
    uint32_t *d = (uint32_t *) job[0], *range = d + job[1] * 3 + 5; int i = 0;
    if (!moved_noted) { batch(job); return; }
    while (i < 47 && (g_ask[i].lo | g_ask[i].hi) && (g_ask[i].lo != d[2] || g_ask[i].hi != d[3])) i++;
    g_ask[i].lo = d[2]; g_ask[i].hi = d[3]; g_ask[i].n++;
    group **list = *(group ***) d[4];
    for (uint32_t k = range[0]; k < range[0] + range[1]; k++) if ((list[k]->changed[0] & ~d[58] & d[2]) | (list[k]->changed[1] & ~d[59] & d[3])) { g_ask[i].seen += list[k]->capacity; if (list[k]->capacity > 4000) g_ask[i].big++; }
    uint32_t t = sceKernelGetProcessTimeLow(); g_hits[i] += batch(job); g_ask[i].us += sceKernelGetProcessTimeLow() - t;
}
void moved_log(unsigned frames) {
    for (int i = 0; i < 48; i++) if (g_ask[i].us / frames >= 8)
        l_info("moved: system %08x%08x asked %u.%u times per image, %u objects read (%u.%u whole levels), %u moved, %u us", (unsigned) g_ask[i].hi, (unsigned) g_ask[i].lo, (unsigned) (g_ask[i].n / frames), (unsigned) (g_ask[i].n * 10 / frames % 10),
               (unsigned) (g_ask[i].seen / frames), (unsigned) (g_ask[i].big / frames), (unsigned) (g_ask[i].big * 10 / frames % 10), (unsigned) (g_hits[i] / frames), (unsigned) (g_ask[i].us / frames));
    for (int i = 0; i < 48; i++) g_ask[i].n = g_ask[i].seen = g_ask[i].us = g_ask[i].big = g_hits[i] = 0;
}
#else
void moved_batch(uint32_t *job) { batch(job); }
#endif
#ifdef BRO_CHRONO
/* Emulator test (profil.txt = 5): same results as the plain walk, on random groups with jumps, holes and rubbish in the unused places? */
#include <stdlib.h>
#include <string.h>
#include <psp2/kernel/processmgr.h>
static uint32_t t_log[2][40000][5], t_n[2]; static int t_side; static uint32_t t_base[2];
static void t_found(uint32_t arg, uint32_t part, uint32_t (*who)[2], uint32_t (*what)[2], uint32_t n) {
    for (uint32_t i = 0; i < n; i++) { uint32_t *l = t_log[t_side][t_n[t_side]++]; l[0] = ((group *) who[i][0])->w10[0]; l[1] = who[i][1]; l[2] = what[i][0]; l[3] = what[i][1]; l[4] = arg ^ part ^ n << 8 ^ i << 16; }
}
static void plain(uint32_t *job) {
    uint32_t *d = (uint32_t *) job[0], part = job[1], *range = d + part * 3 + 5, kept = 0, n = 0, who[32][2], what[32][2];
    group **list = *(group ***) d[4];
    for (uint32_t i = range[0]; i < range[0] + range[1]; i++) {
        group *g = list[i]; uint32_t a = g->changed[0] & ~d[58], b = g->changed[1] & ~d[59];
        if ((a & d[2]) | (b & d[3])) {
            for (int32_t k = 0; k != -1; k = g->next[k]) {
                uint32_t *q = g->masks + k * 2, x = q[0] & d[2], y = q[1] & d[3];
                if (!(x | y)) continue;
                q[0] &= ~d[2]; q[1] &= ~d[3]; who[n][0] = (uint32_t) g; who[n][1] = k; what[n][0] = x; what[n][1] = y;
                if (++n == 32) { ((found_f) d[56])(d[55], part, who, what, 32); n = 0; }
            }
            g->changed[0] = a &= ~d[2]; g->changed[1] = b &= ~d[3];
        }
        if (a | b) { g->w1[6] = -2; list[range[0] + kept++] = g; } else g->w1[6] = -1;
    }
    if (n) ((found_f) d[56])(d[55], part, who, what, n);
    range[1] = kept;
}
static int t_order(const void *a, const void *b) { const uint32_t *x = a, *y = b; return x[0] != y[0] ? (x[0] < y[0] ? -1 : 1) : x[1] < y[1] ? -1 : x[1] > y[1]; }
void moved_test(void) {
    static uint32_t seed = 12345; unsigned bad = 0, hits = 0; uint32_t us[2] = { 0, 0 };
#define R(n) ((seed = seed * 1664525u + 1013904223u, seed >> 8) % (n))
    for (int t = 0; t < 1000 && !bad; t++) {
        group g[2][3]; group *list[2][3], **lp[2] = { list[0], list[1] }; uint32_t d[2][64]; memset(g, 0, sizeof g); memset(d, 0, sizeof d);
        uint32_t lo = R(4) ? 1u << R(32) | 1u << R(32) : 0, hi = 1u << R(32);
        for (int j = 0; j < 3; j++) {
            uint32_t cap = R(8) ? 1 + R(60) : 1 + R(6000), used = 1 + R(cap); int32_t *next = malloc(cap * 4); uint32_t *m[2] = { malloc(cap * 8), malloc(cap * 8) }, *ord = malloc(cap * 4);
            for (uint32_t k = 0; k < cap; k++) { ord[k] = k; next[k] = k + 1 < cap ? (int32_t) k + 1 : -1; m[0][k * 2] = R(40) ? 0 : R(1u << 24) << 8; m[0][k * 2 + 1] = R(40) ? 0 : R(1u << 24) << 8 | R(256); }
            for (uint32_t s = R(6); s && used > 4; s--) { uint32_t x = 1 + R(used - 1), y = 1 + R(used - 1), z = ord[x]; ord[x] = ord[y]; ord[y] = z; }
            for (uint32_t k = 0; k < used; k++) next[ord[k]] = k + 1 < used ? (int32_t) ord[k + 1] : -1;
            for (uint32_t k = used; k < cap; k++) next[k] = k + 1 < cap ? (int32_t) k + 1 : -1;          /* the pile of the unused places */
            memcpy(m[1], m[0], cap * 8); free(ord);
            uint32_t c0 = R(2) ? 0xffffffffu : R(1u << 24), c1 = R(3) ? 0xffffffffu : 0;
            for (int v = 0; v < 2; v++) { group *q = &g[v][j]; q->capacity = cap; q->w1[0] = used < cap ? used : 0xffffffffu; q->wanted = calloc(cap, 8); q->masks = m[v]; q->next = next; q->changed[0] = c0; q->changed[1] = c1; q->w10[0] = j; list[v][j] = q; }
        }
        for (int v = 0; v < 2; v++) { uint32_t *x = d[v]; x[2] = lo; x[3] = hi; x[4] = (uint32_t) &lp[v]; x[5 + 3] = 0; x[6 + 3] = 3; x[55] = 77; x[56] = (uint32_t) t_found; x[58] = 1u << (t % 32); x[59] = 0; }
        for (int v = 0; v < 2; v++) { uint32_t job[2] = { (uint32_t) d[v], 1 }, t0 = sceKernelGetProcessTimeLow(); t_side = v; t_n[v] = 0; (v ? moved_batch : plain)(job); us[v] += sceKernelGetProcessTimeLow() - t0; }
        (void) t_base;
        for (int v = 0; v < 2; v++) { for (uint32_t i = 0; i < t_n[v]; i++) t_log[v][i][4] = 0; qsort(t_log[v], t_n[v], 20, t_order); }       /* the order may differ */
        if (t_n[0] != t_n[1] || memcmp(t_log[0], t_log[1], t_n[0] * 20) || d[0][9] != d[1][9]) bad++;
        for (int j = 0; j < 3; j++) { uint32_t used = g[0][j].w1[0] == 0xffffffffu ? g[0][j].capacity : g[0][j].w1[0]; if (memcmp(g[0][j].masks, g[1][j].masks, used * 8) || memcmp(g[0][j].changed, g[1][j].changed, 8) || g[0][j].w1[6] != g[1][j].w1[6]) bad++; }
        for (uint32_t j = 0; j < d[0][9]; j++) if (list[0][j]->w10[0] != list[1][j]->w10[0]) bad++;
        hits += t_n[0];
        for (int j = 0; j < 3; j++) { free(g[0][j].masks); free(g[1][j].masks); free(g[0][j].wanted); free(g[1][j].wanted); free(g[0][j].next); }
    }
    l_info("moved: test on 3000 groups: %u differences, %u moved objects found, plain walk %u us, this one %u us", bad, hits, (unsigned) us[0], (unsigned) us[1]);
}
#endif
