/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ranked_report.c: see ranked_report.h. RK is upstream core/src/Online/Ranked.cpp, ARK
 * server/crates/accounts/src/ranked.rs (upstream/brawlonline.net at 9e3d7a6).
 *
 * Two threads. The game thread runs RK's entry points: it builds each request (body and path, the
 * credentials in it) and queues it. The worker (rr_work) sends the queue's front, strictly in order,
 * and alone touches the connection. The queue, the log lines and the rank state are shared under
 * ppw_lock, held only to copy; never across a request.
 */
#include <string.h>
#include "ranked_report.h"
#include "https.h"
#include "json.h"
#include "ppw_net.h"

#define RR_JOBS 6
#define RR_TEXT 768          /* a body (report-game's is about 560 bytes) or the result's path */
#define RR_LOGS 8
#define RR_LINE 160
#define REPORT_ATTEMPTS 5    /* RK REPORT_ATTEMPTS */
#define RESULT_POLLS 150     /* RK RESULT_POLLS, every RESULT_POLL_MS */
#define RESULT_POLL_MS 2000
#define REQUEST_MS 10000     /* RK's HTTP_TIMEOUT is 5 s; a Wii's handshake at low priority needs more */
#define RESOLVE_MS 5000
#define FLOOR_UNIX 1797897600u /* 2026-12-22: certificates that expired before it are refused (https.h) */
#define ENGINE_VERSION "0.1.0"

enum { J_GAME, J_LEAVE, J_RESULT };
enum { DONE, RETRY, FAIL };

typedef struct {
	uint8_t kind, armed;
	uint16_t attempts;
	uint32_t not_before, len;
	char what[120];
	char match[96];
	char text[RR_TEXT];
} Job;

typedef struct {
	char t[RR_LINE];
	uint32_t n;
} Line;

static struct {
	int on, worker;
	RrUrl url;
	volatile uint32_t ip;
	uint32_t resolve_at;
	char uid[64], key[96];
	/* RK's set (the game thread's) */
	int active, set_over, peer_gone, left_reported, stage_select, local_port;
	char match[96], uids[2][40], left_before_session[96];
	/* shared, under ppw_lock */
	Job q[RR_JOBS];
	uint32_t head, count, sent, failed;
	char logs[RR_LOGS][RR_LINE];
	uint32_t log_head, log_count;
	int result_pending, has_rating, has_change;
	uint32_t rating, sets, change; /* floats' bits */
	char change_dropped[96];
} r;

/* the worker's */
static PpwHttps h;
static Job cur;
static int running;
static uint32_t started_at;

#ifdef RR_TEST_ANCHORS
const br_x509_trust_anchor *rr_test_ta;
size_t rr_test_ta_n;
#endif

/* ---- text (no sprintf: the worker thread logs too) */

static void ls(Line *l, const char *s)
{
	while (s && *s && l->n + 1 < sizeof(l->t))
		l->t[l->n++] = *s++;
	l->t[l->n] = 0;
}

static void lu(Line *l, uint32_t v)
{
	char d[11];
	int k = 10;
	d[10] = 0;
	do
		d[--k] = (char)('0' + v % 10);
	while (v /= 10);
	ls(l, d + k);
}

static void copy(char *dst, uint32_t cap, const char *src)
{
	uint32_t i = 0;
	for (; src && src[i] && i + 1 < cap; ++i)
		dst[i] = src[i];
	dst[i] = 0;
}

/* Under ppw_lock. */
static void push_log(const char *t)
{
	copy(r.logs[(r.log_head + r.log_count) % RR_LOGS], RR_LINE, t);
	if (r.log_count < RR_LOGS)
		++r.log_count;
	else
		r.log_head = (r.log_head + 1) % RR_LOGS;
}

static void say(const Line *l)
{
	ppw_lock();
	push_log(l->t);
	ppw_unlock();
}

/* A float's bits as a JSON number, to 6 decimals (RK writes picojson's %.17g of the double; the
 * server keeps players[] for review only). Not finite: 0, as RK. */
