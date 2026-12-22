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
 *   ppoprobe <user.json> <server[:port]> <direct|unranked|ranked|modeNumber> [targetCode|@other.json] [seconds] [cleanupAfterMs]
 *            [searches] [games] [charKind] [--delay=ms] [--ping=play|cancel|none] [--winners=P,P,..] [--desync=G,G,..]
 *            [--expect=set|ping|cancel|left|opponent|quality] [--pad=N] --accounts=URL [--ca=anchor.bin]
 *            [--leave=found|ping|G] [--die=G] [--quality=G:link|self|peer] [--report-wait=s]
 *
 * Ranked (user.json needs nothing more, the probe's account says "ranked"):
 * two probes queue Ranked against each other and play a whole set on the PPOM block as PPOnline's
 * Ranked CSS does (online_menu.cpp): the search locks in for game 0, then GP_FETCH_STEP and
 * GET_MATCH_STATE in turn each frame; the ping popup answered with --ping (default play); a
 * character step locks in for SESSION's game; a strike, ban or pick takes the first selectable stage
 * (the host's port) or the last (the joiner's); a desynced game's step readies up. The match is
 * pretended as before, with the session's result as end_running leaves it: the set game's winner
 * by --winners (in-game ports, default 0,1,0), or, for a session game named in --desync, a desync
 * with the same frame records on both machines (so the host's restart from the agreed frame, its
 * "dsr" and "rs" and SESSION's restore run for real); the session's third desync cancels the set.
 * --delay holds each of the session's outgoing datagrams that long (the ping check's round trip).
 * --pad: the lock-ins' controller (LOCAL lockPad; 4-7 a Wii Remote, which Ranked refuses).
 * The backend's own lines ("Ranked: ...") are the set as this machine saw it; RESULT lines are the
 * probe's. Exit 0 when the set ended as --expect says (default: played to its end, the connection
 * closed by the backend afterwards).
 *
 * --chat=<chat-identity.key>: the chat member (online/chat/chat_member.c, as the Wii's PPWCHAT.rel without
 * the drawing) on ppo_serve.c's online connection: the probe prints every chat
 * line it shows (CHAT lines), and with --chat the exit code also needs a line from someone else. The
 * other side's chat member is BO's mmclient on that account (`mmclient online --chat --say ...`).
 * With "disableChat": true in user.json (the installer's copy of Brawl Online's Disable Chat) --chat is
 * ignored, as the Wii skips its chat module: no chatKey goes out.
 * --quick[=quick-chat.json]: quick chat as the Wii's pads hook drives it (chat_member_pads): once someone
 * can read, D-pad presses on GameCube port 0 send each of the 16 messages (the file's, else the
 * defaults) in turn, 2.1 s apart, on the CSS only (LOCAL screen 2 or 4; 5 during a pretend match);
 * QUICK lines say what was sent or refused, and the exit code also needs all 16 sent. --hidden=file:
 * the ignore list (chat-hidden.json); an ignored player's lines are printed as hidden.
 * Ranked's reports (R5, ranked_report.c): --accounts is the accounts server (ppw_net.json's
 * "accounts"; Ranked is refused without it), --ca a trust anchor for a local TLS endpoint (a file of
 * u16 BE DN length, the DN, u8 curve, u8 point length, the point; the shipped anchors otherwise).
 * Leaves: --leave=found posts CLEANUP_CONNECTION once mm found the match (mmState 3, before the session),
 * --leave=ping at the set's ping check (before the stage select), --leave=G at set game G's first
 * character, strike or ban step (G 1: early; 2: mid-set); --die=G ends the process there without a
 * word (a console switched off); --quality=G:cause ends pretend game G as a quality abort seen with
 * that cause (both probes give it, each with its own cause: the probe has no running frames to make one
 * for real). After the set the probe waits for the reports and the result poll (--report-wait, default
 * 30 s), then asks GET_RANK and prints the rating.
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
#include "../match/bo_setup_hash.h"
#include "../chat/chat_member.h"
#include "../online.h"
#include "../ranked_report.h"

static uint8_t mailbox[0x410], local[0x1A4], session[0x640];
static uint8_t lock_kind = 0x15;

