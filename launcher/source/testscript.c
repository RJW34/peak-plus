/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * testscript.c: built only with `make TESTSCRIPT=1` (never in a release). sd:/peakplus_test.txt drives
 * the launcher instead of a controller, one command a line:
 *   wait N        N frames with no keys
 *   key NAME      one press: A B UP DOWN LEFT RIGHT HOME
 *   idle          wait until the background work (update check or install) is done
 *   shot NAME     the next frame drawn saved as sd:/peakplus_shots/NAME.ppm
 * Each command is logged (OSREPORT) as it runs.
 */
#include <gccore.h>
#include <stdio.h>
#include <string.h>
#include "testscript.h"
#include "gfx.h"
#include "sd.h"

static char script[4096];
static int len = -1, pos, wait_frames;
static char shot_name[64];

int ts_keys(int idle, int *keys)
{
	if (len < 0) {
		len = sd_read("peakplus_test.txt", script, sizeof(script));
		if (len < 0)
			len = 0;
	}
	*keys = 0;
	if (!len)
		return 0;
	if (wait_frames > 0) {
		--wait_frames;
		return 1;
	}
	while (pos < len) {
		char line[64];
		const int start = pos;
		int n = 0;
		while (pos < len && script[pos] != '\n' && n < (int)sizeof(line) - 1)
			line[n++] = script[pos++];
		line[n] = 0;
		if (n && line[n - 1] == '\r')
			line[--n] = 0;
		if (pos < len && script[pos] == '\n')
			++pos;
		if (!n)
			continue;
		if (strncmp(line, "idle", 4) == 0 && !idle) {
			pos = start; /* again next frame */
			return 1;
		}
		SYS_Report("PEAKPLUS_TEST %s\n", line);
		if (strncmp(line, "wait ", 5) == 0) {
			sscanf(line + 5, "%d", &wait_frames);
			return 1;
		}
		if (strncmp(line, "shot ", 5) == 0) {
			snprintf(shot_name, sizeof(shot_name), "%s", line + 5);
			return 1;
		}
		if (strncmp(line, "key ", 4) == 0) {
			const char *k = line + 4;
			*keys = !strcmp(k, "A") ? 16 : !strcmp(k, "B") ? 32 : !strcmp(k, "UP") ? 1 : !strcmp(k, "DOWN") ? 2
			      : !strcmp(k, "LEFT") ? 4 : !strcmp(k, "RIGHT") ? 8 : !strcmp(k, "HOME") ? 64 : 0;
			return 1;
		}
	}
	return 1; /* script over: no keys from the controller either */
}

void ts_frame_drawn(const uint32_t *fb)
{
	static unsigned char row[GFX_W * 3];
	char path[96], full[128];
	FILE *f;
	int x, y;
	if (!shot_name[0])
		return;
	snprintf(path, sizeof(path), "peakplus_shots/%s.ppm", shot_name);
	shot_name[0] = 0;
	sd_mkdirs(path);
	sd_full(path, full, sizeof(full));
	f = fopen(full, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", GFX_W, GFX_H);
	for (y = 0; y < GFX_H; ++y) {
		for (x = 0; x < GFX_W; ++x) {
			const uint32_t c = fb[y * GFX_W + x];
			row[x * 3] = c >> 16;
			row[x * 3 + 1] = c >> 8;
			row[x * 3 + 2] = c;
		}
		fwrite(row, 1, sizeof(row), f);
	}
	fclose(f);
	SYS_Report("PEAKPLUS_TEST shot %s saved\n", path);
}

#include <tuxedo/ppc/exception.h>

static void ts_panic(unsigned exid, PPCContext *ctx)
{
	int i;
	SYS_Report("PEAKPLUS_PANIC ex %u pc %08x lr %08x r1 %08x\n", exid, (unsigned)ctx->pc, (unsigned)ctx->lr,
		   (unsigned)ctx->gpr[1]);
	for (i = 0; i < 32; i += 4)
		SYS_Report("PEAKPLUS_PANIC r%d %08x %08x %08x %08x\n", i, (unsigned)ctx->gpr[i], (unsigned)ctx->gpr[i + 1],
			   (unsigned)ctx->gpr[i + 2], (unsigned)ctx->gpr[i + 3]);
	for (;;)
		;
}

void ts_init(void)
{
	PPCExcptCurPanicFn = ts_panic;
}
