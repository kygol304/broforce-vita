/* quick.c -- the small C# functions that a fight calls by the hundred at each image, answered here.
 * None of them costs much; together, with twenty shells in the air, they are a third of the time of the scripts. Each one is first compared with the original (the first
 * CHECKS answers), and one difference is enough for the original to come back for good. Whatever is not the plain case (a null object, something in the way of a shell,
 * a letter with an accent) goes to the original, which does it all, exceptions included.
 * File ux0:data/broforce/raccourcis.txt: none of this. */
#include <so_util/so_util.h>
#include <psp2/kernel/processmgr.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "reimpl/pthr.h"
#include "utils/logger.h"
#include "utils/scenelog.h"
extern so_module so_mod_mono;
extern void nfh2_flush_icache(void *, unsigned);
extern void *jit_pool_alloc(size_t);
extern int rays_none(float, float, float, float, float, int), level_running(void);
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
#define CHECKS 400
int quick_as_before;                                            /* the trials: one block with, one without */
enum { BOUND, BLOCK, HASH, COMPARE, OIL, FRAGILE, WALLS, SIDES, AHEAD, DOODADS, SCENERY, SAFE, ALERT, ALERT5, N };
static const char *const g_name[N] = { "GetUpperBound", "GetBlock", "hash of a name", "names compared", "HitOil", "HitFragile", "HitWalls", "HitHorizontalWalls", "CheckWalls", "DamageDoodads", "PassThroughScenery", "invulnerable", "AlertNearbyMooks", "AlertNearbyMooks 5" };
static int g_check[N]; static uint8_t g_off[N]; static unsigned g_short[N], g_long[N];
static void same(int i, int ok) {
    if (g_off[i]) return;
    if (!ok) { g_off[i] = 1; l_warn("quick: %s: not the same answer; the original stays", g_name[i]); return; }
    if (++g_check[i] == CHECKS) l_info("quick: %s: %d answers the same both ways", g_name[i], CHECKS);
}
#define OFF(i) (g_off[i] || quick_as_before)
#define CHECKING(i) (g_check[i] < CHECKS)
static uint32_t *g_page; static unsigned g_used;
/* puts fn in place of a C# method; the answer is a way to the original */
static void *take(void *m, const void *fn, const char *name) {
    uint32_t *code = m ? M(uint32_t *(*)(void *), "mono_compile_method")(m) : NULL;
    if (!code || (uintptr_t) code & 3 || code[0] != 0xe1a0c00du || (code[1] >> 16) != 0xe92du) { l_warn("quick: %s: %s", name, code ? "unexpected code" : "not found"); return NULL; }
    if (!g_page) g_page = jit_pool_alloc(4096);
    if (!g_page || g_used > 1000) return NULL;
    uint32_t *w = g_page + g_used; g_used += 4;
    w[0] = code[0]; w[1] = code[1]; w[2] = 0xe51ff004u; w[3] = (uint32_t) (uintptr_t) (code + 2); nfh2_flush_icache(w, 16);
    return w;
}
static void put(void *m, const void *fn) { uint32_t *code = M(uint32_t *(*)(void *), "mono_compile_method")(m); code[0] = 0xe51ff004u; code[1] = (uint32_t) (uintptr_t) fn; nfh2_flush_icache(code, 8); }
#define TAKE(way, m, fn, name) do { void *m_ = (m); *(void **) &(way) = take(m_, (const void *) (fn), name); if (way) put(m_, (const void *) (fn)); } while (0)

/* ---- yes and no kept as bits: TypeSerializer goes through a BitArray (two objects, 60 calls) for each character at each image. An array: object (2 words), sizes, count, then the values */
static int (*w_bits)(const uint32_t *), (*w_bits8)(const uint32_t *); static void *(*w_yesno)(int);
static int pack_bits(const uint32_t *a) { int v = 0; const uint8_t *b = (const uint8_t *) (a + 4); for (unsigned i = 0; i < a[3]; i++) if (b[i]) v |= 1 << i; return v; }
static int bits(const uint32_t *a) { return !a || a[3] > 16 ? w_bits(a) : (int16_t) pack_bits(a); }
static int bits8(const uint32_t *a) { return !a || a[3] > 16 ? w_bits8(a) : (uint8_t) pack_bits(a); }
static void *yesno(int v) {
    static void *k; if (!k) k = M(void *(*)(void), "mono_get_boolean_class")();
    uint32_t *a = M(void *(*)(void *, void *, uintptr_t), "mono_array_new")(M(void *(*)(void), "mono_domain_get")(), k, 32); if (!a) return w_yesno(v);
    uint8_t *b = (uint8_t *) (a + 4); for (int i = 0; i < 32; i++) b[i] = (uint32_t) v >> i & 1;
    return a;
}
/* Unity asks at each image what lies under a mouse: only a few buttons of the menus and of the level editor listen to it. */
static void (*w_mouse)(int);
static void mouse(int skip) { if (strncmp(scene_name, "Test", 4)) w_mouse(skip); }
/* Two hidden heroes (Casey Broback, the Scorpion Bro) have no picture for their special weapon in the data of the game: Unity draws them in bright pink. They get the picture the game gives
 * to a hero it does not know. */
static void (*w_icons)(uint8_t *, const uint32_t *); static uint32_t g_icon;
static void icons(uint8_t *hud, const uint32_t *material) { w_icons(hud, material && material[2] ? material : *(const uint32_t **) (hud + g_icon)); }
/* Randomf: four generators for each block of a level, one for each shot, 320 bytes and 300 sums apiece; most are never asked for a number. The seed is kept and the generator is made, by the
 * constructor of the game itself, at the first number: the same numbers come out. */
static void (*w_seed)(uint8_t *, int); static uint32_t (*w_value)(uint8_t *); static uint32_t g_seed_at, g_gen_at; static unsigned g_seeds, g_seeds_used;
static void seed(uint8_t *o, int from) { *(int *) (o + g_seed_at) = from; g_seeds++; }
static void seed_first(uint8_t *o, int from) { w_seed(o, from); }
static uint32_t value(uint8_t *o) { if (!*(void **) (o + g_gen_at)) { w_seed(o, *(int *) (o + g_seed_at)); g_seeds_used++; } return w_value(o); }
#ifdef BRO_VERIF
static void seed_check(void *k) {
    int bad = 0; void *(*make)(void *, void *) = M(void *(*)(void *, void *), "mono_object_new"), *dom = M(void *(*)(void), "mono_domain_get")();
    for (int i = 0; i < 200; i++) { int from = i * 7919 * (i & 1 ? -1 : 1); uint8_t *a = make(dom, k), *b = make(dom, k); seed(a, from); w_seed(b, from); for (int j = 0; j < 40; j++) if (value(a) != w_value(b)) bad++; }
    l_info("quick: random numbers: %d of 8000 different", bad);
}
static void bits_check(void) {                           /* every value, against the original */
    int bad = 0; for (int v = 0; v < 65536; v += 37) { uint32_t *a = yesno(v), *o = w_yesno(v); if (memcmp(a, o, 16 + 32) || a[3] != 32) bad++; a[3] = o[3] = 11; if (bits(a) != w_bits(o)) bad++; a[3] = o[3] = 16; if (bits(a) != w_bits(o)) bad++; a[3] = o[3] = 8; if (bits8(a) != w_bits8(o)) bad++; a[3] = o[3] = 32; }
    l_info("quick: bits: %d wrong answers", bad);
}
#endif

