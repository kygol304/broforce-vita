/*
 * Broforce, from NFH2Vita (MIT) — PS Vita so-loader port.
 * Phase 2: load libmono.so and libunity.so at fixed addresses, resolve every
 * import, patch the Android cacheflush path (P1) and run init arrays.
 */
#include "so_loader.h"
#include "config.h"
#include "reimpl/pthr.h"
#include "reimpl/lzcache.h"
#include "utils/logger.h"
#include "utils/paths.h"
#include "utils/scenelog.h"
#include "utils/memlog.h"
#include "utils/cleanup.h"
#include "utils/utils.h"

#include <psp2/kernel/clib.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <malloc.h>
#include <elf.h>

#include <kubridge/kubridge.h>

so_module so_mod_mono;
so_module so_mod_unity;

/* Defined in imports.c; resolves a module's undefined symbols against
 * libmono exports (for libunity) and then the dynlib table. */
extern void resolve_imports(so_module *mod);

/*
 * P1: mono_arch_flush_icache in this libmono build is the PLATFORM_ANDROID
 * branch (`svc #0` with r7=0xf0002) at libmono+0x10ef18. The SVC itself is
 * not patchable safely (no saved LR); instead the function entry at
 * libmono+0x10eed4 is hooked with so_util's ARM entry hook. The replacement
 * has the exact two-argument ABI (r0=code, r1=size).
 */
void nfh2_flush_icache(void *code, unsigned int size) {
#ifdef NFH2_VITA3K
    extern void jit_sync(void *p, size_t n);
    jit_sync(code, size);
#else
    kuKernelFlushCaches(code, size);
#endif
}

static int check_arm_elf(const char *path, char *errbuf, size_t errlen) {
    Elf32_Ehdr eh;
    FILE *f = fopen(game_file(path), "rb");
    if (!f) {
        snprintf(errbuf, errlen, "Cannot open %s", path);
        return -1;
    }
    size_t n = fread(&eh, 1, sizeof(eh), f);
    fclose(f);
    if (n != sizeof(eh) || memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0) {
        snprintf(errbuf, errlen, "%s is not an ELF file", path);
        return -1;
    }
    if (eh.e_ident[EI_CLASS] != ELFCLASS32 || eh.e_ident[EI_DATA] != ELFDATA2LSB ||
        eh.e_ident[EI_VERSION] != EV_CURRENT || eh.e_machine != EM_ARM ||
        eh.e_type != ET_DYN) {
        snprintf(errbuf, errlen,
                 "%s is not a 32-bit little-endian ARM shared object", path);
        return -1;
    }
    if (sizeof(Elf32_Ehdr) != 52) {
        snprintf(errbuf, errlen, "internal error: unexpected Elf32_Ehdr size");
        return -1;
    }
    return 0;
}

int so_loader_check_files(char *errbuf, size_t errlen) {
    const char *required[] = {
        MONO_SO_PATH,
        UNITY_SO_PATH,
        BASE_APK_PATH,
    };
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); i++) {
        if (!file_exists(game_file(required[i]))) {
            snprintf(errbuf, errlen,
                     "Missing file:\n%s\n\nCopy the game files to ux0:data/broforce/:\n"
                     " libmono.so, libunity.so,\n base.apk",
                     required[i]);
            return -1;
        }
    }
    return 0;
}

int so_loader_check_elf(const char *path, char *errbuf, size_t errlen) {
    int r = check_arm_elf(path, errbuf, errlen);
    if (r == 0)
        l_info("ELF check: %s ok", path);
    return r;
}

/* When the C# heap cannot grow by its usual step, the collector asks again for the bare minimum, often 64 KB, then collects
 * again for the next few objects: 25 collections in 3 s. The heap is full of holes, not full: try 512 and 128 KB first. */
static int gc_expand_small(uint32_t pages) {
    int (*expand)(uint32_t) = (int (*)(uint32_t)) (so_mod_mono.load_addr + 0x2b3458u);
    if (pages < 128 && expand(128)) return 1;
    if (pages < 32 && expand(32)) return 1;
    return expand(pages);
}

#ifdef BRO_HASHCHECK
/* Debug: eglib's g_hash_table_lookup_extended, with a report when an entry looks damaged. */
typedef struct hs { void *key, *value; struct hs *next; } hs;
typedef struct { unsigned (*hash)(const void *); int (*equal)(const void *, const void *); hs **table; int size, in_use; } ht;
static int bad_ptr(uintptr_t p) { return (p & 3) || p < 0x81000000u || p > 0xa0000000u; }
static int hash_lookup(ht *h, const void *key, void **ok, void **ov) {
    if (!h) return 0;
    unsigned i = h->hash(key) % (unsigned) h->size;
    int n = 0;
    for (hs *e = h->table[i]; e; e = e->next, n++) {
        int bad = bad_ptr((uintptr_t) e) ? 1 : ((uintptr_t) h->equal != so_mod_mono.load_addr + 0x2a45a0u && (uintptr_t) key > 0x10000 && (uintptr_t) e->key < 0x10000) ? 2 : 0;
        if (bad) {
            uint32_t *sp = __builtin_frame_address(0);
            char l[600]; int k = snprintf(l, sizeof l, "hash damaged (%d): table %p size %d in_use %d bucket %u #%d entry %p key %p wanted %p equal mono+%x hash mono+%x stack", bad, h, h->size, h->in_use, i, n, e, bad == 1 ? NULL : e->key, key,
                (unsigned) ((uintptr_t) h->equal - so_mod_mono.load_addr), (unsigned) ((uintptr_t) h->hash - so_mod_mono.load_addr));
            for (int a = 0, c = 0; a < 700 && c < 24; a++) if (sp[a] > so_mod_mono.text_base && sp[a] < so_mod_mono.text_base + so_mod_mono.text_size && !(sp[a] & 3) && (((uint32_t *) (uintptr_t) sp[a])[-1] & 0x0f000000) == 0x0b000000) { k += snprintf(l + k, sizeof l - k, " %x", (unsigned) (sp[a] - so_mod_mono.load_addr)); c++; }
            l_error("%s", l);
            /* the slot whose link is wrong, and the memory around it */
            hs **from = &h->table[i]; for (int q = 0; q < n; q++) from = &(*from)->next;
            uint32_t *w = (uint32_t *) ((uintptr_t) from & ~3u) - 24;
            for (int q = 0; q < 6; q++, w += 8)
                l_error("  %p: %08x %08x %08x %08x %08x %08x %08x %08x%s", w, (unsigned) w[0], (unsigned) w[1], (unsigned) w[2], (unsigned) w[3], (unsigned) w[4], (unsigned) w[5], (unsigned) w[6], (unsigned) w[7], q == 3 ? "  <- bad link first" : "");
            return 0;
        }
        if (h->equal(e->key, key)) { *ok = e->key; *ov = e->value; return 1; }
    }
    return 0;
}
#endif

static uint32_t *g_gc_divisor;
static int patch_flush_icache(void) {
    if (so_symbol(&so_mod_mono, "mono_bro_version")) {           /* ours: everything below is in its source */
        g_gc_divisor = *(uint32_t **) so_symbol(&so_mod_mono, "mono_bro_gc_divisor");
        l_info("libmono: optimised build"); { extern void loadtime_install(void); loadtime_install(); }
        return 0;
    }
    g_gc_divisor = (uint32_t *) (so_mod_mono.load_addr + 0x39e270u);
    /* Verify the known byte pattern before touching the SVC. libmono is
     * unmodified from APK 3.2.5; any other version is refused loudly. */
    const uintptr_t svc_addr = so_mod_mono.load_addr + 0x10ef18u;
    const uint32_t svc_word = *(volatile uint32_t *) svc_addr;
    if (svc_word != 0xef000000u) {
        l_error("jit: cacheflush patch refused at libmono+0x10ef18: "
                "expected 0xef000000, got 0x%08x (not the 2017.4.7f1 player?)",
                (unsigned) svc_word);
        return -1;
    }

    /* Also check the ARM function prologue at 0x10eed4 (push {r4,r7,fp}). */
    const uint32_t prologue = *(volatile uint32_t *) (so_mod_mono.load_addr + 0x10eed4u);
    if ((prologue & 0xffff0000u) != 0xe92d0000u) {
        l_error("jit: cacheflush hook refused at libmono+0x10eed4: "
                "unexpected prologue 0x%08x", (unsigned) prologue);
        return -1;
    }

    hook_arm(so_mod_mono.load_addr + 0x10eed4u, (uintptr_t) &nfh2_flush_icache);
    /* GC_collect_or_expand: the managed heap grows by at least 2048 pages (8 MB) each time, mostly left empty and never given
     * back. 512 pages (2 MB): same collections, only smaller steps. */
    static const struct { uint32_t at, was, word; } g[] = { { 0x2b38bcu, 0xe3530b02u, 0xe3530c02u }, { 0x2b3918u, 0xe3530b02u, 0xe3530c02u },
                                                            { 0x2b3934u, 0xe3a03b02u, 0xe3a03c02u } };
    for (unsigned i = 0; i < 3; i++) {
        uint32_t *at = (uint32_t *) (so_mod_mono.load_addr + g[i].at);
        if (*(volatile uint32_t *) at != g[i].was) { l_warn("gc step: unexpected code 0x%08x", (unsigned) *at); break; }
        sceClibMemcpy(at, &g[i].word, 4);
    }
    /* Its second request, "bl GC_expand_hp_inner", goes to gc_expand_small through a jump placed in the body of the function
     * replaced above. */
    uint32_t *call = (uint32_t *) (so_mod_mono.load_addr + 0x2b3954u), at = 0x10eee4u;
    uint32_t bl = 0xeb000000u | (((at - 0x2b3954u - 8) >> 2) & 0xffffffu);
    const uint32_t jump[2] = { 0xe51ff004u /* ldr pc, [pc, #-4] */, (uint32_t) (uintptr_t) &gc_expand_small };
    if (*(volatile uint32_t *) call == (0xeb000000u | (((0x2b3458u - 0x2b3954u - 8) >> 2) & 0xffffffu))) {
        sceClibMemcpy((void *) (so_mod_mono.load_addr + at), jump, sizeof jump);
        sceClibMemcpy(call, &bl, 4);
    } else l_warn("gc small step: unexpected code 0x%08x", (unsigned) *call);
#ifdef BRO_HASHCHECK
    hook_arm(so_mod_mono.load_addr + 0x2a37ecu, (uintptr_t) &hash_lookup);
#endif
    l_info("jit: patched cacheflush svc at libmono+0x10ef18");
    return 0;
}

/* SerializedType::CompareAgainstNewType. The bundles carry a description of every type; Unity only needs it when the
 * player's own layout differs (MonoScript, LightmapSettings, LightProbes, a few scripts). Once a type is found
 * identical its description is released: about 10 MB in a level. */
static void compare_type(uint32_t *t, void *tree) {
    int same = 0;
    if (t[11] && tree) {
        uint32_t a[2] = { (uint32_t) tree, 0 }, b[2] = { t[11], 0 };
        same = ((int (*)(void *, void *)) (so_mod_unity.load_addr + 0x886b34u))(a, b) == 1;
    }
    t[12] = same ? 0 : 1;
#ifdef BRO_TYPECHECK
    const uint32_t *r = (uint32_t *) t[0];
    l_info("type %s %d %s", r && r[2] ? (char *) r[2] : "?", r ? (int) r[5] : 0, same ? "same" : "DIFFERS");
#endif
    if (same) ((void (*)(void *)) (so_mod_unity.load_addr + 0x886a94u))(t);   /* ~SerializedType: frees t[11] only */
}

static void theme_forget(int which, const char *why);
static int g_failed_seen;                               /* refusals already dealt with, by letting go for one level */
static uint32_t *g_kept[2];                             /* the common objects and the scenery of the theme, see load_asset() */
/* SceneManager.LoadSceneAsync(name): the game goes through its "LoadingScreen" scene and loads the next level from there, but
 * the previous level's assets stay in memory: its resource manager keeps every asset ever loaded (themes, enemies, heroes) and
 * the call that empties it there is compiled out of the PC version ([Conditional("STREAM_ASSET_BUNDLES")]). Make that call:
 * it queues Resources.UnloadUnusedAssets(), which runs before the scene load and only frees what nothing refers to. */
int so_loader_after_unload;      /* frames left to log (main loop) */
static int unload_all_assets(void) {
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
    typedef void *(*f1)(const void *); typedef void *(*f2)(void *, const char *); typedef void *(*f3)(void *, const char *, const char *);
    void *gi = M(f1, "mono_image_loaded")("Assembly-CSharp"), *bi = M(f1, "mono_image_loaded")("BitCode.AssetManagement");
    void *gs = gi ? M(f3, "mono_class_from_name")(gi, "TFBGames.Systems", "GameSystems") : NULL;
    void *rm = bi ? M(f3, "mono_class_from_name")(bi, "BitCode.AssetManagement", "ResourceManager") : NULL;
    void *fld = gs ? M(f2, "mono_class_get_field_from_name")(gs, "ResourceManager") : NULL;
    void *mt = rm ? M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name")(rm, "UnloadAllAssets", 0) : NULL;
    if (!fld || !mt) { l_warn("UnloadAllAssets: field %p method %p", fld, mt); return 0; }
    void *obj = NULL, *exc = NULL, *dom = M(void *(*)(void), "mono_domain_get")();
    M(void (*)(void *, void *, void *), "mono_field_static_get_value")(M(void *(*)(void *, void *), "mono_class_vtable")(dom, gs), fld, &obj);
    if (!obj) return 0;
    M(void *(*)(void *, void *, void **, void **), "mono_runtime_invoke")(mt, obj, NULL, &exc);
    if (exc) l_warn("UnloadAllAssets: exception");
    return !exc;
#undef M
}
/* Map.Awake first loads the jungle theme whatever the level, then LoadArea, still in Awake, loads the right one: elsewhere than in
 * the jungle both stay in memory. Blank out "activeTheme = jungleThemeReference" in the method's bytecode before it is compiled. */
