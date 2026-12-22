/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * httpsprobe: runs online/https.c (BearSSL) on a PC over tcp_pc.c, the Winsock copy of the Wii's
 * non-blocking TCP API, polled once a "frame" (16 ms) as the game would. A test of the TLS client and
 * its certificate checks against Brawl Online's real front end, with no credentials:
 *
 *   httpsprobe [host]        (default brawlonline.net)
 *
 * Cases: GET /; POST /v1/ranked/report-game with a body that is not a report and no uid/playKey
 * (expect a 4xx); the same chain checked for other host names; tampered and missing trust anchors;
 * the clock rule; the smallest record buffer the server accepts; session resumption. Prints one line
 * per case and exits 1 if any case did not end as expected. Also reports the largest record seen,
 * the time of the longest single poll (the elliptic-curve steps), and the stack the client used.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../https.h"
#include "httpsprobe_vec.h"

static double now_ms(void)
{
	static LARGE_INTEGER f;
	LARGE_INTEGER c;
	if (!f.QuadPart)
		QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&c);
	return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* An X.509 engine that checks the real chain against another host name (the engine's own name is
 * also its SNI, so the server's certificate stays brawlonline.net's). */
typedef struct {
	const br_x509_class *vtable;
	br_x509_minimal_context *inner;
	const char *name;
} NameSwap;
#define INNER(ctx) (&((NameSwap *)(void *)(ctx))->inner->vtable)
static void ns_start_chain(const br_x509_class **c, const char *n)
{
	(void)n;
	(*INNER(c))->start_chain(INNER(c), ((NameSwap *)(void *)c)->name);
}
/* The chain as received, kept for --bench. */
static unsigned char chain_der[8][4096];
static size_t chain_len[8];
static int chain_n;
static void ns_start_cert(const br_x509_class **c, uint32_t l)
{
	if (chain_n < 8)
		chain_len[chain_n++] = 0;
	(*INNER(c))->start_cert(INNER(c), l);
}
static void ns_append(const br_x509_class **c, const unsigned char *b, size_t l)
{
	int i = chain_n - 1;
	if (i >= 0 && i < 8 && chain_len[i] + l <= sizeof(chain_der[i]))
		memcpy(chain_der[i] + chain_len[i], b, l), chain_len[i] += l;
	(*INNER(c))->append(INNER(c), b, l);
}
static void ns_end_cert(const br_x509_class **c) { (*INNER(c))->end_cert(INNER(c)); }
static unsigned ns_end_chain(const br_x509_class **c) { return (*INNER(c))->end_chain(INNER(c)); }
static const br_x509_pkey *ns_get_pkey(const br_x509_class *const *c, unsigned *u)
{
	return (*INNER(c))->get_pkey((const br_x509_class *const *)INNER(c), u);
}
static const br_x509_class ns_vtable = {sizeof(NameSwap), ns_start_chain, ns_start_cert, ns_append,
                                        ns_end_cert, ns_end_chain, ns_get_pkey};

typedef struct {
	const char *name;
	const char *method, *path, *body;
	const char *check_name;   /* host name the chain is checked against, NULL: the real one */
	int tamper;               /* 1: Root YE's key altered, 4: Root YE's and ISRG Root X2's, 2: every
	                           * anchor's, 3: no anchors */
	int64_t clock_offset;     /* seconds added to the PC's clock for `now` */
	int64_t floor_offset;     /* seconds added to the PC's clock for `floor` */
	size_t iobuf;             /* 0: the whole buffer */
	int resume;               /* 1: resume the previous case's session */
	int expect_err;           /* 0: expect an HTTP answer (expect_lo..hi) */
	int expect_lo, expect_hi;
	int drain;                /* read the whole body (record sizes of a large response) */
	int gcm_only;             /* offer AES-128-GCM only (the fallback suite) */
} Case;

static PpwHttps h; /* about 25 KB: static, as the Wii's caller would allocate it, not on the stack */
static br_ssl_session_parameters saved;
static int have_saved;
static uint32_t ip;
static const char *host;

