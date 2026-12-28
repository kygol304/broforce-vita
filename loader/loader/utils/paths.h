/*
 * Earn to Die 2 — PS Vita so-loader port.
 * Asset / data path rewriting shared by the AAssetManager shim and the
 * POSIX file wrappers.
 */
#ifndef ETD2_PATHS_H
#define ETD2_PATHS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Rewrites an Android-style or APK-derived path into the Vita data layout:
 *   - any "library_hi" component becomes "library_me" (low-end asset tier)
 *   - /data/data/com.notdoppler.earntodie2/... (and /data/user/0/...,
 *     /sdcard/..., /storage/emulated/0/...) -> SAVE_DIR + remainder
 *   - /assets/... and assets/... -> ASSET_DIR + remainder
 * Returns `out` (always NUL-terminated for bufsize > 0).  Each distinct
 * rewritten path is logged once at info level.
 */
const char *paths_rewrite(const char *in, char *out, size_t bufsize);

/* Where a file of the game really is: ux0:data/broforce/, or, when base.apk is not there, the program itself (app0:jeu/, complete VPK).
 * To be used only when a file is opened for reading; every name kept or compared stays the one under ux0:data. Any other path comes back as it is.
 * The answer lasts until the next call of the same thread. */
const char *game_file(const char *path);
int game_in_vpk(void);

#ifdef ETD2_PATHS_HOST_TEST
void paths_reset_logged(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* ETD2_PATHS_H */
