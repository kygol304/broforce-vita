/* lzcache.c -- unpacked pieces of the asset bundles, kept while loading.
 * The bundles are cut into compressed blocks of 128 KB, and Unity keeps one unpacked block per bundle: reading objects scattered over the file, it unpacks
 * the same ones again and again, 830 MB before the main menu. The last ones stay here, in one large piece of the heap taken when there is room (start, between
 * two levels) and given back as soon as the level runs or a request finds no memory. Replaces ArchiveStorageReader::FillChunkCachedBlock.
 *
 * Reading ahead: the scenery of a theme and the common objects are always read in the same order. That order (places in the files only) was noted once
 * (BRO_ORDRE, emulator) and comes with the program, app0:ordre/<asset>.bin. While the game's thread puts the objects together, another core reads and unpacks the next
 * blocks: neither the card nor the unpacking is waited for. Whatever is not as noted is read the ordinary way. File ux0:data/broforce/avance.txt: not used. */
#include <malloc.h>
#include <so_util/so_util.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include "reimpl/lzcache.h"
#include "utils/loadtime.h"
#include "utils/logger.h"
#include "utils/paths.h"
extern so_module so_mod_unity;
#define BLOCK (128u * 1024)
#define MAX 128
int (*g_fill_block)(uint8_t *reader, uint32_t *block);         /* the original, through a relay */
/* A block: its file (hash of the name), its place there, its two sizes. pin: unpacked ahead, not used yet. busy: being unpacked. */
typedef struct { uint32_t file, at, packed, size; } place;
static struct { place p; uint32_t used; uint8_t pin, busy; } g_key[MAX];
static uint8_t *g_mem; static uint32_t g_slots, g_clock, g_hits, g_misses;
static volatile int g_lock;
static void lock(void) { for (int n = 0; __sync_lock_test_and_set(&g_lock, 1); n++) if (n > 50) sceKernelDelayThread(20); }
static void unlock(void) { __sync_lock_release(&g_lock); }
static int same(const place *a, const place *b) { return a->at == b->at && a->packed == b->packed && a->file == b->file && a->size == b->size; }
static int find(const place *p) { for (uint32_t i = 0; i < g_slots; i++) if (same(&g_key[i].p, p)) return (int) i; return -1; }
static int victim(void) {
    int old = -1;
    for (uint32_t i = 0; i < g_slots; i++) if (!g_key[i].pin && !g_key[i].busy && (old < 0 || g_key[i].used < g_key[old].used)) old = (int) i;
    return old;
}

void lzcache_take(void) {
    if (g_mem) return;
    static const uint32_t slots[] = { 128, 96, 64, 32 };
    for (int i = 0; i < 4; i++) {
        uint8_t *p = memalign(64, slots[i] * BLOCK);
        if (!p) continue;
        lock();
        memset(g_key, 0, sizeof g_key); g_slots = slots[i]; g_mem = p; g_hits = g_misses = 0;
        unlock();
        l_info("bundles: %u MB set aside for unpacked blocks", (unsigned) (slots[i] / 8));
        return;
    }
    l_info("bundles: no room for unpacked blocks");
}
unsigned lzcache_size(void) { return g_mem ? g_slots * BLOCK : 0; }