/* ---- arrays: object (2 words), sizes, count, then the values */
static int (*w_bound)(const uint32_t *, int);
static int bound(const uint32_t *a, int d) {
    static int (*rank_of)(const void *);
    if (a && !OFF(BOUND)) {
        if (!rank_of) rank_of = M(int (*)(const void *), "mono_class_get_rank");
        int rank = rank_of(*(const void *const *) (uintptr_t) a[0]);
        if (d >= 0 && d < rank) {
            const int32_t *b = (const int32_t *) (uintptr_t) a[2]; int r = b ? b[d * 2] + b[d * 2 + 1] - 1 : (int) a[3] - 1; g_short[BOUND]++;
            if (CHECKING(BOUND)) { int o = w_bound(a, d); same(BOUND, o == r); return o; }
            return r;
        }
    }
    g_long[BOUND]++; return w_bound(a, d);
}
static const uint32_t *const *g_blocks; static uint32_t (*w_block)(int, int);
static inline int inside(int c, int r, uint32_t *to) {
    const uint32_t *a = *g_blocks; const int32_t *b = a ? (const int32_t *) (uintptr_t) a[2] : NULL; if (!b || b[1] || b[3]) return 0;
    *to = c < 0 || c >= b[0] - 1 || r < 0 || r >= b[2] - 1 ? 0 : a[4 + c * b[2] + r]; return 1;
}
static uint32_t block(int c, int r) {
    uint32_t v;
    if (!OFF(BLOCK) && inside(c, r, &v)) { g_short[BLOCK]++; if (!CHECKING(BLOCK)) return v; uint32_t o = w_block(c, r); same(BLOCK, o == v); return o; }
    g_long[BLOCK]++; return w_block(c, r);
}
/* idle.c: the block at this place, as the game sees it; 0: no answer */
int quick_block(int c, int r, uint8_t **b) { uint32_t v; if (!w_block || OFF(BLOCK) || CHECKING(BLOCK) || !inside(c, r, &v)) return 0; *b = (uint8_t *) (uintptr_t) v; return 1; }

/* ---- names of the actions of the input library: without capitals, plain letters only */
static inline int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static int (*w_hash)(const uint32_t *), (*w_compare)(const uint32_t *, int, int, const uint32_t *, int, int);
static int name_hash(const uint32_t *s) {
    if (s && !OFF(HASH)) {
        const uint16_t *c = (const uint16_t *) (s + 3); uint32_t h = 0, all = 0; int n = (int) s[2];
        for (int i = 0; i < n; i++) { all |= c[i]; h = h * 31 + (uint32_t) up(c[i]); }
        if (all < 128) { g_short[HASH]++; if (!CHECKING(HASH)) return (int) h; int o = w_hash(s); same(HASH, o == (int) h); return o; }
    }
    g_long[HASH]++; return w_hash(s);
}
static int name_compare(const uint32_t *a, int ia, int la, const uint32_t *b, int ib, int lb) {
    if (a && b && !OFF(COMPARE)) {
        int na = (int) a[2] - ia, nb = (int) b[2] - ib; if (la < na) na = la; if (lb < nb) nb = lb;
        const uint16_t *p = (const uint16_t *) (a + 3) + ia, *q = (const uint16_t *) (b + 3) + ib; int r = na - nb, plain = 1, n = na < nb ? na : nb;
        if (!(a == b && na == nb)) for (int i = 0; i < n; i++) if (p[i] != q[i]) { if ((p[i] | q[i]) >= 128) { plain = 0; break; } int d = up(p[i]) - up(q[i]); if (d) { r = d; break; } }
        if (plain) { g_short[COMPARE]++; if (!CHECKING(COMPARE)) return r; int o = w_compare(a, ia, la, b, ib, lb); same(COMPARE, o == r); return o; }
    }
    g_long[COMPARE]++; return w_compare(a, ia, la, b, ib, lb);
}

/* ---- shells and bullets: at each image each of them asks for oil, water, doors, shields and walls ahead of it. Nothing at all there: nothing to do. */
static struct { uint32_t x, y, xi, yi, size, t, hit, horizontal, wide, reflect, start, barrier, friendly, ground, fragile, player; } p;
static const int32_t *g_water, *g_ground; static void *g_sides_method;
#define f(at) (*(const float *) (o + (at)))
#define i(at) (*(const int32_t *) (o + (at)))
static void (*w_oil)(uint8_t *), (*w_fragile)(uint8_t *), (*w_sides)(uint8_t *); static uint32_t (*w_walls)(uint8_t *), (*w_ahead)(uint8_t *, float *, float *, float, float, float);
/* the game keeps its last hit; when there is none, Unity clears the last word of it (what was hit) and leaves the rest */
static uint32_t g_was[11];
static void before(const uint8_t *o) { memcpy(g_was, o + p.hit, 44); }
static int no_hit(const uint8_t *o) { return !memcmp(g_was, o + p.hit, 40) && !((const uint32_t *) (o + p.hit))[10]; }
static inline void left(uint8_t *o) { ((uint32_t *) (o + p.hit))[10] = 0; }
static inline float sign(float v) { return v >= 0 ? 1.0f : -1.0f; }
static void oil(uint8_t *o) {
    if (o && !OFF(OIL)) {
        float x = f(p.x) - sign(f(p.xi)) * f(p.size), y = f(p.y);
        if (rays_none(x, y, f(p.xi), f(p.yi), f(p.size) * 2, *g_water) && rays_none(x, y, 0, -1, 12, *g_ground)) {
            g_short[OIL]++; if (!CHECKING(OIL)) { left(o); return; }
            before(o); w_oil(o); same(OIL, no_hit(o)); return;
        }
    }
    g_long[OIL]++; w_oil(o);
}
static void fragile(uint8_t *o) {
    if (o && !OFF(FRAGILE) && rays_none(f(p.x) - sign(f(p.xi)) * f(p.size), f(p.y), f(p.xi), f(p.yi), f(p.size) * 2, i(p.fragile))) {
        g_short[FRAGILE]++; if (!CHECKING(FRAGILE)) { left(o); return; }
        before(o); w_fragile(o); same(FRAGILE, no_hit(o)); return;
    }
    g_long[FRAGILE]++; w_fragile(o);
}
static int sides_none(const uint8_t *o) {
    float s = f(p.size), x = f(p.x) - sign(f(p.xi)) * s, far = s * 2 + fabsf(f(p.xi)) * f(p.t);
    if (!o[p.wide]) return rays_none(x, f(p.y), f(p.xi), f(p.yi), far, i(p.ground));
    return rays_none(x, f(p.y) + s * 0.5f, f(p.xi), f(p.yi), far, i(p.ground)) && rays_none(x, f(p.y) - s * 0.5f, f(p.xi), f(p.yi), far, i(p.ground));
}
static void sides(uint8_t *o) {
    if (o && !OFF(SIDES) && sides_none(o)) { g_short[SIDES]++; if (!CHECKING(SIDES)) { left(o); return; } before(o); w_sides(o); same(SIDES, no_hit(o)); return; }
    g_long[SIDES]++; w_sides(o);
}
/* HitWalls goes on to HitHorizontalWalls, which some of them have of their own */
static int plain_sides(const uint8_t *o) {
    static struct { const void *k; int yes; } known[64]; const void *k = **(const void *const *const *) o; unsigned h = ((uintptr_t) k >> 4) * 2654435769u >> 26;
    if (known[h].k != k) {
        void *m = NULL; for (const void *c = k; c && !m; c = M(void *(*)(const void *), "mono_class_get_parent")(c)) m = M(void *(*)(const void *, const char *, int), "mono_class_get_method_from_name")(c, "HitHorizontalWalls", 0);
        known[h].k = k; known[h].yes = m == g_sides_method;
    }
    return known[h].yes;
}
static int walls_none(const uint8_t *o) {
    float x = f(p.x), y = f(p.y), xi = f(p.xi), yi = f(p.yi), s = f(p.size), t = f(p.t);
    if (o[p.horizontal]) return plain_sides(o) && (!o[p.reflect] || rays_none(x - sign(xi) * s * 2, y, xi, yi, s * 3, i(i(p.player) >= 0 ? p.barrier : p.friendly))) && sides_none(o);
    float v = sqrtf(xi * xi + yi * yi), far = s + f(p.start) * t; if (!(v > 1e-3f)) return 0;
    return rays_none(x, y, xi, yi, far, i(p.barrier)) && rays_none(x, y, xi, yi, far, i(p.friendly)) && rays_none(x - xi / v * s, y - yi / v * s, xi, yi, s * 2 + v * t, i(p.ground));
}
static uint32_t walls(uint8_t *o) {
    if (o && !OFF(WALLS) && walls_none(o)) {
        g_short[WALLS]++; if (!CHECKING(WALLS)) { left(o); return 1; }
        before(o); uint32_t r = w_walls(o) & 0xff; same(WALLS, r == 1 && no_hit(o)); return r;
    }
    g_long[WALLS]++; return w_walls(o);
}
static uint32_t ahead(uint8_t *o, float *x, float *y, float xv, float yv, float t) {
    float v = sqrtf(xv * xv + yv * yv);
    if (o && x && y && !OFF(AHEAD) && v > 1e-3f) {
        float s = f(p.size);
        if (rays_none(*x - xv / v * s, *y - yv / v * s, xv, yv, s * 2 + v * t, i(p.ground))) {
            g_short[AHEAD]++; if (!CHECKING(AHEAD)) { left(o); return 0; }
            before(o); uint32_t r = w_ahead(o, x, y, xv, yv, t) & 0xff; same(AHEAD, !r && no_hit(o)); return r;
        }
    }
    g_long[AHEAD]++; return w_ahead(o, x, y, xv, yv, t);
}
#undef f
#undef i
/* ---- the lists of scenery: how far first */
static struct { uint32_t x, y, ox, oy, w, h, sx, sy, sxr, syr; } d;
static const uint32_t *const *g_doodads, *const *g_scenery;
static uint32_t (*w_doodads)(int, int, float, float, float, float, float, int, uint8_t *, void *), (*w_scenery)(float, float, float, float);
#define V(at) (*(const float *) (o + (at)))
#define LIST(list) const uint32_t *l = (list), *items = l ? (const uint32_t *) (uintptr_t) l[2] : NULL; int n = l ? (int) l[3] : 0; if (!items || n < 0 || (uint32_t) n > items[3]) return 0;
static int doodads_none(float x, float y, float range) {
    LIST(*g_doodads)
    for (int k = 0; k < n; k++) { const uint8_t *o = (const uint8_t *) (uintptr_t) items[4 + k]; if (o && !(fabsf(V(d.ox) + V(d.x) - x) > range + V(d.w) * 0.5f + 0.02f) && !(fabsf(V(d.oy) + V(d.y) - y) > range + V(d.h) * 0.5f + 0.02f)) return 0; }
    return 1;
}
static int scenery_none(float x, float y) {
    LIST(*g_scenery)
    for (int k = 0; k < n; k++) { const uint8_t *o = (const uint8_t *) (uintptr_t) items[4 + k]; if (o && !(fabsf(V(d.sx) - x) > V(d.sxr) + 0.02f) && !(fabsf(V(d.sy) - y) > V(d.syr) + 0.02f)) return 0; }
    return 1;
}
static uint32_t doodads(int damage, int type, float x, float y, float xi, float yi, float range, int player, uint8_t *stopped, void *sender) {
    if (stopped && !OFF(DOODADS) && doodads_none(x, y, range)) {
        g_short[DOODADS]++; if (!CHECKING(DOODADS)) { *stopped = 0; return 0; }
        uint32_t r = w_doodads(damage, type, x, y, xi, yi, range, player, stopped, sender) & 0xff; same(DOODADS, !r && !*stopped); return r;
    }
    g_long[DOODADS]++; return w_doodads(damage, type, x, y, xi, yi, range, player, stopped, sender);
}
static uint32_t scenery(float x, float y, float xi, float yi) {
    if (!OFF(SCENERY) && scenery_none(x, y)) { g_short[SCENERY]++; if (!CHECKING(SCENERY)) return 0; uint32_t r = w_scenery(x, y, xi, yi) & 0xff; same(SCENERY, !r); return r; }
    g_long[SCENERY]++; return w_scenery(x, y, xi, yi);
}

