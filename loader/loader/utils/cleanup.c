/* Between two levels, on the drawing thread: forget what the previous level left in the game's static fields.
 * A destroyed Unity object already equals null for the game, but the C# object behind it still points to everything the level
 * used (themes, enemies, textures), and a few forgotten static fields keep all of it alive: 10 to 20 MB more at each level.
 * BRO_ROOTS=ON (emulator) also lists which static field holds how much. */
#include "utils/cleanup.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <malloc.h>
#include <so_util/so_util.h>
#include "utils/logger.h"

extern so_module so_mod_mono;
typedef struct { void *klass_vtable, *sync; } obj_t;                     /* MonoObject */
typedef struct { void *vt, *sync, *bounds; uint32_t n; void *v[]; } arr_t; /* MonoArray */

static struct {
    void *(*image_loaded)(const char *); void *(*table)(void *, int); int (*rows)(void *);
    void *(*get)(void *, uint32_t); void *(*fields)(void *, void **); uint32_t (*fflags)(void *); void *(*ftype)(void *);
    int (*tcode)(void *); void *(*tclass)(void *); uint32_t (*foffset)(void *); const char *(*fname)(void *);
    void *(*oclass)(void *); void *(*parent)(void *); const char *(*cname)(void *); void *(*from_name)(void *, const char *, const char *);
    void (*sget)(void *, void *, void *); void (*sset)(void *, void *, void *); void *(*domain)(void);
    int (*generic)(void *); int (*inflated)(void *); int (*isvalue)(void *); int (*isize)(void *); void *(*element)(void *); int (*esize)(void *);
    void *uobject; int ready;
} m;

static int init(void) {
    if (m.ready) return m.ready > 0;
    m.ready = -1;
    const struct { void *to; const char *n; } s[] = {
        { &m.image_loaded, "mono_image_loaded" }, { &m.table, "mono_image_get_table_info" }, { &m.rows, "mono_table_info_get_rows" },
        { &m.get, "mono_class_get" }, { &m.fields, "mono_class_get_fields" }, { &m.fflags, "mono_field_get_flags" }, { &m.ftype, "mono_field_get_type" },
        { &m.tcode, "mono_type_get_type" }, { &m.tclass, "mono_class_from_mono_type" }, { &m.foffset, "mono_field_get_offset" }, { &m.fname, "mono_field_get_name" },
        { &m.oclass, "mono_object_get_class" }, { &m.parent, "mono_class_get_parent" }, { &m.cname, "mono_class_get_name" }, { &m.from_name, "mono_class_from_name" },
        { &m.sget, "mono_field_static_get_value" }, { &m.sset, "mono_field_static_set_value" }, { &m.domain, "mono_domain_get" },
        { &m.generic, "mono_class_is_generic" }, { &m.inflated, "mono_class_is_inflated" }, { &m.isvalue, "mono_class_is_valuetype" }, { &m.isize, "mono_class_instance_size" },
        { &m.element, "mono_class_get_element_class" }, { &m.esize, "mono_class_array_element_size" } };
    for (unsigned i = 0; i < sizeof s / sizeof *s; i++) {
        uintptr_t f = so_symbol(&so_mod_mono, s[i].n);
        if (!f) { l_warn("cleanup: %s missing", s[i].n); return 0; }
        *(uintptr_t *) s[i].to = f;
    }
    void *img = m.image_loaded("UnityEngine.CoreModule");
    if (!img || !(m.uobject = m.from_name(img, "UnityEngine", "Object"))) return 0;
    m.ready = 1;
    return 1;
}
static int is_unity(void *k) { for (; k; k = m.parent(k)) if (k == m.uobject) return 1; return 0; }
/* UnityEngine.Object has one field, m_CachedPtr, right after the header: zero once destroyed. */
static int is_dead(void *o) { return o && !((uintptr_t *) o)[2] && is_unity(m.oclass(o)); }
/* The vtable if the class is already in use, without creating it (as mono_class_vtable reads it in this libmono). */
static void *used_vtable(void *k, uint32_t domain_id) {
    uint8_t *ri = *(uint8_t **) ((uint8_t *) k + 0x98);
    return ri && *(uint16_t *) ri >= domain_id ? ((void **) (ri + 4))[domain_id] : NULL;
}
static const char *const images[] = { "Assembly-CSharp", "Assembly-CSharp-firstpass", "BitCode", "BitCode.AssetManagement", "Rewired_Core", "UnityEngine.UI",
    "UnityEngine.CoreModule", "mscorlib", "System", "System.Core", "UnityEngine.Networking", "MultiplayerImport", "Sisus.OdinSerializer", "UnityEngine.IMGUIModule", "UnityEngine.UIElementsModule" };

