/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * gfx.h: the launcher's drawing. Everything is drawn into a 640x480 RGB buffer, then turned into the
 * Wii's YUV framebuffer once per frame (gfx_present), centred on a PAL screen's taller one. Text is
 * libgd's 8x16 bitmap font (gdfontl, public domain), at 1x or 2x.
 */
#ifndef LAUNCHER_GFX_H
#define LAUNCHER_GFX_H
#include <stdint.h>
#define GFX_W 640
#define GFX_H 480
#define RGB(r, g, b) ((uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (uint32_t)(b))
void gfx_init(void);
void gfx_present(void);
void gfx_clear(uint32_t top, uint32_t bottom); /* a vertical gradient */
void gfx_rect(int x, int y, int w, int h, uint32_t c);
void gfx_frame(int x, int y, int w, int h, uint32_t c); /* a one-pixel outline */
/* Text at (x, y), scale 1 or 2; returns the width drawn. Characters outside 32-126 draw as '?'. */
int gfx_text(int x, int y, const char *s, uint32_t c, int scale);
int gfx_text_width(const char *s, int scale);
/* Text cut to fit `w` pixels, with "..." when cut. */
void gfx_text_fit(int x, int y, int w, const char *s, uint32_t c, int scale);
/* The logo (data/logo.plg), centred on x; returns its height (0 when it did not decode). */
int gfx_logo(int cx, int y);
#endif
