#pragma once
#include <stddef.h>
#include <stdint.h>
#define SLAB_MAX 1024
extern unsigned slab_pages, slab_used;      /* pages of 32 KB taken from the heap, bytes in use */
void slab_init(void);
int slab_owns(const void *p);
size_t slab_size(const void *p);
void *slab_alloc(size_t n);                 /* NULL: too large, or no memory left */
void slab_free(void *p);
