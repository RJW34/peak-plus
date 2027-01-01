/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_session.c: see bo_session.h. GS = upstream core/src/Rollback/GameplaySession.cpp at 9e3d7a6.
 * Plain C99 for the Wii (kuribo clang) and the PC: no floats, no 64-bit multiply or divide, no
 * allocation; memcpy/memset/memcmp/strlen only.
 */
#include <string.h>
#include "bo_session.h"

/* GS:3194-3195, 4661-4702, 12768-13095; Timeouts.h; PeerData.h:123, 130 */
#define STATE_TICK_US 50000u
#define STATE_REPEATS 2
#define STATE_KEEPALIVE_US 500000u
#define PING_US 200000u
#define PING_RUNNING_US 1000000u
#define WAIT_US 60000000u         /* barrier, start barrier, the joiner's wait for the init block */
#define NEVER_HEARD_US 20000000u  /* Online::PEER_NEVER_HEARD_TIMEOUT_MS */
#define MAX_RTT_US 5000000         /* PeerData::MAX_RTT_MS */
#define PONG_BURST_US 50000u       /* PeerData::PONG_BURST_MS */
#define START_FRAME BO_SETUP_START_FRAME
#define END_AFTER_GAME_SET (7 + 12) /* GS:111, MAX_ROLLBACK_FRAMES + 12 */
#define FRAME_US 16683u           /* one NTSC frame (1001/60 ms), for the log's pass timing */
#define LATE_US 2000u             /* GS:6305 LATE_MS: a frame this much over its schedule is late */
#define TIME_SYNC_INTERVAL 30     /* GS:7348 */
#define HARD_SYNC_UNTIL 120       /* GS:7354 */
/* PPOnline's SESSION bytes the game writes at a pause-screen (or Unranked client-pause) quit that
 * ends the match for everyone: the quitter's port + 1, and 1 when L+R+Y were held with it or up to
 * 10 frames after (P+'s salty runback). GameBridge.h:58-70, ppom.h:896-902. */
#define SESSION_QUIT_BY BO_SESSION_QUIT_BY
#define SESSION_QUIT_RUNBACK 0x21Eu
#define RUNBACK_LATE_FRAMES 10 /* online_match.cpp: L+R+Y up to 10 frames after the quit */
#define MAX_ROLLBACK_FRAMES 7     /* GS: the desync's recovery list ends this far behind */
#define QUALITY_INTERVAL 150      /* PeerData.h QUALITY_INTERVAL_FRAMES */
#define QUALITY_FIRST_FRAME HARD_SYNC_UNTIL
#define QUALITY_LENIENT_AFTER 3600
#define QUALITY_EARLY_FRAMES 900
#define QUALITY_EARLY_BAD 3
#define QUALITY_ABORT_REASON "match quality low" /* GS QUALITY_ABORT_REASON */

enum { MS_DONE, MS_WAIT, MS_ERROR };

/* ---- log lines (no printf on the Wii) */

typedef struct {
	char b[240];
	uint32_t n;
} Line;

static void ls_raw(Line *l, const char *t)
{
	while (*t && l->n + 1 < sizeof(l->b))
		l->b[l->n++] = *t++;
	l->b[l->n] = 0;
}

