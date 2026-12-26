/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * net.c: see net.h.
 */
#include <gccore.h>
#include <network.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "net.h"
#include "sd.h"
#include "update.h"
#include "crypto/sha256.h"

static int up, ours;

int net_start(void)
{
	int i, r = -1;
	if (up || net_get_status() == 0) /* already up: the launcher's own network thread started it */
		return 0;
	for (i = 0; i < 30; ++i) {
		r = net_init();
		if (r == 0)
			break;
		usleep(500 * 1000);
	}
	up = ours = r == 0;
	return up ? 0 : -1;
}

void net_stop(void)
{
	if (ours)
		net_deinit();
	up = ours = 0;
}

typedef int (*Sink)(void *ctx, const char *data, uint32_t n);

static int resolve(const char *host, uint32_t *ip)
{
	struct in_addr a;
	struct hostent *h;
	if (inet_aton(host, &a)) {
		*ip = a.s_addr;
		return 0;
	}
	h = net_gethostbyname(host);
	if (!h || h->h_addrtype != AF_INET || !h->h_addr_list || !h->h_addr_list[0])
		return -1;
	memcpy(ip, h->h_addr_list[0], 4);
	return 0;
}

/* One GET: the body (Content-Length when the server gives one) through sink. 0 when it all came. */
static int get(const char *base, const char *ref, Sink sink, void *ctx, char *err, uint32_t errcap)
{
	UpdUrl u;
	uint32_t ip, have = 0, head = 0, body = 0;
	char req[512], buf[4096];
	int s, status = 0, done = 0;
	int32_t length = -1;
	struct sockaddr_in sa;
	if (upd_url(base, ref, &u) != 0) {
		snprintf(err, errcap, "not a plain http:// address: %s", ref);
		return -1;
	}
	if (resolve(u.host, &ip) != 0) {
		snprintf(err, errcap, "could not find %s (DNS)", u.host);
		return -1;
	}
	s = net_socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s < 0) {
		snprintf(err, errcap, "no socket (%d)", s);
		return -1;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(u.port);
	sa.sin_addr.s_addr = ip;
	if (net_connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		snprintf(err, errcap, "%s refused the connection", u.host);
		net_close(s);
		return -1;
	}
	{
		const uint32_t n = upd_http_request(&u, req, sizeof(req));
		uint32_t off = 0;
		while (n && off < n) {
			const int w = net_send(s, req + off, n - off, 0);
			if (w <= 0)
				break;
			off += (uint32_t)w;
		}
		if (!n || off < n) {
			snprintf(err, errcap, "could not send the request");
			net_close(s);
			return -1;
		}
	}
	for (;;) {
		const int r = net_recv(s, buf + have, sizeof(buf) - have, 0);
		if (r <= 0) {
			done = r == 0;
			break;
		}
		have += (uint32_t)r;
		if (!head) {
			const int h = upd_http_head(buf, have, &status, &length, &head);
			if (h < 0) {
				snprintf(err, errcap, "the server did not answer in HTTP");
				net_close(s);
				return -1;
			}
			if (h == 0) {
				if (have == sizeof(buf)) {
					snprintf(err, errcap, "the server's answer had too long a head");
					net_close(s);
					return -1;
				}
				continue;
			}
			if (status != 200) {
				snprintf(err, errcap, "HTTP %d for %s", status, u.path);
				net_close(s);
				return -1;
			}
			if (have > head && sink(ctx, buf + head, have - head) != 0) {
				snprintf(err, errcap, "could not keep what came (the SD card?)");
				net_close(s);
				return -1;
			}
			body = have - head;
		} else {
			if (sink(ctx, buf, have) != 0) {
				snprintf(err, errcap, "could not keep what came (the SD card?)");
				net_close(s);
				return -1;
			}
			body += have;
		}
		have = 0;
		if (length >= 0 && body >= (uint32_t)length) {
			done = 1;
			break;
		}
	}
	net_close(s);
	if (!head || !done || (length >= 0 && body != (uint32_t)length)) {
		snprintf(err, errcap, "the download was cut off (%u bytes)", body);
		return -1;
	}
	return 0;
}

typedef struct {
	char *buf;
	uint32_t cap, len;
} Mem;

static int to_mem(void *ctx, const char *data, uint32_t n)
{
	Mem *m = ctx;
	if (m->len + n + 1 > m->cap)
		return -1;
	memcpy(m->buf + m->len, data, n);
	m->len += n;
	m->buf[m->len] = 0;
	return 0;
}

int http_get_mem(const char *base, const char *ref, char *buf, uint32_t cap, char *err, uint32_t errcap)
{
	Mem m = {buf, cap, 0};
	buf[0] = 0;
	return get(base, ref, to_mem, &m, err, errcap) == 0 ? (int)m.len : -1;
}

typedef struct {
	FILE *f;
	PpwSha256 sha;
	uint32_t done, size;
	void (*progress)(uint32_t, uint32_t);
} File;

static int to_file(void *ctx, const char *data, uint32_t n)
{
	File *t = ctx;
	if (t->done + n > t->size || fwrite(data, 1, n, t->f) != n)
		return -1;
	ppw_sha256_update(&t->sha, (const uint8_t *)data, n);
	t->done += n;
	if (t->progress)
		t->progress(t->done, t->size);
	return 0;
}

int http_get_file(const char *base, const char *ref, const char *path, uint32_t size, const uint8_t sha256[32],
		  void (*progress)(uint32_t, uint32_t), char *err, uint32_t errcap)
{
	char full[160], tmp[168];
	uint8_t digest[32], again[32];
	uint32_t back;
	File t;
	int r, closed;
	sd_mkdirs(path);
	sd_full(path, full, sizeof(full));
	snprintf(tmp, sizeof(tmp), "%s.tmp", full);
	memset(&t, 0, sizeof(t));
	t.f = fopen(tmp, "wb");
	t.size = size;
	t.progress = progress;
	if (!t.f) {
		snprintf(err, errcap, "could not create %s on the SD card", path);
		return -1;
	}
	ppw_sha256_init(&t.sha);
	r = get(base, ref, to_file, &t, err, errcap);
	closed = fclose(t.f) == 0;
	ppw_sha256_final(&t.sha, digest);
	if (r == 0 && (!closed || t.done != size || memcmp(digest, sha256, 32) != 0)) {
		snprintf(err, errcap, "%s did not arrive as the release names it (%u of %u bytes)", path, t.done, size);
		r = -1;
	}
	if (r == 0) {
		/* what the card holds, read back */
		char tpath[168];
		snprintf(tpath, sizeof(tpath), "%s.tmp", path);
		if (sd_hash(tpath, &back, again) != 0 || back != size || memcmp(again, sha256, 32) != 0) {
			snprintf(err, errcap, "%s read back wrong from the SD card", path);
			r = -1;
		}
	}
	if (r != 0) {
		remove(tmp);
		return -1;
	}
	if (sd_commit_tmp(path) != 0) {
		snprintf(err, errcap, "could not put %s in place", path);
		return -1;
	}
	return 0;
}
