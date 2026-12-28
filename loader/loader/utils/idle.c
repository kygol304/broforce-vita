/* idle.c -- scripts that would do nothing are not called.
 * Unity calls some 2300 small scripts per image in a level, and entering C# costs several microseconds each time on the console. For the most numerous
 * ones, the first lines of the script itself decide that there is nothing to do; the same test is made here, on the same fields, without entering C#.
 * Anything else than an exact "nothing to do" goes through as usual, and so does the first call of an object (Start).
 * File ux0:data/broforce/scripts.txt: call them all. */
#include <so_util/so_util.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "utils/logger.h"
#include "utils/scenelog.h"
extern so_module so_mod_mono, so_mod_unity;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
typedef void *(*p1)(const void *); typedef void *(*p2)(void *, const char *); typedef void *(*pm)(void *, const char *, int);
void (*g_call_update)(void *behaviour, int which);              /* the original, through a relay */
unsigned idle_skipped, idle_called;

enum { NONE, WEATHER, BURN, NETWORK, BLOOD, DOODAD, GRASS, FALLER, WOBBLE, PARTICLES, PARALLAX, EMPTY, EDITOR, ONCE, WINDOWS, SLEEPER, POOL, CORPSE, PAD, SLICES, RESTING, UNBURNT, PICTURES, SMOKE, STEADY, FOLLOWER, BRIDGE, BIRD, VAPOUR, GRASSFEET, GRENADE };
#define F 14
typedef struct { void *key; int which, rule; uint32_t calls, us; uint32_t at[F]; const char *name; void *method, *invoke, *code; uint32_t by[2]; } entry;
/* Unity's functions as C# sees them, noted when libunity registers them (so_loader.c) */
typedef struct { float x, y, z; } vec3;
void *(*idle_get_transform)(void *component);
void (*idle_get_position)(void *transform, vec3 *);
void (*idle_set_position)(void *transform, const vec3 *);
float idle_time_scale = 1;                                      /* multiplies Time.deltaTime, see PARTICLES */
static const float *g_offset;                                   /* ParallaxController.parallaxXOffset */
static const uint8_t *g_editing;                                 /* Map.isEditing */
float (*idle_delta_time)(void);                                 /* so_loader.c: Time.deltaTime */
extern volatile float merge_view[5];                            /* what the main camera sees: merge.c */
static entry g_e[2048];