static void lu_raw(Line *l, uint32_t v)
{
	char d[11];
	int i = 10;
	d[i] = 0;
	do {
		d[--i] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	ls_raw(l, d + i);
}

#ifndef BO_NO_LOG
/* signed, with its sign: -2, +0, +3 */
static void ld(Line *l, int32_t v)
{
	ls_raw(l, v < 0 ? "-" : "+");
	lu_raw(l, v < 0 ? 0u - (uint32_t)v : (uint32_t)v);
}
#endif

static void lx_raw(Line *l, uint64_t v, int digits)
{
	/* in 32-bit halves: a variable 64-bit shift is a compiler runtime call on a 32-bit PowerPC */
	static const char hexd[] = "0123456789abcdef";
	const uint32_t hi = (uint32_t)(v >> 32), lo = (uint32_t)v;
	char d[17];
	int i;
	if (digits == 0) { /* fmt's {:#x} */
		uint32_t t = hi ? hi : lo;
		ls_raw(l, "0x");
		digits = hi ? 9 : 1;
		while (t >>= 4)
			++digits;
	}
	for (i = 0; i < digits; ++i) {
		const int sh = 4 * (digits - 1 - i);
		d[i] = hexd[(sh >= 32 ? hi >> (sh - 32) : lo >> sh) & 0xF];
	}
	d[digits] = 0;
	ls_raw(l, d);
}

#ifdef BO_NO_LOG
#define ls(l, t) ((void)(l), (void)(t))
#define lu(l, v) ((void)(l), (void)(v))
#define ld(l, v) ((void)(l), (void)(v))
#define lx(l, v, d) ((void)(l), (void)(v), (void)(d))
#define emit(s, l) ((void)(s), (void)(l))
#define say(s, a, b) ((void)(s), (void)(a), (void)(b))
#else
#define ls ls_raw
#define lu lu_raw
#define lx lx_raw
static void emit(BoSession *s, Line *l)
{
	if (s->env.log)
		s->env.log(s->env.ctx, l->b);
}

static void say(BoSession *s, const char *a, const char *b)
{
	Line l = {{0}, 0};
	ls(&l, a);
	if (b)
		ls(&l, b);
	emit(s, &l);
}
#endif

static void copy_str(char *dst, uint32_t cap, const char *src)
{
	uint32_t i = 0;
	while (src[i] && i + 1 < cap) {
		dst[i] = src[i];
		++i;
	}
	dst[i] = 0;
}

/* ---- time */

static uint32_t now_ms(BoSession *s, uint64_t now)
{
	if (now > s->ms_base_us) {
		uint64_t d = now - s->ms_base_us;
		uint32_t d32 = d > 0x7FFFFFFFu ? 0x7FFFFFFFu : (uint32_t)d;
		d32 += s->ms_rem;
		s->ms += d32 / 1000;
		s->ms_rem = d32 % 1000;
		s->ms_base_us = now;
	}
	return s->ms;
}

/* ---- roles (GS:1939-1960): the configured host is the host; a joiner whose host left is its own */

static int is_host(const BoSession *s)
{
	return s->cfg.host || s->peer.left;
}

static BoPeer *host_peer(BoSession *s)
{
	return !s->cfg.host && !s->peer.left ? &s->peer : 0;
}

static int in_match_phase(const BoSession *s)
{
	/* InMatchPhase GS:10551 */
	return s->phase == BO_PH_RUNNING || s->phase == BO_PH_BARRIER || s->phase == BO_PH_COUNTDOWN ||
	       s->phase == BO_PH_START_BARRIER;
}

/* ---- sending */

static void send_peer(BoSession *s, const uint8_t *d, uint32_t n)
{
	/* SendRaw GS:2077-2095: only to a known address */
	if (s->peer.port == 0 || !s->peer.has_ip)
		return;
	s->env.send(s->env.ctx, s->peer.ip, s->peer.port, d, n);
}

/* SendControlCopy GS:2150-2169: one copy, from piece `first` on; small pieces to a peer that takes them */
static uint32_t control_copy(BoSession *s, const char *text, uint32_t len, uint32_t id, uint32_t first)
{
	const uint32_t max = s->peer.small_pieces ? BO_DATAGRAM_SMALL : BO_DATAGRAM_MAX;
	uint32_t count, k;
	if (s->peer.left)
		return 0;
	count = bo_control_count(len, max);
	for (k = 0; k < count; ++k) {
		const uint32_t n = bo_control_datagram(text, len, id, first, k, max, s->dgram);
		send_peer(s, s->dgram, n);
	}
	return count;
}

/* SendLeave GS:2188-2205: 3 copies, each its own id */
static void send_leave(BoSession *s, const char *why, int quality_abort)
{
	const uint32_t n = bo_write_leave(s->local_slot, why, quality_abort, s->text, sizeof(s->text));
	int i;
	for (i = 0; i < 3 && n; ++i)
		control_copy(s, s->text, n, s->control_id++, 0);
	s->leave_sent = 1;
}

static uint64_t text_hash(const char *t, uint32_t n)
{
	uint32_t a = 2166136261u, b = 0x9747B28Cu, i;
	for (i = 0; i < n; ++i) {
		a = (a ^ (uint8_t)t[i]) * 16777619u;
		b = (b ^ (uint8_t)t[i]) * 0x9E3779B1u;
	}
	return (uint64_t)a << 32 | b;
}

/* SendState GS:3230-3392 */
static void send_state(BoSession *s, uint64_t now, int tick)
{
	BoState st;
	const int host = is_host(s);
	const int past_barrier =
	    s->phase == BO_PH_COUNTDOWN || s->phase == BO_PH_START_BARRIER || s->phase == BO_PH_RUNNING;
	uint32_t len;
	uint64_t h;
	int changed;

	memset(&st, 0, sizeof(st));
	st.behind = s->behind; /* GS:3279 */
	st.host = (uint8_t)host;
	st.slot = s->local_slot;
	st.name = s->cfg.name;
	st.game_id = s->cfg.game_id;
	st.match = s->match_index;
	st.at_s = s->at_s;
	st.applied = s->applied;
	st.at_start = s->at_start;
	st.go = s->go;
	st.setup_hash = s->setup_hash;
	st.lock = s->lock;
	st.match_setup = &s->setup; /* (the host's, once decided) */
	st.winner = s->last_winner;
	st.no_sp = !s->cfg.advertise_sp;
	st.wii = s->armed ? 2 : 1;
	if (s->at_s) {
		st.hold = s->hold;
		st.cdl = 0; /* deviation: no live countdown input (S3 scope) */
	}
	if (s->at_s && s->phase == BO_PH_BARRIER && s->setup_key_len) {
		st.setup_key = s->setup_key;
		st.setup_key_len = s->setup_key_len;
		st.setup_start = START_FRAME;
		st.setup_cv = BO_SETUP_COUNTDOWN_VERSION;
	}
	st.have_seed = s->have_seed;
	st.seed = s->session_seed;
	if (host && s->has_init) {
		st.init_block = s->init_block;
		st.init_match = s->init_match;
	}
	/* the sync block and task order only until the countdown (GS:3316-3330) */
	if (host && s->at_s && s->sync_valid && !past_barrier) {
		st.sync = &s->sync;
		st.ports = s->match_ports;
		st.task_lists = s->task_order.lists;
		st.task_counts = s->task_order.counts;
		st.task_packed = s->task_order.names;
		st.holds_valid = s->holds_valid;
		memcpy(st.holds, s->holds, sizeof(st.holds));
		st.holds_until = s->holds_until;
	}
	st.extra = s->extra;
	st.extra_len = s->extra_len;
	if (s->recovery_pending) {
		st.dsr = 1;
		st.dsr_match = s->recovery.match;
		st.dsr_from = s->recovery.from;
		st.dsr_n = s->recovery.n;
		st.dsr_crcs = s->recovery.crcs;
	}
	/* GS:3390-3396: carry our stage-select cursor only outside a match */
	if (s->local_sss_cursor.on && !in_match_phase(s))
		st.sss_cursor = s->local_sss_cursor;
	len = bo_write_state(&st, s->text, sizeof(s->text));
	if (!len) {
		say(s, "bo_session: our state message does not fit", 0);
		return;
	}
	h = text_hash(s->text, len);
	changed = !s->state_sent_once || h != s->state_hash || len != s->state_len;
	if (changed)
		s->state_repeats = STATE_REPEATS;
	else if (tick &&
		 (s->phase == BO_PH_RUNNING || s->phase == BO_PH_COUNTDOWN || s->phase == BO_PH_START_BARRIER) &&
		 s->state_repeats <= 0 && now - s->state_sent_at < STATE_KEEPALIVE_US)
		return;
	else if (tick && s->state_repeats > 0)
		--s->state_repeats;
	s->state_sent_at = now;
	/* a copy of the same text keeps its id and starts one piece further on (GS:3368-3378) */
	if (changed) {
		s->state_id = s->control_id++;
		s->state_first = 0;
	} else {
		++s->state_first;
	}
	control_copy(s, s->text, len, s->state_id, s->state_first);
	s->state_hash = h;
	s->state_len = len;
	s->state_sent_once = 1;
}

#define BO_PACE_SIZE 13
#define REFRESH_CALM 64 /* frames, before our TV's refresh is moved in our pace once more (REFRESH_SOON_US) */
#define PACE_LOOSE 4 /* windows in a row before a frame less of delay; after a raise 64, then 255 */
static void on_pace(BoSession *s, const uint8_t *d);

/* GekkoNet's messages of this poll (GekkoSend, GekkoBatch): one 'B' datagram to a peer that takes
 * bundles ("gb"), a message that does not fit (or the only one) alone as 'G' */
static void flush_gekko(BoSession *s)
{
	BoLockstep *r = &s->run;
	uint32_t len = 0, i, count = 0;
	for (i = 0; i < r->out_n; ++i) {
		const uint32_t n = bo_gekko_encode(&r->out[i], s->genc + 1, sizeof(s->genc) - 1);
		if (!n)
			continue;
		if (s->peer.gekko_bundles && r->out_n > 1 && bo_bundle_append(s->dgram, &len, s->genc + 1, n) == 0) {
			++count;
			continue;
		}
		s->genc[0] = BO_DG_GEKKO;
		send_peer(s, s->genc, n + 1);
	}
	r->out_n = 0;
	if (len)
		send_peer(s, s->dgram, len);
	(void)count;
}

/* ---- the peer */

/* OnPeerLeft GS:3467-3490 (a 1v1: fewer than two players are left) */
static void on_peer_left(BoSession *s, const char *reason)
{
	BoPeer *p = &s->peer;
	if (p->left)
		return;
	p->left = 1;
	copy_str(p->left_reason, sizeof(p->left_reason), reason);
	say(s, "bo_session: the peer left the session: ", reason);
	if (!s->peer_left) {
		s->peer_left = 1;
		copy_str(s->peer_left_reason, sizeof(s->peer_left_reason), reason);
	}
}

/* The task order of a host's message, converted once (TaskListsFromJson GS:3535-3555 via
 * bo_tasks_next): 0, or -1 when it would not fit (it cannot: a 16 KiB message's names fit). */
static int read_tasks(const BoControlIn *in, BoTaskOrder *out)
{
	char name[BO_TASK_NAME_MAX + 1];
	uint32_t pos = 0, list = 0, prev = 0, n;
	out->lists = in->task_lists;
	out->len = 0;
	memset(out->counts, 0, sizeof(out->counts));
	while (bo_tasks_next(in, &pos, &list, name) == 0) {
		if (list >= BO_TASK_LISTS_MAX || list < prev)
			return -1;
		prev = list;
		n = (uint32_t)strlen(name) + 1;
		if (out->len + n > sizeof(out->names) || out->counts[list] == 0xFFFF)
			return -1;
		memcpy(out->names + out->len, name, n);
		out->len += n;
		++out->counts[list];
	}
	return 0;
}

/* ---- the lobby: GS:2791-2870, 3006-3182 */

/* DefaultStages (GS:10540-10549): P+ v3.2's legal list */
static const uint16_t default_stages[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x09, 0x0C,
					  0x0D, 0x1C, 0x1F, 0x21, 0x23, 0x2D, 0x2E};

static uint32_t next_game(const BoSession *s)
{
	return s->match_index + 1;
}

static int locked_for(const BoLock *l, uint32_t game)
{
	return l->ready && l->game == game && l->kind != 0xFF;
}

/* AllowedStages: the server's list, else P+'s */
static uint32_t allowed_stages(const BoSession *s, const uint16_t **list)
{
	*list = s->cfg.num_stages ? s->cfg.stages : default_stages;
	return s->cfg.num_stages ? s->cfg.num_stages : (uint32_t)(sizeof(default_stages) / sizeof(default_stages[0]));
}

static int in_pool(const BoSession *s, uint32_t i)
{
	return (s->pool[i >> 5] >> (i & 31)) & 1u;
}

/* The pool is the allowed list less the stages played (upstream erases a stage's first entry, so
 * its order stays the list's): refilled when empty. */
static uint32_t pool_filled(BoSession *s, const uint16_t **list)
{
	const uint32_t n = allowed_stages(s, list);
	uint32_t i, any = 0;
	for (i = 0; i < BO_STAGES_MAX / 32; ++i)
		any |= s->pool[i];
	for (i = 0; !any && i < n; ++i)
		s->pool[i >> 5] |= 1u << (i & 31);
	return n;
}

/* Output k (k < 227) of std::mt19937(seed): the first 227 come from the seeded state alone, as
 * x[k] ^ twist(x[k], x[k+1]) at x[k+397], so no 624-word state is kept */
static uint32_t mt_out(uint32_t seed, uint32_t k)
{
	uint32_t x = seed, a = seed, b = 0, i, y;
	for (i = 1; i <= k + 397; ++i) {
		x = 1812433253u * (x ^ (x >> 30)) + i;
		if (i == k)
			a = x;
		if (i == k + 1)
			b = x;
	}
	y = (a & 0x80000000u) | (b & 0x7FFFFFFFu);
	y = x ^ (y >> 1) ^ ((y & 1u) ? 0x9908B0DFu : 0u);
	y ^= y >> 11;
	y ^= (y << 7) & 0x9D2C5680u;
	y ^= (y << 15) & 0xEFC60000u;
	return y ^ (y >> 18);
}

/* std::uniform_int_distribution<size_t>(0, n - 1)(mt19937(seed)) as MSVC's STL draws it (Lemire's
 * method, <random> _Rng_from_urng_v2): m = x * n, redrawn while m mod 2^32 < (2^32 - n) mod n, the
 * result m >> 32. Only the host draws (the joiner takes its setup), so another standard library's
 * draw would serve as well; this one is the test harness's. n <= BO_STAGES_MAX. */
static uint32_t draw_index(uint32_t seed, uint32_t n)
{
	const uint32_t threshold = (0u - n) % n;
	uint32_t k = 0, x, lo, hi, mlo;
	for (;;) {
		x = mt_out(seed, k++);
		lo = (x & 0xFFFFu) * n;
		hi = (x >> 16) * n;
		mlo = (hi << 16) + lo;
		if (mlo >= threshold)
			return (hi >> 16) + (mlo < lo);
	}
}

/* DrawRandomStage (GS:2838-2852): from the pool, never the last game's stage while it has another */
static uint16_t draw_stage(BoSession *s, uint32_t game)
{
	const uint16_t *list;
	const uint32_t n = pool_filled(s, &list);
	uint32_t i, count = 0, k;
	int any_stage = 0;
	for (i = 0; s->cfg.test_stage && i < n; ++i)
		if (list[i] == s->cfg.test_stage)
			return list[i];
	for (i = 0; i < n; ++i)
		count += in_pool(s, i) && list[i] != s->last_stage;
	if (!count) {
		any_stage = 1;
		for (i = 0; i < n; ++i)
			count += in_pool(s, i);
	}
	k = draw_index(s->session_seed ^ (game * 0x9E3779B9u), count);
	for (i = 0;; ++i) {
		if (in_pool(s, i) && (any_stage || list[i] != s->last_stage) && k-- == 0)
			return list[i];
	}
}

/* NoteGameStage (GS:2858-2870): the game's stage is the last one and leaves the pool (every
 * machine: the joiner's pool stays the host's) */
static void note_stage(BoSession *s, uint16_t stage)
{
	const uint16_t *list;
	const uint32_t n = pool_filled(s, &list);
	uint32_t i;
	s->last_stage = stage;
	for (i = 0; i < n; ++i) {
		if (in_pool(s, i) && list[i] == stage) {
			s->pool[i >> 5] &= ~(1u << (i & 31));
			break;
		}
	}
}

/* StagePickers (GS:3006-3016) */
static uint8_t stage_pickers(const BoSession *s)
{
	if (!s->cfg.anyone_picks)
		return s->last_pickers;
	return (uint8_t)(1u << s->local_slot | (s->peer.left ? 0u : 1u << (s->local_slot ^ 1)));
}

/* ---- Ranked's desync restart */

void bo_restore_of(const BoFrameRec *rec, const BoMatchSetup *st, BoRestore *r)
{
	int port;
	memset(r, 0, sizeof(*r));
	r->valid = 1;
	r->frame = (uint32_t)rec->frame;
	r->checksum = rec->checksum;
	for (port = 0; port < 2; ++port) {
		const uint32_t d = rec->damage[port];
		if (!st->players[port].present)
			continue;
		/* clamp<s32>(stocks, 0, 99); the damage d >= 0 ? min(d, 999) : 0 on the float's bits (NaN: 0,
		 * -0 kept) */
		r->stocks[port] = (int32_t)rec->stocks[port] < 0 ? 0 :
				  rec->stocks[port] > BO_RESTORE_STOCKS_MAX ? BO_RESTORE_STOCKS_MAX : (uint8_t)rec->stocks[port];
		r->damage[port] = d == 0x80000000u ? d : d > 0x7F800000u ? 0 : d > BO_RESTORE_DAMAGE_MAX ? BO_RESTORE_DAMAGE_MAX : d;
	}
	r->frames_left = rec->frames_left < BO_RESTORE_FRAMES_MAX ? rec->frames_left : BO_RESTORE_FRAMES_MAX;
}

/* DecideRestart (GS:2924-2999), host: the desynced game's setup again, from the last frame whose
 * checksum is the same in both lists, in a row from the first frame both have. 0 when the restart
 * does not apply (the players changed); 1 when it is set up or waits for the peer's checksums. */
static int decide_restart(BoSession *s, uint32_t game, const BoLock *const locks[4])
{
	const BoMatchSetup *prev = &s->recovery_setup;
	const BoRecovery *own = &s->recovery, *peer = s->peer.left ? 0 : &s->peer.recovery;
	BoMatchSetup *st = &s->setup;
	int32_t lo = (int32_t)own->from, hi = (int32_t)(own->from + own->n) - 1, agreed = -1, f;
	const BoFrameRec *rec;
	Line l = {{0}, 0};
	int port;
	for (port = 0; port < 4; ++port) {
		if ((locks[port] != 0) != (prev->players[port].present != 0)) {
			say(s, "bo_session: the players are not the desynced game's; a new game instead", 0);
			s->recovery_pending = 0;
			return 0;
		}
	}
	if (peer && !(peer->valid && peer->match == own->match))
		return 1; /* its checksums have not come yet (they come with every state message) */
	if (peer) {
		if ((int32_t)peer->from > lo)
			lo = (int32_t)peer->from;
		if ((int32_t)(peer->from + peer->n) - 1 < hi)
			hi = (int32_t)(peer->from + peer->n) - 1;
	}
	for (f = lo; f <= hi; ++f) {
		const uint32_t c = own->crcs[f - (int32_t)own->from];
		if (c == 0 || (peer && peer->crcs[f - (int32_t)peer->from] != c))
			break;
		agreed = f;
	}
	*st = *prev;
	st->game = game;
	/* no agreed frame: the game's own start, which for a game itself restarted is its restored values */
	st->restore.frame = st->restore.checksum = 0;
	rec = &s->rec[(uint32_t)agreed % BO_REC_RING];
	if (agreed >= 0 && rec->frame == agreed)
		bo_restore_of(rec, st, &st->restore);
	note_stage(s, st->stage);
	ls(&l, "bo_session: game ");
	lu(&l, game);
	ls(&l, " setup: the desynced game again from ");
	if (agreed >= 0) {
		ls(&l, "frame ");
		lu(&l, (uint32_t)agreed);
		ls(&l, " (checksum ");
		lx(&l, st->restore.checksum, 8);
		ls(&l, ")");
	} else {
		ls(&l, "its start");
	}
	emit(s, &l);
	return 1;
}

static int same_restore(const BoRestore *a, const BoRestore *b)
{
	int port;
	if (a->valid != b->valid || a->frame != b->frame || a->checksum != b->checksum || a->frames_left != b->frames_left)
		return 0;
	for (port = 0; port < 4; ++port) {
		/* the floats compared as floats: -0 == 0 */
		if (a->stocks[port] != b->stocks[port] ||
		    (a->damage[port] != b->damage[port] && ((a->damage[port] | b->damage[port]) & 0x7FFFFFFFu)))
			return 0;
	}
	return 1;
}

/* MaybeDecideSetup (GS:3023-3182) for a 1v1: no rooms (teams, pools that carry on). Host only,
 * once both are locked in for the next game and the peer has been heard. */
static void decide_setup(BoSession *s)
{
	const uint32_t game = next_game(s);
	const BoLock *locks[4] = {0, 0, 0, 0}, *pick = 0;
	const uint8_t pickers = stage_pickers(s);
	BoStageDecision decided = {0, 0, 0, 0};
	uint16_t picks[2] = {BO_NO_STAGE, BO_NO_STAGE};
	int port, pick_pending = 0, pick_port = -1;
	BoMatchSetup *st = &s->setup;
	Line l = {{0}, 0};
	if (!is_host(s) || s->phase != BO_PH_CONNECTED || st->game == game || s->await_scene_exit || s->peer.left ||
	    !s->peer.seen)
		return;
	locks[s->local_slot] = &s->lock;
	locks[s->local_slot ^ 1] = &s->peer.lock;
	if (!locked_for(locks[0], game) || !locked_for(locks[1], game))
		return;
	/* after a desync where the game starts again: the same game, whatever the lock-ins say */
	if (s->recovery_pending && s->recovery.match + 1 == s->match_index && decide_restart(s, game, locks))
		return;
	if (s->env.decide)
		decided = s->env.decide(s->env.ctx, game);
	if (decided.applies && decided.wait)
		return;
	/* the stage: the pickers' first pick in port order (StagePickPort), waited for while a picker's
	 * is to come (STAGE_PENDING, or none where anyone picks: Direct's game 1 search lock-in) */
	for (port = 0; port < 2; ++port) {
		const uint16_t sp = locks[port]->stage;
		if (sp == BO_STAGE_PENDING || (s->cfg.anyone_picks && sp == BO_NO_STAGE))
			pick_pending |= (pickers >> port) & 1;
		else
			picks[port] = sp;
	}
	for (port = 0; port < 2 && pick_port < 0; ++port) {
		if (((pickers >> port) & 1) && picks[port] != BO_NO_STAGE)
			pick_port = port;
	}
	if (!decided.applies && pick_pending && pick_port < 0)
		return;
	memset(st, 0, sizeof(*st));
	st->game = game;
	st->num_players = 2;
	for (port = 0; port < 2; ++port) {
		BoSetupPlayer *pl = &st->players[port];
		pl->present = 1;
		pl->kind = locks[port]->kind;
		pl->costume = locks[port]->costume;
		memcpy(pl->pv, locks[port]->pv, BO_PORT_VALUES_SIZE);
		pl->team = BO_NO_TEAM; /* DecideTeams: two players are a 1v1 */
	}
	if (pick_port >= 0) {
		const uint16_t *list;
		const uint32_t n = allowed_stages(s, &list);
		uint32_t i;
		pick = locks[pick_port];
		for (i = 0; s->cfg.pick_from_stages && i < n && list[i] != pick->stage; ++i)
			;
		if (s->cfg.pick_from_stages && i == n)
			pick = 0; /* off the room's list: drawn instead */
	}
	if (decided.applies) {
		st->stage = decided.stage;
		st->asl = decided.asl;
	} else if (pick) {
		st->stage = pick->stage;
		st->asl = s->cfg.alternate_stages ? pick->asl : 0;
	} else {
		st->stage = draw_stage(s, game);
	}
	/* the buttons above the asl byte only when both machines play them (AslHigh) */
	if (!(st->asl & 0x80) && (st->asl & 0x1F00) && !(locks[0]->asl_high && locks[1]->asl_high))
		st->asl &= 0xFF;
	note_stage(s, st->stage);
	ls(&l, "bo_session: game ");
	lu(&l, game);
	ls(&l, " setup: stage ");
	lx(&l, st->stage, 0);
	if (decided.applies) {
		ls(&l, " (decided by the ranked game setup)");
	} else if (pick) {
		ls(&l, " (picked by P");
		lu(&l, (uint32_t)pick_port + 1);
		ls(&l, ")");
	} else {
		ls(&l, " (random)");
	}
	for (port = 0; port < 2; ++port) {
		ls(&l, ", P");
		lu(&l, (uint32_t)port + 1);
		ls(&l, " ");
		lx(&l, st->players[port].kind, 0);
		ls(&l, "/");
		lu(&l, st->players[port].costume);
	}
	emit(s, &l);
}

/* HandleControl GS:3772-4137, for the one peer of a 1v1 */
static void handle_control(BoSession *s, const char *text, uint32_t len, uint32_t ip, uint16_t port,
			   uint64_t now)
{
	BoControlIn *in = &s->in;
	BoPeer *p = &s->peer;
	int first, from_host;

	if (bo_read_control(text, len, in) != 0)
		return;
	/* ControlSender GS:3399-3425: once confirmed only ip:port; before, the first message from the
	 * peer's IP (any port), or from anywhere when no address is known, confirms it */
	if (!(p->confirmed && p->ip == ip && p->port == port)) {
		if (p->confirmed || (p->has_ip && p->ip != ip))
			return;
		p->ip = ip;
		p->port = port;
		p->has_ip = 1;
		p->confirmed = 1;
	}
	if (in->type == BO_CT_LEAVE) {
		/* GS:3787-3810 */
		Line l = {{0}, 0};
		if (in->quality_abort && s->cfg.ranked && in_match_phase(s) && !s->peer_left && !p->left) {
			/* the peer aborted the match for its quality: this machine ends it the same way */
			s->quality_cause = (uint8_t)bo_run_cause(s->q_cause_debt);
			s->quality_aborted = 1;
			say(s, "bo_session: the peer aborted the match: its quality is low", 0);
			on_peer_left(s, QUALITY_ABORT_REASON);
			return;
		}
		if (in->why[0]) {
			ls_raw(&l, "peer gave up: ");
			ls_raw(&l, in->why);
		} else {
			ls_raw(&l, "peer left");
		}
		on_peer_left(s, l.b);
		return;
	}
	if (in->type == BO_CT_DESYNC) {
		/* GS:3810-3840: the peer found the game states differ in this match: it ends */
		if (s->phase == BO_PH_RUNNING && !s->desync_end && (in->has & BO_HAS_MATCH) && in->m == s->match_index) {
			Line l = {{0}, 0};
			s->desync_end = 1;
			ls(&l, "bo_session: the peer found the game states differ from frame ");
			if (in->has & BO_HAS_DESYNC_F)
				lu(&l, in->f);
			else
				ls(&l, "?");
			ls(&l, ": the game ends");
			emit(s, &l);
		}
		return;
	}
	if (in->type == BO_CT_CD)
		return; /* the live countdown input's (not in S3) */
	if (p->left)
		return;
	first = !p->seen;
	p->seen = 1;
	p->last_heard = now;
	if (p->kept_by_datagrams) {
		p->kept_by_datagrams = 0;
		say(s, "bo_session: the peer's messages come whole again", 0);
	}
	if (in->has & BO_HAS_NAME)
		copy_str(p->name, sizeof(p->name), in->name);
	if (in->gb != BO_ABSENT)
		p->gekko_bundles = in->gb;
	if (in->sp != BO_ABSENT)
		p->small_pieces = in->sp;
	if (in->pw != BO_ABSENT)
		p->wii = in->pw;
	from_host = !s->cfg.host; /* slot == HostSlot() && !IsHost(): the peer, unless we are the host */
	if (in->at_s != BO_ABSENT)
		p->at_s = in->at_s;
	if (in->applied != BO_ABSENT)
		p->applied = in->applied;
	if (in->at_start != BO_ABSENT)
		p->at_start = in->at_start;
	if (in->go != BO_ABSENT)
		p->go = in->go;
	if (in->has & BO_HAS_MATCH)
		p->match_index = in->match;
	if ((in->has & BO_HAS_HOLD) && p->at_s && p->match_index == s->match_index) {
		p->hold = in->hold;
		p->hold_valid = 1;
		p->hold_after = in->hold_after;
		p->cd_ok = in->cd_ok;
	}
	if (in->has & BO_HAS_INIT) {
		memcpy(p->init_block, in->init_block, BO_INIT_BLOCK_SIZE);
		p->init_match = in->init_match;
		p->has_init = 1;
	}
	if (in->has & BO_HAS_SETUP)
		p->setup_hash = in->setup_hash;
	if (in->has & BO_HAS_SETUP_KEY)
		p->setup_key_len = in->setup_key_len;
	if (in->has & BO_HAS_LOCK)
		p->lock = in->lock;
	if (in->behind != BO_ABSENT)
		p->behind = in->behind;
	/* GS:4072-4079: stage-select cursor ("sc") */
	if (in->has & BO_HAS_SC) {
		p->sss_cursor = in->sss_cursor;
		p->sss_cursor_at = now;
	} else {
		p->sss_cursor.on = 0;
	}
	if ((in->has & BO_HAS_X) && (in->x_len != p->x_len || memcmp(in->x, p->x, in->x_len) != 0)) {
		memcpy(p->x, in->x, in->x_len);
		p->x[in->x_len] = 0;
		p->x_len = in->x_len;
		++p->x_seq;
	}
	/* its checksums after a desync, of the match that just ended here (or ends here soon) */
	if ((in->has & BO_HAS_DSR) && (in->dsr_m == s->match_index || in->dsr_m + 1 == s->match_index)) {
		uint8_t b[4];
		uint32_t i;
		for (i = 0; i < in->dsr_n; ++i) {
			bo_hex(in->dsr_hex + 8 * i, 4, b);
			p->recovery.crcs[i] = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
		}
		p->recovery.match = in->dsr_m;
		p->recovery.from = in->dsr_from;
		p->recovery.n = in->dsr_n;
		p->recovery.valid = 1;
	}
	/* the host's setup of the next game (GS:4010-4066) */
	if ((in->has & BO_HAS_MATCH_SETUP) && from_host) {
		const BoMatchSetup *st = &in->match_setup;
		if (!st->players[s->local_slot].present) {
			say(s, "bo_session: the host's setup has no player on our port; ignored", 0);
		} else if (st->game == next_game(s) && s->setup.game != st->game) {
			Line l = {{0}, 0};
			const BoRestore *r = &st->restore;
			if (s->env.decide) {
				const BoStageDecision d = s->env.decide(s->env.ctx, st->game);
				if (d.applies && !d.wait &&
				    (d.stage != st->stage ||
				     (d.asl != st->asl && !((st->asl & 0x80 || !(st->asl & 0x1F00)) && (d.asl & 0xFF) == st->asl))))
					say(s, "bo_session: the host set up another stage than the ranked game setup decided", 0);
			}
			s->setup = *st;
			note_stage(s, st->stage);
			ls(&l, "bo_session: game ");
			lu(&l, st->game);
			ls(&l, " setup from the host: stage ");
			lx(&l, st->stage, 0);
			if (r->valid && r->checksum == 0) {
				ls(&l, ", the desynced game again from its start");
			} else if (r->valid) {
				/* the host's restart: from a frame our record has, with the same checksum and values */
				const BoFrameRec *rec = &s->rec[r->frame % BO_REC_RING];
				BoRestore mine;
				bo_restore_of(rec, st, &mine);
				ls(&l, ", the desynced game again from frame ");
				lu(&l, r->frame);
				ls(&l, rec->frame == (int32_t)r->frame && rec->checksum == r->checksum && same_restore(&mine, r) ?
					   " (the same here)" : ", which our record of it does not match");
			}
			emit(s, &l);
		}
	}
	if ((in->has & BO_HAS_SEED) && from_host) {
		p->session_seed = in->seed;
		s->session_seed = in->seed;
		s->have_seed = 1;
	}
	if (in->has & BO_HAS_PORTS)
		p->match_ports = in->ports;
	if (in->has & BO_HAS_SYNC) {
		p->sync = in->sync;
		p->sync_valid = 1;
	}
	if (in->has & BO_HAS_TASKS) {
		if (read_tasks(in, &p->task_order) == 0)
			p->task_order_valid = 1;
		else
			say(s, "bo_session: the host's task order did not fit", 0);
	}
	if ((in->has & BO_HAS_HOLDS) && p->at_s && p->match_index == s->match_index) {
		memcpy(p->holds, in->holds, sizeof(p->holds));
		p->holds_valid = 1;
		p->holds_until = in->holds_until;
		p->cd_ahead = in->cd_ahead;
	}
	if (first)
		say(s, "bo_session: peer heard: ", p->name);
	if (s->phase == BO_PH_CONNECTING)
		s->phase = BO_PH_CONNECTED; /* GS:4122-4135 */
	decide_setup(s);
}

/* A GekkoNet message from the peer: the connect handshake from the countdown on, then the match */
static void on_gekko(BoSession *s, const uint8_t *d, uint32_t n, uint64_t now)
{
	BoGekkoMsg m;
	if (!s->gekko)
		return;
	if (bo_gekko_decode(d, n, &m) != 0) {
		++s->run.decode_errors;
		return;
	}
	{
		int32_t f = s->run.remote_have;
		bo_ls_on_msg(&s->run, &m, now_ms(s, now));
		for (++f; f <= s->run.remote_have; ++f) {
			s->seen_us[f % BO_PACE_RING] = (uint32_t)now;
			if (s->phase == BO_PH_RUNNING && f <= s->pass_frame)
				s->late_us[f % BO_PACE_RING] = (int32_t)((uint32_t)now - s->top_us[f % BO_PACE_RING]);
		}
	}
}

/* A pong (GS:4523-4545, PeerData::PongFilter) */
static void on_pong(BoSession *s, const uint8_t *d, uint64_t now)
{
	BoRtt *r = &s->peer.rtt;
	const uint64_t sent = bo_pong_time(d);
	int burst, got = 0;
	int32_t x, out = 0;
	if (sent > now || now - sent > (uint64_t)MAX_RTT_US)
		return;
	x = (int32_t)(now - sent);
	burst = r->has_last && now - r->last_at < PONG_BURST_US;
	if (r->pending >= 0 && !(r->pending_burst || burst)) {
		out = r->pending;
		got = 1;
	}
	r->pending = x;
	r->pending_burst = (uint8_t)burst;
	r->last_at = now;
	r->has_last = 1;
	if (got) {
		r->rtt_us = r->rtt_us < 0 ? out : (4 * r->rtt_us + out) / 5;
		if (r->samples < BO_LINK_SAMPLES)
			r->first[r->samples] = out;
		r->last[r->samples % BO_LINK_SAMPLES] = out;
		++r->samples;
	}
}

/* the middle one, or the one that a quarter of them are above */
static int32_t median(const BoRtt *r, const int32_t *of, int high)
{
	const uint32_t n = r->samples < BO_LINK_SAMPLES ? r->samples : BO_LINK_SAMPLES;
	int32_t v[BO_LINK_SAMPLES];
	uint32_t i, j;
	for (i = 0; i < n; ++i) {
		const int32_t x = of[i];
		for (j = i; j > 0 && v[j - 1] > x; --j)
			v[j] = v[j - 1];
		v[j] = x;
	}
	if (high)
		return v[n * 5 / 8];
	return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

int32_t bo_session_link_us(const BoSession *s, uint32_t *samples)
{
	*samples = s->peer.left ? 0 : s->peer.rtt.samples;
	return *samples ? median(&s->peer.rtt, s->peer.rtt.first, 0) : -1;
}

/* The round trip that a match's input delay is for: the sixth of the last eight. (One pong that a load held up for
 * 0.8 s put 160 ms onto the smoothed one on a LAN, and the match got two frames of delay and a lead of 6 for it.) */
static int32_t usual_rtt(const BoPeer *p)
{
	/* at most MAX_RTT_MS; a player that left counts 0 (GS:13053-13057, 12735-12742) */
	const int32_t us = p->left || !p->rtt.samples ? 0 : median(&p->rtt, p->rtt.last, 1);
	return us > MAX_RTT_US ? MAX_RTT_US : us;
}

/* The one its start is timed with: the smoothed one, unless such a pong is in it. */
static int32_t start_rtt(const BoPeer *p)
{
	const int32_t usual = usual_rtt(p);
	return p->rtt.rtt_us < 2 * usual ? p->rtt.rtt_us : usual;
}

void bo_session_recv(BoSession *s, uint32_t ip, uint16_t port, const uint8_t *data, uint32_t len,
		     uint64_t now)
{
	BoPeer *p = &s->peer;
	int known;
	if (len == 0)
		return;
	/* NetThread GS:4420-4520: only control datagrams may come from an address not the peer's */
	known = p->confirmed && p->ip == ip && p->port == port && !p->left;
	if (known) {
		p->last_packet = now;
		p->have_packet = 1;
	}
	switch (data[0]) {
	case BO_DG_GEKKO:
		if (known)
			on_gekko(s, data + 1, len - 1, now);
		break;
	case BO_DG_BUNDLE:
		if (known && s->gekko) {
			BoBytes msgs[BO_BUNDLE_MAX_MSGS];
			const int k = bo_bundle_split(data, len, msgs);
			int i;
			for (i = 0; i < k; ++i)
				on_gekko(s, msgs[i].p, msgs[i].n, now);
		}
		break;
	case BO_DG_CONTROL:
		if (len - 1 <= BO_CONTROL_MAX)
			handle_control(s, (const char *)data + 1, len - 1, ip, port, now);
		break;
	case BO_DG_PIECE: {
		/* Deviation: ControlReassembler keeps one message in progress per address (a piece of
		 * another id restarts it); keyed here by address and id, so the pieces of two messages
		 * that interleave (reordering, a new state while the last is in flight) both complete.
		 * The id goes above the address's bits (one peer address per session: no collision). */
		const uint8_t *text;
		const uint64_t id = len >= 5 ? (uint64_t)(data[1] | (uint32_t)data[2] << 8 | (uint32_t)data[3] << 16 |
							  (uint32_t)data[4] << 24) : 0;
		const uint32_t n = bo_reasm_add(&s->reasm, ((uint64_t)ip << 16 | port) ^ (id << 32), data, len, &text);
		if (n)
			handle_control(s, (const char *)text, n, ip, port, now);
		break;
	}
	case BO_DG_PACE:
		if (len == BO_PACE_SIZE && known)
			on_pace(s, data);
		break;
	case BO_DG_PING:
		/* Not one that may have lain here while we loaded: Brawl Online takes our answer's time for the link's, and one
		 * late answer gave its player up to 4 more frames of input delay for a whole match (PeerData::PongFilter only
		 * leaves out answers that come together). Nor right after it: a Wii takes in four datagrams at a time, the
		 * others come with the next passes. */
		if (len == BO_PING_SIZE && known && now >= s->answer_from && now - s->polled_at < PONG_BURST_US) {
			memcpy(s->dgram, data, BO_PING_SIZE);
			s->dgram[0] = BO_DG_PONG;
			s->env.send(s->env.ctx, ip, port, s->dgram, BO_PING_SIZE);
		}
		break;
	case BO_DG_PONG:
		if (len == BO_PING_SIZE && known)
			on_pong(s, data, now);
		break;
	default:
		break; /* 'K' (IPv6) and 'S' (suggestions): not advertised */
	}
}

/* ---- the session's end of a match: EndRunning GS:5566-5837, the parts a Wii has */

/* ReadSessionByte (GS:5278-5282): a byte of PPOnline's SESSION (0 without PPOnline) */
static uint8_t session_byte(const BoSession *s, uint32_t off)
{
	const BoGuest *g = &s->env.mem.r;
	const uint8_t *p = g->session ? g->ptr(g->ctx, g->session + off, 1) : 0;
	return p ? *p : 0;
}

static void end_running(BoSession *s, const char *reason)
{
	BoPeer *p = &s->peer;
	const int seen = p->seen && !p->left, desync = !strcmp(reason, "desync"), quit = !strcmp(reason, "quit"),
		  game_set = !strcmp(reason, "game set");
	int runback = 0, pi;
	Line l = {{0}, 0};
	/* the game's result (GameResult, ReadGameResult GS:5330-5411 for a 1v1): reported (result_seq)
	 * for a quit, a game set and a desync of Ranked's */
	BoGameResult res;
	int report = 0;
	uint32_t dmg[4], stk[4];
	uint8_t winner = 0xFF;
	if (s->env.mirror && s->phase == BO_PH_RUNNING)
		s->env.mirror(s->env.ctx, BO_MIRROR_END, -1, reason);
	memset(&res, 0, sizeof(res));
	res.quitter = res.winner = 0xFF;
	res.game = next_game(s);
	res.stage = s->setup.stage;
	res.asl = s->setup.asl;
	res.frames = bo_frame_counter(&s->env.mem);
	if (quit || game_set) {
		winner = bo_game_winner(&s->env.mem, s->match_ports, s->sd_stage, dmg, stk);
		for (pi = 0; pi < 2; ++pi) {
			if (!(s->match_ports & (1u << pi)))
				continue;
			res.present[pi] = 1;
			res.stocks[pi] = (int32_t)stk[pi];
			res.damage[pi] = dmg[pi];
			res.char_kind[pi] = s->setup.players[pi].kind;
		}
	}
	if (quit) {
		/* GS:5662-5701: a quit that ended the match for everyone: who quit and whether with L+R+Y,
		 * from the state both machines ended on (the game wrote it from the session's inputs). Ranked
		 * (SetQuitLoses): the quitter lost the game. Otherwise not counted (no winner, the stage
		 * pickers kept); a runback sets the next game up as this one again, below. */
		const uint8_t by = session_byte(s, SESSION_QUIT_BY);
		if (by >= 1 && by <= 4 && (s->match_ports & (1u << (by - 1)))) {
			Line q = {{0}, 0};
			const int rb = session_byte(s, SESSION_QUIT_RUNBACK) != 0;
			res.quitter = (uint8_t)(by - 1);
			res.end = rb ? BO_END_RUNBACK : BO_END_QUIT;
			report = 1;
			if (s->cfg.ranked && s->match_ports == 0x3) {
				res.end = BO_END_QUIT;
				res.winner = (uint8_t)(res.quitter ^ 1);
				res.pickers = (uint8_t)(1u << res.quitter);
				s->last_winner = res.winner;
				s->last_pickers = res.pickers;
			} else {
				runback = rb && s->setup.game != 0;
			}
			ls(&q, "bo_session: game ");
			lu(&q, next_game(s));
			ls(&q, " quit by P");
			lu(&q, by);
			ls(&q, rb ? " with L+R+Y (runback)" : "");
			ls(&q, res.winner < 2 ? ": the other player wins it" : runback ? ": the same match again" : ": not counted");
			emit(s, &q);
		}
	}
	if (game_set) {
		/* the winner, and the loser picks the next stage (both after a draw): GS:5704-5722 */
		Line w = {{0}, 0};
		s->last_winner = winner;
		s->last_pickers = (uint8_t)(s->last_winner == 0xFE ? s->match_ports : s->match_ports & ~(1u << s->last_winner));
		res.winner = s->last_winner;
		res.pickers = s->last_pickers;
		report = 1;
		ls(&w, "bo_session: game ");
		lu(&w, next_game(s));
		ls(&w, " winner ");
		lu(&w, s->last_winner);
		ls(&w, ", stage pickers ");
		lx(&w, s->last_pickers, 0);
		emit(s, &w);
	}
	if (s->phase == BO_PH_RUNNING && !strcmp(reason, "game set")) {
		/* PadsKeepLocalAfterEnd: the last pads with every player standing still, ours live */
		uint32_t port;
		memcpy(s->still, s->pads, sizeof(s->still));
		for (port = 0; port < 4; ++port) {
			memset(s->still + port * BO_PAD_SIZE, 0, 0x18);
			memset(s->still + port * BO_PAD_SIZE + 0x30, 0, 6);
		}
		s->after_end = 1;
	}
	if (s->phase == BO_PH_RUNNING) {
		Line r = {{0}, 0};
		ls(&r, "bo_session: the running match: ");
		lu(&r, s->run_frames);
		ls(&r, " frames, waited for the peer ");
		lu(&r, s->run_waits);
		ls(&r, " times (");
		lu(&r, s->wait_ms_total);
		ls(&r, " ms, longest ");
		lu(&r, s->wait_ms_max);
		ls(&r, " ms); checksums compared ");
		lu(&r, s->run.health_compared);
		ls(&r, "; inputs in ");
		lu(&r, s->run.inputs_in);
		ls(&r, ", sent ");
		lu(&r, s->run.inputs_sent);
		ls(&r, " (");
		lu(&r, s->run.inputs_resent);
		ls(&r, " repeats), ping ");
		lu(&r, (uint32_t)s->run.rtt_ms);
		ls(&r, " ms");
		if (s->timer_raised) {
			ls(&r, "; overtime ");
			lu(&r, s->timer_raised);
			ls(&r, " times");
		}
		emit(s, &r);
		{
			/* what the players saw, and how much of the peer's input was in hand (docs/
			 * PPONLINE_ON_WII.md "The Wii's waits"): a wait within a frame's idle time shows
			 * nothing; a pass over 1.5 frames showed a frame twice */
			static const char *const wait_names[5] = {"up to 2 ms ", ", 8 ms ", ", 1 frame ", ", 2 frames ", ", longer "};
			Line t = {{0}, 0}, a = {{0}, 0};
			int i;
			ls(&t, "bo_session: frames shown twice or more ");
			lu(&t, s->frames_lost);
			ls(&t, " (loop passes over 1.5 frames ");
			lu(&t, s->long_passes);
			ls(&t, ", longest pass ");
			lu(&t, s->pass_max_ms);
			ls(&t, " ms); waits ");
			for (i = 0; i < 5; ++i) {
				ls(&t, wait_names[i]);
				lu(&t, s->wait_hist[i]);
			}
			ls(&t, "; passes late on our own ");
			lu(&t, s->own_late);
			ls(&t, " (time of ");
			lu(&t, s->given_up);
			ls(&t, " frames given up)");
			ls(&t, s->behind ? ", saying behind" : ", not behind");
			emit(s, &t);
			ls(&a, "bo_session: the peer's input when a frame ran: none spare ");
			lu(&a, s->spare_hist[0]);
			ls(&a, ", 1 frame spare ");
			lu(&a, s->spare_hist[1]);
			ls(&a, ", 2 or more ");
			lu(&a, s->spare_hist[2]);
			ls(&a, "; the peer's frame advantage ");
			if (s->run.adv_n) {
				const int32_t c = s->run.adv_sum * 100 / (int32_t)s->run.adv_n; /* hundredths */
				const uint32_t u = c < 0 ? 0u - (uint32_t)c : (uint32_t)c;
				ld(&a, s->run.adv_min);
				ls(&a, "..");
				ld(&a, s->run.adv_max);
				ls(&a, c < 0 ? ", mean -" : ", mean +");
				lu(&a, u / 100);
				ls(&a, u % 100 < 10 ? ".0" : ".");
				lu(&a, u % 100);
				ls(&a, " over ");
				lu(&a, s->run.adv_n);
				ls(&a, " acks");
			} else {
				ls(&a, "none came");
			}
			emit(s, &a);
			if (s->cfg.rollback) {
				Line b = {{0}, 0};
				ls(&b, "bo_session: rollback: frames guessed ");
				lu(&b, s->guessed);
				ls(&b, ", went back ");
				lu(&b, s->rollbacks);
				ls(&b, " times (at most ");
				lu(&b, s->deepest);
				ls(&b, " frames), frames run again ");
				lu(&b, s->reruns);
				ls(&b, ", of the sure ones different ");
				lu(&b, s->redo_differ);
				ls(&b, "; input delay ");
				lu(&b, (uint32_t)s->run.delay);
				ls(&b, " at the end, held back ");
				lu(&b, s->held_us / 1000u);
				ls(&b, " ms");
				if (s->paced) {
					ls(&b, ", pace packets ");
					lu(&b, s->pace_in);
				}
				ls(&b, s->run.guesses ? "" : "; off at the end");
				emit(s, &b);
			}
		}
	}
	/* GS:5734-5778: a desync. The session's last allowed (SetDesyncLimit): the game is cancelled.
	 * Else, where the game starts again (SetDesyncRecovery), our checksums of the last confirmed
	 * frames, sent with every state message until the next game starts, and the setup it repeats. */
	s->recovery_pending = 0;
	s->session_desyncs += (uint32_t)desync;
	s->desync_cancelled = (uint8_t)(desync && s->cfg.ranked && s->session_desyncs >= BO_DESYNC_LIMIT);
	if (desync && s->cfg.ranked) {
		Line d = {{0}, 0};
		res.end = BO_END_DESYNC;
		res.cancelled = s->desync_cancelled;
		report = 1;
		ls(&d, "bo_session: game ");
		lu(&d, next_game(s));
		if (s->desync_cancelled) {
			ls(&d, " desynced, the session's desync ");
			lu(&d, s->session_desyncs);
			ls(&d, ": cancelled");
		} else {
			BoRecovery *rl = &s->recovery;
			const int32_t last = s->run.frame - 1 - MAX_ROLLBACK_FRAMES - 1;
			int32_t f;
			rl->valid = 1;
			rl->match = s->match_index;
			rl->from = last - BO_RECOVERY_WINDOW + 1 < 0 ? 0 : (uint32_t)(last - BO_RECOVERY_WINDOW + 1);
			rl->n = 0;
			for (f = (int32_t)rl->from; f <= last; ++f) {
				const BoFrameRec *rec = &s->rec[(uint32_t)f % BO_REC_RING];
				rl->crcs[rl->n++] = rec->frame == f ? rec->checksum : 0;
			}
			s->recovery_setup = s->setup;
			s->recovery_pending = 1;
			ls(&d, " desynced: it starts again from the last frame both agree on (ours: ");
			if (rl->n) {
				ls(&d, "frames ");
				lu(&d, rl->from);
				ls(&d, "-");
				lu(&d, (uint32_t)last);
			} else {
				ls(&d, "no frame");
			}
			ls(&d, ")");
		}
		emit(s, &d);
	}
	if (report) {
		s->result = res;
		++s->result_seq;
	}
	s->gekko = 0; /* DestroyGekko */
	s->behind = 0; /* GS:5611 */
	s->pads_valid = s->after_end; /* PadsClearCurrent, unless our controller plays on */
	s->desync_end = 0; /* (one of this match's last frame would end the next) */
	copy_str(s->end_reason, sizeof(s->end_reason), reason);
	ls(&l, "bo_session: session ended at game frame ");
	lu(&l, bo_frame_counter(&s->env.mem));
	ls(&l, " (");
	ls(&l, reason);
	ls(&l, ")");
	emit(s, &l);
	p->at_s = p->applied = p->at_start = p->go = 0;
	p->sync_valid = 0;
	p->task_order_valid = 0;
	p->match_ports = 0;
	p->hold_valid = p->holds_valid = 0;
	p->hold_after = 0;
	p->holds_until = 0;
	p->cd_ok = 0;
	p->cd_ahead = 0;
	s->phase = seen && !s->peer_left ? BO_PH_CONNECTED : BO_PH_ENDED;
	s->at_s = s->applied = s->at_start = s->go = 0;
	s->armed = 0;
	s->holds_valid = 0;
	s->holds_until = 0;
	s->did_frame0 = 0;
	s->sync_valid = 0;
	s->has_start_at = s->has_countdown_at = 0;
	s->waiting_init = 0;
	++s->match_index;
	s->await_scene_exit = 1;
	if (runback) {
		/* GS:5820-5830: every machine sets it up itself from the same setup (the host's copy is
		 * then the same and is not taken again, handle_control): the game goes from the match
		 * straight into this one (PPOnline's afterMatch sees SESSION MATCH_READY for the next game).
		 * New seeds as for any match (MatchSeeds of the next match index). */
		Line r = {{0}, 0};
		s->setup.game = next_game(s);
		note_stage(s, s->setup.stage);
		ls(&r, "bo_session: game ");
		lu(&r, s->setup.game);
		ls(&r, " setup: the last game again (runback), stage ");
		lx(&r, s->setup.stage, 0);
		emit(s, &r);
	}
	s->match_ports = 0;
}

/* The Wii never rolls back: a frame waits for the remote's input, so our delay must cover the
 * one-way trip (bo_lockstep.h). Half the round trip to the nearest frame, never under Brawl Online's
 * 2. At 45 ms that is 2; at 132 ms, 4: delay 2 there showed ~2 frames a second twice, waiting for the
 * remote's input, and 4 none. */
/* The frames our input waits (delay) and the frames the Dolphin is steered ahead of us (lead): the
 * Dolphin rolls back for our late inputs, so we need not wait for its: together about the round trip
 * in frames less one (at least 2), the lead taking up to BO_LEAD_MAX of it (Brawl Online rolls back
 * at most MAX_ROLLBACK_FRAMES, 7). Measured against a Dolphin (test latency, 2026-12-23): LAN, delay 0
 * lead 2, no waits, 1 rollback a game; ~130 ms, delay 1 lead 6, no waits, rollbacks 4 frames deep. */
void bo_auto_lead(int32_t rtt_us, int *delay, int *lead)
{
	int cover = rtt_us < 0 ? 2 : (int)(((uint32_t)rtt_us + FRAME_US / 2u) / FRAME_US) - 1;
	if (cover < 2)
		cover = 2;
	*lead = cover > BO_LEAD_MAX ? BO_LEAD_MAX : cover;
	*delay = cover - *lead > BO_LS_MAX_DELAY ? BO_LS_MAX_DELAY : cover - *lead;
}

/* When we can correct ourselves too, there is no lead: ahead of us the PC gets every input of ours too late, even on a
 * LAN. Our own input waits instead: a frame on a LAN (46 ms from the controller to the TV, offline takes 59), one more
 * from about 15 ms each way on, and so on. Corrections of the PC in a minute, by the way from one to the other:
 *            10 ms  15 ms  20 ms  25 ms  30 ms  40 ms  50 ms
 *   1 frame      4     85    217    289    388    338    352
 *   2 frames     0      0      7      5    315    305    378
 *   3 frames     0      1      0      4     21      1    357
 * and with a lead of 3 beside the first one 182 to 391 (test_rollback.h's PC; on a Wii 0 to 4 on a LAN with one frame,
 * 33 to 328 with a lead of 2 and none). A Wii measures the round trip about 20 ms too long: both sides answer at their
 * next loop top. The match adds a frame when the PC's inputs come too late after all (pace_window). */
int bo_share_delay(int32_t rtt_us)
{
	const int d = rtt_us < 50000 ? 1 : 1 + (rtt_us - 10000) / 40000;
	return d > BO_LS_MAX_DELAY ? BO_LS_MAX_DELAY : d;
}

int bo_auto_delay(int32_t rtt_us)
{
	int d;
	if (rtt_us < 0)
		return 2;
	d = (int)(((uint32_t)rtt_us / 2u + FRAME_US / 2u) / FRAME_US);
	return d < 2 ? 2 : d > BO_LS_MAX_DELAY ? BO_LS_MAX_DELAY : d;
}

/* Two Wiis that roll back: the whole frames of the one-way trip, and the match raises it if the inputs
 * then come too late (pace_act). The round trip is measured with each side answering at its next loop
 * top, half a frame later on average: that frame is not the network's. On a LAN the delay is 0. */
int bo_rollback_delay(int32_t rtt_us)
{
	const int d = rtt_us < (int32_t)FRAME_US ? 0 : (int)(((uint32_t)rtt_us - FRAME_US) / 2 / FRAME_US);
	return d > BO_LS_MAX_DELAY ? BO_LS_MAX_DELAY : d;
}

static void fail(BoSession *s, const char *why, int end)
{
	copy_str(s->error, sizeof(s->error), why);
	say(s, "bo_session: ", why);
	if (end)
		end_running(s, s->error);
	s->phase = BO_PH_ERROR;
}

/* GS:12521-12547, 13058-13082: the peer left during a match. Where the game set (or quit) was already certain, the
 * match ends with its result, as the peer's did: a PC leaves as soon as its own last frames are through (bug #267). */
static void end_peer_left(BoSession *s)
{
	const int over = s->phase == BO_PH_RUNNING && s->game_set_frame >= 0 && s->run.sure > s->game_set_frame;
	end_running(s, !over ? s->peer_left_reason : s->game_set_quit ? "quit" : "game set");
	s->phase = BO_PH_ENDED;
	s->disconnected = 1;
	s->after_end = s->pads_valid = 0;
	copy_str(s->error, sizeof(s->error), s->peer_left_reason);
}

/* ---- the network duties (NetThread's, GS:4542-4703) */

void bo_session_poll(BoSession *s, uint64_t now)
{
	BoPeer *p = &s->peer;
	if (now - s->polled_at >= PONG_BURST_US)
		s->answer_from = now + 2 * PONG_BURST_US;
	s->polled_at = now;
	/* silence: outside a match GekkoNet is not running and a peer silent for 7.2 s is gone, unless
	 * its datagrams still come (GS:4544-4600) */
	if (p->seen && !p->left && !s->gekko && now - p->last_heard > s->silence_us) {
		if (p->have_packet && now - p->last_packet <= s->silence_us) {
			if (!p->kept_by_datagrams) {
				p->kept_by_datagrams = 1;
				say(s, "bo_session: no whole message from the peer, but its datagrams come: still waiting on it", 0);
			}
		} else {
			on_peer_left(s, "peer timed out");
		}
	}
	/* never heard (GS:4606-4643) */
	if (s->phase == BO_PH_CONNECTING && now - s->connecting_since > (s->cfg.never_heard_us ? s->cfg.never_heard_us : NEVER_HEARD_US) &&
	    !p->seen && !p->left) {
		fail(s, s->cfg.host ? "never heard from P2" : "never heard from P1", 0);
		send_leave(s, s->error, 0);
	}
	if (s->peer_left && (s->phase == BO_PH_CONNECTED || s->phase == BO_PH_CONNECTING)) {
		s->phase = BO_PH_ENDED;
		s->disconnected = 1;
		s->after_end = s->pads_valid = 0; /* (left during "GAME!") */
		copy_str(s->error, sizeof(s->error), s->peer_left_reason);
	}
	/* the state every 50 ms; a session in Error tells the peer (GS:4661-4678) */
	if (!s->ticked || now - s->last_state >= STATE_TICK_US) {
		s->ticked = 1;
		s->last_state = now;
		send_state(s, now, 1);
		if (s->phase == BO_PH_ERROR) {
			if (!s->leave_sent) {
				say(s, "bo_session: leaving the session: ", s->error);
				send_leave(s, s->error, 0);
			}
			s->disconnected = 1;
		}
	}
	/* pings (GS:4692-4702) */
	if (!s->pinged || now - s->last_ping >= (s->phase == BO_PH_RUNNING ? PING_RUNNING_US : PING_US)) {
		uint8_t ping[BO_PING_SIZE];
		s->pinged = 1;
		s->last_ping = now;
		bo_ping(ping, now);
		if (!p->left)
			send_peer(s, ping, BO_PING_SIZE);
	}
	/* GekkoNet: its connect handshake (PumpGekkoInCountdown GS:8158-8184, the start barrier's
	 * update), then the running match's messages and its silence timeout (GekkoPlayerDisconnected,
	 * GS:7098-7139) */
	if (s->gekko) {
		const int st = bo_ls_poll(&s->run, now_ms(s, now));
		flush_gekko(s);
		if (st == BO_LS_DISCONNECTED && s->phase == BO_PH_RUNNING && !p->left)
			on_peer_left(s, s->run.drop_reason);
	}
}

/* ---- the match start: ApplyMatchStart GS:11682-11797 */

static void pin_substage(BoSession *s, uint32_t seed0, int file_load)
{
	int late = 0;
	const int sub = bo_pin_substage(&s->env.mem, seed0, file_load, &late);
	if (sub >= 0) {
		Line l = {{0}, 0};
		ls(&l, "bo_session: substage ");
		lu(&l, (uint32_t)sub);
		ls(&l, file_load ? " at the stage file's load" : "");
		ls(&l, late ? " (P+ had picked another one)" : "");
		emit(s, &l);
	}
}

static void write_u32(BoSession *s, uint32_t addr, uint32_t v)
{
	uint8_t *w = s->env.mem.w ? s->env.mem.w(s->env.mem.r.ctx, addr, 4) : 0;
	if (!w)
		return;
	w[0] = (uint8_t)(v >> 24);
	w[1] = (uint8_t)(v >> 16);
	w[2] = (uint8_t)(v >> 8);
	w[3] = (uint8_t)v;
}

static int match_start(BoSession *s, uint64_t now)
{
	const BoMem *m = &s->env.mem;
	uint32_t seeds[3];
	int moved;
	Line l = {{0}, 0};
	if (!is_host(s)) {
		/* the joiner waits for the host's init block of this match, 60 s (GS:11691-11712) */
		if (!(s->peer.has_init && s->peer.init_match == s->match_index)) {
			if (!s->waiting_init) {
				s->waiting_init = 1;
				s->init_wait_since = now;
				say(s, "bo_session: waiting for the host's match setup", 0);
			}
			if (now - s->init_wait_since > WAIT_US) {
				s->waiting_init = 0;
				fail(s, "the host's match setup never arrived", 0);
				return MS_ERROR;
			}
			return MS_WAIT;
		}
	}
	s->waiting_init = 0;
	/* deviation (S3_DESIGN section 2): a 4:3 screen byte refuses the match, before any write */
	if (!s->cfg.pin_screen) {
		const int b = bo_screen_setting(m);
		if (b >= 0 && (b & 0xC0) != 0xC0) {
			Line e = {{0}, 0};
			ls_raw(&e, "the screen setting is not 16:9 (");
			lx_raw(&e, (uint32_t)b, 0);
			ls_raw(&e, "): set the Wii to 16:9");
			fail(s, e.b, 0);
			return MS_ERROR;
		}
	}
	bo_match_seeds(s->session_seed, s->match_index, seeds);
	if (is_host(s)) {
		pin_substage(s, seeds[0], 0);
		s->has_init = bo_init_block(m, s->init_block) == 0;
		s->init_match = s->match_index;
	} else {
		uint8_t mine[BO_INIT_BLOCK_SIZE], merged[BO_INIT_BLOCK_SIZE];
		if (bo_init_block(m, mine) == 0) {
			if (bo_merge_init_block(mine, s->peer.init_block, merged))
				say(s, "bo_session: the host's match init block differs beyond the stage variant; kept ours", 0);
			if (memcmp(merged, mine, BO_INIT_BLOCK_SIZE) != 0) {
				bo_write_init_block(m, merged);
				say(s, "bo_session: joiner took the host's match init block", 0);
			}
		}
		pin_substage(s, seeds[0], 0);
	}
	if (s->cfg.pin_screen) {
		if (s->env.pin)
			s->env.pin(s->env.ctx);
		bo_pin_screen(m);
	}
	bo_write_seeds(m, seeds);
	write_u32(s, BO_OBJECT_SERIAL_COUNTER, BO_SERIAL_COUNTER_START);
	moved = bo_move_task_ids(m, BO_SERIAL_COUNTER_START, s->env.scratch, s->env.scratch_words);
	if (moved == BO_RELINK_REFUSED)
		say(s, "bo_session: task id move refused (nothing written)", 0);
	s->did_frame0 = 1;
	ls(&l, "bo_session: match ");
	lu(&l, s->match_index);
	ls(&l, " RNG seeded (");
	lx(&l, seeds[0], 8);
	ls(&l, " ");
	lx(&l, seeds[1], 8);
	ls(&l, " ");
	lx(&l, seeds[2], 8);
	ls(&l, ")");
	emit(s, &l);
	return MS_DONE;
}

/* ---- the barrier: entry GS:12850-12940, the wait GS:12946-13110 */

static int barrier_entry(BoSession *s, uint64_t now)
{
	const BoMem *m = &s->env.mem;
	const int host = is_host(s);
	const uint8_t *pad;
	Line l = {{0}, 0};
	s->setup_key_len = bo_setup_key(&m->r, s->setup_key, BO_SETUP_KEY_MAX);
	s->setup_hash =
	    s->setup_key_len ? bo_setup_hash(s->setup_key, s->setup_key_len, START_FRAME, BO_SETUP_COUNTDOWN_VERSION) : 0;
	/* only the host's order is ever sent (the joiner's TaskOrderNames is unused upstream) */
	if (host && bo_task_order_names(m, &s->task_order) != 0) {
		fail(s, "our task order is too large for a message", 1); /* deviation: upstream sends it, the peer refuses it */
		return -1;
	}
	s->match_ports = 0x3; /* unported 1v1 */
	if (host) {
		bo_read_sync(m, &s->sync);
		s->sync_valid = 1;
	}
	pad = m->r.ptr(m->r.ctx, BO_PAD_STATUS + (uint32_t)(s->cfg.local_pad & 7) * BO_PAD_SIZE, BO_PAD_SIZE);
	s->hold = pad ? bo_sample_hold(pad) : 0;
	s->holds_valid = 0;
	s->holds_until = 0;
	/* a desynced game played again has started: its checksums are no longer needed (GS:12933) */
	{
		const int restart = s->recovery_pending;
		s->recovery_pending = 0;
		s->peer.recovery.valid = 0;
		if (!restart)
			s->rollback_failed = 0;
	}
	s->at_s = 1;
	s->applied = (uint8_t)host;
	s->barrier_host_left = (uint8_t)host;
	s->barrier_since = now;
	s->phase = BO_PH_BARRIER;
	s->armed = !s->rollback_failed && s->cfg.rollback && s->env.save && s->env.load &&
		   (!s->env.arm || s->env.arm(s->env.ctx));
	if (s->rollback_failed && s->cfg.rollback)
		say(s, "bo_session: rollback off for the restarted game (could not go back in the last one)", 0);
	send_state(s, now, 0);
	ls(&l, "bo_session: at the barrier (P");
	lu(&l, s->local_slot + 1u);
	ls(&l, ", holding ");
	lx(&l, s->hold, 4);
	ls(&l, ", setup ");
	lx(&l, s->setup_hash, 16);
	ls(&l, ")");
	emit(s, &l);
	return 0;
}

static int barrier(BoSession *s, uint64_t now)
{
	const BoMem *m = &s->env.mem;
	BoPeer *p = &s->peer;
	BoPeer *hp = host_peer(s);
	Line d = {{0}, 0};
	int all_applied = 1, proceed;

	if (!p->left) {
		if (p->at_s && p->setup_hash && s->setup_hash && p->setup_hash != s->setup_hash) {
			ls_raw(&d, "match setup differs (local ");
			lx_raw(&d, s->setup_hash, 16);
			ls_raw(&d, ", peer ");
			lx_raw(&d, p->setup_hash, 16);
			ls_raw(&d, ")");
		}
		all_applied = p->at_s && p->applied;
	}
	if (!d.n && is_host(s) != s->barrier_host_left)
		ls_raw(&d, "the host left before the match started");
	if (!d.n && hp && !s->applied && hp->at_s && hp->sync_valid && hp->match_ports != s->match_ports) {
		ls_raw(&d, "the match's ports differ (local ");
		lx_raw(&d, s->match_ports, 0);
		ls_raw(&d, ", host ");
		lx_raw(&d, hp->match_ports, 0);
		ls_raw(&d, ")");
	}
	if (d.n) {
		fail(s, d.b, 1);
		return BO_RUN;
	}
	/* host: every port's countdown buttons once the peer's hold is in (GS:12999-13031) */
	if (is_host(s) && !s->holds_valid) {
		const int all_holds = p->left || (p->at_s && p->hold_valid);
		const int all_after = p->left || p->hold_after;
		uint16_t h[4] = {0, 0, 0, 0};
		int port;
		h[s->local_slot] = s->hold;
		if (!p->left)
			h[s->local_slot ^ 1] = p->hold;
		if (all_holds) {
			for (port = 0; port < 4; ++port)
				s->holds[port] = (s->match_ports >> port) & 1 ? (uint16_t)(h[port] & BO_HOLD_MASK) : 0;
			s->holds_valid = 1;
			s->holds_until = all_after ? BO_HOLDS_AFTER_UNTIL : 0;
			/* live countdown input stays off: this side does not take it (deviation, S3 scope) */
			send_state(s, now, 0);
		}
	}
	/* joiner: the host's values (GS:13033-13058) */
	if (hp && !s->applied && hp->at_s && hp->sync_valid && hp->holds_valid && hp->task_order_valid) {
		Line l = {{0}, 0};
		int port;
		uint32_t counter = 0;
		int32_t rtt;
		for (port = 0; port < 4; ++port)
			s->holds[port] = (uint16_t)(hp->holds[port] & BO_HOLD_MASK);
		s->holds_valid = 1;
		s->holds_until = hp->holds_until < BO_HOLDS_AFTER_MAX ? hp->holds_until : BO_HOLDS_AFTER_MAX;
		if (s->holds_until && hp->cd_ahead)
			say(s, "bo_session: the host turned on live countdown input: not supported here", 0);
		s->sync_flags = bo_write_sync(m, &hp->sync, s->env.scratch, s->env.scratch_words, &counter);
		s->task_counter = counter;
		s->relink_result = bo_apply_task_order(m, &hp->task_order, s->env.scratch, s->env.scratch_words);
		s->relinked = s->relink_result > 0 ? (uint32_t)s->relink_result : 0;
		ls(&l, "bo_session: joiner applied the host's sync block (task lists relinked: ");
		if (s->relink_result == BO_RELINK_REFUSED)
			ls(&l, "refused, nothing written");
		else if (s->relink_result < 0)
			ls(&l, "-1");
		else
			lu(&l, s->relinked);
		ls(&l, ")");
		emit(s, &l);
		s->applied = 1;
		send_state(s, now, 0);
		rtt = start_rtt(p);
		s->countdown_at = now + (uint32_t)(rtt / 2);
		s->has_countdown_at = 1;
	}
	if (s->peer_left) {
		end_peer_left(s);
		return BO_RUN;
	}
	proceed = is_host(s) ? all_applied : (s->applied && all_applied && s->has_countdown_at && now >= s->countdown_at);
	if (proceed) {
		s->phase = BO_PH_COUNTDOWN;
		s->gekko = 1; /* CreateGekko: its handshake runs in the countdown */
		{
			int delay = s->cfg.input_delay, lead = 0;
			Line l = {{0}, 0};
			/* a Peak+ Wii on the other side waits for inputs as we do: neither rolls back, so the
			 * whole ping is input delay on both, the same on both (no lead: it could not run ahead).
			 * Brawl Online's Dolphin always rolls back: it gets a lead where we cannot */
			const int both = s->peer.wii >= 2 && s->armed;
			if (delay < 0 && both)
				delay = bo_rollback_delay(usual_rtt(p));
			else if (delay < 0 && (s->cfg.no_lead || s->peer.wii))
				delay = bo_auto_delay(usual_rtt(p));
			else if (delay < 0 && s->armed)
				delay = bo_share_delay(usual_rtt(p));
			else if (delay < 0)
				bo_auto_lead(usual_rtt(p), &delay, &lead);
			if (s->cfg.test_local_delay > 0 && s->cfg.test_local_delay - 1 < delay) {
				const int total = s->cfg.no_lead || s->peer.wii || s->cfg.input_delay >= 0 ? delay : delay + lead;
				lead = s->cfg.test_lead != -128 ? s->cfg.test_lead : total - (s->cfg.test_local_delay - 1);
				delay = s->cfg.test_local_delay - 1;
			}
			bo_ls_init(&s->run, s->cfg.gekko_magic, delay, (uint32_t)s->silence_us / 1000u);
			s->run.adv_bias = lead;
			s->run.guesses = (uint8_t)(both || (s->armed && !s->peer.wii));
			s->wait_least = s->run.guesses ? delay : lead;
			s->paced = (uint8_t)both;
			ls(&l, "bo_session: input delay ");
			lu(&l, (uint32_t)delay);
			if (lead) {
				ls(&l, lead > 0 ? " lead +" : " lead -");
				lu(&l, (uint32_t)(lead > 0 ? lead : -lead));
			}
			ls(&l, s->cfg.input_delay >= 0 ? " (set), round trip " : " (auto), round trip ");
			lu(&l, (uint32_t)usual_rtt(p) / 1000u);
			ls(&l, " ms");
			if (s->run.guesses) {
				ls(&l, ", rollback up to ");
				lu(&l, s->cfg.rollback);
			}
			emit(s, &l);
		}
		bo_countdown_slots(s->match_ports, s->holds_valid, s->holds, s->pads);
		s->pads_valid = 1;
		say(s, "bo_session: barrier passed, countdown", 0);
		return BO_WAIT; /* upstream returns to the loop top, which runs the countdown's pass next */
	}
	if (now - s->barrier_since > WAIT_US) {
		fail(s, "barrier timed out", 1);
		return BO_RUN;
	}
	return BO_WAIT;
}

static int running(BoSession *s, uint64_t now);

/* ---- the countdown and the start barrier: GS:12576-12787 */

#define CATCH_UP_MAX 12   /* undrawn frames in a row: the 7 that Brawl Online's Dolphin runs ahead, and those it makes meanwhile */
#define CATCH_UP_EVERY 16 /* and one more after as many frames on time */

static int countdown(BoSession *s, uint64_t now)
{
	const BoMem *m = &s->env.mem;
	BoPeer *hp;
	uint32_t fc;
	int all_at_start, host, start, i;
	int32_t rtt;
	if (!bo_scene_melee(m)) {
		end_running(s, "left the match scene during the countdown");
		return BO_RUN;
	}
	fc = bo_frame_counter(m);
	bo_countdown_slots(s->match_ports, s->holds_valid, s->holds, s->pads);
	s->pads_valid = 1;
	if (s->phase == BO_PH_COUNTDOWN && fc + 1 < START_FRAME)
		return BO_RUN;
	if (s->phase == BO_PH_COUNTDOWN) {
		if (s->env.io_wait && s->env.io_wait(s->env.ctx))
			return BO_WAIT;
		s->at_start = 1;
		s->barrier_since = now;
		s->phase = BO_PH_START_BARRIER;
		send_state(s, now, 0);
		say(s, "bo_session: at the start barrier", 0);
	}
	all_at_start = s->peer.left || s->peer.at_start;
	rtt = start_rtt(&s->peer);
	host = is_host(s);
	if (host && !s->go && all_at_start && s->run.link.connected) {
		s->go = 1;
		send_state(s, now, 0);
		s->start_at = now + (uint32_t)(rtt / 2);
		s->has_start_at = 1;
	}
	hp = host_peer(s);
	start = host ? (s->go && s->has_start_at && now >= s->start_at) : (hp && hp->go && s->run.link.connected);
	if (start) {
		Line l = {{0}, 0};
		ls(&l, "bo_session: start barrier passed after ");
		lu(&l, (uint32_t)(now - s->barrier_since) / 1000u);
		ls(&l, " ms");
		s->phase = BO_PH_RUNNING;
		emit(s, &l);
		bo_ls_start(&s->run, now_ms(s, now));
		s->crc_done = -1;
		s->rerun = s->loose = s->pass_reran = 0;
		s->kept = s->final_n = 0;
		s->due = now;
		s->pace.window = s->peer_pace.window = s->pace_done = -1;
		s->pace_in = 0;
		s->hold_frame = s->delay_frame = -1;
		s->stall_window = 0;
		s->hold_left = s->held_us = s->slower_us = 0;
		s->followed = 0;
		s->follow_us = 0;
		s->follow_window = -1;
		s->refresh_calm = REFRESH_CALM;
		s->music = 0;
		s->short_windows = s->loose_windows = 0;
		s->loose_need = PACE_LOOSE;
		s->catch_up = CATCH_UP_MAX;
		s->guessed = s->rollbacks = s->reruns = s->deepest = s->redo_differ = 0;
		s->game_set_frame = s->sd_tie_frame = s->sd_clear_frame = -1;
		s->timeout_decided_frame = -1;
		s->sd_stage = s->game_set_quit = s->desync_told = 0;
		s->waiting = 0;
		s->run_frames = s->run_waits = s->wait_ms_max = s->frames_unchecked = s->counter_moved = 0;
		s->timer_last = s->timer_raised = 0;
		s->wait_ms_total = 0;
		s->pass_frame = -1;
		s->frames_lost = s->long_passes = s->pass_max_ms = 0;
		s->pass_wait_us = s->pass_hold_us = s->own_late = s->behind_prev_late = s->given_up = 0;
#ifdef PPS3_TESTLINK
		s->slow_frame = 0;
#endif
		s->behind_prev_frame = 0;
		s->behind = 0;
		memset(s->wait_hist, 0, sizeof(s->wait_hist));
		memset(s->spare_hist, 0, sizeof(s->spare_hist));
		s->counter_base = (int32_t)fc; /* the counter at GekkoNet frame 0's loop top: 119 */
		/* StartRunning GS:5138-5144, 5182: the match quality's interval and debt, the frame records */
		s->q_frame = -1;
		s->q_debt = 0;
		memset(s->q_cause_debt, 0, sizeof(s->q_cause_debt));
		for (i = 0; i < BO_REC_RING; ++i)
			s->rec[i].frame = -1;
		if (s->env.mirror)
			s->env.mirror(s->env.ctx, BO_MIRROR_START, -1, 0);
		return running(s, now);
	}
	if (s->peer_left) {
		end_peer_left(s);
		return BO_RUN;
	}
	if (now - s->barrier_since > WAIT_US) {
		fail(s, "start barrier timed out", 1);
		return BO_RUN;
	}
	return BO_WAIT;
}

/* ---- the running match: ProcessGekkoUpdate GS:7084-7330 and OnLoopTop's running part
 * GS:9500-9800, for a peer that never predicts (bo_lockstep.h) */

/* "desync" (SendDesync GS:2224-2240): 3 copies, so the peer ends its game too; our parts are left out */
static void send_desync(BoSession *s, int32_t frame)
{
	Line t = {{0}, 0};
	int i;
	ls_raw(&t, "{\"t\":\"desync\",\"v\":1,\"m\":");
	lu_raw(&t, s->match_index);
	ls_raw(&t, ",\"f\":");
	lu_raw(&t, (uint32_t)frame);
	ls_raw(&t, "}");
	for (i = 0; i < 3; ++i)
		control_copy(s, t.b, t.n, s->control_id++, 0);
}

/* One port's pad in frame `frame` from its player's input: sanitised, kept to its barrier controller
 * type, with the holds until holds_until (GS:7212-7236) */
static void running_pad(const BoSession *s, uint32_t port, const uint8_t *in, int32_t frame, uint8_t *pad)
{
	memcpy(pad, in, BO_PAD_SIZE);
	bo_sanitize_pad(pad);
	if (s->holds_valid) {
		bo_keep_port_type(pad, s->holds[port]);
		bo_holds_after_countdown(pad, s->holds[port], (uint32_t)(START_FRAME + frame), s->holds_until);
	}
}

/* The pads of frame `frame` for every port: ports nobody plays unplugged */
static void running_pads(const BoSession *s, const uint8_t *local, const uint8_t *remote, int32_t frame, uint8_t *pads)
{
	const uint32_t ports = s->match_ports ? s->match_ports : 0x3u;
	uint32_t port;
	memset(pads, 0, 4 * BO_PAD_SIZE);
	for (port = 0; port < 4; ++port) {
		if ((ports >> port) & 1u)
			running_pad(s, port, port == s->local_slot ? local : remote, frame, pads + port * BO_PAD_SIZE);
		else
			pads[port * BO_PAD_SIZE + 0x38] = 0xFF;
	}
}

/* ---- rollback (bo_session.h) */

/* The guessed frames whose input has come: 0 at the first one that the game would have read
 * differently (run.sure), 1 when there is none. */
static int guesses_right(BoSession *s)
{
	BoLockstep *r = &s->run;
	uint8_t pad[BO_PAD_SIZE];
	for (; r->sure < r->frame && r->sure <= r->remote_have; ++r->sure) {
		running_pad(s, s->local_slot ^ 1u, bo_ls_remote(r, r->sure), r->sure, pad);
		if (memcmp(pad, s->guess[r->sure % BO_LS_REWIND], BO_PAD_SIZE))
			return 0;
	}
	return 1;
}

/* Back to the saved frame. 0: the state could not be brought back. */
static int go_back(BoSession *s)
{
	BoLockstep *r = &s->run;
	const uint32_t depth = (uint32_t)(r->frame - s->kept);
	if (!s->env.load(s->env.ctx))
		return 0;
	++s->rollbacks;
	if (depth > s->deepest)
		s->deepest = depth;
	bo_ls_rewind(r, s->kept);
	s->crc_done = s->kept - 1;
	s->game_set_frame = s->kept_game_set;
	s->sd_tie_frame = s->kept_sd_tie;
	s->sd_clear_frame = s->kept_sd_clear;
	s->sd_stage = s->kept_sd_stage;
	s->game_set_quit = s->kept_quit;
	return 1;
}

/* Whether `frame`, whose input has not come, may run on a guess now (its start saved if need be). */
static int may_guess(BoSession *s, int32_t frame, uint64_t now)
{
	BoLockstep *r = &s->run;
	if (!r->guesses || r->local_last < frame || s->music)
		return 0;
	if (frame == r->head && now < s->due + s->cfg.patience_us)
		return 0;
	if (r->sure < frame)
		return frame - s->kept < s->cfg.rollback;
	if (!s->env.save(s->env.ctx, frame)) {
		r->guesses = 0;
		say(s, "bo_session: the game's state could not be saved: no rollback in this match any more", 0);
		return 0;
	}
	s->kept = frame;
	s->kept_game_set = s->game_set_frame;
	s->kept_sd_tie = s->sd_tie_frame;
	s->kept_sd_clear = s->sd_clear_frame;
	s->kept_sd_stage = s->sd_stage;
	s->kept_quit = s->game_set_quit;
	return 1;
}

/* GS:9702-9779 at the loop top of frame `frame`: the state here is the end of frame - 1. 1 when
 * the match ends here. */
static int game_set_check(BoSession *s, int32_t frame)
{
	const BoMem *m = &s->env.mem;
	const int32_t prev = frame - 1;
	const int new_frame = frame == s->run.head; /* !s.resim_pass (s->rerun is updated later in running()) */
	const int rule_set = bo_game_set(m);
	int game_set = 0, quit;
	if (s->sd_stage == 0) {
		int tie = rule_set && bo_sudden_death_follows(m);
		/* GS:10125-10141: a stock time-out decided by our rule (incl. ledge grab limit)
		 * clears Brawl's sudden-death tie so both machines end instead of playing SD */
		if (tie && bo_stock_timeout(m)) {
			const uint8_t w = bo_game_winner(m, s->match_ports, 0, 0, 0);
			if (w < 4 && bo_clear_sudden_death_tie(m)) {
				tie = 0;
				if (s->timeout_decided_frame != prev && new_frame) {
					Line l = {{0}, 0};
					s->timeout_decided_frame = prev;
					ls(&l, "bo_session: time-out at frame ");
					lu(&l, (uint32_t)prev);
					ls(&l, " decided without sudden death: P");
					lu(&l, (uint32_t)w + 1);
					ls(&l, " wins");
					emit(s, &l);
				}
			}
		}
		if (!tie)
			s->sd_tie_frame = -1;
		else if (s->sd_tie_frame < 0 || prev < s->sd_tie_frame)
			s->sd_tie_frame = prev;
		if (s->sd_tie_frame >= 0 && new_frame && frame >= s->sd_tie_frame + END_AFTER_GAME_SET) {
			s->sd_stage = 1;
			say(s, "bo_session: the game set is a tie: the match goes on to sudden death", 0);
		}
		game_set = rule_set && !tie;
	} else if (s->sd_stage == 1) {
		if (bo_scene_shows_game_set(m))
			s->sd_clear_frame = -1;
		else if (s->sd_clear_frame < 0 || prev < s->sd_clear_frame)
			s->sd_clear_frame = prev;
		if (s->sd_clear_frame >= 0 && new_frame && frame >= s->sd_clear_frame + END_AFTER_GAME_SET) {
			s->sd_stage = 2;
			say(s, "bo_session: sudden death", 0);
		}
	} else {
		game_set = rule_set && bo_scene_shows_game_set(m);
	}
	quit = !game_set && bo_quit_requested(m);
	if (game_set || quit) {
		if (s->game_set_frame < 0 || prev < s->game_set_frame) {
			Line l = {{0}, 0};
			s->game_set_frame = prev;
			s->game_set_quit = (uint8_t)quit;
			ls(&l, quit ? "bo_session: the match was quit at frame " : "bo_session: game set at frame ");
			lu(&l, (uint32_t)prev);
			emit(s, &l);
		}
	}
	return s->game_set_frame >= 0 && new_frame && frame >= s->game_set_frame + END_AFTER_GAME_SET;
}

/* ---- Ranked's match quality: PeerData GS:7619-7714 without floats (bo_session.h) */

/* QualityDebt's tiers in integers. ratio >= 1 + k*m, ratio = wall_us / (frames * 1001e6 / 60000),
 * is wall_us >= frames * 1001 * K / 24 with K = 400 (1 + k*m): 700, 600, 440 (k = 0.75, 0.5, 0.1),
 * lenient (m = 1.15) 745, 630, 446. A round trip avg >= T*m is ping_sum >= T' * pings with T' = 300,
 * 220, 180, lenient 345, 253, 207 (206.99999999999997 as a double: no average of whole milliseconds
 * over so few samples falls between). The tests check both against PeerData's doubles. */
static int speed_debt(uint32_t wall_us, uint32_t frames, int lenient)
{
	static const uint16_t k[2][3] = {{700, 600, 440}, {745, 630, 446}};
	static const int8_t debt[3] = {15, 8, 4};
	int i;
	if (frames > 5000)
		frames = 5000;
	for (i = 0; i < 3; ++i) {
		const uint32_t t = frames * 1001u * k[lenient != 0][i];
		if (wall_us >= t / 24 + (t % 24 != 0))
			return debt[i];
	}
	return -1;
}

static int ping_debt(uint32_t ping_sum, uint32_t pings, int lenient)
{
	static const uint16_t ms[2][3] = {{300, 220, 180}, {345, 253, 207}};
	static const int8_t debt[3] = {15, 8, 4};
	int i;
	for (i = 0; pings && i < 3; ++i) {
		if (ping_sum >= ms[lenient != 0][i] * pings)
			return debt[i];
	}
	return -1;
}

int bo_quality_debt(uint32_t wall_us, uint32_t frames, uint32_t ping_sum, uint32_t pings, int lenient)
{
	const int a = speed_debt(wall_us, frames, lenient), b = ping_debt(ping_sum, pings, lenient);
	return a > b ? a : b;
}

int bo_interval_cause(uint32_t wall_us, uint32_t frames, uint32_t ping_sum, uint32_t pings, int lenient,
		      int own_behind, int peer_behind)
{
	if (ping_debt(ping_sum, pings, lenient) >= speed_debt(wall_us, frames, lenient))
		return BO_CAUSE_LINK;
	return own_behind ? BO_CAUSE_SELF : peer_behind ? BO_CAUSE_PEER : BO_CAUSE_LINK;
}

int bo_run_cause(const int32_t debt[3])
{
	const int32_t link = debt[BO_CAUSE_LINK], own = debt[BO_CAUSE_SELF], peer = debt[BO_CAUSE_PEER];
	if (own > link && own > peer)
		return BO_CAUSE_SELF;
	if (peer > link && peer > own)
		return BO_CAUSE_PEER;
	return BO_CAUSE_LINK;
}

/* UpdateMatchQuality, at the end of the loop pass that made `frame` */
static void match_quality(BoSession *s, int32_t frame, uint64_t now)
{
	static const char *const causes[3] = {"link", "self", "peer"};
	uint32_t frames, wall;
	int debt, cause, lenient;
	if (!s->past_early && (s->match_index > 0 || frame > QUALITY_EARLY_FRAMES))
		s->past_early = 1;
	if (!s->cfg.ranked || frame < QUALITY_FIRST_FRAME || s->quality_aborted || s->peer_left)
		return;
	if (s->q_frame < 0) {
		s->q_frame = frame;
		s->q_at = now;
		s->q_ping_sum = s->q_pings = 0;
		s->q_own_late = s->own_late;
		return;
	}
	if (s->run.rtt_ms > 0) {
		s->q_ping_sum += (uint32_t)s->run.rtt_ms;
		++s->q_pings;
	}
	frames = (uint32_t)(frame - s->q_frame);
	if (frames < QUALITY_INTERVAL)
		return;
	wall = now - s->q_at > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)(now - s->q_at);
	lenient = frame > QUALITY_LENIENT_AFTER;
	/* both chose to play the set at its round trip: only its speed counts */
	debt = bo_quality_debt(wall, frames, s->quality_ignore_ping ? 0 : s->q_ping_sum, s->q_pings, lenient);
	cause = bo_interval_cause(wall, frames, s->quality_ignore_ping ? 0 : s->q_ping_sum, s->q_pings, lenient,
				  (s->own_late - s->q_own_late) * 2 > frames, !s->peer.left && s->peer.behind != 0);
	s->q_debt = s->q_debt + debt < 0 ? 0 : s->q_debt + debt;
	if (s->q_debt == 0)
		memset(s->q_cause_debt, 0, sizeof(s->q_cause_debt));
	else if (debt > 0)
		s->q_cause_debt[cause] += debt;
	if (s->match_index == 0 && frame <= QUALITY_EARLY_FRAMES && debt > 0 && ++s->early_bad == QUALITY_EARLY_BAD) {
		s->poor_start = 1;
		say(s, "bo_session: match quality poor from the set's start", 0);
	}
	if (debt > 0 || s->q_debt > 0) {
		Line l = {{0}, 0};
		ls(&l, "bo_session: match quality at frame ");
		lu(&l, (uint32_t)frame);
		ls(&l, ": ");
		lu(&l, frames);
		ls(&l, " frames in ");
		lu(&l, wall / 1000u);
		ls(&l, " ms, round trip ");
		lu(&l, s->q_pings ? s->q_ping_sum / s->q_pings : 0);
		ls(&l, s->quality_ignore_ping ? " ms (not counted): debt " : " ms: debt ");
		ld(&l, debt);
		ls(&l, " (");
		ls(&l, causes[cause]);
		ls(&l, "), now ");
		lu(&l, (uint32_t)s->q_debt);
		emit(s, &l);
	}
	s->q_frame = frame;
	s->q_at = now;
	s->q_ping_sum = s->q_pings = 0;
	s->q_own_late = s->own_late;
	if (s->q_debt < BO_QUALITY_ABORT_DEBT)
		return;
	s->quality_cause = (uint8_t)bo_run_cause(s->q_cause_debt);
	say(s, "bo_session: match quality low: aborting the match; cause ", causes[s->quality_cause]);
	send_leave(s, QUALITY_ABORT_REASON, 1);
	s->quality_aborted = 1;
	s->peer_left = 1;
	copy_str(s->peer_left_reason, sizeof(s->peer_left_reason), QUALITY_ABORT_REASON);
}

/* ---- the pace of two Wiis that roll back. Each runs a frame every 1001/60 ms by its own clock, not by
 * its TV. The inputs of the one that is ahead come early to the other, and the other's come late to it by
 * as much more than the trip takes: half the difference is how far it is ahead. So every BO_PACE_WINDOW
 * frames each tells the other how late the inputs came ('W', the match, the window, the lateness, the
 * missed ones, the input delay), and the one ahead holds its next frames back by that. Then both wait the
 * one-way trip for the other's input in every frame, which is what a LAN leaves room for. Where it does
 * not fit into patience_us, the host raises the input delay by what is missing, and where it would fit
 * with a frame less, lowers it (the round trip known at the barrier counts the loops' own waits); the joiner
 * takes over the host's. In the first windows both take the larger one. A delay from the settings stays.
 *
 * Brawl Online's Dolphin keeps the pace by itself, to the lead it was given (UpdateTimeSync): we only run by our
 * clock, so an input of its that comes late holds nobody up. When a third of a window's are missed, the link
 * takes longer than it did at the barrier: a lead of a frame more, given time to be reached. At the largest one
 * it is the PC that cannot keep full speed: when half are missed, we hold back by as much as they are late. */

#define PACE_DEAD_US 800        /* closer than this is together, or than the window's own scatter tells */
#define PACE_DRIFT_US 120       /* a frame; less than this can be the network's scatter, and holding back alone will do */
#define PACE_SLOWER_US 2500    /* a frame, at most: 52 frames a second */
#define PACE_STEP_US 1000u      /* held back a frame, unless it takes more to be done in a window */
#define PACE_TOGETHER_US 3000   /* only then the missed inputs are the network's */
#define PACE_MISSED 10          /* of both windows' 32 frames */
#define PACE_FIRST 4            /* windows */
#define PACE_LEAD_FRAMES 60     /* half a frame, which a lead of one more comes to, at 1 % more speed */
#define PACE_OWN_MORE 2         /* frames that our own input may wait more: what is late then is a PC that is too slow */

/* Against a PC, which follows our pace, the TV refreshes this long after a frame is due. Its picture is done after
 * 15 ms on a Wii, so it is shown at the refresh after that one even when an input made it wait for patience_us.
 * (Where a match happened to start decided it before: 17 to 33 ms from the controller to the TV, and with the
 * worst of it one picture in 30 lost on a bad connection.) */
#define REFRESH_US 12500u
#define REFRESH_NEAR_US 1500u
/* Two Wiis keep each other's pace, and where each one's TV refreshes in it is chance, but the same for a whole
 * match. Sooner than this after a frame is due, the picture often just misses it (1.4 ms: one in 10 lost on a Wii;
 * 16: one in 300). Then we fall back behind it, once, and the other Wii follows by as much (pace_act): if that
 * brings its own TV there, it does the same, and we have room to follow. Only in a calm, and more seldom each time:
 * a Wii that cannot keep up drifts through that spot again and again. */
#define REFRESH_SOON_US 6500u
#define REFRESH_BEHIND_US 1700u

/* A PC can come out of the spot that cost us time earlier than it went into it: its game gains up to 25 ms on the
 * clock where Zelda and Sheik change, falls back by half a percent at most, and corrects itself for our inputs until
 * then. From this much on a frame more of ours at once brings us closer together than we were. */
#define PACE_EARLY_US 10000
#ifdef PPS3_TESTLINK
#define NO_STEP(s) ((s)->cfg.no_step_games >> ((s)->match_index % 32) & 1)
#else
#define NO_STEP(s) 0
#endif

static void hold_back(BoSession *s, uint32_t us)
{
	s->hold_left = us;
	s->hold_step = us / BO_PACE_WINDOW > PACE_STEP_US ? us / BO_PACE_WINDOW : PACE_STEP_US;
}

/* A window tells how far ahead of the other side we are (us). Further than `least`: held back by as much. Ahead again
 * after that, and again, the other side is slower than we are (a weak PC, a Wii that drops frames): held back alone we
 * would run away from it again and again, guess nearly every frame and go back all the time. So our frames take as
 * much longer as its do, and a little less so with each window that is right, or two Wiis would keep each other slow. */
static void follow(BoSession *s, int32_t ahead, int32_t least, int32_t window)
{
	int32_t slower = s->slower_us;
	if (ahead > least) {
		const int32_t again = s->follow_us + ahead, drift = again / ((window - s->follow_window) * BO_PACE_WINDOW);
		if (++s->followed == 1 || (drift > PACE_DRIFT_US && s->followed > (slower ? 1 : 2))) {
			slower += s->followed > 1 ? drift : 0;
			s->followed = 1;
			s->follow_us = 0;
			s->follow_window = window;
		} else {
			s->follow_us = again;
		}
		hold_back(s, (uint32_t)ahead);
	} else {
		slower += ahead < -least ? ahead / BO_PACE_WINDOW : -8 - slower / 32;
		s->followed = 0;
		s->follow_us = 0;
		s->follow_window = window;
	}
	s->slower_us = (uint32_t)(slower < 0 ? 0 : slower > PACE_SLOWER_US ? PACE_SLOWER_US : slower);
}

static void pace_act(BoSession *s)
{
	const BoPace *p = &s->pace, *q = &s->peer_pace;
	const int32_t first = p->window * BO_PACE_WINDOW;
	/* (the inputs that come to us are the peer's, and so is their delay) */
	const int32_t ahead = (p->late_us - q->late_us + ((int32_t)q->delay - (int32_t)p->delay) * (int32_t)FRAME_US) / 2;
	int want = s->run.delay;
	if (p->window < 0 || p->window != q->window || p->window == s->pace_done)
		return;
	s->pace_done = p->window;
	if (first > s->hold_frame)
		follow(s, ahead, s->pace_scatter > PACE_DEAD_US ? s->pace_scatter : PACE_DEAD_US, p->window);
	if (first <= s->delay_frame || s->cfg.input_delay >= 0)
		return;
	if (q->delay > want ? !is_host(s) || p->window < PACE_FIRST : !is_host(s) && p->window >= PACE_FIRST) {
		want = q->delay;
	} else if (is_host(s) && q->delay == want && first > s->hold_frame && ahead < PACE_TOGETHER_US && ahead > -PACE_TOGETHER_US) {
		s->short_windows = p->missed + q->missed >= PACE_MISSED ? s->short_windows + 1 : 0;
		s->loose_windows = p->tight + q->tight <= 1 ? s->loose_windows + 1 : 0;
		if (s->short_windows >= 3) { /* (two can be the other side's hold for its TV) */
			/* as many frames as the middle input was too late by, one at least */
			const int32_t over = (p->late_us + q->late_us) / 2 - (int32_t)(s->cfg.patience_us / 2u);
			want += over > 0 ? 1 + over / (int32_t)FRAME_US : 1;
			if (want > BO_LS_MAX_DELAY)
				want = BO_LS_MAX_DELAY;
			s->loose_need = s->loose_need == PACE_LOOSE ? PACE_LOOSE * 16 : 255;
		} else if (s->loose_windows >= s->loose_need) {
			--want;
		}
	}
	if (want != s->run.delay && want >= 0 && want <= BO_LS_MAX_DELAY) {
		Line l = {{0}, 0};
		/* (raised: this input for the frame added as well; lowered: one input less) */
		s->run.delay = want;
		s->short_windows = s->loose_windows = 0;
		s->delay_frame = s->run.head + want;
		ls(&l, "bo_session: input delay now ");
		lu(&l, (uint32_t)s->run.delay);
		ls(&l, " at frame ");
		lu(&l, (uint32_t)s->run.head);
		ls(&l, " (the inputs come ");
		ld(&l, p->late_us);
		ls(&l, " us after their frame is due, to the peer ");
		ld(&l, q->late_us);
		ls(&l, ")");
		emit(s, &l);
	}
}

/* The next window, once every frame of it ran with the peer's input. */
static void pace_window(BoSession *s)
{
	const int32_t w = s->pace.window + 1;
	int32_t v[BO_PACE_WINDOW];
	uint8_t *d = s->dgram;
	int i, j, missed = 0, tight = 0;
	/* Two Wiis both wait: half of what we wait at most is too long in every frame, the picture gets late with it. */
	const int32_t cap = (int32_t)(s->paced ? s->cfg.patience_us / 2u : s->cfg.patience_us);
	/* (a PC's inputs may well come two frames early) */
	const int32_t least = (s->paced ? -2 : -8) * (int32_t)FRAME_US;
	if (s->run.sure < (w + 1) * BO_PACE_WINDOW)
		return;
	for (i = 0; i < BO_PACE_WINDOW; ++i) {
		int32_t x = s->late_us[(w * BO_PACE_WINDOW + i) % BO_PACE_RING];
		if (x < least) /* the match's start, or our own stall: not the peer's pace */
			x = least;
		missed += x > cap;
		tight += x > cap - (int32_t)FRAME_US;
		for (j = i; j > 0 && v[j - 1] > x; --j)
			v[j] = v[j - 1];
		v[j] = x;
	}
	s->pace.window = w;
	s->pace.late_us = v[BO_PACE_WINDOW / 2];
	s->pace_scatter = (v[BO_PACE_WINDOW * 3 / 4] - v[BO_PACE_WINDOW / 4]) / 4;
	s->pace.missed = (uint8_t)missed;
	s->pace.tight = (uint8_t)tight;
	s->pace.delay = (uint8_t)s->run.delay;
	if (!s->paced) {
		const int32_t over = s->pace.late_us - (int32_t)s->cfg.patience_us, first = w * BO_PACE_WINDOW;
		if (s->stall_window && w >= s->stall_window) {
			const int32_t early = s->usual_us - s->pace.late_us;
			const uint32_t more = early < PACE_EARLY_US ? 0 : ((uint32_t)early + FRAME_US - PACE_EARLY_US) / FRAME_US;
			s->stall_window = 0;
			if (more && more <= s->catch_up && !s->hold_left && !NO_STEP(s)) {
				Line l = {{0}, 0};
				s->due -= more * FRAME_US;
				ls(&l, "bo_session: the PC came out of our stall ");
				ld(&l, early);
				ls(&l, " us early: frames more at once ");
				lu(&l, more);
				emit(s, &l);
			}
		}
		if (first < HARD_SYNC_UNTIL || first <= s->hold_frame || first <= s->delay_frame) /* (it still jumps to our frame) */
			return;
		/* a PC that says it cannot keep 60 frames a second: we go its pace, more delay would not help it */
		const int slow = s->peer.behind == 1;
		const int32_t least = s->pace_scatter > PACE_DEAD_US ? s->pace_scatter : PACE_DEAD_US;
		const int most = s->cfg.input_delay >= 0 || s->cfg.no_lead ? s->wait_least : s->wait_least + PACE_OWN_MORE;
		const int more = !slow && s->run.delay < most && s->run.delay < BO_LS_MAX_DELAY && missed * 3 >= BO_PACE_WINDOW;
		/* a bad moment is not kept for the whole match */
		s->loose_windows = tight > 1 || more ? 0 : s->loose_windows + 1;
		if (more || (s->run.delay > s->wait_least && s->loose_windows >= s->loose_need)) {
			Line l = {{0}, 0};
			s->run.delay += more ? 1 : -1;
			/* 4 s of calm for the first frame less, and twice as long for each after it */
			if (!more)
				s->loose_need = s->loose_need < 128 ? 2 * s->loose_need : 255;
			else if (s->loose_need < PACE_LOOSE * 4)
				s->loose_need = PACE_LOOSE * 4;
			s->loose_windows = 0;
			s->delay_frame = s->run.head + 2 * PACE_LEAD_FRAMES;
			ls(&l, "bo_session: input delay now ");
			ld(&l, s->run.delay);
			ls(&l, " at frame ");
			lu(&l, (uint32_t)s->run.head);
			ls(&l, " (inputs too late: ");
			lu(&l, (uint32_t)missed);
			ls(&l, " of 16)");
			emit(s, &l);
		} else if (slow) {
			follow(s, s->pace.late_us, least, w);
			s->loose_windows = 0;
		} else if (over > 0 && s->run.delay >= most) {
			hold_back(s, (uint32_t)over);
			s->loose_windows = 0; /* its inputs come in time because we wait: no calm */
		}
		if (!slow)
			s->slower_us -= (s->slower_us + 7) / 8;
		if (s->loose_windows == 255)
			s->loose_windows = 254;
		return;
	}
	d[0] = BO_DG_PACE;
	d[1] = (uint8_t)s->match_index;
	for (i = 0; i < 4; ++i) {
		d[2 + i] = (uint8_t)((uint32_t)w >> (24 - 8 * i));
		d[6 + i] = (uint8_t)((uint32_t)s->pace.late_us >> (24 - 8 * i));
	}
	d[10] = s->pace.missed;
	d[11] = s->pace.delay;
	d[12] = s->pace.tight;
	s->env.send(s->env.ctx, s->peer.ip, s->peer.port, d, BO_PACE_SIZE);
	pace_act(s);
}

static void on_pace(BoSession *s, const uint8_t *d)
{
	uint32_t w = 0, late = 0;
	int i;
	if (s->phase != BO_PH_RUNNING || !s->paced || d[1] != (uint8_t)s->match_index)
		return;
	for (i = 0; i < 4; ++i) {
		w = w << 8 | d[2 + i];
		late = late << 8 | d[6 + i];
	}
	if ((int32_t)w <= s->peer_pace.window)
		return;
	s->peer_pace.window = (int32_t)w;
	++s->pace_in;
	s->peer_pace.late_us = (int32_t)late;
	s->peer_pace.missed = d[10];
	s->peer_pace.delay = d[11];
	s->peer_pace.tight = d[12];
	pace_act(s);
}

static int running(BoSession *s, uint64_t now)
{
	const BoMem *m = &s->env.mem;
	BoLockstep *r = &s->run;
	int32_t frame = r->frame; /* the frame this pass makes (game frame 120 + frame) */
	uint8_t local[BO_PAD_SIZE], remote[BO_PAD_SIZE];
	/* before the next new frame is due: only corrections, in the time left over */
	const int early = r->guesses && frame == r->head && frame != s->pass_frame && now < s->due;
	int right = 1;
	if (!bo_scene_melee(m)) {
		end_running(s, "left the match scene");
		return BO_RUN;
	}
	/* the frame before ended: its checksum (PerformQueuedSave, at the loop top) */
	if (frame >= 1 && s->crc_done < frame - 1) {
		/* the counter stands still in the game set's freeze, and starts again in a sudden death:
		 * noted once (the checksum hashes it, the same on both machines) */
		const int32_t moved = (int32_t)bo_frame_counter(m) - s->counter_base - frame;
		if (moved != 0 && !s->counter_moved++) {
			Line l = {{0}, 0};
			ls(&l, "bo_session: the game's frame counter stopped following GekkoNet's frames at frame ");
			lu(&l, (uint32_t)frame);
			ls(&l, " (game frame ");
			lu(&l, bo_frame_counter(m));
			ls(&l, ")");
			emit(s, &l);
		}
		{
			/* RecordFrame: the checksum, and what a desync restart takes from the frame */
			BoFrameRec *rec = &s->rec[(uint32_t)(frame - 1) % BO_REC_RING];
			uint32_t dmg[4], stk[4];
			const uint32_t before = rec->checksum;
			const int again = frame - 1 < s->final_n && rec->frame == frame - 1;
			rec->frame = frame - 1;
			rec->checksum = bo_frame_record(m, dmg, stk);
			s->redo_differ += again && rec->checksum != before; /* the same inputs: only a rollback that is wrong */
			rec->frames_left = bo_remaining_frames(m);
			memcpy(rec->damage, dmg, sizeof(rec->damage));
			memcpy(rec->stocks, stk, sizeof(rec->stocks));
		}
		s->crc_done = frame - 1;
	}
	if (r->guesses && !s->loose) {
		if (!early && frame == r->head && r->local_last < frame + r->delay) {
			/* our input goes out before any work on the frames behind us */
			bo_ls_add_local(r, s->local_input);
			bo_ls_poll(r, now_ms(s, now));
			flush_gekko(s);
		}
		right = guesses_right(s);
		pace_window(s);
	}
	/* the checksums of the frames that ran with the real inputs, to GekkoNet (and the mirror) */
	for (; !s->loose && s->final_n < r->sure && s->final_n <= s->crc_done; ++s->final_n) {
		const int32_t f = s->final_n;
		const BoFrameRec *rec = &s->rec[(uint32_t)f % BO_REC_RING];
		if (s->env.mirror) {
			if (r->guesses) {
				uint8_t pads[4 * BO_PAD_SIZE];
				running_pads(s, r->local[f % BO_LS_RING], bo_ls_remote(r, f), f, pads);
				s->env.mirror(s->env.ctx, BO_MIRROR_PADS, f, pads);
			}
			s->env.mirror(s->env.ctx, BO_MIRROR_CRC, f, &rec->checksum);
		}
		bo_ls_checksum(r, f, rec->checksum ^ (s->test_bad_crc == (uint32_t)f + 1u ? 1u : 0u));
	}
	if (r->state == BO_LS_DESYNC && !s->desync_told) {
		Line l = {{0}, 0};
		s->desync_told = 1;
		ls(&l, "bo_session: desync: the game states differ from frame ");
		lu(&l, (uint32_t)r->desync_frame);
		ls(&l, " (ours ");
		lx(&l, r->desync_ours, 8);
		ls(&l, ", the peer's ");
		lx(&l, r->desync_theirs, 8);
		ls(&l, ")");
		emit(s, &l);
		send_desync(s, r->desync_frame);
		s->desync_end = 1; /* GS:7155-7161: it does not heal; the game ends on both */
	}
	/* Only a sudden death's start depends on when a song is ready: while one is prepared in the middle of a match the
	 * game goes on, without guesses until then (going back under a song that is being read would break it). */
	s->music = s->env.music && s->env.music(s->env.ctx, s->game_set_frame >= 0 || s->sd_tie_frame >= 0 ||
	                                        s->sd_stage != 0 || !right);
	if (!right) {
		if (s->music && (!s->env.io_wait || (s->env.loading && s->env.loading(s->env.ctx)) ||
		                 s->env.io_wait(s->env.ctx)))
			return BO_WAIT;
		if (!go_back(s)) {
			say(s, "bo_session: the game could not go back to a guessed frame: desync", 0);
			send_desync(s, r->sure);
			s->desync_told = 1;
			end_running(s, "desync");
			s->desynced = 1;
			s->rollback_failed = 1;
			return BO_RUN;
		}
		frame = r->frame;
		s->pass_reran = 1;
	}
	if (r->guesses && !s->loose && s->env.io_wait) {
		/* What the last frame asked the disc for is there before the next one, as in the countdown; and it
		 * is only read once every frame so far has run with the real inputs. Past the game set the peer may
		 * be gone: the result is final, and nothing is taken back any more. */
		if (r->sure < frame && s->env.loading && s->env.loading(s->env.ctx)) {
			if (s->game_set_frame < 0 || s->game_set_frame + (s->game_set_quit ? RUNBACK_LATE_FRAMES : 0) >= r->sure)
				return BO_WAIT;
			s->loose = 1;
		} else if (s->env.io_wait(s->env.ctx)) {
			s->catch_up = CATCH_UP_MAX; /* (a load is no slow scene, nor is a second one right after it) */
			return BO_WAIT;
		}
	}
	if (early && frame == r->head)
		return BO_WAIT;
	if (r->guesses && frame != s->pass_frame && frame == r->head) {
		const uint32_t slot = (uint32_t)frame % BO_PACE_RING;
		if (now - s->due > FRAME_US) {
			/* Lost time is not made up for between two Wiis: the other one waits for us. A PC runs on for as long
			 * as it may guess, and then takes 3 s to fall back by each frame we lost, correcting itself all the
			 * while: the frames it has sent by now run at once, undrawn. Not without end, though (catch_up), or a
			 * Wii that is too slow for a scene would show ever fewer pictures of it. What stays lost are whole
			 * frames, so that the TV still refreshes when it did. */
			const int32_t here = r->remote_have - frame;
			uint32_t behind = (uint32_t)(now - s->due) / FRAME_US;
			if (!s->paced && s->pace.window >= HARD_SYNC_UNTIL / BO_PACE_WINDOW) {
				if (!s->stall_window)
					s->usual_us = s->pace.late_us;
				s->stall_window = frame / BO_PACE_WINDOW + 2;
			}
			if (s->paced) {
				s->due = now;
				behind = 0;
			} else if (s->catch_up && here >= 0) {
				/* (right after a load more of its input may be on the way to us than we know of) */
				const uint32_t most = behind > MAX_ROLLBACK_FRAMES ? (uint32_t)here : behind;
				--s->catch_up;
				behind -= behind > most ? most : behind;
			}
#ifdef PPS3_TESTLINK
			if (!s->paced && !s->slow_frame) {
				s->slow_frame = frame;
				s->slow_here = here;
				s->slow_behind = (int32_t)((uint32_t)(now - s->due) / FRAME_US);
				s->slow_us = (uint32_t)(now - s->pass_at);
				s->slow_given = s->given_up;
			}
#endif
			s->given_up += behind;
			s->due += behind * FRAME_US;
		} else {
			if (s->catch_up < CATCH_UP_MAX && frame % CATCH_UP_EVERY == 0)
				++s->catch_up;
#ifdef PPS3_TESTLINK
			if (s->slow_frame) {
				Line l = {{0}, 0};
				ls(&l, "bo_session: late at frame ");
				lu(&l, (uint32_t)s->slow_frame);
				ls(&l, ": pass ");
				lu(&l, s->slow_us);
				ls(&l, " us, behind ");
				ld(&l, s->slow_behind);
				ls(&l, ", inputs at hand ");
				ld(&l, s->slow_here);
				ls(&l, "; on time after ");
				ld(&l, frame - s->slow_frame);
				ls(&l, " frames, given up ");
				lu(&l, s->given_up - s->slow_given);
				ls(&l, ", left ");
				lu(&l, s->catch_up);
				emit(s, &l);
				s->slow_frame = 0;
			}
#endif
		}
		s->top_us[slot] = (uint32_t)s->due;
		if (r->remote_have >= frame)
			s->late_us[slot] = (int32_t)(s->seen_us[slot] - s->top_us[slot]);
	}
	if (frame != s->pass_frame && frame == r->head) {
		/* the first call for a frame is its loop pass's loop top (a wait's calls come after it in
		 * the same pass): loop top to loop top, waits and the game's own work in it. On a Wii the
		 * pass ends at a retrace, so it is one frame unless one was missed; on a Dolphin this is
		 * emulated time (a stall of the emulator itself is not in it). */
		if (s->pass_frame >= 0) {
			const uint64_t d = now - s->pass_at;
			const uint32_t us = d > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)d;
			if (us / 1000u > s->pass_max_ms)
				s->pass_max_ms = us / 1000u;
			if (us > FRAME_US + FRAME_US / 2) {
				++s->long_passes;
				s->frames_lost += (us + FRAME_US / 2) / FRAME_US - 1;
			}
			if (us > s->pass_hold_us && us - s->pass_hold_us > FRAME_US + LATE_US && s->pass_wait_us <= 2000u && !s->pass_reran)
				++s->own_late;
		}
		/* UpdatePeerFollow's own test (GS:7429-7443), on the same frames as upstream's time sync */
		if (frame % TIME_SYNC_INTERVAL == 0 && frame != s->behind_prev_frame) {
			const int32_t frames = frame - s->behind_prev_frame;
			const uint32_t late = s->own_late - s->behind_prev_late;
			s->behind_prev_frame = frame;
			s->behind_prev_late = s->own_late;
			if (frames > 0 && frame > HARD_SYNC_UNTIL)
				s->behind = (uint8_t)(late * 2u > (uint32_t)frames);
		}
		s->pass_frame = frame;
		s->pass_at = now;
		s->pass_wait_us = 0;
		s->pass_hold_us = 0;
		s->pass_reran = 0;
	}
	if (frame == r->head) {
		/* Log only (nothing upstream does here). Project+'s "RoA Overtime v2.1" (BOOST.GCT,
		 * Source/Project+/Timeout.asm, hook 0x80953D54) puts 10 s (600 frames) back on the clock
		 * when the time runs out in a stock match without items with more than one player ranked
		 * first (its Tiebreaker: stocks, then less damage), instead of the time-up game set. Two
		 * idle players at 0% loop on it forever; the game set comes once one of them is ahead. */
		const uint32_t left = bo_remaining_frames(m);
		if (left > s->timer_last && s->timer_last != 0) {
			Line l = {{0}, 0};
			++s->timer_raised;
			ls(&l, "bo_session: the match timer went up from ");
			lu(&l, s->timer_last);
			ls(&l, " to ");
			lu(&l, left);
			ls(&l, " frames at frame ");
			lu(&l, (uint32_t)frame);
			ls(&l, s->sd_stage ? " (in the sudden death)" : " (Project+'s overtime: a tie when the time ran out)");
			emit(s, &l);
		}
		s->timer_last = left;
	}
	if (game_set_check(s, frame)) {
		end_running(s, s->game_set_quit ? "quit" : "game set");
		if (s->after_end) { /* this pass already: RefreshAfterEnd */
			memcpy(s->pads, s->still, sizeof(s->pads));
			if (s->local_valid)
				memcpy(s->pads + s->local_slot * BO_PAD_SIZE, s->local_input, BO_PAD_SIZE);
		}
		return BO_RUN;
	}
	if (r->local_last < frame + r->delay) {
		bo_ls_add_local(r, s->local_input); /* (no controller given: the zero pad) */
		/* GekkoNet sends a new input at once (its poll after AddLocalInput), not at our next poll */
		bo_ls_poll(r, now_ms(s, now));
		flush_gekko(s);
	}
	if (!bo_ls_ready(r)) {
		/* past the game set the result is final: a missing input of the peer's (it may have ended
		 * its session already, END_AFTER_GAME_SET after its own game set) is its last one (with
		 * rollback, once no more frames may be guessed). If it was only late, our game is no longer
		 * the peer's from here on: no checksum of it goes out, it would be told as a desync */
		if (!s->loose && !may_guess(s, frame, now)) {
			if (s->game_set_frame < 0 || s->game_set_frame + (s->game_set_quit ? RUNBACK_LATE_FRAMES : 0) >= r->sure ||
			    r->local_last < frame || (r->guesses && (r->sure == frame || frame - s->kept < s->cfg.rollback))) {
				if (!s->waiting) {
					s->waiting = 1;
					s->wait_since = now;
					++s->run_waits;
				}
				return BO_WAIT;
			}
			s->loose = 1;
		}
		s->guessed += frame == r->head && !s->loose;
		bo_ls_inputs(r, local, remote);
		bo_ls_last_remote(r, remote);
	} else {
		const int32_t spare = r->remote_have - frame;
		bo_ls_inputs(r, local, remote);
		if (frame == r->head)
			++s->spare_hist[spare < 2 ? spare : 2];
	}
	if (s->waiting) {
		const uint64_t w = now - s->wait_since;
		const uint32_t us = w > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)w;
		const uint32_t ms = us / 1000u;
		s->waiting = 0;
		s->wait_ms_total += ms;
		s->pass_wait_us += us;
		if (ms > s->wait_ms_max)
			s->wait_ms_max = ms;
		++s->wait_hist[us <= 2000u ? 0 : us <= 8000u ? 1 : us <= FRAME_US ? 2 : us <= 2 * FRAME_US ? 3 : 4];
	}
	running_pads(s, local, remote, frame, s->pads);
	s->pads_valid = 1;
	s->rerun = frame < r->head;
	if (r->guesses && !s->loose) {
		if (r->remote_have >= frame)
			r->sure = r->sure > frame ? r->sure : frame + 1;
		else
			memcpy(s->guess[frame % BO_LS_REWIND], s->pads + (s->local_slot ^ 1u) * BO_PAD_SIZE, BO_PAD_SIZE);
	}
	bo_ls_advance(r);
	if (s->rerun) {
		++s->reruns;
		return BO_RUN;
	}
	if (s->env.mirror && !r->guesses)
		s->env.mirror(s->env.ctx, BO_MIRROR_PADS, frame, s->pads);
	if (r->guesses) {
		const uint32_t hold = s->hold_left < s->hold_step ? s->hold_left : s->hold_step;
		s->due += FRAME_US + (frame % 3 == 0) + hold + s->slower_us; /* 16683 1/3 us */
		s->hold_left -= hold;
		s->held_us += hold + s->slower_us;
		s->pass_hold_us = hold + s->slower_us;
		if (hold)
			s->hold_frame = frame;
		if (!s->hold_left && !s->slower_us && s->env.to_refresh) {
			const uint32_t to = s->env.to_refresh(s->env.ctx, s->due);
			if (s->paced) {
				if (to && to < REFRESH_SOON_US && (s->hold_frame < 0 || frame - s->hold_frame > s->refresh_calm)) {
					hold_back(s, to + REFRESH_BEHIND_US);
					s->refresh_calm *= 2;
				}
			} else if (to && (to < REFRESH_US - REFRESH_NEAR_US || to > REFRESH_US + REFRESH_NEAR_US)) {
				hold_back(s, (to + FRAME_US - REFRESH_US) % FRAME_US);
			}
		}
	}
	++s->run_frames;
	match_quality(s, frame, now);
	/* our input for the frame went with this poll's messages already, or goes with the next */
	return BO_RUN;
}