/* Ranked options and what the backend's lines said */
static uint32_t delay_ms;
static uint8_t lock_pad; /* --pad=N */
static int ping_answer = 0xF1; /* 0: none */
static int winners[16] = {0, 1, 0}, n_winners = 3;
static uint32_t desync_games[16];
static int n_desync;
static int set_over, ping_ended, cancelled, left_logged, opp_logged, quality_logged;
static int reports_ok, reports_gave_up, results_ok;
static int leave_now;
static int leave_game = -1, die_game, quality_game, quality_cause; /* leave_game: -1 none, -2 found, 0 ping */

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
	local[0x35] = lock_pad; /* the controller: 0-3 GameCube, 4-7 Wii Remote */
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
/* --delay: the session's datagrams leave delay_ms after they were sent (in order) */
#define HELD_MAX 1024
static struct {
	uint32_t due, ip, n;
	uint16_t port;
	uint8_t d[1504];
} held[HELD_MAX];
static uint32_t held_head, held_tail;
static void send_fn(void *ctx, uint32_t ip, uint16_t port, const uint8_t *d, uint32_t n)
{
	(void)ctx;
	if (!delay_ms || n > sizeof(held[0].d) || held_tail - held_head == HELD_MAX) {
		ppw_fast_send(ip, port, d, n);
		return;
	}
	held[held_tail % HELD_MAX].due = ppw_time_ms() + delay_ms;
	held[held_tail % HELD_MAX].ip = ip;
	held[held_tail % HELD_MAX].port = port;
	held[held_tail % HELD_MAX].n = n;
	memcpy(held[held_tail % HELD_MAX].d, d, n);
	++held_tail;
}
static void send_held(void)
{
	while (held_head != held_tail && (int32_t)(ppw_time_ms() - held[held_head % HELD_MAX].due) >= 0) {
		ppw_fast_send(held[held_head % HELD_MAX].ip, held[held_head % HELD_MAX].port, held[held_head % HELD_MAX].d,
			      held[held_head % HELD_MAX].n);
		++held_head;
	}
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
	c.ranked = (uint8_t)(m->mode == MM_MODE_RANKED);
	memset(&env, 0, sizeof(env));
	env.decide = c.ranked ? ppo_serve_decide : 0;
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
	set_over |= strstr(line, "; set over, ") != 0;
	ping_ended |= strstr(line, "the set ended in its ping check") != 0;
	cancelled |= strstr(line, " cancelled at game ") != 0;
	left_logged |= strstr(line, "Ranked: leaving set ") != 0;
	opp_logged |= strstr(line, "Ranked: the opponent left set ") != 0;
	quality_logged |= strstr(line, " aborted for its match quality") != 0;
	reports_ok += strstr(line, " reported (") != 0;
	reports_gave_up += strstr(line, "; gave up after ") != 0;
	results_ok += strstr(line, "Ranked: result of ") && strstr(line, ", rating ");
}

static void ints(const char *s, int *out, int *n, int cap)
{
	*n = 0;
	while (*s && *n < cap) {
		out[(*n)++] = atoi(s);
		while (*s && *s != ',')
			++s;
		if (*s)
			++s;
	}
}

/* The pretend match's end as bo_session's end_running leaves the session (bo_session.c): the match
 * index on, the result for the game (and its seq), the winner; a desync's frame records, our
 * checksums of the last 240 confirmed frames and the restart pending, the same on both machines. */