typedef void (*visit_t)(void *k, void *vt, void *f, int code);
static void each_static(visit_t fn, int n_images) {
    uint32_t id = *(uint32_t *) ((uint8_t *) m.domain() + 84);
    for (int i = 0; i < n_images; i++) {
        void *img = m.image_loaded(images[i]);
        int n = img ? m.rows(m.table(img, 2 /* TypeDef */)) : 0;
        for (int r = 1; r <= n; r++) {
            void *k = m.get(img, 0x02000000u | r);
            if (!k || m.generic(k)) continue;
            /* and its generic parents, SingletonMono<Registry> for Registry: no metadata row leads to them */
            for (void *c = k; c; c = m.parent(c)) {
                if (c != k && !m.inflated(c)) continue;
                void *vt = used_vtable(c, id), *it = NULL, *f;
                if (vt) while ((f = m.fields(c, &it))) {
                    uint32_t fl = m.fflags(f);
                    if ((fl & 0x10) && !(fl & 0x40) && m.foffset(f) != (uint32_t) -1) fn(c == k ? c : k, vt, f, m.tcode(m.ftype(f)));
                }
            }
        }
    }
}

static unsigned g_fields, g_items;
uint32_t cleanup_pass;
/* The network registry keeps the destroyed Map, whose fields keep every theme it loaded: 60 000 objects. Let them go; between two
 * levels keep the theme in use and the shared objects, which the next level would load again. */
static int g_in_campaign;
static void forget_themes(void *map) {
    void *it = NULL, *f, *active = NULL, *k = m.oclass(map); unsigned n = 0;
    if (strcmp(m.cname(k), "Map")) return;
    while ((f = m.fields(k, &it))) if (!(m.fflags(f) & 0x10) && strstr(m.fname(f), "activeTheme")) {
        void **at = (void **) ((uint8_t *) map + m.foffset(f)); active = *at; if (!g_in_campaign) *at = NULL;
    }
    it = NULL;
    while ((f = m.fields(k, &it))) {
        if ((m.fflags(f) & 0x10) || m.tcode(m.ftype(f)) != 0x12) continue;
        void *ref = *(void **) ((uint8_t *) map + m.foffset(f)), *c = ref ? m.oclass(ref) : NULL;
        for (; c && strcmp(m.cname(c), "AssetBundleReference"); c = m.parent(c)) ;
        if (!c) continue;
        void *it2 = NULL, *g;
        while ((g = m.fields(c, &it2))) if (!strcmp(m.fname(g), "objectReference")) {
            void **at = (void **) ((uint8_t *) ref + m.foffset(g));
            if (*at && !(g_in_campaign && (*at == active || strstr(m.cname(m.oclass(*at)), "SharedLevel")))) { *at = NULL; n++; }
        }
    }
    l_info("cleanup: %u asset references of the last map dropped", n);
}
/* Registry, the network table, keeps every object of the last level until the next one registers its own: 15 to 22 MB held during
 * the whole load. Its destroyed entries: null where the game tests for it (ComponentsToSync); elsewhere a destroyed Transform, which
 * holds nothing and still answers Equals(null) like the entry it replaces. */