/* ---- the loop top: OnLoopTop's network part, GS:12521-13110 */

int bo_session_loop_top(BoSession *s, uint64_t now)
{
	const BoMem *m = &s->env.mem;
	bo_session_poll(s, now);
	/* GS:12521-12547, at a loop top's start. The barrier and the start barrier are loops inside one
	 * upstream loop top (each of our BO_WAIT returns is one pass of them): their own checks come
	 * first there, and they end on a peer that left themselves (GS:13062-13063, 12766-12767). */
	if (s->peer_left && (s->phase == BO_PH_COUNTDOWN || s->phase == BO_PH_RUNNING)) {
		end_peer_left(s);
		return BO_RUN;
	}
	/* GS:12555-12574: a desync ends the game with no winner, still connected (the game shows DESYNC
	 * DETECTED and goes back to the character select for the next game) */
	if (s->desync_end && s->phase == BO_PH_RUNNING) {
		end_running(s, "desync");
		s->desynced = 1;
		return BO_RUN;
	}
	if (s->phase == BO_PH_RUNNING)
		return running(s, now);
	if (s->phase == BO_PH_COUNTDOWN || s->phase == BO_PH_START_BARRIER)
		return countdown(s, now);
	if (s->phase == BO_PH_CONNECTED || s->phase == BO_PH_CONNECTING) {
		const int melee = bo_scene_melee(m);
		const int pending = !melee && bo_next_scene_melee(m) && !s->await_scene_exit;
		uint32_t fc;
		if (!melee && !pending) {
			s->did_frame0 = 0;
			s->await_scene_exit = 0;
			s->desynced = 0; /* else the next match shows DESYNC DETECTED and ends */
			s->waiting_init = 0;
			s->after_end = 0;
			s->pads_valid = 0;
			memset(s->local_input, 0, sizeof(s->local_input)); /* else the next match's first input is this one's last */
			return BO_RUN;
		}
		if (s->after_end && melee) {
			/* RefreshAfterEnd: the still pads, our controller's newest in our port */
			memcpy(s->pads, s->still, sizeof(s->pads));
			if (s->local_valid)
				memcpy(s->pads + s->local_slot * BO_PAD_SIZE, s->local_input, BO_PAD_SIZE);
			s->pads_valid = 1;
		}
		if (s->await_scene_exit)
			return BO_RUN;
		if (!s->did_frame0 && s->phase == BO_PH_CONNECTED && (is_host(s) || s->have_seed)) {
			const int r = match_start(s, now);
			if (r == MS_ERROR)
				return BO_RUN;
			if (r == MS_WAIT)
				return BO_WAIT;
		}
		if (pending)
			return BO_RUN;
		if (s->phase != BO_PH_CONNECTED || !bo_is_sim_start(m, &fc))
			return BO_RUN;
		if (barrier_entry(s, now) != 0)
			return BO_RUN;
	}
	if (s->phase != BO_PH_BARRIER)
		return BO_RUN;
	return barrier(s, now);
}