static void jo_float(JsonOut *o, uint32_t bits)
{
	uint32_t e = bits >> 23 & 0xFF, m = bits & 0x7FFFFF, ip, frac = 0, s = 0, d[7], i;
	int k, last = -1;
	Line l = {{0}, 0};
	if (e == 0xFF) {
		jo_raw(o, "0");
		return;
	}
	if (bits >> 31 && (e || m))
		ls(&l, "-");
	if (e)
		m |= 0x800000;
	else
		e = 1;
	if (e >= 150) {
		ip = e - 150 > 8 ? 0xFFFFFFFFu : m << (e - 150);
	} else {
		s = 150 - e;
		if (s > 27) {
			m = s - 27 >= 32 ? 0 : m >> (s - 27);
			s = 27;
		}
		ip = m >> s;
		frac = m & ((1u << s) - 1);
	}
	for (i = 0; i < 7; ++i) {
		frac *= 10;
		d[i] = frac >> s;
		frac &= (1u << s) - 1;
	}
	if (d[6] >= 5) {
		for (k = 5; k >= 0 && ++d[k] == 10; --k)
			d[k] = 0;
		if (k < 0)
			++ip;
	}
	lu(&l, ip);
	for (k = 0; k < 6; ++k)
		if (d[k])
			last = k;
	if (last >= 0) {
		ls(&l, ".");
		for (k = 0; k <= last; ++k) {
			char c[2] = {(char)('0' + d[k]), 0};
			ls(&l, c);
		}
	}
	jo_raw(o, l.t);
}

/* A JSON number to a float's bits, to 1/4096 (PPOnline rounds the rating and its change to whole
 * points), clamped below 2^19 (RK clamps to 1e6). 0 when it is a number. */
static int num_bits(JsonSpan v, uint32_t *out)
{
	const char *p = v.p, *end = v.p + v.n;
	uint32_t ip = 0, frac = 0, scale = 1000000, q, m;
	int neg = 0, hb;
	if (p < end && *p == '-')
		neg = 1, ++p;
	if (p == end || *p < '0' || *p > '9')
		return -1;
	for (; p < end && *p >= '0' && *p <= '9'; ++p)
		if (ip < (1u << 19))
			ip = ip * 10 + (uint32_t)(*p - '0');
	if (p < end && *p == '.')
		for (++p; p < end && *p >= '0' && *p <= '9'; ++p)
			if (scale > 1)
				frac += (uint32_t)(*p - '0') * (scale /= 10);
	if (p < end && (*p == 'e' || *p == 'E')) {
		if (p + 1 < end && p[1] == '-')
			ip = frac = 0; /* (a tiny number) */
		else
			ip = 1u << 19;
	}
	if (ip >= 1u << 19)
		ip = (1u << 19) - 1;
	q = ip << 12 | (frac << 12) / 1000000;
	if (!q) {
		*out = 0;
		return 0;
	}
	for (hb = 31; !(q >> hb); --hb)
		;
	m = hb > 23 ? q >> (hb - 23) : q << (23 - hb);
	*out = (neg ? 0x80000000u : 0) | (uint32_t)(hb - 12 + 127) << 23 | (m & 0x7FFFFF);
	return 0;
}

static void escape(char *out, uint32_t cap, const char *s)
{
	uint32_t n = 0;
	for (; *s && n + 4 < cap; ++s) {
		const unsigned char c = (unsigned char)*s;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
		    c == '~') {
			out[n++] = (char)c;
		} else {
			out[n++] = '%';
			out[n++] = "0123456789ABCDEF"[c >> 4];
			out[n++] = "0123456789ABCDEF"[c & 15];
		}
	}
	out[n] = 0;
}

/* ---- the queue (game thread) */