static void *field_of(void *o, const char *name) {
    void *f, *k = m.oclass(o);
    for (; k; k = m.parent(k)) { void *it = NULL; while ((f = m.fields(k, &it))) if (!(m.fflags(f) & 0x10) && !strcmp(m.fname(f), name)) return *(void **) ((uint8_t *) o + m.foffset(f)); }
    return NULL;
}
static void forget_registry(void *reg) {
    void *dict[3] = { field_of(reg, "components"), field_of(reg, "keys"), field_of(reg, "componentsToSync") }, *light = NULL;
    arr_t *a[3]; unsigned n = 0;
    for (int i = 0; i < 3; i++) if (!dict[i] || !(a[i] = field_of(dict[i], i == 1 ? "keySlots" : "valueSlots"))) { l_warn("cleanup: Registry: dictionary %d not found", i); return; }
    for (uint32_t i = 0; i < a[0]->n && !light; i++) if (is_dead(a[0]->v[i]) && !strcmp(m.cname(m.oclass(a[0]->v[i])), "Transform")) light = a[0]->v[i];
    for (int d = 0; d < 3; d++) for (uint32_t i = 0; i < a[d]->n; i++)
        if (is_dead(a[d]->v[i])) { if (d == 2) a[d]->v[i] = NULL; else if (light) a[d]->v[i] = light; n++; }
    l_info("cleanup: %u destroyed objects taken out of the registry", n);
}
static void forget(void *k, void *vt, void *f, int code) {
    void *o = NULL;
    if (code != 0x12 && code != 0x1d && code != 0x14 && code != 0x15) return;   /* class, array, [,] array, generic */
    if (code == 0x15 && m.isvalue(m.tclass(m.ftype(f)))) return;
    m.sget(vt, f, &o);
    if (!o) return;
    if (code == 0x12) {
        if (!strcmp(m.cname(m.oclass(o)), "Registry")) { static uint32_t done; if (done != cleanup_pass) { done = cleanup_pass; forget_registry(o); } }
        if (!is_dead(o)) return;
        forget_themes(o);
        if (m.fflags(f) & 0x20) return;                                  /* readonly */
        m.sset(vt, f, NULL); g_fields++;
#ifdef BRO_ROOTS
        l_info("cleanup: %s.%s", m.cname(k), m.fname(f));
#endif
    }
    /* An array, or the array inside a List: a destroyed element already equals null for the game. */
    if (code == 0x15) {
        if (strcmp(m.cname(m.oclass(o)), "List`1")) return;
        void *it = NULL, *g, *items = NULL;
        while ((g = m.fields(m.oclass(o), &it))) if (!strcmp(m.fname(g), "_items")) items = *(void **) ((uint8_t *) o + m.foffset(g));
        if (!(o = items)) return;
        code = 0x1d;
    }
    if (code == 0x1d || code == 0x14) {
        arr_t *a = o; void *e = m.element(m.oclass(o)); unsigned was = g_items;
        if (!e || m.isvalue(e) || !is_unity(e)) return;
        for (uint32_t i = 0; i < a->n; i++) if (is_dead(a->v[i])) { a->v[i] = NULL; g_items++; }
#ifdef BRO_ROOTS
        if (g_items - was > 50) l_info("cleanup: %s.%s: %u destroyed elements of %u", m.cname(k), m.fname(f), g_items - was, (unsigned) a->n);
#endif
        (void) was;
    }
    (void) k;
}
void cleanup_statics(const void *next) {
    if (!init()) return;
    /* next: the name of the scene to come, a C# string. All levels share the scene "Test Evan2". */
    static const char lv[] = "Test Evan2"; const uint32_t *str = next; g_in_campaign = str && str[2] == sizeof lv - 1;
    for (unsigned i = 0; g_in_campaign && i < sizeof lv - 1; i++) if (((const uint16_t *) (str + 3))[i] != (uint8_t) lv[i]) g_in_campaign = 0;
    g_fields = g_items = 0; cleanup_pass++;
    each_static(forget, 2);
    l_info("cleanup: %u static fields and %u array elements pointed to destroyed objects", g_fields, g_items);
}

