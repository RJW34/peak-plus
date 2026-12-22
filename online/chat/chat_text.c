/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * A line-for-line port of upstream core/src/Online/ChatText.cpp (Clean, DecodeUtf8, Truncate).
 */
#include "chat_text.h"

typedef struct {
	uint32_t first, last;
} Range;

/* Step 2, besides the controls, planes 15-16 and the noncharacters U+xFFFE/U+xFFFF (by rule). */
static const Range REMOVED[] = {
	{0x00AD, 0x00AD}, {0x034F, 0x034F}, {0x061C, 0x061C}, {0x115F, 0x1160}, {0x17B4, 0x17B5},
	{0x180B, 0x180F}, {0x200B, 0x200F}, {0x2028, 0x202E}, {0x2060, 0x206F}, {0x3164, 0x3164},
	{0xFE00, 0xFE0F}, {0xFEFF, 0xFEFF}, {0xFFA0, 0xFFA0}, {0xFFF0, 0xFFFB}, {0xE000, 0xF8FF},
	{0xFDD0, 0xFDEF}, {0x1D173, 0x1D17A}, {0xE0000, 0xE0FFF}, {0xF0000, 0x10FFFF},
};

/* Step 3. */
static const Range WHITESPACE[] = {
	{0x0020, 0x0020}, {0x00A0, 0x00A0}, {0x1680, 0x1680}, {0x2000, 0x200A},
	{0x202F, 0x202F}, {0x205F, 0x205F}, {0x3000, 0x3000},
};

/* Step 4. */
static const Range COMBINING[] = {
	{0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD}, {0x0610, 0x061A}, {0x064B, 0x065F},
	{0x0E31, 0x0E3A}, {0x0E47, 0x0E4E}, {0x1AB0, 0x1AFF}, {0x1DC0, 0x1DFF}, {0x20D0, 0x20FF},
	{0x302A, 0x302F}, {0x3099, 0x309A}, {0xFE20, 0xFE2F},
};

#define COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

static int in_ranges(const Range *r, uint32_t n, uint32_t cp)
{
	uint32_t i;
	for (i = 0; i < n; ++i)
		if (cp >= r[i].first && cp <= r[i].last)
			return 1;
	return 0;
}

static int is_removed(uint32_t cp)
{
	if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F))
		return 1;
	if ((cp & 0xFFFE) == 0xFFFE)
		return 1;
	return in_ranges(REMOVED, COUNT(REMOVED), cp);
}

static uint32_t utf8_length(uint32_t cp)
{
	return cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
}

static void append_utf8(char *out, uint32_t *n, uint32_t cp)
{
	if (cp < 0x80) {
		out[(*n)++] = (char)cp;
	} else if (cp < 0x800) {
		out[(*n)++] = (char)(0xC0 | (cp >> 6));
		out[(*n)++] = (char)(0x80 | (cp & 0x3F));
	} else if (cp < 0x10000) {
		out[(*n)++] = (char)(0xE0 | (cp >> 12));
		out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[(*n)++] = (char)(0x80 | (cp & 0x3F));
	} else {
		out[(*n)++] = (char)(0xF0 | (cp >> 18));
		out[(*n)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
		out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[(*n)++] = (char)(0x80 | (cp & 0x3F));
	}
}

int32_t chat_utf8_decode(const char *text, uint32_t len, uint32_t *pos)
{
	const uint32_t i = *pos;
	uint32_t n, cp, min, k;
	unsigned char b0;

	if (i >= len)
		return -1;
	b0 = (unsigned char)text[i];
	if (b0 < 0x80) {
		*pos = i + 1;
		return b0;
	}
	if ((b0 & 0xE0) == 0xC0) {
		n = 2;
		cp = b0 & 0x1F;
		min = 0x80;
	} else if ((b0 & 0xF0) == 0xE0) {
		n = 3;
		cp = b0 & 0x0F;
		min = 0x800;
	} else if ((b0 & 0xF8) == 0xF0) {
		n = 4;
		cp = b0 & 0x07;
		min = 0x10000;
	} else {
		return -1; /* a continuation byte, or 0xF8-0xFF */
	}
	if (len - i < n)
		return -1;
	for (k = 1; k < n; ++k) {
		const unsigned char b = (unsigned char)text[i + k];
		if ((b & 0xC0) != 0x80)
			return -1;
		cp = (cp << 6) | (b & 0x3F);
	}
	if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
		return -1;
	*pos = i + n;
	return (int32_t)cp;
}

uint32_t chat_utf8_truncate(const char *text, uint32_t len, uint32_t max_code_points, uint32_t max_bytes)
{
	uint32_t end = 0, count = 0;

	while (end < len && count < max_code_points) {
		uint32_t next = end + 1;
		while (next < len && ((unsigned char)text[next] & 0xC0) == 0x80)
			++next;
		if (next > max_bytes)
			break;
		end = next;
		++count;
	}
	return end;
}

int chat_clean(const char *text, uint32_t len, uint32_t max_code_points, uint32_t max_bytes,
	       char *out, uint32_t cap)
{
	uint32_t n = 0, count = 0, combining_run = 0, pos = 0;
	int pending_space = 0, full = 0;

	if (cap <= max_bytes)
		return -1;
	while (pos < len) {
		const int32_t decoded = chat_utf8_decode(text, len, &pos);
		uint32_t cp, space;
		if (decoded < 0) {
			out[0] = '\0';
			return -1; /* the whole message, so a sender can't hide bytes behind bad UTF-8 */
		}
		if (full)
			continue; /* keep checking the rest is valid UTF-8 */
		cp = (uint32_t)decoded;
		if (is_removed(cp))
			continue;
		if (in_ranges(WHITESPACE, COUNT(WHITESPACE), cp)) {
			pending_space = n != 0;
			combining_run = 0;
			continue;
		}
		if (in_ranges(COMBINING, COUNT(COMBINING), cp)) {
			if (combining_run >= CHAT_MAX_COMBINING_RUN)
				continue;
			++combining_run;
		} else {
			combining_run = 0;
		}
		space = pending_space ? 1 : 0;
		if (count + space + 1 > max_code_points || n + space + utf8_length(cp) > max_bytes) {
			full = 1;
			continue;
		}
		if (pending_space) {
			out[n++] = ' ';
			++count;
			pending_space = 0;
		}
		append_utf8(out, &n, cp);
		++count;
	}
	out[n] = '\0';
	return n ? (int)n : -1;
}
