/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * https.c: one HTTPS request, TLS 1.2 by BearSSL's engine API, or one plain HTTP request (https.h). The engine is pumped by hand
 * over the non-blocking socket, a bounded number of steps per poll, so a frame never waits on the
 * network; the elliptic-curve steps of the handshake do run inside one poll each.
 *
 * Only what Brawl Online's front end (Cloudflare) needs is configured, so only that is linked: TLS 1.2,
 * ECDHE_ECDSA with ChaCha20-Poly1305 (and AES-128-GCM unless PPW_HTTPS_NO_AESGCM), the NIST curves by
 * BearSSL's generic i31 code (P-256 for the key exchange and the server's key, P-384 for the CA
 * signatures), SHA-256 and SHA-384. No RSA: every root in https_anchors.h is ECDSA.
 */
#include <string.h>
#include "https.h"
#include "https_anchors.h"
#include "wii/update_tcp.h"

#define DAY0_UNIX 719528u /* BearSSL counts days from 1 January of year 0; this is 1970-01-01 */
#define SLACK_DAYS 1u

static const uint16_t suites[] = {
	BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
#ifndef PPW_HTTPS_NO_AESGCM
	BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
#endif
};

/* 1 when the certificate expired before the latest time known to have passed (the rule in https.h),
 * else 0. notBefore is not judged: a Wii's clock is often behind, and no CA dates certificates ahead. */
static int time_check(void *ctx, uint32_t nbd, uint32_t nbs, uint32_t nad, uint32_t nas)
{
	const PpwHttps *h = ctx;
	int floor_later = h->floor_days > h->now_days ||
	                  (h->floor_days == h->now_days && h->floor_secs > h->now_secs);
	uint32_t lo_d = floor_later ? h->floor_days : h->now_days;
	uint32_t lo_s = floor_later ? h->floor_secs : h->now_secs;
	(void)nbd;
	(void)nbs;
	return nad + SLACK_DAYS < lo_d || (nad + SLACK_DAYS == lo_d && nas < lo_s);
}

static char *put(char *p, const char *end, const char *s)
{
	while (*s && p < end)
		*p++ = *s++;
	return p;
}

static char *put_u32(char *p, const char *end, uint32_t v)
{
	char t[10];
	int n = 0;
	do
		t[n++] = (char)('0' + v % 10);
	while (v /= 10);
	while (n && p < end)
		*p++ = t[--n];
	return p;
}

int ppw_https_start(PpwHttps *h, int top_fd, uint32_t ip, uint16_t port, int tls, const char *host,
                    const char *method, const char *path, const char *body, uint32_t body_len,
                    const void *seed, size_t seed_len, uint32_t now_unix, uint32_t floor_unix)
{
	br_ssl_engine_context *eng = &h->sc.eng;
	char *p = h->req, *end = h->req + sizeof(h->req);

	h->state = PPW_HTTPS_FAILED;
	h->err = -3;
	h->tcp_rc = 0;
	h->status = 0;
	h->tls = tls;
#ifdef PPW_HTTPS_MEASURE
	h->max_rec = h->max_app_rec = 0;
	h->rec_left = h->rec_hdr_have = 0;
#endif
	h->req_off = h->resp_len = 0;
	h->resp[0] = 0;
	h->now_days = now_unix / 86400 + DAY0_UNIX;
	h->now_secs = now_unix % 86400;
	h->floor_days = floor_unix / 86400 + DAY0_UNIX;
	h->floor_secs = floor_unix % 86400;

	p = put(p, end, method);
	p = put(p, end, " ");
	p = put(p, end, path);
	p = put(p, end, " HTTP/1.1\r\nHost: ");
	p = put(p, end, host);
	if (port != (tls ? 443 : 80)) {
		p = put(p, end, ":");
		p = put_u32(p, end, port);
	}
	p = put(p, end, "\r\nUser-Agent: PeakPlusWii\r\nAccept: application/json\r\nConnection: close\r\n");
	if (body) {
		p = put(p, end, "Content-Type: application/json\r\nContent-Length: ");
		p = put_u32(p, end, body_len);
		p = put(p, end, "\r\n");
	}
	p = put(p, end, "\r\n");
	if (body) {
		if ((uint32_t)(end - p) < body_len)
			return -1;
		memcpy(p, body, body_len);
		p += body_len;
	}
	if (p >= end)
		return -1;
	h->req_len = (uint32_t)(p - h->req);
	if (!tls)
		goto connect_tcp;

	br_ssl_client_zero(&h->sc);
	br_ssl_engine_set_versions(eng, BR_TLS12, BR_TLS12);
	br_ssl_engine_set_suites(eng, suites, sizeof(suites) / sizeof(suites[0]));
	br_ssl_engine_set_hash(eng, br_sha256_ID, &br_sha256_vtable);
	br_ssl_engine_set_prf_sha256(eng, &br_tls12_sha256_prf);
	br_ssl_engine_set_ec(eng, &br_ec_prime_i31);
	br_ssl_engine_set_ecdsa(eng, &br_ecdsa_i31_vrfy_asn1);
	br_ssl_engine_set_chapol(eng, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);
	br_ssl_engine_set_chacha20(eng, &br_chacha20_ct_run);
	br_ssl_engine_set_poly1305(eng, &br_poly1305_ctmul_run);
#ifndef PPW_HTTPS_NO_AESGCM
	br_ssl_engine_set_gcm(eng, &br_sslrec_in_gcm_vtable, &br_sslrec_out_gcm_vtable);
	br_ssl_engine_set_aes_ctr(eng, &br_aes_ct_ctr_vtable);
	br_ssl_engine_set_ghash(eng, &br_ghash_ctmul32);
#endif

	br_x509_minimal_init(&h->xc, &br_sha256_vtable, PPW_TLS_ANCHORS, PPW_TLS_ANCHORS_NUM);
	br_x509_minimal_set_hash(&h->xc, br_sha256_ID, &br_sha256_vtable);
	br_x509_minimal_set_hash(&h->xc, br_sha384_ID, &br_sha384_vtable);
	br_x509_minimal_set_ecdsa(&h->xc, &br_ec_prime_i31, &br_ecdsa_i31_vrfy_asn1);
	br_x509_minimal_set_time_callback(&h->xc, h, time_check);
	br_ssl_engine_set_x509(eng, &h->xc.vtable);

	br_ssl_engine_set_buffer(eng, h->iobuf, sizeof(h->iobuf), 0);
	if (seed_len < 32)
		return -1;
	br_ssl_engine_inject_entropy(eng, seed, seed_len);
	if (!br_ssl_client_reset(&h->sc, host, 0)) {
		h->err = br_ssl_engine_last_error(eng);
		return -1;
	}
connect_tcp:
	if (ppw_tcp_open(top_fd, ip, port) < 0) {
		h->err = -1;
		h->tcp_rc = ppw_tcp_rc;
		return -1;
	}
	h->err = 0;
	h->state = PPW_HTTPS_CONNECTING;
	return 0;
}

