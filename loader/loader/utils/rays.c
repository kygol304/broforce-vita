/* rays.c -- the game's questions to the physics, answered here.
 * Each character looks for the ground, the walls, the ceiling, the ladders and the traps around it with rays and boxes sent into the physics, at every image: 200
 * questions and more, 5 ms and more on the console, a third of the time of the scripts. PhysX is made for any shape in three dimensions; a level of
 * Broforce holds some 800 rectangles and nothing else, and nearly all questions go straight up, down, left or right. The same rectangles are
 * kept here in squares of 32 units, told by the same functions of Unity that tell PhysX, and a question looks only at the squares it crosses.
 * Anything unusual (a shape that is not an upright box, a turned one, a question out of the plane) still goes to PhysX when it could matter. One answer in 64 is
 * compared with that of PhysX while playing: too many differences, and everything goes back to it. File ux0:data/broforce/rayons.txt: PhysX only. */
#include <psp2/kernel/processmgr.h>
#include <so_util/so_util.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "reimpl/pthr.h"
#include "utils/logger.h"
#include "utils/scenelog.h"
extern so_module so_mod_unity, so_mod_mono;
extern int level_running(void);
#define UN(t, at) ((t) (so_mod_unity.load_addr + (at)))
#define SHAPES 8192
#define NODES 24576
#define CELL 32.0f
#define NX 128
#define NY 64
#define BIG 40                                                   /* squares; more: looked at every time */
typedef struct { float x0, y0, x1, y1; uint32_t bit; uint32_t *c; uint8_t used, trigger, odd, body, big, nodes; float z0, z1; } shape;
static shape g_s[SHAPES]; static int g_top, g_free[SHAPES], g_frees;
static struct { int next, shape; } g_n[NODES]; static int g_nfree = -1, g_ntop;
static int g_cell[NX * NY]; static int g_big[512], g_bigs; static int g_body[1024], g_bodies;
static struct { uint32_t *c; int s; } g_h[SHAPES * 2];
static int g_ready, g_broken; int rays_as_before; static int g_on;
static uint16_t g_time = 1;                                     /* changes when bodies may have moved */
unsigned rays_sync_us;
#define n_sync_us rays_sync_us
static unsigned n_asked[3], n_ours[3], n_us[2], n_checked, n_wrong, n_odd, n_all_checked, n_all_wrong, n_other[2];

