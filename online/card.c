/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * card.c: see card.h. memcpy, memmove, memcmp, strlen and strcmp only: the main module links it.
 */
#include <string.h>
#include "card.h"

static int get_str(JsonSpan obj, const char *key, char *out, uint32_t cap)
{
	JsonSpan v;
	out[0] = 0;
	return json_get(obj, key, &v) == 0 && json_string(v, out, cap) == 0 && strlen(out) + 1 < cap ? 0 : -1;
}

static int get_u32(JsonSpan obj, const char *key, uint32_t *out)
{
	JsonSpan v;
	return json_get(obj, key, &v) == 0 && json_u32(v, out) == 0 ? 0 : -1;
}

static int get_pinned(JsonSpan obj, uint32_t *size, uint8_t sha256[32], char *url)
{
	char hex[72];
	return get_u32(obj, "size", size) == 0 && *size > 0 && get_str(obj, "sha256", hex, sizeof(hex)) == 0 &&
			       upd_hex32(hex, sha256) == 0 && get_str(obj, "url", url, UPD_URL_MAX) == 0 && url[0]
		       ? 0
		       : -1;
}

int card_ref(JsonSpan obj, const char *key, CardRef *out)
{
	JsonSpan v;
	memset(out, 0, sizeof(*out));
	return json_get(obj, key, &v) == 0 && get_pinned(v, &out->size, out->sha256, out->url) == 0 ? 0 : -1;
}

int card_info(const char *text, uint32_t len, CardInfo *out)
{
	JsonSpan obj = {text, len}, v;
	uint32_t format;
	memset(out, 0, sizeof(*out));
	if (get_u32(obj, "format", &format) != 0 || format != 1 || json_get(obj, "files", &v) != 0)
		return -1;
	if (get_str(obj, "launcher", out->launcher, sizeof(out->launcher)) != 0)
		out->launcher[0] = 0;
	if (get_str(obj, "news", out->news, sizeof(out->news)) != 0)
		out->news[0] = 0;
	if (json_get(obj, "pplus", &v) == 0) {
		if (get_str(v, "version", out->pplus, sizeof(out->pplus)) != 0 || !out->pplus[0] ||
		    get_pinned(v, &out->pplus_ref.size, out->pplus_ref.sha256, out->pplus_ref.url) != 0)
			return -1;
	}
	return 0;
}

int card_entry_parse(JsonSpan f, int pplus_list, CardFile *out)
{
	char group[16];
	memset(out, 0, sizeof(*out));
	if (pplus_list)
		out->group = CARD_PPLUS;
	else if (get_str(f, "group", group, sizeof(group)) != 0)
		return -1;
	else if (strcmp(group, "launcher") == 0)
		out->group = CARD_LAUNCHER;
	else if (strcmp(group, "pps1") == 0)
		out->group = CARD_PPS1;
	else
		return -1;
	if (get_str(f, "path", out->path, sizeof(out->path)) != 0 || !card_path_ok(out->group, out->path) ||
	    get_pinned(f, &out->size, out->sha256, out->url) != 0)
		return -1;
	if (out->group == CARD_PPS1 && (get_u32(f, "api", &out->api) != 0 || out->api == 0))
		return -1;
	return 0;
}

int card_entry(const char *text, uint32_t len, uint32_t index, int pplus_list, CardFile *out)
{
	JsonSpan obj = {text, len}, files, f;
	memset(out, 0, sizeof(*out));
	if (json_get(obj, "files", &files) != 0)
		return -1;
	if (json_item(files, index, &f) != 0)
		return 1;
	return card_entry_parse(f, pplus_list, out);
}

static int starts(const char *s, const char *prefix)
{
	size_t n = strlen(prefix);
	return strlen(s) >= n && memcmp(s, prefix, n) == 0;
}

/* Lower case, for FAT's case-blind names. */
static void lower(const char *s, char *out, uint32_t cap)
{
	uint32_t i;
	for (i = 0; s[i] && i + 1 < cap; ++i)
		out[i] = s[i] >= 'A' && s[i] <= 'Z' ? (char)(s[i] + 32) : s[i];
	out[i] = 0;
}

int card_path_ok(int group, const char *path)
{
	char p[CARD_PATH_MAX];
	uint32_t i, n = (uint32_t)strlen(path);
	if (n == 0 || n + 1 > sizeof(p))
		return 0;
	lower(path, p, sizeof(p));
	for (i = 0; i < n; ++i) {
		const char c = p[i];
		const int ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ||
			       c == '+' || c == ' ' || c == '/';
		if (!ok || (c == '/' && (i == 0 || p[i - 1] == '/')) || (c == '.' && (i == 0 || p[i - 1] == '/' || p[i - 1] == '.')))
			return 0; /* no "..", no hidden or empty names, no leading slash */
	}
	if (p[n - 1] == '/' || p[n - 1] == ' ' || p[n - 1] == '.')
		return 0;
	switch (group) {
	case CARD_LAUNCHER: {
		const size_t d = strlen(LAUNCHER_DIR);
		if (!starts(p, LAUNCHER_DIR) || n == d)
			return 0;
		for (i = (uint32_t)d; i < n; ++i)
			if (p[i] == '/')
				return 0; /* the launcher's own folder, no deeper */
		return 1;
	}
	case CARD_PPS1:
		return strcmp(p, "project+/pf/plugins/pps1.rel") == 0;
	case CARD_PPLUS:
		return starts(p, "project+/") && !starts(p, "project+/pf/ppwnet/") && strcmp(p, "project+/pf/ppwnet") != 0 &&
		       strcmp(p, "project+/pf/plugins/pps1.rel") != 0 && strcmp(p, "project+/ppw_net.json") != 0 &&
		       strcmp(p, "project+/chat-identity.key") != 0 && !starts(p, "project+/ppw_net.json");
	default:
		return 0;
	}
}

