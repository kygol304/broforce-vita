/* Logs the name of the game's current scene when it changes (main thread only), asked through Mono. */
#include "utils/scenelog.h"
#include <stdio.h>
#include <string.h>
#include <so_util/so_util.h>
#include "utils/logger.h"
#include "utils/memlog.h"

extern so_module so_mod_mono;
char scene_name[64] = "";

#ifdef BRO_TEXLOG
/* Emulator test: every Texture2D Unity holds, with the memory it takes in vitaGL. */
static void texlog(void) {
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
    typedef void *(*p1)(void *); typedef void *(*p2)(void *, void *); typedef void *(*pc)(void *, const char *, const char *); typedef void *(*pm)(void *, const char *, int);
    typedef void *(*pi)(void *, void *, void **, void **);
    void *img = M(p1, "mono_image_loaded")("UnityEngine.CoreModule"), *exc = NULL;
    pc cl = M(pc, "mono_class_from_name"); pm me = M(pm, "mono_class_get_method_from_name"); pi inv = M(pi, "mono_runtime_invoke"); p1 unb = M(p1, "mono_object_unbox");
    void *ct = cl(img, "UnityEngine", "Texture2D"), *cx = cl(img, "UnityEngine", "Texture");
    void *find = me(cl(img, "UnityEngine", "Resources"), "FindObjectsOfTypeAll", 1), *gn = me(cl(img, "UnityEngine", "Object"), "get_name", 0);
    void *gw = me(cx, "get_width", 0), *gh = me(cx, "get_height", 0), *gf = me(ct, "get_format", 0);
    void *a[1] = { M(p2, "mono_type_get_object")(((void *(*)(void)) so_symbol(&so_mod_mono, "mono_domain_get"))(), M(p1, "mono_class_get_type")(ct)) };
    if (!find || !gn || !gf || !gw || !gh) { l_warn("texlog: %p %p %p", find, gn, gf); return; }
    void *arr = inv(find, NULL, a, &exc);
    if (!arr || exc) return;
    unsigned n = ((unsigned *) arr)[3], tot = 0;
    for (unsigned i = 0; i < n; i++) {
        void *o = ((void **) arr)[4 + i]; if (!o) continue;
        void *x = inv(gw, o, NULL, &exc); if (exc || !x) continue; int w = *(int *) unb(x);
        x = inv(gh, o, NULL, &exc); if (exc || !x) continue; int h = *(int *) unb(x);
        x = inv(gf, o, NULL, &exc); if (exc || !x) continue; int k = *(int *) unb(x);
        unsigned z = k == 10 ? w * h / 2 : k == 12 || k == 1 ? w * h : k == 13 || k == 7 || k == 2 ? w * h * 2 : w * h * 4;
        tot += z;
        if (z < 60000) continue;
        void *s = inv(gn, o, NULL, &exc); char *u = s && !exc ? M(p1, "mono_string_to_utf8")(s) : NULL;
        l_info("tex %u %d %d %d %s", z, w, h, k, u ? u : "?");
    }
    l_info("tex total %u KB in %u textures", tot / 1024, n);
}
#endif
void scenelog_poll(void) {
    typedef void *(*f0)(void); typedef void *(*f1)(const void *); typedef void *(*f3)(void *, const char *, const char *);
    typedef void *(*fm)(void *, const char *, int); typedef void *(*fi)(void *, void *, void **, void **);
    static f1 image_loaded, unbox, to_utf8; static f3 class_from; static fm method; static fi invoke;
    static void *m_get, *m_name; static void (*release)(void *);
    if (!m_name) {
        image_loaded = (f1) so_symbol(&so_mod_mono, "mono_image_loaded");
        unbox = (f1) so_symbol(&so_mod_mono, "mono_object_unbox");
        to_utf8 = (f1) so_symbol(&so_mod_mono, "mono_string_to_utf8");
        class_from = (f3) so_symbol(&so_mod_mono, "mono_class_from_name");
        method = (fm) so_symbol(&so_mod_mono, "mono_class_get_method_from_name");
        invoke = (fi) so_symbol(&so_mod_mono, "mono_runtime_invoke");
        release = (void (*)(void *)) so_symbol(&so_mod_mono, "g_free");
        if (!image_loaded || !unbox || !to_utf8 || !class_from || !method || !invoke) return;
        void *img = image_loaded("UnityEngine.CoreModule");
        if (!img) return;
        void *mgr = class_from(img, "UnityEngine.SceneManagement", "SceneManager"), *sc = class_from(img, "UnityEngine.SceneManagement", "Scene");
        if (!mgr || !sc) return;
        m_get = method(mgr, "GetActiveScene", 0);
        m_name = method(sc, "get_name", 0);
        if (!m_get || !m_name) { m_name = NULL; return; }
    }
    void *exc = NULL, *scene = invoke(m_get, NULL, NULL, &exc);
    if (!scene || exc) return;
    void *name = invoke(m_name, unbox(scene), NULL, &exc);
    if (!name || exc) return;
    char *s = to_utf8(name);
    if (!s) return;
    if (strcmp(s, scene_name)) {
        strncpy(scene_name, s, sizeof scene_name - 1);
#ifdef BRO_AUTOPAD
        { extern unsigned lz4_n, lz4_kb, lz4_us, lz4_again[4]; l_info("lz4: %u blocks, %u KB, %u ms so far; already seen among the last 16: %u, 32: %u, 64: %u, 128: %u", lz4_n, lz4_kb, lz4_us / 1000, lz4_again[0], lz4_again[1], lz4_again[2], lz4_again[3]); }
#endif
        l_info("scene: %s", scene_name);
        { extern unsigned rd_ms, rd_kb, rd_calls; extern unsigned rdcache_hits, rdcache_reads, rdcache_kb; l_info("files read so far: %u KB in %u reads, %u ms; bundles from memory %u, from the card %u, %u KB", rd_kb, rd_calls, rd_ms, rdcache_hits, rdcache_reads, rdcache_kb); }
        memlog(scene_name);
#ifdef BRO_TEXLOG
        texlog();
#endif
    }
    if (release) release(s);
}

