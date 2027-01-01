/* merge.c -- the scenery that does not move is drawn in large pieces.
 * A level shows 400 to 500 objects, of which some 400 are single tiles (earth, bricks, road, edges) that never move, each one costing the processor its
 * share of the preparation of every image. Those of the same material, in the same square of the level, are copied into one mesh; Unity's
 * list of objects keeps them, with a layer number that no camera shows (bit 5). Every three images each tile is compared with what it was: as soon
 * as one of them is destroyed, moves, or changes its mesh or its material, the whole piece goes back to its tiles, and is made again later.
 * File ux0:data/broforce/decor.txt: as in the original. */
#include <psp2/kernel/processmgr.h>
#include <so_util/so_util.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "reimpl/pthr.h"
#include "utils/logger.h"
#include "utils/scenelog.h"
extern so_module so_mod_mono, so_mod_unity;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
#define U(t, at) ((t) (so_mod_unity.load_addr + (at)))
#define HIDDEN 32u
#define CELL 128.0f
#define GROUPS 160
#define MOST 48                         /* tiles in a piece */
#define EVERY 24                        /* images between two looks at the objects */
#define TABLE 2048
typedef struct { uint32_t r, mesh, mat; float box[6]; } tile;                      /* r: Unity's Renderer */
typedef struct { uint32_t live, n, transparent; int cx, cy; uint32_t go, mr, mesh; void *mesh_object, *go_object; tile t[MOST]; } piece;       /* go, mr: 0 when never made */
typedef struct { tile t; uint32_t age; } known;
static piece *g_p; static known *g_now, *g_before;
typedef struct { int cx, cy; uint32_t layer, mat; int z; float depth; uint32_t at; } want;
static want *g_want; static unsigned g_wants, g_next;
volatile float merge_view[5];                                    /* left, bottom, right, top of the main camera, and 1 once known */
int merge_off;                                                   /* for the comparison of profile.c */
static struct { uint32_t r, until, times; } g_mover[256];
static unsigned n_built, n_dead, n_moved, n_far, n_failed, n_off, n_woken, t_check, t_survey, t_build;

/* meshes written by the game since the last image (UVs of a sprite, mostly) */
/* One piece in THIRDS is compared in each image (all of them: 1.2 to 2.2 ms per image on the console): each share has its own list of what was written since its last turn. */
#define THIRDS 3
static struct { uint32_t written[256], bits[128]; unsigned n; } g_w[THIRDS]; static unsigned g_turn;
void merge_mesh_written(const uint32_t *mesh_object) {
    if (!mesh_object || !g_p) return;
    uint32_t m = mesh_object[2];
    for (int k = 0; k < THIRDS; k++) {
        if (g_w[k].bits[m >> 9 & 127] >> (m >> 4 & 31) & 1) { unsigned i = 0, n = g_w[k].n < 256 ? g_w[k].n : 256; while (i < n && g_w[k].written[i] != m) i++; if (i < n) continue; }
        unsigned i = g_w[k].n++; if (i < 256) g_w[k].written[i] = m;
        g_w[k].bits[m >> 9 & 127] |= 1u << (m >> 4 & 31);
    }
}
static int written(uint32_t m) {
    if (!(g_w[g_turn].bits[m >> 9 & 127] >> (m >> 4 & 31) & 1)) return 0;
    if (g_w[g_turn].n > 256) return 1;
    for (unsigned i = 0; i < g_w[g_turn].n; i++) if (g_w[g_turn].written[i] == m) return 1;
    return 0;
}