static void pretend_end(BoSession *s, int desync, int winner)
{
	BoGameResult r;
	memset(&r, 0, sizeof(r));
	r.game = s->match_index + 1;
	r.stage = s->setup.stage;
	r.asl = s->setup.asl;
	r.quitter = 0xFF;
	r.present[0] = r.present[1] = 1;
	r.char_kind[0] = s->setup.players[0].kind;
	r.char_kind[1] = s->setup.players[1].kind;
	r.frames = 3600;
	s->match_index++;
	s->past_early = 1; /* a real match's 3,600 frames passed the set's early part (bo_session.c match_quality) */
	if (desync) {
		int32_t f;
		BoRecovery *rl = &s->recovery;
		s->session_desyncs++;
		s->desynced = 1;
		s->desync_cancelled = (uint8_t)(s->session_desyncs >= BO_DESYNC_LIMIT);
		r.end = BO_END_DESYNC;
		r.winner = 0xFF;
		r.cancelled = s->desync_cancelled;
		if (!r.cancelled) {
			for (f = 299 - BO_REC_RING + 1; f <= 299; ++f) {
				BoFrameRec *x = &s->rec[(uint32_t)f % BO_REC_RING];
				x->frame = f;
				x->checksum = 0x9E3779B9u * (uint32_t)(f + 1) | 1;
				x->frames_left = 28800 - (uint32_t)f;
				x->stocks[0] = 3;
				x->stocks[1] = 2;
				x->damage[0] = 0x422A0000; /* 42.5 */
				x->damage[1] = 0x41200000; /* 10.0 */
			}
			rl->valid = 1;
			rl->match = s->match_index - 1;
			rl->from = 60;
			rl->n = BO_RECOVERY_WINDOW;
			for (f = 0; f < BO_RECOVERY_WINDOW; ++f)
				rl->crcs[f] = s->rec[(uint32_t)(60 + f) % BO_REC_RING].checksum;
			s->recovery_setup = s->setup;
			s->recovery_pending = 1;
		}
	} else {
		r.end = BO_END_GAME_SET;
		r.winner = (uint8_t)winner;
		r.stocks[winner] = 2;
		r.damage[winner] = 0x41A4CCCD;     /* 20.6f: its report says 20.6 */
		r.damage[winner ^ 1] = 0x4315999A; /* 149.6f */
		s->last_winner = (uint8_t)winner;
		s->last_pickers = (uint8_t)(1u << (winner ^ 1));
	}
	s->result = r;
	++s->result_seq;
	{
		/* the spectate-end's gameUid, as ppo_serve.c sends it (the same on both machines) */
		uint8_t uid[16];
		int k;
		bo_game_uid(mm_result()->match_id, r.game, s->session_seed, s->match_index - 1, s->setup_key, s->setup_key_len, uid);
		printf("RESULT game %u stage %04x: %s; gameUid ", r.game, r.stage,
		       desync ? (r.cancelled ? "desync, the session's third: cancelled" : "desync, played again") : winner ? "P2 won" : "P1 won");
		for (k = 0; k < 16; ++k)
			printf("%02x", uid[k]);
		printf("\n");
	}
}

/* --ca: one trust anchor (the file's layout in the header comment) */
static int read_anchor(const char *path)
{
	static unsigned char b[1024];
	static br_x509_trust_anchor ta;
	FILE *f = fopen(path, "rb");
	size_t n;
	uint32_t dn;
	if (!f)
		return -1;
	n = fread(b, 1, sizeof(b), f);
	fclose(f);
	dn = (uint32_t)b[0] << 8 | b[1];
	if (n < 4 || 2 + dn + 2 > n || 2 + dn + 2 + b[2 + dn + 1] > n)
		return -1;
	ta.dn.data = b + 2;
	ta.dn.len = dn;
	ta.flags = BR_X509_TA_CA;
	ta.pkey.key_type = BR_KEYTYPE_EC;
	ta.pkey.key.ec.curve = b[2 + dn];
	ta.pkey.key.ec.qlen = b[2 + dn + 1];
	ta.pkey.key.ec.q = b + 2 + dn + 2;
	rr_test_ta = &ta;
	rr_test_ta_n = 1;
	return 0;
}

/* The pretend match of a game ends as a quality abort (--quality): what bo_session's match_quality
 * leaves on this machine (bo_session.c), then its poll ends the session as a disconnect. */