#ifdef BRO_ROOTS
#define V (1u << 21)
static uint32_t *g_seen; static void **g_todo; static unsigned g_top, g_count, g_dead; static uint32_t g_bytes;
static void push(void *o) {
    if (!o || ((uintptr_t) o & 7) || (uintptr_t) o < 0x81000000u) return;
    uint32_t h = ((uint32_t) o >> 3) * 2654435761u >> 11;
    while (g_seen[h]) { if (g_seen[h] == (uint32_t) o) return; h = (h + 1) & (V - 1); }
    if (g_top < V / 2) { g_seen[h] = (uint32_t) o; g_todo[g_top++] = o; }
}
static void refs(void *base, void *k, int depth) {
    for (; k; k = m.parent(k)) {
        void *it = NULL, *f;
        while ((f = m.fields(k, &it))) {
            if (m.fflags(f) & 0x10) continue;
            void *t = m.ftype(f); int c = m.tcode(t); uint8_t *at = (uint8_t *) base + m.foffset(f);
            if (c == 0x15) { if (!m.isvalue(m.tclass(t))) c = 0x12; else c = 0x11; }
            if (c == 0x0e || c == 0x12 || c == 0x1c || c == 0x1d || c == 0x14) push(*(void **) at);
            else if (c == 0x11 && depth < 4 && m.tclass(t) != k) refs(at - 8, m.tclass(t), depth + 1);
        }
        if (depth) break;
    }
}
static void walk(void) {
    while (g_top) {
        void *o = g_todo[--g_top], *k = m.oclass(o); const char *n = m.cname(k); size_t l = strlen(n);
        g_count++;
        if (l > 2 && n[l - 1] == ']') {
            arr_t *a = o; void *e = m.element(k); int sz = m.esize(e);
            g_bytes += 16 + a->n * sz;
            if (a->n > 4000000) continue;
            if (!m.isvalue(e)) { for (uint32_t i = 0; i < a->n; i++) push(a->v[i]); }
            else if (sz > 8) for (uint32_t i = 0; i < a->n; i++) refs((uint8_t *) a->v + i * sz - 8, e, 1);
        } else if (!strcmp(n, "String")) g_bytes += 14 + 2 * ((uint32_t *) o)[2];
        else { g_bytes += m.isize(k); if (is_dead(o)) g_dead++; refs(o, k, 0); }
    }
}
static void root(void *k, void *vt, void *f, int code) {
    void *o = NULL;
    if (code != 0x0e && code != 0x12 && code != 0x1c && code != 0x1d && code != 0x14 && code != 0x15) return;
    if (code == 0x15 && m.isvalue(m.tclass(m.ftype(f)))) return;
    m.sget(vt, f, &o);
    if (!o) return;
    g_count = g_dead = g_bytes = 0;
    push(o); walk();
    if (g_bytes > 150000 || g_dead > 20) l_info("root: %u KB %u objects %u destroyed: %s.%s", (unsigned) g_bytes / 1024, g_count, g_dead, m.cname(k), m.fname(f));
}
void cleanup_roots(void) {
    if (!init()) return;
    g_seen = calloc(V, 4); g_todo = malloc(V / 2 * 4);
    if (g_seen && g_todo) each_static(root, sizeof images / sizeof *images);
    else l_warn("roots: no memory");
    free(g_seen); free(g_todo); g_top = 0;
}
#endif

