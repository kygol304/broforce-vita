/* What the player sees while Unity starts: nothing is drawn by the game for fifteen seconds on the console, more the first time. A small thread draws
 * into a picture of its own; vitaGL's (black) pictures stay hidden until the game's first scene.
 * The picture (chargement.bin, made by scripts/onglet.py) is the one the console itself shows while the program starts: nothing seems to change until the bar appears.
 * The bar follows real steps (loading_step); inside a step it slows down towards the next mark, so that it never stops and never goes back. */
#include "utils/loading.h"
#include <psp2/display.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/clib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <vitaGL.h>
#include "utils/logger.h"
#include "../../lib/vitagl/source/utils/font_utils.h"
#define W 960
#define H 544
extern volatile int vgl_hold_display;
void *vgl_memalign(size_t alignment, size_t size, vglMemType type);
void vgl_free(void *ptr);
static uint32_t *g_fb;
static volatile int g_run, g_step;
static SceUID g_th = -1;

static struct { char magic[4]; uint16_t w, h, labels, lw, lh, dw, dh, zero; } g_head;
static uint32_t g_pal[256];
static uint8_t *g_pic, *g_label, *g_digit;                       /* the picture, 256 colours; then the texts, as opacities */
static int read_picture(void) {
    FILE *f = fopen("app0:chargement.bin", "rb");
    if (!f) return 0;
    size_t n = 0;
    if (fread(&g_head, sizeof g_head, 1, f) == 1 && !memcmp(g_head.magic, "BCH1", 4) && g_head.w == W && g_head.h == H && g_head.labels == 6 && g_head.lw <= 700 && g_head.lh <= 32 && g_head.dw <= 32 && g_head.dh <= 32
        && fread(g_pal, sizeof g_pal, 1, f) == 1) {
        size_t a = W * H, b = (size_t) g_head.labels * g_head.lw * g_head.lh, c = (size_t) 12 * g_head.dw * g_head.dh;
        n = a + b + c; g_pic = malloc(n); g_label = g_pic + a; g_digit = g_label + b;
        if (g_pic && fread(g_pic, 1, n, f) != n) { free(g_pic); g_pic = NULL; }
    }
    fclose(f);
    return g_pic != NULL;
}
static inline uint32_t mix(uint32_t a, uint32_t b, unsigned k) {  /* k: 0 to 256 */
    uint32_t rb = ((a & 0xFF00FF) * (256 - k) + (b & 0xFF00FF) * k) >> 8, g = ((a & 0xFF00) * (256 - k) + (b & 0xFF00) * k) >> 8;
    return 0xFF000000u | (rb & 0xFF00FF) | (g & 0xFF00);
}
static inline uint32_t under(int x, int y) { return g_pal[g_pic[y * W + x]]; }
static void stamp(const uint8_t *m, int mw, int w, int h, int x, int y, uint32_t col) {      /* a text over the picture, with its shadow */
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        uint32_t p = under(x + i, y + j);
        unsigned s = i > 1 && j > 1 ? m[(j - 2) * mw + i - 2] : 0, t = m[j * mw + i];
        if (s) p = mix(p, 0xFF000000u, s * 200 >> 8);
        if (t) p = mix(p, col, t + 1);
        g_fb[(y + j) * W + x + i] = p;
    }
}
/* Sparks that rise in front of the picture, as in the flames behind the characters. */
#define SPARKS 26
static struct { float x, y, vx, vy, age, life; int size, ox, oy; } g_s[SPARKS];
static uint32_t g_seed = 0x2545F491u;
static float rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return (float) (g_seed >> 8) / 16777216.0f; }
#define FLOOR 470                                                 /* the texts and the bar are below */
static void sparks(float dt) {
    for (int k = 0; k < SPARKS; k++) if (g_s[k].size)
        for (int j = 0; j < g_s[k].size; j++) for (int i = 0; i < g_s[k].size; i++) g_fb[(g_s[k].oy + j) * W + g_s[k].ox + i] = under(g_s[k].ox + i, g_s[k].oy + j);
    for (int k = 0; k < SPARKS; k++) {
        g_s[k].age += dt;
        if (!g_s[k].size || g_s[k].age >= g_s[k].life) {
            g_s[k].x = rnd() * (W - 8); g_s[k].y = 150 + rnd() * (FLOOR - 160); g_s[k].vx = rnd() * 40 - 20; g_s[k].vy = -30 - rnd() * 70;
            g_s[k].life = 1.2f + rnd() * 2.2f; g_s[k].age = g_s[k].size ? 0 : rnd() * g_s[k].life; g_s[k].size = 2 + (int) (rnd() * 2.99f);
        }
        g_s[k].x += (g_s[k].vx + 22 * sinf(g_s[k].age * 3 + k)) * dt; g_s[k].y += g_s[k].vy * dt;
        int z = g_s[k].size, x = (int) g_s[k].x, y = (int) g_s[k].y;
        if (x < 0) x = 0;
        if (x > W - z) x = W - z;
        if (y < 0) y = 0;
        if (y > FLOOR - z) y = FLOOR - z;
        g_s[k].ox = x; g_s[k].oy = y;
        float l = g_s[k].age / g_s[k].life; unsigned a = (unsigned) (256 * (l < 0.2f ? l * 5 : (1 - l) * 1.25f)); if (a > 256) a = 256;
        for (int j = 0; j < z; j++) for (int i = 0; i < z; i++) g_fb[(y + j) * W + x + i] = mix(under(x + i, y + j), l < 0.5f ? 0xFF7FE8FFu : 0xFF2A8CFFu, a);
    }
}
#define BX 60
#define BY 508
#define BW (W - 2 * BX)
#define BH 12
static void bar(float done, float t) {
    int full = (int) (done * (BW - 4)), shine = (int) (fmodf(t * 0.55f, 1.35f) * (BW + 160)) - 160;
    for (int j = 0; j < BH; j++) for (int i = 0; i < BW; i++) {
        int s = (BH - 1 - j) / 2, x = i - s;                       /* slanted ends, as the letters */
        uint32_t p;
        if (x < 0 || x >= BW - BH / 2) continue;
        if (j == 0 || j == BH - 1 || x == 0 || x == BW - BH / 2 - 1) p = 0xFFB8D8F0u;
        else if (x < 2 || j == 1 || j == BH - 2) p = 0xFF100808u;
        else if (x - 2 < full) {
            p = mix(0xFF1A2ADCu, 0xFF38C4FFu, (unsigned) ((x - 2) * 256 / BW));       /* red, then yellow */
            p = mix(p, 0xFFFFFFFFu, j < 5 ? 60 : 0);
            int d = x - shine; if (d > 0 && d < 110) p = mix(p, 0xFFFFFFFFu, (unsigned) (d < 90 ? d * 150 / 90 : (110 - d) * 150 / 20));
        } else p = 0xFF241818u;
        g_fb[(BY + j) * W + BX + i] = p;
    }
}
/* without the picture: the elapsed time, in plain letters */
static void text(int y, int z, uint32_t col, const char *s) {
    int x = (W - (int) strlen(s) * FONT_WIDTH * z) / 2;
    for (; *s; s++, x += FONT_WIDTH * z)
        for (int j = 0; j < FONT_HEIGHT * z; j++) {
            unsigned b = font[(unsigned char) *s * FONT_HEIGHT + j / z];
            for (int i = 0; i < FONT_WIDTH * z; i++) if (x + i >= 0 && x + i < W) g_fb[(y + j) * W + x + i] = b & (0x80 >> (i / z)) ? col : 0xFF000000;
        }
}
void loading_step(int step) { if (step > g_step) g_step = step; }
static int run(SceSize n, void *a) {
    (void) n; (void) a;
    /* where each step ends on the bar, and how long it lasts on the console, in seconds */
    static const struct { float to, s; } k[5] = { { 0.10f, 1.0f }, { 0.48f, 7.0f }, { 0.78f, 5.0f }, { 0.94f, 2.5f }, { 1.0f, 0.03f } };
    SceDisplayFrameBuf fb; memset(&fb, 0, sizeof(fb));
    fb.size = sizeof(fb); fb.base = g_fb; fb.pitch = W; fb.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8; fb.width = W; fb.height = H;
    if (!g_pic) text(150, 6, 0xFF2060FF, "BROFORCE");
    uint64_t last = sceKernelGetProcessTimeWide(), begin = last; float done = 0, from = 0, since = 0; int step = 0, label = -1, percent = -1;
    while (g_run) {
        uint64_t now = sceKernelGetProcessTimeWide(); float dt = (float) (now - last) / 1e6f, t = (float) (now - begin) / 1e6f; last = now;
        if (dt > 0.2f) dt = 0.2f;
        if (!g_pic) {
            char s[48]; sceClibSnprintf(s, sizeof s, "Loading: %3u s", (unsigned) (now / 1000000)); text(260, 3, 0xFFFFFFFF, s);
        } else {
            int want = g_step > 4 ? 4 : g_step;
            if (want != step) { step = want; from = done; since = 0; }
            since += dt;
            float r = since / k[step].s, aim = from + (k[step].to - from) * (r < 0.8f ? r : 1 - 0.2f * expf(-(r - 0.8f) * 1.2f));       /* steady, then slower and slower */
            if (step == 4) aim = from + (1 - from) * (r > 1 ? 1 : r);
            if (aim > done) done = aim;
            int l = t > 25 && step < 4 ? 5 : step, pc = (int) (done * 100 + 0.5f);
            if (l != label) { label = l; stamp(g_label + label * g_head.lw * g_head.lh, g_head.lw, g_head.lw, g_head.lh, BX, BY - g_head.lh - 4, 0xFFFFFFFFu); }
            if (pc != percent) {
                percent = pc; int x = W - BX - 5 * g_head.dw, d[3] = { pc / 100, pc / 10 % 10, pc % 10 };
                static uint8_t blank[32 * 32];
                for (int i = 0; i < 3; i++, x += g_head.dw) stamp((i == 0 && !d[0]) || (i == 1 && pc < 10) ? blank : g_digit + d[i] * g_head.dw * g_head.dh, g_head.dw, g_head.dw, g_head.dh, x, BY - g_head.dh - 4, 0xFF48CCFFu);
                stamp(g_digit + 10 * g_head.dw * g_head.dh, 2 * g_head.dw, 2 * g_head.dw, g_head.dh, x, BY - g_head.dh - 4, 0xFF48CCFFu);
            }
            sparks(dt); bar(done, t);
        }
        sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
        sceKernelDelayThread(g_pic ? 33000 : 250000);
    }
    return 0;
}
void loading_start(void) {
    g_fb = vgl_memalign(256 * 1024, W * H * 4, VGL_MEM_VRAM);   /* the screen cannot show the ordinary heap */
    if (!g_fb) { l_warn("loading screen: no memory"); return; }
    if (!read_picture()) l_warn("loading screen: no picture");
    for (int i = 0; i < W * H; i++) g_fb[i] = g_pic ? g_pal[g_pic[i]] : 0xFF000000;
    g_run = 1;
    g_th = sceKernelCreateThread("bro_loading", run, 0x40, 0x4000, 0, 0, NULL);
    if (g_th < 0 || sceKernelStartThread(g_th, 0, NULL) < 0) { g_run = 0; vgl_free(g_fb); g_fb = NULL; free(g_pic); g_pic = NULL; return; }
    vgl_hold_display = 1;
}
/* Main thread. The picture is freed a few frames later: the screen may still show it. */
void loading_frame(int game_visible) {
    static int after;
    if (!g_fb) return;
    if (g_run && game_visible) {
        if (g_pic) { loading_step(4); sceKernelDelayThread(50000); }        /* one image with the bar full */
        g_run = 0;
        sceKernelWaitThreadEnd(g_th, NULL, NULL); sceKernelDeleteThread(g_th);
        vgl_hold_display = 0;
        free(g_pic); g_pic = NULL;
        l_info("loading screen: done after %u s", (unsigned) (sceKernelGetProcessTimeWide() / 1000000));
    } else if (!g_run && ++after == 10) { extern void gl_own(void), gl_give(void); gl_own(); glFinish(); vgl_free(g_fb); g_fb = NULL; gl_give(); }
}
