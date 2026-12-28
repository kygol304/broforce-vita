/* Fast reading of base.apk and of every other large file opened for reading (asset bundles, level data: newlib's 1 KB reads made
 * the loads several times longer than the card needs).
 * base.apk: Unity opens the archive again for every assembly, twice, and newlib reads it 1 KB at a time:
 * on the console that is most of the black start. Here all openings share one descriptor, the archive's directory stays in
 * memory, small reads go through a buffer and large ones go straight to the caller's memory. */
#include "reimpl/apkfile.h"
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "utils/logger.h"
#include "utils/paths.h"

#define BUF 8192
unsigned apk_ms, apk_kb, apk_reads, apk_opens, big_ms, big_kb, big_reads, big_opens;
static uint64_t g_us;
static SceUID g_fd = -1;
static int64_t g_size, g_tail_at;
static uint8_t *g_tail;              /* the archive's directory and what follows */

typedef struct { int64_t pos, at, size, tail_at; SceUID fd; int own, have; uint8_t buf[BUF]; } apk_t;

static int raw_read_fd(SceUID fd, int own, void *to, int n, int64_t at) {
    uint64_t t = sceKernelGetProcessTimeWide();
    int done = 0;
    while (done < n) {
        int r = sceIoPread(fd, (char *) to + done, n - done, at + done);
        if (r < 0) { if (!done) done = -1; break; }
        if (!r) break;
        done += r;
    }
    t = sceKernelGetProcessTimeWide() - t;
    if (own) {      /* several threads: the figures are only an indication */
        static uint64_t us, bytes;
        us += t; big_ms = (unsigned) (us / 1000); big_reads++;
        if (done > 0) { bytes += done; big_kb = (unsigned) (bytes / 1024); }
    } else {
        g_us += t; apk_ms = (unsigned) (g_us / 1000);
        apk_reads++; if (done > 0) apk_kb += (unsigned) done / 1024;
    }
    return done;
}
static int raw_read(void *to, int n, int64_t at) { return raw_read_fd(g_fd, 0, to, n, at); }

static int apk_ready(const char *path) {
    static volatile int once;
    if (__sync_bool_compare_and_swap(&once, 0, 1)) {
        uint8_t e[22]; uint32_t off;
        g_fd = sceIoOpen(game_file(path), SCE_O_RDONLY, 0);
        if (g_fd >= 0) {
            g_size = sceIoLseek(g_fd, 0, SCE_SEEK_END);
            g_tail_at = g_size;
            if (g_size > 22 && raw_read(e, 22, g_size - 22) == 22 && !memcmp(e, "PK\5\6", 4)) {
                memcpy(&off, e + 16, 4);
                int n = (int) (g_size - off);
                if (off < g_size && n < 1024 * 1024 && (g_tail = malloc(n))) {
                    if (raw_read(g_tail, n, off) == n) g_tail_at = off;
                    else { free(g_tail); g_tail = NULL; }
                }
            }
            l_info("base.apk: %u KB, directory %u KB kept in memory", (unsigned) (g_size / 1024), (unsigned) ((g_size - g_tail_at) / 1024));
        }
        __sync_synchronize();
        once = 2;
    }
    while (once != 2) sceKernelDelayThread(100);
    return g_fd >= 0;
}

static ssize_t apk_read(void *c, char *to, size_t want) {
    apk_t *f = c; size_t done = 0;
    if (f->pos >= f->size) return 0;
    if ((int64_t) want > f->size - f->pos) want = (size_t) (f->size - f->pos);
    while (done < want) {
        size_t left = want - done; int64_t p = f->pos; int n;
        if (p >= f->tail_at) { n = (int) left; memcpy(to + done, g_tail + (p - f->tail_at), n); }
        else if (p >= f->at && p < f->at + f->have) {
            n = (int) (f->at + f->have - p); if ((size_t) n > left) n = (int) left;
            memcpy(to + done, f->buf + (p - f->at), n);
        } else {
            if (p + (int64_t) left > f->tail_at) left = (size_t) (f->tail_at - p);
            if (left >= BUF) {
                n = raw_read_fd(f->fd, f->own, to + done, (int) left, p);
                if (n <= 0) { if (!done) { errno = EIO; return -1; } break; }
            } else {
                int m = p + BUF > f->tail_at ? (int) (f->tail_at - p) : BUF;
                f->have = 0;
                m = raw_read_fd(f->fd, f->own, f->buf, m, p);
                if (m <= 0) { if (!done) { errno = EIO; return -1; } break; }
                f->at = p; f->have = m;
                continue;
            }
        }
        done += n; f->pos += n;
    }
    return (ssize_t) done;
}
static int apk_seek(void *c, off_t *o, int whence)   /* off_t is 32-bit in this newlib */ {
    apk_t *f = c; int64_t p = *o + (whence == SEEK_CUR ? f->pos : whence == SEEK_END ? f->size : 0);
    if (p < 0) { errno = EINVAL; return -1; }
    f->pos = p; *o = (off_t) p;
    return 0;
}
static int apk_close(void *c) { apk_t *f = c; if (f->own) sceIoClose(f->fd); free(f); return 0; }

static FILE *wrap(apk_t *f) {
    f->pos = f->at = 0; f->have = 0;
    cookie_io_functions_t io = { .read = apk_read, .seek = apk_seek, .close = apk_close };
    FILE *r = fopencookie(f, "rb", io);
    if (r) setvbuf(r, NULL, _IONBF, 0);
    return r;
}
FILE *apk_fopen(const char *path) {
    if (!apk_ready(path)) return NULL;
    apk_t *f = malloc(sizeof(*f));
    if (!f) return NULL;
    f->fd = g_fd; f->own = 0; f->size = g_size; f->tail_at = g_tail_at;
    FILE *r = wrap(f);
    if (!r) { free(f); return NULL; }
    __sync_fetch_and_add(&apk_opens, 1);
    return r;
}
FILE *big_fopen(const char *path) {
    SceUID fd = sceIoOpen(game_file(path), SCE_O_RDONLY, 0);
    if (fd < 0) return NULL;
    int64_t size = sceIoLseek(fd, 0, SCE_SEEK_END);
    apk_t *f = size >= 65536 && size < 0x7fffffffLL ? malloc(sizeof(*f)) : NULL;
    FILE *r = NULL;
    if (f) {
        f->fd = fd; f->own = 1; f->size = f->tail_at = size;
        r = wrap(f);
        if (!r) free(f);
    }
    if (!r) { sceIoClose(fd); return NULL; }
    __sync_fetch_and_add(&big_opens, 1);
    return r;
}