/* ---- reading ahead ---- */
#define FILES 8
#define PIECE (256u * 1024)               /* read at once at most */
#define GAP (16u * 1024)                  /* read for nothing rather than ask the card twice */
static struct { char name[FILES][96]; uint32_t hash[FILES]; SceUID fd[FILES]; uint32_t files, places, steps; place *place; uint16_t *step; } g_a;
static volatile int g_run, g_stopping; static volatile SceUID g_self = -1; static volatile uint32_t g_at; static volatile SceUID g_th = -1;
static char g_asset[48]; static volatile int g_open; static uint32_t g_lost;
static uint32_t g_early, g_late, g_strange, g_reads, g_kb;
static uint32_t hash(const char *s) { uint32_t h = 2166136261u; for (; *s; s++) h = (h ^ (uint8_t) *s) * 16777619u; return h ? h : 1; }
static int ahead(SceSize n, void *a) {
    (void) n; (void) a; g_self = sceKernelGetThreadId();
    static uint8_t *room; if (!room) room = memalign(64, PIECE + 64);
    int (*unpack)(const void *, void *, int, int) = (int (*)(const void *, void *, int, int)) (so_mod_unity.load_addr + 0x7a3bcu);
    uint32_t window = g_slots * 3 / 5;
    while (g_run && room) {
        /* the first block of the coming ones that is not here, and those that follow it in the file, if they are needed soon too */
        struct { uint16_t place; int slot; } todo[16]; int k = 0;
        lock();
        if (!g_mem) { unlock(); break; }
        uint32_t from = g_at, to = from, coming = 0, end = 0; const place *first = NULL;
        for (uint32_t i = 0; i < g_slots; i++) g_key[i].pin = 0;               /* only what the coming steps need is held back */
        for (; to < g_a.steps && coming < window; to++, coming++) { int i = find(&g_a.place[g_a.step[to]]); if (i >= 0) g_key[i].pin = 1; }
        for (to = from, coming = 0; to < g_a.steps && coming < window && k < 16; to++, coming++) {
            const place *p = &g_a.place[g_a.step[to]]; int s;
            if (find(p) >= 0 || (first && !(p->file == first->file && p->at >= end && p->at - end <= GAP && p->at + p->packed - first->at <= PIECE))) continue;
            if ((s = victim()) < 0) break;
            if (!first) first = p;
            end = p->at + p->packed; g_key[s].p = *p; g_key[s].busy = 1; todo[k].place = g_a.step[to]; todo[k++].slot = s;
        }
        unlock();
        if (!first) { if (to >= g_a.steps) break; sceKernelDelayThread(500); continue; }
        int ok = 0; for (uint32_t f = 0; f < g_a.files; f++) if (g_a.hash[f] == first->file) {
            if (g_a.fd[f] == 0) g_a.fd[f] = sceIoOpen(game_file(g_a.name[f]), SCE_O_RDONLY, 0);
            ok = g_a.fd[f] > 0 && sceIoPread(g_a.fd[f], room, end - first->at, first->at) == (int) (end - first->at);
        }
#ifdef BRO_CARTE
        sceKernelDelayThread(2600 + (end - first->at) / 18);
#endif
        g_reads++; g_kb += (end - first->at) / 1024;
        for (int j = 0; j < k; j++) {
            const place *p = &g_a.place[todo[j].place]; int s = todo[j].slot;
            int good = ok && unpack(room + (p->at - first->at), g_mem + s * BLOCK, (int) p->packed, (int) p->size) == (int) p->size;
            lock();
            if (good) { g_key[s].pin = 1; g_key[s].used = ++g_clock; } else memset(&g_key[s].p, 0, sizeof(place));
            g_key[s].busy = 0;
            unlock();
        }
        if (!ok) { l_warn("reading ahead: failed at %x", (unsigned) first->at); break; }
    }
    return 0;
}
static void stop(void) {
    /* two threads can ask for it at once (no memory left): the second waits until the first is through */
    while (__sync_lock_test_and_set(&g_stopping, 1)) sceKernelDelayThread(200);
    SceUID th = __sync_lock_test_and_set(&g_th, -1);
    if (th < 0) { __sync_lock_release(&g_stopping); return; }
    g_run = 0; sceKernelWaitThreadEnd(th, NULL, NULL); sceKernelDeleteThread(th); g_self = -1;
    lock();
    for (int i = 0; i < MAX; i++) g_key[i].pin = 0;
    place *p = g_a.place; for (uint32_t f = 0; f < g_a.files; f++) if (g_a.fd[f] > 0) sceIoClose(g_a.fd[f]);
    memset(&g_a, 0, sizeof g_a);
    unlock();
    free(p); __sync_lock_release(&g_stopping);
}
#ifdef BRO_ORDRE
static place *n_place; static uint16_t *n_step; static uint32_t n_places, n_steps; static char n_name[FILES][96]; static uint32_t n_files; static int n_on;
static void note(const place *p, const char *file) {
    if (!n_on || n_steps >= 60000) return;
    uint32_t i = 0; while (i < n_places && !same(&n_place[i], p)) i++;
    if (i == n_places) { if (n_places >= 8000) return; n_place[n_places++] = *p; }
    uint32_t f = 0; while (f < n_files && strcmp(n_name[f], file)) f++;
    if (f == n_files && f < FILES) strncpy(n_name[n_files++], file, 95);
    if (!n_steps || n_step[n_steps - 1] != i) n_step[n_steps++] = (uint16_t) i;
}
#endif
static void file_name(const char *asset, const char *dir, char *out, size_t n) {
    char b[48]; int k = 0; for (; asset[k] && k < 47; k++) b[k] = asset[k] == ' ' ? '_' : asset[k];
    b[k] = 0; sceClibSnprintf(out, n, "%s%s.bin", dir, b);
}
void lzcache_ahead(const char *asset) {
    if (g_th >= 0 && !strncmp(g_asset, asset, sizeof g_asset - 1)) return;           /* already under way */
    stop(); strncpy(g_asset, asset, sizeof g_asset - 1);
#ifdef BRO_ORDRE
    (void) ahead;
    if (!n_place) { n_place = malloc(8000 * sizeof(place)); n_step = malloc(60000 * 2); }
    n_places = n_steps = n_files = 0; memset(n_name, 0, sizeof n_name); n_on = 1;
    return;
#endif
    static int off = -1;
    if (off < 0) { FILE *f = fopen(DATA_PATH "avance.txt", "r"); off = f != NULL; if (f) fclose(f); }
    if (off || !g_mem || g_slots < 64) return;
    char name[96]; file_name(asset, "app0:ordre/", name, sizeof name);
    FILE *f = fopen(name, "rb"); uint32_t h[4];
    if (!f) { l_info("reading ahead: no order known for %s", asset); return; }
    int ok = fread(h, sizeof h, 1, f) == 1 && h[0] == 0x31524f42u && h[1] <= FILES && h[2] <= 8000 && h[3] <= 60000 && fread(g_a.name, sizeof g_a.name, 1, f) == 1;
    if (ok) {
        g_a.place = malloc(h[2] * sizeof(place) + h[3] * 2);
        ok = g_a.place && fread(g_a.place, sizeof(place), h[2], f) == h[2] && fread(g_a.place + h[2], 2, h[3], f) == h[3];
    }
    fclose(f);
    if (!ok) { free(g_a.place); memset(&g_a, 0, sizeof g_a); l_warn("reading ahead: %s unreadable", name); return; }
    g_a.files = h[1]; g_a.places = h[2]; g_a.steps = h[3]; g_a.step = (uint16_t *) (g_a.place + h[2]);
    for (uint32_t i = 0; i < g_a.files; i++) { g_a.name[i][95] = 0; g_a.hash[i] = hash(g_a.name[i]); }
    for (uint32_t i = 0; i < g_a.places; i++) if (g_a.place[i].packed > PIECE || g_a.place[i].size > BLOCK) { free(g_a.place); memset(&g_a, 0, sizeof g_a); return; }
    for (uint32_t i = 0; i < g_a.steps; i++) if (g_a.step[i] >= g_a.places) { free(g_a.place); memset(&g_a, 0, sizeof g_a); return; }
    g_at = 0; g_open = 0; g_lost = 0; g_early = g_late = g_strange = g_reads = g_kb = 0; g_run = 1;
    g_th = sceKernelCreateThread("bro_ahead", ahead, 0x10000100 - 10, 0x8000, 0, 0, NULL);
    if (g_th < 0) g_th = sceKernelCreateThread("bro_ahead", ahead, 0xa0, 0x8000, 0, 0, NULL);
    if (g_th < 0 || sceKernelStartThread(g_th, 0, NULL) < 0) { g_run = 0; if (g_th >= 0) sceKernelDeleteThread(g_th); g_th = -1; free(g_a.place); memset(&g_a, 0, sizeof g_a); }
}
void lzcache_ahead_begin(const char *asset) { g_open = g_th >= 0 && !strncmp(g_asset, asset, sizeof g_asset - 1); }      /* from now on its blocks are asked for */
void lzcache_ahead_end(const char *asset) {
    if (g_th >= 0 && strncmp(g_asset, asset, sizeof g_asset - 1)) return;
    g_open = 0;
#ifdef BRO_ORDRE
    if (n_on) {
        n_on = 0; char name[128]; file_name(asset, DATA_PATH "ordre-", name, sizeof name);
        FILE *f = n_steps > 8 ? fopen(name, "wb") : NULL; uint32_t h[4] = { 0x31524f42u, n_files, n_places, n_steps };
        if (f) { fwrite(h, sizeof h, 1, f); fwrite(n_name, sizeof n_name, 1, f); fwrite(n_place, sizeof(place), n_places, f); fwrite(n_step, 2, n_steps, f); fclose(f); }
        l_info("order: %s: %u files, %u blocks, %u steps", asset, (unsigned) n_files, (unsigned) n_places, (unsigned) n_steps);
    }
#endif
    if (g_th < 0) return;
    uint32_t steps = g_a.steps; stop();
    l_info("reading ahead: %s: %u blocks ready, %u waited for, %u not expected, step %u of %u; %u KB in %u reads", asset, (unsigned) g_early, (unsigned) g_late, (unsigned) g_strange, (unsigned) g_at, (unsigned) steps, (unsigned) g_kb, (unsigned) g_reads);
}
int lzcache_drop(const char *why) {
    if (!g_mem) return 0;
    if (sceKernelGetThreadId() == g_self) return 0;         /* the reader itself */
    if (g_th >= 0) l_info("reading ahead: stopped (%s)", why);
    stop();                                                 /* memory is needed in the middle of an asset: the thread first, it writes there */
    lock();
    uint8_t *p = g_mem; g_mem = NULL;
    unlock();
    if (!p) return 0;
    free(p);
    l_info("bundles: unpacked blocks given back (%s): %u found again, %u unpacked", why, (unsigned) g_hits, (unsigned) g_misses);
    return 1;
}
/* The path of the bundle, in Unity's own object. */
static const char *path_of(const uint8_t *reader) {
    static volatile int at;                                 /* the same place in every reader */
    if (at && reader[at] == '/' && memchr(reader + at, 0, 0x928 - at) && strstr((const char *) reader + at, ".assetbundle")) return (const char *) reader + at;
    for (int i = 0x4f8; i < 0x928; i++) if (reader[i] == '/' && memchr(reader + i, 0, 0x928 - i) && strstr((const char *) reader + i, ".assetbundle")) { at = i; return (const char *) reader + i; }
    static int said; if (!said++) l_warn("bundles: no path at the expected place");
    return NULL;
}
int lzcache_fill(uint8_t *reader, uint32_t *block) {
    uint32_t index = block[0], table = *(uint32_t *) (reader + 0x90);
    const uint32_t *info = (const uint32_t *) (uintptr_t) (table + index * 12), *where = (const uint32_t *) (uintptr_t) (*(uint32_t *) (reader + 0xb8) + index * 8);
    uint32_t size = info[0], packed = info[1]; const char *path;
    if (!g_mem || size > BLOCK || size == packed || where[1] || *(uint32_t *) (reader + 0x92c) || reader[0x97c] || !(path = path_of(reader))) return g_fill_block(reader, block);
    const char *base = strrchr(path, '/') + 1; char full[96]; sceClibSnprintf(full, sizeof full, "%s%s", DATA_PATH "Game_Data/StreamingAssets/", base);
    place p = { hash(full), where[0] + *(uint32_t *) (reader + 0x928), packed, size };
    if ((block[5] & 0x7fffffffu) < size) ((void (*)(uint32_t *, uint32_t)) (so_mod_unity.load_addr + 0x1d7594u))(block + 2, size);     /* its buffer: dynamic_array::reserve */
#ifdef BRO_ORDRE
    note(&p, full);
#endif
    uint32_t t = sceKernelGetProcessTimeLow(); int waited = 0, noted = 0;
    lock();
    if (g_th >= 0 && g_open && g_a.steps) {                 /* where are we in the order? */
        uint32_t s = g_at, to = s + 64 < g_a.steps ? s + 64 : g_a.steps;
        while (s < to && !same(&g_a.place[g_a.step[s]], &p)) s++;
        if (s == to && ++g_lost > 8) { while (s < g_a.steps && !same(&g_a.place[g_a.step[s]], &p)) s++; to = g_a.steps; }     /* a large part of it was already in memory */
        if (s < to) { g_at = s + 1; g_lost = 0; noted = 1; } else g_strange++;
    }
    for (int i; g_mem && (i = find(&p)) >= 0; ) {
        if (g_key[i].busy) { unlock(); waited = 1; sceKernelDelayThread(100); lock(); continue; }
        sceClibMemcpy((void *) (uintptr_t) block[2], g_mem + i * BLOCK, size);
        g_key[i].used = ++g_clock; g_key[i].pin = 0; g_hits++; if (noted) { if (waited) g_late++; else g_early++; }
        unlock();
        block[4] = size; block[1] = 0;
        if (waited) loadtime_add(TM_WAIT, t);
        return 0;
    }
    if (noted) g_late++;
    unlock();
    int r = g_fill_block(reader, block);
    loadtime_add(TM_UNPACK, t);
    if (r != 0 || block[4] != size) return r;
    lock();
    int s;
    if (g_mem && find(&p) < 0 && (s = victim()) >= 0) {
        memset(&g_key[s].p, 0, sizeof(place));
        sceClibMemcpy(g_mem + s * BLOCK, (const void *) (uintptr_t) block[2], size);
        g_key[s].p = p; g_key[s].used = ++g_clock; g_misses++;
    }
    unlock();
    return r;
}