/* OnStageCreate GS:13159-13216 */
/* OnStageFileLoad (GS:13218-13222): right before P+'s hook at the stage file's load picks the
 * substage, the agreed one, so both machines load the same file. P+ draws its own with randi there
 * otherwise, from an RNG the match start has not seeded yet: the barrier's setup check then failed
 * against a Dolphin ("init block +0x14", Metal Cavern on a Wii, 2026-12-23). */
void bo_session_stage_file_load(BoSession *s)
{
	uint32_t seeds[3];
	if (s->phase != BO_PH_CONNECTED || s->await_scene_exit || !(is_host(s) || s->have_seed))
		return;
	bo_match_seeds(s->session_seed, s->match_index, seeds);
	pin_substage(s, seeds[0], 1);
}

int bo_session_stage_create(BoSession *s, uint64_t now)
{
	const BoMem *m = &s->env.mem;
	uint32_t seeds[3];
	bo_session_poll(s, now);
	if (bo_waiting_room(m))
		return BO_RUN;
	if (s->phase != BO_PH_CONNECTED || s->await_scene_exit || !(is_host(s) || s->have_seed))
		return BO_RUN;
	if (!s->did_frame0)
		return match_start(s, now) == MS_WAIT ? BO_WAIT : BO_RUN;
	/* seeded at the loop top already: the seeds again (not the serial counter), and the pin */
	bo_match_seeds(s->session_seed, s->match_index, seeds);
	bo_write_seeds(m, seeds);
	say(s, "bo_session: RNG seeded again at the stage's construction", 0);
	pin_substage(s, seeds[0], 0);
	return BO_RUN;
}

