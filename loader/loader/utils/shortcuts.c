/* shortcuts.c -- C# functions of the game called all the time, written again here.
 * SpriteSM.SetLowerLeftPixel chooses the picture of a character, of its weapon, of an effect: some 60 to 100 times per image in a fight, through twenty C# functions
 * each time. Same sums here, then straight to Unity's mesh. The first 400 times, the original does the work and what would have been written here is compared
 * with it; one difference, and the original stays. File ux0:data/broforce/scripts.txt: as in the original. */
#include <psp2/kernel/processmgr.h>
#include <so_util/so_util.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "utils/logger.h"
#include "utils/scenelog.h"
extern so_module so_mod_mono;
extern void nfh2_flush_icache(void *, unsigned);
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
int (*short_tex_w)(void *), (*short_tex_h)(void *); void (*short_mesh)(const uint32_t *, int, int, int, void *, int);      /* so_loader.c */
int sprites_as_before; unsigned sprites_short;
static struct { uint32_t lower, dims, temp, rect, bleed, bleed_uv, winding, uvs, mesh, tex, resize, perfect; } o;
static void (*g_original)(uint8_t *, uint32_t, uint32_t);
static int g_to_check = 400;
#define F(at) (*(float (*)[4]) (self + (at)))
#define P(at) (*(uint32_t **) (self + (at)))
typedef struct { float lower[2], temp[2], rect[4], bleed_uv[2], uv[8]; } result;
static int work_out(const uint8_t *self, float x, float y, result *r) {
    const uint32_t *t = P(o.tex), *uv = P(o.uvs);
    if (self[o.resize] || self[o.perfect] || !uv || uv[3] != 4) return 0;
    double w = 0, h = 0; int is = t && t[2]; if (is) { w = short_tex_w((void *) t); h = short_tex_h((void *) t); if (w < 1 || h < 1) return 0; }
    r->lower[0] = x; r->lower[1] = y;
    r->rect[0] = is ? (float) (x / w) : 0; r->rect[1] = (float) (1.0 - (is ? (float) (y / h) : 0));
    r->temp[0] = is ? (float) (F(o.dims)[0] / w) : 0; r->temp[1] = is ? (float) (F(o.dims)[1] / h) : 0;
    r->bleed_uv[0] = is ? (float) (F(o.bleed)[0] / w) : 0; r->bleed_uv[1] = is ? (float) (F(o.bleed)[1] / h) : 0;
    for (int i = 0; i < 2; i++) {
        r->rect[2 + i] = (float) ((double) (float) ((double) r->rect[i] + r->temp[i]) - r->rect[i]);
        r->rect[i] = (float) ((double) r->rect[i] + r->bleed_uv[i]);
        float most = (float) ((double) r->rect[2 + i] + r->rect[i]);
        r->rect[2 + i] = (float) ((double) (float) (most - r->bleed_uv[i] * 2.0) - r->rect[i]);
    }
    float x0 = r->rect[0], y0 = r->rect[1], x1 = (float) ((double) r->rect[2] + x0), y1 = (float) ((double) r->rect[3] + y0);
    float cw[8] = { x0, y1, x0, y0, x1, y0, x1, y1 };
    if (*(const int *) (self + o.winding) == 1) memcpy(r->uv, cw, sizeof cw); else for (int i = 0; i < 4; i++) { r->uv[i * 2] = cw[6 - i * 2]; r->uv[i * 2 + 1] = cw[7 - i * 2]; }
    return 1;
}
static int near(const float *a, const float *b, int n) { for (int i = 0; i < n; i++) if (!(fabsf(a[i] - b[i]) <= 2e-6f * (1 + fabsf(b[i])))) return 0; return 1; }
static void set_pixel(uint8_t *self, uint32_t xb, uint32_t yb) {
    float x, y; memcpy(&x, &xb, 4); memcpy(&y, &yb, 4); result r;
    if (sprites_as_before || !self || !work_out(self, x, y, &r)) { g_original(self, xb, yb); return; }
    if (g_to_check) {
        g_original(self, xb, yb);
        if (near(r.lower, F(o.lower), 2) && near(r.temp, F(o.temp), 2) && near(r.rect, F(o.rect), 4) && near(r.bleed_uv, F(o.bleed_uv), 2) && near(r.uv, (float *) (P(o.uvs) + 4), 8)) {
            if (!--g_to_check) l_info("sprites: 400 choices of picture the same both ways, the short way is taken");
        } else { sprites_as_before = 1; g_to_check = 1; l_warn("sprites: not the same: rect %d %d %d %d, original %d %d %d %d (millionths); the original stays", (int) (r.rect[0] * 1e6f), (int) (r.rect[1] * 1e6f), (int) (r.rect[2] * 1e6f), (int) (r.rect[3] * 1e6f),
                             (int) (F(o.rect)[0] * 1e6f), (int) (F(o.rect)[1] * 1e6f), (int) (F(o.rect)[2] * 1e6f), (int) (F(o.rect)[3] * 1e6f)); }
        return;
    }
    memcpy(self + o.lower, r.lower, 8); memcpy(self + o.temp, r.temp, 8); memcpy(self + o.rect, r.rect, 16); memcpy(self + o.bleed_uv, r.bleed_uv, 8);
    uint32_t *uv = P(o.uvs); memcpy(uv + 4, r.uv, 32); sprites_short++;
    const uint32_t *mesh = P(o.mesh); if (mesh && mesh[2]) short_mesh(mesh, 3, 0, 2, uv, 4);               /* TexCoord0, Float, 2 values */
}
/* idle.c: the same from outside C#: only when the short way is sure, the original could raise an exception and nobody would catch it there */
int quick_pixel(uint8_t *sprite, float x, float y) {
    result r; if (!g_original || g_to_check || sprites_as_before || !sprite || !((uint32_t *) sprite)[2] || !work_out(sprite, x, y, &r)) return 0;
    uint32_t a, b; memcpy(&a, &x, 4); memcpy(&b, &y, 4); set_pixel(sprite, a, b); return 1;
}
/* Map.HitUnits: every bullet, at every image, asks every unit of the level four questions in C# before looking at how far it is. Distance first, here: nobody near (one unit of
 * margin), the answer is "no" and nothing else happens in the original either; somebody near: the original does it all. The first 300 "nobody" are checked with it. */