static void no_default_theme(void) {
    static int done;
    if (done) return;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
    void *img = M(void *(*)(const char *), "mono_image_loaded")("Assembly-CSharp");
    if (!img) return;
    done = 1;
    void *map = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(img, "", "Map");
    void *mt = map ? M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name")(map, "Awake", 0) : NULL;
    void *h = mt ? M(void *(*)(void *), "mono_method_get_header")(mt) : NULL;
    uint32_t size = 0, stack = 0, found = 0;
    uint8_t *il = h ? M(uint8_t *(*)(void *, uint32_t *, uint32_t *), "mono_method_header_get_code")(h, &size, &stack) : NULL;
    /* ldarg.0, ldarg.0, ldfld jungleThemeReference, call op_Implicit, call set_activeTheme */
    for (uint32_t i = 0; il && i + 17 <= size; i++) {
        if (il[i] != 0x02 || il[i + 1] != 0x02 || il[i + 2] != 0x7b || il[i + 7] != 0x28 || il[i + 12] != 0x28) continue;
        uint32_t tok; memcpy(&tok, il + i + 3, 4);
        void *f = M(void *(*)(void *, uint32_t), "mono_class_get_field")(map, tok);
        if (!f || strcmp(M(const char *(*)(void *), "mono_field_get_name")(f), "jungleThemeReference")) continue;
        memset(il + i, 0, 17); found++;                       /* nop */
    }
    if (found == 1) l_info("Map.Awake: default theme skipped"); else l_warn("Map.Awake: default theme found %u times", (unsigned) found);
#undef M
}
/* Registry.RegisterObject keeps the name of every object of the level twice, for the developers' screens: 47000 texts made while loading, and megabytes of
 * C# memory. "string.Empty + comp" becomes string.Empty. */
static void no_names(void) {
    static int done;
    if (done) return;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
    void *img = M(void *(*)(const char *), "mono_image_loaded")("Assembly-CSharp");
    if (!img) return;
    done = 1;
    void *k = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(img, "Networking", "Registry");
    if (!k) k = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(img, "", "Registry");
    void *mt = k ? M(void *(*)(void *, const char *, int), "mono_class_get_method_from_name")(k, "RegisterObject", 2) : NULL;
    void *h = mt ? M(void *(*)(void *), "mono_method_get_header")(mt) : NULL;
    uint32_t size = 0, stack = 0, found = 0;
    uint8_t *il = h ? M(uint8_t *(*)(void *, uint32_t *, uint32_t *), "mono_method_header_get_code")(h, &size, &stack) : NULL;
    for (uint32_t i = 0; il && i + 12 <= size; i++) {
        if (il[i] == 0x7e && il[i + 5] == 0x03 && il[i + 6] == 0x28) { memset(il + i + 5, 0, 6); found |= 1; }                      /* ldsfld Empty, ldarg.1, call Concat */
        else if (il[i] == 0x03 && il[i + 1] == 0x7e && il[i + 6] == 0x28) { il[i] = 0; memset(il + i + 6, 0, 5); found |= 2; }      /* ldarg.1, ldsfld Empty, call Concat */
    }
    if (found == 3) l_info("Registry: without the names"); else l_warn("Registry: names found %u (method %p, %u bytes)", (unsigned) found, mt, (unsigned) size);
#undef M
}
int effects_step(void) {
    static int step;
    if (!step) {
        step = 4; FILE *f = fopen(DATA_PATH "particules.txt", "r");
        if (f) { if (fscanf(f, "%d", &step) != 1 || step < 1 || step > 8) step = 4; fclose(f); }
    }
    return step;
}
/* Fewer particles, pieces of debris and drops of blood: the loops that throw them ("for (i = 0; i < count; i++)" in EffectsController) step by more than one.
 * One stays one. File particules.txt: 1 = as in the original, up to 8. */
static void fewer_effects(void) {
    static int done;
    if (done) return;
#define M(t, n) ((t) so_symbol(&so_mod_mono, n))
    void *img = M(void *(*)(const char *), "mono_image_loaded")("Assembly-CSharp");
    if (!img) return;
    done = 1;
    int step = effects_step(), loops = 0;
    void *k = M(void *(*)(void *, const char *, const char *), "mono_class_from_name")(img, "", "EffectsController"), *it = NULL, *mt;
    while (k && step > 1 && (mt = M(void *(*)(void *, void **), "mono_class_get_methods")(k, &it))) {
        const char *n = M(const char *(*)(void *), "mono_method_get_name")(mt);
        int s = strncmp(n, "Create", 6) ? 0 : strstr(n, "Particles") || strstr(n, "Spark") || strstr(n, "Blood") || !strcmp(n, "CreateFire") || strstr(n, "Bubbles") ? step
              : strstr(n, "Shrapnel") && !strstr(n, "Star") ? (step > 3 ? 3 : 2) : strstr(n, "Gibs") ? (step > 3 ? 2 : 0) : 0;
        void *h = s ? M(void *(*)(void *), "mono_method_get_header")(mt) : NULL;
        uint32_t size = 0, stack = 0;
        uint8_t *il = h ? M(uint8_t *(*)(void *, uint32_t *, uint32_t *), "mono_method_header_get_code")(h, &size, &stack) : NULL;
        for (uint32_t i = 1; il && i + 3 < size; i++) {          /* ldloc i, ldc.i4.1, add, stloc i */
            if (il[i] != 0x17 || il[i + 1] != 0x58) continue;
            int from = il[i - 1] >= 0x06 && il[i - 1] <= 0x09 ? il[i - 1] - 0x06 : i > 1 && il[i - 2] == 0x11 ? il[i - 1] : -1;
            int into = il[i + 2] >= 0x0a && il[i + 2] <= 0x0d ? il[i + 2] - 0x0a : il[i + 2] == 0x13 ? il[i + 3] : -2;
            if (from == into) { il[i] = (uint8_t) (0x16 + s); loops++; }       /* ldc.i4.s */
        }
    }
    l_info("effects: %d loops, one particle in %d", loops, step);
#undef M
}
/* The C# heap grows by a third before it collects (GC_free_space_divisor = 3) and never gives anything back: loading a level left
 * 20 MB of it empty. Collect more often while loading only; in play the pauses would be felt. */
static void gc_divisor(uint32_t v) {
    uint32_t *d = g_gc_divisor;
    if (!d) return;
    if (*d == 3 || *d == 4 || *d == 6 || *d == 10) *d = v; else l_warn("GC divisor: unexpected value %u", (unsigned) *d);
}
/* GarbageCollectSharedAssets runs by itself after each scene load. After ours, made just before the load, it finds nothing and costs
 * 12 MB of temporary tables at the worst moment (old assets, new level) plus its time. Let ours pass and skip the next one. */
static void (*g_unity_gc)(int);
static int g_gc_state;                                  /* 2: ours is queued, 1: skip the next one */
int level_running(void);
static int asked_for_a_level(void), asked_for_the_loading_screen(void);
static char g_asked[24];
static unsigned g_level_from;                          /* the image at which the running level was first seen, 0 outside */
static void unity_gc(int arg) {
    /* A hero's introduction is a small scene added to the running level, after which Unity looks for unused assets: the game stopped 1.5 s, for nothing
     * worth it. The clean-up between levels does it. Not for ever, in case a long level fills the memory. */
    static unsigned level, skipped;
    if (level != g_level_from) { level = g_level_from; skipped = 0; }
    if (g_gc_state == 0 && g_level_from && pthr_frames > g_level_from + 60 && skipped < 4) { skipped++; l_info("unused assets: not in the middle of a level"); return; }
    /* Right after the first level has been built: 1.6 s on the console for the few megabytes the menus left. The next change of level frees them. */
    if (g_gc_state == 0 && !g_level_from && asked_for_a_level() && (unsigned) mallinfo().uordblks - lzcache_size() < 215u * 1024 * 1024) { gc_divisor(3); l_info("unused assets: left for later"); return; }
    /* End of a level: the loading screen comes first, then the next scene, whose own clean-up does the same work 0.3 s later (1.6 s each on the console). */
    if (g_gc_state == 0 && asked_for_the_loading_screen() && (unsigned) mallinfo().uordblks - lzcache_size() > 160u * 1024 * 1024) { l_info("unused assets: left to the next scene"); return; }
    if (g_gc_state == 1) { g_gc_state = 0; gc_divisor(3); l_info("unused assets: pass after the load skipped"); return; }
    if (g_gc_state == 2) g_gc_state = 1; else gc_divisor(3);
    uint64_t t = sceKernelGetProcessTimeWide();
    g_unity_gc(arg);
    l_info("unused assets: %u ms%s", (unsigned) ((sceKernelGetProcessTimeWide() - t) / 1000), g_gc_state == 1 ? " (between levels)" : "");
    /* The textures just deleted would wait a few frames for the GPU, up to 70 MB of them, while the next level is already loading
     * and finds no room for its own: the world map came out black. Nothing is being drawn here: release them now. */
    extern int g_draw_thread, vgl_mem_used[]; extern void vgl_release_deleted(void);
    if (g_draw_thread && sceKernelGetThreadId() == g_draw_thread) {
        gl_own();
        int before = vgl_mem_used[0] + vgl_mem_used[1] + vgl_mem_used[2] + vgl_mem_used[3];
        t = sceKernelGetProcessTimeWide();
        vgl_release_deleted();
        l_info("deleted textures: %d KB released in %u ms", (before - (vgl_mem_used[0] + vgl_mem_used[1] + vgl_mem_used[2] + vgl_mem_used[3])) / 1024, (unsigned) ((sceKernelGetProcessTimeWide() - t) / 1000));
        if (g_gc_state == 1) {      /* now or never: the next level takes all the room it finds */
            extern int vgl_top_up_surfaces(int); extern void heap_reserve(void);
            /* the map of the world and the menus need large pictures in one piece */
            if (strstr(g_asked, "Map3D") || strstr(g_asked, "Menu") || (unsigned) mallinfo().uordblks > 215u * 1024 * 1024) {       /* or, the heap being full, the engine itself */
                extern int vgl_compact_vram(size_t); uint64_t t1 = sceKernelGetProcessTimeWide(); int moved = vgl_compact_vram(6 * 1024 * 1024);
                if (moved) l_info("video memory: %d KB of textures moved in %u ms, %s", (moved < 0 ? -moved : moved) / 1024, (unsigned) ((sceKernelGetProcessTimeWide() - t1) / 1000), moved > 0 ? "6 MB in one piece" : "still in pieces");
            }
            heap_reserve();
            l_info("surfaces set aside: %d", vgl_top_up_surfaces(6));
        }
        gl_give();
    }
}
/* Drawing on a second core (Unity's "multithreaded rendering"): the game thread only writes down what to draw, Unity's own worker thread
 * makes the GL calls. Whatever else touches vitaGL from the game thread first asks Unity for the drawing (gl_own): it waits for the
 * worker to be done and keeps it aside until gl_give. */
#define MT_MARK DATA_PATH "demarrage.txt"
int g_mt, g_gfx_jobs;
void mt_start_ok(void) { if (g_mt) remove(MT_MARK); }
static int g_owned, g_gl_worker;
extern int g_draw_thread;
void gl_worker_here(void) { int t = sceKernelGetThreadId(); if (!g_mt || t == g_draw_thread || t == g_gl_worker) return;
    g_gl_worker = t;
    /* All threads had the same priority, and the game's one the lowest by one: cut off some 36 times per image in a level. These two
     * first; the third core stays for the others. */
    int a = sceKernelChangeThreadPriority(g_draw_thread, 0x80), b = sceKernelChangeThreadPriority(t, 0x82);
    l_info("priorities: game 0x%x, drawing 0x%x", (unsigned) a, (unsigned) b); }
