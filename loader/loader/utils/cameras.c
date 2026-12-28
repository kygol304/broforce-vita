/* cameras.c -- fewer cameras in the levels.
 * The game draws a level with eleven or twelve cameras that all look at the same place, each one costing the processor 2 to 3 ms per image
 * on the console (visibility test, sorting, set-up). Ground, background, foliage and sky are drawn one after the other without
 * clearing anything in between, sorted by depth: one camera can do it, and clear the screen as BaseCamera did, which draws nothing. The heat and shock wave distortion
 * (one more camera and two passes over the whole screen) is left out the way the game does it itself for its lowest setting; "Main
 * Camera" then has nothing left to draw: only its scripts are needed.
 * File ux0:data/broforce/cameras.txt: as in the original. */
#include <so_util/so_util.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "utils/logger.h"
#include "utils/scenelog.h"
extern so_module so_mod_mono;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
typedef void *(*p1)(const void *); typedef void *(*p2)(void *, const char *); typedef void *(*p3)(void *, const char *, const char *); typedef void *(*pm)(void *, const char *, int);
typedef void *(*pi)(void *, void *, void **, void **);

static void *call(void *k, const char *name, void *o, void *arg) {
    void *m = M(pm, "mono_class_get_method_from_name")(k, name, arg ? 1 : 0), *exc = NULL, *a[1] = { arg };
    void *r = m ? M(pi, "mono_runtime_invoke")(m, o, arg ? a : NULL, &exc) : NULL;
    if (!m || exc) l_warn("cameras: %s %s", name, m ? "raised an exception" : "missing");
    return exc ? NULL : r;
}
uint32_t cameras_mask = 0xea5db701u;                           /* what the merged camera shows; known to so_loader.c */
static void *g_seen, *g_fld, *g_vt;
/* Camera.main only knows cameras that are on; many scripts use it to find the player's view: answer with the one switched off here. */
void *cameras_main(void) {
    if (!g_seen) return NULL;
    void *c = NULL, *m = NULL;
    M(void (*)(void *, void *, void *), "mono_field_static_get_value")(g_vt, g_fld, &c);
    if (c != g_seen) return NULL;
    void *f = M(p2, "mono_class_get_field_from_name")(M(p1, "mono_object_get_class")(c), "mainCamera");
    if (f) M(void (*)(void *, void *, void *), "mono_field_get_value")(c, f, &m);
    return m && ((uint32_t *) m)[2] ? m : NULL;
}
/* Two more cameras draw one kind of object each, most often absent: the oil and water surfaces, with four blurs over the picture, and some effects.
 * On only while there is something for them, and three more images to clear what they had drawn. */
