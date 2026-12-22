/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * update.c: see update.h.
 */
#include <string.h>
#include "update.h"
#include "json.h"
#include "crypto/monocypher.h"

const char *upd_result_name(int r)
{
	static const char *const names[] = {"newer: taken", "bad signature", "not a manifest this build reads",
					    "for another channel", "not newer than what is installed",
					    "marked bad by two failed boots", "needs a newer PPS1.rel (manual install)"};
	return r >= 0 && r <= UPD_NEEDS_PPS1 ? names[r] : "?";
}

const char *upd_file_name(int k)
{
	return k < UPD_FILES ? UPD_FILE_NAMES[k] : "PPWCHAT.rel";
}

static int get_u32(JsonSpan obj, const char *key, uint32_t *out)
{
	JsonSpan v;
	return json_get(obj, key, &v) == 0 && json_u32(v, out) == 0 ? 0 : -1;
}

static int get_str(JsonSpan obj, const char *key, char *out, uint32_t cap, int required)
{
	JsonSpan v;
	out[0] = 0;
	if (json_get(obj, key, &v) != 0)
		return required ? -1 : 0;
	return json_string(v, out, cap) == 0 && strlen(out) + 1 < cap ? 0 : -1; /* cut: refused */
}

/* The file entries of one list ("files", "extraFiles") into m: -1 on any name not ours or seen before. */
static int parse_files(JsonSpan files, UpdManifest *m, uint32_t *seen)
{
	JsonSpan f;
	uint32_t i;
	for (i = 0; json_item(files, i, &f) == 0; ++i) {
		char name[24], hex[72];
		int k;
		if (get_str(f, "name", name, sizeof(name), 1) != 0)
			return -1;
		for (k = 0; k < UPD_ALL && strcmp(name, upd_file_name(k)) != 0; ++k)
			;
		if (k == UPD_ALL || (*seen >> k & 1))
			return -1; /* only our four files, once each: nothing else is ever written to the card */
		if (get_u32(f, "size", &m->size[k]) != 0 || m->size[k] == 0 ||
		    get_str(f, "sha256", hex, sizeof(hex), 1) != 0 || upd_hex32(hex, m->sha256[k]) != 0 ||
		    get_str(f, "url", m->url[k], sizeof(m->url[k]), 1) != 0)
			return -1;
		*seen |= 1u << k;
	}
	return 0;
}

static int parse(const char *text, uint32_t len, UpdManifest *m)
{
	JsonSpan obj = {text, len}, files, extra;
	uint32_t seen = 0;
	memset(m, 0, sizeof(*m));
	if (get_u32(obj, "format", &m->format) != 0 || m->format != 1)
		return -1;
	if (get_u32(obj, "serial", &m->serial) != 0 || m->serial == 0 || get_u32(obj, "pps1", &m->pps1) != 0)
		return -1;
	if (get_str(obj, "channel", m->channel, sizeof(m->channel), 1) != 0 ||
	    get_str(obj, "version", m->version, sizeof(m->version), 1) != 0)
		return -1;
	/* for the log and the player's line only */
	get_str(obj, "brawlOnline", m->brawl_online, sizeof(m->brawl_online), 0);
	if (get_str(obj, "notes", m->notes, sizeof(m->notes), 0) != 0)
		m->notes[0] = 0;
	get_u32(obj, "netcode", &m->netcode);
	get_u32(obj, "ppom", &m->ppom);
	get_u32(obj, "api", &m->api);
	if (json_get(obj, "files", &files) != 0 || json_get(obj, "extraFiles", &extra) != 0 ||
	    parse_files(files, m, &seen) != 0 || parse_files(extra, m, &seen) != 0)
		return -1;
	return seen == (1u << UPD_ALL) - 1 ? 0 : -1;
}

int upd_manifest_check(const char *text, uint32_t len, const uint8_t sig[64], const uint8_t key[32], const char *channel,
		       uint32_t installed, uint32_t bad, uint32_t pps1, UpdManifest *m)
{
	memset(m, 0, sizeof(*m));
	if (len == 0 || len > UPD_MANIFEST_MAX || crypto_ed25519_check(sig, key, (const uint8_t *)text, len) != 0)
		return UPD_BAD_SIGNATURE;
	if (parse(text, len, m) != 0)
		return UPD_BAD_MANIFEST;
	if (strcmp(m->channel, channel) != 0)
		return UPD_OTHER_CHANNEL;
	if (m->serial <= installed)
		return UPD_NOT_NEWER;
	if (m->serial == bad)
		return UPD_MARKED_BAD;
	if (m->pps1 > pps1)
		return UPD_NEEDS_PPS1;
	return UPD_TAKE;
}

/* ---- installed.txt's chat line */

int upd_installed_chat(const char *text, uint32_t len, uint32_t *size, uint8_t sha256[32])
{
	static const char name[] = "PPWCHAT.rel ";
	uint32_t at = 0, i;
	while (at < len) {
		uint32_t end = at, v = 0, digits = 0;
		char hex[65];
		while (end < len && text[end] != '\n')
			++end;
		for (i = 0; name[i] && at + i < end && text[at + i] == name[i]; ++i)
			;
		if (!name[i]) {
			for (i += at; i < end && text[i] >= '0' && text[i] <= '9' && digits < 9; ++i, ++digits)
				v = v * 10 + (uint32_t)(text[i] - '0');
			if (digits && i + 65 <= end && text[i] == ' ') {
				memcpy(hex, text + i + 1, 64);
				hex[64] = 0;
				if (upd_hex32(hex, sha256) == 0 && (i + 65 == end || (i + 66 == end && text[end - 1] == '\r'))) {
					*size = v;
					return 0;
				}
			}
		}
		at = end + 1;
	}
	return -1;
}