static int field(void *k, const char *n, uint32_t *at) {
    void *f = M(p2, "mono_class_get_field_from_name")(k, n);
    if (!f) { l_warn("idle: no field %s", n); return 0; }
    *at = M(uint32_t (*)(void *), "mono_field_get_offset")(f);
    return 1;
}
/* is the method really the one written in that class, not another one in a class derived from it? */
static int from(void *k, const char *method, int args, const char *owner) {
    void *m = NULL;
    for (; k && !m; k = M(p1, "mono_class_get_parent")(k)) m = M(pm, "mono_class_get_method_from_name")(k, method, args);      /* looks in one class only */
    return m && !strcmp(M(const char *(*)(void *), "mono_class_get_name")(M(p1, "mono_method_get_class")(m)), owner);
}
static const void *static_field(const char *class, const char *name) {
    void *c = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(M(p1, "mono_image_loaded")("Assembly-CSharp"), "", class); uint32_t at;
    void *vt = c ? M(void *(*)(void *, void *), "mono_class_vtable")(M(void *(*)(void), "mono_domain_get")(), c) : NULL;
    if (!vt || !field(c, name, &at)) return NULL;
    M(void (*)(void *), "mono_runtime_class_init")(vt);
    return (const char *) M(p1, "mono_vtable_get_static_field_data")(vt) + at;
}
/* AnimatedTexture and Puff: what is needed to choose the next picture too */
static struct { uint32_t loop, ping, deviate, hold, timer, last, off, spaced, width, lower, dims, row, start, sprite; } g_pic; static int g_pic_ok;
static struct { uint32_t frame, frames, pause, pause_time, size, lower, row, loops, sprite; } g_puff; static int g_puff_ok;
extern int quick_pixel(uint8_t *sprite, float x, float y);
extern void music_learn(void *); static void *g_sound; static int g_quick_off; extern int quick_as_before;
static void learn(entry *e, void *o) {
    static int off = -1;
    if (off < 0) { FILE *f = fopen(DATA_PATH "scripts.txt", "r"); off = f != NULL; if (f) fclose(f); }
    if (off) return;
    static int known; if (!known) { known = 1; FILE *f = fopen(DATA_PATH "raccourcis.txt", "r"); g_quick_off = f != NULL; if (f) fclose(f); }
    void *k = M(p1, "mono_object_get_class")(o);
    uint32_t *a = e->at; int ok = 0, r = NONE;
    e->name = M(const char *(*)(void *), "mono_class_get_name")(k);
    if (e->which == 1 && !strcmp(e->name, "Sound")) { g_sound = e->key; music_learn(k); }
    if (e->which == 0) {                                            /* Update */
        if (from(k, "Update", 0, "ParallaxWeatherShifter")) r = WEATHER, ok = field(k, "transitioning", a);
        else if (from(k, "Update", 0, "BloodSeepage")) r = BLOOD, ok = field(k, "bloodCounter", a) && field(k, "bloodAmount", a + 1);
        else if (from(k, "Update", 0, "Doodad")) r = DOODAD, ok = field(k, "collapseDelay", a) && field(k, "firstFrame", a + 1);
        else if ((from(k, "Update", 0, "DoodadDestroyable") || (r = from(k, "Update", 0, "DoodadGrass") ? GRASS : from(k, "Update", 0, "DoodadBloodPool") ? POOL : NONE)) && from(k, "RunXMovement", 1, "DoodadDestroyable"))      /* grass: the same first, then two timers */
            r = r == GRASS || r == POOL ? r : FALLER, ok = (r != GRASS || (field(k, "createGrassBitTimer", a + 7) && field(k, "damageSoundCooldown", a + 8))) && (r != POOL || (field(k, "x", a + 7) && field(k, "y", a + 8))) && field(k, "damageDelay", a) && field(k, "firstFrame", a + 1) && field(k, "shakeTime", a + 2) && field(k, "canFall", a + 3) && field(k, "xI", a + 4) && field(k, "xyDirty", a + 5) && field(k, "previousXOffset", a + 6);
        else if (from(k, "Update", 0, "WobbleSprite")) r = WOBBLE, ok = field(k, "ignoreTimer", a) && field(k, "ApplyWave", a + 1) && field(k, "windXI", a + 2) && field(k, "topXOffset", a + 3) && field(k, "shearAmount", a + 4);
        else if (from(k, "Update", 0, "ParticleCollisionAnimator")) r = PARTICLES, ok = field(k, "emitter", a) && field(k, "particleCount", a + 1) && field(k, "bledTrail", a + 2);
        else if (from(k, "Update", 0, "HideTerrain") || from(k, "Update", 0, "RoofScaffolding")) { if (!g_editing) g_editing = static_field("Map", "isEditing"); r = EDITOR; ok = g_editing != NULL; }      /* only in the level editor */
        else if (from(k, "Update", 0, "ZiplinePoint")) r = ONCE, ok = field(k, "firstFrame", a);
        else if (from(k, "Update", 0, "OffsetSprite")) r = ONCE, ok = field(k, "onFirstFrame", a);
        else if (from(k, "Update", 0, "ParalaxBuildingWindowsFlicker") && idle_delta_time) r = WINDOWS, ok = field(k, "turnOnCounter", a) && field(k, "turnOffCounter", a + 1) && field(k, "flickerCounter", a + 2);
        else if (from(k, "Update", 0, "DisableWhenOffCamera") && idle_delta_time) r = SLEEPER, ok = field(k, "unit", a) && field(k, "forceExtendDisableRangeToThisObject", a + 1) && field(k, "timer", a + 2) && field(M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(M(p1, "mono_image_loaded")("Assembly-CSharp"), "", "Unit"), "beingControlledByTriggerAction", a + 3)
            && field(M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(M(p1, "mono_image_loaded")("Assembly-CSharp"), "", "Unit"), "_actionState", a + 4);
        else if (from(k, "Update", 0, "InputManager_Base")) r = PAD, ok = 1;
        else if (!g_quick_off && (from(k, "Update", 0, "FallingBlock") || ((from(k, "Update", 0, "BarrelBlock") || from(k, "Update", 0, "PropaneBlock")) && from(k, "RunExploding", 0, "BarrelBlock"))) && from(k, "DoEnabling", 0, "Block")
                 && (from(k, "ShouldEnable", 0, "FallingBlock") || from(k, "ShouldEnable", 0, "BarrelBlock") || from(k, "ShouldEnable", 0, "PropaneBlock"))) {
            /* crates, barrels: at rest, their script only looks at whether they shake, roll, fall or burn */
            int barrel = !from(k, "Update", 0, "FallingBlock"), rocket = from(k, "Update", 0, "PropaneBlock");
            r = RESTING; ok = field(k, "setupBlockAtStart", a) && field(k, "destroyed", a + 1) && field(k, "rollingLeft", a + 2) && field(k, "rollingRight", a + 3) && field(k, "disturbed", a + 4) && field(k, "chainShakeTime", a + 5) && field(k, "invulnerable", a + 6)
                && field(k, "parentedToTransform", a + 7) && field(k, "snapToMap", a + 8) && field(k, "pushForce", a + 9) && field(k, "t", a + 10);
            a[11] = a[13] = a[1]; a[12] = a[5];                       /* those without a fuse: the same questions twice */
            if (barrel) ok = ok && field(k, "firstFrame", a + 11) && field(k, "explosionCounter", a + 12);
            if (rocket) ok = ok && field(k, "flying", a + 13);
        }
        else if (!g_quick_off && from(k, "Update", 0, "AnimatedTexture")) r = PICTURES, ok = field(k, "paused", a) && field(k, "startDelay", a + 1) && field(k, "pauseOnFrameZero", a + 2) && field(k, "_hasPausedOnFrameZero", a + 3) && field(k, "frame", a + 4) && field(k, "pauseTimeLeft", a + 5)
            && field(k, "counter", a + 6) && field(k, "frameRate", a + 7) && field(k, "frames", a + 8) && field(k, "destroyOnFinish", a + 9),
            g_pic_ok = ok && field(k, "loop", &g_pic.loop) && field(k, "pingPong", &g_pic.ping) && field(k, "deviateLoops", &g_pic.deviate) && field(k, "holdOnFrame", &g_pic.hold) && field(k, "holdTimer", &g_pic.timer) && field(k, "pauseOnLastFrame", &g_pic.last)
                && field(k, "disableOnLastFrame", &g_pic.off) && field(k, "forceFrameSpacing", &g_pic.spaced) && field(k, "frameSpacingWidth", &g_pic.width) && field(k, "lowerLeftPixel", &g_pic.lower) && field(k, "pixelDimensions", &g_pic.dims) && field(k, "rowLength", &g_pic.row)
                && field(k, "useStartLowerPixel", &g_pic.start) && field(k, "sprite", &g_pic.sprite);
        else if (!g_quick_off && from(k, "Update", 0, "Puff") && idle_get_transform && idle_get_position && idle_set_position) r = SMOKE, ok = field(k, "<DoneFirstUpdate>k__BackingField", a) && field(k, "ignoreTimeScale", a + 1) && field(k, "delay", a + 2) && field(k, "requiresGroundBelow", a + 3)
            && field(k, "counter", a + 4) && field(k, "frameRate", a + 5) && field(k, "velocity", a + 6) && field(k, "useGravity", a + 7) && field(k, "gravityM", a + 8),
            g_puff_ok = ok && field(k, "frame", &g_puff.frame) && field(k, "frames", &g_puff.frames) && field(k, "pauseFrame", &g_puff.pause) && field(k, "pauseTime", &g_puff.pause_time) && field(k, "spriteSize", &g_puff.size) && field(k, "spriteLowerPixel", &g_puff.lower)
                && field(k, "rowIndex", &g_puff.row) && field(k, "numLoopsRemaining", &g_puff.loops) && field(k, "sprite", &g_puff.sprite);
        else if (!g_quick_off && from(k, "Update", 0, "Mine")) r = BIRD, ok = field(k, "detonating", a);
        else if (!g_quick_off && from(k, "Update", 0, "WavyGrassEffector")) {
            void *c = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(M(p1, "mono_image_loaded")("Assembly-CSharp"), "", "TestVanDammeAnim"), *b = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(M(p1, "mono_image_loaded")("Assembly-CSharp"), "", "Block");
            r = GRASSFEET; ok = b && c && field(k, "unit", a) && field(c, "blockCurrentlyStandingOn", a + 1) && field(c, "doodadCurrentlyHangingFrom", a + 2) && field(c, "xI", a + 3) && field(c, "yI", a + 4) && field(b, "jiggleDoodads", a + 5);
        }
        else if (!g_quick_off && from(k, "Update", 0, "JungleSeagull")) r = BIRD, ok = field(k, "alerted", a);
        else if (!g_quick_off && from(k, "Update", 0, "BridgeUnderPiece")) {
            void *b = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(M(p1, "mono_image_loaded")("Assembly-CSharp"), "", "Block");
            r = BRIDGE; ok = b && field(k, "block", a) && field(k, "damaged", a + 1) && field(b, "destroyed", a + 2) && field(b, "collumn", a + 3) && field(b, "row", a + 4);
        }
        else {
            void *g = k; while (g && strcmp(M(const char *(*)(void *), "mono_class_get_name")(g), "Grenade")) g = M(p1, "mono_class_get_parent")(g);
            if (g) r = GRENADE, ok = field(k, "t", a);
            void *c = g ? NULL : k; while (c && strcmp(M(const char *(*)(void *), "mono_class_get_name")(c), "Mook")) c = M(p1, "mono_class_get_parent")(c);
            if (c) r = CORPSE, ok = field(k, "health", a) && field(k, "xI", a + 1) && field(k, "yI", a + 2) && field(k, "xIBlast", a + 3) && field(k, "burnTime", a + 4) && field(k, "plasmaCounter", a + 5) && field(k, "shockCounter", a + 6)
                && field(k, "beingControlledByTriggerAction", a + 7) && field(k, "isZombie", a + 8);
        }
    } else if (e->which == 1) {                                     /* LateUpdate */
        if (from(k, "LateUpdate", 0, "ParallaxFollow") && idle_get_transform && idle_get_position && idle_set_position) {
            if (!g_offset) {
                void *c = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(M(p1, "mono_image_loaded")("Assembly-CSharp"), "", "ParallaxController"); uint32_t at;
                void *vt = c ? M(void *(*)(void *, void *), "mono_class_vtable")(M(void *(*)(void), "mono_domain_get")(), c) : NULL;
                if (vt && field(c, "parallaxXOffset", &at)) { M(void (*)(void *), "mono_runtime_class_init")(vt); g_offset = (const float *) ((char *) M(p1, "mono_vtable_get_static_field_data")(vt) + at); }
            }
            r = PARALLAX; ok = g_offset && field(k, "followTransform", a) && field(k, "startPos", a + 1) && field(k, "originalPos", a + 2) && field(k, "parallaxXM", a + 3) && field(k, "parallaxYM", a + 4)
                && field(k, "invParallaxXM", a + 5) && field(k, "prevFollowTransformPos", a + 6) && field(k, "prevOffset", a + 7);
        } else
        if (!g_quick_off && from(k, "LateUpdate", 0, "Puff")) r = STEADY, ok = field(k, "correctRotation", a) && field(k, "rotationSpeed", a + 1);
        else if (!g_quick_off && from(k, "LateUpdate", 0, "ParticleFollowAnimator")) {
            void *c = M(void *(*)(void *, const char *, const char *), "mono_class_from_name"), *g = M(p1, "mono_image_loaded")("Assembly-CSharp"), *l = g ? ((void *(*)(void *, const char *, const char *)) c)(g, "", "ParticleAnimatorCustom") : NULL;
            void *q = M(p1, "mono_image_loaded")("UnityEngine.ParticlesLegacyModule"); if (q) q = ((void *(*)(void *, const char *, const char *)) c)(q, "UnityEngine", "Particle");
            r = FOLLOWER; ok = l && q && field(k, "emitter", a) && field(k, "followingParticlesAnimator", a + 1) && field(l, "particles", a + 2) && field(q, "m_Energy", a + 3) && M(int (*)(void *, void *), "mono_class_value_size")(q, NULL) == 60;
        }
        else if (!g_quick_off && from(k, "LateUpdate", 0, "ParticleVapourTrailFollowAnimator")) {
            void *l = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(M(p1, "mono_image_loaded")("Assembly-CSharp"), "", "ParticleAnimatorCustom");
            r = VAPOUR; ok = l && field(k, "emitter", a) && field(k, "emitterAnimator", a + 1) && field(l, "particles", a + 2) && field(k, "particleVapourCounter", a + 3);
        }
        else if (from(k, "LateUpdate", 0, "ShrapnelManager")) r = SLICES, ok = field(k, "_timesliceThresholds", a) && field(k, "TimeSliceAmount", a + 1) && field(k, "ActiveShrapnelCount", a + 2);
        else if (from(k, "LateUpdate", 0, "NetworkObject") && from(k, "RunSync", 0, "NetworkObject")) r = NETWORK, ok = field(k, "UpdateHasRunAtleastOnce", a) && field(k, "states", a + 1);
    } else if (e->which == 2) {                                     /* FixedUpdate */
        if (from(k, "FixedUpdate", 0, "DoodadDestroyable") && from(k, "RunBurnLogic", 0, "DoodadDestroyable")) r = BURN, ok = field(k, "burnTime", a);
        else if (from(k, "FixedUpdate", 0, "InputManager_Base")) r = PAD, ok = 1;        /* nothing of the game reads the buttons there */
        else if (!g_quick_off && from(k, "FixedUpdate", 0, "Block") && from(k, "RunBurnLogic", 0, "Block")) r = UNBURNT, ok = field(k, "destroyed", a) && field(k, "burnTime", a + 1);
    }
    if (!ok && (unsigned) e->which < 3) {                           /* a function with nothing in it */
        void *m = NULL; static const char *const names[3] = { "Update", "LateUpdate", "FixedUpdate" };
        for (void *c = k; c && !m; c = M(p1, "mono_class_get_parent")(c)) m = M(pm, "mono_class_get_method_from_name")(c, names[e->which], 0);
        void *h = m ? M(p1, "mono_method_get_header")(m) : NULL; uint32_t size = 0, stack = 0;
        const uint8_t *il = h ? M(const uint8_t *(*)(void *, uint32_t *, uint32_t *), "mono_method_header_get_code")(h, &size, &stack) : NULL;
        if (il && size == 1 && il[0] == 0x2a) r = EMPTY, ok = 1;
    }
    if (ok) { e->rule = r; l_info("idle: %s, function %d: called when needed", M(const char *(*)(void *), "mono_class_get_name")(k), e->which); }
}
#define f(i) (*(const float *) (o + e->at[i]))
#define b(i) (*(const uint8_t *) (o + e->at[i]))
#define set(i) (*(float *) (o + e->at[i]))
#define n(i) (*(const int32_t *) (o + e->at[i]))
int pad_as_before;
extern int quick_block(int, int, uint8_t **);
static inline int alive(const uint8_t *b, const entry *e) { return b && ((const uint32_t *) b)[2] && !b[e->at[2]]; }
static int nothing_new(const entry *e, uint8_t *o) {
    if (quick_as_before) return 0;
    float dt = idle_delta_time();
    switch (e->rule) {
        case RESTING:
            if (b(0) || b(1) || b(2) || b(3) || b(4) || f(5) > 0 || b(6) || n(7) || b(8) || f(9) != 0 || b(11) || f(12) > 0 || b(13)) return 0;
            set(10) = dt < 0 ? 0 : dt > 0.0334f ? 0.0334f : dt; return 1;
        case UNBURNT: return b(0) || !(f(1) > 0);
        case PICTURES: {
            if (b(0)) return 1;
            if (f(1) > 0) { set(1) -= dt; return 1; }
            if ((b(2) && !b(3) && n(4) == 0) || !(f(7) > 0) || n(4) >= n(8) || (b(9) && n(4) >= n(8) - 1)) return 0;
            float c = f(6) + (f(5) < 0 ? dt : 0);
            if (!(c < f(7) * 0.9999f)) {                            /* the next picture is due: the plain kinds here */
#define O(t, at) (*(t *) (o + (at)))
                if (!g_pic_ok || c > f(7) * 8 || b(9) || O(uint8_t, g_pic.ping) || O(uint8_t, g_pic.deviate) || O(uint8_t, g_pic.last) || O(uint8_t, g_pic.off) || O(float, g_pic.timer) > 0 || n(4) < 0) return 0;
                int k = n(4), frames = n(8), hold = O(int, g_pic.hold), loop = O(uint8_t, g_pic.loop), again = 0, row = O(int, g_pic.row), step = (int) floorf(c / f(7)); if (step < 1 || row < 1) return 0;
                for (int i = 0; i < step; i++) { c -= f(7); if (++k == hold) return 0; if (k >= frames) { if (loop) { k = 0; again = 1; } else k = frames - 1; } }
                const float *low = &O(float, g_pic.lower), *dims = &O(float, g_pic.dims); float x, y = low[1];
                if (O(uint8_t, g_pic.spaced)) x = low[0] + (float) (k * O(int, g_pic.width)); else if (low[0] != 0) x = low[0] + (float) k * dims[0]; else { x = (float) (k % row) * dims[0]; if (!O(uint8_t, g_pic.start)) y = (float) (1 + k / row) * dims[1]; }
                if (!quick_pixel(O(uint8_t *, g_pic.sprite), x, y)) return 0;
                *(int32_t *) (o + e->at[4]) = k; if (again) o[e->at[3]] = 0;
                if (f(5) < 0) set(6) = c; else { set(6) = c; set(5) -= dt; }
                return 1;
            }
            if (f(5) < 0) set(6) = c; else set(5) -= dt;
            return 1; }
        case SMOKE: {
            if (!b(0) || b(1) || b(3) || !(f(5) > 0)) return 0;
            if (f(2) > 0) { if (!(f(2) - dt > 0)) return 0; set(2) -= dt; return 1; }
            float c = f(4) + dt;
            if (!(c < f(5) * 0.9999f)) {
                if (!g_puff_ok || c > f(5) * 1.9999f || O(int, g_puff.loops) > 0) return 0;
                int k = O(int, g_puff.frame) + 1; if (k >= O(int, g_puff.frames)) return 0;       /* its end */
                if (!quick_pixel(O(uint8_t *, g_puff.sprite), (float) (k * O(int, g_puff.size)), (float) (O(int, g_puff.lower) * O(int, g_puff.row)))) return 0;
                c -= f(5); if (k == O(int, g_puff.pause)) c -= O(float, g_puff.pause_time);
                O(int, g_puff.frame) = k;
            }
            float *v = (float *) (o + e->at[6]);
            if (v[0] != 0 || v[1] != 0 || v[2] != 0) {
                void *t = idle_get_transform(o); if (!t || !((void **) t)[2]) return 0;
                vec3 p; idle_get_position(t, &p); p.x += v[0] * dt; p.y += v[1] * dt; p.z += v[2] * dt; idle_set_position(t, &p);
            }
            float m = 1 - dt * (b(7) ? 2 : 15); v[0] *= m; v[1] *= m; v[2] *= m; if (b(7)) v[1] -= f(8) * 1000 * dt;
            set(4) = c; return 1; }
        case GRASSFEET: {                                           /* grass under the feet of somebody who does not run: none there, or none at all */
            const uint32_t *u = *(const uint32_t *const *) (o + e->at[0]); if (!u || !u[2]) return 0;
            const uint8_t *w = (const uint8_t *) u; const uint8_t *on = *(const uint8_t *const *) (w + e->at[1]); const float vx = *(const float *) (w + e->at[3]), vy = *(const float *) (w + e->at[4]);
            if (*(const uint32_t *) (w + e->at[2]) || !(vx <= 10 && vx >= -10 && vy <= 5 && vy >= -5)) return 0;
            const uint32_t *grass = on ? *(const uint32_t *const *) (on + e->at[5]) : NULL; return !on || (grass && !grass[3]); }
        case BIRD: return !b(0);                                    /* sitting on its branch */
        case STEADY: return !b(0) && f(1) == 0;
        case FOLLOWER: {                                            /* smoke behind sparks: none left ahead, none here */
            void *const *em = *(void *const *const *) (o + e->at[0]); const uint8_t *ne = em ? em[2] : NULL, *lead = *(const uint8_t *const *) (o + e->at[1]);
            if (!ne || !lead || *(void *const *) (ne + 0x38) != *(void *const *) (ne + 0x3c)) return 0;
            const uint32_t *list = *(const uint32_t *const *) (lead + e->at[2]); if (!list) return 0;
            const uint8_t *q = (const uint8_t *) (list + 4) + (e->at[3] - 8); for (uint32_t k = 0; k < list[3]; k++, q += 60) if (*(const float *) q > 0) return 0;
            return 1; }
        case VAPOUR: {                                              /* the same, one puff now and then behind more than three of them */
            void *const *em = *(void *const *const *) (o + e->at[0]); const uint8_t *ne = em ? em[2] : NULL, *lead = *(const uint8_t *const *) (o + e->at[1]); const uint32_t *list = lead ? *(const uint32_t *const *) (lead + e->at[2]) : NULL;
            if (!ne || !list || list[3] > 3 || *(void *const *) (ne + 0x38) != *(void *const *) (ne + 0x3c)) return 0;
            float c = f(3) + dt; set(3) = c > 0.033f ? c - 0.0334f : c; return 1; }
        case BRIDGE: {                                              /* a beam under a bridge: only when a neighbour goes */
            uint8_t *b = *(uint8_t **) (o + e->at[0]), *l, *g; if (!b || b[e->at[2]]) return 0;
            if (b(1)) return 1;
            int c = *(const int *) (b + e->at[3]), r = *(const int *) (b + e->at[4]);
            return quick_block(c - 1, r, &l) && quick_block(c + 1, r, &g) && alive(l, e) && alive(g, e); }
    }
    return 0;
}
static inline int nothing_to_do(const entry *e, uint8_t *o) {
    if (e->rule == GRENADE) return 0;
    if (e->rule >= RESTING) return nothing_new(e, o);
    switch (e->rule) {
        case PAD: {                                                 /* the input library works out every action of four players again at each image, 1.5 ms on the
                                                                     * console: in play, only if a button or a stick changed in the last images, and one image in eight anyway */
            extern volatile unsigned pthr_frames; extern unsigned input_changed;
            return !pad_as_before && pthr_frames - input_changed > 4 && (pthr_frames & 7) && !strncmp(scene_name, "Test", 4); }
        case EDITOR:  return !*g_editing;
        case ONCE:    return !b(0);
        case WINDOWS: {                                             /* two timers that run, and nothing else */
            float d = idle_delta_time(); d = d < 0 ? 0 : d > 0.0334f ? 0.0334f : d;
            if (f(0) + d > 2 || f(1) + d > 1 || f(2) > 0) return 0;
            set(0) += d; set(1) += d; return 1; }
        case SLEEPER: {                                             /* scenery, not somebody: only a timer until the next look, five times a second */
            const uint32_t *unit = *(const uint32_t *const *) (o + e->at[0]);
            if (b(1)) return 0;
            if (unit && unit[2]) {                                  /* somebody: neither falling, nor led by the scenario (3: jumping, 5: dead) */
                const uint8_t *w = (const uint8_t *) unit; int state = *(const int *) (w + e->at[4]); if (g_quick_off || quick_as_before || w[e->at[3]] || state == 3 || state == 5) return 0;
            }
            float d = idle_delta_time(); if (!(f(2) - d > 0)) return 0;
            set(2) -= d; return 1; }
        case EMPTY:   return 1;
        case WEATHER: return !b(0);
        case BLOOD:   return !(f(0) < f(1));
        case DOODAD:  return !(f(0) > 0) && !b(1);
        case GRASS:   if (f(7) > 0 || f(8) > 0) return 0;            /* fall through */
        case POOL:                                                  /* out of sight, it only follows its block: one image in eight */
            if (merge_view[4] == 0 || (f(7) > merge_view[0] - 120 && f(7) < merge_view[2] + 120 && f(8) > merge_view[1] - 120 && f(8) < merge_view[3] + 120)) return 0;
            { extern volatile unsigned pthr_frames; if (((pthr_frames + ((uintptr_t) o >> 5)) & 7) == 0) return 0; }          /* fall through */
        case FALLER:  return !(f(0) > 0) && !b(1) && !(f(2) > 0) && !b(3) && f(4) == 0 && !b(5) && f(6) == 0;
        case WOBBLE:  return !(f(0) > 0) && (!b(1) || (f(2) == 0 && f(3) == 0 && f(4) == 0));
        case BURN:    return !(f(0) > 0);
        case NETWORK: { const uint32_t *list = *(const uint32_t *const *) (o + e->at[1]); return b(0) && list && list[3] == 0; }    /* List<T>: items, size */
    }
    return 0;
}
/* the C# object behind a script: held directly, or through a handle */
static inline void *object_of(uint8_t *mb) {
    if (*(int *) (mb + 20) == 2) return *(void **) (mb + 24);
    int h = *(int *) (mb + 16);
    return h == -1 ? NULL : ((void *(*)(int)) (so_mod_unity.load_addr + 0x87cca8u))(h);
}
int parallax_all_moved; unsigned parallax_all, parallax_left;
/* ParallaxFollow.LateUpdate, some 130 to 150 per image: the same computation without C# */
static void parallax(const entry *e, uint8_t *o) {
    void *follow = *(void **) (o + e->at[0]);
    if (!follow || !((void **) follow)[2]) return;                  /* [2]: Unity's object behind it */
    vec3 to; idle_get_position(follow, &to);
    float *prev = (float *) (o + e->at[6]), *prev_offset = (float *) (o + e->at[7]), offset = *g_offset, dx = to.x - prev[0], dy = to.y - prev[1];
    if (dx * dx + dy * dy < 9.99999944e-11f && *prev_offset == offset) return;
    const vec3 *start = (const vec3 *) (o + e->at[1]), *origin = (const vec3 *) (o + e->at[2]);
    void *t = idle_get_transform(o);
    /* Far from the picture, both where it was last put and where it should be now: left there, and nothing is noted, so that it is looked at again next
     * time. Single pieces only: one that carries a whole row of others may reach far. */
    parallax_all++;
    if (!parallax_all_moved && merge_view[4] != 0 && f(3) != 0 && t && ((uint32_t **) t)[2]) {
        const uint32_t *nt = ((uint32_t **) t)[2], *group = (const uint32_t *) (uintptr_t) nt[8];
        float was = origin->x + (prev[0] - start->x) * f(3) + *prev_offset * f(5), now = origin->x + (to.x - start->x) * f(3) + offset * f(5);
        float left = merge_view[0] - 400, right = merge_view[2] + 400;
        if (group && ((const uint32_t *) (uintptr_t) group[4])[nt[9]] <= 4 && ((was < left && now < left) || (was > right && now > right)) && prev[0] > -1e8f) { parallax_left++; return; }
    }
    vec3 p; idle_get_position(t, &p);
    if (f(3) != 0) p.x = origin->x + (to.x - start->x) * f(3) + offset * f(5);
    if (f(4) != 0) p.y = origin->y + (to.y - start->y) * f(4);
    idle_set_position(t, &p);
    prev[0] = to.x; prev[1] = to.y; *prev_offset = offset;
}
#include <psp2/kernel/processmgr.h>
#include "utils/worst.h"
uint32_t idle_out_us;                                           /* time spent in the scripts themselves, for the comparison of the loops */
/* g_sound: the class Sound: its LateUpdate goes through music.c */
extern void music_late(void *, uint8_t *);
/* Unity goes from its script to the C# method through seven functions: the object found twice, a structure of 240 bytes, the method looked up in a table under a lock. Same
 * tests, same method, same treatment of an exception, with what was found the first time. Our libmono tells where the method is (mono_bro_invoke_info). */