static struct { uint32_t *way; int x, y, xr, yr; } hit[3];
static struct { uint32_t x, y, w, h; } u; static void *g_map_vt, *g_units;
unsigned hits_asked, hits_far; int hits_as_before; static int g_hits_check = 300;
__attribute__((used)) int hit_nobody(const uint32_t *regs, int which) {                /* regs: r0-r3, ip, lr, then the arguments on the stack */
#define A(i) (*(const float *) (regs + ((i) < 4 ? (i) : (i) + 2)))
    hits_asked++;
    if (hits_as_before) return 0;
    const uint32_t *list = NULL; M(void (*)(void *, void *, void *), "mono_field_static_get_value")(g_map_vt, g_units, &list);
    if (!list) return 0;
    const uint32_t *items = (const uint32_t *) list[2]; int n = (int) list[3];
    if (!items || n < 0 || (uint32_t) n > items[3]) return 0;
    const float x = A(hit[which].x), y = A(hit[which].y), xr = A(hit[which].xr) + 1.0f, yr = A(hit[which].yr) + 2.0f;
    for (int i = 0; i < n; i++) {
        const uint8_t *o = (const uint8_t *) items[4 + i]; if (!o) continue;
        #define V(at) (*(const float *) (o + (at)))
        if (!(fabsf(V(u.x) - x) - xr >= V(u.w)) && !(fabsf(V(u.y) + V(u.h) * 0.5f + 3.5f - y) - yr >= V(u.h))) return 0;
    }
    hits_far++;
    return g_hits_check ? 2 : 1;
}
__attribute__((used)) void hit_checked(uint32_t answer) {
    if (!g_hits_check) return;
    if (answer & 0xff) { hits_as_before = 1; g_hits_check = 0; l_warn("bullets: the original found somebody; it stays"); return; }
    if (!--g_hits_check) l_info("bullets: 300 times nobody near, the same both ways, the short way is taken");
}
/* 1: "nobody" at once; 2: the original on a copy of the arguments, its answer checked; 0: the original, as if we were not there */
#define HIT(k) __attribute__((naked)) static void hit_##k(void) { __asm__ volatile( \
    "push {r0-r3, ip, lr}\n mov r0, sp\n mov r1, #" #k "\n bl hit_nobody\n cmp r0, #1\n beq 1f\n bhi 2f\n" \
    "pop {r0-r3, ip, lr}\n ldr ip, =hit_way\n ldr ip, [ip, #" #k "*4]\n bx ip\n" \
    "1: pop {r0-r3, ip, lr}\n mov r0, #0\n bx lr\n" \
    "2: add r1, sp, #24\n sub sp, sp, #56\n mov r2, #0\n" \
    "3: ldr r3, [r1, r2]\n str r3, [sp, r2]\n add r2, r2, #4\n cmp r2, #56\n bne 3b\n" \
    "add ip, sp, #56\n ldm ip, {r0-r3}\n ldr ip, =hit_way\n ldr ip, [ip, #" #k "*4]\n blx ip\n" \
    "add sp, sp, #56\n str r0, [sp]\n bl hit_checked\n pop {r0-r3, ip, lr}\n bx lr\n .ltorg\n"); }