typedef struct { uint32_t *node; uint32_t nodes; float *box; } scene;
static int the_scene(scene *s) {
    uint32_t *r = U(uint32_t *(*)(void), 0x3fa5bc)();
    if (!r) return 0;
    s->node = (uint32_t *) (uintptr_t) r[16]; s->nodes = r[18]; s->box = (float *) (uintptr_t) r[20];
    return s->node && s->box && r[22] == s->nodes;
}
/* The place of a renderer in the list, or -1. It may have been destroyed: its memory stays readable, but the list then knows nothing of it. */
static int place(const scene *s, uint32_t r) {
    uint32_t h = *(const uint32_t *) (uintptr_t) (r + 304);
    return h < s->nodes && s->node[h * 8 + 2] == r + 32 ? (int) h : -1;
}
static uint32_t material(uint32_t r) { const uint32_t *m = (const uint32_t *) (uintptr_t) r; return m[74] == 1 && m[72] ? *(const uint32_t *) (uintptr_t) m[72] : 0; }
/* 0: as it was, 1: gone, 2: changed */
static int changed(const scene *s, const tile *t, int hidden) {
    int h = place(s, t->r);
    if (h < 0) return 1;
    if (!(s->node[h * 8 + 3] & HIDDEN) == hidden) return 2;
    if (*(const uint32_t *) (uintptr_t) (t->r + 328) != t->mesh || material(t->r) != t->mat || memcmp(s->box + h * 6, t->box, 24)) return 2;
    return hidden && written(t->mesh) ? 2 : 0;
}
static void show(const scene *s, piece *p, int tiles) {
    for (unsigned i = 0; i < p->n; i++) { int h = place(s, p->t[i].r); if (h >= 0) { if (tiles) s->node[h * 8 + 3] &= ~HIDDEN; else s->node[h * 8 + 3] |= HIDDEN; } }
    if (((uint32_t *) p->go_object)[2]) U(void (*)(uint32_t, int), 0x5fa89c)(p->mr, !tiles);       /* Renderer::SetEnabled */
}
/* Is the piece itself in Unity's list? Not when its object was switched off. */
static int drawn(const piece *p) { return ((uint32_t *) p->go_object)[2] && *(const int *) (uintptr_t) (p->mr + 304) != -1; }
static unsigned slot(uint32_t r) { return (r >> 4) * 2654435761u >> 21; }
static known *look(known *k, uint32_t r) { unsigned h = slot(r); for (int i = 0; i < 64; i++, h = (h + 1) % TABLE) if (k[h].t.r == r || !k[h].t.r) return &k[h]; return NULL; }
static void apart(const scene *s, piece *p) {
    show(s, p, 1);
    for (unsigned i = 0; i < p->n; i++) { known *k = place(s, p->t[i].r) >= 0 ? look(g_before, p->t[i].r) : NULL; if (k) { k->t = p->t[i]; k->age = 2; } }      /* no need to wait again */
    p->live = 0;
}
static void moves(uint32_t r) {
    unsigned h = slot(r) % 256;
    if (g_mover[h].r != r) { g_mover[h].r = r; g_mover[h].times = 0; }
    if (g_mover[h].times < 6) g_mover[h].times++;
    g_mover[h].until = pthr_frames + (60u << g_mover[h].times);
}

