/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * mirror.c: see mirror.h. Two threads, as ranked_report.c: the game's thread writes records into
 * the buffer, the worker (mirror_work) alone touches the connection. The buffer and the state are
 * shared under ppw_lock, held only to copy, never across a request to IOS.
 */
#include <string.h>
#include "mirror.h"
#include "mm.h"
#include "json.h"
#include "ppw_net.h"
#include "match/bo_control.h"
#include "match/bo_start.h"
#include "wii/update_tcp.h"
#ifdef _WIN32
#include <stdio.h>
#include <stdlib.h>
static void *buf_alloc(uint32_t n) { return malloc(n); }
static void buf_free(void *p) { free(p); }
#else
int sprintf(char *out, const char *fmt, ...); /* the game's (MSL) on the Wii */
#define HEAP_ALLOC ((void *(*)(int, uint32_t))0x800249E4) /* gfHeapManager::alloc(HeapType, u32) */
#define HEAP_FREE ((void (*)(void *))0x80024A4C)          /* gfHeapManager::free */
#define HEAP_NETWORK 6
static void *buf_alloc(uint32_t n) { return HEAP_ALLOC(HEAP_NETWORK, n); }
static void buf_free(void *p) { HEAP_FREE(p); }
#endif

#define BUF_SIZE (40 * 1024)  /* the start (about 9 KB) and two seconds of frames */
#define SETP_MAX (24 * 1024)  /* room a start's SETP may take (the task names are at most 16 KB) */
#define JSON_MAX 2048         /* an INFO or end record */
#define SEND_MAX 512          /* ppw_tcp_send's own buffer */
#define CONNECT_MS 5000
#define RETRY_MS 3000
#define PARTS_EVERY 60        /* ReplayFormat.h */
#define TCP_SOCKET 1          /* ranked_report.c's https.c has socket 0 */

enum { ST_IDLE, ST_CONNECTING, ST_UP };

static struct {
	uint32_t host;
	uint16_t port;
	uint8_t worker;          /* 1 running, -1 none */
	/* shared under ppw_lock */
	int state;
	uint8_t drop;            /* the game's thread asks the worker to end the connection */
	uint8_t game;            /* the match being sent (its start went into the buffer) */
	uint8_t *buf;
	uint32_t rd, wr;
	uint32_t games, dropped, no_room;
	int last_rc;
	/* the worker's own */
	uint32_t since;
	/* the game's thread's own */
	const uint8_t *session;
	uint32_t session_len;
	int logged_state;
	uint32_t logged_games, logged_dropped, logged_no_room;
	uint32_t ports;
} m;

int mirror_config(const char *text)
{
	uint32_t part = 0, n = 0, port = MIRROR_PORT, digits = 0;
	uint8_t ip[4];
	const char *p = text;
	m.host = 0;
	if (!text || !*text)
		return -1;
	for (;; ++p) {
		if (*p >= '0' && *p <= '9' && digits < 3) {
			part = part * 10 + (uint32_t)(*p - '0');
			++digits;
		} else if (digits && part <= 255 && (*p == '.' ? n < 3 : n == 3)) {
			ip[n++] = (uint8_t)part;
			part = digits = 0;
			if (*p != '.')
				break;
		} else {
			return -1;
		}
	}
	if (*p == ':') {
		for (port = 0, ++p; *p >= '0' && *p <= '9' && port <= 65535; ++p)
			port = port * 10 + (uint32_t)(*p - '0');
		if (port == 0 || port > 65535)
			return -1;
	}
	if (*p)
		return -1;
	memcpy(&m.host, ip, 4); /* network byte order, as ppw_resolve gives it */
	m.port = (uint16_t)port;
	return 0;
}

int mirror_on(void) { return m.host != 0; }

void mirror_session_block(const uint8_t *session, uint32_t len)
{
	m.session = session;
	m.session_len = len;
}

/* ---- the buffer (the game's thread, under the lock) */

/* Room for n more bytes at the end, the sent part moved out first: the place, or 0. */
static uint8_t *room(uint32_t n)
{
	if (m.buf && m.rd && BUF_SIZE - m.wr < n) {
		memmove(m.buf, m.buf + m.rd, m.wr - m.rd);
		m.wr -= m.rd;
		m.rd = 0;
	}
	return m.buf && BUF_SIZE - m.wr >= n ? m.buf + m.wr : 0;
}

static void head(uint8_t *at, char type, uint32_t len)
{
	at[0] = (uint8_t)type;
	at[1] = (uint8_t)(len >> 16);
	at[2] = (uint8_t)(len >> 8);
	at[3] = (uint8_t)len;
}