uint32_t *hit_way[3];
HIT(0) HIT(1) HIT(2)
static void hits_install(void *img, void *map) {
    extern void *jit_pool_alloc(size_t);
    void *(*cl)(void *, const char *, const char *) = M(void *(*)(void *, const char *, const char *), "mono_class_from_name"), *(*method)(void *, const char *, int) = M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name");
    void *(*fd)(void *, const char *) = M(void *(*)(void *, const char *), "mono_class_get_field_from_name"); uint32_t (*off)(void *) = M(uint32_t (*)(void *), "mono_field_get_offset");
    void *unit = cl(img, "", "Unit"), *base = cl(img, "", "BroforceObject"); if (!map || !unit || !base) return;
    void *f[4] = { fd(base, "x"), fd(base, "y"), fd(unit, "width"), fd(unit, "height") }; g_units = fd(map, "units");
    if (!f[0] || !f[1] || !f[2] || !f[3] || !g_units) { l_warn("bullets: a field is missing"); return; }
    u.x = off(f[0]); u.y = off(f[1]); u.w = off(f[2]); u.h = off(f[3]);
    g_map_vt = M(void *(*)(void *, void *), "mono_class_vtable")(M(void *(*)(void), "mono_domain_get")(), map);
    static const struct { int args, x, y, xr, yr; } k[3] = { { 18, 7, 8, 5, 6 }, { 17, 7, 8, 5, 6 }, { 16, 7, 8, 5, 6 } }; static void (*const to[3])(void) = { hit_0, hit_1, hit_2 };
    uint32_t *way = jit_pool_alloc(4096); if (!way) return;
    for (int i = 0; i < 3; i++) {
        hit[i].x = k[i].x; hit[i].y = k[i].y; hit[i].xr = k[i].xr; hit[i].yr = k[i].yr;
        void *m = method(map, "HitUnits", k[i].args); uint32_t *code = m ? M(uint32_t *(*)(void *), "mono_compile_method")(m) : NULL;
        if (!code || code[0] != 0xe1a0c00du || (code[1] >> 16) != 0xe92du) { l_warn("bullets: HitUnits %d: unexpected code", k[i].args); continue; }
        uint32_t *w = way + i * 4; w[0] = code[0]; w[1] = code[1]; w[2] = 0xe51ff004u; w[3] = (uint32_t) (uintptr_t) (code + 2); nfh2_flush_icache(w, 16);
        hit_way[i] = w; code[0] = 0xe51ff004u; code[1] = (uint32_t) (uintptr_t) to[i]; nfh2_flush_icache(code, 8);
        l_info("bullets: HitUnits %d in place", k[i].args);
    }
}
/* The game speaks to itself through its network layer, alone too: every shot, blow, block, enemy that appears is a message. RPCController.CreateReplayRPC then makes a second
 * one, eleven texts and a copy of the arguments, for a record of the level; the function that receives it, PlayedLevelSaver.AddRcpObject, is empty in the finished game. Nothing
 * else comes of it: left out. RPCSecurity.IsAllowed looks through the attributes of the function each time; for the same class and name the answer is always the same: kept.
 * File ux0:data/broforce/reseau.txt: as in the original. */
