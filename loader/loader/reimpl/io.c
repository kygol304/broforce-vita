#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
/*
 * Copyright (C) 2021      Andy Nguyen
 * Copyright (C) 2022      Rinnegatamante
 * Copyright (C) 2022-2024 Volodymyr Atamanenko
 *
 * This software may be modified and distributed under the terms
 * of the MIT license. See the LICENSE file for details.
 */

#include "reimpl/io.h"
#include "reimpl/net.h"
#include "reimpl/apkfile.h"
#include "reimpl/rdcache.h"
#include "config.h"

#include <string.h>
#include <sys/stat.h>
#include <sys/unistd.h>
#include <stdlib.h>
#include <dirent.h>
#include <stdarg.h>
#include <psp2/kernel/threadmgr.h>

#ifdef USE_SCELIBC_IO
#include <libc_bridge/libc_bridge.h>
#endif

#include "utils/logger.h"
#include "utils/paths.h"
#include "utils/utils.h"

// Includes the following inline utilities:
// int oflags_musl_to_newlib(int flags);
// dirent64_bionic * dirent_newlib_to_bionic(struct dirent* dirent_newlib);
// void stat_newlib_to_bionic(struct stat * src, stat64_bionic * dst);
#include "reimpl/bits/_struct_converters.c"

FILE * fopen_soloader(const char * filename, const char * mode) {
    if (strcmp(filename, "/proc/cpuinfo") == 0) {
        return fopen_soloader(DATA_PATH "proc/cpuinfo", mode);
    } else if (strcmp(filename, "/proc/meminfo") == 0) {
        return fopen_soloader(DATA_PATH "proc/meminfo", mode);
    } else if (strcmp(filename, "/proc/self/maps") == 0) {
        return fopen_soloader(DATA_PATH "proc/maps", mode);
    } else if (strcmp(filename, "/proc/self/stat") == 0) {
        return fopen_soloader(DATA_PATH "proc/stat", mode);
    } else if (strcmp(filename, "/dev/urandom") == 0) {
        return fopen_soloader(DATA_PATH "proc/urandom", mode);
    }

    char rp_buf[1024];
    const char *rp = paths_rewrite(filename, rp_buf, sizeof(rp_buf));

#ifdef USE_SCELIBC_IO
    FILE* ret = sceLibcBridge_fopen(rp, mode);
#else
    FILE* ret = mode[0] == 'r' && !strchr(mode, '+') && !strcmp(rp, DATA_PATH "base.apk") ? apk_fopen(rp) : NULL;
    if (!ret && mode[0] == 'r' && !strchr(mode, '+')) ret = big_fopen(rp);
    if (!ret) ret = fopen(mode[0] == 'r' && !strchr(mode, '+') ? game_file(rp) : rp, mode);
#endif

    if (ret)
        l_debug("fopen(%s, %s): %p", rp, mode, ret);
    else
        l_warn("fopen(%s, %s): %p", rp, mode, ret);

    return ret;
}

static void rd_open(int fd, const char *path);
static void rd_close(int fd);
int open_soloader(const char * path, int oflag, ...) {
    if (strcmp(path, "/proc/cpuinfo") == 0) {
        return open_soloader(DATA_PATH "proc/cpuinfo", oflag);
    } else if (strcmp(path, "/proc/meminfo") == 0) {
        return open_soloader(DATA_PATH "proc/meminfo", oflag);
    } else if (strcmp(path, "/proc/self/maps") == 0) {
        return open_soloader(DATA_PATH "proc/maps", oflag);
    } else if (strcmp(path, "/proc/self/stat") == 0) {
        return open_soloader(DATA_PATH "proc/stat", oflag);
    } else if (strcmp(path, "/dev/urandom") == 0) {
        return open_soloader(DATA_PATH "proc/urandom", oflag);
    } else if (strcmp(path, "/proc/self/exe") == 0) {
        return open_soloader(DATA_PATH "eboot.bin", oflag);
    }

    char rp_buf[1024];
    path = paths_rewrite(path, rp_buf, sizeof(rp_buf));

    mode_t mode = 0666;
    if (((oflag & BIONIC_O_CREAT) == BIONIC_O_CREAT) ||
        ((oflag & BIONIC_O_TMPFILE) == BIONIC_O_TMPFILE)) {
        va_list args;
        va_start(args, oflag);
        mode = (mode_t)(va_arg(args, int));
        va_end(args);
    }

    oflag = oflags_bionic_to_newlib(oflag);
    int ret = open((oflag & (O_WRONLY | O_RDWR | O_CREAT)) ? path : game_file(path), oflag, mode);
    rd_open(ret, path);
    if (ret >= 0)
        l_debug("open(%s, %x): %i", path, oflag, ret);
    else
        l_warn("open(%s, %x): %i", path, oflag, ret);
    return ret;
}