int gl_here(void) {
    int t = sceKernelGetThreadId();
    if (!g_mt) return g_draw_thread && t == g_draw_thread;
    return t == g_draw_thread ? g_owned > 0 : t == g_gl_worker && !g_owned;
}
static void *gfx_device(void) { return ((void *(*)(void)) (so_mod_unity.load_addr + 0x4ef9ccu))(); }
void gl_own(void) {
    if (!g_mt || sceKernelGetThreadId() != g_draw_thread) return;
    ((void (*)(void *)) (so_mod_unity.load_addr + 0x541e50u))(gfx_device());
    g_owned++;
}
void gl_give(void) {
    if (!g_mt || sceKernelGetThreadId() != g_draw_thread) return;
    g_owned--;
    ((void (*)(void *)) (so_mod_unity.load_addr + 0x541f3cu))(gfx_device());
}
static void load_priority_high(void);
static int vgl_alloc_failed_now(void) { extern int vgl_alloc_failed, mmap_refused; return vgl_alloc_failed || mmap_refused; }
static char g_asked[24];                               /* the scene asked for last */
static void *(*g_load_scene)(void *, int, int, int);   /* the original, through a relay */
static void *load_scene_async(void *name, int index, int additive, int next_frame) {
    struct mallinfo m = mallinfo();
    m.uordblks -= (int) lzcache_size();                  /* given back when needed: not in use */
    if (name) {                                          /* a C# string */
        const uint32_t *str = name; unsigned n = str[2] < sizeof g_asked - 1 ? str[2] : sizeof g_asked - 1;
        for (unsigned i = 0; i < n; i++) g_asked[i] = (char) ((const uint16_t *) (str + 3))[i];
        g_asked[n] = 0;
    }
    no_default_theme(); fewer_effects(); no_names();
    if (!(additive & 0xff) && (strstr(g_asked, "Map3D") || strstr(g_asked, "Menu"))) { theme_forget(1, g_asked); theme_forget(0, g_asked); }
    /* Kept from one level to the next while there is room; let go for one level after a refusal. */
    if (!(additive & 0xff) && (g_kept[0] || g_kept[1])) {
        extern int vgl_ext_bytes, vgl_alloc_failed, mmap_refused; unsigned out = (unsigned) vgl_ext_bytes, used = (unsigned) m.uordblks / 1024;
        if (used > 243u * 1024 || vgl_alloc_failed + mmap_refused > g_failed_seen) {       /* let go, it is read again at the worst moment, with 5 MB buffers, and the level after takes 8 MB more */ l_info("theme: %u KB in use, %u KB of textures outside the graphics memory", used, out / 1024); theme_forget(1, "little memory"); theme_forget(0, "little memory"); }
    }
    if (!(additive & 0xff)) { extern int vgl_alloc_failed, mmap_refused; g_failed_seen = vgl_alloc_failed + mmap_refused; load_priority_high(); }
#ifdef BRO_ROOTS
    if ((unsigned) m.uordblks > 100u * 1024 * 1024) (void) 0;
#endif
    /* Leaving the briefing for the level: the briefing's pictures (some 20 MB) can wait for the end of the level when there is room for both (1.5 s on the console). */
    int room = 0;
    if (!(additive & 0xff) && !strncmp(scene_name, "MissionScreen", 13) && !vgl_alloc_failed_now()) {
        extern int vgl_mem_used[]; extern size_t vglMemTotal(int);
        int left = 0; for (int i = 0; i < 3; i++) left += (int) vglMemTotal(i) - vgl_mem_used[i];
        room = left > 60 * 1024 * 1024 && (unsigned) m.uordblks < 218u * 1024 * 1024;
        l_info("next scene: %d MB of graphics memory free, %d MB of the heap in use: %s", left >> 20, m.uordblks >> 20, room ? "the briefing stays for now" : "cleaning first");
        if (room) g_gc_state = 1;
    }
    if (!(additive & 0xff) && !(next_frame & 0xff) && !room && (unsigned) m.uordblks > 150u * 1024 * 1024) {
        void (*collect)(int) = (void (*)(int)) so_symbol(&so_mod_mono, "mono_gc_collect");
        unsigned (*hs)(void) = (unsigned (*)(void)) so_symbol(&so_mod_mono, "mono_gc_get_heap_size"), (*us)(void) = (unsigned (*)(void)) so_symbol(&so_mod_mono, "mono_gc_get_used_size");
        unsigned before = us ? us() : 0;
        cleanup_statics(name);
        if (!unload_all_assets()) ((void *(*)(int)) (so_mod_unity.load_addr + 0x86a3e4u))(1);     /* CreateUnloadUnusedAssetsOperation */
        if (collect) collect(0);
#ifdef BRO_ROOTS
        cleanup_roots();
#endif
        l_info("next scene: unloading what the previous one left (%u KB in use; mono heap %u KB, used %u then %u KB)", (unsigned) m.uordblks / 1024,
               hs ? hs() / 1024 : 0, before / 1024, us ? us() / 1024 : 0);
        so_loader_after_unload = 4;
        if (g_unity_gc) g_gc_state = 2;
    }
    if (!(additive & 0xff) && !(next_frame & 0xff) && (unsigned) m.uordblks > 100u * 1024 * 1024) {
        /* from the second level on, the C# memory is already as large as a level needs: fewer passes to fill it again (8 of them, 1.4 s on the console) */
        unsigned (*hs)(void) = (unsigned (*)(void)) so_symbol(&so_mod_mono, "mono_gc_get_heap_size");
        /* and once it is that large, collecting early saves nothing: ten passes, 2.8 s, for each level (console, 27/12). put_off() watches over what is left. */
        gc_divisor(hs && hs() >= 44u * 1024 * 1024 ? 3 : (unsigned) m.uordblks > 215u * 1024 * 1024 ? 10 : hs && hs() >= 36u * 1024 * 1024 ? 4 : 6);
    }      /* after a heavy level: as little empty room as possible, for more passes */
    return g_load_scene(name, index, additive, next_frame);
}

/* Every ray cast first brings the colliders to where their objects are now (PhysicsManager::SyncTransforms): some 600 times per image in a level, 6 ms
 * on the console, nearly always for nothing. In play: once every 12 ms at most, and at once when an object has just been created. Not
 * while a level is being built, where objects are placed one after the other with ray casts. */
static void (*g_sync)(void *);
#define SYNC_EVERY 12000                                /* microseconds: the scripts of an image on the console, more or less */
static volatile int g_new_object;
static void sync_transforms(void *physics) {
    uint32_t from = (uint32_t) (uintptr_t) __builtin_return_address(0) - (uint32_t) so_mod_unity.load_addr;
    static uint32_t last;
    uint32_t now = sceKernelGetProcessTimeLow();
    if (from > 0x4c1000u && from < 0x4c4930u && !g_new_object && g_level_from && pthr_frames > g_level_from + 60 && now - last < SYNC_EVERY) return;
    g_new_object = 0;
    g_sync(physics);
    { extern void rays_bodies_moved(void); rays_bodies_moved(); }
    last = sceKernelGetProcessTimeLow();
}
static void *(*g_clone[3])(void *, void *, void *, void *);
#ifdef BRO_CHRONO
/* what does the game make in play, and how long does it take? */
static struct { void *from; uint32_t n, us; char name[40]; } g_made[256];
static void *(*g_object_name)(void *);
static void made(void *from, uint32_t t0) {
    if (!g_level_from || pthr_frames < g_level_from + 160) return;
    uint32_t us = sceKernelGetProcessTimeLow() - t0; unsigned h = ((uintptr_t) from >> 3) % 256;
    for (int k = 0; k < 256 && g_made[h].from && g_made[h].from != from; k++) h = (h + 1) % 256;
    if (g_made[h].from != from) {
        g_made[h].from = from; g_made[h].n = g_made[h].us = 0; g_made[h].name[0] = 0;
        const uint32_t *w = g_object_name && from && ((void **) from)[2] ? g_object_name(from) : NULL;
        if (w) { int k = 0; for (; k < (int) w[2] && k < 39; k++) g_made[h].name[k] = (char) ((const uint16_t *) (w + 3))[k]; g_made[h].name[k] = 0; }
    }
    g_made[h].n++; g_made[h].us += us;
}
void made_log(unsigned frames) {
    uint32_t n = 0, us = 0; for (int i = 0; i < 256; i++) { n += g_made[i].n; us += g_made[i].us; }
    l_info("made in play: %u.%u objects per image, %u us", (unsigned) (n / frames), (unsigned) (n * 10 / frames % 10), (unsigned) (us / frames));
    for (int k = 0; k < 12; k++) { int b = 0; for (int i = 1; i < 256; i++) if (g_made[i].us > g_made[b].us) b = i; if (g_made[b].us / frames < 10) break;
        l_info("made in play: %4u us per image, %u times, %s", (unsigned) (g_made[b].us / frames), (unsigned) g_made[b].n, g_made[b].name); g_made[b].us = 0; }
    memset(g_made, 0, sizeof g_made);
}
#define MADE(call) uint32_t t0 = sceKernelGetProcessTimeLow(); void *r = call; made(a, t0);
#else
#define MADE(call) void *r = call;
#endif
/* GameObject.SetActive: asked 50 times per image, most often for what is already so. */
static void (*g_set_active)(void *, uint32_t); static uint32_t (*g_active_self)(void *);
unsigned active_asked, active_same; int active_as_before;
#ifdef BRO_CHRONO
static struct { char name[32]; uint32_t n, same, us; } g_act[128];
static void act_note(void *o, int same, uint32_t us, int value) {
    if (!level_running() || !g_object_name) return;
    const uint32_t *w = g_object_name(o); if (!w) return;
    char b[32]; int k = 0; for (; k < (int) w[2] && k < 30; k++) { char c = (char) ((const uint16_t *) (w + 3))[k]; if ((c >= '0' && c <= '9') || c == '(') break; b[k] = c; } b[k++] = value ? '+' : '-'; b[k] = 0;
    int i = 0; while (i < 127 && g_act[i].name[0] && strcmp(g_act[i].name, b)) i++;
    strcpy(g_act[i].name, b); g_act[i].n++; g_act[i].same += same; g_act[i].us += us;
}
void active_log(unsigned frames) {
    for (int k = 0; k < 14; k++) { int b = 0; for (int i = 1; i < 128; i++) if (g_act[i].us > g_act[b].us) b = i; if (g_act[b].us / frames < 2) break;
        l_info("active: %4u us per image, %u.%u times, %u already so, %s", (unsigned) (g_act[b].us / frames), (unsigned) (g_act[b].n / frames), (unsigned) (g_act[b].n * 10 / frames % 10), (unsigned) g_act[b].same, g_act[b].name); g_act[b].us = 0; }
    memset(g_act, 0, sizeof g_act);
}
#endif
static void set_active(void *self, uint32_t value) {
    int same = self && ((void **) self)[2] && g_active_self && (g_active_self(self) & 1) == (value & 1);
    active_asked++; active_same += same;
    if (same && !active_as_before) {
#ifdef BRO_CHRONO
        act_note(self, 1, 0, value & 1);
#endif
        return;
    }
#ifdef BRO_CHRONO
    uint32_t t = sceKernelGetProcessTimeLow(); g_set_active(self, value); act_note(self, same, sceKernelGetProcessTimeLow() - t, value & 1);
#else
    g_set_active(self, value);
#endif
}
static void *clone0(void *a, void *b, void *c, void *d) { MADE(g_clone[0](a, b, c, d)) g_new_object = 1; return r; }
static void *clone1(void *a, void *b, void *c, void *d) { MADE(g_clone[1](a, b, c, d)) g_new_object = 1; return r; }
static void *clone2(void *a, void *b, void *c, void *d) { MADE(g_clone[2](a, b, c, d)) g_new_object = 1; return r; }
/* how much of each image Unity may spend on what is being loaded: 0 low, 1 below normal, 2 normal (10 ms), 4 high (50 ms) */
static void (*g_load_priority)(int);
/* Every single particle of the game goes through one of these (smoke, trails, sparks, blood, dust): from particules.txt = 4 up, one in two, or one in three
 * from 6, and living a third less long. */
static void (*g_emit2)(void *, int); static void (*g_emit3)(void *, float *); static void (*g_emit_ps)(void *, void *, int);
unsigned effects_kept, effects_left;
static int spare(void) { static unsigned n; int k = effects_step(); if (k < 4) { effects_kept++; return 0; } if (++n % (k < 6 ? 2 : 3)) { effects_left++; return 1; } effects_kept++; return 0; }
static void emit2(void *self, int n) { int k = effects_step(); g_emit2(self, k < 4 || n < 2 ? n : (n + 1) / (k < 6 ? 2 : 3)); }
static void emit3(void *self, float *a) { if (spare()) return; if (effects_step() >= 4) a[7] *= 0.67f; g_emit3(self, a); }     /* position 0, velocity 3, size 6, energy 7 */
static void emit_ps(void *self, void *a, int n) { if (n == 1) { if (spare()) return; } else if (n > 1 && effects_step() >= 4) n = (n + 1) / (effects_step() < 6 ? 2 : 3); g_emit_ps(self, a, n); }
static void *(*g_main_camera)(void);
static void *main_camera(void) { extern void *cameras_main(void); void *c = g_main_camera(); return c ? c : cameras_main(); }
extern void merge_mesh_written(const uint32_t *);
static void (*g_mesh_array)(const uint32_t *, int, int, int, void *, int), (*g_mesh_indices)(const uint32_t *, int, int, void *, int, int, int), (*g_mesh_clear)(const uint32_t *, int);
/* Sprites are meshes of four corners, and the game writes their corners or their place in the picture again at each image, most often the same: Unity then copies
 * them, and sends the whole mesh to the graphics processor once more. What was last written is kept here, and the same again is ignored. */
unsigned meshes_all, meshes_same; int meshes_as_before;
static struct { uint32_t id; uint8_t channel, size; uint16_t age; uint32_t data[16]; } g_last[2048];
static unsigned last_at(uint32_t id, unsigned channel) { return ((id * 2654435761u) >> 21 ^ channel * 97u) & 2047u; }
static void mesh_forget(const uint32_t *m) {
    if (!m || !m[2]) return;
    uint32_t id = *(const uint32_t *) (uintptr_t) (m[2] + 4);
    for (unsigned c = 0; c < 9; c++) { unsigned h = last_at(id, c); if (g_last[h].id == id) g_last[h].id = 0; }
}
static void mesh_array(const uint32_t *m, int channel, int format, int dim, void *values, int n) {
    const uint32_t *v = values;
    if (m && m[2] && v && format == 0 && n == 4 && dim >= 2 && dim <= 4 && (unsigned) channel < 9 && v[3] >= 4) {
        uint32_t id = *(const uint32_t *) (uintptr_t) (m[2] + 4), size = 16u * (unsigned) dim; unsigned h = last_at(id, (unsigned) channel);
        meshes_all++;
        if (g_last[h].id == id && g_last[h].channel == channel && g_last[h].size == size && !memcmp(g_last[h].data, v + 4, size)) { meshes_same++; if (!meshes_as_before) return; }
        g_last[h].id = id; g_last[h].channel = (uint8_t) channel; g_last[h].age = 0; g_last[h].size = (uint8_t) size; memcpy(g_last[h].data, v + 4, size);
    } else mesh_forget(m);
    merge_mesh_written(m); g_mesh_array(m, channel, format, dim, values, n);
}
static void (*g_mesh_bounds)(const uint32_t *);
static void mesh_bounds(const uint32_t *m) {                    /* age 1: already computed for these corners */
    if (m && m[2] && !meshes_as_before) {
        uint32_t id = *(const uint32_t *) (uintptr_t) (m[2] + 4); unsigned h = last_at(id, 0);
        if (g_last[h].id == id && g_last[h].channel == 0) { if (g_last[h].age) return; g_last[h].age = 1; }
    }
    g_mesh_bounds(m);
}
static void (*g_mesh_set_bounds)(const uint32_t *, const void *);
static void mesh_set_bounds(const uint32_t *m, const void *b) { mesh_forget(m); g_mesh_set_bounds(m, b); }
static void mesh_indices(const uint32_t *m, int a, int b, void *c, int d, int e, int f) { mesh_forget(m); merge_mesh_written(m); g_mesh_indices(m, a, b, c, d, e, f); }
static void mesh_clear(const uint32_t *m, int a) { mesh_forget(m); merge_mesh_written(m); g_mesh_clear(m, a); }
static void (*g_add_icall)(const char *, const void *);
extern void *(*idle_get_transform)(void *); extern void (*idle_get_position)(void *, void *), (*idle_set_position)(void *, const void *); extern float idle_time_scale;
static float (*g_delta_time)(void);
static float delta_time(void) { return g_delta_time() * idle_time_scale; }
/* Two large assets are read again from the card and put together again for every level, though most often the same: the pieces of the scenery of the current theme
 * and those common to all of them, 36 MB in 1500 reads. They are marked "not to be unloaded", which holds for all they refer to. The theme goes back to normal
 * when another one is asked for, or on the way to the map or to the menus. File ux0:data/broforce/themes.txt: as in the original. */
