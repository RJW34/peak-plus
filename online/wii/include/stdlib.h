/* SPDX-License-Identifier: GPL-2.0-or-later. Minimal headers for the Wii build (online/wii/libc.c). */
#ifndef PPW_STDLIB_H
#define PPW_STDLIB_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void *malloc(size_t n);
void free(void *p);
void abort(void);
#ifdef __cplusplus
}
#endif
#endif