/* ---- can this unit be hurt? asked 150 times per image by every bullet, blow and explosion. 28: Unity's own object of the unit, 0x3e6b38: is it switched on? */
extern so_module so_mod_unity;
static struct { uint32_t safe, x, y, w, h, player; } q; static const uint8_t *g_forced; static const uint32_t *const *g_units;
static uint32_t (*w_safe)(const uint8_t *), (*w_alert)(float, float, float, float, int, void *), (*w_alert5)(float, float, float, float, int);
static uint32_t safe(const uint8_t *o) {
    if (o && !OFF(SAFE) && !*g_forced) {
        const uint8_t *in = (const uint8_t *) (uintptr_t) ((const uint32_t *) o)[2]; void *go = in ? *(void *const *) (in + 28) : NULL;
        if (go) { uint32_t v = o[q.safe] || !(((int (*)(void *)) (so_mod_unity.load_addr + 0x3e6b38u))(go) & 0xff); g_short[SAFE]++; if (!CHECKING(SAFE)) return v; uint32_t was = w_safe(o) & 0xff; same(SAFE, was == v); return was; }
    }
    g_long[SAFE]++; return w_safe(o);
}
static int units_none(float x, float y, float xr, float yr) {
    LIST(*g_units)
    for (int k = 0; k < n; k++) { const uint8_t *o = (const uint8_t *) (uintptr_t) items[4 + k]; if (o && *(const int32_t *) (o + q.player) < 0 && !(fabsf(V(q.x) - x) - xr > V(q.w) + 0.02f) && !(fabsf(V(q.y) + V(q.h) * 0.5f + 3 - y) - yr > V(q.h) + 0.02f)) return 0; }
    return 1;
}
/* nothing comes back from these two: the distance is the same sum as in HitUnits (shortcuts.c), checked there */
static void alert(float x, float y, float xr, float yr, int player, void *start) { if (!OFF(ALERT) && units_none(x, y, xr, yr)) { g_short[ALERT]++; return; } g_long[ALERT]++; w_alert(x, y, xr, yr, player, start); }
static void alert5(float x, float y, float xr, float yr, int player) { if (!OFF(ALERT5) && units_none(x, y, xr, yr)) { g_short[ALERT5]++; return; } g_long[ALERT5]++; w_alert5(x, y, xr, yr, player); }

/* ---- questions to the engine that cannot fail when the object is there: the C# side saves all the registers and notes where it is before each of them, in case of an exception */
static uint32_t (*w_direct[6])(const uint32_t *), (*g_direct[6])(const uint32_t *); static unsigned g_directs;
#define DIRECT(k) static uint32_t direct_##k(const uint32_t *o) { if (o && o[2] && !quick_as_before) { g_directs++; return g_direct[k](o); } return w_direct[k](o); }
DIRECT(0) DIRECT(1) DIRECT(2) DIRECT(3) DIRECT(5)
static uint32_t direct_4(const uint32_t *o) { if (!quick_as_before) { g_directs++; return g_direct[4](o); } return w_direct[4](o); }
static const struct { const char *icall, *image, *class, *method; uint32_t (*fn)(const uint32_t *); } g_ask[6] = {
    { "UnityEngine.Component::get_transform", "UnityEngine.CoreModule", "Component", "get_transform", direct_0 }, { "UnityEngine.Component::get_gameObject", "UnityEngine.CoreModule", "Component", "get_gameObject", direct_1 },
    { "UnityEngine.Behaviour::get_enabled", "UnityEngine.CoreModule", "Behaviour", "get_enabled", direct_2 }, { "UnityEngine.GameObject::get_transform", "UnityEngine.CoreModule", "GameObject", "get_transform", direct_3 },
    { "UnityEngine.Time::get_deltaTime", "UnityEngine.CoreModule", "Time", "get_deltaTime", direct_4 },
    { "UnityEngine.GameObject::get_activeInHierarchy", "UnityEngine.CoreModule", "GameObject", "get_activeInHierarchy", direct_5 } };
void quick_icall(const char *name, const void *fn) { for (int k = 0; k < 6; k++) if (!strcmp(name, g_ask[k].icall)) *(const void **) &g_direct[k] = fn; }

