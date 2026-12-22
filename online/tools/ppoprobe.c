/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ppoprobe: PPOnline's backend (ppo_serve.c) on a PC, against a local mm, with a pretend game on the
 * other side of the PPOM block: it posts what PPOnline's online CSS posts (online_menu.cpp:
 * GET_ONLINE_STATUS, FIND_OPPONENT with the code typed, GET_MATCH_STATE while searching or connected,
 * CLEANUP_CONNECTION) and prints what it reads back: each MatchState change, LOCAL and SESSION. The
 * session on the released port is a real bo_session (no game memory: it never starts a match).
 * Polled once a frame (16 ms), as the Wii's loop top polls it.
 *
 * Stage 3 (games > 0): the pretend game also locks in as PPOnline's CSS does (ppom.cpp writeLockIn
 * into LOCAL: game 1 at the search's start; a picker's STAGE_PENDING, then its pick once LOCAL says
 * the other player is ready (Direct, anyone picks); the next game's lock-in once SESSION's game moved
 * on), and waits for SESSION MATCH_READY of that game (the CSS leaves for the match then), printing
 * its setup. The match itself needs game memory, which a PC does not have: 1.5 s after MATCH_READY the
 * probe moves the session's counters on as bo_session's end_running does after a game set that P1
 * won (match_index + 1, last winner P1, P2 picks next), and the next game's lock-in follows.
 *
 *   ppoprobe <user.json> <server[:port]> <direct|unranked|modeNumber> [targetCode|@other.json] [seconds] [cleanupAfterMs]
 *            [searches] [games] [charKind]
 *
 * user.json: uid, playKey, connectCode, displayName (Brawl Online's launcher file). Nothing of it is
 * printed but the name and code. cleanupAfterMs: CLEANUP_CONNECTION that long after the search
 * started (the player backing out); 0: never. searches (default 1): once a search is back to IDLE
 * (backed out, or the other player left), the next one starts 1.5 s later, as a player pressing
 * START again; `seconds` is per search. Exit code 0 when every search reached "connected" (mmState
 * 4, LOCAL state 2, both names in SESSION) and, with games > 0, MATCH_READY for that many games; 1
 * otherwise. charKind: the character locked in (default 0x15).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "../json.h"
#include "../ppo_serve.h"
#include "../ppw_net.h"

static uint8_t mailbox[0x410], local[0x1A4], session[0x640];
static uint8_t lock_kind = 0x15;

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}
static void text(char *out, const uint8_t *p, int max)
{
	int i;
	for (i = 0; i < max && (p[2 * i] || p[2 * i + 1]); ++i)
		out[i] = p[2 * i] ? '?' : (char)p[2 * i + 1];
	out[i] = 0;
}
static void put(uint8_t *p, const char *s, int max)
{
	int i;
	for (i = 0; s[i] && i < max - 1; ++i) {
		p[2 * i] = 0;
		p[2 * i + 1] = (uint8_t)s[i];
	}
	p[2 * i] = p[2 * i + 1] = 0;
}

/* The game's side of the mailbox (ppom.cpp post / pollResponse) */
static uint32_t post(uint8_t cmd, const uint8_t *payload, uint32_t n)
{
	const uint32_t seq = rd32(mailbox) + 1;
	uint8_t *slot = mailbox + 0x10 + ((seq - 1) % 4) * 0x80;
	memset(slot + 8, 0, 0x78);
	memcpy(slot + 8, payload, n);
	slot[4] = cmd;
	wr32(slot, seq);
	wr32(mailbox, seq);
	return seq;
}
static const uint8_t *poll_response(void)
{
	if (rd32(mailbox + 8) == rd32(mailbox + 12))
		return 0;
	wr32(mailbox + 12, rd32(mailbox + 8));
	return mailbox + 0x210;
}

/* The game's lock-in (ppom.cpp writeLockIn / setLockInStage): the controller (GameCube port 1), the
 * buttons above the asl byte, the player's port values (none), then the lock-in, its seq last. */
