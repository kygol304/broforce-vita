#pragma once
#include <stdint.h>
extern uint32_t worst_t0; extern int worst_on;
void worst_add(const char *name, int kind, uint32_t us);
void worst_text(char *to, unsigned size);
void worst_image(void);
void worst_install(void);
int worst_hook(uint32_t at, uint32_t first, uint32_t second, uintptr_t to, void *original);