static void *(*g_load_asset)(void *, void *, void *);
static void (*g_hide_flags)(void *, int);
static char g_kept_name[40];
static void theme_forget(int which, const char *why) {
    if (!g_kept[which]) return;
    if (g_kept[which][2]) g_hide_flags(g_kept[which], 0);
    g_kept[which] = NULL;
    l_info("theme: %s may go (%s)", which ? g_kept_name : "common objects", why);
}
static void *load_asset(void *bundle, void *name, void *type) {
    static int off = -1; static uint32_t handles[2];
    if (off < 0) { FILE *f = fopen(DATA_PATH "themes.txt", "r"); off = f != NULL; if (f) fclose(f); }
    char b[100]; const uint32_t *w = name; int k = 0; const uint16_t *c = (const uint16_t *) (w + 3); for (; w && k < (int) w[2] && k < 99; k++) b[k] = (char) c[k];
    b[k] = 0;
    extern int vgl_alloc_failed, mmap_refused;
    int which = off || !g_hide_flags || vgl_alloc_failed + mmap_refused > g_failed_seen + 8 ? -1 : !strncmp(b, "Themeholder", 11) ? 1 : !strcmp(b, "SharedThemeObjectsHolder") ? 0 : -1;
    if (which == 1 && strcmp(b, g_kept_name)) theme_forget(1, "another one is needed");
    extern unsigned rd_kb, rd_calls; unsigned kb = rd_kb, n = rd_calls; uint32_t t = sceKernelGetProcessTimeLow();
    int big = !strncmp(b, "Themeholder", 11) || !strcmp(b, "SharedThemeObjectsHolder");
    if (which >= 0 && g_kept[0] && g_kept[1]) lzcache_drop("scenery and common objects still here");         /* hardly anything left to read: 2 blocks found again out of 400 */
    if (big && (which < 0 || !g_kept[which])) lzcache_ahead(b);
    { extern void loadtime_log(const char *); if (which >= 0) loadtime_log("before the asset"); }
    if (big) lzcache_ahead_begin(b);
    uint32_t *r = g_load_asset(bundle, name, type); if (big) lzcache_ahead_end(b); t = sceKernelGetProcessTimeLow() - t;
    if (which == 1 && r && !g_kept[0] && t > 200000) lzcache_ahead("SharedThemeObjectsHolder");       /* asked for next, when the scenery itself was not there yet (campaigns: both came with the briefing) */
    { extern void loadtime_log(const char *); if (which >= 0) loadtime_log(b); }
    if (t > 40000 || which >= 0) l_info("asset: %s: %u ms, %u KB in %u reads", b, (unsigned) t / 1000, rd_kb - kb, rd_calls - n);
    if (which >= 0 && r && r[2] && g_kept[which] != r) {
        g_hide_flags(r, 32);                                         /* DontUnloadUnusedAsset */
        if (handles[which]) ((void (*)(uint32_t)) so_symbol(&so_mod_mono, "mono_gchandle_free"))(handles[which]);
        handles[which] = ((uint32_t (*)(void *, int)) so_symbol(&so_mod_mono, "mono_gchandle_new"))(r, 1);
        g_kept[which] = r; if (which) strncpy(g_kept_name, b, sizeof g_kept_name - 1);
    }
    return r;
}
/* The physics run 50 times per second of play, twice per image here. The few scripts called along with them count the time that has passed: 30 times
 * per second is the same game. File ux0:data/broforce/physique.txt: as in the original. */
int physics_as_before;
static void (*g_set_fixed)(float); static float (*g_get_fixed)(void);
/* Unity keeps phones at 30 images per second unless the game says otherwise, and this one, made for computers, never does: the console waited two thirds of the time in
 * the menus. 60 there, the rate of the screen; 30 in play, held as steadily as possible, rather than anything between 25 and 45. File ux0:data/broforce/images.txt:
 * another number for the levels. */
static void (*g_set_rate)(int); static int (*g_get_rate)(void);
void frame_rate_frame(void) {
    static int play, was; static unsigned n;
    if (!play) { play = 30; FILE *f = fopen(DATA_PATH "images.txt", "r"); if (f) { if (fscanf(f, "%d", &play) != 1 || play < 20 || play > 60) play = 30; fclose(f); } }
    if (!scene_name[0] || !g_set_rate || !g_get_rate) return;
    /* The loading screens: Unity finishes one piece of its asynchronous loads per image, and the thread that reads them waits for it. At 60 images per second the console
     * waited more than half of the time (27/12: 8 s before the first level). As many images as possible, without waiting for the screen. */
    int fast = !strcmp(scene_name, "LoadingScreen"); { static int before; if (fast != before) { before = fast; extern void vglWaitVblankStart(unsigned char); vglWaitVblankStart(!fast); } }
    int want = fast ? 1000 : strncmp(scene_name, "Test", 4) ? 60 : play;
    if (want == was && n++ % 60) return;
    was = want;
    if (g_get_rate() != want) { l_info("images per second: at most %d instead of %d", want, g_get_rate()); g_set_rate(want); }
}
void physics_step_frame(void) {
    static int off = -1; static float was;
    if (off < 0) { FILE *f = fopen(DATA_PATH "physique.txt", "r"); off = f != NULL; if (f) fclose(f); }
    if (off || !g_set_fixed || !g_get_fixed || strncmp(scene_name, "Test", 4)) return;
    float now = g_get_fixed();
    if (!was) { was = now; l_info("physics: every %u us in the game", (unsigned) (now * 1e6f)); if (was < 0.015f || was > 0.03f) { off = 1; return; } }
    float want = physics_as_before ? was : 1.0f / 30;
    if (now < want - 1e-4f || now > want + 1e-4f) g_set_fixed(want);
}
static void add_icall(const char *name, const void *fn) {
    if (!strcmp(name, "UnityEngine.AssetBundle::LoadAsset_Internal")) { *(const void **) &g_load_asset = fn; fn = (const void *) load_asset; }
    if (!strcmp(name, "UnityEngine.Application::set_targetFrameRate")) *(const void **) &g_set_rate = fn;
    else if (!strcmp(name, "UnityEngine.Application::get_targetFrameRate")) *(const void **) &g_get_rate = fn;
    if (!strcmp(name, "UnityEngine.Time::set_fixedDeltaTime")) *(const void **) &g_set_fixed = fn;
    else if (!strcmp(name, "UnityEngine.Time::get_fixedDeltaTime")) *(const void **) &g_get_fixed = fn;
#ifdef BRO_CHRONO
    if (!strcmp(name, "UnityEngine.Object::get_name")) *(const void **) &g_object_name = fn;
#endif
    if (!strcmp(name, "UnityEngine.Object::set_hideFlags")) *(const void **) &g_hide_flags = fn;
    if (!strcmp(name, "UnityEngine.Component::get_transform")) *(const void **) &idle_get_transform = fn;
    else if (!strcmp(name, "UnityEngine.Transform::INTERNAL_get_position")) *(const void **) &idle_get_position = fn;
    else if (!strcmp(name, "UnityEngine.Transform::INTERNAL_set_position")) *(const void **) &idle_set_position = fn;
    else if (!strcmp(name, "UnityEngine.Time::get_deltaTime")) { extern float (*idle_delta_time)(void); *(const void **) &g_delta_time = fn; idle_delta_time = g_delta_time; fn = (const void *) delta_time; }
    static const struct { const char *n; void *(*f)(void *, void *, void *, void *); } w[3] = { { "UnityEngine.Object::INTERNAL_CALL_Internal_InstantiateSingle", clone0 },
        { "UnityEngine.Object::Internal_CloneSingle", clone1 }, { "UnityEngine.Object::Internal_CloneSingleWithParent", clone2 } };
    for (int i = 0; i < 3; i++) if (!strcmp(name, w[i].n)) { *(const void **) &g_clone[i] = fn; fn = (const void *) w[i].f; }
    { extern void *rays_entry, *rays_entry_test;
      if (!strcmp(name, "UnityEngine.Physics::INTERNAL_CALL_Internal_Raycast")) rays_entry = (void *) fn; else if (!strcmp(name, "UnityEngine.Physics::INTERNAL_CALL_Internal_RaycastTest")) rays_entry_test = (void *) fn; }
    if (!strcmp(name, "UnityEngine.GameObject::SetActive")) { *(const void **) &g_set_active = fn; fn = (const void *) set_active; }
    else if (!strcmp(name, "UnityEngine.GameObject::get_activeSelf")) *(const void **) &g_active_self = fn;
    if (!strcmp(name, "UnityEngine.Application::set_backgroundLoadingPriority")) *(const void **) &g_load_priority = fn;
    if (!strcmp(name, "UnityEngine.ParticleEmitter::Emit2")) { *(const void **) &g_emit2 = fn; fn = (const void *) emit2; }
    else if (!strcmp(name, "UnityEngine.ParticleEmitter::Emit3")) { *(const void **) &g_emit3 = fn; fn = (const void *) emit3; }
    else if (!strcmp(name, "UnityEngine.ParticleSystem::Internal_Emit")) { *(const void **) &g_emit_ps = fn; fn = (const void *) emit_ps; }
    if (!strcmp(name, "UnityEngine.Camera::get_main")) { *(const void **) &g_main_camera = fn; fn = (const void *) main_camera; }
    if (!strcmp(name, "UnityEngine.Mesh::SetArrayForChannelImpl")) { extern void (*short_mesh)(const uint32_t *, int, int, int, void *, int); *(const void **) &g_mesh_array = fn; fn = (const void *) mesh_array; short_mesh = mesh_array; }
    { extern int (*short_tex_w)(void *), (*short_tex_h)(void *); if (!strcmp(name, "UnityEngine.Texture::Internal_GetWidth")) *(const void **) &short_tex_w = fn; else if (!strcmp(name, "UnityEngine.Texture::Internal_GetHeight")) *(const void **) &short_tex_h = fn; }
    if (!strcmp(name, "UnityEngine.Mesh::RecalculateBoundsImpl")) { *(const void **) &g_mesh_bounds = fn; fn = (const void *) mesh_bounds; }
    else if (!strcmp(name, "UnityEngine.Mesh::set_bounds_Injected")) { *(const void **) &g_mesh_set_bounds = fn; fn = (const void *) mesh_set_bounds; }
    else if (!strcmp(name, "UnityEngine.Mesh::SetIndicesImpl")) { *(const void **) &g_mesh_indices = fn; fn = (const void *) mesh_indices; }
    else if (!strcmp(name, "UnityEngine.Mesh::ClearImpl")) { *(const void **) &g_mesh_clear = fn; fn = (const void *) mesh_clear; }
    { extern const void *music_icall(const char *, const void *); fn = music_icall(name, fn); }
    { extern const void *quick_wrap(const char *, const void *); fn = quick_wrap(name, fn); }
    { extern void quick_icall(const char *, const void *); quick_icall(name, fn); }
    g_add_icall(name, fn);
}
/* what libunity finds under a name of libmono */
void *mono_symbol_for_unity(const char *name, void *fn) {
    if (strcmp(name, "mono_add_internal_call")) return fn;
    g_add_icall = (void (*)(const char *, const void *)) fn;
    return (void *) add_icall;
}
static int asked_for_a_level(void) { return !strncmp(g_asked, "Test", 4); }
static int asked_for_the_loading_screen(void) { return !strcmp(g_asked, "LoadingScreen"); }
static void load_priority_high(void) { if (g_load_priority) g_load_priority(4); }
/* a frame has been drawn: is a level running? */
void level_watch(void) {
    int in = !strncmp(scene_name, "Test", 4) && !strncmp(g_asked, "Test", 4);
    if (!in) g_level_from = 0; else if (!g_level_from) { g_level_from = pthr_frames; lzcache_drop("level running"); if (g_load_priority) g_load_priority(2); }
}

/* RenderBufferManager::GetTempBuffer(RenderTextureDesc). The stars behind the main menu are computed for each pixel of the screen in 14 layers: 50 ms of the
 * graphics processor, 14 images a second. At half the width and height, 4 times fewer pixels, enlarged by the menu itself. */
typedef uint32_t W;
static void *(*g_temporary)(void *, W, W, W, W, W, W, W, W, W, W, W, W);
static void *get_temporary(void *manager, W w, W h, W samples, W a, W b, W format, W c, W d, W e, W f, W g, W i) {
    if (format == 4 /* RGB565 */ && w == 960 && h == 544 && (strstr(g_asked, "Menu") || strstr(g_asked, "Join"))) { w /= 2; h /= 2; }
    return g_temporary(manager, w, h, samples, a, b, format, c, d, e, f, g, i);
}
/* core::hash_map<int, Object*>::grow(), the table of all live objects (12 bytes a slot). Called when no slot is free, it always
 * doubles, though most slots may only hold the mark of a destroyed object: after a few levels it reaches 6 then 12 MB. When less
 * than half is really in use, rebuild it at the same size. t: nodes, mask (4 * (slots - 1)), live nodes, free slots. */
