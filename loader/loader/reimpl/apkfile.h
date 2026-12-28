#pragma once
#include <stdio.h>
FILE *apk_fopen(const char *path);                          /* base.apk only, read only; NULL: use fopen */
FILE *big_fopen(const char *path);                          /* any file of 64 KB or more, read only; NULL: use fopen */
extern unsigned apk_ms, apk_kb, apk_reads, apk_opens, big_ms, big_kb, big_reads, big_opens;       /* time and volume of its real reads */
