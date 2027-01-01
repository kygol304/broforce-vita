/*
 * Broforce — PS Vita loader. Pads as Android game controllers.
 * PS TV: ports 1-4, one player each. PS Vita: the built-in controls (port 0).
 * The "Ext2" call reports the Vita's L/R as L1/R1, and a DS3/DS4's L2/R2/L3/R3.
 */
#include "input.h"
#include "config.h"
#include "utils/scenelog.h"
#include "utils/logger.h"

#include <stdio.h>
#include <string.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/sysmem.h>

static jobj *g_player;
static int g_tv;
typedef jboolean (*fn_inject)(JNIEnv *, jobject, jobject);
static fn_inject g_inject;
static struct { uint32_t buttons; float axes[JAVA_PAD_AXES]; } g_pad[4];

static const struct { uint32_t vita; int android; } g_keys[] = {
    { SCE_CTRL_CROSS, 96 }, { SCE_CTRL_CIRCLE, 97 }, { SCE_CTRL_SQUARE, 99 }, { SCE_CTRL_TRIANGLE, 100 },
    { SCE_CTRL_L1, 102 }, { SCE_CTRL_R1, 103 }, { SCE_CTRL_L3, 106 }, { SCE_CTRL_R3, 107 },
    { SCE_CTRL_START, 108 }, { SCE_CTRL_SELECT, 109 },
};

unsigned input_changed;                                         /* the image of the last button or stick event, read by idle.c */
static void inject(jobj *e) {
    { extern volatile unsigned pthr_frames; input_changed = pthr_frames; }
    if (g_inject) g_inject(JENV, g_player, e);
    junref(e);
}

void input_init(jobj *player) {
    g_player = player;
    g_inject = (fn_inject) java_native_unity("nativeInjectEvent");
    if (!g_inject) l_error("input: nativeInjectEvent not registered");
    g_tv = sceKernelGetModel() == 0x20000; /* PS TV */
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    sceCtrlSetSamplingModeExt(SCE_CTRL_MODE_ANALOG_WIDE);
    java_pad_mask = 1;
    l_info("input: %s", g_tv ? "PS TV, ports 1-4" : "PS Vita, port 0");
}

static float stick(unsigned char v) {
    float f = (v - 127.5f) / 127.5f;
    return f > -0.2f && f < 0.2f ? 0.0f : f;
}

#ifdef BRO_AUTOPAD
static void l_info_once(unsigned f, uint32_t b) { static unsigned p; if (f / 60 != p) { p = f / 60; l_info("autopad: frame %u button %x", f, (unsigned) b); } }
#endif
static int read_pad(int i, SceCtrlData *c) {
    memset(c, 0, sizeof(*c));
    c->lx = c->ly = c->rx = c->ry = 128;
#ifdef BRO_AUTOPAD
    /* Emulator test: no one holds the pad. Cross and Start in turn, then run right, jump and shoot. */
    extern volatile unsigned pthr_frames;
    unsigned f = pthr_frames, t = f % 60;
    if (i || f < 400) return i == 0;
    if (t < 5) { c->buttons = !strcmp(scene_name, "newJoin") ? SCE_CTRL_SQUARE : (f / 60) % 4 == 3 && (!strcmp(scene_name, "MainMenu") || strstr(scene_name, "Intro")) ? SCE_CTRL_START : SCE_CTRL_CROSS; l_info_once(f, c->buttons); }
    if (!strcmp(scene_name, "WorldMap3D")) { if (t >= 10 && t < 40) { static const uint8_t d[4][2] = {{255,128},{128,0},{0,128},{128,255}}; c->lx = d[(f / 120) % 4][0]; c->ly = d[(f / 120) % 4][1]; } }
#ifdef BRO_TIR
    if (!strcmp(scene_name, "Test Evan2")) {        /* 50 images of walking, 100 standing still, 150 shooting; the first 50 of these not counted */
        extern volatile int test_phase; static unsigned from, last; if (!from || f > last + 60) from = f; last = f;
        unsigned n = (f - from) % 300; c->buttons = 0;
        test_phase = n < 50 || (n >= 150 && n < 200) ? 0 : n < 150 ? 1 : 2;
        if (n < 50) { c->lx = 255; if (n % 25 < 14) c->buttons |= SCE_CTRL_CROSS; }
#ifdef BRO_GRENADE
        { static unsigned done; if (n >= 150 && n % 12 == 0 && f != done) { extern void scenelog_grenade(int); done = f; scenelog_grenade((int) (n / 12)); } }
#else
        if (n >= 150) c->buttons |= SCE_CTRL_SQUARE;
#endif
    } else
#else
    else
#endif
    if (!strcmp(scene_name, "Test Evan2")) {   /* in a level: varied, repeatable moves, mostly to the right */
        uint32_t r = (f / 30 + 1) * 2654435761u; r ^= r >> 15; unsigned a = r % 100, b = f % 30;
        c->buttons = 0; c->lx = a < 80 ? 255 : a < 92 ? 0 : 128; if (a >= 92) c->ly = a & 1 ? 0 : 255;
        if ((r >> 8) % 100 < 65 && b < 18) c->buttons |= SCE_CTRL_CROSS;
        if ((r >> 16) % 100 < 60) c->buttons |= SCE_CTRL_SQUARE;
        else if (b > 10 && b < 16) c->buttons |= (r >> 24) & 3 ? SCE_CTRL_CIRCLE : SCE_CTRL_TRIANGLE;
#ifdef BRO_RESTART
        { static unsigned from, last, times; if (!from || f > last + 30) { from = f; times++; } last = f; unsigned n = f - from; c->lx = 128 + (n % 400 < 200 ? 127 : -128);
          if (n >= BRO_RESTART - 5) { if (times <= 2 && n < BRO_RESTART + 200) { c->lx = c->ly = 128; c->buttons = n < BRO_RESTART ? SCE_CTRL_START : 0; } } }      /* pause, then restart from there (main.c), twice */
#endif
#ifdef BRO_VERIF
        if (f % 900 >= 600 && f % 900 < 706) { c->lx = c->ly = 128; c->buttons = f % 900 < 605 || f % 900 >= 700 ? SCE_CTRL_START : 0; }      /* the pause menu, 95 images */
#endif
    }
    return 1;
#elif defined(NFH2_VITA3K)
    return i == 0 && sceCtrlPeekBufferPositive2(0, c, 1) >= 0;
#else
    if (!g_tv) return i == 0 && sceCtrlPeekBufferPositiveExt2(0, c, 1) >= 0;
    if (sceCtrlPeekBufferPositiveExt2(i + 1, c, 1) >= 0) return 1;
    return i == 0 && sceCtrlPeekBufferPositiveExt2(0, c, 1) >= 0;
#endif
}