static void pretend_quality(BoSession *s, int cause)
{
	s->quality_cause = (uint8_t)cause;
	s->quality_aborted = 1;
	s->peer_left = 1;
	strcpy(s->peer_left_reason, "match quality");
	printf("RESULT the pretend game ends as a quality abort, cause %d\n", cause);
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

static void chat_log(const char *line) { printf("chat log: %s\n", line); }

/* A whole small file (the chat files), 0-terminated; its length, or -1. */
static int read_file(const char *path, char *buf, uint32_t max)
{
	FILE *f = fopen(path, "rb");
	size_t n;
	if (!f)
		return -1;
	n = fread(buf, 1, max - 1, f);
	fclose(f);
	buf[n] = 0;
	return (int)n;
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
	/* Ranked */
	static uint8_t step[0x130];
	char *pos[16], expect = 's', step_key[200] = "", notice[121] = "", accounts[96] = "";
	uint32_t report_wait = 30, ended_at = 0;
	int argn = 0, i, have_step = 0, fetch_turn = 0, games_done = 0, ranked_idle = 0, rank_asked = 0;
	uint32_t act_seq = 0, quiet_until = 0;
	const char *chat_key_path = 0, *quick_path = 0, *hidden_path = 0;
	uint32_t chat_serial = 0;
	int chat_others = 0, chat_hidden = 0, disable_chat = 0;
	/* quick chat: the next message, the press under way (0 none, 1 group pressed, 2 let go, 3 sent) */
	int quick = 0, q_next = 0, q_step = 0, q_sent = 0, q_refused = 0, q_presses = 0, q_masked = 0;
	uint32_t q_at = 0, q_chosen = 0;

	for (i = 0; i < argc; ++i) {
		if (!strncmp(argv[i], "--delay=", 8))
			delay_ms = (uint32_t)atoi(argv[i] + 8);
		else if (!strncmp(argv[i], "--ping=", 7))
			ping_answer = !strcmp(argv[i] + 7, "cancel") ? 0xF2 : !strcmp(argv[i] + 7, "none") ? 0 : 0xF1;
		else if (!strncmp(argv[i], "--winners=", 10))
			ints(argv[i] + 10, winners, &n_winners, 16);
		else if (!strncmp(argv[i], "--desync=", 9))
			ints(argv[i] + 9, (int *)desync_games, &n_desync, 16);
		else if (!strncmp(argv[i], "--pad=", 6))
			lock_pad = (uint8_t)atoi(argv[i] + 6);
		else if (!strncmp(argv[i], "--expect=", 9))
			expect = argv[i][9];
		else if (!strncmp(argv[i], "--chat=", 7))
			chat_key_path = argv[i] + 7;
		else if (!strncmp(argv[i], "--quick", 7) && (argv[i][7] == 0 || argv[i][7] == '=')) {
			quick = 1;
			quick_path = argv[i][7] ? argv[i] + 8 : 0;
		} else if (!strncmp(argv[i], "--hidden=", 9))
			hidden_path = argv[i] + 9;
		else if (!strncmp(argv[i], "--accounts=", 11))
			strncpy(accounts, argv[i] + 11, sizeof(accounts) - 1);
		else if (!strncmp(argv[i], "--ca=", 5) && read_anchor(argv[i] + 5) != 0)
			return fprintf(stderr, "%s: not an anchor file\n", argv[i] + 5), 2;
		else if (!strncmp(argv[i], "--leave=", 8))
			leave_game = !strcmp(argv[i] + 8, "found") ? -2 : !strcmp(argv[i] + 8, "ping") ? 0 : atoi(argv[i] + 8);
		else if (!strncmp(argv[i], "--die=", 6))
			die_game = atoi(argv[i] + 6);
		else if (!strncmp(argv[i], "--quality=", 10)) {
			quality_game = atoi(argv[i] + 10);
			quality_cause = strstr(argv[i], ":self") ? BO_CAUSE_SELF : strstr(argv[i], ":peer") ? BO_CAUSE_PEER : BO_CAUSE_LINK;
		} else if (!strncmp(argv[i], "--report-wait=", 14))
			report_wait = (uint32_t)atoi(argv[i] + 14);
		else if (argn < 16)
			pos[argn++] = argv[i];
	}
	argc = argn;
	argv = pos;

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
	{
		static char uj[4096];
		JsonSpan j, v;
		j.p = uj;
		j.n = (uint32_t)(read_file(argv[1], uj, sizeof(uj)) > 0 ? strlen(uj) : 0);
		if (json_get(j, "disableChat", &v) == 0)
			json_bool(v, &disable_chat);
	}
	strncpy(acct.server, argv[2], sizeof(acct.server) - 1);
	colon = strchr(acct.server, ':');
	acct.port = 43113;
	if (colon) {
		*colon = 0;
		acct.port = (uint16_t)atoi(colon + 1);
	}
	mode = strcmp(argv[3], "unranked") == 0 ? 1 : strcmp(argv[3], "direct") == 0 ? 2 : strcmp(argv[3], "ranked") == 0 ? 0
	       : atoi(argv[3]); /* or PPOnline's number */
	acct.ranked = (uint8_t)(mode == 0); /* ppw_net.json's "ranked": true (ppo_serve.c refuses it on BO's mm) */
	strcpy(acct.accounts, accounts);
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
	printf("ppoprobe: \"%s\" %s, %s %s, %u s%s\n", acct.display_name, acct.connect_code,
	       mode == 2 ? "Direct" : mode == 0 ? "Ranked" : "Unranked",
	       mode == 2 ? target : "", seconds, cleanup_ms ? ", then CLEANUP_CONNECTION" : "");

	memset(&b, 0, sizeof(b));
	b.mailbox = mailbox;
	b.local = local;
	b.local_size = sizeof(local);
	b.session = session;
	b.session_size = sizeof(session);
	b.version = 15;
	if (chat_key_path && disable_chat) {
		printf("ppoprobe: chat off: \"disableChat\": true (Brawl Online's Disable Chat): no chat member, no chatKey\n");
		chat_key_path = 0;
		quick = 0;
	}
	if (chat_key_path) {
		static const PpwChatHost host = {PPW_CHAT_MAGIC, PPW_CHAT_VERSION, online_send, chat_log, ppw_time_ms};
		static char key[300];
		const PpwChat *c = chat_member_api(&host, 0);
		LARGE_INTEGER qpc;
		FILE *kf = fopen(chat_key_path, "rb");
		size_t kn = kf ? fread(key, 1, sizeof(key) - 1, kf) : 0;
		if (kf)
			fclose(kf);
		QueryPerformanceCounter(&qpc);
		if (!kn || c->init(key, (uint32_t)kn, acct.uid, &qpc, sizeof(qpc)) != 0) {
			fprintf(stderr, "%s: not a chat-identity.key\n", chat_key_path);
			return 2;
		}
		env.chat = c;
		if (quick) {
			static char qf[64 * 1024];
			const int n = quick_path ? read_file(quick_path, qf, sizeof(qf)) : -1;
			printf("ppoprobe: quick chat: %s\n", n >= 0 && chat_member_set_quick(qf, (uint32_t)n) == 0 ? quick_path
			       : "the default messages");
		}
		if (hidden_path) {
			static char hf[64 * 1024];
			const int n = read_file(hidden_path, hf, sizeof(hf));
			printf("ppoprobe: ignore list %s: %s\n", hidden_path,
			       n >= 0 && chat_member_set_hidden(hf, (uint32_t)n) == 0 ? "taken" : "not {\"hidden\": [...]}");
		}
	}
	ppo_serve_init(&b, &acct, &env);

	t_start = ppw_time_ms();
	while ((ppw_time_ms() - t_start < seconds * 1000 || next_search || (ended_at && !done_at)) &&
	       !(done_at && ppw_time_ms() >= done_at)) {
		const uint8_t *r;
		/* the session's datagrams in and its loop top, as session.cpp's sessionLoopTop */
		send_held();
		if (ppo_serve_session()) {
			static uint8_t buf[1504];
			uint32_t h;
			uint16_t p;
			int n;
			while ((n = ppw_fast_recv(&h, &p, buf, sizeof(buf))) > 0)
				bo_session_recv(&sess, h, p, buf, (uint32_t)n, now_us());
			bo_session_loop_top(&sess, now_us());
		}
		/* LOCAL.screen as PPOnline writes it: a match (pretended), a set's CSS, the online CSS */
		local[0x36] = match_over_at ? 5 : connected ? 4 : 2;
		ppo_serve_step();
		/* the GameCube controllers after gfPadSystem::updateSystem, as the Wii's pads hook sees them */
		if (env.chat) {
			static const uint32_t dpad[4] = {CHAT_PAD_UP, CHAT_PAD_RIGHT, CHAT_PAD_DOWN, CHAT_PAD_LEFT};
			const ChatState *cs = chat_member_state();
			const ChatQcPads *q = chat_member_quick();
			uint32_t buttons[4] = {0, 0, 0, 0}, mask[4];
			const uint32_t now = ppw_time_ms();
			if (quick && q_next < 16) {
				if (q_step == 0 && local[0x36] != 5 && chat_any_reader(cs) && (int32_t)(now - q_at) >= 0) {
					buttons[0] = dpad[q_next / 4];
					q_step = 1;
				} else if (q_step == 1) {
					q_step = 2;
				} else if (q_step == 2) {
					if (q->menu.open) {
						buttons[0] = dpad[q_next % 4];
						q_step = 3;
					} else {
						q_step = 0; /* not usable just then: again shortly */
						q_at = now + 500;
					}
				} else if (q_step == 3) {
					q_step = 0;
				}
			}
			chat_member_pads(buttons, 1, mask);
			if (buttons[0]) {
				++q_presses;
				q_masked += (mask[0] & buttons[0]) == buttons[0];
			}
			if (q->chosen != q_chosen) {
				const ChatQcMessages *qm = chat_member_quick_messages();
				q_chosen = q->chosen;
				printf("QUICK message %d \"%s\": %s (+%u ms)\n", q->last_index, qm->text[q->last_index],
				       q->last_result == CHAT_SENT ? "sent" : chat_qc_notice_text(q->last_result), now - t_start);
				if (q->last_result == CHAT_SENT) {
					++q_sent;
					++q_next;
					q_at = now + 2100;
				} else {
					++q_refused;
					q_at = now + CHAT_QC_OPEN_MS + 200; /* the refused group closes by itself first */
				}
			}
		}
		if (env.chat && chat_member_state()->lines_serial != chat_serial) {
			const ChatState *cs = chat_member_state();
			const uint32_t k = chat_line_count(cs), fresh = cs->lines_serial - chat_serial;
			uint32_t j;
			chat_serial = cs->lines_serial;
			for (j = fresh < k ? k - fresh : 0; j < k; ++j) {
				const ChatLine *l = chat_line(cs, j);
				printf("CHAT  line kind %u from %s: %s%s (+%u ms)\n", l->kind, l->kind == CHAT_LINE_SYSTEM ? "-" : l->name,
				       l->text, l->hidden ? " [hidden: ignored player]" : "", ppw_time_ms() - t_start);
				chat_others += l->kind == CHAT_LINE_MESSAGE;
				chat_hidden += l->hidden;
			}
		}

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
				if (mode == 0 && leave_game == -2 && pl[0] == 3 && !cleaned)
					leave_now = 1; /* --leave=found: mm found the match, the session is not up yet */
				if (mode == 0 && (connected || pl[0] == 5) && (pl[0] == 0 || pl[0] == 5) && !ranked_idle) {
					/* the set's end: closed after the set, the ping check's end (IDLE, percent 1:
					 * PPOnline searches again itself), or an end notice (an error) */
					ranked_idle = 1;
					strcpy(notice, err);
					printf("GAME  Ranked: %s, percent %u, text \"%s\" (+%u ms)\n", pl[0] ? "ERROR" : "IDLE", pl[3], err,
					       ppw_time_ms() - t_start);
					if (pl[0] == 0 && pl[3] == 1 && searches > 0)
						saw_idle_after = 1;
					else if (pl[0] == 5 && !cleaned)
						leave_now = 1; /* the game shows the error, then closes the connection (ended_at) */
					else if (searches <= 0 || pl[0] == 5)
						ended_at = ppw_time_ms(); /* then the reports, the result, GET_RANK */
				}
				last_ms = pl[0];
				last_sp = pl[2];
				if (pl[0] == 5 || pl[0] == 0)
					phase = 0; /* the CSS stops polling */
			} else if (r[4] == 0xE3) {
				float rating, change;
				uint32_t rb = rd32(pl + 4), cb = rd32(pl + 12);
				memcpy(&rating, &rb, 4);
				memcpy(&change, &cb, 4);
				printf("GAME  GET_RANK: status %u, state %u, hasChange %u, rating %.2f, sets %u, change %+.2f\n", r[5], pl[0], pl[1],
				       rating, rd32(pl + 8), change);
			} else if (r[4] == 0xC1 && rd32(r) > act_seq) {
				char k[200], t[65];
				memcpy(step, pl, sizeof(step));
				have_step = 1;
				text(t, step + 0x30, 64);
				sprintf(k, "active %u type %u turn %u count %u sss %u lock %u timeUp %u stages %u ping %u/%u/%u", step[0], step[1],
					step[2], step[3], step[4], step[5], step[0xB0], step[6], step[0x12C] << 8 | step[0x12D], step[0x12E],
					step[0x12F]);
				if (strcmp(k, step_key)) {
					strcpy(step_key, k);
					printf("GAME  GP_FETCH_STEP %s: \"%s\"\n", k, t);
				}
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
			if (mode == 0)
				lock_in(1, 0xFFFF, 0); /* Ranked's search locks in for no game (startSearch) */
			else if (games > 0)
				lock_in(1, 0xFFFF, 1); /* the search locks in for game 1 (startSearch) */
			pending = 1;
			phase = 1;
			next_search = 0;
			connected = cleaned = saw_idle_after = ranked_idle = 0;
			have_step = 0;
			last_ms = -1;
			--searches;
			t_start = ppw_time_ms();
			printf("GAME  FIND_OPPONENT posted (code \"%s\")\n", target);
		}
		if (mode == 0 && ended_at && !rank_asked && !pending &&
		    (rr_idle() || ppw_time_ms() - ended_at >= report_wait * 1000)) {
			/* the results screen asks for the set's rating (RankInfo), once the reports and the result
			 * poll are done */
			printf("GAME  the reports are %s (+%u ms after the set ended)\n", rr_idle() ? "done" : "still waiting",
			       ppw_time_ms() - ended_at);
			done_at = ppw_time_ms() + 1000;
			memset(req, 0, sizeof(req));
			post(0xE3, req, 0);
			pending = rank_asked = 1;
		}
		if (!status_done && !pending) {
			post(0xB9, req, 0);
			pending = 1;
		}
		/* the CSS polls GET_MATCH_STATE while it searches or is connected (one at a time); Ranked's
		 * connected CSS GP_FETCH_STEP too, in turn */
		if (phase && !pending && (int32_t)(ppw_time_ms() - quiet_until) >= 0) {
			memset(req, 0, sizeof(req));
			post(mode == 0 && connected && (fetch_turn ^= 1) ? 0xC1 : 0xB3, req, 0);
			pending = 1;
		}
		if (cleaned && !saw_idle_after && ppo_serve_mm_state() == 0 && local[4] == 0 && !ppo_serve_session()) {
			saw_idle_after = 1;
			printf("GAME  IDLE after the cleanup: no search, no session, LOCAL state 0\n");
		}
		if (saw_idle_after && searches > 0 && !next_search)
			next_search = ppw_time_ms() + 1500;
		if (((cleanup_ms && phase && ppw_time_ms() - t_start >= cleanup_ms) || leave_now) && !cleaned) {
			post(0xBA, req, 0);
			cleaned = 1;
			phase = 0;
			leave_now = 0;
			if (mode == 0)
				ended_at = ppw_time_ms();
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
		/* Ranked's CSS (online_menu.cpp): the steps, the lock-ins, the pretend matches */
		if (mode == 0 && connected && ppo_serve_session()) {
			BoSession *s = (BoSession *)ppo_serve_session();
			const uint8_t se_game = session[6], ready = local[0x28 + 4], locked_game = local[0x28 + 0x0B];
			const int mine_locked = ready && locked_game == se_game;
			if (match_over_at && ppw_time_ms() >= match_over_at && quality_game == ready_game) {
				pretend_quality(s, quality_cause);
				match_over_at = 0;
				have_step = 0;
			} else if (match_over_at && ppw_time_ms() >= match_over_at) {
				int k, desync = 0;
				for (k = 0; k < n_desync; ++k)
					desync |= (int)desync_games[k] == ready_game;
				pretend_end(s, desync, winners[games_done % n_winners] & 1);
				games_done += !desync;
				match_over_at = 0;
				have_step = 0;
			} else if (!match_over_at && session[4] == 2 && se_game > ready_game) {
				const uint8_t *p1 = session + 0x0C, *p2 = session + 0x8C;
				ready_game = se_game;
				++games_ready;
				printf("GAME  MATCH_READY game %u: stage %04x, P1 char %02x, P2 char %02x; restore %u", se_game,
				       session[8] << 8 | session[9], p1[1], p2[1], session[0x21F]);
				if (session[0x21F])
					printf(" (P1 %u stocks %08x, P2 %u stocks %08x, %u frames left)", p1[0x3C], rd32(p1 + 0x7C), p2[0x3C],
					       rd32(p2 + 0x7C), rd32(session + 0x234));
				printf(" (+%u ms)\n", ppw_time_ms() - t_start);
				match_over_at = ppw_time_ms() + 1500;
				/* the game polls nothing in its match, and is back on the CSS a little after its end
				 * (both sessions have the result at the same frame then, as lockstep gives it) */
				quiet_until = match_over_at + 1000;
			} else if (!match_over_at && have_step && step[0]) {
				const uint8_t type = step[1], turn = step[2], nk = step[6];
				const int ping_ms = step[0x12C] << 8 | step[0x12D];
				uint8_t kind = 0;
				if ((type == 6 && leave_game == 0) || ((type >= 1 && type <= 3) && leave_game == games_done + 1)) {
					if (!cleaned && !leave_now)
						printf("GAME  leaving (B on the CSS) at step type %u of set game %d\n", type, games_done + 1);
					leave_now = 1;
				} else if (type >= 1 && type <= 3 && die_game == games_done + 1) {
					printf("GAME  switched off at step type %u of set game %d: no word to anyone\n", type, games_done + 1);
					ExitProcess(3);
				} else if (type == 6 && ping_ms && !step[0x12E] && ping_answer)
					kind = (uint8_t)ping_answer;
				else if ((type == 1 || type == 2) && turn && step[3] && nk)
					kind = local[5] == 0 ? step[8] : step[8 + nk - 1];
				if (kind) {
					memset(req, 0, sizeof(req));
					req[0] = kind;
					act_seq = post(0xC0, req, 3);
					have_step = 0;
					printf("GAME  GP_COMPLETE_STEP %02x\n", kind);
				} else if (((type == 3 || type == 5) && turn && (step[5] || step[0xB0]) && !mine_locked) ||
					   (type == 4 && step[0xB0] && !mine_locked)) {
					lock_in(1, 0xFFFF, se_game);
					have_step = 0;
				}
			}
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
	if (env.chat) {
		const ChatCounters *k = &chat_member_state()->counters;
		printf("ppoprobe: chat: %d line(s) from others, accepted %u, groups %u, public-key operations %u, drops "
		       "(json %u, member %u, box %u, signature %u, replay %u, rate %u, queue %u, stale %u)\n", chat_others,
		       k->accepted, k->groups, k->pk_ops, k->drop_json, k->drop_member, k->drop_box, k->drop_signature,
		       k->drop_replay, k->drop_rate, k->drop_queue, k->drop_stale);
		printf("ppoprobe: chat: %d line(s) hidden (ignored player); quick chat: %d sent, %d refused, %d D-pad press(es), "
		       "%d taken from the game\n", chat_hidden, q_sent, q_refused, q_presses, q_masked);
		if (!chat_others || (quick && q_sent < 16))
			return 1;
	}
	if (mode == 0) {
		const int ok = !reports_gave_up &&
			       (expect == 'p'   ? ping_ended
				: expect == 'c' ? cancelled && !strcmp(notice, BO_DESYNC_CANCEL_TEXT)
				: expect == 'l' ? left_logged
				: expect == 'o' ? opp_logged
				: expect == 'q' ? quality_logged
						: set_over && ranked_idle && !notice[0]);
		printf("ppoprobe: reports: %d sent and answered 2xx, %d given up, %d result(s) with a decision; left %d, opponent left %d, "
		       "quality %d\n", reports_ok, reports_gave_up, results_ok, left_logged, opp_logged, quality_logged);
		printf("ppoprobe: Ranked: %d game(s) set up, %d played to a winner; set over %d, ping check ended %d, cancelled %d, "
		       "notice \"%s\": %s (expected %s)\n", games_ready, games_done, set_over, ping_ended, cancelled, notice,
		       ok ? "as expected" : "NOT as expected", expect == 'p' ? "the ping check's end" : expect == 'c' ? "cancelled"
		       : expect == 'l' ? "a leave" : expect == 'o' ? "the opponent's leave" : expect == 'q' ? "a quality abort" : "a set");
		return ok ? 0 : 1;
	}
	return connections > 0 && searches == 0 && (connected || saw_idle_after) && games_ready >= games ? 0 : 1;
}