static void enqueue(int kind, const char *what, const char *match, const JsonOut *body)
{
	Line l = {{0}, 0};
	Job *j;
	if (body->overflow) {
		ls(&l, "Ranked: ");
		ls(&l, what);
		ls(&l, ": the request does not fit, not sent");
		say(&l);
		return;
	}
	ppw_lock();
	if (r.count == RR_JOBS) {
		ls(&l, "Ranked: the report queue is full: ");
		ls(&l, what);
		ls(&l, " dropped");
		push_log(l.t);
		++r.failed;
		ppw_unlock();
		return;
	}
	j = &r.q[(r.head + r.count) % RR_JOBS];
	memset(j, 0, sizeof(*j) - sizeof(j->text));
	j->kind = (uint8_t)kind;
	copy(j->what, sizeof(j->what), what);
	copy(j->match, sizeof(j->match), match);
	memcpy(j->text, body->buf, body->len);
	j->text[body->len] = 0;
	j->len = body->len;
	++r.count;
	if (kind != J_RESULT)
		++r.sent;
	else
		r.result_pending = 1;
	ppw_unlock();
}

/* Post's credentials and engine (RK AddCredentials, Post), then the object's end. */
static void close_body(JsonOut *o)
{
	jo_key(o, "engine", 0);
	jo_str(o, "wii");
	jo_key(o, "engineVersion", 0);
	jo_str(o, ENGINE_VERSION);
}

/* RK EnqueueLeave. early: -1 none, else 0/1. Keys in picojson's order (sorted), as RK's bodies. */
static void enqueue_leave(const char *match, const char *kind, int before_stage_select, int early, const char *cause)
{
	static char buf[RR_TEXT];
	JsonOut o;
	Line w = {{0}, 0};
	jo_init(&o, buf, sizeof(buf) - 1);
	jo_raw(&o, "{");
	if (before_stage_select) {
		jo_key(&o, "beforeStageSelect", 1);
		jo_raw(&o, "true");
	}
	if (cause) {
		jo_key(&o, "cause", !before_stage_select);
		jo_str(&o, cause);
	}
	if (early >= 0) {
		jo_key(&o, "early", !before_stage_select && !cause);
		jo_raw(&o, early ? "true" : "false");
	}
	jo_key(&o, "engine", !before_stage_select && !cause && early < 0);
	jo_str(&o, "wii");
	jo_key(&o, "engineVersion", 0);
	jo_str(&o, ENGINE_VERSION);
	jo_key(&o, "kind", 0);
	jo_str(&o, kind);
	jo_key(&o, "matchId", 0);
	jo_str(&o, match);
	jo_key(&o, "playKey", 0);
	jo_str(&o, r.key);
	jo_key(&o, "uid", 0);
	jo_str(&o, r.uid);
	jo_raw(&o, "}");
	ls(&w, "leave '");
	ls(&w, kind);
	ls(&w, "' of ");
	ls(&w, match);
	if (before_stage_select)
		ls(&w, " (before the stage select)");
	enqueue(J_LEAVE, w.t, match, &o);
}

/* RK EnqueueResult */
static void enqueue_result(void)
{
	static char buf[RR_TEXT];
	char m[3 * 96], u[3 * 64];
	JsonOut o;
	Line w = {{0}, 0};
	escape(m, sizeof(m), r.match);
	escape(u, sizeof(u), r.uid);
	jo_init(&o, buf, sizeof(buf) - 1);
	jo_raw(&o, "/v1/ranked/result?matchId=");
	jo_raw(&o, m);
	jo_raw(&o, "&uid=");
	jo_raw(&o, u);
	ls(&w, "result of ");
	ls(&w, r.match);
	enqueue(J_RESULT, w.t, r.match, &o);
}

/* RK LeaveUnfinishedSet. `leave_free`: rs_leave_is_free as it left. */
static int leave_unfinished(const char *how, int leave_free)
{
	Line l = {{0}, 0};
	if (!r.active || r.set_over || r.peer_gone || r.left_reported)
		return 0;
	r.left_reported = 1;
	ls(&l, "Ranked: leaving set ");
	ls(&l, r.match);
	ls(&l, " before it is over (");
	ls(&l, how);
	ls(&l, r.stage_select ? ")" :
	       leave_free     ? ", before the stage select)" :
				", before the stage select but with the opponent's name shown)");
	say(&l);
	enqueue_leave(r.match, "left", !r.stage_select && leave_free, -1, 0);
	return 1;
}

/* ---- RK's entry points */