void input_poll(void) {
    static unsigned frame;
    static int present = 1;
    if (g_tv && frame++ % 60 == 0) {
        SceCtrlPortInfo info;
        memset(&info, 0, sizeof(info));
        if (sceCtrlGetControllerPortInfo(&info) >= 0) {
            present = 1;
            for (int i = 1; i < 4; i++) if (info.port[i + 1] != SCE_CTRL_TYPE_UNPAIRED) present |= 1 << i;
        }
        java_pad_mask = present;
    }
    for (int i = 0; i < 4; i++) {
        if (!(present & (1 << i))) continue;
        SceCtrlData c;
        if (!read_pad(i, &c)) continue;
        uint32_t diff = c.buttons ^ g_pad[i].buttons;
        for (unsigned k = 0; k < sizeof(g_keys) / sizeof(g_keys[0]); k++)
            if (diff & g_keys[k].vita) inject(java_pad_key(i, (c.buttons & g_keys[k].vita) != 0, g_keys[k].android));
        g_pad[i].buttons = c.buttons;
        float v[JAVA_PAD_AXES] = {
            stick(c.lx), stick(c.ly), stick(c.rx), stick(c.ry),
            (c.buttons & SCE_CTRL_L2) ? 1.0f : 0.0f, (c.buttons & SCE_CTRL_R2) ? 1.0f : 0.0f,
            (float) (((c.buttons & SCE_CTRL_RIGHT) != 0) - ((c.buttons & SCE_CTRL_LEFT) != 0)),
            (float) (((c.buttons & SCE_CTRL_DOWN) != 0) - ((c.buttons & SCE_CTRL_UP) != 0)),
        };
        /* In a level the game only asks whether a direction is held: a stick that trembles must not make the input library work everything out again at each image. */
        if (!strncmp(scene_name, "Test", 4)) for (int k = 0; k < 4; k++) {
            float d = v[k] - g_pad[i].axes[k];
            v[k] = v[k] != 0 && d > -0.08f && d < 0.08f ? g_pad[i].axes[k] : (float) (int) (v[k] * 8 + (v[k] < 0 ? -0.5f : 0.5f)) / 8;
        }
        if (memcmp(v, g_pad[i].axes, sizeof(v))) {
            memcpy(g_pad[i].axes, v, sizeof(v));
            inject(java_pad_axes(i, v));
        }
    }
}

unsigned input_buttons(void) { return g_pad[0].buttons | g_pad[1].buttons | g_pad[2].buttons | g_pad[3].buttons; }

void input_draw_pointer(void) { }
