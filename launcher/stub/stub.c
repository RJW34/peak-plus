/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * stub.c: what Play jumps to, at STUB_ADDR (0x81600000), after the launcher has put a DOL at DOL_AT (MEM2) and
 * its arguments at ARGS_AT (MEM1) (launcher/source/chain.c) and shut the system down. It takes its own stack
 * above itself, copies the DOL's sections to their addresses, clears its .bss, hands it the arguments
 * the way the Homebrew Channel does (a libogc program has "_arg" 4 bytes into its entry and its
 * struct __argv right after: magic, command line, length), and jumps to the entry. Nothing it touches
 * is below 0x81000000 except the sections it copies: Project+'s launcher is at 0x80004000-0x800D4260.
 */
typedef unsigned int u32;
typedef unsigned char u8;

#define DOL_AT 0x92000000u
#define ARGS_AT 0x815ff000u
#define ARG_MAGIC 0x5f617267u /* "_arg" */

void stub_main(void);

__asm__(".section .text.start,\"ax\"\n"
	".globl _start\n"
	"_start:\n"
	"  lis 1, (STUB_ADDR + 0x20000)@h\n"
	"  ori 1, 1, (STUB_ADDR + 0x20000)@l\n"
	"  li 0, 0\n"
	"  stwu 0, -16(1)\n"
	"  b stub_main\n"
	".previous\n");

static void copy(u8 *dst, const u8 *src, u32 n)
{
	while (n--)
		*dst++ = *src++;
}

static void clear(u8 *dst, u32 n)
{
	while (n--)
		*dst++ = 0;
}

/* Out of the data cache to memory, and the instruction cache told to forget the range. */
static void sync_range(u32 addr, u32 n)
{
	u32 a, end = addr + n;
	for (a = addr & ~31u; a < end; a += 32)
		__asm__ volatile("dcbst 0, %0" : : "r"(a));
	__asm__ volatile("sync");
	for (a = addr & ~31u; a < end; a += 32)
		__asm__ volatile("icbi 0, %0" : : "r"(a));
	__asm__ volatile("sync; isync");
}

void stub_main(void)
{
	const u32 *h = (const u32 *)DOL_AT;
	const u8 *dol = (const u8 *)DOL_AT;
	const u32 *args = (const u32 *)ARGS_AT;
	u32 i, entry = h[56];
	for (i = 0; i < 18; ++i) {
		const u32 off = h[i], addr = h[18 + i], size = h[36 + i];
		if (!size)
			continue;
		copy((u8 *)addr, dol + off, size);
		sync_range(addr, size);
	}
	if (h[55]) {
		clear((u8 *)h[54], h[55]);
		sync_range(h[54], h[55]);
	}
	if (args[0] == ARG_MAGIC && *(const u32 *)(entry + 4) == ARG_MAGIC) {
		copy((u8 *)(entry + 8), (const u8 *)args, 12); /* magic, command line, its length */
		sync_range(entry + 8, 12);
	}
	((void (*)(void))entry)();
	for (;;)
		;
}