static unsigned hash(const uint32_t *c) { return ((uint32_t) (uintptr_t) c >> 4) * 2654435761u >> 18; }
static int find(const uint32_t *c) { for (unsigned h = hash(c);; h = (h + 1) & (SHAPES * 2 - 1)) { if (g_h[h].c == c) return (int) h; if (!g_h[h].c) return -1; } }
static void hash_out(int h) {
    unsigned i = (unsigned) h, j = i;
    for (;;) {
        g_h[i].c = NULL;
        for (;;) { j = (j + 1) & (SHAPES * 2 - 1); if (!g_h[j].c) return; unsigned k = hash(g_h[j].c); if (i <= j ? (i < k && k <= j) : (i < k || k <= j)) continue; break; }
        g_h[i] = g_h[j]; i = j;
    }
}
static void cells_out(shape *s, int id) {
    if (s->big) { for (int i = 0; i < g_bigs; i++) if (g_big[i] == id) { g_big[i] = g_big[--g_bigs]; break; } s->big = 0; return; }
    if (!s->nodes) return;
    s->nodes = 0;
    int ax = (int) floorf(s->x0 / CELL), bx = (int) floorf(s->x1 / CELL), ay = (int) floorf(s->y0 / CELL), by = (int) floorf(s->y1 / CELL);
    for (int y = ay; y <= by; y++) for (int x = ax; x <= bx; x++) {
        int *p = &g_cell[(y & (NY - 1)) * NX + (x & (NX - 1))];
        while (*p >= 0) { if (g_n[*p].shape == id) { int n = *p; *p = g_n[n].next; g_n[n].next = g_nfree; g_nfree = n; break; } p = &g_n[*p].next; }
    }
}
static void cells_in(shape *s, int id) {
    int ax = (int) floorf(s->x0 / CELL), bx = (int) floorf(s->x1 / CELL), ay = (int) floorf(s->y0 / CELL), by = (int) floorf(s->y1 / CELL);
    if ((bx - ax + 1) * (by - ay + 1) > BIG || bx - ax >= NX || by - ay >= NY) { if (g_bigs < 512) { g_big[g_bigs++] = id; s->big = 1; } else g_broken = 1; return; }
    for (int y = ay; y <= by; y++) for (int x = ax; x <= bx; x++) {
        int n = g_nfree; if (n >= 0) g_nfree = g_n[n].next; else if (g_ntop < NODES) n = g_ntop++; else { g_broken = 1; return; }
        int *p = &g_cell[(y & (NY - 1)) * NX + (x & (NX - 1))]; g_n[n].shape = id; g_n[n].next = *p; *p = n;
    }
    s->nodes = 1;
}
static void measure(shape *s, int id) {                          /* where is it now? */
    uint32_t *c = s->c; if (!c[9]) return;
    float b[6]; UN(void (*)(float *, uint32_t), 0x4b2dc4)(b, c[9]);     /* centre, half size */
    float x0 = b[0] - b[3], x1 = b[0] + b[3], y0 = b[1] - b[4], y1 = b[1] + b[4];
    s->z0 = b[2] - b[5]; s->z1 = b[2] + b[5];
    s->bit = 1u << (*(uint32_t *) (uintptr_t) (c[7] + 56) & 31); s->trigger = ((uint8_t *) c)[40];
    if (s->used == 2 && x0 == s->x0 && x1 == s->x1 && y0 == s->y0 && y1 == s->y1) return;
    /* an upright box fills its bounds; the lengths may be exchanged by a quarter turn */
    s->odd = 1;
    if (c[0] == so_mod_unity.load_addr + 0x10dd038u) {
        struct { uint32_t type; float half[3]; } g = { 3, { 0, 0, 0 } }; uint32_t *px = (uint32_t *) (uintptr_t) c[9];
        ((int (*)(void *, void *)) (uintptr_t) *(uint32_t *) (uintptr_t) (px[0] + 36))(px, &g);      /* PxShape::getBoxGeometry */
        const float *e = g.half;
        const float t = 0.002f + 0.001f * (b[3] + b[4]);
        if ((fabsf(e[0] - b[3]) < t && fabsf(e[1] - b[4]) < t) || (fabsf(e[1] - b[3]) < t && fabsf(e[0] - b[4]) < t)) s->odd = 0;
    }
    if (s->used == 2) cells_out(s, id);
    s->x0 = x0; s->x1 = x1; s->y0 = y0; s->y1 = y1; s->used = 2;
    cells_in(s, id);
}
static void start(void) { for (int i = 0; i < NX * NY; i++) g_cell[i] = -1; g_ready = 1; }
void rays_added(uint32_t *c) {
    if (!c || !c[9] || g_broken) return;
    if (!g_ready) start();
    int h = find(c), id;
    if (h >= 0) id = g_h[h].s;
    else {
        if (g_frees) id = g_free[--g_frees]; else if (g_top < SHAPES) id = g_top++; else { g_broken = 1; return; }
        unsigned k = hash(c); while (g_h[k].c) k = (k + 1) & (SHAPES * 2 - 1);
        g_h[k].c = c; g_h[k].s = id; memset(&g_s[id], 0, sizeof g_s[id]); g_s[id].c = c; g_s[id].used = 1;
    }
    shape *s = &g_s[id];
    int body = UN(void *(*)(void *), 0x4b1a30)(c) != NULL;
    if (body != s->body) { s->body = (uint8_t) body; if (body) { if (g_bodies < 1024) g_body[g_bodies++] = id; else g_broken = 1; } else for (int i = 0; i < g_bodies; i++) if (g_body[i] == id) { g_body[i] = g_body[--g_bodies]; break; } }
    measure(s, id);
}
void rays_removed(uint32_t *c) {
    if (!c || !g_ready) return;
    int h = find(c); if (h < 0) return;
    int id = g_h[h].s; shape *s = &g_s[id];
    if (s->used == 2) cells_out(s, id);
    if (s->body) for (int i = 0; i < g_bodies; i++) if (g_body[i] == id) { g_body[i] = g_body[--g_bodies]; break; }
    s->used = 0; s->c = NULL; s->bit = 0; g_free[g_frees++] = id; hash_out(h);
}
void rays_moved(uint32_t *c) { int h = c && g_ready ? find(c) : -1; if (h >= 0) measure(&g_s[g_h[h].s], g_h[h].s); }
void rays_bodies_moved(void) { g_time++; }

