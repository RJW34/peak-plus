/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * gfx.c: see gfx.h.
 */
#include <gccore.h>
#include <malloc.h>
#include <string.h>
#include <gdfontl.h>
#include "gfx.h"
#ifdef LAUNCHER_TESTSCRIPT
#include "testscript.h"
#endif

extern const unsigned char logo_plg[], logo_plg_end[];

static GXRModeObj *mode;
static void *xfb[2];
static int cur;
static uint32_t *fb;
static uint32_t *logo;
static int logo_w, logo_h, logo_tried;
static int top_pad; /* PAL: the 480 lines centred in the taller framebuffer */

void gfx_init(void)
{
	VIDEO_Init();
	mode = VIDEO_GetPreferredMode(NULL);
	VIDEO_Configure(mode);
	xfb[0] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(mode));
	xfb[1] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(mode));
	VIDEO_ClearFrameBuffer(mode, xfb[0], COLOR_BLACK);
	VIDEO_ClearFrameBuffer(mode, xfb[1], COLOR_BLACK);
	VIDEO_SetNextFramebuffer(xfb[0]);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (mode->viTVMode & VI_NON_INTERLACE)
		VIDEO_WaitVSync();
	fb = memalign(32, GFX_W * GFX_H * 4);
	top_pad = mode->xfbHeight > GFX_H ? (mode->xfbHeight - GFX_H) / 2 : 0;
}

static inline uint8_t clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }

void gfx_present(void)
{
	uint32_t *dst = (uint32_t *)xfb[cur ^ 1];
	const int w = mode->fbWidth < GFX_W ? mode->fbWidth : GFX_W;
	const int lines = mode->xfbHeight < GFX_H ? mode->xfbHeight : GFX_H;
	int x, y;
#ifdef LAUNCHER_TESTSCRIPT
	ts_frame_drawn(fb);
#endif
	for (y = 0; y < lines; ++y) {
		const uint32_t *s = fb + y * GFX_W;
		uint32_t *d = dst + (y + top_pad) * (mode->fbWidth / 2);
		for (x = 0; x < w; x += 2) {
			const uint32_t a = s[x], b = s[x + 1];
			const int r1 = a >> 16 & 255, g1 = a >> 8 & 255, b1 = a & 255;
			const int r2 = b >> 16 & 255, g2 = b >> 8 & 255, b2 = b & 255;
			const int y1 = (77 * r1 + 150 * g1 + 29 * b1) >> 8, y2 = (77 * r2 + 150 * g2 + 29 * b2) >> 8;
			const int r = (r1 + r2) >> 1, g = (g1 + g2) >> 1, bl = (b1 + b2) >> 1;
			const int u = ((-43 * r - 85 * g + 128 * bl) >> 8) + 128, v = ((128 * r - 107 * g - 21 * bl) >> 8) + 128;
			d[x / 2] = (uint32_t)clamp8(y1) << 24 | (uint32_t)clamp8(u) << 16 | (uint32_t)clamp8(y2) << 8 | clamp8(v);
		}
	}
	DCFlushRange(dst, mode->fbWidth * mode->xfbHeight * 2);
	cur ^= 1;
	VIDEO_SetNextFramebuffer(xfb[cur]);
	VIDEO_Flush();
	VIDEO_WaitVSync();
}

void gfx_clear(uint32_t top, uint32_t bottom)
{
	int y, x;
	for (y = 0; y < GFX_H; ++y) {
		const int t = y * 256 / GFX_H;
		const uint32_t c = RGB(((top >> 16 & 255) * (256 - t) + (bottom >> 16 & 255) * t) >> 8,
				       ((top >> 8 & 255) * (256 - t) + (bottom >> 8 & 255) * t) >> 8,
				       ((top & 255) * (256 - t) + (bottom & 255) * t) >> 8);
		uint32_t *row = fb + y * GFX_W;
		for (x = 0; x < GFX_W; ++x)
			row[x] = c;
	}
}

void gfx_rect(int x, int y, int w, int h, uint32_t c)
{
	int i, j;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > GFX_W) w = GFX_W - x;
	if (y + h > GFX_H) h = GFX_H - y;
	for (j = 0; j < h; ++j) {
		uint32_t *row = fb + (y + j) * GFX_W + x;
		for (i = 0; i < w; ++i)
			row[i] = c;
	}
}