static void *(*cl)(void *, const char *, const char *); static void *(*method)(void *, const char *, int);
static int field(void *k, const char *n, uint32_t *at) {
    void *fd = k ? M(void *(*)(void *, const char *), "mono_class_get_field_from_name")(k, n) : NULL; if (!fd) { l_warn("quick: no field %s", n); return 0; }
    *at = M(uint32_t (*)(void *), "mono_field_get_offset")(fd); return 1;
}
static const void *fixed(void *k, const char *n) {
    uint32_t at; void *vt = field(k, n, &at) ? M(void *(*)(void *, void *), "mono_class_vtable")(M(void *(*)(void), "mono_domain_get")(), k) : NULL; if (!vt) return NULL;
    M(void (*)(void *), "mono_runtime_class_init")(vt); return M(const char *(*)(void *), "mono_vtable_get_static_field_data")(vt) + at;
}
/* ---- work whose result nobody uses. The game sends every blow, every bit of ground destroyed, every decision of an enemy as a message, even alone:
 * - each message is packed a second time for a recording of the level (CreateReplayRPC), handed to PlayedLevelSaver.AddRcpObject, which is an empty function;
 * - those for "the others" are packed, and then there are no others: no network here. Except with an answer expected (Ack), left to the original.
 * After a defeat all the blocks are hung under an object that outlives the level (Map.PersistBlocks), to be used again; the note that says so is wiped before it is
 * read (GameState.Apply), and they are all destroyed, one by one. Here they stay where they are and go with the level. */
static void (*w_replay)(void *, void *, void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, void *), (*w_replay2)(void *, void *, void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, void *);
static void (*w_send)(const uint8_t *, void *, void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, const uint32_t *), (*w_persist)(void), (*w_drop)(void);
static uint32_t g_pid_at; static const void *g_ack; static unsigned g_replays, g_nobody; static uint32_t *g_keep_fg, *g_keep_bg, *g_keep_object; static uint8_t *g_kept;
static void replay(void *to, void *o, void *m, uint32_t a, uint32_t b, uint32_t c, uint32_t e, uint32_t g, void *v) { (void) to; (void) o; (void) m; (void) a; (void) b; (void) c; (void) e; (void) g; (void) v; g_replays++; }
static void send(const uint8_t *to, void *o, void *m, uint32_t a, uint32_t b, uint32_t c, uint32_t e, uint32_t g, const uint32_t *v) {
    if (to && v && to[g_pid_at] == 1) {
        unsigned n = v[3], k = 0; while (k < n && !(v[4 + k] && **(const void *const *const *) (uintptr_t) v[4 + k] == g_ack)) k++;
        if (k == n) { g_nobody++; return; }
    }
    w_send(to, o, m, a, b, c, e, g, v);
}
static void persist(void) { }
/* ---- the way of an enemy through the level (PathfindingController): for each square looked at, whole lists are gone through again and again, and on the console the search ran
 * into its time limit: 100 ms at a door when the alarm is given, twice in a row, then a sort of all it had. The four searches in the lists here: the same ways (48 out of
 * 48, BRO_VERIF) in 57 to 66 % of the time. So 60 ms at most for a door, about as many squares as in the 100 before. List: the values, then their number. */
static uint32_t g_pp_f, g_pp_mode, g_pp_point, g_gp_c, g_gp_r; static unsigned g_paths, g_path_seen; static int g_path_before, g_path_long;
static void *(*w_lowest)(const uint32_t *), *(*w_similar)(const uint32_t *, const uint8_t *); static int (*w_in)(const uint8_t *, const uint32_t *), (*w_in3)(const uint8_t *, const uint32_t *, int);
static int g_path_check[4]; static void path_same(int i, int ok) { if (!ok) { g_path_check[i] = -1; l_warn("quick: way %d: not the same answer; the original stays", i); } else if (++g_path_check[i] == CHECKS) l_info("quick: way %d: %d answers the same both ways", i, CHECKS); }
#define P32(o, at) (*(const int32_t *) ((const uint8_t *) (o) + (at)))
#define PLIST(l) const uint8_t *const *v = (const uint8_t *const *) (uintptr_t) ((l)[2] + 16); int n = (int) (l)[3]
static int listed(const uint32_t *l, int c, int r, int mode) { PLIST(l); for (int i = 0; i < n; i++) { const uint8_t *p = v[i]; if (P32(p, g_pp_mode) != mode) continue; const uint8_t *q = (const uint8_t *) (uintptr_t) P32(p, g_pp_point); if (P32(q, g_gp_c) == c && P32(q, g_gp_r) == r) return 1; } return 0; }
static void *lowest(const uint32_t *l) {
    if (!l || (int) l[3] < 1 || g_path_check[0] < 0 || g_path_before) return w_lowest(l);
    PLIST(l); const uint8_t *b = v[0]; float f = *(const float *) (b + g_pp_f); g_path_seen++;
    for (int i = 1; i < n; i++) { float x = *(const float *) (v[i] + g_pp_f); if (x < f) { f = x; b = v[i]; } }
    if (g_path_check[0] < CHECKS) { void *o = w_lowest(l); path_same(0, o == b); return o; }
    return (void *) b;
}
static void *similar(const uint32_t *l, const uint8_t *p) {
    if (!l || !p || g_path_check[1] < 0 || g_path_before) return w_similar(l, p);
    PLIST(l); const uint8_t *q = (const uint8_t *) (uintptr_t) P32(p, g_pp_point), *b = NULL; int c = P32(q, g_gp_c), r = P32(q, g_gp_r);
    for (int i = 0; i < n && !b; i++) { const uint8_t *k = (const uint8_t *) (uintptr_t) P32(v[i], g_pp_point); if (P32(k, g_gp_c) == c && P32(k, g_gp_r) == r && v[i] != p) b = v[i]; }
    if (g_path_check[1] < CHECKS) { void *o = w_similar(l, p); path_same(1, o == b); return o; }
    return (void *) b;
}
static int in_set(const uint8_t *p, const uint32_t *l) {
    if (!l || !p || g_path_check[2] < 0 || g_path_before) return w_in(p, l);
    const uint8_t *q = (const uint8_t *) (uintptr_t) P32(p, g_pp_point); int a = listed(l, P32(q, g_gp_c), P32(q, g_gp_r), P32(p, g_pp_mode));
    if (g_path_check[2] < CHECKS) { int o = w_in(p, l) & 0xff; path_same(2, o == a); return o; }
    return a;
}
static int in_set3(const uint8_t *q, const uint32_t *l, int mode) {
    if (!l || !q || g_path_check[3] < 0 || g_path_before) return w_in3(q, l, mode);
    int a = listed(l, P32(q, g_gp_c), P32(q, g_gp_r), mode);
    if (g_path_check[3] < CHECKS) { int o = w_in3(q, l, mode) & 0xff; path_same(3, o == a); return o; }
    return a;
}
static void *(*w_way)(void *, void *, void *, uint32_t);
static void *way(void *from, void *to, void *can, uint32_t limit) { g_paths++; if (!g_path_long && (int32_t) limit > 0x42700000) limit = 0x42700000; return w_way(from, to, can, limit); }      /* a float in a register: 60.0 */