int rr_url(const char *t, RrUrl *out)
{
	uint32_t n = 0, port = 0, digits = 0;
	memset(out, 0, sizeof(*out));
	if (!memcmp(t, "https://", 8)) {
		out->tls = 1;
		t += 8;
	} else if (!memcmp(t, "http://", 7)) {
		t += 7;
	} else {
		return -1;
	}
	for (; (*t >= 'a' && *t <= 'z') || (*t >= 'A' && *t <= 'Z') || (*t >= '0' && *t <= '9') || *t == '.' || *t == '-'; ++t) {
		if (n + 1 >= sizeof(out->host))
			return -1;
		out->host[n++] = *t;
	}
	if (!n)
		return -1;
	if (*t == ':')
		for (++t; *t >= '0' && *t <= '9'; ++t)
			if (++digits > 5 || (port = port * 10 + (uint32_t)(*t - '0')) > 65535)
				return -1;
	if ((digits && !port) || (t[-1] == ':' && !digits))
		return -1;
	if (*t == '/')
		++t;
	if (*t)
		return -1;
	out->port = (uint16_t)(port ? port : out->tls ? 443 : 80);
	return 0;
}

void rr_start(const RrUrl *url, const char *uid, const char *play_key)
{
	if (r.on)
		return;
	r.url = *url;
	copy(r.uid, sizeof(r.uid), uid);
	copy(r.key, sizeof(r.key), play_key);
	r.on = 1;
}

void rr_set_start(const char *match_id, const char *uid0, const char *uid1, int local_port)
{
	Line l = {{0}, 0};
	if (!r.on)
		return;
	if (r.active && !r.set_over) {
		ls(&l, "Ranked: set ");
		ls(&l, r.match);
		ls(&l, " replaced before it ended");
		say(&l);
		l.n = 0;
	}
	r.active = 1;
	copy(r.match, sizeof(r.match), match_id);
	copy(r.uids[0], sizeof(r.uids[0]), uid0);
	copy(r.uids[1], sizeof(r.uids[1]), uid1);
	r.local_port = local_port;
	r.set_over = r.peer_gone = r.left_reported = r.stage_select = 0;
	ls(&l, "Ranked: reporting set ");
	ls(&l, match_id);
	ls(&l, r.url.tls ? " over HTTPS to " : " over HTTP to ");
	ls(&l, r.url.host);
	ls(&l, ":");
	lu(&l, r.url.port);
	say(&l);
}

void rr_set_start_failed(void) { r.active = 0; }

void rr_game(const BoGameResult *g, uint32_t set_game, int set_over)
{
	static char buf[RR_TEXT];
	JsonOut o;
	Line w = {{0}, 0};
	int i;
	if (!r.active || r.set_over)
		return;
	/* RK OnGameResult's body, keys sorted (picojson's object is a std::map) */
	jo_init(&o, buf, sizeof(buf) - 1);
	jo_raw(&o, "{");
	jo_key(&o, "durationFrames", 1);
	jo_u32(&o, g->frames);
	close_body(&o);
	jo_key(&o, "gameIndex", 0);
	jo_u32(&o, set_game);
	jo_key(&o, "matchId", 0);
	jo_str(&o, r.match);
	jo_key(&o, "playKey", 0);
	jo_str(&o, r.key);
	jo_key(&o, "players", 0);
	jo_raw(&o, "[");
	for (i = 0; i < 2; ++i) {
		if (!r.uids[i][0])
			continue;
		if (o.len > 0 && o.buf[o.len - 1] == '}')
			jo_raw(&o, ",");
		jo_raw(&o, "{");
		jo_key(&o, "characterId", 1);
		jo_u32(&o, g->char_kind[i]);
		jo_key(&o, "damage", 0);
		jo_float(&o, g->damage[i]);
		jo_key(&o, "stocksRemaining", 0);
		jo_u32(&o, g->stocks[i] > 0 ? (uint32_t)g->stocks[i] : 0);
		jo_key(&o, "uid", 0);
		jo_str(&o, r.uids[i]);
		jo_raw(&o, "}");
	}
	jo_raw(&o, "]");
	if (g->stage != BO_NO_STAGE) {
		jo_key(&o, "stageId", 0);
		jo_u32(&o, g->stage);
	}
	jo_key(&o, "uid", 0);
	jo_str(&o, r.uid);
	jo_key(&o, "winner", 0);
	if (g->winner < 2 && r.uids[g->winner][0])
		jo_str(&o, r.uids[g->winner]);
	else
		jo_raw(&o, "null");
	jo_raw(&o, "}");
	ls(&w, "game ");
	lu(&w, set_game);
	ls(&w, " of ");
	ls(&w, r.match);
	enqueue(J_GAME, w.t, r.match, &o);
	if (set_over) {
		r.set_over = 1;
		enqueue_result();
	}
}

