/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * update_slots.c: see update_slots.h. No library calls (PPS1 runs this too).
 */
#include "update_slots.h"

const char *const UPD_FILE_NAMES[UPD_FILES] = {"PPWNET_main.rel", "PPWUPD.rel", "PPOnlineMain.rel"};

int upd_same(const void *a, const void *b, uint32_t n)
{
	const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
	uint32_t i;
	for (i = 0; i < n; ++i)
		if (x[i] != y[i])
			return 0;
	return 1;
}

static void zero(void *p, uint32_t n)
{
	uint8_t *b = (uint8_t *)p;
	while (n--)
		*b++ = 0;
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int upd_hex32(const char *hex, uint8_t out[32])
{
	int i;
	for (i = 0; i < 64; ++i)
		if (hexval(hex[i]) < 0)
			return -1;
	if (hexval(hex[64]) >= 0)
		return -1; /* longer than 64 digits */
	for (i = 0; i < 32; ++i)
		out[i] = (uint8_t)(hexval(hex[2 * i]) << 4 | hexval(hex[2 * i + 1]));
	return 0;
}

/* ---- reading: a line's words */

#define WORDS 4
typedef struct {
	const char *w[WORDS];
	uint32_t n[WORDS];
	int count;
} Line;

/* The line at *pos (up to '\n'), cut into words at spaces and tabs ('\r' dropped). 0 at the end. */
static int next_line(const char *t, uint32_t len, uint32_t *pos, Line *l)
{
	uint32_t i = *pos;
	if (i >= len)
		return 0;
	l->count = 0;
	while (i < len && t[i] != '\n') {
		if (t[i] == ' ' || t[i] == '\t' || t[i] == '\r') {
			++i;
			continue;
		}
		if (l->count < WORDS) {
			l->w[l->count] = t + i;
			l->n[l->count] = 0;
		}
		while (i < len && t[i] != '\n' && t[i] != ' ' && t[i] != '\t' && t[i] != '\r') {
			if (l->count < WORDS)
				++l->n[l->count];
			++i;
		}
		++l->count;
	}
	*pos = i + 1;
	return 1;
}

static int word_is(const Line *l, int k, const char *s)
{
	uint32_t i = 0;
	if (k >= l->count || k >= WORDS)
		return 0;
	for (; s[i]; ++i)
		if (i >= l->n[k] || l->w[k][i] != s[i])
			return 0;
	return i == l->n[k];
}

/* A decimal number of at most 9 digits: 0 when it is one. */
static int word_u32(const Line *l, int k, uint32_t *out)
{
	uint32_t i, v = 0;
	if (k >= l->count || k >= WORDS || l->n[k] == 0 || l->n[k] > 9)
		return -1;
	for (i = 0; i < l->n[k]; ++i) {
		const char c = l->w[k][i];
		if (c < '0' || c > '9')
			return -1;
		v = v * 10 + (uint32_t)(c - '0');
	}
	*out = v;
	return 0;
}

int upd_installed_parse(const char *text, uint32_t len, UpdInstalled *out)
{
	uint32_t pos = 0, have = 0, i;
	Line l;
	zero(out, sizeof(*out));
	while (next_line(text, len, &pos, &l)) {
		if (l.count == 2 && word_is(&l, 0, "serial")) {
			if (word_u32(&l, 1, &out->serial) != 0)
				return -1;
		} else if (l.count == 2 && word_is(&l, 0, "pps1")) {
			if (word_u32(&l, 1, &out->pps1) != 0)
				return -1;
		} else if (l.count == 2 && word_is(&l, 0, "version")) {
			for (i = 0; i < l.n[1] && i + 1 < sizeof(out->version); ++i)
				out->version[i] = l.w[1][i];
			out->version[i] = 0;
		} else if (l.count == 3) {
			int f;
			char hex[65];
			for (f = 0; f < UPD_FILES && !word_is(&l, 0, UPD_FILE_NAMES[f]); ++f)
				;
			if (f == UPD_FILES)
				continue; /* a line a later release added: ignored */
			if (word_u32(&l, 1, &out->size[f]) != 0 || l.n[2] != 64)
				return -1;
			for (i = 0; i < 64; ++i)
				hex[i] = l.w[2][i];
			hex[64] = 0;
			if (upd_hex32(hex, out->sha256[f]) != 0)
				return -1;
			have |= 1u << f;
		}
	}
	return out->serial > 0 && have == (1u << UPD_FILES) - 1 ? 0 : -1;
}

/* ---- writing */

typedef struct {
	char *p;
	uint32_t cap, len;
	int full;
} Out;

static void put(Out *o, const char *s)
{
	while (*s) {
		if (o->len + 1 >= o->cap) {
			o->full = 1;
			return;
		}
		o->p[o->len++] = *s++;
	}
	o->p[o->len] = 0;
}

static void put_u32(Out *o, uint32_t v)
{
	char t[11];
	int n = 10;
	t[n] = 0;
	do {
		t[--n] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	put(o, t + n);
}

static void put_hex(Out *o, const uint8_t *b, uint32_t n)
{
	char t[3];
	uint32_t i;
	t[2] = 0;
	for (i = 0; i < n; ++i) {
		t[0] = "0123456789abcdef"[b[i] >> 4];
		t[1] = "0123456789abcdef"[b[i] & 15];
		put(o, t);
	}
}

uint32_t upd_installed_format(const UpdInstalled *in, char *out, uint32_t cap)
{
	Out o = {out, cap, 0, cap == 0};
	int f;
	if (cap)
		out[0] = 0;
	put(&o, "serial ");
	put_u32(&o, in->serial);
	put(&o, "\nversion ");
	put(&o, in->version[0] ? in->version : "-");
	put(&o, "\npps1 ");
	put_u32(&o, in->pps1);
	put(&o, "\n");
	for (f = 0; f < UPD_FILES; ++f) {
		put(&o, UPD_FILE_NAMES[f]);
		put(&o, " ");
		put_u32(&o, in->size[f]);
		put(&o, " ");
		put_hex(&o, in->sha256[f], 32);
		put(&o, "\n");
	}
	return o.full ? 0 : o.len;
}

void upd_boot_parse(const char *text, uint32_t len, UpdBoot *out)
{
	uint32_t pos = 0;
	Line l;
	zero(out, sizeof(*out));
	while (next_line(text, len, &pos, &l)) {
		if (l.count == 3 && word_is(&l, 0, "boot")) {
			if (word_u32(&l, 1, &out->serial) == 0 && word_u32(&l, 2, &out->slot) == 0 && out->slot <= 2)
				out->present = 1;
		} else if (l.count == 2 && word_is(&l, 0, "confirmed")) {
			word_u32(&l, 1, &out->confirmed);
		} else if (l.count == 2 && word_is(&l, 0, "reached")) {
			word_u32(&l, 1, &out->reached);
		} else if (l.count == 3 && word_is(&l, 0, "fail")) {
			if (word_u32(&l, 1, &out->fail_serial) != 0 || word_u32(&l, 2, &out->fail_count) != 0)
				out->fail_serial = out->fail_count = 0;
		} else if (l.count == 2 && word_is(&l, 0, "bad")) {
			word_u32(&l, 1, &out->bad);
		}
	}
	if (!out->present)
		out->serial = out->slot = out->confirmed = out->reached = 0;
}

uint32_t upd_boot_format(const UpdBoot *in, char *out, uint32_t cap)
{
	Out o = {out, cap, 0, cap == 0};
	if (cap)
		out[0] = 0;
	put(&o, "boot ");
	put_u32(&o, in->serial);
	put(&o, " ");
	put_u32(&o, in->slot);
	put(&o, "\nconfirmed ");
	put_u32(&o, in->confirmed ? 1 : 0);
	put(&o, "\n");
	if (in->reached)
		put(&o, "reached 1\n");
	if (in->fail_serial) {
		put(&o, "fail ");
		put_u32(&o, in->fail_serial);
		put(&o, " ");
		put_u32(&o, in->fail_count);
		put(&o, "\n");
	}
	if (in->bad) {
		put(&o, "bad ");
		put_u32(&o, in->bad);
		put(&o, "\n");
	}
	return o.full ? 0 : o.len;
}

uint32_t upd_boot_count(UpdBoot *b)
{
	if (!b->present || b->serial == 0)
		return 0; /* the factory files are never rolled back */
	if (b->confirmed) {
		if (b->fail_serial == b->serial)
			b->fail_serial = b->fail_count = 0;
		return 0;
	}
	if (b->reached)
		return 0; /* it ran; turned off before its confirmation, which says nothing against it */
	if (b->fail_serial == b->serial) {
		++b->fail_count;
	} else {
		b->fail_serial = b->serial;
		b->fail_count = 1;
	}
	if (b->fail_count >= 2)
		b->bad = b->serial;
	return b->serial;
}

int upd_boot_order(const UpdBoot *b, uint32_t skip, const UpdInstalled slots[2], const int valid[2], uint32_t pps1,
		   int order[2])
{
	int n = 0, s;
	for (s = 0; s < 2; ++s) {
		const uint32_t serial = slots[s].serial;
		if (!valid[s] || serial == b->bad || serial == skip || slots[s].pps1 > pps1)
			continue;
		order[n++] = s + 1;
	}
	if (n == 2 && slots[1].serial > slots[0].serial) {
		order[0] = 2;
		order[1] = 1;
	}
	return n;
}
