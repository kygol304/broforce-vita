#pragma once
#include <stdint.h>
/* Where the time of a loading screen goes, on the game's thread: always on, two readings of the clock per block, picture or function compiled. */
enum { TM_READ, TM_UNPACK, TM_WAIT, TM_PICTURE, TM_COMPILE, TM_N };
extern uint32_t lt_us[TM_N], lt_n[TM_N];
void loadtime_add(int what, uint32_t from);          /* from: sceKernelGetProcessTimeLow() at the start */
void loadtime_log(const char *where);
void loadtime_frame(void);                           /* once per image */