/* read(): how much each file costs (bundles go through here) */
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/io/fcntl.h>
unsigned rd_ms, rd_kb, rd_calls;
static struct { unsigned calls, us, bytes, file, size; char name[40]; } g_rd[64];
ssize_t read_soloader(int fd, void *to, size_t n) {
#ifdef BRO_RDTRACE      /* emulator test: every read in a file (scripts/lectures.py) */
    { static int out = -1; if (out < 0) out = sceIoOpen(DATA_PATH "lectures.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
      char l[120]; int k = sceClibSnprintf(l, sizeof l, "%u %s %d %u %x\n", (unsigned) (sceKernelGetProcessTimeWide() / 1000), fd >= 0 && fd < 64 && g_rd[fd].name[0] ? g_rd[fd].name : "?", (int) lseek(fd, 0, SEEK_CUR), (unsigned) n, (unsigned) sceKernelGetThreadId());
      sceIoWrite(out, l, k); }
#endif
    uint32_t t = sceKernelGetProcessTimeLow();
    ssize_t r = fd >= 0 && fd < 64 && g_rd[fd].file ? rdcache_read(fd, g_rd[fd].file, g_rd[fd].size, to, n) : read(fd, to, n);
    { extern void loadtime_add(int, uint32_t); loadtime_add(0, t); }
    t = sceKernelGetProcessTimeLow() - t;
    static uint64_t us, bytes;                    /* several threads: only an indication */
    us += t; rd_ms = (unsigned) (us / 1000); rd_calls++;
    if (r > 0) { bytes += r; rd_kb = (unsigned) (bytes / 1024); }
    if (fd >= 0 && fd < 64) { g_rd[fd].calls++; g_rd[fd].us += t; if (r > 0) g_rd[fd].bytes += r; }
    return r;
}
static void rd_open(int fd, const char *path) {
    if (fd < 0 || fd >= 64) return;
    size_t l = strlen(path);
    memset(&g_rd[fd], 0, sizeof g_rd[fd]);
    strncpy(g_rd[fd].name, l > 38 ? path + l - 38 : path, 39);
    if (l > 12 && !strcmp(path + l - 12, ".assetbundle")) {
        uint32_t h = 2166136261u;
        for (const char *c = path; *c; c++) h = (h ^ (uint8_t) *c) * 16777619u;
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size > 0) { rdcache_init(); g_rd[fd].size = (unsigned) st.st_size; g_rd[fd].file = h ? h : 1; }
    }
}
static void rd_close(int fd) {
    if (fd >= 0 && fd < 64 && g_rd[fd].bytes > 256 * 1024)
        l_info("file: %s: %u KB in %u reads, %u ms", g_rd[fd].name, g_rd[fd].bytes / 1024, g_rd[fd].calls, g_rd[fd].us / 1000);
    if (fd >= 0 && fd < 64) memset(&g_rd[fd], 0, sizeof g_rd[fd]);
}

int fstat_soloader(int fd, stat64_bionic * buf) {
    struct stat st;
    int res = fstat(fd, &st);

    if (res == 0)
        stat_newlib_to_bionic(&st, buf);

    l_debug("fstat(%i): %i", fd, res);
    return res;
}

/* Unity reads files inside base.apk itself, but Mono looks for assemblies with
 * plain access()/stat() first. Answer those from the archive's directory. */
