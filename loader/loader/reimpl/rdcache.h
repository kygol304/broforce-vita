#pragma once
#include <stdint.h>
#include <sys/types.h>
void rdcache_init(void);
int rdcache_drop(void);          /* gives the memory back to the system; 0: there was none */
/* read() for a bundle opened read only. file: number of the file, never 0; the same one each time it is opened. */
ssize_t rdcache_read(int fd, uint32_t file, uint32_t size, void *to, size_t n);
extern unsigned rdcache_hits, rdcache_reads, rdcache_kb;