static void be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

/* The match no longer fits: the connection ends and the PC drops the match. */
static void overflow(void)
{
	m.game = 0;
	m.drop = 1;
	++m.dropped;
}

static void record(char type, const uint8_t *a, uint32_t na, const uint8_t *b, uint32_t nb)
{
	uint8_t *at;
	if (!m.game)
		return;
	if (!(at = room(4 + na + nb))) {
		overflow();
		return;
	}
	head(at, type, na + nb);
	memcpy(at + 4, a, na);
	if (nb)
		memcpy(at + 4 + na, b, nb);
	m.wr += 4 + na + nb;
}

/* A JSON record written in place: its JsonOut over the room left, then its head. */
static int json_begin(JsonOut *o, uint32_t need)
{
	uint8_t *at = room(need);
	if (!at)
		return -1;
	jo_init(o, (char *)at + 4, BUF_SIZE - m.wr - 4);
	return 0;
}

static int json_end(JsonOut *o, char type)
{
	if (o->overflow || o->len == 0)
		return -1;
	head(m.buf + m.wr, type, o->len);
	m.wr += 4 + o->len;
	return 0;
}

static void raw_n(JsonOut *o, const char *p, uint32_t n)
{
	char t[65];
	while (n) {
		const uint32_t k = n < 64 ? n : 64;
		memcpy(t, p, k);
		t[k] = 0;
		jo_raw(o, t);
		p += k;
		n -= k;
	}
}

static const char *mode_name(uint8_t mode)
{
	return mode == MM_MODE_RANKED ? "ranked" : mode == MM_MODE_DIRECT ? "direct" : mode == MM_MODE_TEAMS ? "teams" : "unranked";
}

static int write_info(const BoSession *s, JsonOut *o)
{
	const MmResult *r = mm_result();
	int i, any = 0;
	jo_raw(o, "{");
	jo_key(o, "delay", 1);
	jo_u32(o, (uint32_t)(s->run.delay < 0 ? 0 : s->run.delay));
	jo_key(o, "matchId", 0);
	jo_str(o, r ? r->match_id : "");
	jo_key(o, "mode", 0);
	jo_str(o, r ? mode_name(r->mode) : "unranked");
	jo_key(o, "players", 0);
	jo_raw(o, "[");
	for (i = 0; r && i < r->player_count; ++i) {
		const MmPlayer *p = &r->players[i];
		/* port 1 is the host's (ppo_serve.c port_player) */
		const uint32_t port = (p->is_local != 0) == (r->is_host != 0) ? 1 : 2;
		if (any++)
			jo_raw(o, ",");
		jo_raw(o, "{");
		jo_key(o, "connectCode", 1);
		jo_str(o, p->connect_code);
		jo_key(o, "displayName", 0);
		jo_str(o, p->display_name);
		jo_key(o, "port", 0);
		jo_u32(o, port);
		jo_key(o, "uid", 0);
		jo_str(o, p->uid);
		jo_raw(o, "}");
	}
	jo_raw(o, "]");
	jo_key(o, "recorder", 0);
	jo_raw(o, "{");
	jo_key(o, "port", 1);
	jo_u32(o, (uint32_t)s->local_slot + 1);
	jo_key(o, "role", 0);
	jo_str(o, s->cfg.host ? "host" : "joiner");
	jo_raw(o, "}");
	if (r && r->response_len) {
		JsonSpan resp = {r->response, r->response_len}, rules;
		if (json_get(resp, "rules", &rules) == 0 && rules.p[0] == '{') {
			jo_key(o, "rules", 0);
			raw_n(o, rules.p, rules.n);
		}
	}
	jo_key(o, "sessionGame", 0);
	jo_u32(o, s->match_index + 1);
	jo_raw(o, "}");
	return 0;
}