#include <stdlib.h>
#include <fcntl.h>
#define APK_IN DATA_PATH "base.apk/"
static char *g_apk_dir;          /* names, each ended by 0; empty name = end */
static void apk_index(void) {
    static volatile int once;
    if (!__sync_bool_compare_and_swap(&once, 0, 1)) { while (once != 2) usleep(100); return; }
    uint8_t e[22], *cd = NULL;
    int fd = open(game_file(DATA_PATH "base.apk"), O_RDONLY);
    if (fd >= 0 && lseek(fd, -22, SEEK_END) >= 0 && read(fd, e, 22) == 22 && !memcmp(e, "PK\5\6", 4)) {
        uint32_t n = e[10] | e[11] << 8, sz, off;
        memcpy(&sz, e + 12, 4); memcpy(&off, e + 16, 4);
        cd = malloc(sz); char *out = malloc(sz + 1), *w = out;
        if (cd && out && lseek(fd, off, SEEK_SET) >= 0 && read(fd, cd, sz) == (int) sz) {
            for (uint8_t *p = cd; n && p + 46 <= cd + sz; n--) {
                uint32_t l = p[28] | p[29] << 8;
                memcpy(w, p + 46, l); w[l] = 0; w += l + 1;
                p += 46 + l + (p[30] | p[31] << 8) + (p[32] | p[33] << 8);
            }
        }
        if (out) { *w = 0; g_apk_dir = out; }
        free(cd);
    }
    if (fd >= 0) close(fd);
    if (!g_apk_dir) l_error("base.apk: directory not readable");
    __sync_synchronize();
    once = 2;
}
/* 1 file, 2 folder, 0 absent. Only the assemblies' folder: Unity has its own reader for the rest. */
static int apk_has(const char *path) {
    if (strncmp(path, APK_IN, sizeof(APK_IN) - 1)) return 0;
    path += sizeof(APK_IN) - 1;
    if (!strstr(path, "/Managed")) return 0;
    apk_index();
    size_t l = strlen(path);
    while (l && path[l - 1] == '/') l--;
    for (const char *p = g_apk_dir; p && *p; p += strlen(p) + 1)
        if (!strncmp(p, path, l) && (p[l] == 0 || p[l] == '/')) return p[l] ? 2 : 1;
    return 0;
}

int stat_soloader(const char * path, stat64_bionic * buf) {
    if (strcmp(path, "/system/lib/libOpenSLES.so") == 0) {
        l_debug("stat(%s): returning 0 in case this is a check for OpenSLES support", path);
        return 0;
    }

    char rp_buf[1024];
    path = paths_rewrite(path, rp_buf, sizeof(rp_buf));

    struct stat st;
    int res = stat(game_file(path), &st);

    int in_apk = res ? apk_has(path) : 0;
    if (in_apk) {
        memset(&st, 0, sizeof(st));
        st.st_mode = in_apk == 2 ? S_IFDIR | 0555 : S_IFREG | 0444;
        st.st_nlink = 1;
        res = 0;
    }
    if (res == 0)
        stat_newlib_to_bionic(&st, buf);

    l_debug("stat(%s): %i", path, res);
    return res;
}

int fclose_soloader(FILE * f) {
#ifdef USE_SCELIBC_IO
    int ret = sceLibcBridge_fclose(f);
#else
    int ret = fclose(f);
#endif

    l_debug("fclose(%p): %i", f, ret);
    return ret;
}

int close_soloader(int fd) {
    rd_close(fd);
    net_closed(fd);
    int ret = close(fd);
    l_debug("close(%i): %i", fd, ret);
    return ret;
}

DIR* opendir_soloader(char* _pathname) {
    char rp_buf[1024];
    const char *path = paths_rewrite(_pathname, rp_buf, sizeof(rp_buf));
    DIR* ret = opendir(game_file(path));
    l_debug("opendir(\"%s\"): %p", path, ret);
    return ret;
}

struct dirent64_bionic * readdir_soloader(DIR * dir) {
    static struct dirent64_bionic dirent_tmp;

    struct dirent* ret = readdir(dir);
    l_debug("readdir(%p): %p", dir, ret);

    if (ret) {
        dirent64_bionic* entry_tmp = dirent_newlib_to_bionic(ret);
        memcpy(&dirent_tmp, entry_tmp, sizeof(dirent64_bionic));
        free(entry_tmp);
        return &dirent_tmp;
    }

    return NULL;
}

int readdir_r_soloader(DIR * dirp, dirent64_bionic * entry,
                       dirent64_bionic ** result) {
    struct dirent dirent_tmp;
    struct dirent * pdirent_tmp;

    int ret = readdir_r(dirp, &dirent_tmp, &pdirent_tmp);

    if (ret == 0) {
        dirent64_bionic* entry_tmp = dirent_newlib_to_bionic(&dirent_tmp);
        memcpy(entry, entry_tmp, sizeof(dirent64_bionic));
        *result = (pdirent_tmp != NULL) ? entry : NULL;
        free(entry_tmp);
    }

    l_debug("readdir_r(%p, %p, %p): %i", dirp, entry, result, ret);
    return ret;
}

