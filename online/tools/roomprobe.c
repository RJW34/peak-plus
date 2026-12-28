/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * roomprobe: PPOnline's room CSS against ppo_serve.c's rooms (rooms.c) on a PC, with a pretend game
 * on the PPOM block, against a local mm. One probe creates a room and writes its code to a file; the
 * other reads the file and joins. Both lock in for the room's next game (SESSION `game`), the room
 * starts it (room-start, a ticket of mode 3, the session on the released port), and once SESSION is
 * MATCH_READY the match is pretended: 1.5 s later the session's counters move on as end_running
 * leaves them (P1 won, P2 picks next), the game goes back to the room CSS, and the backend sends
 * room-back. Then the next game.
 *
 *   roomprobe <user.json> <server[:port]> create|join <codefile> [games] [seconds] [--rejoin=G]
 *
 * --rejoin=G (the creator): after room game G, leave the room and join it again (its slot 1 is free
 * again, the other player is the host in slot 2): the next games are played with the room's host in
 * slot 2. Exit 0 once `games` room games were MATCH_READY and each came back; 1 otherwise.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <intrin.h>
#include "../json.h"
#include "../ppo_serve.h"
#include "../ppw_net.h"
#include "../rooms.h"
#include "../match/bo_start.h"

static uint8_t mailbox[0x410], local[0x1A4], session[0x640];
static BoSession sess;
static uint32_t scratch[BO_START_SCRATCH_WII];
static char our_name[32];
static uint64_t t0_us;
static int games_back, room_lines;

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
static uint64_t now_us(void)
{
	LARGE_INTEGER f, c;
	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&c);
	return (uint64_t)(c.QuadPart * 1000000.0 / f.QuadPart) - t0_us;
}

/* the game's side of the mailbox */
static void post(uint8_t cmd, const uint8_t *payload, uint32_t n)
{
	const uint32_t seq = rd32(mailbox) + 1;
	uint8_t *slot = mailbox + 0x10 + ((seq - 1) % 4) * 0x80;
	memset(slot + 8, 0, 0x78);
	memcpy(slot + 8, payload, n);
	slot[4] = cmd;
	wr32(slot, seq);
	wr32(mailbox, seq);
}
static const uint8_t *poll_response(void)
{
	if (rd32(mailbox + 8) == rd32(mailbox + 12))
		return 0;
	wr32(mailbox + 12, rd32(mailbox + 8));
	return mailbox + 0x210;
}
static void room_op(uint8_t op, uint8_t arg, const char *code)
{
	uint8_t p[0x78];
	int i;
	memset(p, 0, sizeof(p));
	p[0] = op;
	p[1] = arg;
	for (i = 0; code && code[i] && i < 8; ++i)
		p[5 + 2 * i] = (uint8_t)code[i];
	post(0xD0, p, sizeof(p));
	printf("GAME  ROOM op %u arg %u %s\n", op, arg, code ? code : "");
}
static void lock_in(int ready, uint8_t game, uint8_t kind)
{
	uint8_t *l = local + 0x28;
	local[0x35] = 0;
	memset(local + 0x40, 0, 0x3C);
	l[4] = (uint8_t)ready;
	l[5] = 0x07;
	l[6] = kind;
	l[7] = 0;
	l[8] = 0xFF;
	l[9] = 0xFF;
	l[0x0B] = game;
	wr32(l, rd32(l) + 1);
	printf("GAME  lock-in: %s for game %u, char %02x\n", ready ? "ready" : "not ready", game, kind);
}

static const uint8_t *no_read(void *ctx, uint32_t a, uint32_t n) { (void)ctx; (void)a; (void)n; return 0; }
static uint8_t *no_write(void *ctx, uint32_t a, uint32_t n) { (void)ctx; (void)a; (void)n; return 0; }
static void send_fn(void *ctx, uint32_t ip, uint16_t port, const uint8_t *d, uint32_t n) { (void)ctx; ppw_fast_send(ip, port, d, n); }
static void sess_log(void *ctx, const char *line) { (void)ctx; printf("    [session] %s\n", line); }