typedef struct {
	int rc, err, status, max_rec, max_app_rec, peer_mfl, polls, resumed, suite, version;
	double total_ms, longest_poll_ms, handshake_ms, cpu_ms;
} Result;

/* The anchor's DN contains this text. */
static int memmem_dn(const br_x509_trust_anchor *ta, const char *s)
{
	size_t i, n = strlen(s);
	for (i = 0; i + n <= ta->dn.len; ++i)
		if (!memcmp(ta->dn.data + i, s, n))
			return 1;
	return 0;
}

static Result run(const Case *c)
{
	Result r;
	unsigned char seed[48];
	time_t t = time(NULL);
	NameSwap ns;
	br_x509_trust_anchor ta[16];
	unsigned char q[16][133];
	double t0, hs_done = 0;
	memset(&r, 0, sizeof(r));
	BCryptGenRandom(NULL, seed, sizeof(seed), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	t0 = now_ms();
	if (ppw_https_start(&h, -1, ip, 443, 1, host, c->method, c->path, c->body,
	                    c->body ? (uint32_t)strlen(c->body) : 0, seed, sizeof(seed),
	                    (uint32_t)(t + c->clock_offset), (uint32_t)(t + c->floor_offset)) < 0) {
		r.rc = -1;
		r.err = h.err;
		return r;
	}
	if (c->tamper) {
		size_t i, n = h.xc.trust_anchors_num;
		memcpy(ta, h.xc.trust_anchors, n * sizeof(ta[0]));
		for (i = 0; i < n; ++i) {
			memcpy(q[i], ta[i].pkey.key.ec.q, ta[i].pkey.key.ec.qlen);
			ta[i].pkey.key.ec.q = q[i];
			if (c->tamper == 2 || ((c->tamper == 1 || c->tamper == 4) && memmem_dn(&ta[i], "Root YE")) ||
			    (c->tamper == 4 && memmem_dn(&ta[i], "ISRG Root X2")))
				q[i][40] ^= 1;
		}
		h.xc.trust_anchors = ta;
		h.xc.trust_anchors_num = c->tamper == 3 ? 0 : n;
	}
	h.drain = c->drain;
	if (c->check_name) {
		chain_n = 0;
		ns.vtable = &ns_vtable;
		ns.inner = &h.xc;
		ns.name = c->check_name;
		br_ssl_engine_set_x509(&h.sc.eng, &ns.vtable);
	}
	if (c->gcm_only) {
		static const uint16_t gcm[] = {BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256};
		br_ssl_engine_set_suites(&h.sc.eng, gcm, 1);
	}
	if (c->iobuf || c->gcm_only || (c->resume && have_saved)) {
		if (c->iobuf)
			br_ssl_engine_set_buffer(&h.sc.eng, h.iobuf, c->iobuf, 0);
		if (c->resume && have_saved)
			br_ssl_engine_set_session_parameters(&h.sc.eng, &saved);
		br_ssl_client_reset(&h.sc, host, c->resume && have_saved);
	}
	for (;;) {
		double p0 = now_ms(), d;
		int rc = ppw_https_poll(&h);
		d = now_ms() - p0;
		++r.polls;
		r.cpu_ms += d;
		if (d > r.longest_poll_ms)
			r.longest_poll_ms = d;
		if (!hs_done && (br_ssl_engine_current_state(&h.sc.eng) & BR_SSL_SENDAPP))
			hs_done = now_ms();
		if (rc) {
			r.rc = rc;
			break;
		}
		if (now_ms() - t0 > 20000) {
			ppw_https_close(&h);
			r.rc = -9;
			break;
		}
		Sleep(16);
	}
	r.total_ms = now_ms() - t0;
	r.handshake_ms = hs_done ? hs_done - t0 : 0;
	r.err = h.err;
	r.status = h.status;
	r.max_rec = h.max_rec;
	r.max_app_rec = h.max_app_rec;
	r.peer_mfl = h.sc.eng.peer_log_max_frag_len;
	if (r.rc == 1) {
		br_ssl_session_parameters sp;
		br_ssl_engine_get_session_parameters(&h.sc.eng, &sp);
		r.resumed = have_saved && c->resume && sp.session_id_len == saved.session_id_len &&
		            sp.session_id_len && !memcmp(sp.session_id, saved.session_id, sp.session_id_len);
		r.suite = sp.cipher_suite;
		r.version = sp.version;
		saved = sp;
		have_saved = 1;
	}
	return r;
}

/* Stack use: the region below a painted frame that the client wrote. */
#define PAINT (256 * 1024)
static __declspec(noinline) void paint(void)
{
	volatile unsigned char b[PAINT];
	size_t i;
	for (i = 0; i < PAINT; ++i)
		b[i] = 0xA5;
}
static __declspec(noinline) size_t painted_used(void)
{
	volatile unsigned char b[PAINT];
	size_t i;
	for (i = 0; i < PAINT && b[i] == 0xA5; ++i)
		;
	return PAINT - i;
}

static const char *err_name(int e)
{
	switch (e) {
	case 0: return "ok";
	case -1: return "tcp";
	case -2: return "closed early";
	case -3: return "setup";
	case BR_ERR_TOO_LARGE: return "BR_ERR_TOO_LARGE";
	case BR_ERR_BAD_FRAGLEN: return "BR_ERR_BAD_FRAGLEN";
	case BR_ERR_X509_EXPIRED: return "BR_ERR_X509_EXPIRED";
	case BR_ERR_X509_BAD_SERVER_NAME: return "BR_ERR_X509_BAD_SERVER_NAME";
	case BR_ERR_X509_NOT_TRUSTED: return "BR_ERR_X509_NOT_TRUSTED";
	default: return "?";
	}
}


/* CPU time of each elliptic-curve step the handshake makes, and of the chain check alone. */
static void bench(void)
{
	const br_ec_impl *ec = &br_ec_prime_i31;
	br_ec_public_key pk256 = {BR_EC_secp256r1, (unsigned char *)V_P256_Q, sizeof(V_P256_Q)};
	br_ec_public_key pk384 = {BR_EC_secp384r1, (unsigned char *)V_P384_Q, sizeof(V_P384_Q)};
	unsigned char k[32], pt[65], pt2[65];
	const int N = 200;
	double t;
	int i, ok = 1;
	BCryptGenRandom(NULL, k, sizeof(k), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	k[0] &= 0x7F;
	t = now_ms();
	for (i = 0; i < N; ++i)
		ok &= ec->mulgen(pt, k, sizeof(k), BR_EC_secp256r1) == 65;
	printf("bench P-256 key pair (mulgen):         %7.3f ms\n", (now_ms() - t) / N);
	t = now_ms();
	for (i = 0; i < N; ++i) {
		memcpy(pt2, pt, 65);
		ok &= ec->mul(pt2, 65, k, sizeof(k), BR_EC_secp256r1);
	}
	printf("bench P-256 shared secret (mul):       %7.3f ms\n", (now_ms() - t) / N);
	t = now_ms();
	for (i = 0; i < N; ++i)
		ok &= br_ecdsa_i31_vrfy_asn1(ec, V_P256_H, sizeof(V_P256_H), &pk256, V_P256_SIG, sizeof(V_P256_SIG));
	printf("bench ECDSA P-256 verify:              %7.3f ms\n", (now_ms() - t) / N);
	t = now_ms();
	for (i = 0; i < N; ++i)
		ok &= br_ecdsa_i31_vrfy_asn1(ec, V_P384_H, sizeof(V_P384_H), &pk384, V_P384_SIG, sizeof(V_P384_SIG));
	printf("bench ECDSA P-384 verify:              %7.3f ms\n", (now_ms() - t) / N);
	if (chain_n) {
		const br_x509_class **x = &h.xc.vtable;
		unsigned err = 0;
		int j;
		t = now_ms();
		for (i = 0; i < N; ++i) {
			(*x)->start_chain(x, host);
			for (j = 0; j < chain_n; ++j) {
				(*x)->start_cert(x, (uint32_t)chain_len[j]);
				(*x)->append(x, chain_der[j], chain_len[j]);
				(*x)->end_cert(x);
			}
			err |= (*x)->end_chain(x);
		}
		printf("bench chain check, %d certs as sent:    %7.3f ms (err %u)\n", chain_n, (now_ms() - t) / N, err);
	}
	printf("bench vectors %s\n", ok ? "verified" : "FAILED");
}

int main(int argc, char **argv)
{
	static const char invalid[] = "{\"probe\":\"peakplus tls test, not a report\"}";
	const int64_t DAY = 86400;
	struct addrinfo hints, *ai;
	WSADATA w;
	int i, bad = 0;
	size_t worst_stack = 0;
	char ipstr[32];
	Case cases[] = {
		{"GET /", "GET", "/", NULL, "brawlonline.net", 0, 0, -DAY, 0, 0, 0, 200, 399},
		{"POST report-game (invalid body, no credentials)", "POST", "/v1/ranked/report-game", invalid, NULL, 0, 0, -DAY, 0, 0, 0, 400, 499},
		{"resume the previous session", "GET", "/", NULL, NULL, 0, 0, -DAY, 0, 1, 0, 200, 399},
		{"name x.brawlonline.net (wildcard)", "GET", "/", NULL, "x.brawlonline.net", 0, 0, -DAY, 0, 0, 0, 200, 399},
		{"name wrong.example", "GET", "/", NULL, "wrong.example", 0, 0, -DAY, 0, 0, BR_ERR_X509_BAD_SERVER_NAME},
		{"name a.b.brawlonline.net", "GET", "/", NULL, "a.b.brawlonline.net", 0, 0, -DAY, 0, 0, BR_ERR_X509_BAD_SERVER_NAME},
		{"name brawlonline.net.evil", "GET", "/", NULL, "brawlonline.net.evil", 0, 0, -DAY, 0, 0, BR_ERR_X509_BAD_SERVER_NAME},
		{"Root YE's key tampered (X2 still trusted)", "GET", "/", NULL, NULL, 1, 0, -DAY, 0, 0, 0, 200, 399},
		{"Root YE's and ISRG Root X2's keys tampered", "GET", "/", NULL, NULL, 4, 0, -DAY, 0, 0, BR_ERR_X509_NOT_TRUSTED},
		{"every anchor's key tampered", "GET", "/", NULL, NULL, 2, 0, -DAY, 0, 0, BR_ERR_X509_NOT_TRUSTED},
		{"no anchors", "GET", "/", NULL, NULL, 3, 0, -DAY, 0, 0, BR_ERR_X509_NOT_TRUSTED},
		{"clock +4 years", "GET", "/", NULL, NULL, 0, 4 * 365 * DAY, -DAY, 0, 0, BR_ERR_X509_EXPIRED},
		{"clock at 2000-01-01, floor yesterday", "GET", "/", NULL, NULL, 0, 946684800 - (int64_t)time(NULL), -DAY, 0, 0, 0, 200, 399},
		{"clock 60 days back (before notBefore)", "GET", "/", NULL, NULL, 0, -60 * DAY, -365 * DAY, 0, 0, 0, 200, 399},
		{"floor +4 years (clock now)", "GET", "/", NULL, NULL, 0, 0, 4 * 365 * DAY, 0, 0, BR_ERR_X509_EXPIRED},
		{"record buffer 8,517 (8 KB + 325)", "GET", "/", NULL, NULL, 0, 0, -DAY, 8192 + 325, 0, 0, 200, 399},
		{"record buffer 4,421 (4 KB + 325)", "GET", "/", NULL, NULL, 0, 0, -DAY, 4096 + 325, 0, 0, 200, 399},
		{"record buffer 2,373 (2 KB + 325)", "GET", "/", NULL, NULL, 0, 0, -DAY, 2048 + 325, 0, 0, 200, 399},
		{"POST report-game, buffer 4,421", "POST", "/v1/ranked/report-game", invalid, NULL, 0, 0, -DAY, 4096 + 325, 0, 0, 400, 499},
		{"GET / whole 29 KB body, full buffer", "GET", "/", NULL, NULL, 0, 0, -DAY, 0, 0, 0, 200, 399, 1},
		{"GET / whole body, buffer 8,517", "GET", "/", NULL, NULL, 0, 0, -DAY, 8192 + 325, 0, 0, 200, 399, 1},
		{"GET / whole body, buffer 4,421", "GET", "/", NULL, NULL, 0, 0, -DAY, 4096 + 325, 0, 0, 200, 399, 1},
		{"GET / whole body, buffer 2,373", "GET", "/", NULL, NULL, 0, 0, -DAY, 2048 + 325, 0, 0, 200, 399, 1},
		{"GET / with AES-128-GCM only", "GET", "/", NULL, NULL, 0, 0, -DAY, 0, 0, 0, 200, 399, 0, 1},
		{"GET /v1/ranked/result (no query)", "GET", "/v1/ranked/result", NULL, NULL, 0, 0, -DAY, 4096 + 325, 0, 0, 400, 499},
	};
	host = argc > 1 ? argv[1] : "brawlonline.net";
	WSAStartup(MAKEWORD(2, 2), &w);
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, "443", &hints, &ai)) {
		printf("cannot resolve %s\n", host);
		return 1;
	}
	ip = ((struct sockaddr_in *)ai->ai_addr)->sin_addr.s_addr;
	inet_ntop(AF_INET, &((struct sockaddr_in *)ai->ai_addr)->sin_addr, ipstr, sizeof(ipstr));
	printf("%s = %s; PpwHttps %u bytes (record buffer %u), br_ssl_client_context %u, br_x509_minimal_context %u\n",
	       host, ipstr, (unsigned)sizeof(PpwHttps), (unsigned)PPW_HTTPS_IOBUF,
	       (unsigned)sizeof(br_ssl_client_context), (unsigned)sizeof(br_x509_minimal_context));

	for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); ++i) {
		const Case *c = &cases[i];
		Result r;
		size_t used;
		int ok;
		paint();
		r = run(c);
		used = painted_used();
		if (used > worst_stack)
			worst_stack = used;
		ok = c->expect_err ? (r.rc == -1 && r.err == c->expect_err)
		                   : (r.rc == 1 && r.status >= c->expect_lo && r.status <= c->expect_hi);
		bad += !ok;
		printf("%-4s %-44s rc %2d err %2d %-27s HTTP %3d  rec %5d app %5d mfl %d  hs %5.0f ms  total %5.0f ms  cpu %5.1f ms  longest poll %4.1f ms  polls %3d  stack %5u%s\n",
		       ok ? "ok" : "FAIL", c->name, r.rc, r.err, err_name(r.err), r.status, r.max_rec,
		       r.max_app_rec, r.peer_mfl, r.handshake_ms, r.total_ms, r.cpu_ms, r.longest_poll_ms,
		       r.polls, (unsigned)used,
		       c->resume ? (r.resumed ? "  (resumed)" : "  (full handshake)") : "");
		if (r.rc == 1 && (i == 0 || i == 1 || c->gcm_only)) {
			char line[160];
			const char *e = strstr(h.resp, "\r\n\r\n");
			size_t n = strcspn(h.resp, "\r\n");
			memcpy(line, h.resp, n < sizeof(line) - 1 ? n : sizeof(line) - 1);
			line[n < sizeof(line) - 1 ? n : sizeof(line) - 1] = 0;
			printf("     version 0x%04X suite 0x%04X %s | %s | body: %.120s\n", r.version, r.suite,
			       r.suite == 0xCCA9 ? "ECDHE-ECDSA-CHACHA20-POLY1305" :
			       r.suite == 0xC02B ? "ECDHE-ECDSA-AES128-GCM-SHA256" : "?", line, e ? e + 4 : "");
		}
	}
	bench();
	printf("deepest stack: %u bytes (x64 MSVC /O2; see the Wii's -fstack-usage for PowerPC)\n",
	       (unsigned)worst_stack);
	printf("%s\n", bad ? "SOME CASES FAILED" : "all cases as expected");
	return bad ? 1 : 0;
}