void rr_desync_cancelled(void)
{
	if (!r.active || r.set_over)
		return;
	r.set_over = 1;
	enqueue_leave(r.match, "desync", 0, -1, 0);
	enqueue_result();
}

void rr_peer_gone(int early)
{
	Line l = {{0}, 0};
	if (!r.active || r.set_over || r.peer_gone || r.left_reported)
		return;
	r.peer_gone = 1;
	ls(&l, "Ranked: the opponent left set ");
	ls(&l, r.match);
	ls(&l, early ? " (in its first seconds)" : "");
	say(&l);
	enqueue_leave(r.match, "opponent_left", 0, early != 0, 0);
	enqueue_result();
}

void rr_quality_abort(int cause, int early)
{
	static const char *const names[] = {"link", "self", "peer"};
	Line l = {{0}, 0};
	if (!r.active || r.set_over || r.peer_gone || r.left_reported)
		return;
	r.peer_gone = 1;
	ls(&l, "Ranked: set ");
	ls(&l, r.match);
	ls(&l, " aborted for its match quality, reported with cause ");
	ls(&l, names[cause % 3]);
	ls(&l, early ? ", early" : "");
	say(&l);
	enqueue_leave(r.match, "match_quality", 0, early != 0, names[cause % 3]);
	enqueue_result();
}

void rr_ping_declined(void)
{
	if (!r.active || r.set_over || r.peer_gone || r.left_reported)
		return;
	r.peer_gone = 1;
	enqueue_leave(r.match, "ping_declined", 0, -1, 0);
	enqueue_result();
}

void rr_stage_select(void)
{
	Line l = {{0}, 0};
	if (!r.active || r.stage_select)
		return;
	r.stage_select = 1;
	ls(&l, "Ranked: set ");
	ls(&l, r.match);
	ls(&l, " reached the stage select");
	say(&l);
}

void rr_cleanup(const char *found, int leave_free)
{
	Line l = {{0}, 0};
	if (!r.on)
		return;
	if (r.active) {
		if (leave_unfinished("left the connection", leave_free))
			enqueue_result();
		r.active = 0;
		return;
	}
	/* RK OnCleanup: a Ranked match mm made whose session never started here (the search cancelled as
	 * it was made, the connection failed): left before the stage select, which the server does not
	 * rate; without it the opponent's "opponent left" counts as this player's abandon */
	if (!found || !found[0] || !strcmp(found, r.left_before_session))
		return;
	copy(r.left_before_session, sizeof(r.left_before_session), found);
	ls(&l, "Ranked: leaving set ");
	ls(&l, found);
	ls(&l, " before its session started");
	say(&l);
	enqueue_leave(found, "left", 1, -1, 0);
}

void rr_search(void)
{
	/* the accounts server's address, here where the search resolves mm's (a name asks IOS's DNS and
	 * blocks while it answers; rr_frame tries again if this failed) */
	uint32_t ip = 0;
	if (r.on && !r.ip && ppw_resolve(r.url.host, &ip) == 0)
		r.ip = ip;
	ppw_lock();
	r.has_change = 0;
	if (r.result_pending)
		copy(r.change_dropped, sizeof(r.change_dropped), r.match);
	ppw_unlock();
}

void rr_rank(uint8_t out[16])
{
	int k;
	memset(out, 0, 16);
	ppw_lock();
	if (r.has_rating) {
		out[0] = (uint8_t)(r.result_pending ? 1 : 2);
		out[1] = (uint8_t)r.has_change;
		for (k = 0; k < 4; ++k) {
			out[4 + k] = (uint8_t)(r.rating >> (24 - 8 * k));
			out[8 + k] = (uint8_t)(r.sets >> (24 - 8 * k));
			out[12 + k] = (uint8_t)(r.has_change ? r.change >> (24 - 8 * k) : 0);
		}
	}
	ppw_unlock();
}