#ifdef BRO_VERIF
/* the same ways looked for with the original searches and with these: the same squares? */
static void way_test(void *game) {
    static int done; if (done++) return;
    typedef void *(*fv)(void *); void *dom = M(void *(*)(void), "mono_domain_get")(), *gp = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(game, "", "GridPoint"), *cap = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(game, "", "PathAgentCapabilities");
    void *pf = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(game, "", "PathfindingController"), *np = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(game, "", "NavPath"), *find_ = M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name")(pf, "FindPath", 4);
    uint32_t pts = M(uint32_t (*)(void *), "mono_field_get_offset")(M(void *(*)(void *, const char *), "mono_class_get_field_from_name")(np, "points")); unsigned same_ = 0, other = 0, none = 0, squares = 0, us[2] = { 0, 0 }, most[2] = { 0, 0 }; uint32_t seed = 7;
    g_path_long = 1;
    for (int i = 0; i < 24; i++) {
        uint8_t *o[3]; uint32_t h[3]; for (int k = 0; k < 3; k++) { o[k] = M(void *(*)(void *, void *), "mono_object_new")(dom, k < 2 ? gp : cap); M(void (*)(void *), "mono_runtime_object_init")(o[k]); h[k] = M(uint32_t (*)(void *, int), "mono_gchandle_new")(o[k], 1); }
        for (int k = 0; k < 2; k++) { seed = seed * 1103515245u + 12345u; *(int32_t *) (o[k] + g_gp_c) = 3 + (int) (seed >> 16) % 70; seed = seed * 1103515245u + 12345u; *(int32_t *) (o[k] + g_gp_r) = 3 + (int) (seed >> 16) % 40; }
        float limit = 100000.0f; void *arg[4] = { o[0], o[1], o[2], &limit }; int32_t got[2][400]; int n[2] = { -1, -1 };
        for (int k = 0; k < 2; k++) {
            void *exc = NULL; g_path_before = !k; uint32_t t = sceKernelGetProcessTimeLow(); uint8_t *r = M(void *(*)(void *, void *, void **, void **), "mono_runtime_invoke")(find_, NULL, arg, &exc); t = sceKernelGetProcessTimeLow() - t; us[k] += t; if (t > most[k]) most[k] = t;
            if (exc) { n[k] = -2; continue; } if (!r) continue;
            const uint32_t *l = *(const uint32_t *const *) (r + pts); const uint8_t *const *v = (const uint8_t *const *) (uintptr_t) (l[2] + 16); n[k] = (int) l[3]; for (int j = 0; j < n[k] && j < 400; j++) { const uint8_t *q = (const uint8_t *) (uintptr_t) P32(v[j], g_pp_point); got[k][j] = P32(q, g_gp_c) << 16 | P32(q, g_gp_r) << 4 | P32(v[j], g_pp_mode); }
        }
        if (n[0] != n[1] || (n[0] > 0 && memcmp(got[0], got[1], 4 * (size_t) (n[0] < 400 ? n[0] : 400)))) { other++; l_warn("verify: way %d: %d squares, then %d", i, n[0], n[1]); } else { same_++; if (n[0] < 0) none++; else squares += (unsigned) n[0]; }
        for (int k = 0; k < 3; k++) M(void (*)(uint32_t), "mono_gchandle_free")(h[k]);
    }
    g_path_before = g_path_long = 0; l_info("verify: ways: %u the same (%u without a way, %u squares), %u different; original %u us (longest %u), here %u us (longest %u)", same_, none, squares, other, us[0], most[0], us[1], most[1]);
}
#endif

/* ---- the flash of an explosion (EffectsController.CreateShaderExplosion): a blast asks for three of them, two with a delay. The delay is added to a copy and lost: the three are played
 * at once and one on the other, 3 to 10 ms each in the emulator to create. Those with a delay, in the same image and within a square and a half of another one: not made. */
static void (*w_flash)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t); static unsigned g_image, g_flash_spared;
static void flash(uint32_t size, uint32_t x, uint32_t y, uint32_t z, uint32_t delay) {
    static struct { float x, y; } at[16]; static unsigned n, image; static uint32_t t0; float fx, fy; memcpy(&fx, &x, 4); memcpy(&fy, &y, 4);
    uint32_t now = sceKernelGetProcessTimeLow(); if (image != g_image || now - t0 > 100000u) { image = g_image; n = 0; t0 = now; }
    if ((int32_t) delay > 0) for (unsigned i = 0; i < n; i++) { float a = at[i].x - fx, b = at[i].y - fy; if (a < 24.0f && a > -24.0f && b < 24.0f && b > -24.0f) { g_flash_spared++; return; } }
    if (n < 16) { at[n].x = fx; at[n].y = fy; n++; }
    w_flash(size, x, y, z, delay);
}

/* ---- "the object of this class": Unity goes through every object of the game, 85000 of them, 16 ms in the emulator and some 200 ms on the console. MapController is looked for once
 * in each level, at its first explosion or trigger, ShrapnelManager at the first debris: ask for them during the loading. The others are noted. */
static void *(*g_find)(void *); static void *g_early[4];
/* The same search, for a class of scripts. The original goes through the table of all the objects. Here: only the scripts (registry.c), each memory
 * line asked for a little before it is needed (nearly all the time goes in waiting for the memory), the class first, and only what is left is
 * checked as Unity does (on, not a model kept in a file) and sorted. Anything but a class of scripts goes to the original. File ux0:data/broforce/recherche.txt: the original. */
extern so_module so_mod_unity;
#define UNI(t, at) ((t) (so_mod_unity.load_addr + (at)))
#define FOUND 512
#define AHEAD_BY 12
#define KINDS 2048
/* One walk notes every class met, how many scripts it has, and the only one when there is one: the searches come ten at a time when a scene opens, and until a script comes
 * or goes the next ones are answered from these notes. */