void bo_session_end_match(BoSession *s, const char *reason)
{
	if (in_match_phase(s))
		end_running(s, reason);
}

void bo_session_give_up(BoSession *s, const char *why)
{
	if (s->phase >= BO_PH_ENDED)
		return;
	fail(s, why, in_match_phase(s));
	send_leave(s, s->error, 0);
	s->disconnected = 1;
}

/* Stop (GS:10563-10589): leaving tells the peer at once, so it does not wait for the silence
 * timeout; a session that gave up says why. */
void bo_session_stop(BoSession *s)
{
	send_leave(s, s->phase == BO_PH_ERROR ? s->error : "", 0);
	if (in_match_phase(s))
		end_running(s, "stopped");
	if (!s->error[0])
		copy_str(s->error, sizeof(s->error), "stopped");
	s->phase = BO_PH_ENDED;
}

int bo_session_init(BoSession *s, const BoSessionConfig *cfg, const BoSessionEnv *env, uint64_t now)
{
	int frames;
	memset(s, 0, sizeof(*s));
	if (!cfg->gekko_magic || !env->send || !env->mem.r.ptr || (!cfg->host && (!cfg->peer_ip || !cfg->peer_port)) ||
	    cfg->num_stages > BO_STAGES_MAX || (cfg->num_stages && !cfg->stages))
		return -1;
	s->cfg = *cfg;
	s->env = *env;
	s->local_slot = cfg->room_slot ? (uint8_t)(cfg->room_slot - 1) : cfg->host ? 0 : 1;
	s->last_pickers = cfg->initial_pickers & 0x3;
	/* Connect GS:10056-10088: the joiner's peer is the host at its address, confirmed; a host
	 * that knows the joiner's address sends to it from the start, confirmed by its first message */
	if (cfg->peer_ip && cfg->peer_port) {
		s->peer.ip = cfg->peer_ip;
		s->peer.port = cfg->peer_port;
		s->peer.has_ip = 1;
		s->peer.confirmed = !cfg->host;
	}
	s->peer.rtt.rtt_us = -1;
	s->peer.rtt.pending = -1;
	s->have_seed = cfg->host;
	s->session_seed = cfg->host ? cfg->session_seed : 0;
	s->phase = BO_PH_CONNECTING;
	s->connecting_since = now;
	s->control_id = cfg->control_id;
	/* LockIn's defaults (GS.h:379-398) and a new session's lobby (GS:10165-10173) */
	s->lock.css = s->lock.kind = 0xFF;
	s->lock.stage = BO_NO_STAGE;
	s->lock.team = BO_NO_TEAM;
	s->peer.lock = s->lock;
	s->peer.behind = BO_ABSENT;
	s->last_winner = 0xFF;
	s->last_stage = BO_NO_STAGE;
	/* Online::PeerSilenceTimeoutMs (Timeouts.h): delay + 7 + 1 + 421 frames of 16683 us, in ms */
	frames = (cfg->input_delay < 0 ? 0 : cfg->input_delay) + 7 + 1 + 60 * 7 + 1;
	s->silence_us = (((uint32_t)frames * 16683u + 999u) / 1000u) * 1000u;
	s->ms_base_us = now;
	bo_reasm_init(&s->reasm, s->reasm_slots, 2);
	return 0;
}