unsigned idle_direct;
static int straight(entry *e, uint8_t *mb, int which) {
    static int (*info)(void *, void **, void **); static int asked; if (!asked) { asked = 1; *(uintptr_t *) &info = so_symbol(&so_mod_mono, "mono_bro_invoke_info"); if (!info) l_info("idle: this libmono does not tell where the methods are"); }
    void *key = *(void **) (mb + 72); void *go = *(void **) (mb + 28);
    if (!info || g_quick_off || quick_as_before || !e || e->key != key || e->which != which || !mb[153] || !go) return 0;
    const uint32_t *busy = *(const uint32_t *const *) (mb + 68); if (busy && busy[8]) return 0;
    void *m = ((void **) key)[which]; if (!m) return 0;
    if (e->method != m) { if (!info(m, &e->invoke, &e->code)) return 0; e->method = m; }
    uint32_t *o = object_of(mb); if (!o || !o[2] || ((int (*)(void *)) (so_mod_unity.load_addr + 0x3e6b38u))(go) != 1) return 0;
    void *none[2] = { NULL, NULL }, *exc = NULL; uint32_t id = *(uint32_t *) (mb + 4); idle_direct++;
    ((void *(*)(void *, void **, void **, void *)) e->invoke)(o, none, &exc, e->code);
    if (exc) ((void (*)(void *, uint32_t, const char *, int)) (so_mod_unity.load_addr + 0x87915cu))(exc, id, NULL, 1);
    return 1;
}
static void call_out(entry *e, void *mb, int which) {
    void *key = *(void **) ((uint8_t *) mb + 72);
    if (which == 1 && key == g_sound && g_sound) music_late(mb, object_of(mb)); else if (!straight(e, mb, which)) g_call_update(mb, which);
    if (!worst_on) return;
    uint32_t t = sceKernelGetProcessTimeLow(), d = t - worst_t0; worst_t0 = t; idle_out_us += d;
    if (e && e->key == key) { e->us += d; e->by[quick_as_before & 1] += d; if (d > 2000) worst_add(e->name, which, d); }
}
int corpses_as_before; unsigned corpses, idle_retired;
static const uint8_t g_node[3] = { 84, 108, 96 };             /* where a script's place in each list is: Update, LateUpdate, FixedUpdate */
/* Debris is updated in turns, one in two or three at each image, for two or three times the time (SLICES below). Grenades take no turn, they are updated at every image, but the game
 * multiplies their time all the same: a flaw of the original, never seen there as it starts at 256 pieces, and at 10 here: they flew and went off three times too fast.
 * While a grenade is updated, first image included, the manager says "one turn". */