static void *call(void *k, const char *name, int n, void *o, void **a) {
    void *m = M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name")(k, name, n), *exc = NULL;
    void *r = m ? M(void *(*)(void *, void *, void **, void **), "mono_runtime_invoke")(m, o, a, &exc) : NULL;
    if (!m || exc) { l_warn("merge: %s %s", name, m ? "raised an exception" : "missing"); return NULL; }
    return r;
}
static void *g_dom, *k_go, *k_obj, *k_mf, *k_mr, *k_mesh; static uint32_t *g_array;
static uint32_t keep(void *o) { return M(uint32_t (*)(void *, int), "mono_gchandle_new")(o, 1); }
static int make(piece *p) {
    typedef void *(*news)(void *, void *);
    void *(*type)(void *, void *) = M(void *(*)(void *, void *), "mono_type_get_object"), *(*ktype)(void *) = M(void *(*)(void *), "mono_class_get_type");
    p->go_object = p->mesh_object = NULL; p->mr = 0;
    void *go = M(news, "mono_object_new")(g_dom, k_go); if (!go) return 0; keep(go);
    void *a[2] = { M(void *(*)(void *, const char *), "mono_string_new")(g_dom, "bro scenery") };
    call(k_go, ".ctor", 1, go, a); if (!((uint32_t *) go)[2]) return 0;
    a[0] = go; call(k_obj, "DontDestroyOnLoad", 1, NULL, a);
    a[0] = type(g_dom, ktype(k_mf)); void *mf = call(k_go, "Internal_AddComponentWithType", 1, go, a);
    a[0] = type(g_dom, ktype(k_mr)); uint32_t *mr = call(k_go, "Internal_AddComponentWithType", 1, go, a);
    uint32_t *mesh = M(news, "mono_object_new")(g_dom, k_mesh);
    if (!mf || !mr || !mesh) return 0;
    keep(mesh); call(k_mesh, ".ctor", 0, mesh, NULL); if (!mesh[2]) return 0;
    U(void (*)(uint32_t, int), 0x5fa89c)(mr[2], 0);
    a[0] = mesh; call(k_mf, "set_sharedMesh", 1, mf, a);
    void *k_r = M(void *(*)(void *), "mono_class_get_parent")(k_mr); int zero = 0;
    a[0] = &zero;
    call(k_r, "set_lightProbeUsage", 1, mr, a); call(k_r, "set_reflectionProbeUsage", 1, mr, a); call(k_r, "set_shadowCastingMode", 1, mr, a); call(k_r, "set_receiveShadows", 1, mr, a);
    p->mr = mr[2]; p->mesh = mesh[2]; p->mesh_object = mesh; p->go_object = go;
    return 1;
}
static int start(void) {
    static int state;
    if (state) return state > 0;
    state = -1;
    FILE *f = fopen(DATA_PATH "decor.txt", "r"); if (f) { fclose(f); l_info("merge: off, asked by decor.txt"); return 0; }
    void *img = M(void *(*)(const char *), "mono_image_loaded")("UnityEngine.CoreModule");
    void *(*cl)(void *, const char *, const char *) = M(void *(*)(void *, const char *, const char *), "mono_class_from_name");
    g_dom = M(void *(*)(void), "mono_domain_get")();
    void *ci = NULL;
    if (img) { k_go = cl(img, "UnityEngine", "GameObject"); k_obj = cl(img, "UnityEngine", "Object"); k_mf = cl(img, "UnityEngine", "MeshFilter"); k_mr = cl(img, "UnityEngine", "MeshRenderer"); k_mesh = cl(img, "UnityEngine", "Mesh"); ci = cl(img, "UnityEngine", "CombineInstance"); }
    if (!k_go || !k_obj || !k_mf || !k_mr || !k_mesh || !ci) { l_warn("merge: classes missing"); return 0; }
    uint32_t al = 0; int size = M(int (*)(void *, uint32_t *), "mono_class_value_size")(ci, &al);
    if (size != 104) { l_warn("merge: CombineInstance of %d bytes", size); return 0; }
    g_array = M(void *(*)(void *, void *, uintptr_t), "mono_array_new")(g_dom, ci, MOST);
    piece *p = calloc(GROUPS, sizeof *p); g_now = calloc(TABLE, sizeof *g_now); g_before = calloc(TABLE, sizeof *g_before); g_want = calloc(1024, sizeof *g_want);
    if (!g_array || g_array[3] != MOST || !p || !g_now || !g_before || !g_want) { l_warn("merge: no memory"); return 0; }
    keep(g_array); g_p = p; state = 1;
    l_info("merge: scenery in large pieces, %u KB", (unsigned) (GROUPS * sizeof *p + 2 * TABLE * sizeof *g_now) / 1024);
    return 1;
}
/* render queue of a material (its number): from 2500 up, drawn from the back to the front, on top of each other */
static int queue(uint32_t mat) {
    static uint32_t id[128]; static int q[128];
    unsigned h = (mat * 2654435761u) >> 25;
    if (id[h] != mat) { void *m = U(void *(*)(uint32_t *), 0xe802c)(&mat); q[h] = m ? U(int (*)(void *), 0x898c00)(m) : -1; id[h] = mat; }
    return q[h];
}
static int order(const void *a, const void *b) {
    const want *x = a, *y = b;
#define C(f) if (x->f != y->f) return x->f < y->f ? -1 : 1
    C(cx); C(cy); C(layer); C(mat); C(z); C(depth); C(at);
    return 0;
}
/* which objects near the camera have not changed since the last look? */
static void survey(const scene *s) {
    memset(g_now, 0, TABLE * sizeof *g_now);
    const float x0 = merge_view[0] - CELL / 2, y0 = merge_view[1] - CELL / 2, x1 = merge_view[2] + CELL / 2, y1 = merge_view[3] + CELL / 2;
    const uint32_t kind = so_mod_unity.load_addr + 0x10e180cu;     /* MeshRenderer */
    unsigned n = 0, kept = 0;
    for (uint32_t i = 0; i < s->nodes && kept < TABLE * 3 / 4; i++) {
        const uint32_t *d = s->node + i * 8; const float *b = s->box + i * 6;
        __builtin_prefetch(b + 48); __builtin_prefetch(d + 64);
        if (b[0] < x0 || b[0] > x1 || b[1] < y0 || b[1] > y1 || b[3] > CELL / 2 || b[4] > CELL / 2) continue;
        if (!d[2] || d[3] & HIDDEN || d[7] >= 0xc0000000u || *(const uint32_t *) (uintptr_t) d[2] != kind) continue;
        tile t = { .r = d[2] - 32 }; t.mesh = *(const uint32_t *) (uintptr_t) (t.r + 328); t.mat = material(t.r); memcpy(t.box, b, 24);
        if (!t.mesh || !t.mat) continue;
        known *k = look(g_now, t.r), *o = look(g_before, t.r);
        if (!k) continue;
        kept++;
        k->t = t; k->age = o && !memcmp(&o->t, &t, sizeof t) && !written(t.mesh) ? o->age + 1 : 0;
        if (!k->age || n >= 1024) continue;
        unsigned h = slot(t.r) % 256; if (g_mover[h].r == t.r && (int) (g_mover[h].until - pthr_frames) > 0) continue;
        int q = queue(t.mat); if (q < 0) continue;
        want *w = &g_want[n++];
        w->cx = (int) floorf(b[0] / CELL); w->cy = (int) floorf(b[1] / CELL); w->layer = d[3]; w->mat = t.mat; w->z = q >= 2500 ? (int) floorf(b[2] * 2 + 0.5f) : 0;
        w->depth = q >= 2500 ? -b[2] : b[2]; w->at = (uint32_t) (k - g_now);
    }
    qsort(g_want, n, sizeof *g_want, order);
    g_wants = n; g_next = 0;
    /* g_before: the last look, read by apart() and build() */
    { known *k = g_before; g_before = g_now; g_now = k; }
}
static int same(const want *a, const want *b) { return a->cx == b->cx && a->cy == b->cy && a->layer == b->layer && a->mat == b->mat && a->z == b->z; }
/* makes one piece; 0 when there is nothing left to make */
static int build(const scene *s) {
    while (g_next < g_wants) {
        const want *w = g_want + g_next; unsigned n = 1;
        while (g_next + n < g_wants && n < MOST && same(w, w + n)) n++;
        g_next += n;
        int see_through = w->z != 0 || queue(w->mat) >= 2500;
        if (n < (see_through ? 2 : 3)) continue;
        piece *p = NULL; for (int i = 0; i < GROUPS && !p; i++) if (!g_p[i].live) p = &g_p[i];
        if (!p) return 0;
        if ((!p->go_object || !((uint32_t *) p->go_object)[2]) && !make(p)) { l_warn("merge: no object"); g_wants = 0; return 0; }
        unsigned m = 0, corners = 0; uint8_t *c = (uint8_t *) (g_array + 4);
        for (unsigned i = 0; i < n; i++) {
            const tile *t = &g_before[w[i].at].t;
            if (!t->r || changed(s, t, 0) || written(t->mesh)) continue;
            uint32_t fake[3] = { 0, 0, t->mesh };
            int v = U(int (*)(void *), 0xe5ae8)(fake);
            if (v < 3 || v > 200 || !U(int (*)(void *), 0xe5a94)(fake)) { moves(t->r); continue; }
            float f[16] __attribute__((aligned(16))); U(void (*)(float *, uint32_t), 0x5fac6c)(f, t->r);
            float det = f[0] * (f[5] * f[10] - f[6] * f[9]) - f[4] * (f[1] * f[10] - f[2] * f[9]) + f[8] * (f[1] * f[6] - f[2] * f[5]);
            if (!(det > 1e-6f)) { moves(t->r); continue; }        /* mirrored: the other side would show */
            uint32_t *q = (uint32_t *) (c + m * 104); memset(q, 0, 104);
            q[0] = *(const uint32_t *) (uintptr_t) (t->mesh + 4); memcpy(q + 2, f, 64);
            p->t[m++] = *t; corners += v;
        }
        if (m < 2) continue;
        g_array[3] = m;
        U(void (*)(void *, int), 0xe5bc4)(p->mesh_object, 0);
        U(void (*)(void *, void *, int, int, int), 0xe5cec)(p->mesh_object, g_array, 1, 1, 0);
        g_array[3] = MOST;
        int got = U(int (*)(void *), 0xe5ae8)(p->mesh_object);
        if (got != (int) corners) { static int said; if (said++ < 5) l_warn("merge: %d corners instead of %u, left as tiles", got, corners); n_failed++; for (unsigned i = 0; i < m; i++) moves(p->t[i].r); return 1; }
        int layer = (int) (w->layer & 31); void *a[1] = { &layer };
        call(k_go, "set_layer", 1, p->go_object, a);
        U(void (*)(uint32_t, int), 0x5f9980)(p->mr, 1); U(void (*)(uint32_t, uint32_t, int), 0x5fab34)(p->mr, w->mat, 0);
        p->n = m; p->cx = w->cx; p->cy = w->cy; p->live = 1; p->transparent = see_through;
        show(s, p, 0);
        if (!drawn(p)) {
            /* The pause switches off every object of the game, these included, and leaving it by "restart level" or "return to map" never switches them on again:
             * the objects of the level are made anew, but these outlive it, and the scenery stayed invisible until the game was closed. */
            int one = 1; void *b[1] = { &one }; call(k_go, "SetActive", 1, p->go_object, b); n_woken++;
            scene now;
            if (!drawn(p) && the_scene(&now)) { static int said; if (said++ < 5) l_warn("merge: a piece cannot be shown, left as tiles"); n_failed++; show(&now, p, 1); p->live = 0; for (unsigned i = 0; i < m; i++) moves(p->t[i].r); return 1; }
        }
        n_built++;
        return 1;
    }
    return 0;
}
void merge_frame(void) {
    static int off, playing; static unsigned at;
    if (strncmp(scene_name, "Test", 4) || merge_view[4] == 0) {
        if (playing) { scene s; if (the_scene(&s)) for (int i = 0; i < GROUPS; i++) if (g_p[i].live) apart(&s, &g_p[i]); g_wants = playing = 0; merge_view[4] = 0; memset(g_mover, 0, sizeof g_mover); }
        return;
    }
    if (!start()) return;
    scene s; if (!the_scene(&s)) return;
    if (!playing) { playing = 1; memset(g_before, 0, TABLE * sizeof *g_before); }
    uint32_t t0 = sceKernelGetProcessTimeLow();
    if (off != merge_off) { off = merge_off; for (int i = 0; i < GROUPS; i++) if (g_p[i].live) show(&s, &g_p[i], off); }
    unsigned live = 0, tiles = 0;
    for (int i = 0; i < GROUPS; i++) {
        piece *p = &g_p[i]; if (!p->live) continue;
        if ((unsigned) i % THIRDS != g_turn) { live++; tiles += p->n; continue; }
        int bad = 0;
        for (unsigned k = 0; k < p->n; k++) {
            if (k + 4 < p->n) __builtin_prefetch((const void *) (uintptr_t) (p->t[k + 4].r + 304));
            int c = changed(&s, &p->t[k], !off); if (!c) continue;
            if (c == 1) n_dead++; else { n_moved++; moves(p->t[k].r); }
            bad = 1;
        }
        if (!bad && !off && !drawn(p)) { bad = 1; n_off++; }         /* switched off by somebody: back to the tiles */
        float x = (p->cx + 0.5f) * CELL, y = (p->cy + 0.5f) * CELL;
        if (!bad && (x < merge_view[0] - 3 * CELL || x > merge_view[2] + 3 * CELL || y < merge_view[1] - 3 * CELL || y > merge_view[3] + 3 * CELL)) { bad = 1; n_far++; }
        if (bad) apart(&s, p); else live++, tiles += p->n;
    }
    uint32_t t1 = sceKernelGetProcessTimeLow(); t_check += t1 - t0;
    if (!off) {
        if (pthr_frames - at >= EVERY) { at = pthr_frames; survey(&s); t_survey += sceKernelGetProcessTimeLow() - t1; }
        else if (g_next < g_wants) { build(&s); t_build += sceKernelGetProcessTimeLow() - t1; }
    }
    memset(&g_w[g_turn], 0, sizeof g_w[0]); g_turn = (g_turn + 1) % THIRDS;
    if (pthr_frames % 300 == 0) {
        l_info("merge: %u objects in %u pieces; since last time %u made, %u failed, taken apart: %u gone, %u changed, %u far, %u switched off; %u switched on again; us per image: check %u, look %u, make %u", tiles, live, n_built, n_failed, n_dead, n_moved, n_far, n_off, n_woken, t_check / 300, t_survey / 300, t_build / 300);
        n_built = n_failed = n_dead = n_moved = n_far = n_off = n_woken = t_check = t_survey = t_build = 0;
    }
}