void bo_session_set_extra(BoSession *s, const char *json, uint32_t len)
{
	/* SetLocalExtra: an empty object is not sent */
	s->extra_len = len > 2 && len <= BO_EXTRA_MAX ? len : 0;
	memcpy(s->extra, json, s->extra_len);
	s->extra[s->extra_len] = 0;
}

void bo_session_quality_ignore_ping(BoSession *s, int ignore)
{
	s->quality_ignore_ping = (uint8_t)(ignore != 0);
}

int bo_session_early(const BoSession *s)
{
	return !s->past_early || s->poor_start;
}

void bo_session_set_lock(BoSession *s, const BoLock *lock)
{
	const BoLock *o = &s->lock;
	BoLock l = *lock;
	bo_sanitize_port_values(l.pv);
	if (l.ready != o->ready || l.game != o->game || l.kind != o->kind || l.stage != o->stage || l.team != o->team ||
	    memcmp(l.pv, o->pv, BO_PORT_VALUES_SIZE) != 0) {
		Line m = {{0}, 0};
		ls(&m, "bo_session: local lock-in ");
		ls(&m, l.ready ? "ready" : "not ready");
		ls(&m, " for game ");
		lu(&m, l.game);
		ls(&m, " (char ");
		lx(&m, l.kind, 0);
		ls(&m, "/");
		lu(&m, l.costume);
		ls(&m, ", stage ");
		lx(&m, l.stage, 0);
		ls(&m, ")");
		emit(s, &m);
	}
	s->lock = l;
	decide_setup(s);
}