static int fail(PpwHttps *h, int err)
{
	h->err = err;
	if (err == -1)
		h->tcp_rc = ppw_tcp_rc;
	h->state = PPW_HTTPS_FAILED;
	ppw_tcp_close();
	return -1;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* The response is complete: Content-Length bytes after the headers, or, without a Content-Length,
 * the server closed. A full response buffer also ends it (the rest is not kept). */
static int response_complete(PpwHttps *h, int closed)
{
	const char *r = h->resp, *hdr_end = 0, *cl = 0;
	uint32_t i, n = 0;
	if (h->resp_len < 12 || memcmp(r, "HTTP/1.", 7))
		return 0;
	h->status = (r[9] - '0') * 100 + (r[10] - '0') * 10 + (r[11] - '0');
#ifdef PPW_HTTPS_MEASURE
	if (h->drain && !closed)
		return 0;
#endif
	if (h->resp_len == PPW_HTTPS_RESP)
		return 1;
	for (i = 0; i + 4 <= h->resp_len; ++i) {
		if (!memcmp(r + i, "\r\n\r\n", 4)) {
			hdr_end = r + i + 4;
			break;
		}
		if (r[i] == '\n' && i + 16 <= h->resp_len) {
			const char *k = "content-length:";
			uint32_t j = 0;
			while (k[j] && lower(r[i + 1 + j]) == k[j])
				++j;
			if (!k[j])
				cl = r + i + 1 + j;
		}
	}
	if (!hdr_end)
		return 0;
	if (!cl)
		return closed;
	while (*cl == ' ')
		++cl;
	while (*cl >= '0' && *cl <= '9')
		n = n * 10 + (uint32_t)(*cl++ - '0');
	return (uint32_t)(r + h->resp_len - hdr_end) >= n;
}

#ifdef PPW_HTTPS_MEASURE
/* The record layer's headers in what arrives, for the largest record length (sizing PPW_HTTPS_IOBUF). */
static void watch_records(PpwHttps *h, const unsigned char *b, int n)
{
	uint32_t left = h->rec_left, hdr_have = h->rec_hdr_have;
	unsigned char *hdr = h->rec_hdr;
	while (n > 0) {
		if (left) {
			uint32_t k = left < (uint32_t)n ? left : (uint32_t)n;
			left -= k, b += k, n -= (int)k;
			continue;
		}
		hdr[hdr_have++] = *b++, --n;
		if (hdr_have == 5) {
			left = (uint32_t)hdr[3] << 8 | hdr[4];
			if ((int)left > h->max_rec)
				h->max_rec = (int)left;
			if (hdr[0] == 23 && (int)left > h->max_app_rec)
				h->max_app_rec = (int)left;
			hdr_have = 0;
		}
	}
	h->rec_left = left;
	h->rec_hdr_have = hdr_have;
}
#endif

int ppw_https_poll(PpwHttps *h)
{
	br_ssl_engine_context *eng = &h->sc.eng;
	int step;
	if (h->state == PPW_HTTPS_DONE)
		return 1;
	if (h->state == PPW_HTTPS_FAILED)
		return -1;
	if (h->state == PPW_HTTPS_CONNECTING) {
		int c = ppw_tcp_connected();
		if (c < 0)
			return fail(h, -1);
		if (c == 0)
			return 0;
		h->state = PPW_HTTPS_TLS;
	}
	if (!h->tls) {
		/* plain HTTP: the request out, then the response in until it is complete */
		for (step = 0; step < 16; ++step) {
			int n;
			if (h->req_off < h->req_len) {
				n = ppw_tcp_send(h->req + h->req_off, h->req_len - h->req_off);
				if (n < 0)
					return fail(h, -1);
				if (n == 0)
					return 0;
				h->req_off += (uint32_t)n;
				continue;
			}
			n = ppw_tcp_recv(h->resp + h->resp_len, PPW_HTTPS_RESP - h->resp_len);
			if (n == -2 || (n > 0 && h->resp_len + (uint32_t)n == PPW_HTTPS_RESP)) {
				h->resp_len += n > 0 ? (uint32_t)n : 0;
				h->resp[h->resp_len] = 0;
				if (response_complete(h, 1))
					break;
				return fail(h, -2);
			}
			if (n < 0)
				return fail(h, -1);
			if (n == 0)
				return 0;
			h->resp_len += (uint32_t)n;
			h->resp[h->resp_len] = 0;
			if (response_complete(h, 0))
				break;
		}
		if (step == 16)
			return 0;
		h->state = PPW_HTTPS_DONE;
		ppw_tcp_close();
		return 1;
	}
	for (step = 0; step < 16; ++step) {
		unsigned st = br_ssl_engine_current_state(eng);
		unsigned char *buf;
		size_t len;
		int n;
		if (st & BR_SSL_CLOSED) {
			int e = br_ssl_engine_last_error(eng);
			if (e == BR_ERR_OK && response_complete(h, 1))
				break;
			return fail(h, e ? e : -2);
		}
		if (st & BR_SSL_SENDREC) {
			buf = br_ssl_engine_sendrec_buf(eng, &len);
			n = ppw_tcp_send(buf, (uint32_t)len);
			if (n < 0)
				return fail(h, -1);
			if (n == 0)
				return 0;
			br_ssl_engine_sendrec_ack(eng, (size_t)n);
			continue;
		}
		if (st & BR_SSL_RECVAPP) {
			size_t keep;
			buf = br_ssl_engine_recvapp_buf(eng, &len);
			keep = len < PPW_HTTPS_RESP - h->resp_len ? len : PPW_HTTPS_RESP - h->resp_len;
			memcpy(h->resp + h->resp_len, buf, keep);
			h->resp_len += (uint32_t)keep;
			h->resp[h->resp_len] = 0;
			br_ssl_engine_recvapp_ack(eng, len); /* past PPW_HTTPS_RESP: dropped */
			if (response_complete(h, 0))
				break;
			continue;
		}
		if ((st & BR_SSL_SENDAPP) && h->req_off < h->req_len) {
			buf = br_ssl_engine_sendapp_buf(eng, &len);
			if (len > h->req_len - h->req_off)
				len = h->req_len - h->req_off;
			memcpy(buf, h->req + h->req_off, len);
			h->req_off += (uint32_t)len;
			br_ssl_engine_sendapp_ack(eng, len);
			if (h->req_off == h->req_len)
				br_ssl_engine_flush(eng, 0);
			continue;
		}
		if (st & BR_SSL_RECVREC) {
			buf = br_ssl_engine_recvrec_buf(eng, &len);
			n = ppw_tcp_recv(buf, (uint32_t)len);
			if (n == -2) {
				if (response_complete(h, 1))
					break;
				return fail(h, -2);
			}
			if (n < 0)
				return fail(h, -1);
			if (n == 0)
				return 0;
#ifdef PPW_HTTPS_MEASURE
			watch_records(h, buf, n);
#endif
			br_ssl_engine_recvrec_ack(eng, (size_t)n);
			continue;
		}
		return 0;
	}
	if (step == 16)
		return 0;
	h->state = PPW_HTTPS_DONE;
	ppw_tcp_close();
	return 1;
}

void ppw_https_close(PpwHttps *h)
{
	if (h->state == PPW_HTTPS_CONNECTING || h->state == PPW_HTTPS_TLS)
		ppw_tcp_close();
	h->state = PPW_HTTPS_FAILED;
}
