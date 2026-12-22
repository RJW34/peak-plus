/* SPDX-License-Identifier: GPL-2.0-or-later. Minimal headers for the Wii build (the toolchain has none). */
#ifndef PPW_STDDEF_H
#define PPW_STDDEF_H
typedef unsigned long size_t;
typedef long ptrdiff_t;
#ifndef __cplusplus
#define NULL ((void *)0)
#else
#define NULL 0
#endif
#define offsetof(t, m) __builtin_offsetof(t, m)
#endif