/* ---- ppw_net.json */

static const char *ws(const char *p, const char *end)
{
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
		++p;
	return p;
}

/* The span of key and value (`"key": value`) of `key` in the object; 0 when found. */
static int member(const char *text, uint32_t len, const char *key, uint32_t *kstart, uint32_t *vstart, uint32_t *vend)
{
	JsonSpan obj = {text, len}, v;
	const size_t klen = strlen(key);
	if (json_get(obj, key, &v) != 0)
		return -1;
	*vstart = (uint32_t)(v.p - text);
	*vend = *vstart + v.n;
	/* back from the value over the colon and spaces to the key's opening quote */
	{
		const char *p = v.p;
		while (p > text && p[-1] != ':')
			--p;
		if (p == text)
			return -1;
		--p; /* the colon */
		while (p > text && (p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\r' || p[-1] == '\n'))
			--p;
		if ((uint32_t)(p - text) < klen + 2)
			return -1;
		p -= klen + 2;
		if (p[0] != '"' || memcmp(p + 1, key, klen) != 0 || p[klen + 1] != '"')
			return -1;
		*kstart = (uint32_t)(p - text);
	}
	return 0;
}

static int is_object(const char *text, uint32_t len, uint32_t *close)
{
	const char *end = text + len, *p = ws(text, end), *q = end;
	if (p >= end || *p != '{')
		return 0;
	while (q > p && (q[-1] == ' ' || q[-1] == '\t' || q[-1] == '\r' || q[-1] == '\n'))
		--q;
	if (q <= p || q[-1] != '}')
		return 0;
	*close = (uint32_t)(q - 1 - text);
	return 1;
}

uint32_t card_config_set(char *text, uint32_t len, uint32_t cap, const char *key, const char *value)
{
	uint32_t close, ks, vs, ve;
	const uint32_t vlen = (uint32_t)strlen(value), klen = (uint32_t)strlen(key);
	if (!is_object(text, len, &close))
		return 0;
	if (member(text, len, key, &ks, &vs, &ve) == 0) {
		const uint32_t n = len - (ve - vs) + vlen;
		if (n + 1 > cap)
			return 0;
		memmove(text + vs + vlen, text + ve, len - ve + 1);
		memcpy(text + vs, value, vlen);
		return n;
	}
	{
		/* before the closing brace, after the last member (with a comma when there is one) */
		const char *p = text + close;
		int empty;
		uint32_t at, add;
		char lead[4];
		while (p > text && (p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\r' || p[-1] == '\n'))
			--p;
		empty = p > text && p[-1] == '{';
		at = (uint32_t)(p - text);
		lead[0] = 0;
		if (!empty)
			memcpy(lead, ",", 2);
		add = (uint32_t)strlen(lead) + 3 + klen + 4 + vlen; /* lead \n  "key": value */
		if (len + add + 1 > cap)
			return 0;
		memmove(text + at + add, text + at, len - at + 1);
		{
			char *o = text + at;
			const uint32_t l = (uint32_t)strlen(lead);
			memcpy(o, lead, l);
			o += l;
			memcpy(o, "\n  \"", 4);
			o += 4;
			memcpy(o, key, klen);
			o += klen;
			memcpy(o, "\": ", 3);
			o += 3;
			memcpy(o, value, vlen);
		}
		return len + add;
	}
}

uint32_t card_config_remove(char *text, uint32_t len, const char *key)
{
	uint32_t close, ks, vs, ve, from, to;
	if (!is_object(text, len, &close))
		return 0;
	if (member(text, len, key, &ks, &vs, &ve) != 0)
		return len;
	from = ks;
	to = ve;
	{
		/* the comma after it (and the spaces before that), else the comma before it */
		const char *p = ws(text + ve, text + len);
		if (p < text + len && *p == ',') {
			to = (uint32_t)(p + 1 - text);
			/* take the member's own leading spaces too */
			while (from > 0 && (text[from - 1] == ' ' || text[from - 1] == '\t' || text[from - 1] == '\r' ||
					    text[from - 1] == '\n'))
				--from;
		} else {
			uint32_t b = ks;
			while (b > 0 && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '\r' || text[b - 1] == '\n'))
				--b;
			if (b > 0 && text[b - 1] == ',')
				from = b - 1;
		}
	}
	memmove(text + from, text + to, len - to + 1);
	return len - (to - from);
}