static void start(const BoSession *s)
{
	const int host = s->cfg.host;
	const BoPeer *hp = &s->peer;
	BoSetp p;
	JsonOut o;
	memset(&p, 0, sizeof(p));
	p.sim = 4; /* Replay::SIM_VERSION_FRAME_END: no live countdown buttons on this side */
	p.start_frame = 120;
	p.match_index = s->match_index;
	p.seed = s->session_seed;
	p.ports = s->match_ports;
	p.local_slot = s->local_slot;
	p.host_slot = s->barrier_host_left ? s->local_slot : (uint32_t)(s->local_slot ^ 1);
	p.init = host ? s->init_block : hp->init_block;
	p.setup_key = s->setup_key;
	p.setup_key_len = s->setup_key_len;
	p.setup_hash = s->setup_hash;
	p.sync = host ? &s->sync : &hp->sync;
	p.task_lists = host ? s->task_order.lists : hp->task_order.lists;
	p.task_counts = host ? s->task_order.counts : hp->task_order.counts;
	p.task_packed = host ? s->task_order.names : hp->task_order.names;
	p.sync_task_order = 1;
	p.holds_valid = s->holds_valid;
	p.holds = s->holds;
	p.match_setup = &s->setup;
	p.session = m.session;
	p.session_len = m.session ? m.session_len : 0;
	m.ports = s->match_ports ? s->match_ports : 0x3u;
	if (json_begin(&o, SETP_MAX) != 0) {
		overflow();
		return;
	}
	o.len = bo_write_setp(&p, o.buf, o.cap);
	if (json_end(&o, 'S') != 0 || json_begin(&o, JSON_MAX) != 0 || write_info(s, &o) != 0 || json_end(&o, 'I') != 0) {
		overflow();
		return;
	}
	++m.games;
}

static void end(const BoSession *s, const char *reason)
{
	uint32_t dmg[4] = {0, 0, 0, 0}, stk[4] = {0, 0, 0, 0}, i;
	uint8_t winner = 0xFF;
	const int game_set = !strcmp(reason, "game set"), quit = !strcmp(reason, "quit");
	JsonOut o;
	if (game_set || quit)
		winner = bo_game_winner(&s->env.mem, m.ports, s->sd_stage, dmg, stk);
	if (json_begin(&o, JSON_MAX) != 0) {
		overflow();
		return;
	}
	jo_raw(&o, "{");
	jo_key(&o, "damage", 1);
	jo_raw(&o, "[");
	for (i = 0; i < 4; ++i) {
		if (i)
			jo_raw(&o, ",");
		jo_u32(&o, dmg[i]);
	}
	jo_raw(&o, "]");
	jo_key(&o, "gameSetFrame", 0);
	if (s->game_set_frame < 0)
		jo_raw(&o, "-1");
	else
		jo_u32(&o, (uint32_t)s->game_set_frame);
	jo_key(&o, "quitter", 0);
	if (quit && s->env.mem.r.session) {
		/* SESSION quitBy (1-4), as the session reads it */
		const uint8_t *q = s->env.mem.r.ptr(s->env.mem.r.ctx, s->env.mem.r.session + BO_SESSION_QUIT_BY, 1);
		jo_u32(&o, q && *q >= 1 && *q <= 4 ? (uint32_t)(*q - 1) : 0xFFu);
	} else {
		jo_u32(&o, 0xFFu);
	}
	jo_key(&o, "reason", 0);
	jo_str(&o, reason);
	jo_key(&o, "stocks", 0);
	jo_raw(&o, "[");
	for (i = 0; i < 4; ++i) {
		if (i)
			jo_raw(&o, ",");
		jo_u32(&o, stk[i]);
	}
	jo_raw(&o, "]");
	jo_key(&o, "winner", 0);
	jo_u32(&o, winner);
	jo_raw(&o, "}");
	if (json_end(&o, 'E') != 0)
		overflow();
}

void mirror_event(const BoSession *s, int event, int32_t frame, const void *data)
{
	uint8_t f[24];
	if (!m.host)
		return;
	ppw_lock();
	if (event == BO_MIRROR_START) {
		m.game = 0;
		if (m.state == ST_UP && !m.drop) {
			if (!m.buf) {
				uint8_t *b;
				ppw_unlock();
				b = (uint8_t *)buf_alloc(BUF_SIZE);
				ppw_lock();
				if (!b) {
					++m.no_room;
				} else if (m.state == ST_UP && !m.drop && !m.buf) {
					m.buf = b;
				} else {
					ppw_unlock();
					buf_free(b);
					return;
				}
			}
			if (m.buf) {
				m.game = 1;
				start(s);
			}
		}
	} else if (!m.game) {
		/* not sending this match */
	} else if (event == BO_MIRROR_PADS) {
		uint8_t pads[4 * BO_PAD_SIZE];
		uint32_t port, n = 0;
		const uint8_t *in = (const uint8_t *)data;
		for (port = 0; port < 4; ++port) {
			if ((m.ports >> port) & 1u)
				memcpy(pads + BO_PAD_SIZE * n++, in + BO_PAD_SIZE * port, BO_PAD_SIZE);
		}
		be32(f, (uint32_t)frame);
		record('P', f, 4, pads, BO_PAD_SIZE * n);
	} else if (event == BO_MIRROR_CRC) {
		uint32_t n = 8;
		be32(f, (uint32_t)frame);
		be32(f + 4, *(const uint32_t *)data);
		if (frame % PARTS_EVERY == 0) {
			uint32_t parts[5], i;
			bo_frame_checksum(&s->env.mem, parts);
			for (i = 0; i < 4; ++i)
				be32(f + 8 + 4 * i, parts[1 + i]);
			n = 24;
		}
		record('C', f, n, 0, 0);
	} else if (event == BO_MIRROR_END) {
		end(s, (const char *)data);
		m.game = 0;
	}
	ppw_unlock();
}