static struct { const void *vt; uint32_t *one; unsigned n; } g_kind[KINDS]; static unsigned g_kinds, g_time, g_scripts, g_walks; static int g_noted;
extern volatile unsigned registry_time;
static uint32_t *g_found[FOUND];
static int answer(uint32_t *q, int n) {                 /* what Unity checks; sorted by number */
    extern int registry_listed(const uint32_t *);
    if ((q[2] & 0x100000u) || !registry_listed(q)) return n;
    if (UNI(int (*)(uint32_t *), 0x72c41cu)(q) != 1 && (!q[7] || !(UNI(int (*)(uint32_t), 0x3e6b38u)(q[7]) & 0xff))) return n;
    if (n == FOUND) return n + 1;
    int i = n++; while (i > 0 && (int32_t) g_found[i - 1][1] > (int32_t) q[1]) { g_found[i] = g_found[i - 1]; i--; } g_found[i] = q; return n;
}
static int is_a(const void *vt, void *class) { static int (*sub)(void *, void *, int); if (!sub) sub = M(int (*)(void *, void *, int), "mono_class_is_subclass_of"); return sub(*(void *const *) vt, class, 1); }
/* gather 0: notes the classes; 1: finds the scripts whose class has been marked (n = ~0) */
static int walk(int gather) {
    extern const uint32_t *registry_slots(unsigned *, unsigned *); extern void registry_lock(void), registry_unlock(void);
    int n = 0, tail = AHEAD_BY * 2 + 2, whole = 1; unsigned cap, ai = 0, bi = 0; uint32_t *a_ring[AHEAD_BY] = { 0 }, *b_ring[AHEAD_BY] = { 0 };
    unsigned now = registry_time; registry_lock(); const uint32_t *b = registry_slots(&cap, &g_scripts), *end = b + cap; if (!b) { registry_unlock(); return -1; }
    if (!gather) { memset(g_kind, 0, sizeof g_kind); g_kinds = 0; g_noted = 0; } g_walks++;
    for (;;) {
        uint32_t *o = NULL;
        if (b < end) { __builtin_prefetch(b + 16); o = (uint32_t *) (uintptr_t) *b++; if ((uintptr_t) o < 2) continue; __builtin_prefetch(o + 2); }
        else if (tail-- <= 0) break;
        uint32_t *p = a_ring[ai]; a_ring[ai] = o; if (++ai == AHEAD_BY) ai = 0;
        if (p && (p[2] & 0x100000u)) p = NULL;           /* a model kept in a file */
        if (!p && b < end) continue;
        if (p && p[5] == 2 && p[6]) __builtin_prefetch((const void *) (uintptr_t) p[6]);      /* its C# side, as ScriptingWrapperFor finds it */
        uint32_t *q = b_ring[bi]; b_ring[bi] = p; if (++bi == AHEAD_BY) bi = 0;
        if (!q) continue;
        uint32_t w = q[5] == 2 && q[6] ? q[6] : UNI(uint32_t (*)(uint32_t *), 0x86f49cu)(q); if (!w) { whole = 0; continue; }     /* not made yet: may come without a sign */
        const void *vt = *(const void *const *) (uintptr_t) w; unsigned h = (((uintptr_t) vt >> 3) * 2654435761u >> 20) % KINDS;
        while (g_kind[h].vt && g_kind[h].vt != vt) h = (h + 1) % KINDS;
        if (gather) { if (g_kind[h].vt && g_kind[h].n == ~0u) { n = answer(q, n); if (n > FOUND) { n = -1; break; } } }
        else { if (!g_kind[h].vt) { if (g_kinds + 64 > KINDS) { n = -1; break; } g_kind[h].vt = vt; g_kinds++; } if (!g_kind[h].n++) g_kind[h].one = q; }
    }
    registry_unlock();
    if (!gather && n == 0) { g_noted = whole; g_time = now; }
    return n;
}
static void *search(void *type) {                       /* NULL: not for us */
    static void *script_class; static int off = -1; static void *shown[FOUND];
    if (off < 0) { FILE *f = fopen(DATA_PATH "recherche.txt", "r"); off = f != NULL; if (f) fclose(f); }
    if (off || !type) return NULL;
    if (!script_class) { void *im = M(void *(*)(const char *), "mono_image_loaded")("UnityEngine.CoreModule"); if (!im) im = M(void *(*)(const char *), "mono_image_loaded")("UnityEngine"); script_class = im ? M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(im, "UnityEngine", "MonoBehaviour") : NULL; if (!script_class) return NULL; }
    void *class = UNI(void *(*)(void *), 0x8802a0u)(type);
    if (!class || !M(int (*)(void *, void *, int), "mono_class_is_subclass_of")(class, script_class, 0)) return NULL;
    if ((!g_noted || g_time != registry_time) && walk(0)) return NULL;
    int n = 0; unsigned many = 0;
    for (unsigned i = 0; i < KINDS; i++) if (g_kind[i].vt && is_a(g_kind[i].vt, class)) { if (g_kind[i].n == 1) n = answer(g_kind[i].one, n); else { g_kind[i].n = ~0u; many++; } if (n > FOUND) return NULL; }
    if (many) {                                          /* several of them: gathered by a second walk, with the single ones already found left aside */
        for (unsigned i = 0; i < KINDS; i++) if (g_kind[i].vt && g_kind[i].n == 1 && is_a(g_kind[i].vt, class)) g_kind[i].n = ~0u;
        g_noted = 0; n = walk(1); if (n < 0) return NULL;
    }
    for (int i = 0; i < n; i++) shown[i] = UNI(void *(*)(uint32_t *), 0x86f49cu)(g_found[i]);
    return UNI(void *(*)(void **, int, void *), 0x87a4f8u)(shown, n, class);
}
unsigned search_n, search_us;
static void *find(void *type) {
    static int left = 80; uint32_t t = sceKernelGetProcessTimeLow(); void *r = search(type); int ours = r != NULL; if (!r) r = g_find(type); t = sceKernelGetProcessTimeLow() - t; search_n++; search_us += t;
#ifdef BRO_VERIF
    static unsigned same_n, bad_n, us[2];
    if (ours) {
        static uint32_t keep; if (keep) M(void (*)(uint32_t), "mono_gchandle_free")(keep); keep = M(uint32_t (*)(void *, int), "mono_gchandle_new")(r, 1);
        uint32_t t2 = sceKernelGetProcessTimeLow(); const uint32_t *o = g_find(type), *m = r; us[0] += t; us[1] += sceKernelGetProcessTimeLow() - t2;
        int ok = o && o[0] == m[0] && o[3] == m[3] && !memcmp(o + 4, m + 4, o[3] * 4); if (ok) same_n++; else bad_n++;
        if (!ok || (same_n + bad_n) % 40 == 0) l_info("search: %u the same, %u NOT, %u us against %u; %u scripts, %u classes, %u walks, %u found", same_n, bad_n, us[0], us[1], g_scripts, g_kinds, g_walks, (unsigned) m[3]);
    }
#endif
    if ((t > 3000 || !ours) && left > 0 && type) { left--; char *n = M(char *(*)(void *), "mono_type_get_name")(((void **) type)[2]); l_info("search among all objects: %s, %u us%s", n ? n : "?", (unsigned) t, ours ? "" : ", by the original"); if (n) M(void (*)(void *), "g_free")(n); }
    return r;
}
/* ParticleEmitter.particles: a new array of 60 bytes per particle at each image, for each emitter that a script moves. The same array is filled again instead, one per emitter, a little too
 * long, with its length written each time: Mono's collector takes the size of an object from its block, not from this length. Forgotten when the scene changes. */
static uint32_t *(*g_particles)(uint32_t *); static struct { uint32_t *emitter, *array, handle; unsigned room; } g_pool[48]; static unsigned g_pools, g_reused, g_made;
static uint32_t *particles(uint32_t *emitter) {
    static char scene[sizeof scene_name]; const uint32_t *native = emitter ? (const uint32_t *) (uintptr_t) emitter[2] : NULL;
    if (!native || quick_as_before) return g_particles(emitter);
    if (strcmp(scene, scene_name)) { strcpy(scene, scene_name); for (unsigned i = 0; i < g_pools; i++) M(void (*)(uint32_t), "mono_gchandle_free")(g_pool[i].handle); g_pools = 0; }
    unsigned n = (native[15] - native[14]) / 48, i = 0; while (i < g_pools && g_pool[i].emitter != emitter) i++;
    if (i == 48) return g_particles(emitter);
    if (i == g_pools || g_pool[i].room < n) {
        unsigned room = n + n / 2 + 16; uint32_t *a = UNI(uint32_t *(*)(void *, int, unsigned), 0x880ad4u)(*UNI(void **(*)(void), 0x135190u)(), 60, room); if (!a) return g_particles(emitter);
        if (i == g_pools) g_pools++; else M(void (*)(uint32_t), "mono_gchandle_free")(g_pool[i].handle);
        g_pool[i].emitter = emitter; g_pool[i].array = a; g_pool[i].room = room; g_pool[i].handle = M(uint32_t (*)(void *, int), "mono_gchandle_new")(a, 1); g_made++;
    } else g_reused++;
    uint32_t *a = g_pool[i].array; a[3] = n; UNI(void (*)(const void *, void *, int, int), 0x201430u)(native, a + 4, 0, (int) n);
#ifdef BRO_VERIF
    { static unsigned good, bad; const uint32_t *o = g_particles(emitter); if (o[0] == a[0] && o[3] == n && !memcmp(o + 4, a + 4, n * 60)) good++; else bad++; if ((good + bad) % 500 == 1) l_info("particles: %u the same, %u NOT; %u arrays made, %u used again", good, bad, g_made, g_reused); }
#endif
    return a;
}
const void *quick_wrap(const char *name, const void *fn) {
    if (!strcmp(name, "UnityEngine.ParticleEmitter::get_particles")) { *(const void **) &g_particles = fn; return (const void *) &particles; } if (strcmp(name, "UnityEngine.Object::FindObjectsOfType")) return fn; *(const void **) &g_find = fn; return (const void *) &find; }
void quick_level_begins(void) { for (int i = 0; i < 3; i++) { void *exc = NULL; if (g_early[i]) M(void *(*)(void *, void *, void **, void **), "mono_runtime_invoke")(g_early[i], NULL, NULL, &exc); if (exc) l_warn("quick: early search %d: exception", i); } }

static void drop(void) { if (*g_keep_object) { w_drop(); return; } *g_kept = 0; *g_keep_fg = *g_keep_bg = 0; }

/* ---- a trace of the big steps, for the slow images of the log: only the time at which each one begins. The original follows in one jump, all registers as they were. */
#define TRACED 40
static const char *g_step_name[TRACED]; static struct { uint8_t step; uint32_t t; } g_steps[96]; static unsigned g_step_n; static int g_traced;
static void step(unsigned k) { if (g_step_n < 96) { g_steps[g_step_n].step = (uint8_t) k; g_steps[g_step_n].t = sceKernelGetProcessTimeLow(); g_step_n++; } }
static void trace(void *k, const char *class, const char *name, int args) {
    void *m = k ? method(k, name, args) : NULL; uint32_t *w; if (g_traced >= TRACED || !m) { l_warn("trace: %s.%s: not found", class, name); return; }
    w = take(m, NULL, name); if (!w || g_used > 1000) return;
    uint32_t *c = g_page + g_used; g_used += 12; g_step_name[g_traced] = class[0] ? class : name;
    c[0] = 0xe92d500fu; c[1] = 0xe59f0010u; c[2] = 0xe59fc010u; c[3] = 0xe12fff3cu; c[4] = 0xe8bd500fu; c[5] = 0xe59ff008u;      /* push r0-r3 ip lr; r0 = c[7]; ip = c[8]; call it; pop; on to c[9] */
    c[6] = 0; c[7] = (uint32_t) g_traced; c[8] = (uint32_t) (uintptr_t) &step; c[9] = (uint32_t) (uintptr_t) w; nfh2_flush_icache(c, 48); g_traced++;
    put(m, c);
}
void quick_steps(char *to, unsigned size, uint32_t from) {          /* "name +ms" for each step after which 3 ms or more went by before the next one */
    unsigned n = 0, now = sceKernelGetProcessTimeLow(); to[0] = 0;
    for (unsigned i = 0; i < g_step_n && n + 60 < size; i++) { uint32_t next = i + 1 < g_step_n ? g_steps[i + 1].t : now; if (next - g_steps[i].t >= 3000 && (int32_t) (g_steps[i].t - from) >= 0) n += (unsigned) snprintf(to + n, size - n, "%s%s at %u, %u ms", n ? "; " : "", g_step_name[g_steps[i].step], (unsigned) (g_steps[i].t - from) / 1000, (unsigned) (next - g_steps[i].t) / 1000); }
}
void quick_steps_clear(void) { g_step_n = 0; g_image++; }