static void lock_in(int ready, uint16_t stage, uint8_t game)
{
	uint8_t *l = local + 0x28;
	local[0x35] = 0;
	local[0x1A0] = 0;
	memset(local + 0x40, 0, 0x3C);
	l[4] = (uint8_t)ready;
	l[5] = 0x07;
	l[6] = lock_kind;
	l[7] = 0;
	l[8] = (uint8_t)(stage >> 8);
	l[9] = (uint8_t)stage;
	l[0x0A] = 0;
	l[0x0B] = game;
	wr32(l, rd32(l) + 1);
	printf("GAME  LOCAL lock-in #%u: %s for game %u, char %02x, stage %04x\n", rd32(l), ready ? "ready" : "not ready", game,
	       lock_kind, stage);
}
static void lock_stage(uint16_t stage)
{
	uint8_t *l = local + 0x28;
	l[8] = (uint8_t)(stage >> 8);
	l[9] = (uint8_t)stage;
	wr32(l, rd32(l) + 1);
	printf("GAME  LOCAL lock-in #%u: stage %04x\n", rd32(l), stage);
}

/* ---- the session ops: a bo_session on the released port */

static BoSession sess;
static uint32_t scratch[BO_START_SCRATCH_WII];
static char our_name[32];
static uint64_t t0_us;
static uint64_t now_us(void)
{
	LARGE_INTEGER f, c;
	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&c);
	return (uint64_t)(c.QuadPart * 1000000.0 / f.QuadPart) - t0_us;
}
static const uint8_t *no_read(void *ctx, uint32_t a, uint32_t n) { (void)ctx; (void)a; (void)n; return 0; }
static uint8_t *no_write(void *ctx, uint32_t a, uint32_t n) { (void)ctx; (void)a; (void)n; return 0; }
static void send_fn(void *ctx, uint32_t ip, uint16_t port, const uint8_t *d, uint32_t n)
{
	(void)ctx;
	ppw_fast_send(ip, port, d, n);
}
static void sess_log(void *ctx, const char *line) { (void)ctx; printf("    [session] %s\n", line); }

static BoSession *start(void *ctx, const MmResult *m, uint32_t host, uint16_t port, char *why)
{
	BoSessionConfig c;
	BoSessionEnv env;
	(void)ctx;
	memset(&c, 0, sizeof(c));
	c.host = (uint8_t)(m->is_host != 0);
	c.peer_ip = host;
	c.peer_port = port;
	c.name = our_name;
	c.game_id = "RSBE01";
	c.session_seed = ppw_random();
	c.control_id = ppw_random();
	c.gekko_magic = (uint16_t)(ppw_random() % 0xFFFF + 1);
	c.input_delay = 2;
	c.pin_screen = 1;
	c.anyone_picks = (uint8_t)(m->anyone_picks != 0);
	c.alternate_stages = (uint8_t)(m->alternate_stages != 0);
	memset(&env, 0, sizeof(env));
	env.send = send_fn;
	env.log = sess_log;
	env.mem.r.ptr = no_read;
	env.mem.w = no_write;
	env.scratch = scratch;
	env.scratch_words = BO_START_SCRATCH_WII;
	if (bo_session_init(&sess, &c, &env, now_us()) != 0) {
		strcpy(why, "bo_session_init refused the config");
		return 0;
	}
	return &sess;
}
static void stop(void *ctx, BoSession *s)
{
	(void)ctx;
	bo_session_stop(s);
	printf("    [session] stopped: %s\n", s->error);
}
static void serve_log(void *ctx, const char *line)
{
	(void)ctx;
	printf("%7u  [ppo] %s\n", ppw_time_ms() % 10000000, line);
}

static int read_user(const char *path, PpoAccount *a)
{
	static char buf[4096];
	JsonSpan j, v;
	FILE *f = fopen(path, "rb");
	size_t n;
	if (!f)
		return -1;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	j.p = buf;
	j.n = (uint32_t)n;
	if (json_get(j, "uid", &v) == 0) json_string(v, a->uid, sizeof(a->uid));
	if (json_get(j, "playKey", &v) == 0) json_string(v, a->play_key, sizeof(a->play_key));
	if (json_get(j, "connectCode", &v) == 0) json_string(v, a->connect_code, sizeof(a->connect_code));
	if (json_get(j, "displayName", &v) == 0) json_string(v, a->display_name, sizeof(a->display_name));
	return 0;
}