#ifdef BRO_AUTOPAD
/* Emulator test only: on the world map, start the next territory's mission as if the helicopter had just arrived. */
void scenelog_enter_mission(void) {
    typedef void *(*fv)(void *); typedef void *(*fn)(void *, const char *); typedef void *(*fcn)(void *, const char *, const char *);
    typedef void *(*fm)(void *, const char *, int); typedef void *(*fi)(void *, void *, void **, void **); typedef void *(*fvt)(void *, void *);
#ifndef BRO_TERR
#define BRO_TERR 0
#endif
    static unsigned at = BRO_TERR;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
    void *img = M(fv, "mono_image_loaded")("Assembly-CSharp");
    if (!img) return;
    void *k = M(fcn, "mono_class_from_name")(img, "", "WorldMapController");
    void *fld = k ? M(fn, "mono_class_get_field_from_name")(k, "territories3D") : NULL;
    void *mt = k ? M(fm, "mono_class_get_method_from_name")(k, "TransportArriveAt", 1) : NULL;
    if (!fld || !mt) { l_warn("mission test: class %p field %p method %p", k, fld, mt); return; }
    void *arr = NULL, *exc = NULL;
    ((void (*)(void *, void *, void *)) so_symbol(&so_mod_mono, "mono_field_static_get_value"))(M(fvt, "mono_class_vtable")(((void *(*)(void)) so_symbol(&so_mod_mono, "mono_domain_get"))(), k), fld, &arr);
    unsigned n = arr ? ((unsigned *) arr)[3] : 0;
    if (!n) { l_warn("mission test: no territory yet"); return; }
#ifdef BRO_CAMP
    void *cf = M(fn, "mono_class_get_field_from_name")(k, "CheatForcedMission");
    void *dom = ((void *(*)(void)) so_symbol(&so_mod_mono, "mono_domain_get"))();
    static const char *const camps[] = { BRO_CAMP }; static unsigned ci;
    void *str = M(fn, "mono_string_new")(dom, camps[ci % (sizeof camps / sizeof *camps)]);
    if (cf) { ((void (*)(void *, void *, void *)) so_symbol(&so_mod_mono, "mono_field_static_set_value"))(M(fvt, "mono_class_vtable")(dom, k), cf, str); l_info("mission test: campaign %s", camps[ci % (sizeof camps / sizeof *camps)]); }
    ci++; at = 0;
#endif
    void *arg[1] = { ((void **) arr)[4 + at % n] };
    l_info("mission test: territory %u of %u", at % n, n);
    at++;
    M(fi, "mono_runtime_invoke")(mt, NULL, arg, &exc);
    if (exc) l_warn("mission test: exception");
}
#ifdef BRO_RESTART
/* What "restart level" of the pause menu does, without going through the menu. */
void scenelog_restart(void) {
    typedef void *(*fv)(void *); typedef void *(*fcn)(void *, const char *, const char *); typedef void *(*fm)(void *, const char *, int); typedef void *(*fi)(void *, void *, void **, void **);
    void *img = M(fv, "mono_image_loaded")("Assembly-CSharp"), *k = img ? M(fcn, "mono_class_from_name")(img, "", "GameModeController") : NULL, *m = k ? M(fm, "mono_class_get_method_from_name")(k, "RestartLevel", 0) : NULL, *exc = NULL;
    if (m) M(fi, "mono_runtime_invoke")(m, NULL, NULL, &exc);
    l_info("restart test: %s%s", m ? "asked" : "not found", exc ? ", exception" : "");
}
#endif
#ifdef BRO_ARCADE
/* The arcade campaign: chosen in the main menu as a player would. */
void scenelog_arcade(void) {
    typedef void *(*fv)(void *); typedef void *(*f2)(void *, void *); typedef void *(*fcn)(void *, const char *, const char *); typedef void *(*fm)(void *, const char *, int); typedef void *(*fi)(void *, void *, void **, void **);
    void *img = M(fv, "mono_image_loaded")("Assembly-CSharp"), *core = M(fv, "mono_image_loaded")("UnityEngine.CoreModule"), *exc = NULL; fi inv = M(fi, "mono_runtime_invoke");
    void *k = M(fcn, "mono_class_from_name")(img, "", "MainMenu"), *co = M(fcn, "mono_class_from_name")(core, "UnityEngine", "Object");
    void *start = k ? M(fm, "mono_class_get_method_from_name")(k, "StartArcade", 0) : NULL, *find = M(fm, "mono_class_get_method_from_name")(co, "FindObjectsOfType", 1);
    if (!start || !find) { l_warn("arcade test: not found"); return; }
    void *a[1] = { M(f2, "mono_type_get_object")(((void *(*)(void)) so_symbol(&so_mod_mono, "mono_domain_get"))(), M(fv, "mono_class_get_type")(k)) };
    uint32_t *all = inv(find, NULL, a, &exc);
    if (!all || exc || !all[3]) { l_warn("arcade test: no menu yet"); return; }
    inv(start, ((void **) (all + 4))[0], NULL, &exc); l_info("arcade test: started%s", exc ? ", exception" : "");
    void *ls = M(fcn, "mono_class_from_name")(img, "", "LevelSelectionController"), *set = ls ? M(fm, "mono_class_get_method_from_name")(ls, "set_CurrentLevelNum", 1) : NULL; int level = BRO_ARCADE; void *b[1] = { &level };
    if (set && level > 0) { inv(set, NULL, b, &exc); l_info("arcade test: level %d%s", level, exc ? ", exception" : ""); } else l_info("arcade test: first level");
}
#endif
#ifdef BRO_BOMBES
/* The bombs of the Mammoth helicopter (HeavyShell), without waiting for it to drop them: MammothKopter.instance.bombProjectile, above the player. */
void scenelog_grenade(int n) {
    typedef void *(*fv)(void *); typedef void *(*fcn)(void *, const char *, const char *); typedef void *(*fm)(void *, const char *, int); typedef void *(*fi)(void *, void *, void **, void **);
    static void *spawn, *get, *get_pos, *f_bomb; static int said; fi inv = M(fi, "mono_runtime_invoke"); void *exc = NULL, *bomb = NULL;
    if (!spawn) {
        void *img = M(fv, "mono_image_loaded")("Assembly-CSharp"); fcn cl = M(fcn, "mono_class_from_name"); fm me = M(fm, "mono_class_get_method_from_name");
        get = me(cl(img, "", "MammothKopter"), "get_Instance", 0); get_pos = me(cl(img, "", "HeroController"), "GetPlayerPosition", 1);
        f_bomb = M(void *(*)(void *, const char *), "mono_class_get_field_from_name")(cl(img, "", "Mookopter"), "bombProjectile"); spawn = me(cl(img, "", "ProjectileController"), "SpawnProjectileLocally", 7);
        if (!get || !get_pos || !f_bomb || !spawn) { l_warn("bomb test: %p %p %p %p", get, get_pos, f_bomb, spawn); spawn = NULL; return; }
    }
    void *k = inv(get, NULL, NULL, &exc); if (!k || exc) { if (!said++) l_warn("bomb test: no Mammoth in this level"); return; }
    M(void (*)(void *, void *, void *), "mono_field_get_value")(k, f_bomb, &bomb);
    int p = 0; void *a[1] = { &p }, *r = bomb ? inv(get_pos, NULL, a, &exc) : NULL; if (!r || exc) { if (!said++) l_warn("bomb test: none"); return; }
    float *at = M(fv, "mono_object_unbox")(r);
    for (int i = 0; i < 4; i++) { float x = at[0] + 40 + 24 * i, y = at[1] + 190, xi = 20, yi = 0; int owner = -1; void *b[7] = { bomb, k, &x, &y, &xi, &yi, &owner }; inv(spawn, NULL, b, &exc); }
    if (said < 2) { said = 2; l_info("bomb test: first four%s", exc ? ", exception" : ""); }
    (void) n;
}
#elif defined(BRO_GRENADE)
/* A grenade as a grenadier throws it, above the player: Map.Instance.activeTheme.mookGrenadier.longFuseGrenade. */
void scenelog_grenade(int n) {
    typedef void *(*fv)(void *); typedef void *(*fcn)(void *, const char *, const char *); typedef void *(*fm)(void *, const char *, int); typedef void *(*fi)(void *, void *, void **, void **);
    static void *spawn, *get_map, *get_theme, *get_pos, *f_mook, *f_gren; fi inv = M(fi, "mono_runtime_invoke"); void *exc = NULL; static int said;
    if (!spawn) {
        void *img = M(fv, "mono_image_loaded")("Assembly-CSharp"); fcn cl = M(fcn, "mono_class_from_name"); fm me = M(fm, "mono_class_get_method_from_name"); void *(*fld)(void *, const char *) = M(void *(*)(void *, const char *), "mono_class_get_field_from_name");
        void *map = cl(img, "", "Map"); get_map = me(map, "get_Instance", 0); get_theme = me(map, "get_activeTheme", 0); get_pos = me(cl(img, "", "HeroController"), "GetPlayerPosition", 1);
        f_mook = fld(cl(img, "", "ThemeHolder"), "mookGrenadier"); f_gren = fld(cl(img, "", "MookGrenadier"), "longFuseGrenade"); spawn = me(cl(img, "", "ProjectileController"), "SpawnGrenadeOverNetwork", 10);
        l_info("grenade test: %p %p %p %p %p %p", get_map, get_theme, get_pos, f_mook, f_gren, spawn);
        if (!get_map || !get_theme || !get_pos || !f_mook || !f_gren || !spawn) { spawn = NULL; return; }
    }
    void (*val)(void *, void *, void *) = M(void (*)(void *, void *, void *), "mono_field_get_value"); void *map = inv(get_map, NULL, NULL, &exc), *theme = map && !exc ? inv(get_theme, map, NULL, &exc) : NULL, *mook = NULL, *gren = NULL;
    if (theme && !exc) val(theme, f_mook, &mook);
    if (mook) val(mook, f_gren, &gren);
    int p = 0; void *a[1] = { &p }, *r = gren ? inv(get_pos, NULL, a, &exc) : NULL;
    if (!r || exc) { if (!said++) l_warn("grenade test: none (map %p theme %p mook %p grenade %p)", map, theme, mook, gren); return; }
    float *at = M(fv, "mono_object_unbox")(r), x = at[0] + 60, y = at[1] + 60, rad = 0.001f, force = 0.011f, xi = n & 1 ? 130 : -130, yi = 130, life = 1; int owner = -1;
    void *b[10] = { gren, NULL, &x, &y, &rad, &force, &xi, &yi, &owner, &life }; inv(spawn, NULL, b, &exc);
    if (!said++) l_info("grenade test: first one at %d %d%s", (int) x, (int) y, exc ? ", exception" : "");
}
#endif
/* What is drawn? Visible renderers by material, shader, passes and by object name. */
void scenelog_census(void) {
    typedef void *(*fv)(void *); typedef void *(*f2)(void *, void *); typedef void *(*fcn)(void *, const char *, const char *); typedef void *(*fm)(void *, const char *, int); typedef void *(*fi)(void *, void *, void **, void **);
    void *img = M(fv, "mono_image_loaded")("UnityEngine.CoreModule"), *exc = NULL; fcn cl = M(fcn, "mono_class_from_name"); fm me = M(fm, "mono_class_get_method_from_name"); fi inv = M(fi, "mono_runtime_invoke"); fv unb = M(fv, "mono_object_unbox");
    void *co = cl(img, "UnityEngine", "Object"), *cr = cl(img, "UnityEngine", "Renderer"), *cm = cl(img, "UnityEngine", "Material"), *cc = cl(img, "UnityEngine", "Component"), *cg = cl(img, "UnityEngine", "GameObject"), *cs = cl(img, "UnityEngine", "Shader"), *cq = cl(img, "UnityEngine", "QualitySettings");
    void *nm = me(co, "get_name", 0), *vis = me(cr, "get_isVisible", 0), *mat = me(cr, "get_sharedMaterial", 0), *sh = me(cm, "get_shader", 0), *pc = me(cm, "get_passCount", 0), *rq = me(cm, "get_renderQueue", 0), *go = me(cc, "get_gameObject", 0), *la = me(cg, "get_layer", 0);
    void *a[1] = { M(f2, "mono_type_get_object")(((void *(*)(void)) so_symbol(&so_mod_mono, "mono_domain_get"))(), M(fv, "mono_class_get_type")(cr)) }, *r;
    r = inv(me(cq, "get_pixelLightCount", 0), NULL, NULL, &exc); l_info("census: pixel lights %d", r ? *(int *) unb(r) : -1);
    uint32_t *all = inv(me(co, "FindObjectsOfType", 1), NULL, a, &exc);
    if (!all || exc) return;
    static struct { char t[150]; int n; } k[600]; int kn = 0, shown = 0; memset(k, 0, sizeof k);
    for (unsigned i = 0; i < all[3]; i++) {
        void *o = ((void **) (all + 4))[i]; r = inv(vis, o, NULL, &exc); if (exc || !r || !*(char *) unb(r)) { exc = NULL; continue; }
        shown++;
        void *g = inv(go, o, NULL, &exc), *m = inv(mat, o, NULL, &exc); if (!g) continue;
        char t[2][150]; int layer = *(int *) unb(inv(la, g, NULL, &exc));
        char *gn = M(fv, "mono_string_to_utf8")(inv(nm, g, NULL, &exc)); snprintf(t[0], 150, "object: layer %d %s", layer, gn);
        if (m && ((uint32_t *) m)[2]) {
            void *s = inv(sh, m, NULL, &exc);
            snprintf(t[1], 150, "material: %s | %s | passes %d queue %d layer %d", (char *) M(fv, "mono_string_to_utf8")(inv(nm, m, NULL, &exc)), s ? (char *) M(fv, "mono_string_to_utf8")(inv(nm, s, NULL, &exc)) : "?", *(int *) unb(inv(pc, m, NULL, &exc)), *(int *) unb(inv(rq, m, NULL, &exc)), layer);
        } else strcpy(t[1], "material: none");
        for (int j = 0; j < 2; j++) { int q = 0; while (q < kn && strcmp(k[q].t, t[j])) q++; if (q < 600) { if (q == kn) { kn++; strcpy(k[q].t, t[j]); } k[q].n++; } }
    }
    (void) cs; l_info("census: %d renderers, %d visible", (int) all[3], shown);
    for (int q = 0; q < kn; q++) if (k[q].n > 1 || k[q].t[0] == 'm') l_info("census: %4d %s", k[q].n, k[q].t);
}
/* File adresse.txt: which C# method lies at this address (a crash of an earlier run of the same build: the places are the same)? */
static void compiled(void *p, void *m, int r) {
    (void) p; (void) r; static unsigned at; if (!at) { FILE *f = fopen("ux0:data/broforce/adresse.txt", "r"); if (f) { if (fscanf(f, "%x", &at) != 1) at = 1; fclose(f); } }
    if (!strcmp(scene_name, "Test Evan2") || !strncmp(scene_name, "Mission", 7)) l_info("compiled: %s", ((char *(*)(void *, int)) so_symbol(&so_mod_mono, "mono_method_full_name"))(m, 1));
}
void scenelog_address(void) {
    static int prof; if (!prof) { prof = 1; FILE *f = fopen("ux0:data/broforce/adresse.txt", "r"); if (f) { fclose(f);
        ((void (*)(void *, void *)) so_symbol(&so_mod_mono, "mono_profiler_install"))(NULL, NULL); ((void (*)(void *, void *)) so_symbol(&so_mod_mono, "mono_profiler_install_jit_compile"))(NULL, (void *) compiled);
        ((void (*)(int)) so_symbol(&so_mod_mono, "mono_profiler_set_events"))(1 << 4); } }
    static uint32_t at; static int on = -1; extern volatile unsigned pthr_frames;
    if (on < 0) { FILE *f = fopen("ux0:data/broforce/adresse.txt", "r"); on = f && fscanf(f, "%x", (unsigned *) &at) == 1; if (f) fclose(f); }
    if (on < 1) return;
    void *(*find)(void *, void *) = (void *(*)(void *, void *)) so_symbol(&so_mod_mono, "mono_jit_info_table_find"), *(*of)(void *) = (void *(*)(void *)) so_symbol(&so_mod_mono, "mono_jit_info_get_method"), *(*start)(void *) = (void *(*)(void *)) so_symbol(&so_mod_mono, "mono_jit_info_get_code_start");
    void *ji = find && of ? find(((void *(*)(void)) so_symbol(&so_mod_mono, "mono_domain_get"))(), (void *) (uintptr_t) at) : NULL; if (!ji) return;
    on = 0; char *n = ((char *(*)(void *, int)) so_symbol(&so_mod_mono, "mono_method_full_name"))(of(ji), 1); uint32_t *c = (uint32_t *) (uintptr_t) (at & ~3u);
    l_info("address %08x: %s + 0x%x, in %s, image %u", (unsigned) at, n ? n : "?", (unsigned) (at - (uint32_t) (uintptr_t) (start ? start(ji) : 0)), scene_name, pthr_frames);
    for (int i = -16; i < 8; i += 4) l_info("address:   %08x: %08x %08x %08x %08x", (unsigned) (uintptr_t) (c + i), (unsigned) c[i], (unsigned) c[i + 1], (unsigned) c[i + 2], (unsigned) c[i + 3]);
}
/* File heros.txt in the data folder: in play, free 620 prisoners as the game counts them, see who is unlocked, then play every hero for 130 images. Then the same count at the next start. */
static void *hero_call(void *k, const char *name, int n, void *o, void **a) {
    void *m = NULL, *exc = NULL;
    for (; k && !m; k = ((void *(*)(void *)) so_symbol(&so_mod_mono, "mono_class_get_parent"))(k)) m = ((void *(*)(void *, const char *, int)) so_symbol(&so_mod_mono, "mono_class_get_method_from_name"))(k, name, n);
    if (!m) { l_warn("heroes: no method %s", name); return NULL; }
    void *r = ((void *(*)(void *, void *, void **, void **)) so_symbol(&so_mod_mono, "mono_runtime_invoke"))(m, o, a, &exc);
    if (exc) {
        void *none = NULL, *(*to_s)(void *, void **) = (void *(*)(void *, void **)) so_symbol(&so_mod_mono, "mono_object_to_string"), *str = to_s ? to_s(exc, &none) : NULL;
        char *t = str && !none ? ((char *(*)(void *)) so_symbol(&so_mod_mono, "mono_string_to_utf8"))(str) : NULL;
        l_warn("heroes: %s raised %s: %s", name, ((const char *(*)(void *)) so_symbol(&so_mod_mono, "mono_class_get_name"))(((void *(*)(void *)) so_symbol(&so_mod_mono, "mono_object_get_class"))(exc)), t ? t : "?");
    }
    return exc ? NULL : r;
}
void scenelog_heroes(unsigned in_level) {
    static int on = -1, counted, next, wait, from;
    if (on < 0) { FILE *f = fopen("ux0:data/broforce/heros.txt", "r"); on = f != NULL; if (f) { if (fscanf(f, "%d", &from) != 1) from = 0; fclose(f); } }
    if (!on) return;
    void *img = ((void *(*)(const char *)) so_symbol(&so_mod_mono, "mono_image_loaded"))("Assembly-CSharp"); if (!img) return;
    void *(*cl)(void *, const char *, const char *) = (void *(*)(void *, const char *, const char *)) so_symbol(&so_mod_mono, "mono_class_from_name");
    void *hu = cl(img, "", "HeroUnlockController"), *hc = cl(img, "", "HeroController"), *pp = cl(img, "", "PlayerProgress"); if (!hu || !hc || !pp) return;
    void *(*field)(void *, const char *) = (void *(*)(void *, const char *)) so_symbol(&so_mod_mono, "mono_class_get_field_from_name"); void (*get)(void *, void *, void *) = (void (*)(void *, void *, void *)) so_symbol(&so_mod_mono, "mono_field_get_value");
    /* only looked at: asking the game for it too early would make it start from nothing */
    void *prog = NULL, *f = field(pp, "instance"), *vt0 = ((void *(*)(void *, void *)) so_symbol(&so_mod_mono, "mono_class_vtable"))(((void *(*)(void)) so_symbol(&so_mod_mono, "mono_domain_get"))(), pp);
    if (f && vt0) ((void (*)(void *, void *, void *)) so_symbol(&so_mod_mono, "mono_field_static_get_value"))(vt0, f, &prog);
    if (!prog) return;
    int freed = -1; uint32_t *list = NULL, *yet = NULL; f = field(pp, "freedBros"); if (f) get(prog, f, &freed);
    if ((f = field(pp, "unlockedHeroes"))) get(prog, f, &list);
    if ((f = field(pp, "yetToBePlayedUnlockedHeroes"))) get(prog, f, &yet);
#define SHOW(t) l_info("heroes: %s: %d freed, %u unlocked, %u not played yet", t, freed, list ? (unsigned) list[3] : 0, yet ? (unsigned) yet[3] : 0)
    if (!counted && !strcmp(scene_name, "MainMenu")) {
        counted = 1; SHOW("at the menu");
        void *io = cl(img, "", "FileIO"), *again = io ? hero_call(io, "LoadProgress", 0, NULL, NULL) : NULL; int fr = -1;
        if (again && (f = field(pp, "freedBros"))) get(again, f, &fr);
        l_info("heroes: the file read again: %s, %d freed", again ? "yes" : "nothing", fr);
    }
    if (in_level < 200 || strncmp(scene_name, "Test", 4) || wait-- > 0) return;
    if (next == 0) {
        void *no[1] = { &(int) { 0 } };
        for (int i = 0; i < 620; i++) { hero_call(hu, "FreeBro", 0, NULL, NULL); if (i % 100 == 0) l_info("heroes: freed one more"); }
        hero_call(hu, "CheckFreedBrosUnlocks", 1, NULL, no);
        if ((f = field(pp, "freedBros"))) get(prog, f, &freed);
        SHOW("after 620 prisoners"); next = 1 + from; wait = 60; return;
    }
    static const char *const names[53] = { "Rambro", "Brommando", "BaBroracus", "BrodellWalker", "Blade", "McBrover", "Brononymous", "Brobocop", "BroDredd", "BroHard", "MadMaxBrotansky", "SnakeBroSkin", "Brominator", "IndianaBrones", "AshBrolliams", "Nebro", "BoondockBros", "Brochete", "BronanTheBrobarian", "EllenRipbro", "CherryBroling", "TimeBroVanDamme", "ColJamesBroddock", "BroniversalSoldier", "BroneyRoss", "LeeBroxmas", "BronnarJensen", "HaleTheBro", "TrentBroser", "Broc", "TollBroad", "TheBrode", "BroMax", "DoubleBroSeven", "Predabro", "TheBrofessional", "BrondleFly", "BroveHeart", "TheBrocketeer", "TankBro", "Broden", "TheBrolander", "BroLee", "DirtyHarry", "CaseyBroback", "Xebro", "ScorpionBro", "Broffy", "Desperabro", "BroGummer", "ChevBrolios", "DemolitionBro", "Final" };
    if (next > 53) { if (next == 54) { SHOW("all played"); next++; } return; }
    int player = 0, type = next - 1; next++; wait = 130;
    l_info("heroes: ===== %d %s", type, names[type]);
    void *a2[2] = { &player, &type };
    hero_call(hc, "ChangeBro", 2, NULL, a2);
    /* and nobody may kill him */
    void *vt = ((void *(*)(void *, void *)) so_symbol(&so_mod_mono, "mono_class_vtable"))(((void *(*)(void)) so_symbol(&so_mod_mono, "mono_domain_get"))(), hc), *arr = NULL; f = field(hc, "players");
    if (f) ((void (*)(void *, void *, void *)) so_symbol(&so_mod_mono, "mono_field_static_get_value"))(vt, f, &arr);
    void *pl = arr ? ((void **) arr)[4] : NULL, *ch = NULL; void *(*cls)(void *) = (void *(*)(void *)) so_symbol(&so_mod_mono, "mono_object_get_class");
    if (pl && (f = field(cls(pl), "_character"))) get(pl, f, &ch); else if (pl) l_warn("heroes: no field character");
    static void *before; if (ch && ch == before) { next--; wait = 60; l_info("heroes: refused (dying, or the level ends), again in a moment"); return; }
    before = ch;
    if (ch) { float t = 1e6f; int no = 0; void *b[3] = { &t, &no, &no }; hero_call(cls(ch), "SetInvulnerable", 3, ch, b); l_info("heroes: now %s", ((const char *(*)(void *)) so_symbol(&so_mod_mono, "mono_class_get_name"))(cls(ch))); } else l_warn("heroes: nobody there");
}
/* Win the current level the way the game's helicopter does. */
void scenelog_win(void) {
    typedef void *(*fv)(void *); typedef void *(*fcn)(void *, const char *, const char *); typedef void *(*fm)(void *, const char *, int); typedef void *(*fi)(void *, void *, void **, void **);
    void *img = M(fv, "mono_image_loaded")("Assembly-CSharp"), *k = img ? M(fcn, "mono_class_from_name")(img, "", "GameModeController") : NULL;
    void *mt = k ? M(fm, "mono_class_get_method_from_name")(k, "LevelFinish", 1) : NULL, *exc = NULL;
    int ok = 1 /* LevelResult.Success */; void *arg[1] = { &ok };
    if (!mt) { l_warn("win test: method missing"); return; }
    M(fi, "mono_runtime_invoke")(mt, NULL, arg, &exc);
    l_info("win test: level won in scene %s%s", scene_name, exc ? " (exception)" : "");
}
#endif
