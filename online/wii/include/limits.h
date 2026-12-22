/* SPDX-License-Identifier: GPL-2.0-or-later. Minimal headers for the Wii build (the toolchain has none):
 * what the vendored xxHash (online/match/xxhash.h) asks of <limits.h>. */
#ifndef PPW_LIMITS_H
#define PPW_LIMITS_H
#define CHAR_BIT 8
#define UCHAR_MAX 0xFF
#define USHRT_MAX 0xFFFF
#define INT_MAX 0x7FFFFFFF
#define UINT_MAX 0xFFFFFFFFu
#define LONG_MAX 0x7FFFFFFFL
#define ULONG_MAX 0xFFFFFFFFul
#define LLONG_MAX 0x7FFFFFFFFFFFFFFFll
#define ULLONG_MAX 0xFFFFFFFFFFFFFFFFull
#endif