#ifdef BRO_ROOTS
/* Every live Unity object: "vtable offset, instance id, KB x1024 as Unity counts it, game object id, class, name". Read by scripts/objets.py. */
extern so_module so_mod_unity;
/* Who refers directly to a theme: static fields and live scripts, through plain C# objects only. */
static const char *g_from, *g_field; static int g_from_id;
static void holders_walk(void *o) {
    push(o);
    while (g_top) {
        void *x = g_todo[--g_top], *k = m.oclass(x); const char *n = m.cname(k); size_t l = strlen(n);
        if (x != o && is_unity(k)) {
            if (strstr(n, "ThemeHolder") || strstr(n, "SharedLevelObjects") || !strcmp(n, "Map")) l_info("holds %s (%s): %s.%s id %d", n, is_dead(x) ? "destroyed" : "alive", g_from, g_field, g_from_id);
            continue;
        }
        if (l > 2 && n[l - 1] == ']') { arr_t *a = x; void *e = m.element(k); int sz = m.esize(e); if (a->n > 4000000) continue;
            if (!m.isvalue(e)) { for (uint32_t i = 0; i < a->n; i++) push(a->v[i]); }
            else if (sz > 8) for (uint32_t i = 0; i < a->n; i++) refs((uint8_t *) a->v + i * sz - 8, e, 1);
        } else if (strcmp(n, "String")) refs(x, k, 0);
    }
}
static void holder_root(void *k, void *vt, void *f, int code) {
    void *o = NULL;
    if (code != 0x12 && code != 0x1c && code != 0x1d && code != 0x14 && code != 0x15) return;
    if (code == 0x15 && m.isvalue(m.tclass(m.ftype(f)))) return;
    m.sget(vt, f, &o); if (!o) return;
    g_from = m.cname(k); g_field = m.fname(f); g_from_id = 0;
    if (is_unity(m.oclass(o))) { const char *n = m.cname(m.oclass(o)); if (strstr(n, "ThemeHolder") || strstr(n, "SharedLevel")) l_info("holds %s: static %s.%s", n, g_from, g_field); return; }
    memset(g_seen, 0, V * 4); holders_walk(o);
}
void cleanup_holders(void) {
    if (!init()) return;
    g_seen = calloc(V, 4); g_todo = malloc(V / 2 * 4);
    if (!g_seen || !g_todo) { l_warn("holders: no memory"); free(g_seen); free(g_todo); return; }
    each_static(holder_root, sizeof images / sizeof *images);
    void *(*target)(uint32_t) = (void *(*)(uint32_t)) so_symbol(&so_mod_mono, "mono_gchandle_get_target");
    uintptr_t base = so_mod_unity.load_addr; uint32_t **map = *(uint32_t ***) (base + 0x1124a38u), *node = map[0], slots = (uint32_t) map[1] / 4 + 1;
    memset(g_seen, 0, V * 4); unsigned seen = 0;
    for (uint32_t i = 0; i < slots; i++, node += 3) {
        if (node[0] >= 0xfffffffeu) continue;
        uint32_t *o = (uint32_t *) node[2]; if (!o || o[0] - base != 0x10e3a5cu) continue;
        void *mo = o[5] == 2 ? (void *) o[6] : o[4] != 0xffffffffu ? target(o[4]) : NULL; if (!mo) continue;
        if (++seen % 64 == 0) memset(g_seen, 0, V * 4);
        g_from = m.cname(m.oclass(mo)); g_field = "(script)"; g_from_id = (int) o[1];
        if (strstr(g_from, "ThemeHolder") || strstr(g_from, "SharedLevel")) continue;
        holders_walk(mo);
    }
    l_info("holders: %u scripts read", seen);
    free(g_seen); free(g_todo); g_seen = NULL; g_todo = NULL; g_top = 0;
}
void cleanup_census(const char *when) {
    static int n;
    if (!init()) return;
    char path[96]; snprintf(path, sizeof path, DATA_PATH "objets-%d.txt", n++);
    FILE *f = fopen(path, "w"); if (!f) return;
    uintptr_t base = so_mod_unity.load_addr;
    uint32_t **map = *(uint32_t ***) (base + 0x1124a38u);
    uint32_t *node = map[0], slots = (uint32_t) map[1] / 4 + 1;
    struct mallinfo mi = mallinfo();
    fprintf(f, "# %s slots=%u alive=%u heap=%u\n", when, (unsigned) slots, (unsigned) (uint32_t) map[2], (unsigned) mi.uordblks);
    for (uint32_t i = 0; i < slots; i++, node += 3) {
        if (node[0] >= 0xfffffffeu) continue;
        uint32_t *o = (uint32_t *) node[2]; if (!o) continue;
        uint32_t vt = o[0] - base; const char *k = "", *name = ""; int go = 0;
        void **v = (void **) o[0];
        if (vt == 0x10e3a5cu) { void **c = (void **) o[17]; if (c && c[1]) k = m.cname(c[1]); }
        name = ((const char *(*)(void *)) v[10])(o);
        uint32_t *g = (uint32_t *) o[7];
        if (g && !((uint32_t) g & 3) && (uint32_t) g > 0x81000000u && g[0] - base == 0x10dba24u) go = (int) g[1];
        fprintf(f, "%x %d %d %s|%.60s\n", (unsigned) vt, (int) o[1], go, k, name ? name : "");
    }
    fclose(f);
    l_info("census: %s", path);
}
#endif