/* ---- the questions: a rectangle of half size (hx, hy), nothing for a ray, going straight in one direction, or a slanted ray */
typedef struct { float x, y, z, hx, hy, dx, dy, far; uint32_t mask; int triggers; float best; shape *hit; float over; int odd; } ask;
static inline void against(ask *a, shape *s) {
    if (!(s->bit & a->mask) || (s->trigger && !a->triggers) || s->z0 > a->z || s->z1 < a->z) return;
    float d, o;
    if (a->dx == 0) {
        o = (a->x + a->hx < s->x1 ? a->x + a->hx : s->x1) - (a->x - a->hx > s->x0 ? a->x - a->hx : s->x0);
        if (a->hx > 0 ? o <= 1e-4f : o < 0) return;
        d = a->dy < 0 ? a->y - a->hy - s->y1 : s->y0 - a->y - a->hy;
        if (d < 0 && (a->dy < 0 ? a->y + a->hy <= s->y0 : a->y - a->hy >= s->y1)) return;          /* behind */
    } else if (a->dy == 0) {
        o = (a->y + a->hy < s->y1 ? a->y + a->hy : s->y1) - (a->y - a->hy > s->y0 ? a->y - a->hy : s->y0);
        if (a->hy > 0 ? o <= 1e-4f : o < 0) return;
        d = a->dx < 0 ? a->x - a->hx - s->x1 : s->x0 - a->x - a->hx;
        if (d < 0 && (a->dx < 0 ? a->x + a->hx <= s->x0 : a->x - a->hx >= s->x1)) return;
    } else {
        float tx0 = (s->x0 - a->x) / a->dx, tx1 = (s->x1 - a->x) / a->dx, ty0 = (s->y0 - a->y) / a->dy, ty1 = (s->y1 - a->y) / a->dy;
        if (tx0 > tx1) { float t = tx0; tx0 = tx1; tx1 = t; }
        if (ty0 > ty1) { float t = ty0; ty0 = ty1; ty1 = t; }
        d = tx0 > ty0 ? tx0 : ty0; float end = tx1 < ty1 ? tx1 : ty1; o = 0;
        if (end < d || end < 0) return;
    }
    if (d > a->far) return;
    if (s->odd) { a->odd = 1; return; }
    if (d < 0 || (d == 0 && a->hx == 0)) { if (a->hx > 0) a->odd = 1; return; }      /* starts inside, or just on its face: a ray does not see it; a box, PhysX decides */
    if (d < a->best - 1e-4f || (d < a->best + 1e-4f && o > a->over)) { a->best = d; a->hit = s; a->over = o; }
}
/* Those that move by themselves (vehicles, chains): measured again once per image and per synchronisation, and only the kinds asked for. */
static uint32_t g_fresh; static uint16_t g_fresh_at;
static inline void bodies(uint32_t mask) {
    if (g_fresh_at != g_time) { g_fresh_at = g_time; g_fresh = 0; }
    if (!(mask & ~g_fresh)) return;
    mask &= ~g_fresh;
    for (int i = 0; i < g_bodies; i++) { int id = g_body[i]; if (g_s[id].bit & mask) measure(&g_s[id], id); }
    g_fresh |= mask;
}
static void look(ask *a) {
    bodies(a->mask);
    a->best = 1e30f; a->hit = NULL; a->over = -1; a->odd = 0;
    for (int i = 0; i < g_bigs; i++) against(a, &g_s[g_big[i]]);
    float ex = a->x + a->dx * a->far, ey = a->y + a->dy * a->far;
    int ax = (int) floorf((fminf(a->x, ex) - a->hx) / CELL), bx = (int) floorf((fmaxf(a->x, ex) + a->hx) / CELL), ay = (int) floorf((fminf(a->y, ey) - a->hy) / CELL), by = (int) floorf((fmaxf(a->y, ey) + a->hy) / CELL);
    if (bx - ax >= NX) bx = ax + NX - 1;
    if (by - ay >= NY) by = ay + NY - 1;
#define SQUARE(x, y) for (int n = g_cell[((y) & (NY - 1)) * NX + ((x) & (NX - 1))]; n >= 0; n = g_n[n].next) against(a, &g_s[g_n[n].shape]);
    if (a->dx == 0) {                                             /* row after row from the start: nothing nearer can come after a hit */
        int up = a->dy > 0;
        for (int k = 0; k <= by - ay; k++) {
            int y = up ? ay + k : by - k;
            if (a->hit && a->best < (up ? (float) y * CELL - a->y - a->hy : a->y - a->hy - (float) (y + 1) * CELL)) break;
            for (int x = ax; x <= bx; x++) SQUARE(x, y)
        }
    } else if (a->dy == 0) {
        int right = a->dx > 0;
        for (int k = 0; k <= bx - ax; k++) {
            int x = right ? ax + k : bx - k;
            if (a->hit && a->best < (right ? (float) x * CELL - a->x - a->hx : a->x - a->hx - (float) (x + 1) * CELL)) break;
            for (int y = ay; y <= by; y++) SQUARE(x, y)
        }
    } else {
        for (int x = ax; x <= bx; x++) {                          /* in each column, only the rows the ray goes through */
            float t0 = ((float) x * CELL - a->x) / a->dx, t1 = ((float) (x + 1) * CELL - a->x) / a->dx;
            if (t0 > t1) { float t = t0; t0 = t1; t1 = t; }
            if (t0 < 0) t0 = 0;
            if (t1 > a->far) t1 = a->far;
            float ya = a->y + a->dy * t0, yb = a->y + a->dy * t1; int r0 = (int) floorf(fminf(ya, yb) / CELL), r1 = (int) floorf(fmaxf(ya, yb) / CELL);
            if (r0 < ay) r0 = ay;
            if (r1 > by) r1 = by;
            for (int y = r0; y <= r1; y++) SQUARE(x, y)
        }
    }
}
static void answer(const ask *a, float *h) {
    const shape *s = a->hit; uint32_t *w = (uint32_t *) h;
    h[0] = a->x + a->dx * (a->best + (a->dx != 0 && a->dy == 0 ? a->hx : 0)); h[1] = a->y + a->dy * (a->best + (a->dy != 0 && a->dx == 0 ? a->hy : 0)); h[2] = a->z;
    if (a->hx > 0 && a->dx == 0) h[0] = ((a->x + a->hx < s->x1 ? a->x + a->hx : s->x1) + (a->x - a->hx > s->x0 ? a->x - a->hx : s->x0)) * 0.5f;
    h[3] = h[4] = h[5] = 0;
    if (a->dx == 0) h[4] = a->dy < 0 ? 1.0f : -1.0f;
    else if (a->dy == 0) h[3] = a->dx < 0 ? 1.0f : -1.0f;
    else { float tx = ((a->dx > 0 ? s->x0 : s->x1) - a->x) / a->dx, ty = ((a->dy > 0 ? s->y0 : s->y1) - a->y) / a->dy; if (tx > ty) h[3] = a->dx < 0 ? 1.0f : -1.0f; else h[4] = a->dy < 0 ? 1.0f : -1.0f; }
    w[6] = 0xffffffffu; h[7] = a->best; w[8] = w[9] = 0; w[10] = (uint32_t) (uintptr_t) s->c;
}
static int (*g_ray)(void *, const float *, uint32_t, uint32_t *, int, int), (*g_test)(void *, const float *, uint32_t, int, int), (*g_box)(void *, const float *, const float *, const float *, const float *, uint32_t, uint32_t *, int, int);
/* fills the question; 0: not one of ours */
static int ours(ask *a, const float *o, const float *d, uint32_t far, int mask, int q, float hx, float hy) {
    if (!g_on || rays_as_before || d[2] > 1e-5f || d[2] < -1e-5f) return 0;
    uint8_t *m = UN(uint8_t *(*)(int), 0x3ea1d0)(9);              /* PhysicsManager */
    extern void rays_sync(void *); rays_sync(m);
    a->x = o[0]; a->y = o[1]; a->z = o[2]; a->hx = hx; a->hy = hy; a->dx = d[0]; a->dy = d[1]; a->mask = (uint32_t) mask; memcpy(&a->far, &far, 4);
    if (a->dx < 1e-6f && a->dx > -1e-6f) a->dx = 0;
    if (a->dy < 1e-6f && a->dy > -1e-6f) a->dy = 0;
    float l = a->dx * a->dx + a->dy * a->dy; if (l < 0.999f || l > 1.001f) return 0;
    if (hx > 0 && a->dx != 0 && a->dy != 0) return 0;
    if (!(a->far < 4000)) a->far = 4000;
    if (!(a->far > 0)) return 0;
    a->triggers = q == 2 || (q == 0 && m[56]);
    look(a);
    if (a->odd) { n_odd++; return 0; }
    return 1;
}
#ifdef BRO_RAYS_CHECK
#define EVERY 1
#else
#define EVERY 64
#endif
static void compare(int kind, const ask *a, int r, const float *h) {
    n_checked++; n_all_checked++;
    int mine = a->hit != NULL;
    if (mine == r && (!r || !h || fabsf(h[7] - a->best) < 0.05f)) {
        if (r && h && *(const uint32_t *) &h[10] != (uint32_t) (uintptr_t) a->hit->c) n_other[kind == 3]++;      /* two of them at the same distance */
        return;
    }
    n_wrong++; n_all_wrong++;
    static int said; if (said < 40) { said++; const shape *s = a->hit;
        l_info("rays: %d at %d %d dir %d %d half %d far %d mask %08x: PhysX %d dist %d, here %d dist %d (hundredths)", kind, (int) (a->x * 100), (int) (a->y * 100), (int) (a->dx * 100), (int) (a->dy * 100), (int) (a->hx * 100), (int) (a->far * 100), (unsigned) a->mask, r, r && h ? (int) (h[7] * 100) : -1, mine, mine ? (int) (a->best * 100) : -1);
        if (r && h) { int k = find((uint32_t *) (uintptr_t) *(const uint32_t *) &h[10]); if (k < 0) l_info("rays:    PhysX found one unknown here"); else { shape *p = &g_s[g_h[k].s]; l_info("rays:    PhysX found %d %d to %d %d z %d %d odd %d body %d trigger %d bit %08x", (int) (p->x0 * 100), (int) (p->y0 * 100), (int) (p->x1 * 100), (int) (p->y1 * 100), (int) p->z0, (int) p->z1, p->odd, p->body, p->trigger, (unsigned) p->bit); } }
        if (mine) l_info("rays:    here %d %d to %d %d z %d %d body %d trigger %d bit %08x shape %d", (int) (s->x0 * 100), (int) (s->y0 * 100), (int) (s->x1 * 100), (int) (s->y1 * 100), (int) s->z0, (int) s->z1, s->body, s->trigger, (unsigned) s->bit, s->c[9] != 0); }
    if (n_all_checked > 400 && n_all_wrong * 25 > n_all_checked) { g_broken = 1; l_warn("rays: %u answers of %u differ from PhysX: back to it", n_all_wrong, n_all_checked); }
}
/* a reading of the clock is 0.3 us on the console, two of them per question: one question in eight is timed */
#define T(i) int timed = (n_asked[i]++ & 7) == 0; uint32_t t0 = timed ? sceKernelGetProcessTimeLow() : 0;
#define E (timed ? (sceKernelGetProcessTimeLow() - t0) * 8 : 0)
static int ray(void *self, const float *r, uint32_t far, uint32_t *hit, int mask, int q) {
    T(0) ask a;
    if (!ours(&a, r, r + 3, far, mask, q, 0, 0)) { int k = g_ray(self, r, far, hit, mask, q); n_us[1] += E; return k; }
    n_ours[0]++;
    if (a.hit) answer(&a, (float *) hit);
    n_us[0] += E;
    if (n_ours[0] % EVERY == 0) { uint32_t w[11]; int k = g_ray(self, r, far, w, mask, q); compare(1, &a, k, (float *) w); if (EVERY == 1 && k) memcpy(hit, w, 44); if (EVERY == 1) return k; }
    return a.hit != NULL;
}
static int test(void *self, const float *r, uint32_t far, int mask, int q) {
    T(1) ask a;
    if (!ours(&a, r, r + 3, far, mask, q, 0, 0)) { int k = g_test(self, r, far, mask, q); n_us[1] += E; return k; }
    n_ours[1]++; n_us[0] += E;
    if (n_ours[1] % EVERY == 0) { int k = g_test(self, r, far, mask, q); compare(2, &a, k, NULL); if (EVERY == 1) return k; }
    return a.hit != NULL;
}
static int box(void *self, const float *c, const float *half, const float *d, const float *turn, uint32_t far, uint32_t *hit, int mask, int q) {
    T(2) ask a;
    if (turn[3] < 0.99999f || !ours(&a, c, d, far, mask, q, half[0], half[1])) { int k = g_box(self, c, half, d, turn, far, hit, mask, q); n_us[1] += E; return k; }
    n_ours[2]++;
    if (a.hit) answer(&a, (float *) hit);
    n_us[0] += E;
    if (n_ours[2] % EVERY == 0) { uint32_t w[11]; int k = g_box(self, c, half, d, turn, far, w, mask, q); compare(3, &a, k, (float *) w); if (EVERY == 1 && k) memcpy(hit, w, 44); if (EVERY == 1) return k; }
    return a.hit != NULL;
}
/* quick.c: 1: surely nothing on this way; 0: something, or not a question for here */
int rays_none(float x, float y, float dx, float dy, float far, int mask) {
    float l = sqrtf(dx * dx + dy * dy); if (!(l > 1e-3f) || !(far > 0) || !g_ray) return 0;
    float r[6] = { x, y, 0, dx / l, dy / l, 0 }; uint32_t w; memcpy(&w, &far, 4); ask a; static unsigned k;
    if (!ours(&a, r, r + 3, w, mask, 0, 0, 0) || a.hit) return 0;
    if (++k % EVERY == 0) { uint32_t h[11]; int found = g_ray(UN(uint8_t *(*)(int), 0x3ea1d0)(9), r, w, h, mask, 0); compare(1, &a, found, (float *) h); if (found) return 0; }
    return 1;
}
/* What touches this disc (a sphere, all is flat)? Usually nothing (ladders, end of the level), or one block (a bullet): then the list is given at once. Several, one at
 * the very edge, or a shape that is not upright: PhysX, in its own order. */