static struct { const void *type; uint32_t hash, len; uint16_t name[40]; uint8_t yes; } g_ok[1024]; static uint32_t (*g_allowed)(const uint32_t *, const uint32_t *); static int g_ok_check = 200; static unsigned g_ok_n;
unsigned messages_known; __attribute__((used)) unsigned messages_all;
__attribute__((naked)) static void no_replay(void) { __asm__ volatile("ldr r0, 1f\n ldr r1, [r0]\n add r1, r1, #1\n str r1, [r0]\n bx lr\n 1: .word messages_all\n"); }
static uint32_t allowed(const uint32_t *type, const uint32_t *name) {
    if (!type || !name) return 0;                        /* the original throws, the message is dropped as well */
    uint32_t n = name[2], h = 2166136261u; const uint16_t *c = (const uint16_t *) (name + 3); const void *t = (const void *) (uintptr_t) type[2];
    if (n > 40) return g_allowed(type, name);
    for (uint32_t i = 0; i < n; i++) h = (h ^ c[i]) * 16777619u;
    h = (h ^ ((uint32_t) (uintptr_t) t >> 3)) * 16777619u; uint32_t k = (h ^ h >> 15) % 1024;
    for (int i = 0; i < 1024 && g_ok[k].type; i++, k = (k + 1) % 1024) if (g_ok[k].type == t && g_ok[k].hash == h && g_ok[k].len == n && !memcmp(g_ok[k].name, c, n * 2)) {
        messages_known++;
        if (g_ok_check > 0) {
            uint32_t r = g_allowed(type, name) & 0xff;
            if (!r != !g_ok[k].yes) { g_ok_check = -1; l_warn("messages: not the same answer; the original stays"); return r; }
            if (!--g_ok_check) l_info("messages: 200 answers the same both ways, the short way is taken");
            return r;
        }
        return g_ok_check < 0 ? g_allowed(type, name) : g_ok[k].yes;
    }
    uint32_t r = g_allowed(type, name) & 0xff;
    if (g_ok_n < 900 && !g_ok[k].type) { g_ok[k].hash = h; g_ok[k].len = n; memcpy(g_ok[k].name, c, n * 2); g_ok[k].yes = r != 0; g_ok[k].type = t; g_ok_n++; }
    return r;
}
static void messages_install(void *img) {
    extern void *jit_pool_alloc(size_t);
    void *(*cl)(void *, const char *, const char *) = M(void *(*)(void *, const char *, const char *), "mono_class_from_name"), *(*method)(void *, const char *, int) = M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name"); uint32_t *(*comp)(void *) = M(uint32_t *(*)(void *), "mono_compile_method");
    FILE *f = fopen(DATA_PATH "reseau.txt", "r"); if (f) { fclose(f); return; }
    void *rc = cl(img, "", "RPCController"), *rs = cl(img, "Networking", "RPCSecurity"), *sv = cl(img, "World", "PlayedLevelSaver"); if (!rc || !rs || !sv) { l_warn("messages: a class is missing"); return; }
    /* the receiver must really be empty: its code in the file of the game is one "ret" (or nop, ret) */
    void *add = method(sv, "AddRcpObject", 1), *head = add ? M(void *(*)(void *), "mono_method_get_header")(add) : NULL; uint32_t size = 0, stack = 0; const uint8_t *il = head ? M(const uint8_t *(*)(void *, uint32_t *, uint32_t *), "mono_method_header_get_code")(head, &size, &stack) : NULL;
    if (!il || !((size == 1 && il[0] == 0x2a) || (size == 2 && il[0] == 0 && il[1] == 0x2a))) l_warn("messages: the record is not empty (%u); it stays", (unsigned) size);
    else for (int i = 0; i < 2; i++) {
        void *m = method(rc, i ? "CreateReplayRPC2" : "CreateReplayRPC", 9); uint32_t *code = m ? comp(m) : NULL;
        if (!code || code[0] != 0xe1a0c00du || (code[1] >> 16) != 0xe92du) { l_warn("messages: record %d: unexpected code", i); continue; }
        code[0] = 0xe51ff004u; code[1] = (uint32_t) (uintptr_t) &no_replay; nfh2_flush_icache(code, 8); l_info("messages: record %d left out", i);
    }
    void *m = method(rs, "IsAllowed", 2); uint32_t *code = m ? comp(m) : NULL, *way = code ? jit_pool_alloc(4096) : NULL;
    if (!way || code[0] != 0xe1a0c00du || (code[1] >> 16) != 0xe92du) { l_warn("messages: IsAllowed: unexpected code"); return; }
    way[0] = code[0]; way[1] = code[1]; way[2] = 0xe51ff004u; way[3] = (uint32_t) (uintptr_t) (code + 2); nfh2_flush_icache(way, 16); g_allowed = (uint32_t (*)(const uint32_t *, const uint32_t *)) way;
    code[0] = 0xe51ff004u; code[1] = (uint32_t) (uintptr_t) &allowed; nfh2_flush_icache(code, 8); l_info("messages: IsAllowed in place");
}
/* Map.RunDeactivationOffscreen switches off the blocks far from the screen. An enemy that jumps, falls or dies far away makes the area larger for one image, and it shrinks again at
 * the next one: hundreds of blocks switched on, then off, 25 to 30 ms each time in the emulator, some 100 ms on the console; and at the start of a level, 0.2 to 0.45 s at
 * every image while the helicopter arrives. Here the area grows at once, as in the original, but waits for 240 images without need before it shrinks, one column or
 * one row in two images. The original does the work: only the area it is asked for changes. File blocs.txt: as in the original. */
