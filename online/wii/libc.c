/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * The C library pieces the online code needs that the game does not export (memcpy, memset and
 * strlen are the game's), and malloc/free on the online arena (ppw_net_wii.c). The updater's module
 * (PPWUPD.rel, built with PPW_UPD) takes the string functions only: it allocates nothing and links
 * against the game alone, never the main module (online/wii/build.sh).
 */
#include <stddef.h>
#include <stdint.h>
#ifndef PPW_UPD
#include "../ppw_net.h"
#endif

int memcmp(const void *a, const void *b, size_t n)
{
	const unsigned char *x = a, *y = b;
	for (; n; --n, ++x, ++y)
		if (*x != *y)
			return *x - *y;
	return 0;
}

void *memmove(void *dst, const void *src, size_t n)
{
	unsigned char *d = dst;
	const unsigned char *s = src;
	if (d < s)
		while (n--)
			*d++ = *s++;
	else
		while (n--)
			d[n] = s[n];
	return dst;
}

int strcmp(const char *a, const char *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return (unsigned char)*a - (unsigned char)*b;
}

char *strncpy(char *dst, const char *src, size_t n)
{
	size_t i = 0;
	for (; i < n && src[i]; ++i)
		dst[i] = src[i];
	for (; i < n; ++i)
		dst[i] = '\0';
	return dst;
}

char *strrchr(const char *s, int c)
{
	const char *last = NULL;
	for (;; ++s) {
		if (*s == (char)c)
			last = s;
		if (!*s)
			return (char *)last;
	}
}

#ifndef PPW_UPD
void *malloc(size_t n) { return ppw_malloc(n); }
void free(void *p) { ppw_free(p); }

void abort(void)
{
	ppw_log("abort");
	for (;;)
		;
}
#endif

/* memcpy, memset and strlen inside the module: it runs from MEM2, beyond a relative branch's reach
 * of the game's copies in MEM1, and the compiler's own memcpy/memset calls (struct copies) are
 * plain `bl` even with -mlongcall. In assembly so the compiler cannot turn the loops back into
 * calls to themselves (as Brawl Online's PPOnline/source/far_mem.cpp). */
__attribute__((naked)) void *memcpy(void *dst, const void *src, size_t n)
{
	__asm__ volatile("cmpwi 5, 0\n\t"
	                 "beqlr\n\t"
	                 "mtctr 5\n\t"
	                 "addi 6, 3, -1\n\t"
	                 "addi 4, 4, -1\n\t"
	                 "1:\n\t"
	                 "lbzu 0, 1(4)\n\t"
	                 "stbu 0, 1(6)\n\t"
	                 "bdnz 1b\n\t"
	                 "blr\n\t");
}

__attribute__((naked)) void *memset(void *dst, int c, size_t n)
{
	__asm__ volatile("cmpwi 5, 0\n\t"
	                 "beqlr\n\t"
	                 "mtctr 5\n\t"
	                 "addi 6, 3, -1\n\t"
	                 "1:\n\t"
	                 "stbu 4, 1(6)\n\t"
	                 "bdnz 1b\n\t"
	                 "blr\n\t");
}

size_t strlen(const char *s)
{
	const char *p = s;
	while (*p)
		++p;
	return (size_t)(p - s);
}