uint32_t upd_installed_add_chat(char *text, uint32_t len, uint32_t cap, uint32_t size, const uint8_t sha256[32])
{
	JsonOut o; /* json.h's writer is a plain appender: used for the text */
	char two[3];
	int i;
	if (len >= cap)
		return 0;
	jo_init(&o, text + len, cap - len);
	jo_raw(&o, upd_file_name(UPD_CHAT));
	jo_raw(&o, " ");
	jo_u32(&o, size);
	jo_raw(&o, " ");
	two[2] = 0;
	for (i = 0; i < 32; ++i) {
		two[0] = "0123456789abcdef"[sha256[i] >> 4];
		two[1] = "0123456789abcdef"[sha256[i] & 15];
		jo_raw(&o, two);
	}
	jo_raw(&o, "\n");
	return o.overflow ? 0 : len + o.len;
}

/* ---- URLs and HTTP */

/* s starts with p (the module's libc has no strncmp or strstr: online/wii/libc.c) */
static int prefix(const char *s, const char *p)
{
	while (*p && *s == *p)
		++s, ++p;
	return *p == 0;
}

static int copy_n(char *dst, uint32_t cap, const char *src, uint32_t n)
{
	if (n + 1 > cap)
		return -1;
	memcpy(dst, src, n);
	dst[n] = 0;
	return 0;
}

static int absolute(const char *url, UpdUrl *out)
{
	const char *p = url + 7, *host = p, *path;
	uint32_t port = 80;
	if (!prefix(url, "http://"))
		return -1;
	while (*p && *p != ':' && *p != '/')
		++p;
	if (p == host || copy_n(out->host, sizeof(out->host), host, (uint32_t)(p - host)) != 0)
		return -1;
	if (*p == ':') {
		port = 0;
		for (++p; *p >= '0' && *p <= '9'; ++p)
			if ((port = port * 10 + (uint32_t)(*p - '0')) > 65535)
				return -1;
		if (port == 0)
			return -1;
	}
	if (*p != '/' && *p)
		return -1;
	path = *p ? p : "/";
	out->port = (uint16_t)port;
	return copy_n(out->path, sizeof(out->path), path, (uint32_t)strlen(path));
}

int upd_url(const char *base, const char *ref, UpdUrl *out)
{
	uint32_t n;
	memset(out, 0, sizeof(*out));
	if (prefix(ref, "http://"))
		return absolute(ref, out);
	for (n = 0; ref[n]; ++n)
		if (prefix(ref + n, "://"))
			return -1; /* https and the rest: the Wii has no usable TLS */
	if (ref[0] == 0)
		return -1;
	if (absolute(base, out) != 0)
		return -1;
	/* base's path as a folder, then ref (a leading '/' is from the host's root) */
	if (ref[0] == '/') {
		n = 0;
	} else {
		n = (uint32_t)strlen(out->path);
		if (out->path[n - 1] != '/') {
			if (n + 2 > sizeof(out->path))
				return -1;
			out->path[n++] = '/';
			out->path[n] = 0;
		}
	}
	return copy_n(out->path + n, sizeof(out->path) - n, ref, (uint32_t)strlen(ref));
}

uint32_t upd_http_request(const UpdUrl *u, char *out, uint32_t cap)
{
	JsonOut o; /* json.h's writer is a plain appender: used for the text */
	jo_init(&o, out, cap);
	jo_raw(&o, "GET ");
	jo_raw(&o, u->path);
	jo_raw(&o, " HTTP/1.0\r\nHost: ");
	jo_raw(&o, u->host);
	if (u->port != 80) {
		jo_raw(&o, ":");
		jo_u32(&o, u->port);
	}
	jo_raw(&o, "\r\nUser-Agent: PeakPlus-Wii\r\nAccept: */*\r\nConnection: close\r\n\r\n");
	return o.overflow ? 0 : o.len;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int upd_http_head(const char *buf, uint32_t len, int *status, int32_t *length, uint32_t *head)
{
	uint32_t i, end = 0, line;
	int s = 0, k;
	for (i = 3; i < len; ++i) {
		if (buf[i - 3] == '\r' && buf[i - 2] == '\n' && buf[i - 1] == '\r' && buf[i] == '\n') {
			end = i + 1;
			break;
		}
	}
	if (len >= 5 && !prefix(buf, "HTTP/"))
		return -1;
	if (!end)
		return 0;
	/* "HTTP/1.x NNN ..." */
	for (i = 5; i < end && buf[i] != ' '; ++i)
		;
	for (k = 0, ++i; k < 3; ++k, ++i) {
		if (i >= end || buf[i] < '0' || buf[i] > '9')
			return -1;
		s = s * 10 + (buf[i] - '0');
	}
	*status = s;
	*length = -1;
	*head = end;
	/* the headers, one per line: Content-Length (case does not matter) */
	for (line = 0; line < end; ) {
		static const char name[] = "content-length:";
		uint32_t j = 0, v = 0;
		while (line + j < end && name[j] && lower(buf[line + j]) == name[j])
			++j;
		if (!name[j]) {
			int digits = 0;
			for (i = line + j; i < end && buf[i] == ' '; ++i)
				;
			for (; i < end && buf[i] >= '0' && buf[i] <= '9' && digits < 9; ++i, ++digits)
				v = v * 10 + (uint32_t)(buf[i] - '0');
			if (digits)
				*length = (int32_t)v;
		}
		while (line < end && buf[line] != '\n')
			++line;
		++line;
	}
	return 1;
}