static uint32_t *g_turns, g_turns_vt; static unsigned g_turns_at; static uint32_t g_turns_field;
static void grenade(entry *e, uint8_t *mb, int which) {
    extern volatile unsigned pthr_frames; int32_t *n = NULL, was = 1;
    if (g_turns && pthr_frames - g_turns_at <= 2 && g_turns[0] == g_turns_vt && g_turns[2]) { n = (int32_t *) ((uint8_t *) g_turns + g_turns_field); was = *n; }
#ifdef BRO_VERIF
    static unsigned calls[2], fast[2], turns[4]; static float speed[2]; int off = pthr_frames / 90 & 1; turns[n ? was & 3 : 0]++;      /* one half of the time as it was before, to see the difference */
    if (off) n = NULL;
#endif
    if (n && was > 1 && was < 8) *n = 1; else n = NULL;
    call_out(e, mb, which);
    if (n && g_turns[0] == g_turns_vt) *n = was;
#ifdef BRO_VERIF
    uint8_t *o = object_of(mb); float d = idle_delta_time(); if (o && d > 0) { calls[off]++; float x = *(float *) (o + e->at[0]) / d; speed[off] += x; if (x > 1.5f) fast[off]++; }
    if ((calls[0] + calls[1]) % 200 == 199) l_info("verify: grenades: %u of %u updates too fast with the correction, %u of %u without", fast[0], calls[0], fast[1], calls[1]), l_info("verify: grenades: time given %.2f with, %.2f without; manager seen %u no, turns 1: %u, 2: %u, 3: %u", speed[0] / (calls[0] + 1), speed[1] / (calls[1] + 1), turns[0], turns[1], turns[2], turns[3]);
#endif
}
#ifdef BRO_VERIF
/* nothing_new() against the original, on the same script: its answer is noted, everything put back, the original called, and all the values of the script compared */
static void verify(entry *e, uint8_t *mb, uint8_t *o, int which) {
    static unsigned ok[64], bad[64], count; static uint32_t was[512], mine[512]; unsigned size = M(unsigned (*)(void *), "mono_object_get_size")(o) & ~3u; if (size > sizeof was) size = sizeof was;
    vec3 p0, p1, p2; void *t = idle_get_transform(o); int moves = e->rule == SMOKE && t; if (moves) idle_get_position(t, &p0);
    memcpy(was, o, size); if (!nothing_new(e, o)) { if (memcmp(was, o, size)) l_warn("verify: %s: changed though not answered", e->name); call_out(e, mb, which); return; }
    memcpy(mine, o, size); if (moves) idle_get_position(t, &p1);
    memcpy(o, was, size); if (moves) idle_set_position(t, &p0);
    call_out(e, mb, which); int wrong = 0;
    if (moves && ((uint32_t *) o)[2]) { idle_get_position(t, &p2); if (fabsf(p1.x - p2.x) > 0.01f || fabsf(p1.y - p2.y) > 0.01f) wrong = 1; }
    for (unsigned i = 2; i < size / 4 && !wrong; i++) { uint32_t w = ((uint32_t *) o)[i]; if (w == mine[i]) continue; float a, b; memcpy(&a, &w, 4); memcpy(&b, &mine[i], 4); if (!(fabsf(a - b) <= 1e-4f * (1 + fabsf(a)))) { wrong = 1; static int said; if (said++ < 30) l_warn("verify: %s %d: word %u original %08x here %08x before %08x", e->name, which, i, (unsigned) w, (unsigned) mine[i], (unsigned) was[i]); } }
    if (wrong) bad[e->rule]++; else ok[e->rule]++;
    if (++count % 20000 == 0) for (int i = RESTING; i < GRENADE; i++) if (ok[i] + bad[i]) l_info("verify: rule %d: %u the same, %u not", i - RESTING, ok[i], bad[i]);
}
#endif
void idle_call_update(uint8_t *mb, int which) {
    void *key = *(void **) (mb + 72);                               /* what Unity keeps per script class */
    uint32_t h = (((uint32_t) (uintptr_t) key >> 4) + (unsigned) which) * 2654435769u >> 21;
    entry *e = &g_e[h];
    for (int i = 0; i < 16 && e->key && (e->key != key || e->which != which); i++) e = &g_e[h = (h + 1) % 2048];
    if (e->key == key && e->which == which) {
        if (e->rule == GRENADE) { idle_called++; e->calls++; grenade(e, mb, which); return; }      /* started or not */
        if (e->rule && mb[153]) {                                     /* and started */
            /* blood and debris, one ray cast each: every other image, for twice the time */
            if (e->rule == PARTICLES) {
                extern volatile unsigned pthr_frames;
                uint8_t *p = object_of(mb); void **em = p ? *(void ***) (p + e->at[0]) : NULL; const uint8_t *ne = em ? em[2] : NULL;
                if (ne && *(void *const *) (ne + 0x38) == *(void *const *) (ne + 0x3c)) { *(int *) (p + e->at[1]) = 0; p[e->at[2]] = 0; idle_skipped++; return; }      /* no particle: all its script does */
                if ((pthr_frames + ((uintptr_t) mb >> 6)) & 1) { idle_skipped++; return; }
                idle_called++; idle_time_scale = 2; call_out(e, mb, which); idle_time_scale = 1;
                return;
            }
            uint8_t *o = object_of(mb);
#ifdef BRO_VERIF
            if (e->rule >= RESTING && o && ((uint32_t *) o)[2]) { verify(e, mb, o, which); return; }
#endif
            /* a dead enemy lying still: as if alive, it looks for the ground, the walls and the traps around it, half a millisecond on the console. One image in three,
             * for three times the time; at every image again as soon as something moves or burns it. */
            if (e->rule == CORPSE) {
                extern volatile unsigned pthr_frames;
                if (!corpses_as_before && o && *(const int *) (o + e->at[0]) <= 0 && f(1) == 0 && f(2) == 0 && f(3) == 0 && !(f(4) > 0) && !(f(5) > 0) && !(f(6) > 0) && !b(7) && !b(8)) {
                    corpses++;
                    if ((pthr_frames + ((uintptr_t) mb >> 6)) % 3) { idle_skipped++; return; }
                    idle_called++; e->calls++; idle_time_scale = 3; call_out(e, mb, which); idle_time_scale = 1;
                    return;
                }
                idle_called++; e->calls++; call_out(e, mb, which);
                return;
            }
            /* The game can update its debris in turns, one in two or in three at each image, for as many times the time: but only from 256 and 768 pieces up. Here from
             * 10 and 30: a fight has 20 to 50. File particules.txt under 4: as in the original. */
            if (e->rule == SLICES) {
                if (o) { extern volatile unsigned pthr_frames; g_turns = (uint32_t *) o; g_turns_vt = g_turns[0]; g_turns_field = e->at[1]; g_turns_at = pthr_frames; }
#ifdef BRO_VERIF
                static unsigned images, sum, top; unsigned now = o ? *(unsigned *) (o + e->at[2]) : 0; sum += now; if (now > top) top = now;
                if (++images % 300 == 0) { l_info("verify: debris: %u per image, at most %u, turns now %d", sum / 300, top, (int) *(int32_t *) (o + e->at[1])); sum = top = 0; }
#endif
                extern int effects_step(void); int32_t *t = o ? *(int32_t **) (o + e->at[0]) : NULL;
                if (t && t[3] == 2 && t[4] == 256 && t[5] == 768 && effects_step() >= 4) { t[4] = 10; t[5] = 30; l_info("debris: in turns from 10 and 30 pieces"); }
                idle_called++; e->calls++; call_out(e, mb, which);
                return;
            }
            if (e->rule == PARALLAX && o) { parallax(e, (uint8_t *) o); idle_skipped++; return; }
            if (o && nothing_to_do(e, o)) {
                idle_skipped++;
                /* and never again: taken out of the engine's list, as when a script is switched off. Unity puts it back by itself if it is switched on again.
                 * NETWORK: only what comes from other players fills its list, and there are none here. */
                if (e->rule == EMPTY || e->rule == EDITOR || e->rule == ONCE || e->rule == NETWORK) { ((void (*)(void *, void *)) (so_mod_unity.load_addr + 0x4de7e0u))(NULL, mb + g_node[which]); idle_retired++; }
                return;
            }
        }
    } else if (!e->key && key && (unsigned) which < 3) {
        void *o = object_of(mb);
        if (o) { e->which = which; e->rule = NONE; e->key = key; learn(e, o); if (e->rule == GRENADE) { idle_called++; e->calls++; grenade(e, mb, which); return; } }
    }
    idle_called++; e->calls++;
    call_out(e, mb, which);
}
/* The engine's own loop over all the scripts (BaseBehaviourManager::CommonUpdate). For each of them, some 2500 per image, it takes the script out of its list, puts it
 * into another one and goes through a virtual call, only to find nothing to do here. Same lists, same order: those with nothing to do are passed
 * over in place, with the next ones already on their way from memory; before a real call, a mark is put in the list so that
 * the walk goes on whatever the script removes. */
