/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chain.c: see chain.h. The DOL is read and checked first (every section inside the file and inside
 * MEM1 below the stub, the entry inside a text section), so a bad file returns an error and leaves the
 * launcher running. Then everything is shut down (network, SD card, controllers, the system's
 * subsystems, interrupts), the DOL is copied to MEM2 and its arguments to MEM1 just below the stub
 * (the program reads them in its first instructions, before it maps MEM2), the stub to STUB_ADDR, and
 * the stub runs.
 */
#include <gccore.h>
#include <fat.h>
#include <malloc.h>
#include <ogc/machine/processor.h>
#include <stdio.h>
#include <string.h>
#include <wiiuse/wpad.h>
#include "chain.h"
#include "net.h"
#include "sd.h"
#include "stub.h"

extern const unsigned char stub_bin[], stub_bin_end[];

#define DOL_AT 0x92000000u  /* stub.c's */
#define ARGS_AT 0x815ff000u /* MEM1: a program reads its arguments before it maps MEM2 */
#define ARG_MAGIC 0x5f617267u
#define DOL_MAX (8u << 20)

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

int chain_dol(const char *path, const char *argv0, const char *arg1, char *err, unsigned errcap)
{
	char full[160];
	FILE *f;
	long size;
	uint8_t *dol;
	uint32_t i, entry, in_text = 0;
	sd_full(path, full, sizeof(full));
	f = fopen(full, "rb");
	if (!f) {
		snprintf(err, errcap, "%s is not on the SD card", path);
		return -1;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (size < 0x100 || size > (long)DOL_MAX) {
		fclose(f);
		snprintf(err, errcap, "%s is not a program (%ld bytes)", path, size);
		return -1;
	}
	dol = memalign(32, size);
	if (!dol || fread(dol, 1, size, f) != (size_t)size) {
		fclose(f);
		free(dol);
		snprintf(err, errcap, "could not read %s", path);
		return -1;
	}
	fclose(f);
	entry = be32(dol + 0xe0);
	for (i = 0; i < 18; ++i) {
		const uint32_t off = be32(dol + i * 4), addr = be32(dol + 0x48 + i * 4), n = be32(dol + 0x90 + i * 4);
		if (!n)
			continue;
		if (off < 0x100 || off + n > (uint32_t)size || off + n < off || addr < 0x80003f00 || addr + n > ARGS_AT) {
			free(dol);
			snprintf(err, errcap, "%s is not a program this launcher can start", path);
			return -1;
		}
		if (i < 7 && entry >= addr && entry < addr + n)
			in_text = 1;
	}
	{
		const uint32_t bss = be32(dol + 0xd8), bn = be32(dol + 0xdc);
		if (bn && (bss < 0x80003f00 || bss + bn > ARGS_AT))
			in_text = 0;
	}
	if (!in_text) {
		free(dol);
		snprintf(err, errcap, "%s is not a program this launcher can start", path);
		return -1;
	}

	/* the arguments: "_arg", the command line's address and length, then the command line (each
	 * argument NUL-ended, and one more NUL) */
	static char line[256];
	uint32_t len = 0;
	len += (uint32_t)snprintf(line + len, sizeof(line) - len, "%s", argv0) + 1;
	if (arg1)
		len += (uint32_t)snprintf(line + len, sizeof(line) - len, "%s", arg1) + 1;
	line[len++] = 0;

	SYS_Report("PEAKPLUS_LAUNCHER play %s (%s %s)\n", path, argv0, arg1 ? arg1 : "");
	net_stop();
	fatUnmount("sd:/");
	WPAD_Shutdown();
	VIDEO_SetBlack(true);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	SYS_ResetSystem(SYS_SHUTDOWN, 0, 0);
	u32 level;
	_CPU_ISR_Disable(level);
	(void)level;

	memmove((void *)DOL_AT, dol, size);
	DCFlushRange((void *)DOL_AT, size);
	{
		uint32_t *a = (uint32_t *)ARGS_AT;
		memcpy((char *)ARGS_AT + 16, line, len);
		a[0] = ARG_MAGIC;
		a[1] = ARGS_AT + 16;
		a[2] = len;
		DCFlushRange((void *)ARGS_AT, 16 + len);
	}
	memcpy((void *)STUB_ADDR, stub_bin, stub_bin_end - stub_bin);
	DCFlushRange((void *)STUB_ADDR, stub_bin_end - stub_bin);
	ICInvalidateRange((void *)STUB_ADDR, stub_bin_end - stub_bin);
	((void (*)(void))STUB_ADDR)();
	return -1; /* not reached */
}