static void objects_grow(uint32_t *t) {
    static uint32_t placed[524288 / 32];
    uint32_t mask = t[1], slots = mask / 4 + 1, live = t[2];
    /* Up to 3/4 full once the table is 3 MB (Unity stops at 2/3): 6 MB more is worth a few longer searches. */
    int packed = slots >= 262144 && live < slots / 4 * 3;
#ifdef BRO_ROOTS
    static unsigned most = 165000; if (live > most) { most = live + 25000; cleanup_census("peak"); }
#endif
    if ((packed || (mask > 65536 && live * 2 < slots)) && slots <= 524288) {
        /* In place and without allocating: a second table in one piece is what the heap no longer has after a few levels.
         * Each entry goes to the first slot of its search that holds no entry already placed; whoever was there moves next. */
        uint32_t (*n)[3] = (uint32_t (*)[3]) t[0], k = 0;
        memset(placed, 0, slots / 8);
        for (uint32_t i = 0; i < slots; i++) if (n[i][0] == 0xfffffffeu) n[i][0] = 0xffffffffu;
        for (uint32_t i = 0; i < slots; i++) {
            if (n[i][0] == 0xffffffffu || (placed[i / 32] >> (i % 32) & 1)) continue;
            uint32_t e[3], o[3];
            memcpy(e, n[i], 12); n[i][0] = 0xffffffffu;
            for (;;) {
                uint32_t at = e[0] & mask, step = 4;          /* same probing as Unity's rehash (0x3eeb9c) */
                while (placed[at / 128] >> (at / 4 % 32) & 1) { at = (at + step) & mask; step += 4; }
                memcpy(o, n[at / 4], 12); memcpy(n[at / 4], e, 12);
                placed[at / 128] |= 1u << (at / 4 % 32); k++;
                if (o[0] == 0xffffffffu) break;
                memcpy(e, o, 12);
            }
        }
        if (k != live) l_warn("objects: %u counted, %u found", (unsigned) live, (unsigned) k);
        t[3] = (packed ? slots / 20 * 17 : (mask / 2 + 2) / 3) - live;     /* free slots left before the next call */
        return;
    }
    uint32_t to = mask ? 4 + 2 * mask : 252;
    /* The levels of the aliens hold 250000 objects and need 6 MB: to be had now, at the first level, rather than in one piece in a full memory. */
    if (slots == 131072) to = 524288 * 4 - 4;
    if (mask > 65536) l_info("objects: %u alive, table of %u -> %u KB", (unsigned) live, (unsigned) slots * 12 / 1024, (unsigned) (to / 4 + 1) * 12 / 1024);
    ((void (*)(uint32_t *, uint32_t)) (so_mod_unity.load_addr + 0x3eeab0u))(t, to);
}

/* Unity 2017.4.7f1 (libunity sha256 3e69c0ff...860fe), addresses from Unity's own symbol file. */
static int vsync_counter(void) { return -1; }     /* no Choreographer: Unity paces itself */
static double vsync_time(int interval) { (void) interval; return 0.0; }
static int display_dialog(const char *title, const char *text, const char *yes, const char *no) {
    (void) yes; (void) no;
    l_error("Unity dialog: %s: %s", title ? title : "", text ? text : "");
    return 1;
}
/* Its constructor waits for a message from Android's Choreographer thread. */
static void frame_time_tracker(void) { }
void moved_batch(uint32_t *job);
/* ProcessCameraIndexListIsNodeVisibleStep1(params, nodes, from, to, list): for every camera, every object of the level (32 bytes each) is looked at
 * to see whether the camera shows its layer. Same tests, in the same order of effect, without a call per object, and with the next ones already
 * on their way from memory. The finer test stays Unity's. */
/* The first camera shows nearly every layer, the others a few objects each: while going through all of them for the first, note those it does not show,
 * and look only at these for the others. By slices: the helper threads share the objects. */
int hide_test;                          /* measuring only: without the blocks */
#define REST 4096
typedef struct { volatile uint32_t frame; uint32_t from, to, n; const uint32_t *nodes; uint32_t at[REST]; } rest;
volatile uint32_t layers_present;         /* of the objects the merged camera does not show */
static rest g_rest[8];
#ifdef BRO_AUTOPAD
static const uint32_t *g_nodes;
#endif
#ifdef BRO_AUTOPAD
/* what do the small cameras show, of which kind, and how deep? */
static struct { uint32_t layer, vt, mat, n; float lo, hi; } g_small[96];
static void small_seen(const uint32_t *p, const float *b) {
    extern volatile float merge_view[5]; uint32_t layer = p[3] & 31;
    if (merge_view[4] == 0 || (layer != 5 && layer != 28 && layer != 4) || p[7] >= 0xc0000000u || !p[2]) return;
    if (b[0] + b[3] < merge_view[0] || b[0] - b[3] > merge_view[2] || b[1] + b[4] < merge_view[1] || b[1] - b[4] > merge_view[3]) return;
    uint32_t vt = *(const uint32_t *) (uintptr_t) p[2] - (uint32_t) so_mod_unity.load_addr; const uint32_t *r = (const uint32_t *) (uintptr_t) (p[2] - 32); uint32_t mat = r[74] && r[72] ? *(const uint32_t *) (uintptr_t) r[72] : 0;
    int i = 0; while (i < 95 && g_small[i].n && (g_small[i].layer != layer || g_small[i].vt != vt || g_small[i].mat != mat)) i++;
    if (!g_small[i].n) { g_small[i].layer = layer; g_small[i].vt = vt; g_small[i].mat = mat; g_small[i].lo = g_small[i].hi = b[2]; }
    if (b[2] < g_small[i].lo) g_small[i].lo = b[2];
    if (b[2] > g_small[i].hi) g_small[i].hi = b[2];
    g_small[i].n++;
}
void small_log(void) {
    for (int i = 0; i < 96; i++) if (g_small[i].n) l_info("small: layer %u kind %x material %d seen %u times, z %d to %d", (unsigned) g_small[i].layer, (unsigned) g_small[i].vt, (int) g_small[i].mat, (unsigned) g_small[i].n, (int) (g_small[i].lo * 100), (int) (g_small[i].hi * 100));
    memset(g_small, 0, sizeof g_small);
}
#endif
#ifdef BRO_AUTOPAD
volatile int cull_in, cull_most; unsigned cull_by[4];
#endif
static void cull_step1(const uint8_t *params, const uint32_t *nodes, uint32_t from, uint32_t to, uint32_t *list) {
    int (*visible)(const uint32_t *, const uint8_t *) = (int (*)(const uint32_t *, const uint8_t *)) (so_mod_unity.load_addr + 0x467984u);
    uint32_t layers = *(const uint32_t *) (params + 0xc4), *out = (uint32_t *) (uintptr_t) list[0], n = 0, frame = pthr_frames | 0x80000000u;
    extern uint32_t cameras_mask; const uint32_t wide = cameras_mask;      /* the merged camera of cameras.c */
    rest *r = NULL;
    if (hide_test && layers == wide) layers &= ~(1u << 0 | 1u << 8 | 1u << 15 | 1u << 16 | 1u << 25);
    if (layers == wide) {
        /* No lock here: four threads do these jobs (game, drawing, two helpers) on three cores, and the Vita never cuts a thread off for one of the same
         * or of a lower priority. With a loop around a lock, the one that held it could be put aside while the three others turned for ever. */
        for (int i = 0; i < 8 && !r; i++) { uint32_t f = g_rest[i].frame; if (f != frame && f != 1 && __sync_bool_compare_and_swap(&g_rest[i].frame, f, 1)) r = &g_rest[i]; }      /* 1: being filled */
        if (r) { r->from = from; r->to = to; r->nodes = nodes; r->n = 0; }
    } else if (!(layers & wide & ~32u)) {                          /* layer 5: signs of the characters and part of the score display, shown by both */
        for (int i = 0; i < 8; i++) if (g_rest[i].frame == frame && g_rest[i].from == from && g_rest[i].to == to && g_rest[i].nodes == nodes) { r = &g_rest[i]; break; }
        if (r) {
            for (uint32_t k = 0; k < r->n; k++) {
                const uint32_t *p = nodes + r->at[k] * 8;
                if ((layers >> (p[3] & 31) & 1) && p[7] < 0xc0000000u && visible(p, params) == 1) out[n++] = r->at[k];
            }
            list[1] = n;
            return;
        }
    }
#ifdef BRO_AUTOPAD
    g_nodes = nodes;
#endif
#ifdef BRO_AUTOPAD
    { extern volatile int cull_in, cull_most; int k = __sync_add_and_fetch(&cull_in, 1); if (k > cull_most) cull_most = k; }
#endif
    const uint32_t *p = nodes + from * 8;
    uint32_t m = 0, others = 0;
    for (uint32_t i = from; i < to; i++, p += 8) {
        __builtin_prefetch(p + 32);
        if (p[3] & 32) continue;                                 /* drawn as part of a larger piece: merge.c */
#ifdef BRO_AUTOPAD
        if (layers == wide && (p[3] & 31) != 0) { const uint32_t *sc = ((const uint32_t *(*)(void)) (so_mod_unity.load_addr + 0x3fa5bcu))(); if (sc && sc[20]) small_seen(p, (const float *) (uintptr_t) sc[20] + i * 6); }
#endif
        if (!(layers >> (p[3] & 31) & 1)) { if (p[7] < 0xc0000000u) others |= 1u << (p[3] & 31); if (r) { if (m < REST) r->at[m] = i; m++; } continue; }
        if (r && (p[3] & 31) == 5) { if (m < REST) r->at[m] = i; m++; }
        if (p[7] >= 0xc0000000u) continue;
        if (visible(p, params) == 1) out[n++] = i;
    }
    list[1] = n;
    if ((layers & wide) == layers && layers >> 27) __sync_fetch_and_or(&layers_present, others | 1u);       /* read by cameras.c */
#ifdef BRO_AUTOPAD
    /* what is on the screen? by layer and by kind of drawing, once in a while */
    if (layers == wide && pthr_frames % 600 == 0) {
        static uint32_t by[32], kinds[64], count[64]; memset(by, 0, sizeof by); memset(kinds, 0, sizeof kinds); memset(count, 0, sizeof count);
        for (uint32_t k = 0; k < n; k++) {
            const uint32_t *q = nodes + out[k] * 8; by[q[3] & 31]++;
            uint32_t vt = q[2] ? *(const uint32_t *) (uintptr_t) q[2] - (uint32_t) so_mod_unity.load_addr : 0;
            for (int j = 0; j < 64; j++) if (kinds[j] == vt || !kinds[j]) { kinds[j] = vt; count[j]++; break; }
        }
        for (int j = 0; j < 32; j++) if (by[j]) l_info("shown: layer %d: %u", j, (unsigned) by[j]);
        for (int j = 0; j < 64 && kinds[j]; j++) l_info("shown: kind unity+%x: %u", (unsigned) kinds[j], (unsigned) count[j]);
        l_info("shown: %u objects of %u looked at", (unsigned) n, (unsigned) (to - from));
    }
#endif
    if (r) { r->n = m; __sync_synchronize(); r->frame = m <= REST ? frame : 0; }
#ifdef BRO_AUTOPAD
    { extern volatile int cull_in, cull_most; extern unsigned cull_by[4]; int t = sceKernelGetThreadId(); static int a, n; __sync_fetch_and_sub(&cull_in, 1);      /* measuring only: who does these jobs, how many at once? */
      if (t == g_draw_thread) cull_by[0]++; else if (t == g_gl_worker) cull_by[1]++; else { if (!a) a = t; cull_by[t == a ? 2 : 3]++; }
      extern unsigned relaxed, relaxed_slept; if (++n % 500 == 0) l_info("cull: by the game %u, by the drawing thread %u, by the helpers %u and %u; at most %d at once; list of jobs found held %u times, slept %u", cull_by[0], cull_by[1], cull_by[2], cull_by[3], cull_most, relaxed, relaxed_slept); }
#endif
}
/* CullObjectsWithoutUmbra(params, boxes, list): which boxes are in the camera's view? For a flat camera looking straight ahead, as all of them in a level,
 * the six planes make a box too: three comparisons instead of six products of vectors, on one NEON register. Any other camera: Unity's. */
#include <arm_neon.h>
unsigned camera_seen[16][4];              /* mask, images, objects, images without any */
unsigned objects_shown;                   /* by the main camera in the last image, for profile.c */
static void (*g_boxes)(const uint8_t *, const float *, uint32_t *);
extern uint32_t cameras_mask;
static void cull_boxes(const uint8_t *params, const float *box, uint32_t *list) {
    const float *plane = (const float *) (params + 32);
    int planes = *(const int *) (params + 0xc0);
    float lo[4] = { -1e9f, -1e9f, -1e9f, -1e9f }, hi[4] = { 1e9f, 1e9f, 1e9f, 1e9f };
    int flat = planes > 0 && planes <= 6;
    for (int i = 0; i < planes && flat; i++, plane += 4) {
        int k = -1;
        for (int j = 0; j < 3; j++) if (plane[j] > 0.9999f || plane[j] < -0.9999f) k = j;
        for (int j = 0; j < 3; j++) if (j != k && (plane[j] > 1e-5f || plane[j] < -1e-5f)) k = -1;
        if (k < 0) { flat = 0; break; }
        float at = -plane[3] / plane[k];                          /* inside: n * x + d >= 0 */
        if (plane[k] > 0) { if (at > lo[k]) lo[k] = at; } else if (at < hi[k]) hi[k] = at;
    }
    if (!flat) { g_boxes(params, box, list); return; }
    if (*(const uint32_t *) (params + 0xc4) == cameras_mask) { extern volatile float merge_view[5]; merge_view[0] = lo[0]; merge_view[1] = lo[1]; merge_view[2] = hi[0]; merge_view[3] = hi[1]; merge_view[4] = 1; }
    float c[4], h[4];
    for (int k = 0; k < 4; k++) { c[k] = (lo[k] + hi[k]) * 0.5f; h[k] = (hi[k] - lo[k]) * 0.5f; }
    const float32x4_t centre = vld1q_f32(c), half = vld1q_f32(h);
    uint32_t *at = (uint32_t *) (uintptr_t) list[0], n = list[1], kept = 0;
    if ((int) n < 1) { list[1] = 0; return; }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t o = at[i];
        const float *b = box + o * 6;                             /* centre x y z, half size x y z */
        if (i + 6 < n) __builtin_prefetch(box + at[i + 6] * 6);
        float32x4_t bc = vld1q_f32(b), be = vextq_f32(vld1q_f32(b + 2), vld1q_f32(b + 2), 1);     /* be: x y z, then b[2] again */
        uint32x4_t ok = vcleq_f32(vabdq_f32(bc, centre), vaddq_f32(be, half));
        uint32x2_t two = vand_u32(vget_low_u32(ok), vdup_lane_u32(vget_high_u32(ok), 0));
        if (vget_lane_u32(vpmin_u32(two, two), 0)) at[kept++] = o;
    }
    list[1] = kept;
    if (*(const uint32_t *) (params + 0xc4) == cameras_mask) objects_shown = kept;
