/*
 * Broforce, from NFH2Vita (MIT) — PS Vita loader.
 * Java side of the game: class behaviour, callbacks, input events.
 */
#ifndef NFH2_JAVA_H
#define NFH2_JAVA_H

#include "jni/jcore.h"

/* Initialises the JNI environment and the persistent preferences. */
void java_platform_init(void);
/* Calls libunity.so's JNI_OnLoad and logs the result. */
int java_load_unity(void);
/* Native method registered for com/unity3d/player/UnityPlayer. */
void *java_native_unity(const char *name);
/* Ends queued web requests; render thread only. */

/* Pads: bit i of the mask is Android device i + 1. */
#define JAVA_PAD_AXES 8   /* X Y Z RZ LTRIGGER RTRIGGER HAT_X HAT_Y */
extern int java_pad_mask;
jobj *java_pad_key(int pad, int down, int code);
jobj *java_pad_axes(int pad, const float *v);
jobj *java_key_event(int action, int code);

/* UnityPlayer.kill() / Application.Quit(). */
void java_request_exit(void);

#endif /* NFH2_JAVA_H */