static void *(*g_disc)(uint8_t *, const float *, uint32_t, int, int); static unsigned n_disc, n_disc_none, n_disc_one, n_disc_us;
static void *disc(uint8_t *self, const float *c, uint32_t radius, int mask, int q) {
    if (level_running()) n_disc++;
    float r; memcpy(&r, &radius, 4);
    if (g_on && !rays_as_before && r < 200 && r > 0.06f) {
        uint8_t *m = UN(uint8_t *(*)(int), 0x3ea1d0)(9); extern void rays_sync(void *); rays_sync(m);
        int triggers = q == 2 || (q == 0 && m[56]), sure = 0, doubt = 0; const shape *hit = NULL; float in = (r - 0.05f) * (r - 0.05f), out = (r + 0.05f) * (r + 0.05f);
        bodies((uint32_t) mask);
#define NEAR(k) { const shape *s = &g_s[k]; if (s != hit && (s->bit & (uint32_t) mask) && (!s->trigger || triggers)) { \
            float dx = c[0] < s->x0 ? s->x0 - c[0] : c[0] > s->x1 ? c[0] - s->x1 : 0, dy = c[1] < s->y0 ? s->y0 - c[1] : c[1] > s->y1 ? c[1] - s->y1 : 0, dz = c[2] < s->z0 ? s->z0 - c[2] : c[2] > s->z1 ? c[2] - s->z1 : 0, w = dx * dx + dy * dy + dz * dz; \
            if (w <= out) { if (w > in || s->odd) doubt = 1; else { sure++; hit = s; } } } }
        int ax = (int) floorf((c[0] - r - 0.05f) / CELL), bx = (int) floorf((c[0] + r + 0.05f) / CELL), ay = (int) floorf((c[1] - r - 0.05f) / CELL), by = (int) floorf((c[1] + r + 0.05f) / CELL);
        for (int i = 0; i < g_bigs && !doubt && sure < 2; i++) NEAR(g_big[i])
        for (int y = ay; y <= by && !doubt && sure < 2; y++) for (int x = ax; x <= bx && !doubt && sure < 2; x++) for (int n = g_cell[(y & (NY - 1)) * NX + (x & (NX - 1))]; n >= 0 && !doubt && sure < 2; n = g_n[n].next) NEAR(g_n[n].shape)
        uint32_t *v = (uint32_t *) (self + 36);                          /* its list of answers: beginning, end, room */
        if (!doubt && (!sure || (sure == 1 && v[0] && v[2] - v[0] >= 4))) {
            static unsigned k; if (sure) n_disc_one++; else n_disc_none++;
            if (++k % EVERY == 0) {
                uint32_t *p = g_disc(self, c, radius, mask, q); n_checked++; n_all_checked++;
                if (p[1] - p[0] != (uint32_t) sure * 4 || (sure && *(uint32_t *) (uintptr_t) p[0] != (uint32_t) (uintptr_t) hit->c)) { n_wrong++; n_all_wrong++; l_info("rays: disc at %d %d radius %d mask %08x: %d here, PhysX %u", (int) (c[0] * 100), (int) (c[1] * 100), (int) (r * 100), (unsigned) mask, sure, (unsigned) (p[1] - p[0]) / 4); }
                return p;
            }
            if (sure) { *(uint32_t *) (uintptr_t) v[0] = (uint32_t) (uintptr_t) hit->c; v[1] = v[0] + 4; } else v[1] = v[0];
            return v;
        }
    }
    uint32_t t = sceKernelGetProcessTimeLow(); void *a = g_disc(self, c, radius, mask, q); if (level_running()) n_disc_us += sceKernelGetProcessTimeLow() - t;
    return a;
}
/* so_loader.c: puts these four in place of Unity's, and gives the originals */
void rays_install(uintptr_t o[4], uintptr_t mine[4]) {
    *(uintptr_t *) &g_disc = o[3]; mine[3] = (uintptr_t) disc;
    *(uintptr_t *) &g_ray = o[0]; *(uintptr_t *) &g_test = o[1]; *(uintptr_t *) &g_box = o[2];
    mine[0] = (uintptr_t) ray; mine[1] = (uintptr_t) test; mine[2] = (uintptr_t) box;
}
void rays_shortcut(void);
void rays_frame(void) {
    static int off = -1;
    if (off < 0) { FILE *f = fopen(DATA_PATH "rayons.txt", "r"); off = f != NULL; if (f) fclose(f); }
    g_on = !off && !g_broken && level_running(); g_time++;
    rays_shortcut();
    if (pthr_frames % 300 == 0 && level_running()) {
        l_info("questions to the physics per image: %u rays, %u tests, %u boxes; answered here: %u, %u, %u in %u us, by PhysX %u us, %u us of synchronisation; %u odd; %u discs, %u of them empty, %u with one, the others by PhysX %u us; %d shapes, %d bodies, %d large; %u checked, %u differ, neighbour named %u %u", n_asked[0] / 300, n_asked[1] / 300, n_asked[2] / 300,
               n_ours[0] / 300, n_ours[1] / 300, n_ours[2] / 300, n_us[0] / 300, n_us[1] / 300, n_sync_us / 300, n_odd / 300, n_disc / 300, n_disc_none / 300, n_disc_one / 300, n_disc_us / 300, g_top - g_frees, g_bodies, g_bigs, n_checked, n_wrong, n_other[0], n_other[1]);
        n_other[0] = n_other[1] = 0; memset(n_asked, 0, sizeof n_asked); memset(n_ours, 0, sizeof n_ours); n_disc = n_disc_one = n_disc_us = n_disc_none = n_us[0] = n_us[1] = n_sync_us = n_checked = n_wrong = n_odd = 0;
    }
}