typedef struct link { struct link *prev, *next; uint8_t *script; } link;
typedef struct tree { uint32_t color; struct tree *parent, *left, *right; int order; link *running, *waiting; } tree;
void (*idle_unity_loop[3])(uint8_t *manager); int loop_ours;           /* 0: in the emulator the engine's own is a little faster (0.03 ms); the console may see it otherwise, see trial_frame() */
/* 1: dealt with, without the script; 2: nothing special, call it; 0: idle_call_update() decides */
static entry *g_quick;
static inline int quick(uint8_t *mb, int which) {
    void *key = *(void **) (mb + 72);
    uint32_t h = (((uint32_t) (uintptr_t) key >> 4) + (unsigned) which) * 2654435769u >> 21;
    entry *e = &g_e[h];
    if (e->key != key || e->which != which) {
        for (int i = 0; i < 16 && e->key && (e->key != key || e->which != which); i++) e = &g_e[h = (h + 1) % 2048];
        if (e->key != key || e->which != which) return 0;
    }
    g_quick = e;
    if (e->rule == GRENADE) return 0;
    if (!e->rule || !mb[153]) { e->calls++; return 2; }
    if (e->rule == PARTICLES || e->rule == CORPSE || e->rule == SLICES || e->rule == GRENADE) return 0;
    uint8_t *o = object_of(mb);
    if (!o) { e->calls++; return 2; }
    if (e->rule == PARALLAX) { parallax(e, o); return 1; }
    if (nothing_to_do(e, o)) return 1;
    e->calls++; return 2;
}
static void loop(uint8_t *manager, int which) {
    if (worst_on) worst_t0 = sceKernelGetProcessTimeLow();
    if (!loop_ours) { idle_unity_loop[which](manager); return; }
    static const uint32_t own[3] = { 0x7298e0u, 0x7298e8u, 0x7298f0u }, slot[3] = { 0x7c, 0x84, 0x80 };
    const uintptr_t mono = so_mod_unity.load_addr + own[which];
    ((void (*)(uint8_t *)) (so_mod_unity.load_addr + 0x4de80cu))(manager);      /* IntegrateLists: those added since */
    tree *end = (tree *) (manager + 8), *t = end->left;
    while (t != end) {
        link *head = t->running, *l = head->next;
        while (l != head) {
            uint8_t *mb = l->script; link *next = l->next;
            if (next != head && next->next != head) { const uint8_t *n = next->next->script; { __builtin_prefetch(n); __builtin_prefetch(n + 64); __builtin_prefetch(n + 150); } }
            uintptr_t f = *(const uintptr_t *) (*(const uintptr_t *) mb + slot[which]);
            int what = f == mono ? quick(mb, which) : 0;
            if (what == 1) { idle_skipped++; l = next; continue; }
            link mark = { l, next, NULL };
            next->prev = &mark; l->next = &mark;
            if (what == 2) { idle_called++; call_out(g_quick, mb, which); } else ((void (*)(uint8_t *)) f)(mb);
            l = mark.next;
            mark.prev->next = mark.next; mark.next->prev = mark.prev;
        }
        if (t->right) { t = t->right; while (t->left) t = t->left; }
        else { tree *p = t->parent; while (t == p->right) { t = p; p = p->parent; } if (t->right != p) t = p; }
    }
}
void idle_loop_update(uint8_t *m) { loop(m, 0); }
void idle_loop_late(uint8_t *m) { loop(m, 1); }
void idle_loop_fixed(uint8_t *m) { loop(m, 2); }
/* The game's input library (Rewired) goes through the 130 keys of a keyboard and through a mouse at every image: there is none here, the buttons of the
 * console arrive as a game pad. Their update is made an empty function. Files scripts.txt: as in the original. */