static int g_all;                                             /* effects and signs in the main camera too */
static void spare_cameras(void *c, void *ctl, int start) {
    extern volatile uint32_t layers_present;
    static const struct { const char *field; uint32_t layer; } k[2] = { { "waterCamera", 1u << 4 }, { "effectsamera", 1u << 28 } };      /* the second one only when it could not be merged */
    static int on[2], idle[2], ready;
    if (start) { for (int i = 0; i < 2; i++) on[i] = 1, idle[i] = -30; ready = 1; return; }       /* the scripts of a new level set them up first */
    uint32_t seen = __sync_lock_test_and_set(&layers_present, 0);
    if (!ready || !(seen & 1)) return;
    for (int i = 0; i < (g_all ? 1 : 2); i++) {
        int want = seen & k[i].layer ? (idle[i] = idle[i] < 0 ? idle[i] : 0, 1) : ++idle[i] < 3;
        if (want == on[i]) continue;
        void *f = M(p2, "mono_class_get_field_from_name")(ctl, k[i].field), *o = NULL;
        if (f) M(void (*)(void *, void *, void *), "mono_field_get_value")(c, f, &o);
        if (!o || !((uint32_t *) o)[2]) continue;
        call(M(p3, "mono_class_from_name")(M(p1, "mono_image_loaded")("UnityEngine.CoreModule"), "UnityEngine", "Behaviour"), "set_enabled", o, &want);
        on[i] = want;
        static int said; if (said < 12) { said++; l_info("cameras: %s %s", k[i].field, want ? "on" : "off, nothing to draw"); }
    }
}
void cameras_frame(void) {
    static int off = -1; static void *seen, *fld, *vt, *ctl;
    if (off < 0) { FILE *f = fopen(DATA_PATH "cameras.txt", "r"); off = f != NULL; if (f) fclose(f); }
    if (off || strncmp(scene_name, "Test", 4)) return;
    if (!vt) {
        void *img = M(p1, "mono_image_loaded")("Assembly-CSharp");
        ctl = img ? M(p3, "mono_class_from_name")(img, "", "CameraController") : NULL;
        fld = ctl ? M(p2, "mono_class_get_field_from_name")(ctl, "instance") : NULL;
        if (!fld) { off = 1; l_warn("cameras: controller not found"); return; }
        vt = M(void *(*)(void *, void *), "mono_class_vtable")(M(void *(*)(void), "mono_domain_get")(), ctl);
    }
    void *c = NULL;
    M(void (*)(void *, void *, void *), "mono_field_static_get_value")(vt, fld, &c);
    if (!c) return;
    if (c == seen) { spare_cameras(c, ctl, 0); return; }
    seen = c;
    void *im = M(p1, "mono_image_loaded")("UnityEngine.CoreModule");
    void *cam = M(p3, "mono_class_from_name")(im, "UnityEngine", "Camera"), *beh = M(p3, "mono_class_from_name")(im, "UnityEngine", "Behaviour");
    p1 unbox = M(p1, "mono_object_unbox");
    enum { GROUND, BACK, LEAVES, SKY, SHOCK, SHOCK2, SHOCK_SCRIPT, SHOCK_SCRIPT2, MAIN, COUNT };
    static const char *const names[COUNT] = { "groundCamera", "backgroundCamera", "foliageCamera", "skyCamera", "displacementCamera", "distortionCamera", "displacementScript", "imageDistortionScript", "mainCamera" };
    void *o[COUNT];
    for (int i = 0; i < COUNT; i++) {
        void *f = M(p2, "mono_class_get_field_from_name")(ctl, names[i]); o[i] = NULL;
        if (f) M(void (*)(void *, void *, void *), "mono_field_get_value")(c, f, &o[i]);
        if (!o[i] || ((uint32_t *) o[i])[2] == 0) { l_warn("cameras: no %s, left as they are", names[i]); return; }      /* [2]: Unity's object behind it */
    }
    int no = 0, mask = 0;
    void *r = call(cam, "get_cullingMask", o[GROUND], NULL); if (!r) return;
    mask = *(int *) unbox(r);
    for (int i = BACK; i <= SKY; i++) {
        void *en = call(beh, "get_enabled", o[i], NULL); r = call(cam, "get_cullingMask", o[i], NULL);
        if (en && r && *(uint8_t *) unbox(en)) mask |= *(int *) unbox(r);
    }
    /* BaseCamera: empty mask, first of all, clears the screen */
    void *exc = NULL; uint32_t *all = M(pi, "mono_runtime_invoke")(M(pm, "mono_class_get_method_from_name")(cam, "get_allCameras", 0), NULL, NULL, &exc);
    void *base = NULL;
    for (unsigned i = 0; all && i < all[3]; i++) {
        void *k = ((void **) (all + 4))[i], *q = call(cam, "get_cullingMask", k, NULL), *d = call(cam, "get_depth", k, NULL);
        if (q && d && !*(int *) unbox(q) && *(float *) unbox(d) <= -10.0f) base = k;
    }
    if (base) {
        void *color = call(cam, "get_backgroundColor", base, NULL); int solid = 2;
        if (color) { call(cam, "set_backgroundColor", o[GROUND], unbox(color)); call(cam, "set_clearFlags", o[GROUND], &solid); call(beh, "set_enabled", base, &no); }
    }
    /* Two more, each one some 2 ms per image on the console even with nothing to show: the effects (layer 28), and the signs over the characters (layer 5), which
     * lie far in front of everything (z -40), so that the order does not change. Effects may now pass behind the grass; the white flash of the explosions,
     * drawn by the first one over the whole screen, is lost. */
    static const char *const more[2] = { "effectsamera", "uiGameplayCamera" }; void *extra[2] = { NULL, NULL };
    for (int i = 0; i < 2; i++) { void *f = M(p2, "mono_class_get_field_from_name")(ctl, more[i]); if (f) M(void (*)(void *, void *, void *), "mono_field_get_value")(c, f, &extra[i]); if (extra[i] && !((uint32_t *) extra[i])[2]) extra[i] = NULL; }
    if (extra[0] && extra[1]) { mask |= 1 << 28 | 1 << 5; for (int i = 0; i < 2; i++) call(beh, "set_enabled", extra[i], &no); g_all = 1; } else { g_all = 0; l_warn("cameras: effects and signs left apart"); }
    cameras_mask = (uint32_t) mask;
    call(cam, "set_cullingMask", o[GROUND], &mask);
    g_fld = fld; g_vt = vt; g_seen = c;
    spare_cameras(c, ctl, 1);
    for (int i = BACK; i <= MAIN; i++) call(beh, "set_enabled", o[i], &no);
    l_info("cameras: ground, background, foliage and sky in one (mask %08x)%s, no distortion", (unsigned) mask, base ? ", with the clear" : "");
}