#ifdef BRO_CHRONO
    { uint32_t mask = *(const uint32_t *) (params + 0xc4); int i = 0; while (i < 15 && camera_seen[i][0] && camera_seen[i][0] != mask) i++;
      camera_seen[i][0] = mask; camera_seen[i][1]++; camera_seen[i][2] += kept; camera_seen[i][3] += !kept; }
#endif
}
#ifdef BRO_AUTOPAD
/* measuring only: what lies on top of what? */
static void boxes(const uint8_t *params, const float *box, uint32_t *list) {
    static volatile int busy; while (__sync_lock_test_and_set(&busy, 1)) sceKernelDelayThread(10);
    uint32_t n0 = list[1]; static uint32_t copy[8192], l2[2]; int same = 1;
    if (n0 <= 8192) { memcpy(copy, (void *) (uintptr_t) list[0], n0 * 4); l2[0] = (uint32_t) (uintptr_t) copy; l2[1] = n0; g_boxes(params, box, l2); }
    cull_boxes(params, box, list);
    if (n0 <= 8192) { same = l2[1] == list[1] && !memcmp(copy, (void *) (uintptr_t) list[0], list[1] * 4); static unsigned bad, all; all++; if (!same) bad++; if ((!same && bad < 5) || all % 5000 == 0) l_info("boxes: %u lists compared, %u different (%u, %u)", all, bad, (unsigned) l2[1], (unsigned) list[1]); }
    __sync_lock_release(&busy);
    if (*(const uint32_t *) (params + 0xc4) != cameras_mask || pthr_frames % 600 > 1 || !g_nodes) return;
    const uint32_t *at = (const uint32_t *) (uintptr_t) list[0];
    uint32_t n = list[1], small = 0;
    static struct { int x, y, n; } c[4096]; memset(c, 0, sizeof c);
    for (uint32_t i = 0; i < n; i++) {
        const float *b = box + at[i] * 6;                          /* centre, half size */
        const uint32_t *nd = g_nodes + at[i] * 8;
        if (b[3] > 12 || b[4] > 12) { continue; }
        small++;
        int x = (int) ((b[0] + 1600) / 16), y = (int) ((b[1] + 1600) / 16);
        for (unsigned h = (unsigned) (x * 31 + y) % 4096;; h = (h + 1) % 4096) if (!c[h].n || (c[h].x == x && c[h].y == y)) { c[h].x = x; c[h].y = y; c[h].n++; break; }
        if (i < 400 && i % 8 == 0) l_info("shown: box %d %d z %d.%d size %d %d layer %u", (int) b[0], (int) b[1], (int) b[2], (int) ((b[2] - (int) b[2]) * 100), (int) (b[3] * 2), (int) (b[4] * 2), (unsigned) nd[3] & 31);
    }
    int cells = 0, by[8] = { 0 }; for (int h = 0; h < 4096; h++) if (c[h].n) { cells++; by[c[h].n > 7 ? 7 : c[h].n]++; }
    l_info("shown: after the box test %u, %u of them small, in %d squares; squares with 1: %d, 2: %d, 3: %d, 4: %d, 5: %d, 6: %d, more: %d", (unsigned) n, (unsigned) small, cells, by[1], by[2], by[3], by[4], by[5], by[6], by[7]);
}
#endif
/* ParticleEmitter::UpdateAllParticleSystems(): the old particle emitters, one after the other. Those with no particle that give none by themselves
 * have nothing to do but notice that they may be thrown away: one image in eight is enough. */
unsigned emitters_all, emitters_empty; int emitters_as_before;
static void update_emitters(void) {
    char *base = (char *) so_mod_unity.load_addr;
    float dt = *(const float *) (((char *(*)(void)) (base + 0x6acd18))() + 152);
    if (((int (*)(void)) (base + 0x3e9910))() != 1 || !(dt >= 1e-4f)) return;
    void **head = (void **) (base + 0x111e9c0), **n = head[1];
    while (n != head) {
        uint8_t *e = n[2]; n = n[1];
        if (n != head) __builtin_prefetch((uint8_t *) n[2] + 192);
        emitters_all++;
        if (!e[0xc9] && *(void **) (e + 0x38) == *(void **) (e + 0x3c)) {
            emitters_empty++;
            if (!emitters_as_before && ((pthr_frames + ((uintptr_t) e >> 5)) & 7)) continue;
        }
        ((void (*)(void *, uint32_t)) (base + 0x1fff78))(e, *(uint32_t *) &dt);
    }
}
/* TransformChangeDispatch::GetAndClearChangedAsBatchedJobs: 50 times per image and more, a very short search (BatchJob, moved.c) was given to a helper thread,
 * and the game's thread waited for the answer: the trip there and back costs much more than the search. Done on the spot; the fence stays
 * empty, there is nothing to wait for. */
int moved_by_helpers;                       /* for the comparison of profile.c */
/* TransformInternal::CreateTransformHierarchy */
static void *(*g_new_group)(uint32_t, uint32_t, uint32_t, uint32_t);
/* PhysicsManager::FixedUpdate: PhysX goes through all its steps 30 times per second even when nothing moves by itself. The game moves its people and its bullets on
 * its own and only asks questions (rays.c), which do not need these steps; nor does it listen to triggers. Unity keeps the bodies in 64 lists (about 60 in a level,
 * nearly all at rest or led by the game: a push wakes them at once). None moving by itself: one step in 15, for the bookkeeping of what was added and removed. */