int rr_idle(void)
{
	int idle;
	ppw_lock();
	idle = !r.count;
	ppw_unlock();
	return idle;
}

void rr_frame(int in_match, void (*log)(void *ctx, const char *line), void *ctx)
{
	char lines[RR_LOGS][RR_LINE];
	uint32_t n, i, waiting;
	if (!r.on)
		return;
	if (!r.worker) {
		r.worker = ppw_worker_start(rr_work) == 0 ? 1 : -1;
		log(ctx, r.worker > 0 ? "Ranked reports: the worker thread runs"
				      : "Ranked reports: no worker thread; sent from the game's thread");
	}
	ppw_lock();
	waiting = r.count;
	for (n = 0; n < r.log_count; ++n)
		copy(lines[n], RR_LINE, r.logs[(r.log_head + n) % RR_LOGS]);
	r.log_head = r.log_count = 0;
	ppw_unlock();
	for (i = 0; i < n; ++i)
		log(ctx, lines[i]);
	/* the server's address, if rr_search could not get it (a name blocks this thread while IOS's
	 * DNS answers, so never while a match runs) */
	if (!in_match && !r.ip && waiting && (!r.resolve_at || ppw_time_ms() - r.resolve_at >= RESOLVE_MS)) {
		uint32_t ip = 0;
		r.resolve_at = ppw_time_ms() | 1;
		if (ppw_resolve(r.url.host, &ip) == 0)
			r.ip = ip;
		else
			log(ctx, "Ranked reports: the accounts server's name was not found (trying again in 5 s)");
	}
	if (r.worker < 0 && !in_match)
		rr_work(ppw_time_ms());
}

/* ---- the worker */

/* RK Classify: 2xx done; no answer, 429 and 5xx again; another 4xx: the request itself is wrong. */
static int classify(int code)
{
	if (code >= 200 && code < 300)
		return DONE;
	return code == 0 || code == 429 || code >= 500 ? RETRY : FAIL;
}

static JsonSpan body_of(void)
{
	JsonSpan b = {h.resp, 0};
	uint32_t i;
	for (i = 0; i + 4 <= h.resp_len; ++i) {
		if (!memcmp(h.resp + i, "\r\n\r\n", 4)) {
			b.p = h.resp + i + 4;
			b.n = h.resp_len - i - 4;
			break;
		}
	}
	return b;
}

/* The answer to the request in `cur`: DONE, RETRY or FAIL, and its line. */
static int answer(int rc, Line *l)
{
	JsonSpan b = body_of(), v, rt;
	char status[24] = "";
	const int code = rc > 0 ? h.status : 0;
	int out = classify(code);
	ls(l, "Ranked: ");
	ls(l, cur.what);
	if (out != DONE) {
		ls(l, ": ");
		if (code) {
			ls(l, "HTTP ");
			lu(l, (uint32_t)code);
		} else {
			ls(l, "no answer (");
			if (h.err < 0) {
				ls(l, "-");
				lu(l, (uint32_t)-h.err);
			} else {
				lu(l, (uint32_t)h.err);
			}
			ls(l, ")");
		}
		return out;
	}
	if (b.n && json_get(b, "status", &v) == 0)
		json_string(v, status, sizeof(status));
	if (cur.kind != J_RESULT) {
		ls(l, " reported (");
		ls(l, status);
		ls(l, ")");
		return DONE;
	}
	/* RK FetchResult: again while the server has not decided the set */
	if (!b.n || !status[0] || !strcmp(status, "ASSIGNED")) {
		ls(l, ": ");
		ls(l, status[0] ? status : "unreadable");
		return RETRY;
	}
	{
		uint32_t after = 0, change = 0, sets = 0;
		int has_after = 0, has_sets = 0;
		JsonSpan a = {"", 0}, c = {"0", 1};
		if (json_get(b, "rating", &rt) == 0 && !json_is_null(rt)) {
			if (json_get(rt, "after", &a) == 0)
				has_after = num_bits(a, &after) == 0;
			if (json_get(rt, "change", &c) == 0 && num_bits(c, &change) != 0)
				change = 0;
			has_sets = json_get(rt, "setsPlayed", &v) == 0 && json_u32(v, &sets) == 0;
		}
		ppw_lock();
		r.result_pending = 0;
		if (strcmp(cur.match, r.change_dropped)) {
			r.has_change = 1;
			r.change = change;
		}
		if (has_after) {
			r.has_rating = 1;
			r.rating = after;
		}
		if (has_sets)
			r.sets = sets;
		ppw_unlock();
		ls(l, ": ");
		ls(l, status);
		ls(l, ", rating ");
		if (has_after) {
			Line t = {{0}, 0};
			memcpy(t.t, a.p, a.n < 24 ? a.n : 24);
			ls(l, t.t);
			ls(l, " (change ");
			memset(t.t, 0, sizeof(t.t));
			memcpy(t.t, c.p, c.n < 24 ? c.n : 24);
			ls(l, t.t);
			ls(l, ", sets ");
			lu(l, sets);
			ls(l, ")");
		} else {
			ls(l, "unchanged");
		}
	}
	return DONE;
}