/* as netprobe.cpp matchSession: a room's game on the room slots, the room's host deciding */
static BoSession *start(void *ctx, const MmResult *m, uint32_t host, uint16_t port, char *why)
{
	BoSessionConfig c;
	BoSessionEnv env;
	int i;
	uint32_t local_port = 0, ports = 0;
	(void)ctx;
	memset(&c, 0, sizeof(c));
	c.host = (uint8_t)(m->is_host != 0);
	for (i = 0; i < m->player_count; ++i) {
		ports |= 1u << (m->players[i].port & 31);
		if (m->players[i].is_local)
			local_port = m->players[i].port;
	}
	if (m->room_host) {
		if (m->player_count != 2 || ports != 0x6) {
			strcpy(why, "Peak+ plays room games of two players in slots 1 and 2.");
			return 0;
		}
		c.host = (uint8_t)(local_port == m->room_host);
		c.room_slot = (uint8_t)local_port;
		c.initial_pickers = m->room_pickers & 3;
	}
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
	printf("PROBE session: %s, our port P%u, host slot %u, first pickers 0x%x\n", c.host ? "host" : "joiner", sess.local_slot + 1,
	       m->room_host, c.initial_pickers);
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
	room_lines += strstr(line, "rooms: ") != 0;
	games_back += strstr(line, "rooms: room game over") != 0;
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
	PpoAccount acct;
	PpoBlock b;
	PpoEnv env = {start, stop, serve_log, 0};
	const int creator = argc > 3 && !strcmp(argv[3], "create");
	const char *codefile = argc > 4 ? argv[4] : "";
	int games = 3, rejoin = 0, i, ready_for = 0, played = 0, asked = 0, left_at_game = 0, matches_ready = 0;
	uint32_t seconds = 120, t_start, session_seq = 0, match_at = 0, next_poll = 0, room_serial = 0;
	char code[8] = "", line[200], *colon;
	uint8_t kind;
	for (i = 5; i < argc; ++i) {
		if (!strncmp(argv[i], "--rejoin=", 9))
			rejoin = atoi(argv[i] + 9);
		else if (i == 5)
			games = atoi(argv[i]);
		else if (i == 6)
			seconds = (uint32_t)atoi(argv[i]);
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc < 5) {
		fprintf(stderr, "usage: %s user.json server[:port] create|join codefile [games] [seconds] [--rejoin=G]\n", argv[0]);
		return 2;
	}
	memset(&acct, 0, sizeof(acct));
	if (read_user(argv[1], &acct) != 0)
		return fprintf(stderr, "%s: cannot read it\n", argv[1]), 2;
	strncpy(acct.server, argv[2], sizeof(acct.server) - 1);
	colon = strchr(acct.server, ':');
	acct.port = 43113;
	if (colon) {
		*colon = 0;
		acct.port = (uint16_t)atoi(colon + 1);
	}
	kind = creator ? 0x15 : 0x02;
	strncpy(our_name, acct.display_name, sizeof(our_name) - 1);
	t0_us = 0;
	t0_us = now_us();
	if (creator)
		remove(codefile);
	memset(&b, 0, sizeof(b));
	b.mailbox = mailbox;
	b.local = local;
	b.local_size = sizeof(local);
	b.session = session;
	b.session_size = sizeof(session);
	b.version = 15;
	ppo_serve_init(&b, &acct, &env);
	local[0x36] = 2; /* the online CSS, then the room CSS */
	t_start = ppw_time_ms();
	while (ppw_time_ms() - t_start < seconds * 1000 && played < games) {
		const uint8_t *r;
		const uint32_t now = ppw_time_ms();
		if (ppo_serve_session()) {
			static uint8_t buf[1504];
			uint32_t h;
			uint16_t p;
			int n;
			while ((n = ppw_fast_recv(&h, &p, buf, sizeof(buf))) > 0)
				bo_session_recv(&sess, h, p, buf, (uint32_t)n, now_us());
			bo_session_loop_top(&sess, now_us());
		}
		/* (before the backend's step: the other probe may end its session first) */
		if (match_at && (now - match_at > 1500 || (ppo_serve_session() && ppo_serve_session()->phase >= BO_PH_ENDED))) {
			BoSession *s = (BoSession *)ppo_serve_session();
			if (s) {
				s->match_index++;
				s->last_winner = 0;
				s->last_pickers = 2;
			}
			local[0x36] = 3;
			match_at = 0;
			++played;
			printf("PROBE room game %u: the pretend match is over (P1 won); back on the room CSS\n", ready_for);
			if (rejoin && creator && played == rejoin && !left_at_game) {
				left_at_game = played;
				Sleep(1500);
				room_op(3, 0, 0);
				for (i = 0; i < 60; ++i) {
					ppo_serve_step();
					Sleep(16);
				}
				room_op(2, 0, code);
				printf("PROBE left the room and joined %s again\n", code);
			}
		}
		ppo_serve_step();
		/* the room CSS: create or join once the online connection is up (a poll answers its line) */
		if (!asked && now - t_start > 3000) {
			if (creator) {
				room_op(1, 1, 0);
				asked = 1;
				local[0x36] = 3;
			} else {
				FILE *f = fopen(codefile, "rb");
				if (f) {
					size_t n = fread(code, 1, 4, f);
					fclose(f);
					code[n] = 0;
					if (n == 4) {
						room_op(2, 0, code);
						asked = 1;
						local[0x36] = 3;
					}
				}
			}
		} else if (asked && (int32_t)(now - next_poll) >= 0) {
			room_op(0, 0, 0);
			next_poll = now + 1000;
		}
		while ((r = poll_response()) != 0) {
			if (r[4] == 0xD0 && rd32(r + 8 + 4) != room_serial) {
				char shown[64];
				room_serial = rd32(r + 8 + 4);
				text(shown, r + 8 + 8, 63);
				printf("GAME  ROOM status: phase %u, error %u, slot %d, serial %u '%s'\n", r[8], r[9], r[10] == 0xFF ? -1 : r[10] + 1,
				       room_serial, shown);
			}
		}
		if (rd32(session) != session_seq) {
			const uint8_t *s = session;
			char n0[32], n1[32];
			session_seq = rd32(session);
			text(n0, s + 0x0C + 4, 16);
			text(n1, s + 0x8C + 4, 16);
			sprintf(line, "GAME  SESSION #%u: state %u mode %u game %u stage %02x%02x; room flags %02x code %.4s host P%u status %u mode %u; "
				"P1 '%s' slot %02x char %02x picks %u; P2 '%s' slot %02x char %02x picks %u",
				session_seq, s[4], s[5], s[6], s[8], s[9], s[0x213], (const char *)s + 0x214, s[0x218] + 1, s[0x219], s[0x21A],
				n0, s[0x0C + 0x38], s[0x0C + 0x3A], s[0x0C + 0x36], n1, s[0x8C + 0x38], s[0x8C + 0x3A], s[0x8C + 0x36]);
			puts(line);
			{
				int k, st = 0;
				for (k = 0; k < 64; ++k)
					st += __popcnt(s[0x280 + k]);
				printf("GAME  ROOM play: valid %u bestOf %u choice %u custom %u code '%.6s' name '%.31s'; %d stage bits; rules valid %u stocks %u\n",
				       s[0x240], s[0x241], s[0x242], s[0x243], (const char *)s + 0x244, (const char *)s + 0x24C, st, s[0x220],
				       s[0x222]);
			}
			if (creator && (s[0x213] & 1) && !code[0]) {
				FILE *f = fopen(codefile, "wb");
				memcpy(code, s + 0x214, 4);
				code[4] = 0;
				if (f) {
					fwrite(code, 1, 4, f);
					fclose(f);
				}
				printf("PROBE room code %s written to %s\n", code, codefile);
			}
		}
		/* in the room: lock in for the room's next game (SESSION `game`), as the room CSS does */
		if ((session[0x213] & 1) && !match_at && session[4] != 2 && ready_for != session[6] && session[6]) {
			ready_for = session[6];
			lock_in(1, (uint8_t)ready_for, kind);
		}
		/* MATCH_READY for the locked game: the match is pretended for 1.5 s */
		if (session[4] == 2 && session[6] == ready_for && !match_at && ppo_serve_session()) {
			match_at = now;
			++matches_ready;
			local[0x36] = 5;
			printf("RESULT room game %u MATCH_READY: stage %02x%02x, P1 char %02x, P2 char %02x\n", ready_for, session[8], session[9],
			       session[0x0C + 1], session[0x8C + 1]);
		}
		Sleep(16);
	}
	/* let the last room-back go out */
	for (i = 0; i < 120; ++i) {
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
		Sleep(16);
	}
	printf("RESULT %d of %d room games MATCH_READY, %d came back to the room\n", matches_ready, games, games_back);
	return matches_ready >= games && games_back >= games ? 0 : 1;
}