void gfx_frame(int x, int y, int w, int h, uint32_t c)
{
	gfx_rect(x, y, w, 1, c);
	gfx_rect(x, y + h - 1, w, 1, c);
	gfx_rect(x, y, 1, h, c);
	gfx_rect(x + w - 1, y, 1, h, c);
}

int gfx_text_width(const char *s, int scale)
{
	return (int)strlen(s) * 8 * scale;
}

int gfx_text(int x, int y, const char *s, uint32_t c, int scale)
{
	const gdFontPtr f = gdFontGetLarge();
	const int x0 = x;
	for (; *s; ++s, x += f->w * scale) {
		int ch = (unsigned char)*s, gx, gy;
		if (ch < f->offset || ch >= f->offset + f->nchars)
			ch = '?';
		const char *g = f->data + (ch - f->offset) * f->w * f->h;
		for (gy = 0; gy < f->h; ++gy)
			for (gx = 0; gx < f->w; ++gx)
				if (g[gy * f->w + gx]) {
					const int px = x + gx * scale, py = y + gy * scale;
					if (px >= 0 && py >= 0 && px + scale <= GFX_W && py + scale <= GFX_H) {
						fb[py * GFX_W + px] = c;
						if (scale == 2) {
							fb[py * GFX_W + px + 1] = c;
							fb[(py + 1) * GFX_W + px] = c;
							fb[(py + 1) * GFX_W + px + 1] = c;
						}
					}
				}
	}
	return x - x0;
}

void gfx_text_fit(int x, int y, int w, const char *s, uint32_t c, int scale)
{
	char buf[128];
	int most = w / (8 * scale);
	const int n = (int)strlen(s);
	if (n <= most || most < 4) {
		gfx_text(x, y, s, c, scale);
		return;
	}
	if (most > (int)sizeof(buf) - 1)
		most = sizeof(buf) - 1;
	memcpy(buf, s, most - 3);
	memcpy(buf + most - 3, "...", 4);
	gfx_text(x, y, buf, c, scale);
}

/* data/logo.plg (data/make_logo.py says the format): a palette and runs of pixels. */
static void decode_logo(void)
{
	const unsigned char *p = logo_plg, *end = logo_plg_end;
	const unsigned char *pal;
	uint32_t n, total, i = 0;
	logo_tried = 1;
	if (end - p < 9 || memcmp(p, "PLG1", 4) != 0)
		return;
	logo_w = p[4] << 8 | p[5];
	logo_h = p[6] << 8 | p[7];
	n = p[8];
	pal = p + 9;
	p = pal + n * 4;
	total = (uint32_t)logo_w * logo_h;
	if (p > end || !total || !(logo = malloc(total * 4))) {
		logo_w = logo_h = 0;
		return;
	}
	for (; p + 1 < end && i < total; p += 2) {
		const uint32_t k = p[1] < n ? p[1] : 0;
		const uint32_t c = (uint32_t)pal[k * 4] << 24 | pal[k * 4 + 1] << 16 | pal[k * 4 + 2] << 8 | pal[k * 4 + 3];
		uint32_t run = p[0];
		while (run-- && i < total)
			logo[i++] = c;
	}
	while (i < total)
		logo[i++] = 0;
}

int gfx_logo(int cx, int y)
{
	int i, j;
	const int x = cx - logo_w / 2;
	if (!logo_tried)
		decode_logo();
	if (!logo)
		return 0;
	for (j = 0; j < logo_h; ++j) {
		if (y + j < 0 || y + j >= GFX_H)
			continue;
		for (i = 0; i < logo_w; ++i) {
			const uint32_t s = logo[j * logo_w + i];
			const int a = s & 255;
			uint32_t *d;
			if (!a || x + i < 0 || x + i >= GFX_W)
				continue;
			d = fb + (y + j) * GFX_W + x + i;
			if (a == 255)
				*d = s >> 8;
			else {
				const int sr = s >> 24 & 255, sg = s >> 16 & 255, sb = s >> 8 & 255;
				const int dr = *d >> 16 & 255, dg = *d >> 8 & 255, db = *d & 255;
				*d = RGB((sr * a + dr * (255 - a)) / 255, (sg * a + dg * (255 - a)) / 255,
					 (sb * a + db * (255 - a)) / 255);
			}
		}
	}
	return logo_h;
}