void idle_no_keyboard(void) {
    static int done; if (done || strcmp(scene_name, "MainMenu")) return;
    done = 1;
    FILE *f = fopen(DATA_PATH "scripts.txt", "r"); if (f) { fclose(f); return; }
    void *img = M(p1, "mono_image_loaded")("Rewired_Core"); int n = 0;
    static const char *const names[3] = { "Keyboard", "Mouse", "ThreadSafeUnityInput/Keyboard" };
    for (int i = 0; img && i < 3; i++) {
        void *k = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(img, "Rewired", names[i]);
        void *m = k ? M(pm, "mono_class_get_method_from_name")(k, i < 2 ? "UpdateData" : "Update", i < 2 ? 1 : -1) : NULL;
        uint32_t *code = m ? M(uint32_t *(*)(void *), "mono_compile_method")(m) : NULL;
        if (!code || (uintptr_t) code & 3) continue;
        *code = 0xe12fff1eu; { extern void nfh2_flush_icache(void *, unsigned); nfh2_flush_icache(code, 4); } n++;      /* bx lr */
    }
    l_info("idle: %d absent input devices left alone", n);
}
/* The game keeps a register of all its objects by number (NID). Its hash, "object number XOR component number", gives the same value to many of them, and each
 * collision costs a comparison through two copies of the number in the C# memory: 120000 for a level. Same register, better spread. */
