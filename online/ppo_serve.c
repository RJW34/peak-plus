/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ppo_serve.c: see ppo_serve.h. GB below is upstream core/src/Online/GameBridge.cpp, OC
 * OnlineClient.cpp, MM Matchmaking.cpp (upstream/brawlonline.net at 9e3d7a6).
 *
 * The search, as Brawl Online's Dolphin runs it (MatchState.mmState, Slippi's ProcessState):
 *   FIND_OPPONENT         -> the network (if still starting), then mm_start     1 INITIALIZING
 *   mm: connect, ticket   -> MM_CONNECTING, MM_JOINING                          1 INITIALIZING
 *   mm: queued            -> MM_WAITING                                         2 MATCHMAKING
 *   mm: matched, leaving  -> MM_LEAVING, then p2p_start (MM HandleConnecting)   3 OPPONENT_CONNECTING
 *   P2P connected         -> p2p_release (the 500 ms settle, the polite ENet disconnect), then the
 *                            session on the same port (OC OnConnected's Session::Start)
 *                                                                               4 CONNECTION_SUCCESS
 *   any failure                                                                 5 ERROR + the line
 * MM sets ConnectionSuccess after the settle and before the hand-off, and GB reports it from then on
 * (a failed hand-off as an error), so 4 is reported from the release on.
 * The session gone (the peer left or timed out): the next GET_MATCH_STATE cleans up and answers
 * IDLE, as GB does (Slippi's handleConnectionCleanup), and the CSS goes back to its prompt.
 */
#include <string.h>
#include "ppo_serve.h"
#include "online.h"
#include "ranked_report.h"
#include "p2p.h"
#include "ppw_net.h"
#include "match/ranked_setup.h"
#ifdef _WIN32
#include <stdio.h>
#else
int sprintf(char *out, const char *fmt, ...); /* the game's (MSL) on the Wii */
#endif

enum {
	CMD_GET_MATCH_STATE = 0xB3, CMD_FIND_OPPONENT = 0xB4, CMD_GET_ONLINE_STATUS = 0xB9,
	CMD_CLEANUP_CONNECTION = 0xBA, CMD_FETCH_CODE_SUGGESTION = 0xBE, CMD_GP_COMPLETE_STEP = 0xC0,
	CMD_GP_FETCH_STEP = 0xC1, CMD_GET_RANK = 0xE3
};
enum { STATUS_OK = 0, STATUS_UNSUPPORTED = 0xFF };
enum { MS_IDLE = 0, MS_INITIALIZING = 1, MS_MATCHMAKING = 2, MS_CONNECTING = 3, MS_CONNECTED = 4, MS_ERROR = 5 };
enum { MODE_RANKED = 0, MODE_UNRANKED = 1, MODE_DIRECT = 2 };
#define NAME_LEN 16
#define CODE_LEN 9
#define ERROR_LEN 120
#define REQ_SLOTS 4u
#define RESP_PAYLOAD 0x1F8u
/* Mailbox */
#define MB_REQ_WRITE 0x0
#define MB_REQ_READ 0x4
#define MB_RESP_COUNT 0x8
#define MB_RESP_SEEN 0xC
#define MB_REQ 0x10
#define REQ_SIZE 0x80
#define MB_RESP 0x210
/* payloads */
#define FO_CODE 4
#define MS_PEER_NAME 4
#define MS_PEER_CODE 0x24
#define MS_PERCENT 3
#define MS_ERROR_TEXT 0x38
#define OS_NAME 2
#define OS_CODE 0x22
/* LOCAL: seq, state, localPort, remoteReady, disconnected, peerName (GB 197-198); Dolphin's part */
#define L_STATE 0x04
#define L_LOCAL_PORT 0x05
#define L_REMOTE_READY 0x06
#define L_DISCONNECTED 0x07
#define L_PEER_NAME 0x08
#define L_OURS_END 0x28
/* LOCAL, the game's part: its lock-in (GB 197-216, 182, 410); Dolphin writes the desync byte */
#define L_LOCK 0x28
#define LK_READY 0x04
#define LK_CSS 0x05
#define LK_KIND 0x06
#define LK_COSTUME 0x07
#define LK_STAGE 0x08
#define LK_ASL 0x0A
#define LK_GAME 0x0B
#define L_LOCK_TEAM 0x34
#define L_LOCK_PAD 0x35
#define L_SCREEN 0x36       /* Local.screen, the game's (ppom.h Screen) */
#define L_OWN 0x40
#define L_DESYNCED 0x7D
#define L_LOCK_ASL_HIGH 0x1A0
#define PV_CONTROLLER 0x3B
#define PV_WII 0x01
/* SESSION (GB 224-277) */
#define S_STATE 0x04
#define S_MODE 0x05
#define S_GAME 0x06
#define S_LAST_WINNER 0x07
#define S_STAGE 0x08
#define S_ASL 0x0A
#define S_NUM_PLAYERS 0x0B
#define S_PLAYERS 0x0C
#define SP_SIZE 0x80
#define SP_PRESENT 0
#define SP_KIND 1
#define SP_COSTUME 2
#define SP_TEAM 3
#define SP_NAME 4
#define SP_CODE 0x24
#define SP_PICKS_STAGE 0x36
#define SP_PORT_VALUES 0x40
#define S_TEAMS 0x210
#define TEAMS_RAINBOW 1
#define TEAMS_COLORS 2
#define S_RULES 0x220
#define S_PLAY 0x240
#define RP_ANYONE_PICKS 0x36
#define S_STAGES 0x280
#define S_SPECIAL 0x2C0    /* v9: MatchRules SpecialBytes (8 rows, the stamina type), then BrawlRulesBytes at +0x26 */
#define SPX_STAMINA_TYPE 8
#define S_ASL_HIGH 0x2E5   /* v15: Special.aslHigh */
/* v6: a desynced game played again (GameBridge.h:72-78, PutRestore GB:2279-2294) */
#define S_RESTORE 0x21F
#define SP_RESTORE_STOCKS 0x3C
#define SP_RESTORE_DAMAGE 0x7C
#define S_RESTORE_FRAMES 0x234
#define SESSION_V6 0x280
#define REQUEUE_MS 30000   /* GB TWOS_REQUEUE_WINDOW */
#define ONLINE_MATCH_FRAMES 6 /* the online connection's poll in a match: every 6th frame */
#define SESSION_MAX 0x640
#define NO_TEAM 0xFF
#define PLAYERS 4

enum { SR_IDLE, SR_NET, SR_MM, SR_P2P, SR_RELEASE, SR_SESSION, SR_ERROR };
static const char *const SR_NAMES[] = {"idle", "waiting for the network", "mm", "P2P connecting",
				       "releasing the port", "session", "error"};

static struct {
	PpoBlock b;
	PpoAccount a;
	PpoEnv env;
	int account;          /* the account is complete */
	int net;              /* 0 not started, 1 starting, 2 up, -1 failed */
	int sr;               /* SR_* */
	uint32_t sr_since;
	MmState last_mm;
	uint8_t mode, locked_char, costume, team;
	char target[CODE_LEN + 1];
	char error[ERROR_LEN];
	int have_match;       /* mm_result() is this search's match */
	BoSession *session;
	int last_ms;          /* the last mmState answered (logged on a change) */
	uint32_t status_asked, suggestions, unsupported;
	uint32_t logged[8];   /* commands logged once */
	uint8_t local_last[L_OURS_END];
	uint8_t desynced_last;  /* the desync byte last written (the game's part of LOCAL) */
	uint32_t lock_seq;      /* the game's lock-in last read (logged on a change) */
	int local_written;
	uint32_t local_seq;
	uint8_t session_img[SESSION_MAX], session_last[SESSION_MAX];
	int session_written;
	uint32_t session_seq;
	/* Ranked (GameSetup and Ranked.cpp's part of the set) */
	RankedSetup rs;
	RsExtra peer_x;
	int ranked, set_over, quality_noted, gone_noted;
	uint32_t peer_x_seq, extra_seq, result_seq;
	const char *end_notice;  /* the CSS's line after a set ended early (Ranked::TakeEndNotice) */
	uint32_t requeue_at;     /* a set ended in its ping check: the next Ranked search within
				    REQUEUE_MS avoids that opponent (GB s_ranked_requeue) */
	int avoid;               /* this search sends avoid_uid and after */
	char avoid_uid[40], after[96];
	char step_log[240];      /* GP_FETCH_STEP's last summary (logged on a change) */
	uint8_t rank_last;       /* GET_RANK's last state (logged on a change) */
	int online;              /* the online connection: 0 not started, 1 started, -1 could not */
	OnlineState online_last;
	uint32_t online_tick;
	int chat;                /* env.chat on an mm that is not BO's (private_server) */
} g;

/* ---- big-endian memory, text */

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

/* UTF-8 (the server's names) into UTF-16BE, at most max units with the NUL; a character outside
 * the BMP or a broken sequence is '?'. */
static void put_text(uint8_t *p, const char *s, int max)
{
	int o = 0;
	const unsigned char *u = (const unsigned char *)s;
	while (*u && o < max - 1) {
		uint32_t c = *u++;
		if (c >= 0x80) {
			int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
			uint32_t v = more == 1 ? c & 0x1F : more == 2 ? c & 0x0F : c & 0x07;
			int k;
			for (k = 0; k < more && (*u & 0xC0) == 0x80; ++k)
				v = v << 6 | (*u++ & 0x3F);
			c = more < 0 || k < more || v > 0xFFFF ? '?' : v;
		}
		p[2 * o] = (uint8_t)(c >> 8);
		p[2 * o + 1] = (uint8_t)c;
		++o;
	}
	p[2 * o] = p[2 * o + 1] = 0;
}

/* UTF-16BE into ASCII ('?' outside it), at most max units. */
static void get_text(char *out, const uint8_t *p, int max)
{
	int i;
	for (i = 0; i < max; ++i) {
		const uint32_t c = (uint32_t)p[2 * i] << 8 | p[2 * i + 1];
		if (!c)
			break;
		out[i] = c < 0x80 ? (char)c : '?';
	}
	out[i] = 0;
}

static void copy(char *dst, uint32_t cap, const char *src)
{
	uint32_t i = 0;
	for (; src && src[i] && i + 1 < cap; ++i)
		dst[i] = src[i];
	dst[i] = 0;
}

static void say(const char *line)
{
	if (g.env.log)
		g.env.log(g.env.ctx, line);
}

static int first_time(uint8_t cmd)
{
	const uint32_t bit = 1u << (cmd & 31);
	if (g.logged[cmd >> 5] & bit)
		return 0;
	g.logged[cmd >> 5] |= bit;
	return 1;
}

/* The session's players by in-game port: a 1v1's host is P1 (GB 2768-2776). */
static const MmPlayer *port_player(const MmResult *r, int port)
{
	int i;
	for (i = 0; i < r->player_count; ++i) {
		const int host = (r->players[i].is_local != 0) == (r->is_host != 0);
		if (host == (port == 0))
			return &r->players[i];
	}
	return 0;
}

/* AslWord (GameplaySession.h 366): the low byte, and above it the buttons of the high byte unless
 * the low byte is a secret stage's (0x80) */
static uint16_t asl_word(uint8_t low, uint8_t high) { return (low & 0x80) ? low : (uint16_t)((high & 0x1F) << 8 | low); }

/* ---- Ranked: GameSetup (ranked_setup.c) on the session, as GameBridge and
 * Ranked.cpp drive it. The reports (report-game, report-leave, the result for GET_RANK) are R5's. */

/* The owner's rule: no rated play on Brawl Online's servers. A server
 * that is not theirs: a private IPv4 address (10/8, 172.16/12, 192.168/16, 127/8) or a host name not
 * under brawlonline.net. */
static int host_allowed(const char *h)
{
	static const char bo[] = "brawlonline.net";
	uint32_t len = (uint32_t)strlen(h), i;
	int name = 0;
	if (!len)
		return 0;
	for (i = 0; i < len && !name; ++i)
		name = (h[i] < '0' || h[i] > '9') && h[i] != '.';
	if (!name) {
		uint32_t q[4] = {0, 0, 0, 0}, k = 0, digits = 0;
		for (i = 0; i < len; ++i) {
			if (h[i] == '.') {
				if (!digits || ++k > 3)
					return 0;
				digits = 0;
			} else if (++digits > 3 || (q[k] = q[k] * 10 + (uint32_t)(h[i] - '0')) > 255) {
				return 0;
			}
		}
		if (k != 3 || !digits)
			return 0;
		return q[0] == 10 || q[0] == 127 || (q[0] == 172 && q[1] >= 16 && q[1] < 32) || (q[0] == 192 && q[1] == 168);
	}
	if (h[len - 1] == '.')
		--len;
	if (len < 15 || (len > 15 && h[len - 16] != '.'))
		return 1;
	for (i = 0; i < 15; ++i) {
		char c = h[len - 15 + i];
		if (c >= 'A' && c <= 'Z')
			c = (char)(c + 32);
		if (c != bo[i])
			return 1;
	}
	return 0;
}

/* Ranked only with "ranked": true, an mm that is not Brawl Online's and an accounts server for the
 * reports that is not theirs either: without reports a Wii's sets could be dodged by its opponents
 * and by the Wii's player. */
static int ranked_allowed(void)
{
	RrUrl u;
	return g.a.ranked && host_allowed(g.a.server) && rr_url(g.a.accounts, &u) == 0 && host_allowed(u.host);
}

/* Chat: no chat on Brawl Online's mm until BO's owners agree. */
static int private_server(void) { return host_allowed(g.a.server); }

/* The peer's extra ("x"), read once each time it changed (GetPlayerExtra) */
static void read_peer_extra(const BoSession *s)
{
	if (s->peer.x_seq == g.peer_x_seq)
		return;
	g.peer_x_seq = s->peer.x_seq;
	rs_read_extra(s->peer.x, s->peer.x_len, &g.peer_x);
}

/* What GameSetup reads of the session (GetLobby, GetPlayerLock, GetPlayerExtra, GetLinkRoundTrip) */
static void ranked_input(const BoSession *s, RsInput *in)
{
	BoLobby lb;
	int port;
	read_peer_extra(s);
	bo_session_lobby(s, &lb);
	memset(in, 0, sizeof(*in));
	in->lobby.active = s->phase < BO_PH_ENDED;
	in->lobby.connected = in->lobby.active && s->peer.seen && !s->peer_left;
	in->lobby.in_match = s->phase >= BO_PH_BARRIER && s->phase <= BO_PH_RUNNING;
	in->lobby.disconnected = s->disconnected;
	in->lobby.setup_ready = lb.setup != 0;
	in->lobby.game = lb.game;
	for (port = 0; port < 2; ++port) {
		const int own = port == s->local_slot;
		const BoLock *l = own ? &s->lock : &s->peer.lock;
		RsLock *o = &in->locks[port];
		o->present = (uint8_t)(own || !(s->peer.left || s->peer_left));
		o->ready = l->ready;
		o->css = l->css;
		o->kind = l->kind;
		o->costume = l->costume;
		o->game = l->game;
	}
	in->peer = g.peer_x_seq ? &g.peer_x : 0;
	in->link_us = bo_session_link_us(s, &in->link_samples);
	in->now_ms = ppw_time_ms();
}

BoStageDecision ppo_serve_decide(void *ctx, uint32_t game)
{
	BoStageDecision d = {0, 0, BO_NO_STAGE, 0};
	RsInput in;
	RsDecision r;
	(void)ctx;
	if (!g.ranked || !g.session)
		return d;
	ranked_input(g.session, &in);
	r = rs_decide(&g.rs, &in, game);
	d.applies = r.applies;
	d.wait = r.wait;
	d.stage = r.stage;
	d.asl = r.asl;
	return d;
}

/* Ranked::OnSessionStart's set part (RK:441-452): GameSetup with mm's starters and stages (the
 * versus stages of them, as Matchmaking.cpp:1402-1426 reads them), in-game ports host 0, joiner 1. */
static void ranked_begin(const MmResult *r)
{
	uint16_t starters[16], stages[MM_STAGES_MAX];
	uint32_t ns = 0, n = 0, i;
	const MmPlayer *p0 = port_player(r, 0), *p1 = port_player(r, 1);
	char line[200];
	for (i = 0; i < r->num_starters; ++i) {
		if (bo_valid_stage_kind(r->starters[i]))
			starters[ns++] = r->starters[i];
	}
	for (i = 0; i < r->num_stages; ++i) {
		if (bo_valid_stage_kind(r->stages[i]))
			stages[n++] = r->stages[i];
	}
	/* no MK stage clause: mm.c refuses rules with one */
	rs_begin(&g.rs, r->is_host ? 0 : 1, starters, ns, stages, n, 0, ppw_random());
	rs_set_names(&g.rs, p0 ? p0->display_name : "", p1 ? p1->display_name : "");
	g.ranked = 1;
	g.set_over = g.quality_noted = g.gone_noted = 0;
	rr_set_start(r->match_id, p0 ? p0->uid : "", p1 ? p1->uid : "", r->is_host ? 0 : 1);
	g.peer_x_seq = g.result_seq = 0;
	g.extra_seq = g.rs.extra_seq; /* "{}": none, as a new session's */
	g.step_log[0] = 0;
	sprintf(line, "Ranked: set %s started (best of 3) as port %u; %u starters and %u stages from mm", r->match_id,
		r->is_host ? 1 : 2, ns, n);
	say(line);
}

/* A game of the set ended: Ranked::OnGameResult (RK:493-633), its report (ranked_report.c), and the
 * game's spectate-end on the online connection (Spectate.cpp ReportEnd; no perf yet). */
static void ranked_result(const BoSession *s, const BoGameResult *r)
{
	static const char *const methods[] = {"game", "quit", "runback", "desync"};
	const MmResult *m = mm_result();
	const uint32_t set_game = rs_set_game_of(&g.rs, r->game);
	const int me = s->local_slot;
	char line[200];
	if (g.online > 0) {
		OnlineGameEnd e;
		int i;
		memset(&e, 0, sizeof(e));
		e.match_id = m->match_id;
		/* the match index the game was played at: the session counted it on at its end */
		bo_game_uid(m->match_id, r->game, s->session_seed, s->match_index - 1, s->setup_key, s->setup_key_len, e.game_uid);
		e.end_method = methods[r->end & 3];
		e.winner_port = (uint8_t)(r->winner < 2 ? r->winner + 1 : 0);
		e.quitter_port = (uint8_t)(r->quitter < 2 ? r->quitter + 1 : 0);
		e.set_game = (uint8_t)set_game;
		e.player_count = 2;
		for (i = 0; i < 2; ++i) {
			const MmPlayer *p = port_player(m, i);
			e.players[i].port = (uint8_t)(i + 1);
			e.players[i].uid = p ? p->uid : "";
		}
		online_report_game_end(&e);
	}
	if (g.set_over)
		return;
	if (r->end == BO_END_DESYNC && r->cancelled) {
		g.set_over = 1;
		g.end_notice = BO_DESYNC_CANCEL_TEXT;
		rr_desync_cancelled();
		sprintf(line, "Ranked: set %s cancelled at game %u: its desync %u", m->match_id, r->game, BO_DESYNC_LIMIT);
	} else if (r->end == BO_END_DESYNC) {
		rs_on_game_restarting(&g.rs, r->game, r->stage, r->asl);
		sprintf(line, "Ranked: game %u (set game %u) desynced: it starts again on stage %02x", r->game, set_game, r->stage);
	} else {
		rs_on_game_result(&g.rs, r->winner, r->stage);
		g.set_over = rs_set_done(&g.rs);
		rr_game(r, set_game, g.set_over);
		sprintf(line, "Ranked: game %u (set game %u) on stage %02x %s (%u-%u)%s", r->game, set_game, r->stage,
			r->winner == 0xFE ? "drawn" : r->winner == me ? "won" : "lost", g.rs.wins[me], g.rs.wins[me ^ 1],
			!g.set_over ? "" : g.rs.wins[me] > g.rs.wins[me ^ 1] ? "; set over, won" : "; set over, lost");
	}
	say(line);
}

/* Every step of a Ranked session: the peer's extra, the games' results, a quality abort's notice
 * (Ranked::OnQualityAbort, GB:2796-2808), and our extra into our state messages when it changed. */
static void ranked_step(void)
{
	BoSession *s = g.session;
	if (!g.ranked || !s)
		return;
	read_peer_extra(s);
	if (s->result_seq != g.result_seq) {
		g.result_seq = s->result_seq;
		ranked_result(s, &s->result);
	}
	/* GB SyncSession (GB:2796-2814): the opponent gone, for a quality abort or otherwise (in the ping
	 * check the set ends as declined instead: GET_MATCH_STATE) */
	if (s->disconnected && !g.gone_noted) {
		g.gone_noted = 1;
		if (s->quality_aborted)
			rr_quality_abort(s->quality_cause, bo_session_early(s));
		else if (!rs_ping_check_pending(&g.rs))
			rr_peer_gone(bo_session_early(s));
	}
	if (s->quality_aborted && !g.quality_noted) {
		static const char *const causes[] = {"link", "self", "peer"};
		char line[160];
		g.quality_noted = 1;
		if (!g.set_over) {
			g.end_notice = BO_QUALITY_ABORT_TEXT;
			sprintf(line, "Ranked: the set is aborted, its match quality is low (seen here: %s%s)", causes[s->quality_cause % 3],
				bo_session_early(s) ? ", in its first seconds" : "");
			say(line);
		}
	}
	if (g.rs.extra_seq != g.extra_seq) {
		g.extra_seq = g.rs.extra_seq;
		bo_session_set_extra(s, g.rs.extra, g.rs.extra_len);
	}
}

/* The online connection (online.c, R4): started once the network is up, under Ranked's rule or for
 * chat; polled every frame on the menus and every ONLINE_MATCH_FRAMES in a match (its socket calls are
 * synchronous on the Wii); a beat every frame (the game runs). */
static void online_step(void)
{
	static const char *const names[] = {"off", "down, trying again", "connecting", "hello sent", "up", "refused for good"};
	const BoSession *s = g.session;
	const int in_match = s && s->phase >= BO_PH_BARRIER && s->phase <= BO_PH_RUNNING;
	char line[240];
	OnlineState st;
	if (!g.online && g.net == 2 && g.account && (ranked_allowed() || g.chat)) {
		OnlineConfig c;
		memset(&c, 0, sizeof(c));
		g.online = ppw_resolve(g.a.server, &c.server_host) == 0 ? 1 : -1;
		if (g.online > 0) {
			c.server_port = g.a.port ? g.a.port : 43113;
			c.uid = g.a.uid;
			c.play_key = g.a.play_key;
			c.app_version = g.a.app_version[0] ? g.a.app_version : "0.1.0";
			c.engine_version = "0.1.0";
			c.netcode = g.a.netcode ? g.a.netcode : 2;
			c.chat_key = g.chat ? g.env.chat->key_hex() : 0;
			if (g.chat)
				online_set_handler(g.env.chat->on_message); /* chat-* before anything else */
			online_start(&c); /* a failed first try is tried again by itself */
		}
		sprintf(line, "online connection to mm at %s: %s", g.a.server, g.online > 0 ? "started" : "the server was not found");
		say(line);
	}
	if (g.online <= 0)
		return;
	online_beat();
	if (in_match && ++g.online_tick % ONLINE_MATCH_FRAMES)
		return;
	st = online_poll(g.ranked && !g.set_over && s && s->phase < BO_PH_ENDED);
	if (st != g.online_last) {
		if (g.chat && g.online_last == ONLINE_UP)
			g.env.chat->connection_lost();
		g.online_last = st;
		sprintf(line, "online connection: %s%s%.120s", names[st], online_error()[0] && st != ONLINE_UP ? ": " : "",
			st != ONLINE_UP ? online_error() : "");
		say(line);
	}
}

/* Chat's frame, every loop top: its deferred work while the connection is up,
 * none of it public-key in a match; drawn on the online CSS (LOCAL.screen 2, or 4 in a set). */
static void chat_frame(void)
{
	const BoSession *s = g.session;
	const uint8_t screen = g.b.local && g.b.local_size > L_SCREEN ? g.b.local[L_SCREEN] : 0;
	if (g.chat && g.online > 0)
		g.env.chat->frame(online_state() == ONLINE_UP,
				  screen == 5 || (s && s->phase >= BO_PH_BARRIER && s->phase <= BO_PH_RUNNING),
				  screen == 2 || screen == 4);
}

/* ---- the search */

static void enter(int sr, const char *why)
{
	char line[300];
	g.sr = sr;
	g.sr_since = ppw_time_ms();
	sprintf(line, "search: %s%s%s", SR_NAMES[sr], why && why[0] ? ": " : "", why ? why : "");
	say(line);
}

static void fail(const char *text)
{
	copy(g.error, sizeof(g.error), text);
	enter(SR_ERROR, text);
}

static int contains(const char *s, const char *part)
{
	for (; *s; ++s) {
		const char *a = s, *b = part;
		while (*b && *a == *b)
			++a, ++b;
		if (!*b)
			return 1;
	}
	return 0;
}

/* mm refused the search. An outdated build ("Close Dolphin and update to
 * 0.2.N", BO mm messages.rs update_to; mm says the same to every engine without its own feed) or a
 * netcode BO's side does not play ("<code> plays a newer version"): the line from the update check at
 * boot when it has one (a manual install, or a restart to check again), else ours. The player never
 * sees "Close Dolphin" on a Wii. */
static void fail_refused(const char *text)
{
	char line[ERROR_LEN + 40];
	const int outdated = contains(text, "Close Dolphin and update") || contains(text, "Close Emissary and update");
	const int netcode = contains(text, "plays a newer version");
	const char *ours = (outdated || netcode) && g.env.update_line ? g.env.update_line(g.env.ctx, netcode) : 0;
	if (ours) {
		sprintf(line, "%s (mm: %.60s)", ours, text);
		say(line);
		fail(ours);
	} else if (outdated) {
		sprintf(line, "mm says this build is outdated (%.60s)", text);
		say(line);
		fail("Brawl Online changed and Peak+ is not updated yet. Try again later.");
	} else if (netcode) {
		sprintf(line, "%.80s Peak+ is not updated for this yet.", text);
		fail(line);
	} else {
		fail(text);
	}
}

/* Slippi's cleanup (OC CleanupImpl, GS Stop): the search, the connection or the session dropped. */
static void cleanup(const char *why)
{
	char line[200];
	if (g.sr == SR_IDLE)
		return;
	sprintf(line, "cleanup (%s) from %s", why, SR_NAMES[g.sr]);
	say(line);
	if (g.sr == SR_MM || g.sr == SR_ERROR)
		mm_stop();
	if (g.sr == SR_P2P || g.sr == SR_RELEASE)
		p2p_stop(1); /* "LEFT": we gave the match up (MM's gave-up note on the other side) */
	/* Ranked::OnCleanup: a set not over is left; a Ranked match found but not started, left before
	 * its stage select */
	rr_cleanup(g.have_match && mm_result()->mode == MODE_RANKED ? mm_result()->match_id : 0);
	if (g.session && g.env.stop)
		g.env.stop(g.env.ctx, g.session);
	g.session = 0;
	g.have_match = 0;
	if (g.ranked)
		rs_end(&g.rs); /* (the end notice stays: the CSS shows it next, GB:1581-1590) */
	g.ranked = 0;
	g.error[0] = 0;
	g.sr = SR_IDLE;
}

static void start_mm(void)
{
	MmConfig c;
	MmUser u;
	char line[200];
	memset(&c, 0, sizeof(c));
	if (ppw_resolve(g.a.server, &c.server_host) != 0) {
		sprintf(line, "Could not find the server %s.", g.a.server);
		fail(line);
		return;
	}
	c.server_port = g.a.port ? g.a.port : 43113;
	c.app_version = g.a.app_version[0] ? g.a.app_version : "0.1.0";
	c.engine_version = "0.1.0";
	c.netcode = g.a.netcode ? g.a.netcode : 2;
	u.uid = g.a.uid;
	u.play_key = g.a.play_key;
	u.connect_code = g.a.connect_code;
	u.display_name = g.a.display_name;
	if (g.avoid) {
		c.avoid_uid = g.avoid_uid;
		c.after = g.after;
	}
	g.last_mm = MM_IDLE;
	if (mm_start(&c, &u, g.mode, g.mode == MODE_DIRECT ? g.target : "") != 0) {
		fail(mm_error()[0] ? mm_error() : "The search did not start.");
		return;
	}
	sprintf(line, "%s for %s%s, from port %u", g.mode == MODE_DIRECT ? "Direct" : g.mode == MODE_RANKED ? "Ranked" : "Unranked",
		g.mode == MODE_DIRECT ? g.target : "anyone", g.avoid ? " (not the last opponent: its ping check ended the set)" : "",
		mm_result()->local_port);
	enter(SR_MM, line);
}

static void search_step(void)
{
	char line[300];
	int i;
	if (g.net == 1) {
		const int r = ppw_net_ready();
		if (r > 0) {
			g.net = 2;
			say("network up");
		} else if (r < 0) {
			g.net = -1;
			say("the network did not come up");
		}
	}
	switch (g.sr) {
	case SR_NET:
		if (g.net == 2)
			start_mm();
		else if (g.net < 0)
			fail("The network did not come up. Check the Wii's internet settings.");
		break;
	case SR_MM: {
		const MmState s = mm_poll();
		if (s != g.last_mm) {
			static const char *const names[] = {"idle", "connecting to mm", "ticket sent", "queued",
							    "matched, leaving mm", "matched", "error"};
			sprintf(line, "mm: %s", names[s]);
			say(line);
			g.last_mm = s;
		}
		if (s == MM_LEAVING || s == MM_MATCHED)
			g.have_match = 1;
		if (s == MM_ERROR) {
			fail_refused(mm_error());
		} else if (s == MM_MATCHED) {
			const MmResult *r = mm_result();
			sprintf(line, "match %s, we are %s", r->match_id, r->is_host ? "the host (P1)" : "the joiner (P2)");
			say(line);
			for (i = 0; i < r->player_count; ++i) {
				sprintf(line, "  P%u %s %s at %s (LAN %s)%s", r->players[i].port, r->players[i].display_name,
					r->players[i].connect_code, r->players[i].ip, r->players[i].ip_lan,
					r->players[i].is_local ? " (us)" : "");
				say(line);
			}
			if (p2p_start(r) != 0)
				fail(p2p_error());
			else
				enter(SR_P2P, 0);
		}
		break;
	}
	case SR_P2P: {
		const P2pState s = p2p_poll();
		if (s == P2P_CONNECTED) {
			sprintf(line, "connected to %s after %u ms", p2p_remote_address(0), ppw_time_ms() - g.sr_since);
			p2p_release();
			enter(SR_RELEASE, line);
		} else if (s == P2P_ERROR) {
			fail(p2p_error());
		}
		break;
	}
	case SR_RELEASE: {
		const P2pState s = p2p_poll();
		uint32_t host;
		uint16_t port;
		char why[200];
		if (s == P2P_ERROR) {
			fail(p2p_error());
			break;
		}
		if (s != P2P_RELEASED)
			break;
		if (p2p_remote_endpoint(0, &host, &port) != 0) {
			fail("The other player's address was lost.");
			break;
		}
		why[0] = 0;
		if (g.mode == MODE_RANKED)
			ranked_begin(mm_result()); /* before the session: its game 1 needs it (RK:384-386) */
		g.session = g.env.start ? g.env.start(g.env.ctx, mm_result(), host, port, why) : 0;
		if (!g.session) {
			if (g.ranked) {
				rs_end(&g.rs);
				rr_set_start_failed();
			}
			g.ranked = 0;
			/* GB MatchStateResponse: connected, but the session did not start */
			sprintf(line, "Could not start the game: %s", why[0] ? why : "no session");
			fail(line);
			break;
		}
		{
			const uint8_t *q = (const uint8_t *)&host; /* network order: a.b.c.d in memory */
			sprintf(line, "port %u released after %u ms; the session with %u.%u.%u.%u:%u", ppw_sock_port(),
				ppw_time_ms() - g.sr_since, q[0], q[1], q[2], q[3], port);
		}
		enter(SR_SESSION, line);
		break;
	}
	default:
		break;
	}
}

/* ---- the answers */

/* GB MatchStateResponse */
static int match_state(uint8_t *p)
{
	const BoSession *s = g.session;
	const MmResult *r = g.have_match ? mm_result() : 0;
	int ms, i;
	switch (g.sr) {
	case SR_NET:
		ms = MS_INITIALIZING;
		break;
	case SR_MM:
		ms = g.last_mm == MM_WAITING ? MS_MATCHMAKING : g.have_match ? MS_CONNECTING : MS_INITIALIZING;
		break;
	case SR_P2P:
		ms = MS_CONNECTING;
		break;
	case SR_RELEASE:
	case SR_SESSION:
		ms = MS_CONNECTED;
		break;
	case SR_ERROR:
		ms = MS_ERROR;
		break;
	default:
		ms = MS_IDLE;
		break;
	}
	p[0] = (uint8_t)ms;
	p[1] = r ? (r->is_host ? 1 : 2) : 0;
	/* GB SessionPhase: 0 none, 1 connecting (the lobby, the match start), 3 plugged (running) */
	p[2] = !s || s->phase >= BO_PH_ENDED ? 0 : s->phase == BO_PH_RUNNING ? 3 : 1;
	p[3] = 0;
	put_text(p + MS_PEER_NAME, "", NAME_LEN);
	put_text(p + MS_PEER_CODE, "", CODE_LEN);
	for (i = 0; r && i < r->player_count; ++i) {
		if (!r->players[i].is_local) {
			put_text(p + MS_PEER_NAME, r->players[i].display_name, NAME_LEN);
			put_text(p + MS_PEER_CODE, r->players[i].connect_code, CODE_LEN);
			break;
		}
	}
	if (ms == MS_ERROR)
		put_text(p + MS_ERROR_TEXT, g.error, ERROR_LEN);
	return ms;
}

static void log_match_state(uint32_t seq, const char *what, int ms)
{
	static const char *const names[] = {"IDLE", "INITIALIZING", "MATCHMAKING", "OPPONENT_CONNECTING",
					    "CONNECTION_SUCCESS", "ERROR"};
	char line[300];
	if (ms == g.last_ms)
		return;
	g.last_ms = ms;
	sprintf(line, "request %u %s -> mmState %d %s%s%s", seq, what, ms, names[ms], ms == MS_ERROR ? ": " : "",
		ms == MS_ERROR ? g.error : "");
	say(line);
}

/* GB FindOpponent: a new search always starts over (the old search or connection dropped first). */
static void find_opponent(const uint8_t *in)
{
	static const char *const modes[] = {"Ranked", "Unranked", "Direct", "Teams", "?", "2v2", "pair"};
	char line[300];
	cleanup("a new search");
	g.mode = in[0];
	g.locked_char = in[1];
	g.costume = in[2];
	g.team = in[3];
	get_text(g.target, in + FO_CODE, CODE_LEN);
	sprintf(line, "FIND_OPPONENT: mode %u (%s), locked char 0x%02x, costume %u, team %u, code \"%s\". So far %u "
		      "status, %u code suggestion, %u other unsupported requests",
		g.mode, g.mode < 7 ? modes[g.mode] : "?", g.locked_char, g.costume, g.team, g.target, g.status_asked,
		g.suggestions, g.unsupported);
	say(line);
	g.last_ms = -1;
	/* Ranked::OnSearch; GB FindOpponent 968-974: the search the game starts itself after a set
	 * ended in its ping check keeps away from that opponent */
	g.end_notice = 0;
	rr_search();
	g.avoid = g.mode == MODE_RANKED && g.requeue_at && ppw_time_ms() - g.requeue_at < REQUEUE_MS;
	g.requeue_at = 0;
	if (g.mode > MODE_DIRECT || (g.mode == MODE_RANKED && !ranked_allowed()))
		fail("Peak+ on the Wii plays Direct and Unranked only, for now.");
	else if (g.mode == MODE_RANKED && g.b.local_size > L_LOCK_PAD && g.b.local[L_LOCK_PAD] >= 4 && g.b.local[L_LOCK_PAD] < 8)
		/* a Wii Remote's match does not sync with Brawl Online's (README "Wii Remotes") */
		fail("Ranked from a Wii is played with a GameCube controller only.");
	else if (!g.account)
		fail("No account in /Project+/ppw_net.json (server, uid, playKey).");
	else if (g.mode == MODE_DIRECT && !g.target[0])
		fail("No connect code.");
	else if (g.net == 2)
		start_mm();
	else if (g.net < 0)
		fail("The network did not come up. Check the Wii's internet settings.");
	else
		enter(SR_NET, 0);
}

/* GB WriteResponse: the payload, then seq, cmd and status, respCount last (the game acts on it). */
static void respond(uint32_t seq, uint8_t cmd, uint8_t status, const uint8_t *payload)
{
	uint8_t *resp = g.b.mailbox + MB_RESP;
	memcpy(resp + 8, payload, RESP_PAYLOAD);
	wr32(resp, seq);
	resp[4] = cmd;
	resp[5] = status;
	wr32(g.b.mailbox + MB_RESP_COUNT, rd32(g.b.mailbox + MB_RESP_COUNT) + 1);
}

/* GB Service: requests in order, at most one response per frame and never over one the game has
 * not taken; CLEANUP_CONNECTION (and GP_COMPLETE_STEP, Ranked's) without an answer. */
static void service(void)
{
	static uint8_t p[RESP_PAYLOAD];
	uint8_t *mb = g.b.mailbox;
	char line[300];
	const uint32_t wr = rd32(mb + MB_REQ_WRITE);
	uint32_t rd = rd32(mb + MB_REQ_READ);
	int responded = 0;
	if (wr == rd)
		return;
	if (wr < rd) {
		wr32(mb + MB_REQ_READ, wr); /* the game's count started over (never within a boot): resync */
		return;
	}
	if (wr - rd > REQ_SLOTS) {
		/* posted before we were there (our module links 20 s after boot): the oldest are gone */
		sprintf(line, "%u request(s) were overwritten before they were read (posted %u, read %u)",
			wr - rd - REQ_SLOTS, wr, rd);
		say(line);
		rd = wr - REQ_SLOTS;
	}
	while (rd < wr) {
		const uint32_t seq = rd + 1;
		const uint8_t *slot = mb + MB_REQ + ((seq - 1) % REQ_SLOTS) * REQ_SIZE;
		const uint8_t cmd = slot[4];
		const uint8_t *in = slot + 8;
		const int needs = cmd != CMD_CLEANUP_CONNECTION && cmd != CMD_GP_COMPLETE_STEP;
		if (rd32(slot) != seq) {
			rd = seq; /* overwritten by a newer request, or not fully written: skipped */
			continue;
		}
		if (needs && (responded || rd32(mb + MB_RESP_COUNT) != rd32(mb + MB_RESP_SEEN)))
			break;
		memset(p, 0, sizeof(p));
		switch (cmd) {
		case CMD_GET_ONLINE_STATUS:
			/* (asked once a second on the menus: logged the first time) */
			p[0] = 1; /* logged in: the online modes unlock (OnlineMenu::modesLocked) */
			put_text(p + OS_NAME, g.a.display_name[0] ? g.a.display_name : "Wii", NAME_LEN);
			put_text(p + OS_CODE, g.a.connect_code, CODE_LEN);
			respond(seq, cmd, STATUS_OK, p);
			if (g.status_asked++ == 0) {
				sprintf(line, "request %u GET_ONLINE_STATUS -> state 1, name \"%s\", code \"%s\"%s", seq,
					g.a.display_name[0] ? g.a.display_name : "Wii", g.a.connect_code,
					g.account ? "" : " (no account: a search will say so)");
				say(line);
			}
			break;
		case CMD_FIND_OPPONENT:
			find_opponent(in);
			log_match_state(seq, "FIND_OPPONENT", match_state(p));
			respond(seq, CMD_GET_MATCH_STATE, STATUS_OK, p); /* answered with a match state */
			break;
		case CMD_GET_MATCH_STATE: {
			int ms;
			if (g.ranked && g.sr == SR_SESSION && g.session) {
				/* GB:1525-1548: the set ended in its ping check (declined, or the peer left before it
				 * was decided): the connection closes, IDLE with the line and percent 1 (PPOnline
				 * searches again by itself), and that search keeps away from this opponent */
				const char *end = rs_take_ping_check_end(&g.rs, g.session->disconnected, ppw_time_ms());
				if (end) {
					const MmPlayer *peer = port_player(mm_result(), g.session->local_slot ^ 1);
					char text[RS_TEXT_MAX];
					copy(text, sizeof(text), end);
					sprintf(line, "Ranked: the set ended in its ping check: %s; searching again", text);
					say(line);
					copy(g.avoid_uid, sizeof(g.avoid_uid), peer ? peer->uid : "");
					copy(g.after, sizeof(g.after), mm_result()->match_id);
					g.requeue_at = ppw_time_ms() | 1;
					rr_ping_declined();
					cleanup("the ping check ended the set");
					match_state(p);
					p[0] = MS_IDLE;
					p[MS_PERCENT] = 1;
					put_text(p + MS_ERROR_TEXT, text, ERROR_LEN);
					log_match_state(seq, "GET_MATCH_STATE", MS_IDLE);
					respond(seq, cmd, STATUS_OK, p);
					break;
				}
				/* GB:1558-1564: the set decided (or cancelled), the game back on the CSS: close */
				if (g.set_over) {
					say("Ranked: the set is over; closing the connection");
					cleanup("the ranked set is over");
				}
			}
			/* GB: the session over (the peer left or went silent): clean up, read as IDLE */
			if (g.sr == SR_SESSION && g.session && g.session->phase >= BO_PH_ENDED) {
				sprintf(line, "the session is over (%s): cleaning up", g.session->error[0] ? g.session->error : "-");
				say(line);
				cleanup("the session ended");
			}
			ms = match_state(p);
			if (ms == MS_IDLE && g.end_notice) {
				/* GB:1581-1590: a quality abort's or a cancelled set's line, once, as an error */
				ms = p[0] = MS_ERROR;
				put_text(p + MS_ERROR_TEXT, g.end_notice, ERROR_LEN);
				copy(g.error, sizeof(g.error), g.end_notice);
				g.end_notice = 0;
			}
			log_match_state(seq, "GET_MATCH_STATE", ms);
			respond(seq, cmd, STATUS_OK, p);
			break;
		}
		case CMD_CLEANUP_CONNECTION:
			sprintf(line, "request %u CLEANUP_CONNECTION (no answer)", seq);
			if (g.chat)
				g.env.chat->leave_match(); /* the match's chat ends with the online CSS (GB 1594-1597) */
			say(line);
			cleanup("CLEANUP_CONNECTION");
			g.last_ms = -1;
			break;
		case CMD_GP_COMPLETE_STEP: {
			/* GB:1746-1760: {kind, asl, aslHigh}; no answer */
			const uint16_t asl = asl_word(in[1], in[2]);
			int ok = 0;
			if (g.ranked && g.session) {
				RsInput ri;
				ranked_input(g.session, &ri);
				ok = rs_act(&g.rs, &ri, in[0], asl);
			}
			sprintf(line, "request %u GP_COMPLETE_STEP stage 0x%02x asl %04x%s", seq, in[0], asl, ok ? "" : " (refused)");
			say(line);
			break;
		}
		case CMD_GP_FETCH_STEP: {
			/* GB GameStepResponse (1053-1130); no set: all zero (inactive) */
			if (g.ranked && g.session) {
				RsInput ri;
				RsView v;
				char key[120];
				ranked_input(g.session, &ri);
				rs_current(&g.rs, &ri, &v);
				/* GB:1058-1061: the opponent's name or the stage select is shown: leaving is rated */
				if (v.active && (v.to_sss || v.type == RS_STEP_CHAR))
					rr_stage_select();
				if (v.play_at_ping) {
					bo_session_quality_ignore_ping(g.session, 1);
					say("Ranked: both play at a high round trip: the match quality no longer counts it");
				}
				rs_write_step(&g.rs, &v, ri.locks, p);
				/* logged when the step changes (its line counts the seconds down) */
				sprintf(key, "active=%u type=%u turn=%u count=%u sss=%u lock=%u time_up=%u stages=%u ping=%u/%u/%u", v.active,
					v.type, v.my_turn, v.count, v.to_sss, v.may_lock, v.time_up, v.n_selectable, v.ping_ms, v.my_answer,
					v.peer_answer);
				if (strcmp(key, g.step_log)) {
					copy(g.step_log, sizeof(g.step_log), key);
					sprintf(line, "request %u GP_FETCH_STEP %s text '%.100s'", seq, key, v.text);
					say(line);
				}
			}
			respond(seq, cmd, STATUS_OK, p);
			/* GB:1607-1615: an opponent whose step ran out long ago without their game completing it
			 * is gone: the connection closes, the set ends as if they had left */
			if (g.ranked && rs_opponent_stalled(&g.rs)) {
				say("Ranked: the opponent stopped answering the game setup; cleaning up");
				rr_peer_gone(bo_session_early(g.session));
				cleanup("the opponent stalled");
			}
			break;
		}
		case CMD_GET_RANK:
			/* RankInfo (GB RankResponse): state 0 (PPOnline shows no rating) until a set's result
			 * gave the rating (ranked_report.c) */
			rr_rank(p);
			respond(seq, cmd, STATUS_OK, p);
			if (first_time(cmd) || p[0] != g.rank_last) {
				g.rank_last = p[0];
				sprintf(line, "request %u GET_RANK -> state %u, hasChange %u, rating bits %08x, sets %u, change bits %08x", seq,
					p[0], p[1], rd32(p + 4), rd32(p + 8), rd32(p + 12));
				say(line);
			}
			break;
		default:
			respond(seq, cmd, STATUS_UNSUPPORTED, p);
			if (cmd == CMD_FETCH_CODE_SUGGESTION)
				++g.suggestions;
			else
				++g.unsupported;
			if (first_time(cmd)) {
				sprintf(line, "request %u cmd 0x%02x -> 0xFF unsupported (later ones counted, not logged)", seq, cmd);
				say(line);
			}
			break;
		}
		if (needs)
			responded = 1;
		rd = seq;
	}
	wr32(mb + MB_REQ_READ, rd);
}

/* ---- LOCAL and SESSION (GB SyncSession) */

/* GB SyncSession's lock-in (2621-2671): what the game's CSS wrote into LOCAL (only the character
 * select writes it), into the session every step; the session plays our player from the
 * controller that locked in (GS LocalPad: the lock-in's pad 0-7, else the config's). */
static void read_lock(BoSession *s)
{
	const uint8_t *lk = g.b.local + L_LOCK;
	BoLock l;
	uint32_t seq, i;
	uint8_t pad;
	if (g.b.local_size < L_OWN + BO_PORT_VALUES_SIZE)
		return;
	seq = rd32(lk);
	if (!seq)
		return;
	memset(&l, 0, sizeof(l));
	l.ready = lk[LK_READY] != 0;
	l.css = lk[LK_CSS];
	l.kind = lk[LK_KIND];
	l.costume = lk[LK_COSTUME];
	l.stage = (uint16_t)(lk[LK_STAGE] << 8 | lk[LK_STAGE + 1]);
	l.asl_high = g.b.version >= 15 && g.b.local_size > L_LOCK_ASL_HIGH;
	l.asl = asl_word(lk[LK_ASL], l.asl_high ? g.b.local[L_LOCK_ASL_HIGH] : 0);
	l.game = lk[LK_GAME];
	l.team = g.b.local[L_LOCK_TEAM];
	for (i = 0; i < BO_PORT_VALUES_SIZE; ++i)
		l.pv[i] = g.b.local[L_OWN + i];
	pad = g.b.local[L_LOCK_PAD];
	/* set from the controller itself, whatever the game wrote there */
	l.pv[PV_CONTROLLER] = pad >= 4 && pad < 8 ? PV_WII : 0;
	bo_session_set_lock(s, &l);
	if (pad < 8)
		s->cfg.local_pad = pad;
	if (seq != g.lock_seq) {
		char line[200];
		g.lock_seq = seq;
		sprintf(line, "LOCAL lock-in #%u: %s for game %u, char %02x costume %u, stage %04x asl %04x, controller %u%s", seq,
			l.ready ? "ready" : "not ready", l.game, l.kind, l.costume, l.stage, l.asl, pad,
			pad >= 4 && pad < 8 ? " (a Wii Remote: Peak+ plays GameCube controllers only, the match will not sync)" : "");
		say(line);
	}
}

static void sync(void)
{
	const BoSession *s = g.session;
	const MmResult *r = g.have_match ? mm_result() : 0;
	const int active = s && s->phase < BO_PH_ENDED;
	const int in_match = active && s->phase >= BO_PH_BARRIER && s->phase <= BO_PH_RUNNING;
	BoLobby lb;
	uint8_t local[L_OURS_END];
	uint8_t *o = g.session_img;
	const uint32_t size = g.b.session_size < SESSION_MAX ? g.b.session_size : SESSION_MAX;
	int i;
	memset(&lb, 0, sizeof(lb));
	if (active)
		read_lock(g.session);
	if (active)
		bo_session_lobby(s, &lb);
	/* LOCAL, Dolphin's bytes only (the rest is the game's) */
	memset(local, 0, sizeof(local));
	local[L_STATE] = !active ? 0 : in_match ? 3 : s->phase >= BO_PH_CONNECTED && !s->peer_left ? 2 : 1;
	local[L_LOCAL_PORT] = active ? s->local_slot : 0xFF;
	local[L_REMOTE_READY] = active && lb.remote_ready;
	local[L_DISCONNECTED] = s && s->disconnected;
	put_text(local + L_PEER_NAME, "", NAME_LEN);
	if (active && r) {
		const MmPlayer *peer = port_player(r, s->local_slot ? 0 : 1);
		if (peer)
			put_text(local + L_PEER_NAME, peer->display_name, NAME_LEN);
	}
	if (g.b.local_size >= L_OURS_END && (!g.local_written || memcmp(local + 4, g.local_last + 4, L_OURS_END - 4))) {
		memcpy(g.b.local + 4, local + 4, L_OURS_END - 4);
		memcpy(g.local_last, local, sizeof(local));
		g.local_written = 1;
		wr32(g.b.local, ++g.local_seq);
	}
	/* the desync byte, in the game's part (GB writes it every frame; 1: DESYNC DETECTED) */
	if (g.b.local_size > L_DESYNCED && (s && s->desynced) != g.desynced_last) {
		g.desynced_last = s && s->desynced;
		g.b.local[L_DESYNCED] = g.desynced_last;
	}
	/* SESSION: never while a match runs (the same on both machines for the whole match) */
	if (in_match || size < S_RULES)
		return;
	memset(o, 0, size);
	if (active) {
		/* SS_MATCH_READY once the game's setup is decided and the peer is heard (the game leaves
		 * its CSS for the match then), else SS_LOBBY */
		const BoMatchSetup *st = lb.setup;
		const int connected = s->phase >= BO_PH_CONNECTED && !s->peer_left;
		int highest = 0;
		o[S_STATE] = st && connected ? 2 : 1;
		o[S_MODE] = g.mode;
		o[S_GAME] = (uint8_t)lb.game;
		o[S_LAST_WINNER] = lb.last_winner;
		o[S_STAGE] = (uint8_t)((st ? st->stage : BO_NO_STAGE) >> 8);
		o[S_STAGE + 1] = (uint8_t)(st ? st->stage : BO_NO_STAGE);
		o[S_ASL] = st ? (uint8_t)st->asl : 0;
		if (st && g.b.version >= 9 && size > S_ASL_HIGH)
			o[S_ASL_HIGH] = (st->asl & 0x80) ? 0 : (uint8_t)((st->asl >> 8) & 0x1F);
		/* the highest present port + 1 (ppom.h); before the setup the player count */
		for (i = 0; st && i < PLAYERS; ++i) {
			if (st->players[i].present)
				highest = i + 1;
		}
		o[S_NUM_PLAYERS] = (uint8_t)(highest ? highest : 2);
		if (st && st->teams && size > S_TEAMS)
			o[S_TEAMS] = st->team_colors ? TEAMS_COLORS : TEAMS_RAINBOW;
		for (i = 0; i < PLAYERS; ++i) {
			uint8_t *pl = o + S_PLAYERS + i * SP_SIZE;
			const MmPlayer *mp = r && i < 2 ? port_player(r, i) : 0;
			const BoSetupPlayer *sp = st && st->players[i].present ? &st->players[i] : 0;
			pl[SP_PRESENT] = sp != 0;
			pl[SP_KIND] = sp ? sp->kind : 0xFF;
			pl[SP_COSTUME] = sp ? sp->costume : 0;
			pl[SP_TEAM] = sp && st->teams ? sp->team : NO_TEAM;
			pl[SP_PICKS_STAGE] = (lb.pickers >> i) & 1;
			put_text(pl + SP_NAME, mp ? mp->display_name : "", NAME_LEN);
			put_text(pl + SP_CODE, mp ? mp->connect_code : "", CODE_LEN);
			if (sp)
				memcpy(pl + SP_PORT_VALUES, sp->pv, BO_PORT_VALUES_SIZE);
		}
		/* the session's rules, from mm's ticket (MatchRules SessionBytes) */
		if (r && r->rules.present && size >= S_PLAY) {
			const MmRules *ru = &r->rules;
			uint8_t *b = o + S_RULES;
			b[0] = 1;
			b[1] = ru->style;
			b[2] = ru->stocks;
			b[3] = ru->time_minutes;
			b[4] = ru->damage_ratio;
			b[5] = ru->team_attack != 0;
			b[6] = ru->pause_normal != 0;
			b[7] = ru->item_frequency;
			memcpy(b + 8, ru->item_switch, 8);
			b[0x10] = ru->hazards != 0;
			b[0x11] = ru->auto_l_cancel != 0;
			b[0x12] = ru->input_assist != 0;
			memcpy(b + 0x18, ru->hazard_stages, MM_HAZARD_STAGES);
			/* v9: SpecialBytes: no special row (mm.c refuses rules with one), stamina type 1 (the
			 * game's set rule +7 = type - 1); BrawlRulesBytes all 0 (score display off, damage gauge
			 * on, no MK stage clause: mm.c refuses the others) */
			if (g.b.version >= 9 && size > S_SPECIAL + SPX_STAMINA_TYPE)
				o[S_SPECIAL + SPX_STAMINA_TYPE] = 1;
		}
		/* PutRestore (GB:2279-2294): the next game plays a desynced one again from the frame both
		 * agreed on (values in Restore's ranges, checked as they came, bo_control.c) */
		if (st && st->restore.valid && size >= SESSION_V6) {
			o[S_RESTORE] = 1;
			for (i = 0; i < PLAYERS; ++i) {
				uint8_t *pl = o + S_PLAYERS + i * SP_SIZE;
				if (!pl[SP_PRESENT])
					continue;
				pl[SP_RESTORE_STOCKS] = st->restore.stocks[i];
				wr32(pl + SP_RESTORE_DAMAGE, st->restore.damage[i]);
			}
			wr32(o + S_RESTORE_FRAMES, st->restore.frames_left);
		}
		/* v10: anyone picks (Direct): the flag, and the match's stages as the starters */
		if (s->cfg.anyone_picks && g.b.version >= 10 && size >= S_STAGES + 0x20) {
			uint32_t k;
			o[S_PLAY + RP_ANYONE_PICKS] = 1;
			for (k = 0; k < lb.num_stages; ++k) {
				if (lb.stages[k] < 0x100)
					o[S_STAGES + lb.stages[k] / 8] |= (uint8_t)(1u << (lb.stages[k] % 8));
			}
		}
	} else {
		o[S_STAGE] = o[S_STAGE + 1] = 0xFF;
		o[S_LAST_WINNER] = 0xFF;
		for (i = 0; i < PLAYERS; ++i)
			o[S_PLAYERS + i * SP_SIZE + SP_TEAM] = NO_TEAM;
	}
	if (g.session_written && !memcmp(o + 4, g.session_last + 4, size - 4))
		return;
	memcpy(g.b.session + 4, o + 4, size - 4);
	memcpy(g.session_last, o, size);
	g.session_written = 1;
	wr32(g.b.session, ++g.session_seq);
}

/* ---- entry points */

void ppo_serve_init(const PpoBlock *block, const PpoAccount *account, const PpoEnv *env)
{
	char line[300];
	memset(&g, 0, sizeof(g));
	g.b = *block;
	g.a = *account;
	g.env = *env;
	g.last_ms = -1;
	g.account = g.a.server[0] && g.a.uid[0] && g.a.play_key[0];
	g.chat = g.env.chat && g.account && private_server();
	if (g.account)
		g.net = ppw_net_init() == 0 ? 1 : -1;
	sprintf(line, "PPOM v%u: LOCAL %u bytes, SESSION %u bytes. Online as \"%s\" (code \"%s\"); %s", g.b.version,
		g.b.local_size, g.b.session_size, g.a.display_name[0] ? g.a.display_name : "Wii", g.a.connect_code,
		!g.account ? "no account (server, uid, playKey): searches answer an error"
		: g.net == 1 ? "starting the network for searches through mm"
			     : "the network did not start");
	say(line);
	if (g.account) {
		sprintf(line, "mm at %s:%u, app version %s, netcode %u; Ranked %s", g.a.server, g.a.port ? g.a.port : 43113,
			g.a.app_version[0] ? g.a.app_version : "0.1.0", g.a.netcode ? g.a.netcode : 2,
			ranked_allowed() ? "on (with the online connection to mm and reports to the accounts server)"
			: !g.a.ranked ? "off (\"ranked\": true not set)"
			: !g.a.accounts[0] ? "off (no \"accounts\" server for the reports)"
					   : "off: never on Brawl Online's servers (mm and accounts)");
		say(line);
		sprintf(line, "chat %s", g.chat ? "on (match groups through the online connection to mm)"
			: g.env.chat ? "off: never on Brawl Online's servers" : "off");
		say(line);
		if (ranked_allowed()) {
			RrUrl u;
			rr_url(g.a.accounts, &u);
			rr_start(&u, g.a.uid, g.a.play_key);
		}
	}
}

static void rr_log(void *ctx, const char *line)
{
	(void)ctx;
	say(line);
}

void ppo_serve_step(void)
{
	if (!g.b.mailbox)
		return;
	search_step();
	online_step();
	chat_frame();
	rr_frame(rr_log, 0);
	ranked_step();
	service();
	ranked_step(); /* our extra after a step or an act, in this frame's state */
	sync();
}

int ppo_serve_mm_state(void)
{
	static uint8_t p[RESP_PAYLOAD];
	return match_state(p);
}

const BoSession *ppo_serve_session(void) { return g.session; }
