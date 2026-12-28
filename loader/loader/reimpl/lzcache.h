#pragma once
#include <stdint.h>
void lzcache_take(void);
int lzcache_drop(const char *why);      /* 1: something was given back */
unsigned lzcache_size(void);
int lzcache_fill(uint8_t *reader, uint32_t *block);
void lzcache_ahead(const char *name);   /* the blocks this asset needs are known: a thread of its own reads and unpacks them ahead */
void lzcache_ahead_begin(const char *name);
void lzcache_ahead_end(const char *name);
extern int (*g_fill_block)(uint8_t *reader, uint32_t *block);