static struct { int32_t *act[4]; float *unit[4], *view[4]; void (*way)(void); int wait[4]; unsigned pace; } g_area; unsigned area_held, area_grown, area_shrunk;
static void area(void) {
    static const float margin[4] = { -256, 256, -160, 160 }; int want[4], step = -1; const int units = *g_area.unit[0] < 100000.0f; g_area.pace++;
    for (int i = 0; i < 4; i++) {
        float v = *g_area.view[i] + margin[i], w = *g_area.unit[i]; int up = i & 1;
        if (units && (up ? w > v : w < v)) v = w;
        if (!(v > -30000.0f && v < 30000.0f)) { g_area.way(); return; }           /* the camera is not in place yet */
        int d = (int) ((v + 8.0f) * 0.0625f), now = *g_area.act[i]; if (d < 0) d = 0;
        if (up ? d >= now : d <= now) { want[i] = d; g_area.wait[i] = 240; continue; }
        want[i] = now; area_held++;
        if (g_area.wait[i] > 0) g_area.wait[i]--; else if (step < 0 && (g_area.pace & 1)) { step = i; want[i] = now + (up ? -1 : 1); area_shrunk++; }
    }
    /* past the edge of the map the original brings the larger numbers back: the same area as now is then asked for again, and nothing is done */
    int before[4]; for (int i = 0; i < 4; i++) { *g_area.unit[i] = (float) want[i] * 16.0f; before[i] = *g_area.act[i]; }
    g_area.way();
    for (int i = 0; i < 4; i++) if (i & 1 ? *g_area.act[i] > before[i] : *g_area.act[i] < before[i]) area_grown++;
}
static void area_install(void *img, void *map) {
    extern void *jit_pool_alloc(size_t); FILE *f = fopen(DATA_PATH "blocs.txt", "r"); if (f) { fclose(f); return; }
    static const char *const act[4] = { "minCollumnActive", "maxCollumnActive", "minRowActive", "maxRowActive" }, *const unit[4] = { "minUnitX", "maxUnitX", "minUnitY", "maxUnitY" }, *const view[4] = { "minX", "maxX", "minY", "maxY" };
    void *cam = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(img, "", "SortOfFollow"), *dom = M(void *(*)(void), "mono_domain_get")(); if (!map || !cam) return;
    char *base[2]; for (int i = 0; i < 2; i++) { void *vt = M(void *(*)(void *, void *), "mono_class_vtable")(dom, i ? cam : map); if (!vt) return; M(void (*)(void *), "mono_runtime_class_init")(vt); base[i] = M(char *(*)(void *), "mono_vtable_get_static_field_data")(vt); if (!base[i]) return; }
    for (int i = 0; i < 12; i++) {
        const char *n = i < 4 ? act[i] : i < 8 ? unit[i - 4] : view[i - 8]; void *fd = M(void *(*)(void *, const char *), "mono_class_get_field_from_name")(i < 8 ? map : cam, n);
        if (!fd || !(M(uint32_t (*)(void *), "mono_field_get_flags")(fd) & 0x10)) { l_warn("blocks: no static field %s", n); return; }
        void *at = base[i >= 8] + M(uint32_t (*)(void *), "mono_field_get_offset")(fd);
        if (i < 4) g_area.act[i] = at; else if (i < 8) g_area.unit[i - 4] = at; else g_area.view[i - 8] = at;
    }
    void *m = M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name")(map, "RunDeactivationOffscreen", 0); uint32_t *code = m ? M(uint32_t *(*)(void *), "mono_compile_method")(m) : NULL, *way = code ? jit_pool_alloc(4096) : NULL;
    if (!way || code[0] != 0xe1a0c00du || (code[1] >> 16) != 0xe92du) { l_warn("blocks: RunDeactivationOffscreen: unexpected code"); return; }
    way[0] = code[0]; way[1] = code[1]; way[2] = 0xe51ff004u; way[3] = (uint32_t) (uintptr_t) (code + 2); nfh2_flush_icache(way, 16); g_area.way = (void (*)(void)) way;
    code[0] = 0xe51ff004u; code[1] = (uint32_t) (uintptr_t) &area; nfh2_flush_icache(code, 8); l_info("blocks: those far from the screen are switched off little by little");
}
void shortcuts_frame(void) {
    static int done; if (done || strcmp(scene_name, "MainMenu")) return;
    void *(*cl)(void *, const char *, const char *) = M(void *(*)(void *, const char *, const char *), "mono_class_from_name"), *(*method)(void *, const char *, int) = M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name");
    void *img = M(void *(*)(const char *), "mono_image_loaded")("Assembly-CSharp"), *k = img ? cl(img, "", "SpriteSM") : NULL; if (!k) return;
    done = 1;
    FILE *f = fopen(DATA_PATH "scripts.txt", "r"); if (f) { fclose(f); return; }
    hits_install(img, cl(img, "", "Map")); messages_install(img); area_install(img, cl(img, "", "Map"));
    static const struct { const char *n; uint32_t *at; } want[] = { { "lowerLeftPixel", &o.lower }, { "pixelDimensions", &o.dims }, { "tempUV", &o.temp }, { "uvRect", &o.rect }, { "bleedCompensation", &o.bleed }, { "bleedCompensationUV", &o.bleed_uv },
        { "winding", &o.winding }, { "uvs", &o.uvs }, { "mesh", &o.mesh }, { "texture", &o.tex }, { "autoResize", &o.resize }, { "pixelPerfect", &o.perfect } };
    for (unsigned i = 0; i < sizeof want / sizeof *want; i++) {
        void *fd = M(void *(*)(void *, const char *), "mono_class_get_field_from_name")(k, want[i].n); if (!fd) { l_warn("sprites: no field %s", want[i].n); return; }
        *want[i].at = M(uint32_t (*)(void *), "mono_field_get_offset")(fd); if (*want[i].at < 8 || *want[i].at > 2000) return;
    }
    void *m = method(k, "SetLowerLeftPixel", 2); uint32_t *code = m ? M(uint32_t *(*)(void *), "mono_compile_method")(m) : NULL;
    if (!code || !short_tex_w || !short_tex_h || !short_mesh) { l_warn("sprites: something is missing"); return; }
    if (code[0] != 0xe1a0c00du || (code[1] >> 16) != 0xe92du) { l_warn("sprites: unexpected code %08x %08x", (unsigned) code[0], (unsigned) code[1]); return; }
    extern void *jit_pool_alloc(size_t); uint32_t *way = jit_pool_alloc(4096); if (!way) return;
    way[0] = code[0]; way[1] = code[1]; way[2] = 0xe51ff004u; way[3] = (uint32_t) (uintptr_t) (code + 2); nfh2_flush_icache(way, 16);
    g_original = (void (*)(uint8_t *, uint32_t, uint32_t)) way;
    code[0] = 0xe51ff004u; code[1] = (uint32_t) (uintptr_t) &set_pixel; nfh2_flush_icache(code, 8);
    l_info("sprites: SetLowerLeftPixel in place");
}