/* ---- the connection (the worker) */

static void set_state(int st)
{
	ppw_lock();
	m.state = st;
	if (st != ST_UP) {
		m.game = 0;
		m.rd = m.wr = 0;
	}
	m.drop = 0;
	ppw_unlock();
}

static void close_now(uint32_t now)
{
	m.last_rc = ppw_tcp_rc;
	ppw_tcp_close();
	m.since = now;
	set_state(ST_IDLE);
}

static void mirror_work(uint32_t now)
{
	static uint8_t chunk[SEND_MAX];
	ppw_tcp_select(TCP_SOCKET);
	if (m.state == ST_IDLE && (m.since == 0 || now - m.since >= RETRY_MS)) {
		m.since = now ? now : 1;
		if (ppw_tcp_open(ppw_net_fd(), m.host, m.port) == 0)
			set_state(ST_CONNECTING);
		else
			m.last_rc = ppw_tcp_rc;
	} else if (m.state == ST_CONNECTING) {
		const int c = ppw_tcp_connected();
		if (c > 0) {
			if (ppw_tcp_send("PPM1", 4) == 4)
				set_state(ST_UP);
			else
				close_now(now);
		} else if (c < 0 || now - m.since >= CONNECT_MS) {
			close_now(now);
		}
	} else if (m.state == ST_UP) {
		uint8_t in[16];
		int drop, r;
		ppw_lock();
		drop = m.drop;
		ppw_unlock();
		/* the PC closed it (-2), or an error */
		r = ppw_tcp_recv(in, sizeof(in));
		if (drop || r < 0) {
			close_now(now);
		} else {
			for (;;) {
				uint32_t n;
				ppw_lock();
				n = m.wr - m.rd < SEND_MAX ? m.wr - m.rd : SEND_MAX;
				if (n)
					memcpy(chunk, m.buf + m.rd, n);
				ppw_unlock();
				if (!n)
					break;
				r = ppw_tcp_send(chunk, n);
				if (r < 0) {
					close_now(now);
					break;
				}
				if (r == 0)
					break; /* it would block: the rest at the next step */
				ppw_lock();
				m.rd += (uint32_t)r; /* a move of the buffer (room) kept the unsent part's offset from rd */
				if (m.rd == m.wr)
					m.rd = m.wr = 0;
				ppw_unlock();
			}
		}
	}
	ppw_tcp_select(0);
}

void mirror_frame(void (*log)(void *ctx, const char *line), void *ctx)
{
	char line[160];
	int st;
	uint32_t games, dropped, no_room;
	uint8_t *old = 0;
	if (!m.host)
		return;
	if (!m.worker) {
		m.worker = ppw_worker_start(mirror_work) == 0 ? 1 : 0xFF;
		if (m.worker != 1)
			log(ctx, "mirror: no worker thread; the mirror is off");
	}
	ppw_lock();
	st = m.state;
	games = m.games;
	dropped = m.dropped;
	no_room = m.no_room;
	if (m.buf && !m.game && m.rd == m.wr) {
		old = m.buf;
		m.buf = 0;
		m.rd = m.wr = 0;
	}
	ppw_unlock();
	if (old)
		buf_free(old);
	if (st != m.logged_state) {
		const uint8_t *b = (const uint8_t *)&m.host;
		if (st == ST_UP)
			sprintf(line, "mirror: connected to %u.%u.%u.%u:%u", b[0], b[1], b[2], b[3], m.port);
		else if (st == ST_IDLE && m.logged_state == ST_UP)
			sprintf(line, "mirror: the connection to the PC ended (%d)", m.last_rc);
		else
			line[0] = 0;
		if (line[0])
			log(ctx, line);
		m.logged_state = st;
	}
	if (games != m.logged_games || dropped != m.logged_dropped || no_room != m.logged_no_room) {
		sprintf(line, "mirror: %u matches sent, %u dropped, %u skipped (no room)", games, dropped, no_room);
		log(ctx, line);
		m.logged_games = games;
		m.logged_dropped = dropped;
		m.logged_no_room = no_room;
	}
}