/* The way from the game's code to these answers goes through four C# functions, one after the other, for 300 questions per image in a fight. The first of them is
 * made to come here at once. First the same questions are asked through both ways: if one answer differs, or the arguments do not arrive as expected, nothing is
 * changed. so_loader.c gives the two entries of Unity. */
uint32_t (*rays_entry)(const float *, const float *, uint32_t *, uint32_t, int, int), (*rays_entry_test)(const float *, const float *, uint32_t, int, int);
typedef uint32_t (*short_f)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, uint32_t, int);
typedef uint32_t (*short_t)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, int);
static uint32_t short_ray(uint32_t ox, uint32_t oy, uint32_t oz, uint32_t dx, uint32_t dy, uint32_t dz, uint32_t *hit, uint32_t far, int mask) {
    uint32_t v[6] = { ox, oy, oz, dx, dy, dz }; return rays_entry((const float *) v, (const float *) (v + 3), hit, far, mask, 0) & 0xff;
}
static uint32_t short_test(uint32_t ox, uint32_t oy, uint32_t oz, uint32_t dx, uint32_t dy, uint32_t dz, uint32_t far, int mask) {
    uint32_t v[6] = { ox, oy, oz, dx, dy, dz }; return rays_entry_test((const float *) v, (const float *) (v + 3), far, mask, 0) & 0xff;
}
static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
void rays_shortcut(void) {
    static int done; if (done || !g_on || !rays_entry || !rays_entry_test) return;
    done = 1;
    FILE *off = fopen(DATA_PATH "scripts.txt", "r"); if (off) { fclose(off); return; }
#define MN(t, n) ((t) so_symbol(&so_mod_mono, n))
    void *img = MN(void *(*)(const char *), "mono_image_loaded")("UnityEngine.PhysicsModule"); if (!img) { l_warn("rays: no physics module"); return; }
    static const char *const names[2] = { "UnityEngine.Physics:Raycast(UnityEngine.Vector3,UnityEngine.Vector3,UnityEngine.RaycastHit&,single,int)", "UnityEngine.Physics:Raycast(UnityEngine.Vector3,UnityEngine.Vector3,single,int)" };
    uint32_t *code[2];
    for (int i = 0; i < 2; i++) {
        void *d = MN(void *(*)(const char *, int), "mono_method_desc_new")(names[i], 1), *m = d ? MN(void *(*)(void *, void *), "mono_method_desc_search_in_image")(d, img) : NULL;
        code[i] = m ? MN(uint32_t *(*)(void *), "mono_compile_method")(m) : NULL;
        if (!code[i] || (uintptr_t) code[i] & 3) { l_warn("rays: %s not found", names[i]); return; }
    }
    static const float dir[4][2] = { { 0, -1 }, { 1, 0 }, { -1, 0 }, { 0, 1 } };
    unsigned hits = 0, bad = 0, us[2] = { 0, 0 };
    for (int pass = 0; pass < 2; pass++) for (int k = 0; k < 600; k++) {
        const shape *s = &g_s[(k * 37) % (g_top ? g_top : 1)]; float x = (s->x0 + s->x1) * 0.5f + 1.25f, y = s->y1 + 5.5f; int mask = -1;
        uint32_t o[3] = { bits(x), bits(y), 0 }, d[3] = { bits(dir[k & 3][0]), bits(dir[k & 3][1]), 0 }, far = bits(25), h[2][16]; memset(h, 0, sizeof h);
        uint32_t t = sceKernelGetProcessTimeLow();
        uint32_t r = pass ? short_ray(o[0], o[1], o[2], d[0], d[1], d[2], h[0], far, mask) : ((short_f) code[0])(o[0], o[1], o[2], d[0], d[1], d[2], h[0], far, mask) & 0xff;
        us[pass] += sceKernelGetProcessTimeLow() - t;
        if (pass) continue;
        uint32_t r2 = rays_entry((const float *) o, (const float *) d, h[1], far, mask, 0) & 0xff, r3 = ((short_t) code[1])(o[0], o[1], o[2], d[0], d[1], d[2], far, mask) & 0xff;
        hits += r2; bad += r != r2 || r3 != r2 || memcmp(h[0], h[1], sizeof h[0]);
    }
    if (bad || hits < 20) { l_warn("rays: the short way is not taken: %u of 600 differ, %u hits", bad, hits); return; }
    code[0][0] = code[1][0] = 0xe51ff004u; code[0][1] = (uint32_t) (uintptr_t) &short_ray; code[1][1] = (uint32_t) (uintptr_t) &short_test;
    extern void nfh2_flush_icache(void *, unsigned); nfh2_flush_icache(code[0], 8); nfh2_flush_icache(code[1], 8);
    l_info("rays: short way taken, 600 questions the same both ways, %u hits; %u us, now %u us", hits, us[0], us[1]);
}