void rr_work(uint32_t now)
{
	Line l = {{0}, 0};
	int rc, out;
	if (!running) {
		uint8_t seed[136];
		uint32_t t;
		ppw_lock();
		if (!r.count || !r.ip || (r.q[r.head].armed && (int32_t)(now - r.q[r.head].not_before) < 0)) {
			ppw_unlock();
			return;
		}
		cur = r.q[r.head];
		ppw_unlock();
		ppw_seed(seed, 128);
		t = ppw_unix_time();
		memcpy(seed + 128, &now, 4);
		memcpy(seed + 132, &t, 4);
		running = 1;
		started_at = now;
		if (ppw_https_start(&h, ppw_net_fd(), r.ip, r.url.port, r.url.tls, r.url.host, cur.kind == J_RESULT ? "GET" : "POST",
				    cur.kind == J_RESULT ? cur.text
				    : cur.kind == J_GAME ? "/v1/ranked/report-game"
							 : "/v1/ranked/report-leave",
				    cur.kind == J_RESULT ? 0 : cur.text, cur.len, seed, sizeof(seed), t, FLOOR_UNIX) < 0) {
			rc = -1;
			goto finished;
		}
#ifdef RR_TEST_ANCHORS
		if (r.url.tls && rr_test_ta) {
			h.xc.trust_anchors = rr_test_ta;
			h.xc.trust_anchors_num = rr_test_ta_n;
		}
#endif
	}
	rc = ppw_https_poll(&h);
	if (rc == 0) {
		if (now - started_at < REQUEST_MS)
			return;
		ppw_https_close(&h);
		h.err = -4; /* timed out */
		rc = -1;
	}
finished:
	running = 0;
	out = answer(rc, &l);
	ppw_lock();
	{
		Job *j = &r.q[r.head];
		const uint32_t max = cur.kind == J_RESULT ? RESULT_POLLS : REPORT_ATTEMPTS;
		++j->attempts;
		if (out == RETRY && j->attempts < max) {
			/* RK: 1, 2, 4, 8, 16 s between a report's tries; every 2 s for the result */
			j->armed = 1;
			j->not_before = now + (cur.kind == J_RESULT ? RESULT_POLL_MS : 1000u << (j->attempts - 1 < 4 ? j->attempts - 1 : 4));
			if (cur.kind != J_RESULT || j->attempts == 1 || j->attempts % 15 == 0) {
				ls(&l, " (will retry)");
				push_log(l.t);
			}
		} else {
			if (out != DONE) {
				++r.failed;
				if (cur.kind == J_RESULT)
					r.result_pending = 0;
				ls(&l, "; gave up after ");
				lu(&l, j->attempts);
				ls(&l, " attempt(s)");
			}
			push_log(l.t);
			r.head = (r.head + 1) % RR_JOBS;
			--r.count;
		}
	}
	ppw_unlock();
}