int closedir_soloader(DIR * dir) {
    int ret = closedir(dir);
    l_debug("closedir(%p): %i", dir, ret);
    return ret;
}

int fcntl_soloader(int fd, int cmd, ...) {
    if (net_is_socket(fd)) {
        va_list ap; va_start(ap, cmd); int arg = va_arg(ap, int); va_end(ap);
        return net_fcntl(fd, cmd, arg);
    }
    l_warn("fcntl(%i, %i, ...): not implemented", fd, cmd);
    return 0;
}

/* Unity 2017.4 seeks with this one only. Files here stay under 2 GB. */
int64_t lseek64_soloader(int fd, int64_t off, int whence) {
    if (off > 0x7fffffffLL || off < -0x7fffffffLL) {
        l_error("lseek64(%i, %lld): out of range", fd, off);
        errno = EINVAL;
        return -1;
    }
    return (int64_t) lseek(fd, (off_t) off, whence);
}

int ioctl_soloader(int fd, int request, ...) {
    if (net_is_socket(fd)) {
        va_list ap; va_start(ap, request); void *arg = va_arg(ap, void *); va_end(ap);
        return net_ioctl(fd, request, arg);
    }
    l_warn("ioctl(%i, %i, ...): not implemented", fd, request);
    return 0;
}

int fsync_soloader(int fd) {
    int ret = fsync(fd);
    l_debug("fsync(%i): %i", fd, ret);
    return ret;
}

/* ------------------------------------------------------------------------- */
/* Path-translating wrappers for the remaining POSIX file functions.         */
/* The game is given Android-style absolute paths (/data/data/<pkg>/...),    */
/* exactly like on a phone, so every function that takes a path must map     */
/* them to ux0:data/broforce/... via paths_rewrite().                       */
/* ------------------------------------------------------------------------- */

#include <utime.h>

#define REWRITE(p) char _rp_##p[1024]; p = paths_rewrite(p, _rp_##p, sizeof(_rp_##p))

int access_soloader(const char *path, int mode) {
    REWRITE(path);
    int ret = access(mode & 2 ? path : game_file(path), mode);
    if (ret && !(mode & 2) && apk_has(path)) ret = 0;
    l_debug("access(%s, %i): %i", path, mode, ret);
    return ret;
}

int mkdir_soloader(const char *path, mode_t mode) {
    REWRITE(path);
    int ret = mkdir(path, mode);
    l_debug("mkdir(%s): %i", path, ret);
    return ret;
}

int rmdir_soloader(const char *path) {
    REWRITE(path);
    return rmdir(path);
}

int unlink_soloader(const char *path) {
    REWRITE(path);
    return unlink(path);
}

int remove_soloader(const char *path) {
    REWRITE(path);
    return remove(path);
}

int rename_soloader(const char *from, const char *to) {
    REWRITE(from);
    REWRITE(to);
    /* sceIoRename fails if the destination exists; POSIX rename replaces it. */
    remove(to);
    int ret = rename(from, to);
    l_debug("rename(%s, %s): %i", from, to, ret);
    return ret;
}

int truncate_soloader(const char *path, off_t len) {
    REWRITE(path);
    return truncate(path, len);
}

int utime_soloader(const char *path, const struct utimbuf *times) {
    REWRITE(path);
    return utime(path, times);
}

/* .NET needs a current folder that starts with '/'; "app0:" sent it into an endless
 * loop. Relative paths (the game's "Saves/") are under it: see paths_rewrite(). */
#define CWD "/data/data/" ANDROID_PACKAGE "/files"
char *getcwd_soloader(char *buf, size_t n) {
    if (!buf) return strdup(CWD);
    if (n < sizeof(CWD)) { errno = ERANGE; return NULL; }
    return strcpy(buf, CWD);
}
int chdir_soloader(const char *path) { l_info("chdir(%s): ignored", path); return 0; }
char *realpath_soloader(const char *path, char *out) {
    if (!path) { errno = EINVAL; return NULL; }
    if (!out && !(out = malloc(1024))) return NULL;
    snprintf(out, 1024, "%s%s", path[0] == '/' ? "" : CWD "/", path);
    return out;
}

/* No symlinks on the Vita: lstat == stat, including the bionic struct conversion
 * (newlib's struct stat layout differs from bionic's). */
int lstat_soloader(const char *path, stat64_bionic *buf) {
    return stat_soloader(path, buf);
}