void bo_session_set_sss_cursor(BoSession *s, const BoSssCursor *cursor)
{
	s->local_sss_cursor = *cursor;
}

void bo_session_lobby(const BoSession *s, BoLobby *out)
{
	const uint32_t game = next_game(s);
	out->game = game;
	out->remote_ready = s->peer.left || locked_for(&s->peer.lock, game);
	out->pickers = stage_pickers(s);
	out->last_winner = s->last_winner;
	out->setup = s->setup.game == game ? &s->setup : 0;
	out->num_stages = allowed_stages(s, &out->stages);
	/* GS:10961-10968: peer's cursor for 1 s outside a match */
	memset(out->sss_cursors, 0, sizeof(out->sss_cursors));
	if (!in_match_phase(s) && !s->peer.left && s->peer.sss_cursor.on &&
	    (s->polled_at <= s->peer.sss_cursor_at || s->polled_at - s->peer.sss_cursor_at < 1000000u)) {
		out->sss_cursors[s->local_slot ^ 1u] = s->peer.sss_cursor;
	}
}

void bo_session_set_local_input(BoSession *s, const uint8_t pad[BO_PAD_SIZE])
{
	memcpy(s->local_input, pad, BO_PAD_SIZE);
	s->local_valid = 1;
}

int bo_session_drives_loop(const BoSession *s)
{
	return s->phase == BO_PH_RUNNING || s->phase == BO_PH_COUNTDOWN || s->phase == BO_PH_START_BARRIER;
}

const uint8_t *bo_session_pads(const BoSession *s)
{
	return s->pads_valid ? s->pads : 0;
}

int bo_session_is_host(const BoSession *s)
{
	return is_host(s);
}
