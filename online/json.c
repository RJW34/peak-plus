/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 */
#include <string.h>
#include "json.h"

void jo_init(JsonOut *o, char *buf, uint32_t cap)
{
	o->buf = buf;
	o->cap = cap;
	o->len = 0;
	o->overflow = cap == 0;
	if (cap)
		buf[0] = '\0';
}

static void put(JsonOut *o, char c)
{
	if (o->len + 1 >= o->cap) {
		o->overflow = 1;
		return;
	}
	o->buf[o->len++] = c;
	o->buf[o->len] = '\0';
}

void jo_raw(JsonOut *o, const char *text)
{
	while (*text)
		put(o, *text++);
}

void jo_str(JsonOut *o, const char *text)
{
	static const char hex[] = "0123456789abcdef";
	put(o, '"');
	for (; *text; ++text) {
		unsigned char c = (unsigned char)*text;
		if (c == '"' || c == '\\') {
			put(o, '\\');
			put(o, (char)c);
		} else if (c < 0x20) {
			jo_raw(o, "\\u00");
			put(o, hex[c >> 4]);
			put(o, hex[c & 15]);
		} else {
			put(o, (char)c);
		}
	}
	put(o, '"');
}

void jo_u32(JsonOut *o, uint32_t v)
{
	char t[11];
	int n = 0;
	do {
		t[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (n)
		put(o, t[--n]);
}

void jo_key(JsonOut *o, const char *key, int first)
{
	if (!first)
		put(o, ',');
	jo_str(o, key);
	put(o, ':');
}

/* Reader */

static const char *ws(const char *p, const char *end)
{
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
		++p;
	return p;
}

/* Past the value starting at p, or NULL when it is malformed. */
static const char *skip(const char *p, const char *end)
{
	p = ws(p, end);
	if (p >= end)
		return NULL;
	if (*p == '"') {
		for (++p; p < end; ++p) {
			if (*p == '\\')
				++p;
			else if (*p == '"')
				return p + 1;
		}
		return NULL;
	}
	if (*p == '{' || *p == '[') {
		int depth = 0;
		for (; p < end; ++p) {
			if (*p == '"') {
				p = skip(p, end);
				if (!p)
					return NULL;
				--p;
			} else if (*p == '{' || *p == '[') {
				++depth;
			} else if (*p == '}' || *p == ']') {
				if (--depth == 0)
					return p + 1;
			}
		}
		return NULL;
	}
	while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t')
		++p;
	return p;
}

int json_get(JsonSpan obj, const char *key, JsonSpan *value)
{
	const char *p = obj.p, *end = obj.p + obj.n;
	size_t klen = strlen(key);

	p = ws(p, end);
	if (p >= end || *p != '{')
		return -1;
	++p;
	for (;;) {
		const char *k, *kend, *v;
		p = ws(p, end);
		if (p >= end || *p == '}' || *p != '"')
			return -1;
		k = p + 1;
		kend = skip(p, end);
		if (!kend)
			return -1;
		p = ws(kend, end);
		if (p >= end || *p != ':')
			return -1;
		v = ws(p + 1, end);
		p = skip(v, end);
		if (!p)
			return -1;
		if ((size_t)(kend - 1 - k) == klen && memcmp(k, key, klen) == 0) {
			value->p = v;
			value->n = (uint32_t)(p - v);
			return 0;
		}
		p = ws(p, end);
		if (p < end && *p == ',')
			++p;
		else
			return -1;
	}
}

int json_key(JsonSpan obj, uint32_t index, JsonSpan *key)
{
	const char *p = obj.p, *end = obj.p + obj.n;
	uint32_t i = 0;

	p = ws(p, end);
	if (p >= end || *p != '{')
		return -1;
	++p;
	for (;;) {
		const char *k, *kend;
		p = ws(p, end);
		if (p >= end || *p != '"')
			return -1;
		k = p + 1;
		kend = skip(p, end);
		if (!kend)
			return -1;
		p = ws(kend, end);
		if (p >= end || *p != ':')
			return -1;
		p = skip(p + 1, end);
		if (!p)
			return -1;
		if (i++ == index) {
			key->p = k;
			key->n = (uint32_t)(kend - 1 - k);
			return 0;
		}
		p = ws(p, end);
		if (p < end && *p == ',')
			++p;
		else
			return -1;
	}
}

int json_item(JsonSpan arr, uint32_t index, JsonSpan *value)
{
	const char *p = arr.p, *end = arr.p + arr.n;
	uint32_t i = 0;

	p = ws(p, end);
	if (p >= end || *p != '[')
		return -1;
	++p;
	for (;;) {
		const char *v = ws(p, end);
		if (v >= end || *v == ']')
			return -1;
		p = skip(v, end);
		if (!p)
			return -1;
		if (i++ == index) {
			value->p = v;
			value->n = (uint32_t)(p - v);
			return 0;
		}
		p = ws(p, end);
		if (p < end && *p == ',')
			++p;
		else
			return -1;
	}
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

int json_string(JsonSpan v, char *out, uint32_t cap)
{
	const char *p = v.p, *end = v.p + v.n;
	uint32_t n = 0;

	if (cap == 0 || v.n < 2 || *p != '"')
		return -1;
	for (++p; p < end && *p != '"'; ++p) {
		unsigned cp = (unsigned char)*p;
		int escaped = 0;
		if (cp == '\\' && p + 1 < end) {
			escaped = 1;
			char e = *++p;
			switch (e) {
			case 'n': cp = '\n'; break;
			case 't': cp = '\t'; break;
			case 'r': cp = '\r'; break;
			case 'b': cp = '\b'; break;
			case 'f': cp = '\f'; break;
			case 'u':
				if (p + 4 >= end)
					return -1;
				cp = 0;
				for (int i = 1; i <= 4; ++i) {
					int h = hexval(p[i]);
					if (h < 0)
						return -1;
					cp = cp << 4 | (unsigned)h;
				}
				p += 4;
				break;
			default: cp = (unsigned char)e; break;
			}
		}
		/* Raw bytes are already UTF-8; a backslash-u escape is encoded to it (surrogate pairs are left
		 * as two code points: names are short ASCII/kana). */
		if (cp < 0x80 || !escaped) {
			if (n + 1 < cap) out[n++] = (char)cp;
		} else if (cp < 0x800) {
			if (n + 2 < cap) { out[n++] = (char)(0xC0 | cp >> 6); out[n++] = (char)(0x80 | (cp & 63)); }
		} else {
			if (n + 3 < cap) {
				out[n++] = (char)(0xE0 | cp >> 12);
				out[n++] = (char)(0x80 | (cp >> 6 & 63));
				out[n++] = (char)(0x80 | (cp & 63));
			}
		}
	}
	out[n] = '\0';
	return 0;
}

int json_bool(JsonSpan v, int *out)
{
	if (v.n == 4 && memcmp(v.p, "true", 4) == 0) { *out = 1; return 0; }
	if (v.n == 5 && memcmp(v.p, "false", 5) == 0) { *out = 0; return 0; }
	return -1;
}

int json_u32(JsonSpan v, uint32_t *out)
{
	uint32_t n = 0, i;
	if (v.n == 0 || v.n > 10)
		return -1;
	for (i = 0; i < v.n; ++i) {
		uint32_t d = (uint32_t)(v.p[i] - '0');
		if (v.p[i] < '0' || v.p[i] > '9' || n > (0xFFFFFFFFu - d) / 10)
			return -1;
		n = n * 10 + d;
	}
	*out = n;
	return 0;
}

int json_is_null(JsonSpan v)
{
	return v.n == 4 && memcmp(v.p, "null", 4) == 0;
}