static void install(void) {
    *(uintptr_t *) &cl = so_symbol(&so_mod_mono, "mono_class_from_name"); *(uintptr_t *) &method = so_symbol(&so_mod_mono, "mono_class_get_method_from_name");
    void *(*image)(const char *) = M(void *(*)(const char *), "mono_image_loaded"); void *game = image("Assembly-CSharp"), *lib = M(void *(*)(void), "mono_get_corlib")();
    if (!game || !lib) { l_warn("quick: the game's code is not there"); return; }
    void *k = cl(lib, "System", "Array"); TAKE(w_bound, method(k, "GetUpperBound", 1), bound, g_name[BOUND]);
    k = cl(lib, "System", "String"); TAKE(w_hash, method(k, "GetCaseInsensitiveHashCode", 0), name_hash, g_name[HASH]);
    TAKE(w_compare, method(k, "CompareOrdinalCaseInsensitiveUnchecked", 6), name_compare, g_name[COMPARE]);
    void *map = cl(game, "", "Map"), *proj = cl(game, "", "Projectile"), *shell = cl(game, "", "HeavyShell"), *dd = cl(game, "", "Doodad"), *sc = cl(game, "", "DamageableScenery");
    g_blocks = fixed(map, "blocks"); if (g_blocks) TAKE(w_block, method(map, "GetBlock", 2), block, g_name[BLOCK]);
    g_doodads = fixed(map, "destroyableDoodads"); g_scenery = fixed(map, "damageableScenery");
    if (g_doodads && field(dd, "x", &d.x) && field(dd, "y", &d.y) && field(dd, "offsetX", &d.ox) && field(dd, "offsetY", &d.oy) && field(dd, "width", &d.w) && field(dd, "height", &d.h)) TAKE(w_doodads, method(map, "DamageDoodads", 10), doodads, g_name[DOODADS]);
    if (g_scenery && field(sc, "x", &d.sx) && field(sc, "y", &d.sy) && field(sc, "xRadius", &d.sxr) && field(sc, "yRadius", &d.syr)) TAKE(w_scenery, method(map, "PassThroughScenery", 4), scenery, g_name[SCENERY]);
    g_water = fixed(map, "waterLayer"); g_ground = fixed(map, "groundLayer");
    if (g_water && g_ground && field(proj, "x", &p.x) && field(proj, "y", &p.y) && field(proj, "xI", &p.xi) && field(proj, "yI", &p.yi) && field(proj, "projectileSize", &p.size) && field(proj, "t", &p.t) && field(proj, "raycastHit", &p.hit) && field(proj, "horizontalProjectile", &p.horizontal)
        && field(proj, "isWideProjectile", &p.wide) && field(proj, "canReflect", &p.reflect) && field(proj, "startProjectileSpeed", &p.start) && field(proj, "barrierLayer", &p.barrier) && field(proj, "friendlyBarrierLayer", &p.friendly) && field(proj, "groundLayer", &p.ground)
        && field(proj, "fragileLayer", &p.fragile) && field(proj, "playerNum", &p.player)) {
        g_sides_method = method(proj, "HitHorizontalWalls", 0);
        TAKE(w_oil, method(proj, "HitOil", 0), oil, g_name[OIL]); TAKE(w_fragile, method(proj, "HitFragile", 0), fragile, g_name[FRAGILE]);
        TAKE(w_walls, method(proj, "HitWalls", 0), walls, g_name[WALLS]); TAKE(w_sides, g_sides_method, sides, g_name[SIDES]);
        if (shell) TAKE(w_ahead, method(shell, "CheckWalls", 5), ahead, g_name[AHEAD]);
    }
    void *unit = cl(game, "", "Unit"); g_units = fixed(map, "units"); k = cl(game, "", "HeroController"); g_forced = fixed(k, "forceInvulnerability");
    if (field(unit, "Invulnerable", &q.safe) && field(unit, "x", &q.x) && field(unit, "y", &q.y) && field(unit, "width", &q.w) && field(unit, "height", &q.h) && field(unit, "_playerNum", &q.player)) {
        if (g_forced) TAKE(w_safe, method(unit, "get_invulnerable", 0), safe, g_name[SAFE]);
        if (g_units) { TAKE(w_alert, method(map, "AlertNearbyMooks", 6), alert, g_name[ALERT]); TAKE(w_alert5, method(map, "AlertNearbyMooks", 5), alert5, g_name[ALERT5]); }
    }
    for (int j = 0; j < 6; j++) {
        void *im = image(g_ask[j].image); k = im ? cl(im, "UnityEngine", g_ask[j].class) : NULL; if (!k || !g_direct[j]) { l_warn("quick: %s: missing", g_ask[j].icall); continue; }
        TAKE(w_direct[j], method(k, g_ask[j].method, 0), g_ask[j].fn, g_ask[j].icall);
    }
    void *rpc = cl(game, "", "RPCController"), *pid = cl(game, "", "PID"); g_ack = cl(game, "", "Ack");
    if (rpc && pid && g_ack && field(pid, "ID", &g_pid_at)) {
        TAKE(w_replay, method(rpc, "CreateReplayRPC", 9), replay, "CreateReplayRPC"); TAKE(w_replay2, method(rpc, "CreateReplayRPC2", 9), replay, "CreateReplayRPC2");
        TAKE(w_send, method(rpc, "SendRPC", 9), send, "SendRPC");
    }
    g_keep_fg = (uint32_t *) fixed(map, "persistentForegroundBlocks"); g_keep_bg = (uint32_t *) fixed(map, "persistentBackgroundBlocks"); g_keep_object = (uint32_t *) fixed(map, "persistentGameObject"); g_kept = (uint8_t *) fixed(map, "hasPersistedPastLevelLoad");
    if (g_keep_fg && g_keep_bg && g_keep_object && g_kept) { TAKE(w_persist, method(map, "PersistBlocks", 0), persist, "PersistBlocks"); if (w_persist) TAKE(w_drop, method(map, "DestroyPersistantBlocks", 0), drop, "DestroyPersistantBlocks"); }
    l_info("quick: %u small functions in place", g_used / 4);
    void *pf = cl(game, "", "PathfindingController"), *pp = cl(game, "", "PathPoint"), *gp = cl(game, "", "GridPoint");
    if (pf && field(pp, "fScore", &g_pp_f) && field(pp, "moveMode", &g_pp_mode) && field(pp, "point", &g_pp_point) && field(gp, "collumn", &g_gp_c) && field(gp, "row", &g_gp_r)) {
        TAKE(w_lowest, method(pf, "FindLowestFScore", 1), lowest, "FindLowestFScore"); TAKE(w_similar, method(pf, "FindSimilarPoint", 2), similar, "FindSimilarPoint");
        TAKE(w_in, method(pf, "IsInSet", 2), in_set, "IsInSet"); TAKE(w_in3, method(pf, "IsInSet", 3), in_set3, "IsInSet, 3"); TAKE(w_way, method(pf, "FindPath", 4), way, "FindPath");
    }
    { void *im = M(void *(*)(const char *), "mono_image_loaded")("UnityEngine.CoreModule"), *k2 = im ? cl(im, "UnityEngine", "SendMouseEvents") : NULL; if (k2) TAKE(w_mouse, method(k2, "DoSendMouseEvents", 1), mouse, "DoSendMouseEvents"); }
    { void *hud = cl(game, "", "PlayerHUD"), *d = M(void *(*)(const char *, int), "mono_method_desc_new")(":SetGrenadeMaterials(UnityEngine.Material)", 1);
      if (hud && d && field(hud, "rambroIcon", &g_icon)) TAKE(w_icons, M(void *(*)(void *, void *), "mono_method_desc_search_in_class")(d, hud), icons, "SetGrenadeMaterials"); }
    {   extern void *later_way[]; extern const void *later_hook[]; extern void later_ready(int, void *, const int *);
        void *ec = cl(game, "", "EffectsController"), *sp = cl(game, "", "SpawnMooksAction"), *pc = cl(game, "", "PauseController"); const int *pause = pc ? fixed(pc, "pauseStatus") : NULL;
        void *m[4] = { ec ? method(ec, "CreateGib", 9) : NULL, ec ? method(ec, "CreateGib", 11) : NULL, sp ? method(sp, "SpawnMook", 3) : NULL, ec ? method(ec, "CreateShrapnel", 8) : NULL };
        static const char *const n[4] = { "CreateGib", "CreateGib, 11", "SpawnMook", "CreateShrapnel" };
        for (int i = 0; pause && i < 4; i++) if (m[i]) { TAKE(later_way[i], m[i], later_hook[i], n[i]); if (later_way[i]) later_ready(i, m[i], pause); } }
    { void *rf = cl(game, "", "Randomf");
      if (rf && field(rf, "seed", &g_seed_at) && field(rf, "randomGenerator", &g_gen_at)) {
          TAKE(w_seed, method(rf, ".ctor", 1), seed_first, ".ctor of Randomf"); if (w_seed) TAKE(w_value, method(rf, "get_value", 0), value, "Randomf.value");
          if (w_seed && w_value) { put(method(rf, ".ctor", 1), (const void *) &seed);
#ifdef BRO_VERIF
              seed_check(rf);
#endif
          } } }
    { void *ts = cl(game, "", "TypeSerializer"); if (ts) { TAKE(w_bits, method(ts, "GetShortFromBoolArray", 1), bits, "GetShortFromBoolArray"); TAKE(w_bits8, method(ts, "GetByteFromBoolArray", 1), bits8, "GetByteFromBoolArray"); TAKE(w_yesno, method(ts, "BoolArrayFromInt", 1), yesno, "BoolArrayFromInt");
#ifdef BRO_VERIF
        if (w_bits && w_bits8 && w_yesno) bits_check();
#endif
    } }
    { void *ec = cl(game, "", "EffectsController"); if (ec) TAKE(w_flash, method(ec, "CreateShaderExplosion", 3), flash, "CreateShaderExplosion"); }
    for (int i = 0; i < 3; i++) { void *mc = i == 2 ? cl(game, "", "DaisyWheel") : i ? cl(game, "Effects", "ShrapnelManager") : cl(game, "", "MapController"), *up = mc ? M(void *(*)(void *), "mono_class_get_parent")(mc) : NULL; g_early[i] = up ? method(up, "get_Instance", 0) : NULL; if (!g_early[i]) l_warn("quick: early search %d: not found", i); }
    { extern void (*save_way)(int), save_progress(int); extern int save_install(void *); if (save_install(cl(game, "", "FileIO"))) TAKE(save_way, method(cl(game, "", "PlayerProgress"), "Save", 1), save_progress, "PlayerProgress.Save"); }
    static const struct { const char *space, *class, *name; int args; const char *as; } big[] = {
        { "", "SystemAction", "Start", 0, "SystemAction" }, { "", "CameraMoveAction", "Start", 0, "CameraMoveAction" }, { "", "SpawnMooksAction", "Start", 0, "SpawnMooksAction" }, { "", "SpawnResourceAction", "Start", 0, "SpawnResourceAction" },
        { "", "BombardmentAction", "Start", 0, "BombardmentAction" }, { "", "MammothKopterCommandAction", "Start", 0, "MammothKopterAction" }, { "", "CharacterAction", "Start", 0, "CharacterAction" }, { "", "LevelEventAction", "Start", 0, "LevelEventAction" },
        { "", "InfoBar", "AppearInternal", 4, "InfoBar" }, { "", "ReactionBubble", "RestartBubble", 0, "Bubble" }, { "", "Announcer", "AnnounceFailure", 2, "AnnounceFailure" }, { "", "Announcer", "CancelCurrentDelayedGo", 0, "Countdown" },
        { "", "LevelOverScreen", "Show", 1, "LevelOverScreen" }, { "", "GameModeController", "DetermineLevelOutcome", 0, "LevelOutcome" }, { "", "GameModeController", "SwitchLevel", 0, "SwitchLevel" },
        { "", "GameModeController", "LoadSceneCore", 1, "LoadSceneCore" }, { "", "GameState", "LoadLevel", 1, "LoadLevel" }, { "", "MapController", "DamageGround", 8, "DamageGround" }, { "", "MapController", "BurnGround_Local", 4, "BurnGround" },
        { "", "Map", "ExplodeUnits", 13, "ExplodeUnits" }, { "", "Map", "ShakeTrees", 5, "ShakeTrees" }, { "", "Map", "DisturbWildLife", 4, "DisturbWildLife" }, { "", "EffectsController", "CreatePlumes", 7, "Plumes" }, { "", "EffectsController", "CreateSparkShower", 9, "Sparks" },
        { "", "EffectsController", "CreateExplosionRangePop", 4, "RangePop" }, { "", "EffectsController", "CreateHugeExplosion", 15, "HugeExplosion" }, { "", "EffectsController", "PlayExplosionHugeSound", 4, "HugeSound" },
        { "", "EffectsController", "PlayExplosionSound", 3, "ExplosionSound" }, { "", "EffectsController", "CreateGibs", 8, "Gibs" }, { "", "Block", "ActuallyCollapse", 3, "BlockCollapse" }, { "", "TestVanDammeAnim", "Gib", 3, "Gib" }, { "", "Player", "InstantiateHero", 3, "NewHero" } };
    for (unsigned j = 0; j < sizeof big / sizeof *big; j++) trace(cl(game, big[j].space, big[j].class), big[j].as, big[j].name, big[j].args);
    l_info("trace: %d steps noted", g_traced);
}
void quick_frame(void) {
    static int done;
    if (!done && !strcmp(scene_name, "MainMenu")) { done = 1; FILE *off = fopen(DATA_PATH "raccourcis.txt", "r"); if (off) { fclose(off); done = 2; } else install(); }
    { extern void later_frame(void); later_frame(); }
    if (done != 1 || pthr_frames % 300 || !level_running()) return;
    { extern unsigned later_put, later_most; l_info("quick: %u generators asked for, %u made", g_seeds, g_seeds_used); if (later_put) l_info("later: %u pieces and enemies made in a following image, %u waiting at most", later_put, later_most); later_put = later_most = 0; }
#ifdef BRO_VERIF
    way_test(M(void *(*)(const char *), "mono_image_loaded")("Assembly-CSharp"));
#endif
    char line[560]; unsigned n = 0;
    for (int k = 0; k < N && n + 60 < sizeof line; k++) { if (g_short[k] + g_long[k]) n += (unsigned) snprintf(line + n, sizeof line - n, "%s%s %u+%u", n ? ", " : "", g_name[k], g_short[k] / 300, g_long[k] / 300); g_short[k] = g_long[k] = 0; }
    extern unsigned idle_direct; l_info("quick: per image, answered here + by the original: %s; %u questions to the engine, %u scripts called straight; in 300 images, %u recordings and %u messages to nobody spared, %u ways looked for (%u squares), %u flashes one on the other", n ? line : "none", g_directs / 300, idle_direct / 300, g_replays, g_nobody, g_paths, g_path_seen, g_flash_spared); g_directs = idle_direct = g_replays = g_nobody = g_paths = g_path_seen = g_flash_spared = 0;
}
