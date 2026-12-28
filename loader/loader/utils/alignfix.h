#pragma once
#include <stdint.h>
/* Performs the memory access of an instruction that faulted because its
 * address is not aligned, and moves pc (r[15]) past it. The Linux kernel does
 * this for Android programs; the Vita does not.
 * insn: ARM word, or for Thumb the first halfword in the high 16 bits when the
 * instruction is 32 bits wide. Returns 1 when done, 0 when not handled. */
int alignfix(uint32_t r[16], uint64_t d[32], uint32_t *cpsr, uint32_t insn, int thumb, int wide);