int main(int argc, char **argv)
{
	static const char *const ms_names[] = {"IDLE", "INITIALIZING", "MATCHMAKING", "OPPONENT_CONNECTING",
					       "CONNECTION_SUCCESS", "ERROR"};
	PpoAccount acct, other;
	PpoBlock b;
	PpoEnv env = {start, stop, serve_log, 0};
	char target[32] = "", *colon;
	uint8_t req[0x78];
	uint32_t seconds, cleanup_ms, t_start, local_seq = 0, session_seq = 0;
	int mode, last_ms = -1, phase = 0, connected = 0, cleaned = 0, saw_idle_after = 0, status_done = 0;
	int pending = 0, searches, connections = 0, last_sp = -1;
	uint32_t next_search = 0;
	int games, games_ready = 0, ready_game = 0;
	uint32_t match_over_at = 0, done_at = 0;

	setvbuf(stdout, NULL, _IONBF, 0); /* every line out, also before a crash */
	if (argc < 4) {
		fprintf(stderr, "usage: %s user.json server[:port] direct|unranked [targetCode|@other.json] [seconds] [cleanupAfterMs]\n",
			argv[0]);
		return 2;
	}
	memset(&acct, 0, sizeof(acct));
	memset(&other, 0, sizeof(other));
	if (read_user(argv[1], &acct) != 0) {
		fprintf(stderr, "%s: cannot read it\n", argv[1]);
		return 2;
	}
	strncpy(acct.server, argv[2], sizeof(acct.server) - 1);
	colon = strchr(acct.server, ':');
	acct.port = 43113;
	if (colon) {
		*colon = 0;
		acct.port = (uint16_t)atoi(colon + 1);
	}
	mode = strcmp(argv[3], "unranked") == 0 ? 1 : strcmp(argv[3], "direct") == 0 ? 2 : atoi(argv[3]); /* or PPOnline's number */
	if (argc > 4 && argv[4][0] == '@') {
		if (read_user(argv[4] + 1, &other) != 0)
			return 2;
		strcpy(target, other.connect_code);
	} else if (argc > 4) {
		strncpy(target, argv[4], sizeof(target) - 1);
	}
	seconds = argc > 5 ? (uint32_t)atoi(argv[5]) : 40;
	cleanup_ms = argc > 6 ? (uint32_t)atoi(argv[6]) : 0;
	searches = argc > 7 ? atoi(argv[7]) : 1;
	games = argc > 8 ? atoi(argv[8]) : 0;
	if (argc > 9)
		lock_kind = (uint8_t)strtoul(argv[9], 0, 0);
	strncpy(our_name, acct.display_name, sizeof(our_name) - 1);
	t0_us = 0;
	t0_us = now_us();
	printf("ppoprobe: \"%s\" %s, %s %s, %u s%s\n", acct.display_name, acct.connect_code, mode == 2 ? "Direct" : "Unranked",
	       mode == 2 ? target : "", seconds, cleanup_ms ? ", then CLEANUP_CONNECTION" : "");

	memset(&b, 0, sizeof(b));
	b.mailbox = mailbox;
	b.local = local;
	b.local_size = sizeof(local);
	b.session = session;
	b.session_size = sizeof(session);
	b.version = 15;
	ppo_serve_init(&b, &acct, &env);

	t_start = ppw_time_ms();
	while ((ppw_time_ms() - t_start < seconds * 1000 || next_search) && !(done_at && ppw_time_ms() >= done_at)) {
		const uint8_t *r;
		/* the session's datagrams in and its loop top, as session.cpp's sessionLoopTop */
		if (ppo_serve_session()) {
			static uint8_t buf[1504];
			uint32_t h;
			uint16_t p;
			int n;
			while ((n = ppw_fast_recv(&h, &p, buf, sizeof(buf))) > 0)
				bo_session_recv(&sess, h, p, buf, (uint32_t)n, now_us());
			bo_session_loop_top(&sess, now_us());
		}
		ppo_serve_step();

		/* the game */
		r = poll_response();
		if (r) {
			const uint8_t *pl = r + 8;
			pending = 0;
			if (r[4] == 0xB9 && !status_done) {
				char n[20], c[12];
				text(n, pl + 2, 16);
				text(c, pl + 0x22, 9);
				printf("GAME  GET_ONLINE_STATUS: state %u name \"%s\" code \"%s\"\n", pl[0], n, c);
				status_done = 1;
				next_search = ppw_time_ms();
			} else if (r[4] == 0xB3) {
				char pn[20], pc[12], err[121];
				text(pn, pl + 4, 16);
				text(pc, pl + 0x24, 9);
				text(err, pl + 0x38, 120);
				if (pl[0] != last_ms || pl[2] != last_sp)
					printf("GAME  match state %u %s: role %u, session phase %u, peer \"%s\" \"%s\"%s%s  (+%u ms)\n",
					       pl[0], pl[0] < 6 ? ms_names[pl[0]] : "?", pl[1], pl[2], pn, pc, pl[0] == 5 ? " error: " : "",
					       pl[0] == 5 ? err : "", ppw_time_ms() - t_start);
				if (connected && pl[0] == 0 && !cleaned) {
					printf("GAME  back to IDLE: the connection went away (the CSS plays its back sound)\n");
					saw_idle_after = 1;
					phase = 0;
				}
				last_ms = pl[0];
				last_sp = pl[2];
				if (pl[0] == 5 || pl[0] == 0)
					phase = 0; /* the CSS stops polling */
			}
		}
		/* START on the CSS: the search (the keypad's code) */
		if (next_search && !pending && (int32_t)(ppw_time_ms() - next_search) >= 0) {
			memset(req, 0, sizeof(req));
			req[0] = (uint8_t)mode;
			req[1] = 0x07; /* Fox */
			req[2] = 0;
			req[3] = 0xFF;
			put(req + 4, target, 9);
			post(0xB4, req, 0x18);
			if (games > 0)
				lock_in(1, 0xFFFF, 1); /* the search locks in for game 1 (startSearch) */
			pending = 1;
			phase = 1;
			next_search = 0;
			connected = cleaned = saw_idle_after = 0;
			last_ms = -1;
			--searches;
			t_start = ppw_time_ms();
			printf("GAME  FIND_OPPONENT posted (code \"%s\")\n", target);
		}
		if (!status_done && !pending) {
			post(0xB9, req, 0);
			pending = 1;
		}
		/* the CSS polls GET_MATCH_STATE while it searches or is connected (one at a time) */
		if (phase && !pending) {
			memset(req, 0, sizeof(req));
			post(0xB3, req, 0);
			pending = 1;
		}
		if (cleaned && !saw_idle_after && ppo_serve_mm_state() == 0 && local[4] == 0 && !ppo_serve_session()) {
			saw_idle_after = 1;
			printf("GAME  IDLE after the cleanup: no search, no session, LOCAL state 0\n");
		}
		if (saw_idle_after && searches > 0 && !next_search)
			next_search = ppw_time_ms() + 1500;
		if (cleanup_ms && !cleaned && phase && ppw_time_ms() - t_start >= cleanup_ms) {
			post(0xBA, req, 0);
			cleaned = 1;
			phase = 0;
			printf("GAME  CLEANUP_CONNECTION posted (+%u ms)\n", ppw_time_ms() - t_start);
		}
		/* LOCAL and SESSION */
		if (rd32(local) != local_seq) {
			char pn[20];
			local_seq = rd32(local);
			text(pn, local + 8, 16);
			printf("GAME  LOCAL #%u: state %u, localPort %u, remoteReady %u, disconnected %u, peerName \"%s\"\n",
			       local_seq, local[4], local[5], local[6], local[7], pn);
		}
		if (rd32(session) != session_seq) {
			char n0[20], n1[20], c0[12], c1[12];
			int k, starters = 0;
			session_seq = rd32(session);
			text(n0, session + 0x0C + 4, 16);
			text(c0, session + 0x0C + 0x24, 9);
			text(n1, session + 0x8C + 4, 16);
			text(c1, session + 0x8C + 0x24, 9);
			for (k = 0; k < 0x100; ++k)
				starters += (session[0x280 + k / 8] >> (k % 8)) & 1;
			printf("GAME  SESSION #%u: state %u mode %u game %u lastWinner %02x stage %04x asl %02x/%02x numPlayers %u | P1 \"%s\" %s "
			       "picks %u present %u char %02x/%u | P2 \"%s\" %s picks %u present %u char %02x/%u | rules valid %u style %u "
			       "stocks %u time %u stamina type %u | anyonePicks %u, %d starter stages\n",
			       session_seq, session[4], session[5], session[6], session[7], session[8] << 8 | session[9], session[0xA],
			       session[0x2E5], session[0xB], n0, c0, session[0x0C + 0x36], session[0x0C], session[0x0D],
			       session[0x0E], n1, c1, session[0x8C + 0x36], session[0x8C], session[0x8D], session[0x8E],
			       session[0x220], session[0x221], session[0x222], session[0x223], session[0x2C8], session[0x240 + 0x36],
			       starters);
		}
		if (!connected && last_ms == 4 && local[4] == 2 && session[0x0C + 4 + 1] && session[0x8C + 4 + 1]) {
			connected = 1;
			++connections;
			printf("GAME  CONNECTED: mmState 4, LOCAL state 2, both names in SESSION (+%u ms)\n", ppw_time_ms() - t_start);
		}
		/* PPOnline's CSS (online_menu.cpp tickConnected), stage 3 */
		if (games > 0 && connected && local[4] == 2 && local[5] < 2 && ppo_serve_session()) {
			const uint8_t port = local[5], se_game = session[6];
			/* picksStage (online_menu.cpp 1019-1036): Direct only; anyone picks: this player's flag, else
			 * the lowest port with it */
			const int anyone = session[0x240 + 0x36] != 0;
			const int lowest = session[0x0C + 0x36] ? 0 : session[0x8C + 0x36] ? 1 : -1;
			const int picks = mode == 2 && (anyone ? session[0x0C + port * 0x80 + 0x36] != 0 : lowest == port);
			const uint8_t locked_game = local[0x28 + 0x0B];
			const uint16_t stage = (uint16_t)(local[0x28 + 8] << 8 | local[0x28 + 9]);
			if (match_over_at && ppw_time_ms() >= match_over_at) {
				/* the pretend match: end_running's counters after a game set P1 won */
				BoSession *s = (BoSession *)ppo_serve_session();
				match_over_at = 0;
				s->match_index++;
				s->last_winner = 0;
				s->last_pickers = 0x2;
				printf("GAME  pretend match of game %u over: P1 won, back to the CSS (session match index %u)\n", ready_game,
				       s->match_index);
			} else if (!match_over_at && session[4] == 1 && se_game != locked_game && se_game > ready_game) {
				lock_in(1, picks ? 0xFFFE : 0xFFFF, se_game); /* the next game's (lockIn: a picker picks next) */
			} else if (!match_over_at && session[4] == 1 && se_game == locked_game && stage == 0xFFFF && picks && anyone) {
				lock_stage(0xFFFE); /* game 1's search lock-in, once SESSION says this player picks */
			} else if (!match_over_at && session[4] == 1 && stage == 0xFFFE && local[6]) {
				/* the stage select once the other player is ready: a starter (the first for the
				 * host's port, the last for the joiner's) */
				int k, pick = -1;
				for (k = 0; k < 0x100; ++k) {
					if ((session[0x280 + k / 8] >> (k % 8)) & 1) {
						if (pick < 0 || port == 1)
							pick = k;
					}
				}
				lock_stage((uint16_t)(pick < 0 ? 0x01 : pick));
			}
			if (session[4] == 2 && se_game == locked_game && se_game > ready_game) {
				ready_game = se_game;
				++games_ready;
				printf("GAME  MATCH_READY game %u: stage %04x asl %02x, P1 char %02x/%u, P2 char %02x/%u, numPlayers %u "
				       "(+%u ms)\n",
				       se_game, session[8] << 8 | session[9], session[0xA], session[0x0D], session[0x0E], session[0x8D],
				       session[0x8E], session[0xB], ppw_time_ms() - t_start);
				if (games_ready < games)
					match_over_at = ppw_time_ms() + 1500;
				else
					done_at = ppw_time_ms() + 2500; /* the other side's MATCH_READY may come a little later */
			}
		}
		Sleep(16);
	}
	printf("ppoprobe: %d connection(s) reached, %d search(es) not started; last: %s%s", connections, searches,
	       connected ? "reached connected" : "did not reach connected",
	       cleaned ? (saw_idle_after ? "; IDLE after the cleanup" : "; no IDLE after the cleanup") : "");
	if (games > 0)
		printf("; MATCH_READY for %d of %d game(s)", games_ready, games);
	printf("\n");
	return connections > 0 && searches == 0 && (connected || saw_idle_after) && games_ready >= games ? 0 : 1;
}
