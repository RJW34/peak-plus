/* SPDX-License-Identifier: GPL-2.0-or-later. Minimal headers for the Wii build: all in online/wii/libc.c
 * (the module runs from MEM2, out of a relative branch's reach of the game's own). */
#ifndef PPW_STRING_H
#define PPW_STRING_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
size_t strlen(const char *s);
int memcmp(const void *a, const void *b, size_t n);
void *memmove(void *dst, const void *src, size_t n);
int strcmp(const char *a, const char *b);
char *strncpy(char *dst, const char *src, size_t n);
char *strrchr(const char *s, int c);
#ifdef __cplusplus
}
#endif
#endif