int physics_always; unsigned physics_steps, physics_left, physics_bodies, physics_awake;
static void (*g_physics)(uint8_t *);
static void physics_fixed(uint8_t *self) {
    static unsigned since; unsigned n = 0, awake = 0;
    for (int i = 0; i < 64; i++) {
        uint8_t *head = self + 200 + i * 8, *b = *(uint8_t **) (head + 4);
        for (; b && b != head && n < 1000; b = *(uint8_t **) (b + 4)) { n++; if (*(void **) (b - 32 + 52) && !b[-32 + 84]) awake += !(((uint32_t (*)(void *)) (so_mod_unity.load_addr + 0x4bf42cu))(b - 32) & 1); }
    }
    physics_steps++; physics_bodies += n; physics_awake += awake;
    if (!awake && !physics_always && level_running() && ++since % 15) { physics_left++; return; }
    g_physics(self);
}
static void *new_group(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { extern void moved_new_group(void *); void *g = g_new_group(a, b, c, d); moved_new_group(g); return g; }
static void moved_now(void *dispatcher, uint32_t *fence, void (*job)(void *), void *data, const void *after) {
    if (moved_by_helpers) { ((void (*)(void *, uint32_t *, void (*)(void *), void *, const void *)) (so_mod_unity.load_addr + 0x6b2c8cu))(dispatcher, fence, job, data, after); return; }
    job(data);
}
/* DoForwardShaderRenderLoop(context, objects, visible, ...): called twice for each camera, for what is solid and for what is seen through, and prepares lights,
 * shadows and tables even for no object at all: half of the calls. */
unsigned passes_all, passes_empty; int passes_as_before;
static void forward_loop(void *context, const uint32_t *objects, void *visible, int a, int b, int c, int d) {
    passes_all++;
    /* c: this pass also clears the screen, so it is needed even for no object (logos at the start: nothing solid, every image stayed under the next one) */
    if (!objects[2]) { passes_empty++; if (!passes_as_before && !(c & 0xff)) return; }
    ((void (*)(void *, const uint32_t *, void *, int, int, int, int)) (so_mod_unity.load_addr + 0x478830u))(context, objects, visible, a, b, c, d);
}
/* GfxDevice::GetMinimumNodesPerGraphicsJob(): Unity cuts the drawing of a camera in several jobs only from 128 objects per job. A level shows 60 to 300:
 * nearly all of it stayed on one core. */
int nodes_per_job = 32;
static int min_nodes_per_job(void) { return nodes_per_job; }
/* CappedSemaphore::Signal: wakes the helper threads for new jobs. For a comparison during the game, they can be left asleep: whoever waits for
 * a job then does it. Only those of the main queue: the other one has nobody else. */
int helpers_asleep;
static void (*g_signal)(void *, int);
static void wake_helpers(void *semaphore, int n) {
    if (helpers_asleep && semaphore == ((char *(*)(void)) (so_mod_unity.load_addr + 0x6b4b60u))() + 24) return;
    g_signal(semaphore, n);
}
/* The job waited for is in another thread's hands: look again soon. */
static void wait_for_job(void) { static unsigned n; gc_safepoint(); if (++n % 32 == 0) sceKernelDelayThread(20); }
/* AtomicList::Relax(): a thread that finds the list of jobs held by another one calls this until it is free again. On a phone the system shares the time out;
 * here the holder may be put aside while the game, the drawing and a helper turn on the three cores: nothing moved any more (end of a level, PS Vita, 1.0.2).
 * Sleeping now and then gives it a core. */
unsigned relaxed, relaxed_slept;
static void list_busy(void) { if (++relaxed % 32 == 0) { relaxed_slept++; sceKernelDelayThread(20); } }
#ifdef BRO_AUTOPAD
/* measuring only: how often is the same compressed block unpacked again? */
static int (*g_lz4)(const uint32_t *, void *, int, int);
unsigned lz4_n, lz4_kb, lz4_us, lz4_again[4];
static int lz4(const uint32_t *src, void *dst, int n, int cap) {
    static uint64_t seen[4][256]; static const int size[4] = { 16, 32, 64, 128 };
    uint64_t h = (uint64_t) n * 0x9E3779B97F4A7C15ull; for (int i = 0; i < n / 4; i += 7) { uint32_t w; memcpy(&w, (const char *) src + i * 4, 4); h = (h ^ w) * 0x100000001b3ull; }
    static volatile int busy; while (__sync_lock_test_and_set(&busy, 1)) sceKernelDelayThread(10);
    for (int c = 0; c < 4; c++) { int k = 0; while (k < size[c] - 1 && seen[c][k] != h) k++; if (seen[c][k] == h) lz4_again[c]++; memmove(&seen[c][1], &seen[c][0], k * 8); seen[c][0] = h; }
    __sync_lock_release(&busy);
    uint32_t t = sceKernelGetProcessTimeLow(); int r = g_lz4(src, dst, n, cap); lz4_us += sceKernelGetProcessTimeLow() - t; lz4_n++; lz4_kb += r / 1024;
    return r;
}
#endif
int level_loading(void) { return !g_level_from && asked_for_a_level(); }
int level_running(void) { return g_level_from && pthr_frames > g_level_from + 60; }
/* What is added to, taken out of or moved in the physics, for rays.c. */
extern void rays_added(uint32_t *), rays_removed(uint32_t *), rays_moved(uint32_t *), rays_bodies_moved(void);
#define PHYS 9
static uint32_t (*g_phys[PHYS])(void *, uint32_t, uint32_t, uint32_t);
static uint32_t phys0(void *a, uint32_t b, uint32_t c, uint32_t d) { rays_removed(a); return g_phys[0](a, b, c, d); }                     /* Collider::Cleanup */
static uint32_t phys1(void *a, uint32_t b, uint32_t c, uint32_t d) { uint32_t r = g_phys[1](a, b, c, d); rays_added(a); return r; }       /* FinalizeCreate */
static uint32_t phys2(void *a, uint32_t b, uint32_t c, uint32_t d) { uint32_t r = g_phys[2](a, b, c, d); rays_moved(a); return r; }       /* SetupLayer */
static uint32_t phys3(void *a, uint32_t b, uint32_t c, uint32_t d) { uint32_t r = g_phys[3](a, b, c, d); rays_moved(a); return r; }       /* SetIsTrigger */
static uint32_t phys4(void *a, uint32_t b, uint32_t c, uint32_t d) { uint32_t r = g_phys[4](a, b, c, d); rays_moved(a); return r; }       /* FetchPoseFromTransformUtility */
static uint32_t phys5(void *a, uint32_t b, uint32_t c, uint32_t d) { uint32_t r = g_phys[5](a, b, c, d); rays_moved((uint32_t *) ((uint32_t *) a)[2]); return r; }      /* SetShapeLocalPoseAndWakeUpActor: a PxShape */
static uint32_t phys6(void *a, uint32_t b, uint32_t c, uint32_t d) { uint32_t r = g_phys[6](a, b, c, d); rays_moved(a); return r; }       /* BoxCollider::ScaleChanged */
static uint32_t phys7(void *a, uint32_t b, uint32_t c, uint32_t d) { uint32_t r = g_phys[7](a, b, c, d); rays_moved(a); return r; }       /* SetSize */
static uint32_t phys8(void *a, uint32_t b, uint32_t c, uint32_t d) { uint32_t r = g_phys[8](a, b, c, d); rays_moved(a); return r; }       /* SetCenter */
/* before a question: bring the colliders to where their objects are, as sync_transforms() would for one of Unity's */
void rays_sync(void *physics) {
    static uint32_t last; uint32_t now = sceKernelGetProcessTimeLow();
    if (!g_new_object && now - last < SYNC_EVERY) return;
    g_new_object = 0; g_sync(physics); rays_bodies_moved(); last = sceKernelGetProcessTimeLow();
    { extern unsigned rays_sync_us; rays_sync_us += last - now; }
}
static int patch_unity(void) {
    static const struct { uint32_t at, word; uintptr_t to; const char *name; } p[] = {
        { 0x2f5fe8u, 0xe92d4830u, (uintptr_t) &vsync_counter, "GetVSyncCounter" },
        { 0x2f6088u, 0xe92d47f0u, (uintptr_t) &vsync_time, "GetVSyncTime" },
        { 0x9a5ca8u, 0, (uintptr_t) &display_dialog, "DisplayDialog" },
        { 0x2f6278u, 0, (uintptr_t) &frame_time_tracker, "EnableFrameTimeTracker" },
        { 0x2f6354u, 0, (uintptr_t) &frame_time_tracker, "DisableFrameTimeTracker" },
        { 0x886adcu, 0xe92d4830u, (uintptr_t) &compare_type, "CompareAgainstNewType" },
        { 0x8ff9dcu, 0xe92d4ff0u, (uintptr_t) &moved_batch, "BatchJob" },
        { 0x4f2320u, 0xe3a00080u, (uintptr_t) &min_nodes_per_job, "GetMinimumNodesPerGraphicsJob" },
        { 0x1ffef8u, 0xe92d4070u, (uintptr_t) &update_emitters, "ParticleEmitter::UpdateAllParticleSystems" },
        { 0x46791cu, 0xe92d4bf0u, (uintptr_t) &cull_step1, "ProcessCameraIndexListIsNodeVisibleStep1" },
        { 0x3eea98u, 0xe5902004u, (uintptr_t) &objects_grow, "hash_map<int, Object*>::grow" },
    };
    for (unsigned i = 0; i < sizeof(p) / sizeof(p[0]); i++) {
        uint32_t w = *(volatile uint32_t *) (so_mod_unity.load_addr + p[i].at);
        if (p[i].word ? w != p[i].word : (w & 0xffff0000u) != 0xe92d0000u) {
            l_error("%s: unexpected code 0x%08x at libunity+0x%x", p[i].name, (unsigned) w, (unsigned) p[i].at);
            return -1;
        }
        hook_arm(so_mod_unity.load_addr + p[i].at, p[i].to);
    }
    /* The relay (its first two instructions, then a jump) sits in the body of DisplayDialog, replaced above. */
    uint32_t *f = (uint32_t *) (so_mod_unity.load_addr + 0x1260f8u), *relay = (uint32_t *) (so_mod_unity.load_addr + 0x9a5cb0u);
    if (f[0] == 0xe92d41f0u && f[1] == 0xe24dd028u) {
        const uint32_t r[4] = { f[0], f[1], 0xe51ff004u /* ldr pc, [pc, #-4] */, (uint32_t) (f + 2) };
        sceClibMemcpy(relay, r, sizeof r);
        g_load_scene = (void *(*)(void *, int, int, int)) relay;
        hook_arm((uintptr_t) f, (uintptr_t) &load_scene_async);
    } else l_warn("LoadSceneAsync: unexpected code 0x%08x 0x%08x", (unsigned) f[0], (unsigned) f[1]);
    f = (uint32_t *) (so_mod_unity.load_addr + 0x701210u); relay += 4;
    if (f[0] == 0xe92d4ff0u && f[1] == 0xe24dd004u) {
        const uint32_t r[4] = { f[0], f[1], 0xe51ff004u, (uint32_t) (f + 2) };
        sceClibMemcpy(relay, r, sizeof r);
        g_unity_gc = (void (*)(int)) relay;
        hook_arm((uintptr_t) f, (uintptr_t) &unity_gc);
    } else l_warn("GarbageCollectSharedAssets: unexpected code 0x%08x 0x%08x", (unsigned) f[0], (unsigned) f[1]);
    { uint32_t *c = (uint32_t *) (so_mod_unity.load_addr + 0x8ff828u), *v = (uint32_t *) (so_mod_unity.load_addr + 0x9a5cb0u) + 24;     /* the body of DisplayDialog, replaced */
      if (*c == (0xeb000000u | (((0x6b2c8cu - 0x8ff828u - 8) >> 2) & 0xffffffu))) {
          v[0] = 0xe51ff004u; v[1] = (uint32_t) (uintptr_t) &moved_now;
          *c = 0xeb000000u | ((((uint32_t) (uintptr_t) v - (uint32_t) (uintptr_t) c - 8) >> 2) & 0xffffffu);
      } else l_warn("moved objects: unexpected code 0x%08x", (unsigned) *c); 
      v[2] = 0xe51ff004u; v[3] = (uint32_t) (uintptr_t) &forward_loop;
      static const uint32_t from[2] = { 0x481070u, 0x481178u };
      for (int i = 0; i < 2; i++) {
          uint32_t *q = (uint32_t *) (so_mod_unity.load_addr + from[i]);
          if (*q == (0xeb000000u | (((0x478830u - from[i] - 8) >> 2) & 0xffffffu))) *q = 0xeb000000u | ((((uint32_t) (uintptr_t) (v + 2) - (uint32_t) (uintptr_t) q - 8) >> 2) & 0xffffffu);
          else l_warn("forward loop: unexpected code 0x%08x", (unsigned) *q);
      } }
    { uint32_t *q = (uint32_t *) (so_mod_unity.load_addr + 0x8f5994u), *y = (uint32_t *) (so_mod_unity.load_addr + 0x9a5cb0u) + 48;
      extern int moved_step_by_step, moved_no_mark;
      if (q[0] == 0xe92d47f0u && q[1] == 0xe24dde42u) {
          uint32_t r[4] = { q[0], q[1], 0xe51ff004u, (uint32_t) (q + 2) }; sceClibMemcpy(y, r, sizeof r); g_new_group = (void *) y; hook_arm((uintptr_t) q, (uintptr_t) &new_group);
      } else { moved_no_mark = 1; l_warn("CreateTransformHierarchy: unexpected code 0x%08x 0x%08x", (unsigned) q[0], (unsigned) q[1]); } }
    { uint32_t *q = (uint32_t *) (so_mod_unity.load_addr + 0x4bd7ecu), *y = (uint32_t *) (so_mod_unity.load_addr + 0x9a5cb0u) + 52;
      if (q[0] == 0xe92d4010u && q[1] == 0xe1a04000u) {
          uint32_t r[4] = { q[0], q[1], 0xe51ff004u, (uint32_t) (q + 2) }; sceClibMemcpy(y, r, sizeof r); g_physics = (void (*)(uint8_t *)) y; hook_arm((uintptr_t) q, (uintptr_t) &physics_fixed);
      } else l_warn("PhysicsManager::FixedUpdate: unexpected code 0x%08x 0x%08x", (unsigned) q[0], (unsigned) q[1]); }
    f = (uint32_t *) (so_mod_unity.load_addr + 0x4be5d4u);
    { static const uint32_t was[2] = { 0xe92d4ff0u, 0xe24dd034u }; uint32_t *y = (uint32_t *) (so_mod_unity.load_addr + 0x2f6278u) + 2;   /* the body of EnableFrameTimeTracker, replaced */
      if (f[0] == was[0] && f[1] == was[1]) {
          uint32_t r[4] = { was[0], was[1], 0xe51ff004u, (uint32_t) (f + 2) }; sceClibMemcpy(y, r, sizeof r);
          g_sync = (void (*)(void *)) y; hook_arm((uintptr_t) f, (uintptr_t) &sync_transforms);
      } else l_warn("SyncTransforms: unexpected code 0x%08x 0x%08x", (unsigned) f[0], (unsigned) f[1]); }
    { uint32_t *q = (uint32_t *) (so_mod_unity.load_addr + 0x4677b4u), *y = (uint32_t *) (so_mod_unity.load_addr + 0x2f6278u) + 16;
      if (q[0] == 0xe92d4ff0u && q[1] == 0xe28db01cu) {
          uint32_t r[4] = { q[0], q[1], 0xe51ff004u, (uint32_t) (q + 2) }; sceClibMemcpy(y, r, sizeof r); g_boxes = (void *) y;
#ifdef BRO_AUTOPAD
          hook_arm((uintptr_t) q, (uintptr_t) &boxes);           /* both, compared */
#else
          hook_arm((uintptr_t) q, (uintptr_t) &cull_boxes);
#endif
      } else l_warn("CullObjectsWithoutUmbra: unexpected code 0x%08x 0x%08x", (unsigned) q[0], (unsigned) q[1]); }
#ifdef BRO_AUTOPAD
    { uint32_t *q = (uint32_t *) (so_mod_unity.load_addr + 0x7a3bcu), *y = (uint32_t *) (so_mod_unity.load_addr + 0x2f6278u) + 20;
      l_info("lz4: %08x %08x", (unsigned) q[0], (unsigned) q[1]);
      uint32_t r[4] = { q[0], q[1], 0xe51ff004u, (uint32_t) (q + 2) }; sceClibMemcpy(y, r, sizeof r); g_lz4 = (void *) y; hook_arm((uintptr_t) q, (uintptr_t) &lz4); }
#endif
    f = (uint32_t *) (so_mod_unity.load_addr + 0x6b4b70u);
    { uint32_t *y = (uint32_t *) (so_mod_unity.load_addr + 0x2f6278u) + 12;
      if (f[0] == 0xe92d4830u && f[1] == 0xea000000u) {             /* push, then a jump over one instruction */
          uint32_t r[4] = { f[0], 0xe51ff004u, (uint32_t) (f + 3), 0 }; sceClibMemcpy(y, r, sizeof r);
          g_signal = (void (*)(void *, int)) y; hook_arm((uintptr_t) f, (uintptr_t) &wake_helpers);
      } else l_warn("CappedSemaphore::Signal: unexpected code 0x%08x 0x%08x", (unsigned) f[0], (unsigned) f[1]); }
    f = (uint32_t *) (so_mod_unity.load_addr + 0x7297b8u);      /* MonoBehaviour::CallUpdateMethod(int) */
    { uint32_t *y = (uint32_t *) (so_mod_unity.load_addr + 0x2f6278u) + 8;   /* same place, a little further */
      extern void (*g_call_update)(void *, int); extern void idle_call_update(uint8_t *, int);
      if (f[0] == 0xe92d4070u && f[1] == 0xe24dd0f0u) {
          uint32_t r[4] = { f[0], f[1], 0xe51ff004u, (uint32_t) (f + 2) }; sceClibMemcpy(y, r, sizeof r);
          g_call_update = (void (*)(void *, int)) y; hook_arm((uintptr_t) f, (uintptr_t) &idle_call_update);
      } else l_warn("CallUpdateMethod: unexpected code 0x%08x 0x%08x", (unsigned) f[0], (unsigned) f[1]); }
    {   extern void (*idle_unity_loop[3])(uint8_t *), idle_loop_update(uint8_t *), idle_loop_late(uint8_t *), idle_loop_fixed(uint8_t *);
        static const uint32_t at[3] = { 0x4e0becu, 0x4e0e80u, 0x4e0df8u }; const uintptr_t to[3] = { (uintptr_t) &idle_loop_update, (uintptr_t) &idle_loop_late, (uintptr_t) &idle_loop_fixed };
        FILE *t = fopen(DATA_PATH "scripts.txt", "r"); if (t) fclose(t);
        for (int i = 0; i < 3 && !t; i++) {
            uint32_t *q = (uint32_t *) (so_mod_unity.load_addr + at[i]), *y = (uint32_t *) (so_mod_unity.load_addr + 0x9a5cb0u) + 32 + 4 * i;     /* in DisplayDialog, replaced */
            if (q[0] != 0xe92d4070u || q[1] != 0xe24dd010u) { l_warn("CommonUpdate: unexpected code 0x%08x 0x%08x", (unsigned) q[0], (unsigned) q[1]); break; }
            uint32_t r[4] = { q[0], q[1], 0xe51ff004u, (uint32_t) (q + 2) }; sceClibMemcpy(y, r, sizeof r);
            idle_unity_loop[i] = (void (*)(uint8_t *)) y; hook_arm((uintptr_t) q, to[i]);
        } }
    {   static const uint32_t at[PHYS] = { 0x4ac33cu, 0x4ac870u, 0x4aede8u, 0x4b2ca8u, 0x4acc00u, 0x4ad004u, 0x4acb6cu, 0x4ac0c8u, 0x4ac1a4u }, query[4] = { 0x4c2c48u, 0x4c2ac8u, 0x4c3bdcu, 0x4c1eb8u };
        const uintptr_t to[PHYS] = { (uintptr_t) &phys0, (uintptr_t) &phys1, (uintptr_t) &phys2, (uintptr_t) &phys3, (uintptr_t) &phys4, (uintptr_t) &phys5, (uintptr_t) &phys6, (uintptr_t) &phys7, (uintptr_t) &phys8 };
        extern void rays_install(uintptr_t *, uintptr_t *); int ok = 1; uintptr_t old[4], mine[4];
        static uint32_t relay[(PHYS + 4) * 4] __attribute__((aligned(32)));
        uint32_t *room = (uint32_t *) ((uintptr_t) so_mod_unity.load_addr + 0x4c3e3cu);      /* PhysicsQuery::OverlapBoxUserCollect, never called by the game: its body holds the relays */
        for (int i = 0; i < PHYS + 4 && ok; i++) {
            uint32_t *q = (uint32_t *) (so_mod_unity.load_addr + (i < PHYS ? at[i] : query[i - PHYS]));
            for (int k = 0; k < 2; k++) if ((q[k] & 0x0e000000u) == 0x0a000000u || (q[k] >> 16 & 15) == 15) ok = 0;
            relay[i * 4] = q[0]; relay[i * 4 + 1] = q[1]; relay[i * 4 + 2] = 0xe51ff004u; relay[i * 4 + 3] = (uint32_t) (q + 2);
        }
        if (!ok) l_warn("rays: unexpected code, PhysX answers everything");
        else {
            sceClibMemcpy(room, relay, sizeof relay);
            for (int i = 0; i < PHYS; i++) { *(uint32_t **) &g_phys[i] = room + i * 4; hook_arm(so_mod_unity.load_addr + at[i], to[i]); }
            for (int i = 0; i < 4; i++) old[i] = (uintptr_t) (room + (PHYS + i) * 4);
            rays_install(old, mine);
            for (int i = 0; i < 4; i++) hook_arm(so_mod_unity.load_addr + query[i], mine[i]);
        } }
    f = (uint32_t *) (so_mod_unity.load_addr + 0x93aaf8u);      /* ArchiveStorageReader::FillChunkCachedBlock */
    { uint32_t *y = (uint32_t *) (so_mod_unity.load_addr + 0x2f6278u) + 24;
      if (f[0] == 0xe92d4ff0u && f[1] == 0xe24dd02cu) {
          uint32_t r[4] = { f[0], f[1], 0xe51ff004u, (uint32_t) (f + 2) }; sceClibMemcpy(y, r, sizeof r);
          g_fill_block = (int (*)(uint8_t *, uint32_t *)) y; hook_arm((uintptr_t) f, (uintptr_t) &lzcache_fill);
      } else l_warn("FillChunkCachedBlock: unexpected code 0x%08x 0x%08x", (unsigned) f[0], (unsigned) f[1]); }
    f = (uint32_t *) (so_mod_unity.load_addr + 0x5f8cfcu); relay += 4;
    if (f[0] == 0xe92d4ff0u && f[1] == 0xe24dd0acu) {
        const uint32_t r[4] = { f[0], f[1], 0xe51ff004u, (uint32_t) (f + 2) };
        sceClibMemcpy(relay, r, sizeof r);
        g_temporary = (void *(*)(void *, W, W, W, W, W, W, W, W, W, W, W, W)) relay;
        hook_arm((uintptr_t) f, (uintptr_t) &get_temporary);
    } else l_warn("GetTempBuffer: unexpected code 0x%08x 0x%08x", (unsigned) f[0], (unsigned) f[1]);
    /* BuildSerializationCacheFor prepares a list of commands per script class and per kind of transfer, kept for good: 20 MB
     * in a level. The kinds below are for tools (type tree, "safe" read, JSON read and write): Unity builds such a list
     * on the spot when it finds none (FindCommandsInCache returns NULL). Kept: read, write, remap (loading and Instantiate). */
    static const struct { uint32_t at; } q[] = { { 0x735204u }, { 0x735254u }, { 0x1dd470u }, { 0x1dd48cu } };
    for (unsigned i = 0; i < sizeof(q) / sizeof(q[0]); i++) {
        uint32_t *at = (uint32_t *) (so_mod_unity.load_addr + q[i].at), w = *(volatile uint32_t *) at, nop = 0xe1a00000u;
        uint32_t to = q[i].at + 8 + ((int32_t) (w << 8) >> 6);
        if ((w >> 24) != 0xebu || (to != 0x734f34u && to != 0x73506cu)) { l_warn("serialization cache: unexpected code 0x%08x", (unsigned) w); return 0; }
        sceClibMemcpy(at, &nop, 4);      /* the text is mapped RWX, as for hook_arm; caches are flushed by the caller */
        if (*(volatile uint32_t *) at != nop) { l_warn("serialization cache: patch lost"); return 0; }
    }
    l_info("serialization cache: tool kinds left out");
    /* PlayerSettings::GetMTRenderingRuntime() */
    { FILE *no = fopen(DATA_PATH "un-coeur.txt", "r");       /* asked for by hand, */
      if (!no && (no = fopen(MT_MARK, "r"))) { l_warn("the last start did not reach the menu: drawing on the game's core this time"); remove(MT_MARK); }
      else if (!no) { FILE *m = fopen(MT_MARK, "w"); if (m) { fputs("1", m); fclose(m); } }      /* removed once the menu runs */
      uint32_t *mt = (uint32_t *) (so_mod_unity.load_addr + 0x706fecu), one = 0xe3a00001u;         /* mov r0, #1 */
      if (no) fclose(no);
      else if (*(volatile uint32_t *) mt == 0xe5d00195u) { sceClibMemcpy(mt, &one, 4); g_mt = 1; }
      else l_warn("GetMTRenderingRuntime: unexpected code 0x%08x", (unsigned) *mt);
      l_info("drawing on %s", g_mt ? "a second core" : "the game's core"); }
    /* Unity's job queue without helper threads: whoever waits for a job does it. They are tiny (some 250 waits per image in a level) and
     * waking another thread for each cost 12 ms per image on the console. "taches.txt" = 1 to 3: that many threads. */
    int helpers = 2;
    { FILE *t = fopen(DATA_PATH "taches.txt", "r"); int n = 2;
      if (t) { if (fscanf(t, "%d", &n) != 1) n = 2; fclose(t); }
      helpers = n;
      uint32_t *q = (uint32_t *) (so_mod_unity.load_addr + 0x6b4aa8u);
      if (n >= 0 && n < 4) {
          if (q[0] == 0xe3560001u && q[1] == 0xb3006001u) { q[0] = 0xe3a06000u | (unsigned) n; q[1] = 0xe1a00000u; l_info("job threads: %d", n);
              /* WaitForJobGroup: finding the queue empty, the game thread falls asleep until another thread ends the job: with nobody else,
               * for ever, if the queue only looked empty for an instant. Let it look again instead, as the other threads do. */
              uint32_t *w = (uint32_t *) (so_mod_unity.load_addr + 0x6b48fcu);
              uint32_t *r = (uint32_t *) (so_mod_unity.load_addr + 0x2f6290u);     /* free: body of EnableFrameTimeTracker */
              if (*w == 0x1a00001du && w[0x1f] == 0xeb08f1dfu) {
                  r[0] = 0xe51ff004u; r[1] = (uint32_t) (uintptr_t) &wait_for_job;
                  *w = 0xea00001du; w[0x1f] = 0xeb000000u | (((0x2f6290u - 0x6b4978u - 8) >> 2) & 0xffffffu);
              } else l_warn("WaitForJobGroup: unexpected code 0x%08x", (unsigned) *w);
              uint32_t *x = (uint32_t *) (so_mod_unity.load_addr + 0x8f10fcu);
              if (x[0] == 0xe320f001u && x[1] == 0xe12fff1eu) hook_arm((uintptr_t) x, (uintptr_t) &list_busy);      /* yield; bx lr: just the room for a jump */
              else l_warn("AtomicList::Relax: unexpected code 0x%08x 0x%08x", (unsigned) x[0], (unsigned) x[1]); }
          else l_warn("job threads: unexpected code 0x%08x 0x%08x", (unsigned) q[0], (unsigned) q[1]); } }
    /* The lists of drawing commands of each camera are written by the helper threads, each with its own recorder, and
     * played in order by the drawing thread (Unity's "legacy graphics jobs", refused for OpenGL ES in InitializeGfxDevice). 
     * Not used any more: in that mode BatchRenderer::RenderBatch never puts small objects together, and a heavy level went from 140 drawings to 1370 for the same
     * picture. File "dessin-taches.txt": with. */
    { FILE *t = fopen(DATA_PATH "dessin-taches.txt", "r");
      if (t) fclose(t);
      if (!t) l_info("drawing: small objects put together (dynamic batching)");
      else if (!helpers) l_info("drawing lists: by the game thread, no helpers");       /* the engine would wait for ever */
      else {
          uint32_t *mode = (uint32_t *) (so_mod_unity.load_addr + 0x10b7930u), *a = (uint32_t *) (so_mod_unity.load_addr + 0x4f7844u);
          if (g_mt && *mode == 6 && *a == 0x13001002u) { *mode = 3; *a = 0xe1a00000u; g_gfx_jobs = 1; l_info("drawing lists: written by the helper threads"); }
          else l_warn("drawing lists: unexpected %u 0x%08x", (unsigned) *mode, (unsigned) *a); } }
    /* SerializedFile(): its list of referenced files grows by blocks of 1024 entries (49 KB) for every open file, 5 MB in
     * all, for a few entries each. The block size is a field of the list: 16. */
    uint32_t *at = (uint32_t *) (so_mod_unity.load_addr + 0x886e80u), small = 0xe3a03010u;    /* mov r3, #16 */
    if (*(volatile uint32_t *) at == 0xe3a03b01u) sceClibMemcpy(at, &small, 4);                 /* mov r3, #1024 */
    else l_warn("SerializedFile: unexpected code 0x%08x", (unsigned) *at);
    /* GarbageCollectSharedAssets reserves its table of objects for twice their number, then rounds up: 6 MB in one piece from
     * 87000 objects. For their number: 3 MB, enough up to 174000, and it can still grow. */
    at = (uint32_t *) (so_mod_unity.load_addr + 0x701590u); small = 0xe1a01000u;                /* mov r1, r0 */
    if (*(volatile uint32_t *) at == 0xe1a01080u) sceClibMemcpy(at, &small, 4);                 /* lsl r1, r0, #1 */
    else l_warn("GarbageCollectSharedAssets: unexpected size code 0x%08x", (unsigned) *at);
    return 0;
}

/* Boehm registers writable file mappings from here as root sets. */
static void write_proc_maps(void) {
    FILE *f = fopen(DATA_PATH "proc/maps", "w");
    if (!f) return;
    so_module *m[2] = { &so_mod_mono, &so_mod_unity };
    const char *n[2] = { "libmono.so", "libunity.so" };
    for (int i = 0; i < 2; i++) {
        fprintf(f, "%08x-%08x r-xp 00000000 b3:10 %d         /data/app-lib/" ANDROID_PACKAGE "/%s\n",
                (unsigned) m[i]->text_base, (unsigned) ((m[i]->text_base + m[i]->text_size + 0xfff) & ~0xfffu), 100 + i, n[i]);
        for (int d = 0; d < m[i]->n_data; d++)
            fprintf(f, "%08x-%08x rw-p 00000000 b3:10 %d         /data/app-lib/" ANDROID_PACKAGE "/%s\n",
                    (unsigned) m[i]->data_base[d], (unsigned) (m[i]->data_base[d] + m[i]->data_size[d]) & ~3u, 100 + i, n[i]);
    }
    fclose(f);
}

int so_loader_load_and_init(char *errbuf, size_t errlen) {
    if (so_loader_check_files(errbuf, errlen) < 0)
        return -1;
    l_info("game files: %s", game_in_vpk() ? "in the program (app0:jeu/)" : DATA_PATH);
    const char *mono = file_exists(DATA_PATH "mono-origine.txt") ? MONO_SO_PATH : file_exists(game_file(MONO_O3_PATH)) ? MONO_O3_PATH : file_exists(game_file(MONO_O2_PATH)) ? MONO_O2_PATH : MONO_SO_PATH;
    if (so_loader_check_elf(mono, errbuf, errlen) < 0)
        return -1;
    if (so_loader_check_elf(UNITY_SO_PATH, errbuf, errlen) < 0)
        return -1;

    l_info("loading libmono.so at 0x%08x", (unsigned) LOAD_ADDR_MONO);
    if (so_file_load(&so_mod_mono, game_file(mono), LOAD_ADDR_MONO) < 0) {
        snprintf(errbuf, errlen, "so_file_load failed for %s", mono);
        return -1;
    }
    l_info("loaded libmono: text 0x%08x size 0x%x", (unsigned) so_mod_mono.text_base,
           (unsigned) so_mod_mono.text_size);

    l_info("loading libunity.so at 0x%08x", (unsigned) LOAD_ADDR_UNITY);
    if (so_file_load(&so_mod_unity, game_file(UNITY_SO_PATH), LOAD_ADDR_UNITY) < 0) {
        snprintf(errbuf, errlen, "so_file_load failed for %s", UNITY_SO_PATH);
        return -1;
    }
    l_info("loaded libunity: text 0x%08x size 0x%x", (unsigned) so_mod_unity.text_base,
           (unsigned) so_mod_unity.text_size);

    if (so_relocate(&so_mod_mono) < 0) {
        snprintf(errbuf, errlen, "so_relocate failed for libmono.so");
        return -1;
    }
    if (so_relocate(&so_mod_unity) < 0) {
        snprintf(errbuf, errlen, "so_relocate failed for libunity.so");
        return -1;
    }

    if (patch_flush_icache() < 0) {
        snprintf(errbuf, errlen, "libmono cacheflush patch refused (see log.txt)");
        return -1;
    }

    if (patch_unity() < 0) {
        snprintf(errbuf, errlen, "libunity.so is not Unity 2017.4.7f1's Android ARMv7 Mono player");
        return -1;
    }

    extern void nfh2_set_data_start(uintptr_t addr);
    nfh2_set_data_start(so_mod_mono.data_base[0]);
    write_proc_maps();
    resolve_imports(&so_mod_mono);
    resolve_imports(&so_mod_unity);

    so_flush_caches(&so_mod_mono);
    so_flush_caches(&so_mod_unity);

    l_info("libmono init arrays: %u", (unsigned) so_mod_mono.num_init_array);
    so_initialize(&so_mod_mono);
    l_info("libunity init arrays: %u", (unsigned) so_mod_unity.num_init_array);
#ifdef BRO_CHRONO
    extern void methods_early(void); methods_early();
#endif
    so_initialize(&so_mod_unity);

    l_success("libraries loaded: libmono=0x%08x libunity=0x%08x",
              (unsigned) so_mod_mono.load_addr, (unsigned) so_mod_unity.load_addr);
    return 0;
}