static uint32_t n_go, n_comp;
static int32_t nid_hash(const uint8_t *id) { return (int32_t) ((*(const uint32_t *) (id + n_go) * 2654435761u) ^ (*(const uint16_t *) (id + n_comp) * 40503u)) >> 3; }
void idle_better_hash(void) {
    static int done; if (done || strcmp(scene_name, "Startup")) return;
    void *img = M(p1, "mono_image_loaded")("Assembly-CSharp"); if (!img) return;
    done = 1;
    void *k = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(img, "", "NID"), *m = k ? M(pm, "mono_class_get_method_from_name")(k, "GetHashCode", 0) : NULL;
    if (!m || !field(k, "gameObjectID", &n_go) || !field(k, "componentID", &n_comp) || n_go < 8 || n_comp < 8) return;
    n_go -= 8; n_comp -= 8;                                          /* inside an object the values come after two words */
    uint32_t *code = M(uint32_t *(*)(void *), "mono_compile_method")(m);
    if (!code || (uintptr_t) code & 3) return;
    code[0] = 0xe51ff004u; code[1] = (uint32_t) (uintptr_t) &nid_hash;      /* ldr pc, [pc, #-4] */
    extern void nfh2_flush_icache(void *, unsigned); nfh2_flush_icache(code, 8);
    l_info("idle: register of objects: better spread (%u, %u)", (unsigned) n_go, (unsigned) n_comp);
}
/* quick.c: the same classes with and without it */
void idle_both(unsigned with, unsigned without) {
    for (int k = 0; k < 26; k++) {
        entry *b = &g_e[0]; for (int i = 1; i < 2048; i++) if (g_e[i].by[1] > b->by[1]) b = &g_e[i];
        if (b->by[1] < 15 * without) break;
        l_info("quick trial: %-28s %d with %u us, without %u us", b->name ? b->name : "?", b->which, (unsigned) (b->by[0] / with), (unsigned) (b->by[1] / without)); b->by[1] = 0;
    }
    for (int i = 0; i < 2048; i++) g_e[i].by[0] = g_e[i].by[1] = 0;
}
/* the classes that took the most time since last time */
void idle_costs(unsigned images) {
    char line[400]; unsigned n = 0; static const char *const kind[3] = { "", " late", " fixed" };
    for (int k = 0; k < 14 && n + 60 < sizeof line; k++) {
        entry *b = &g_e[0]; for (int i = 1; i < 2048; i++) if (g_e[i].us > b->us) b = &g_e[i];
        if (b->us < 40 * images) break;
        n += (unsigned) snprintf(line + n, sizeof line - n, "%s%.30s%s %u", n ? ", " : "", b->name ? b->name : "?", b->which < 3 ? kind[b->which] : "", (unsigned) (b->us / images)); b->us = 0;
    }
    for (int i = 0; i < 2048; i++) g_e[i].us = 0;
    if (n) l_info("scripts: us per image: %s", line);
}
#if defined(BRO_AUTOPAD) || defined(BRO_CHRONO)
/* which ones are still called the most? */
void idle_log(unsigned frames) {
    for (int k = 0; k < 40; k++) {
        entry *b = &g_e[0]; for (int i = 1; i < 2048; i++) if (g_e[i].calls > b->calls) b = &g_e[i];
        if (b->calls < 5 * frames) break;
        l_info("idle: %3u per image %s %d", (unsigned) b->calls / frames, b->name ? b->name : "?", b->which); b->calls = 0;
    }
    for (int i = 0; i < 2048; i++) g_e[i].calls = 0;
}
#endif
