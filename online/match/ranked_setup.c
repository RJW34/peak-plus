/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ranked_setup.c: see ranked_setup.h. Each part names the upstream function it follows (GS:
 * GameSetup.cpp, SF: SetFormat.cpp, GB: GameBridge.cpp). Upstream's lists of stages are vectors of
 * u16 that may hold 0, kinds above 255 and repeats, which every use skips; here they are kept as
 * their distinct kinds 1-255 in order, which every use sees the same.
 */
#include <string.h>
#include "ranked_setup.h"
#include "../json.h"

/* GS: Slippi's timers */
#define GRACE_SECONDS 3
#define WAIT_TIMEOUT_SECONDS 15
#define CHAR_SECONDS 45
#define TIMER_WINNER_CHAR 100
#define TIMER_LOSER_CHAR 101
#define TIMER_RESUME 102
#define TIMER_BOTH_CHARS 103
/* SF RankedFormat: best of 3, strikes 1-2-1 (the host first: first_striker_bits 0), 2 bans, Dave's
 * stupid rule. Begin's own checks of the lists make CheckFormat pass for every Ranked set (five
 * starters for four strikes; four counterpicks for two bans, the pick and Dave's rule). */
#define WINS_NEEDED 2
#define BANS 2
#define N_STRIKES 3
static const uint8_t strikes[N_STRIKES] = {1, 2, 1};
#define KIND_META_KNIGHT 0x18 /* SetFormat.h */
#define CSS_RANDOM 0x29       /* PeerData.h */
#define COSTUME_RANDOM 0x20
/* GS: the ping check. PING_CHECK_MS is PeerData::QUALITY_PING_MILD_MS; GameRoundTrip adds a frame of
 * polling, 1000 * 1001 / 60000 ms. */
#define PING_CHECK_MS 180
#define PING_CHECK_SAMPLES 8 /* GameplaySession.h */
#define PING_MEASURE_MS 3000
#define PING_GIVE_UP_MS 8000
#define PING_DECLINE_LINGER_MS 1500
enum { PR_PENDING, PR_CLEAR, PR_PLAY, PR_DECLINED };
/* GS CharOrder */
enum { ORDER_NONE, ORDER_WINNER_FIRST, ORDER_TOGETHER };
#define NO_PICKER (-2) /* FreePicker's nullopt */
/* GB: the GameStep payload */
#define GS_KINDS 8
#define GS_MAX_KINDS 40
#define GS_TEXT 0x30
#define GS_TEXT_LEN 64
#define GS_TIME_UP 0xB0
#define GS_PREVIEW 0xB4
#define GS_PREVIEW_PORTS 0xB5
#define GS_PREVIEW_SIZE 0x24
#define GS_PAGE 0x100
#define GS_PAGE_STAGES 0x104
#define GS_MAX_PAGE 39
#define GS_PING 0x12C
#define NAME_LEN 16

const uint8_t rs_default_starters[5] = {0x01, 0x02, 0x21, 0x2D, 0x2E};
const uint8_t rs_default_stages[15] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x09, 0x0C,
				       0x0D, 0x1C, 0x1F, 0x21, 0x23, 0x2D, 0x2E};

/* ---- text: upstream's fmt::format lines, built from pieces */

typedef struct {
	char *p;
	uint32_t cap, n;
} Text;

static void t_start(Text *t, char *buf, uint32_t cap)
{
	t->p = buf;
	t->cap = cap;
	t->n = 0;
	buf[0] = 0;
}

static void t_str(Text *t, const char *s)
{
	while (*s && t->n + 1 < t->cap)
		t->p[t->n++] = *s++;
	t->p[t->n] = 0;
}

static void t_num(Text *t, uint32_t v)
{
	char d[11];
	int n = 0;
	do {
		d[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (n && t->n + 1 < t->cap)
		t->p[t->n++] = d[--n];
	t->p[t->n] = 0;
}

/* "<what> (<seconds>)", the timers' lines */
static void t_secs(Text *t, uint32_t seconds)
{
	t_str(t, " (");
	t_num(t, seconds);
	t_str(t, ")");
}

/* ---- GS CharName: P+ v3.2's roster. A BrawlEx mod's names come from its card upstream
 * (GameBuild::CharacterName); Project+ has none, so any other kind is "a character". */

static const char *const char_names[0x36] = {
	"Mario", "Donkey Kong", "Link", "Samus", "Zero Suit Samus", "Yoshi", "Kirby", "Fox",
	"Pikachu", "Luigi", "Captain Falcon", "Ness", "Bowser", "Peach", "Zelda", "Sheik",
	"Ice Climbers", "Ice Climbers", 0, "Marth", "Mr. Game & Watch", "Falco", "Ganondorf", "Wario",
	"Meta Knight", "Pit", "Olimar", "Lucas", "Diddy Kong", "Pokemon Trainer", "Charizard",
	"Pokemon Trainer", "Squirtle", "Pokemon Trainer", "Ivysaur", "King Dedede", "Lucario", "Ike",
	"R.O.B.", "Jigglypuff", "Toon Link", "Wolf", "Snake", "Sonic", 0, 0, 0, 0, 0, 0, "Roy",
	"Mewtwo", 0, "Knuckles",
};

const char *rs_character_name(uint8_t kind)
{
	const char *n = kind < 0x36 ? char_names[kind] : 0;
	return n ? n : "a character";
}

/* ---- lists */

/* The distinct stage kinds of a list (GS / SF Usable), into out when it is not 0. */
static uint32_t usable(const uint16_t *list, uint32_t n, uint8_t *out)
{
	uint8_t seen[256];
	uint32_t i, count = 0;
	memset(seen, 0, sizeof(seen));
	for (i = 0; i < n; ++i) {
		const uint16_t k = list[i];
		if (k == 0 || k > 0xFF || seen[k])
			continue;
		seen[k] = 1;
		if (out)
			out[count] = (uint8_t)k;
		++count;
	}
	return count;
}

static int has(const uint8_t *list, uint32_t n, uint8_t k)
{
	uint32_t i;
	for (i = 0; i < n; ++i) {
		if (list[i] == k)
			return 1;
	}
	return 0;
}

/* ---- SF: the steps of a game */

typedef struct {
	int player;
	uint8_t type, count, seconds;
} StepInfo;

typedef struct {
	uint8_t striking;
	uint8_t n_steps;
	StepInfo steps[N_STRIKES];
	int step_idx; /* the step waiting for selections; -1: the stage is decided */
	int left;
	uint16_t n_remaining;
	uint8_t remaining[RS_MAX_KINDS];
	uint16_t stage;
} Steps;

typedef struct {
	const uint8_t *k;
	uint32_t n;
} Kinds;

static int set_over(const RankedSetup *rs)
{
	return rs->wins[0] >= WINS_NEEDED || rs->wins[1] >= WINS_NEEDED;
}

/* SF EvaluateSteps for the set's game `set_game`: both players' actions applied in order. */
static void evaluate_steps(const RankedSetup *rs, uint32_t set_game, const Kinds actions[2], int free_picker,
			   Steps *e)
{
	const int free_pick = free_picker == 0 || free_picker == 1;
	int loser = 0;
	uint32_t i, idx[2] = {0, 0};

	e->striking = (uint8_t)(!free_pick && (set_game <= 1 || rs->last_winner > 1));
	e->n_steps = 0;
	e->step_idx = -1;
	e->left = 0;
	e->n_remaining = 0;
	e->stage = RS_NO_STAGE;
	if (free_pick) {
		e->steps[e->n_steps++] = (StepInfo){free_picker, RS_STEP_PICK, 1, 30};
	} else if (!e->striking) {
		const int winner = rs->last_winner;
		loser = 1 - winner;
		e->steps[e->n_steps++] = (StepInfo){winner, RS_STEP_STRIKE, BANS, 30};
		e->steps[e->n_steps++] = (StepInfo){loser, RS_STEP_PICK, 1, 30};
	} else {
		/* players take turns from the first striker (the host); Slippi gives the last single strike 10 s */
		for (i = 0; i < N_STRIKES; ++i) {
			const int last = i + 1 == N_STRIKES;
			e->steps[e->n_steps++] = (StepInfo){(int)(i % 2), RS_STEP_STRIKE, strikes[i],
							    (uint8_t)(last && strikes[i] == 1 ? 10 : 30)};
		}
	}
	/* the pool: the MK stage clause's every stage (counterpicks, then the starters they lack), the
	 * starters, or the counterpicks; Dave's stupid rule: the loser cannot pick the stage they last
	 * won on */
	if (free_pick || !e->striking) {
		for (i = 0; i < rs->n_counterpicks; ++i) {
			const uint8_t k = rs->counterpicks[i];
			if (!free_pick && rs->wins[loser] > 0 && k == rs->last_win_stage[loser])
				continue;
			e->remaining[e->n_remaining++] = k;
		}
	}
	if (free_pick || e->striking) {
		for (i = 0; i < 5; ++i) {
			if (!has(e->remaining, e->n_remaining, rs->starters[i]))
				e->remaining[e->n_remaining++] = rs->starters[i];
		}
	}
	for (i = 0; i < e->n_steps; ++i) {
		const StepInfo *st = &e->steps[i];
		const Kinds *list = &actions[st->player];
		int need = st->count;
		while (need > 0 && idx[st->player] < list->n) {
			const uint8_t k = list->k[idx[st->player]++];
			uint32_t j;
			for (j = 0; j < e->n_remaining && e->remaining[j] != k; ++j)
				;
			if (j == e->n_remaining)
				continue; /* not selectable (a peer's bad action): ignored */
			if (st->type == RS_STEP_PICK) {
				e->stage = k;
			} else {
				memmove(&e->remaining[j], &e->remaining[j + 1], e->n_remaining - j - 1u);
				--e->n_remaining;
			}
			--need;
		}
		if (need > 0) {
			e->step_idx = (int)i;
			e->left = need;
			return;
		}
	}
	if (e->striking && e->n_remaining)
		e->stage = e->remaining[0];
}

/* ---- GS: the session's view of the set */

static uint32_t set_game_of(const RankedSetup *rs, uint32_t game)
{
	return rs->first_game - 1 + game; /* u32: right modulo 2^32 after restarts */
}

/* GS EnterGame: the session's `game` is the one we act in (our actions start over). */
static void enter_game(RankedSetup *rs, uint32_t game)
{
	if (rs->act_game == game)
		return;
	rs->act_game = game;
	rs->n_actions = 0;
	rs->pick_asl = 0;
}

/* GS SideActions: side `side`'s actions in the session's `game`: ours for our side, else what the
 * peer's machine sends (GsOf: its "gs" for that game). */
static Kinds side_actions(const RankedSetup *rs, int side, uint32_t game, const RsExtra *peer)
{
	Kinds a = {0, 0};
	if (side == rs->local) {
		if (rs->act_game == game) {
			a.k = rs->actions;
			a.n = rs->n_actions;
		}
	} else if (peer && peer->gs && peer->g == game) {
		a.k = peer->a;
		a.n = peer->n_a;
	}
	return a;
}

/* GS Evaluate / EvaluateShown (the same for sides of one player). */
static void evaluate(const RankedSetup *rs, uint32_t game, const RsInput *in, int free_picker, Steps *e)
{
	Kinds lists[2];
	lists[0] = side_actions(rs, 0, game, in->peer);
	lists[1] = side_actions(rs, 1, game, in->peer);
	evaluate_steps(rs, set_game_of(rs, game), lists, free_picker, e);
}

/* GS SideLocked: the side's player is locked in for the session's `game`. */
static int side_locked(int side, uint32_t game, const RsInput *in)
{
	const RsLock *l = &in->locks[side];
	return l->present && l->ready && l->game == game && l->kind != 0xFF;
}

/* GS FreePicker: the MK stage clause's picker for the session's `game` (SF MkClausePicker: -1 none,
 * also without the clause); NO_PICKER while a player's character for it is not known yet. After a
 * draw the last game's characters are kept. */
static int free_picker(const RankedSetup *rs, uint32_t game, const RsInput *in)
{
	uint8_t chars[2];
	int side;
	if (!rs->mk_clause)
		return -1;
	for (side = 0; side < 2; ++side) {
		const RsLock *l = &in->locks[side];
		if (!l->present || l->kind == 0xFF)
			return NO_PICKER;
		if (!(l->ready && l->game == game) && !(rs->last_winner == 0xFE && l->game + 1 == game))
			return NO_PICKER;
		chars[side] = l->kind;
	}
	if ((chars[0] == KIND_META_KNIGHT) == (chars[1] == KIND_META_KNIGHT))
		return -1;
	return chars[0] == KIND_META_KNIGHT ? 1 : 0;
}

/* GS CharOrderOf */
static int char_order(const RankedSetup *rs, uint32_t game)
{
	const uint32_t set_game = set_game_of(rs, game);
	if (set_game > 1 && rs->last_winner <= 1)
		return ORDER_WINNER_FIRST;
	if (rs->both_pick_first && set_game <= 1 && rs->last_winner == 0xFF)
		return ORDER_TOGETHER;
	return ORDER_NONE;
}

/* GS CharsPending: the session's `game` still waits for characters before its stage steps. */
static int chars_pending(const RankedSetup *rs, uint32_t game, const RsInput *in)
{
	return char_order(rs, game) != ORDER_NONE && !(side_locked(0, game, in) && side_locked(1, game, in));
}

/* GS ToPublish: our extra for `game`, published when it changed since the last one:
 * {"gs":{"a":[our actions],"g":game[,"l":asl byte][,"lh":buttons above it]}[,"pg":{"a":answer,"r":ms}]}
 * (picojson's bytes: keys in std::map order, whole numbers as digits). */
static void publish(RankedSetup *rs, uint32_t game)
{
	char buf[RS_EXTRA_MAX];
	JsonOut o;
	const int ours = rs->act_game == game;
	const uint8_t high = (rs->pick_asl & 0x80) ? 0 : (uint8_t)((rs->pick_asl >> 8) & 0x1F); /* AslHigh */
	uint32_t i;

	jo_init(&o, buf, sizeof(buf));
	jo_raw(&o, "{\"gs\":{\"a\":[");
	for (i = 0; ours && i < rs->n_actions; ++i) {
		if (i)
			jo_raw(&o, ",");
		jo_u32(&o, rs->actions[i]);
	}
	jo_raw(&o, "],\"g\":");
	jo_u32(&o, game);
	if (ours && rs->pick_asl) {
		jo_raw(&o, ",\"l\":");
		jo_u32(&o, (uint8_t)rs->pick_asl); /* AslLow */
	}
	if (ours && high) {
		jo_raw(&o, ",\"lh\":");
		jo_u32(&o, high);
	}
	jo_raw(&o, "}");
	if (rs->ping.on && rs->ping.own_ms >= 0) {
		jo_raw(&o, ",\"pg\":{\"a\":");
		jo_u32(&o, rs->ping.answer);
		jo_raw(&o, ",\"r\":");
		jo_u32(&o, (uint32_t)rs->ping.own_ms);
		jo_raw(&o, "}");
	}
	jo_raw(&o, "}");
	/* upstream compares with its last published text (none after Begin); ours holds "{}" then,
	 * which this never writes */
	if (o.len == rs->extra_len && memcmp(buf, rs->extra, o.len) == 0)
		return;
	memcpy(rs->extra, buf, o.len + 1);
	rs->extra_len = o.len;
	++rs->extra_seq;
}

static void set_extra_empty(RankedSetup *rs)
{
	memcpy(rs->extra, "{}", 3);
	rs->extra_len = 2;
	++rs->extra_seq;
}

/* GS Elapsed: whole seconds since timer `step` of `game` started (the first time it is asked for). */
static int elapsed(RankedSetup *rs, uint32_t game, int step, uint32_t now)
{
	if (rs->timer_game != game || rs->timer_step != step) {
		rs->timer_game = game;
		rs->timer_step = step;
		rs->timer_start = now;
	}
	return (int)((now - rs->timer_start) / 1000u);
}

static uint8_t clamp99(int v)
{
	return (uint8_t)(v < 0 ? 0 : v > 99 ? 99 : v);
}

/* GS TimerShown: the seconds a timer of `seconds` shows after `el`; notes an opponent's step that
 * ran out long ago. */
static uint8_t timer_shown(RankedSetup *rs, int seconds, int el, int mine)
{
	if (!mine && el > seconds + GRACE_SECONDS + WAIT_TIMEOUT_SECONDS)
		rs->opponent_stalled = 1;
	return clamp99(seconds - el);
}

static uint32_t random_below(RankedSetup *rs, uint32_t n)
{
	if (rs->random_below)
		return rs->random_below(rs->random_ctx, n);
	rs->rng ^= rs->rng << 13;
	rs->rng ^= rs->rng >> 17;
	rs->rng ^= rs->rng << 5;
	return rs->rng % n;
}

/* GS PingCheckHolds: Ranked's ping check before game 1. 1 while it holds the set's steps back, with
 * `v` filled in for it; *play when both players have just chosen to play. */
static int ping_check_holds(RankedSetup *rs, uint32_t game, const RsInput *in, RsView *v, uint8_t *play)
{
	RsPing *pc = &rs->ping;
	const uint32_t now = in->now_ms;
	const char *peer_name = rs->names[1 - rs->local];
	const char *who = peer_name[0] ? peer_name : "Opponent";
	int peer_ms = -1;
	uint8_t peer_answer = RS_PING_NONE;
	uint32_t open_ms;
	int peer_stuck;
	Text t;

	if (!pc->on || game != 1 || pc->result == PR_CLEAR || pc->result == PR_PLAY)
		return 0;
	if (!pc->started) {
		pc->started = 1;
		pc->since = now;
	}
	if (pc->own_ms < 0) {
		const uint32_t waited = now - pc->since;
		if (in->link_samples >= PING_CHECK_SAMPLES || (in->link_samples >= 1 && waited >= PING_MEASURE_MS) ||
		    waited >= PING_GIVE_UP_MS) {
			/* lround(median + 1000 * 1001 / 60000) ms, clamped to 0-9999 */
			int32_t own = 0;
			if (in->link_samples && in->link_us >= 0)
				own = in->link_us >= 10000000 ? 9999 :
				      (int32_t)(((uint32_t)in->link_us * 60u + 1001000u + 30000u) / 60000u);
			pc->own_ms = own > 9999 ? 9999 : own;
		}
	}
	if (in->peer) {
		peer_ms = in->peer->ping_ms;
		peer_answer = in->peer->ping_answer;
	}
	if (pc->ms < 0 && pc->own_ms >= 0 && peer_ms >= 0) {
		pc->ms = pc->own_ms > peer_ms ? pc->own_ms : peer_ms;
		if (pc->ms < PING_CHECK_MS) {
			pc->result = PR_CLEAR;
			return 0;
		}
		pc->open_at = now;
	}
	v->type = RS_STEP_PING;
	v->may_lock = 0;
	t_start(&t, v->text, sizeof(v->text));
	if (pc->ms < 0) {
		/* (no name yet: leaving is still free here, and the name would say whom it dodges) */
		t_str(&t, "Checking the connection...");
		return 1;
	}
	open_ms = now - pc->open_at;
	if (pc->answer == RS_PING_NONE && open_ms >= RS_PING_ANSWER_SECONDS * 1000u) {
		pc->answer = RS_PING_CANCEL;
		pc->timed_out = 1;
	}
	peer_stuck = peer_answer == RS_PING_NONE && open_ms >= (RS_PING_ANSWER_SECONDS + WAIT_TIMEOUT_SECONDS) * 1000u;
	if (pc->result == PR_PENDING) {
		if (pc->answer == RS_PING_CANCEL || peer_answer == RS_PING_CANCEL || peer_stuck) {
			Text e;
			pc->result = PR_DECLINED;
			pc->decided_at = now;
			t_start(&e, pc->end_text, sizeof(pc->end_text));
			if (pc->answer == RS_PING_CANCEL && pc->timed_out) {
				t_str(&e, "No answer: not played at ");
				t_num(&e, (uint32_t)pc->ms);
				t_str(&e, " ms");
			} else if (pc->answer == RS_PING_CANCEL) {
				t_str(&e, "You cancelled (");
				t_num(&e, (uint32_t)pc->ms);
				t_str(&e, " ms ping)");
			} else if (peer_answer == RS_PING_CANCEL) {
				t_str(&e, who);
				t_str(&e, " chose not to play at ");
				t_num(&e, (uint32_t)pc->ms);
				t_str(&e, " ms");
			} else {
				t_str(&e, who);
				t_str(&e, " did not answer");
			}
		} else if (pc->answer == RS_PING_PLAY && peer_answer == RS_PING_PLAY) {
			pc->result = PR_PLAY;
			*play = 1;
			return 0;
		}
	}
	v->ping_ms = (uint16_t)pc->ms;
	v->my_answer = pc->answer;
	v->peer_answer = peer_answer;
	v->my_turn = (uint8_t)(pc->answer == RS_PING_NONE && pc->result == PR_PENDING);
	v->seconds = clamp99(RS_PING_ANSWER_SECONDS - (int)(open_ms / 1000u));
	if (pc->result == PR_DECLINED) {
		t_str(&t, pc->end_text);
	} else if (v->my_turn) {
		t_str(&t, "High ping: ");
		t_num(&t, (uint32_t)pc->ms);
		t_str(&t, " ms - Play anyway?");
		t_secs(&t, v->seconds);
	} else {
		t_str(&t, "Waiting for ");
		t_str(&t, peer_name[0] ? peer_name : "opponent");
		t_secs(&t, v->seconds);
	}
	return 1;
}

/* ---- the API */

static void copy_name(char *dst, const char *src)
{
	uint32_t n = 0;
	if (src) {
		while (src[n] && n < RS_NAME_MAX)
			++n;
		/* not in the middle of a UTF-8 character */
		if (src[n])
			while (n && ((uint8_t)src[n] & 0xC0) == 0x80)
				--n;
		memcpy(dst, src, n);
	}
	dst[n] = 0;
}

void rs_begin(RankedSetup *rs, int local_port, const uint16_t *starters, uint32_t n_starters,
	      const uint16_t *stages, uint32_t n_stages, int mk_clause, uint32_t seed, uint32_t now_ms)
{
	uint8_t st[RS_MAX_KINDS];
	const uint32_t ns = usable(starters, n_starters, st);
	uint32_t nc;

	memset(rs, 0, sizeof(*rs));
	/* GS Begin: five different starters, else P+'s five; at least four different counterpicks, else
	 * P+'s legal list (both machines get the same lists from mm, so both fall back alike) */
	memcpy(rs->starters, n_starters == 5 && ns == 5 ? st : rs_default_starters, 5);
	nc = usable(stages, n_stages, rs->counterpicks);
	if (nc < 4) {
		memcpy(rs->counterpicks, rs_default_stages, sizeof(rs_default_stages));
		nc = sizeof(rs_default_stages);
	}
	rs->n_counterpicks = (uint16_t)nc;
	rs->mk_clause = (uint8_t)(mk_clause != 0);
	rs->active = 1;
	rs->local = local_port == 1 ? 1 : 0;
	rs->last_winner = 0xFF;
	rs->last_win_stage[0] = rs->last_win_stage[1] = RS_NO_STAGE;
	rs->first_game = 1;
	rs->timer_step = -1;
	rs->resume_stage = RS_NO_STAGE;
	rs->ping.own_ms = -1;
	rs->ping.ms = -1;
	rs->ping.on = 1;
	rs->ping.connected_at = now_ms;
	rs->ping.lost_link_ends_it = -1;
	rs->both_pick_first = 1;
	rs->rng = seed ? seed : 0x9E3779B9u;
	set_extra_empty(rs);
}

void rs_set_names(RankedSetup *rs, const char *port0, const char *port1)
{
	copy_name(rs->names[0], port0);
	copy_name(rs->names[1], port1);
}

void rs_end(RankedSetup *rs)
{
	if (!rs->active)
		return;
	rs->active = 0;
	set_extra_empty(rs);
}

int rs_is_active(const RankedSetup *rs)
{
	return rs->active;
}

int rs_set_done(const RankedSetup *rs)
{
	return !rs->active || set_over(rs);
}

uint32_t rs_set_game_of(const RankedSetup *rs, uint32_t session_game)
{
	return set_game_of(rs, session_game);
}

/* GS OnGameResult */
void rs_on_game_result(RankedSetup *rs, uint8_t winner, uint16_t stage)
{
	if (!rs->active)
		return;
	if (winner != 0xFE)
		winner = winner <= 1 ? winner : 0xFF; /* the winner's side: ports 0 and 1 are the sides */
	rs->last_winner = winner;
	if (winner < 2) {
		++rs->wins[winner];
		rs->last_win_stage[winner] = stage;
	}
	rs->resume_game = 0;
}

/* GS OnGameRestarting */
void rs_on_game_restarting(RankedSetup *rs, uint32_t session_game, uint16_t stage, uint16_t asl)
{
	if (!rs->active)
		return;
	--rs->first_game; /* the same set game again */
	rs->resume_game = session_game + 1;
	rs->resume_stage = stage;
	rs->resume_asl = asl;
}

/* GS Act */
int rs_act(RankedSetup *rs, const RsInput *in, uint8_t kind, uint16_t asl)
{
	const RsLobby *lb = &in->lobby;
	Steps e;
	uint32_t game;
	int fp;

	if (kind == RS_PING_ACT_PLAY || kind == RS_PING_ACT_CANCEL) {
		/* the ping check's popup: our answer, once, while it is asked */
		RsPing *pc = &rs->ping;
		if (!rs->active || !lb->active || lb->in_match || !pc->on || pc->ms < 0 || pc->result != PR_PENDING ||
		    pc->answer != RS_PING_NONE)
			return 0;
		pc->answer = kind == RS_PING_ACT_PLAY ? RS_PING_PLAY : RS_PING_CANCEL;
		publish(rs, lb->game);
		return 1;
	}
	if (!rs->active || !lb->active || lb->in_match || lb->setup_ready)
		return 0;
	game = lb->game;
	/* no stage before the characters (a stage select still open from before) */
	if (chars_pending(rs, game, in))
		return 0;
	fp = free_picker(rs, game, in);
	if (fp == NO_PICKER)
		return 0;
	enter_game(rs, game);
	evaluate(rs, game, in, fp, &e);
	if (e.step_idx < 0 || e.steps[e.step_idx].player != rs->local || !has(e.remaining, e.n_remaining, kind) ||
	    rs->n_actions >= RS_MAX_ACTIONS)
		return 0;
	if (e.steps[e.step_idx].type == RS_STEP_PICK)
		rs->pick_asl = asl;
	rs->actions[rs->n_actions++] = kind;
	publish(rs, game);
	return 1;
}

static void view_init(RsView *v)
{
	memset(v, 0, sizeof(*v));
	v->may_lock = 1;
	v->stage = RS_NO_STAGE;
}

/* GS Current */
void rs_current(RankedSetup *rs, const RsInput *in, RsView *v)
{
	const RsLobby *lb = &in->lobby;
	const uint32_t now = in->now_ms;
	uint32_t game;
	int order, fp;
	uint8_t play = 0;
	Text t;

	if (in->link_samples)
		rs->ping.peer_answered = 1;
	view_init(v);
	if (!rs->active || !lb->active || !lb->connected || lb->in_match || lb->disconnected || lb->setup_ready)
		return;
	game = lb->game;
	enter_game(rs, game);
	v->active = 1;
	v->game = game;
	t_start(&t, v->text, sizeof(v->text));
	if (set_over(rs)) {
		/* the set is decided: nothing more to choose (the connection closes on the CSS) */
		v->type = RS_STEP_DONE;
		v->may_lock = 0;
		t_str(&t, "Set complete");
		return;
	}
	if (rs->resume_game == game) {
		/* a desynced game starts again: no steps, the characters stay; each player readies up with
		 * START within RS_RESUME_SECONDS, else this machine readies its player itself (time_up) */
		const int mine = !side_locked(rs->local, game, in);
		const int el = elapsed(rs, game, TIMER_RESUME, now);
		v->type = RS_STEP_RESUME;
		v->stage = rs->resume_stage;
		v->my_turn = (uint8_t)mine;
		v->may_lock = (uint8_t)mine;
		v->seconds = timer_shown(rs, RS_RESUME_SECONDS, el, 1);
		v->time_up = (uint8_t)(mine && el >= RS_RESUME_SECONDS);
		if (mine) {
			t_str(&t, "Desync: press START");
		} else {
			const int peer = 1 - rs->local;
			t_str(&t, "Waiting on ");
			t_str(&t, !side_locked(peer, game, in) && rs->names[peer][0] ? rs->names[peer] : "opponent");
		}
		t_secs(&t, v->seconds);
		return;
	}
	/* P+ is character first: the characters on the CSS, then the stage steps on the stage select */
	order = char_order(rs, game);
	if (ping_check_holds(rs, game, in, v, &play)) {
		/* Ranked's ping check: no characters or stages until it is decided */
	} else if (order != ORDER_NONE && !(side_locked(0, game, in) && side_locked(1, game, in))) {
		v->type = RS_STEP_CHAR;
		t_start(&t, v->text, sizeof(v->text));
		if (order == ORDER_TOGETHER) {
			/* Ranked's game 1: the opponent's name, never their character (blind); both choose at
			 * once, 45 s, then the character on the CSS is taken */
			const int mine = !side_locked(rs->local, game, in);
			const int el = elapsed(rs, game, TIMER_BOTH_CHARS, now);
			const char *names = rs->names[1 - rs->local];
			v->my_turn = (uint8_t)mine;
			v->seconds = timer_shown(rs, CHAR_SECONDS, el, mine);
			v->time_up = (uint8_t)(mine && el >= CHAR_SECONDS + GRACE_SECONDS);
			if (names[0]) {
				t_str(&t, "Opponent: ");
				t_str(&t, names);
			} else {
				t_str(&t, "Opponent found");
			}
			t_str(&t, mine ? " - Press START" : " - Waiting");
			t_secs(&t, v->seconds);
		} else {
			/* Slippi: the winner chooses a character first, then the loser, seeing it; 45 s each,
			 * then the character on the CSS is taken */
			const int winner_side = rs->last_winner <= 1 ? rs->last_winner : 0;
			const int winner = winner_side == rs->local;
			const int winner_locked = side_locked(winner_side, game, in);
			const RsLock *peer_lock = &in->locks[winner_side];
			const int mine = winner != winner_locked; /* the winner's step, then the loser's */
			const int el = elapsed(rs, game, winner_locked ? TIMER_LOSER_CHAR : TIMER_WINNER_CHAR, now);
			v->my_turn = (uint8_t)mine;
			v->seconds = timer_shown(rs, CHAR_SECONDS, el, mine);
			v->time_up = (uint8_t)(mine && el >= CHAR_SECONDS + GRACE_SECONDS);
			if (mine && winner) {
				t_str(&t, "Press START to lock in");
			} else if (mine) {
				/* a winner on RANDOM shows only RANDOM until the match: so does the loser's line */
				t_str(&t, "Your turn: ");
				t_str(&t, rs->names[winner_side][0] ? rs->names[winner_side] : "they");
				t_str(&t, " picked ");
				t_str(&t, peer_lock->present && peer_lock->css == CSS_RANDOM ? "Random" :
					  rs_character_name(peer_lock->present ? peer_lock->kind : 0xFF));
			} else {
				/* who is picking: the winner (then we), or the loser */
				const int side = winner ? 1 - winner_side : winner_side;
				t_str(&t, rs->names[side][0] ? rs->names[side] : "Opponent");
				t_str(&t, " is picking");
				if (!winner)
					t_str(&t, ", then you");
			}
			t_secs(&t, v->seconds);
		}
		v->may_lock = v->my_turn;
	} else if ((fp = free_picker(rs, game, in)) == NO_PICKER) {
		/* the MK stage clause decides the steps from the characters: until every player is locked
		 * in for this game, no stage steps */
		const RsLock *own = &in->locks[rs->local];
		const int mine = !(own->present && own->ready && own->game == game && own->kind != 0xFF);
		v->type = RS_STEP_CHAR;
		v->my_turn = (uint8_t)mine;
		v->may_lock = (uint8_t)mine;
		t_start(&t, v->text, sizeof(v->text));
		t_str(&t, mine ? "Press START to lock in" : "Waiting on opponent");
	} else {
		Steps e;
		uint32_t i;
		evaluate(rs, game, in, fp, &e);
		if (e.step_idx >= 0) {
			/* Slippi: a step whose time runs out is completed with a random selection by the player
			 * whose step it is */
			const StepInfo *st = &e.steps[e.step_idx];
			if (st->player == rs->local && elapsed(rs, game, e.step_idx, now) >= st->seconds + GRACE_SECONDS &&
			    e.n_remaining && rs->n_actions < RS_MAX_ACTIONS) {
				rs->actions[rs->n_actions++] = e.remaining[random_below(rs, e.n_remaining)];
				++rs->auto_actions;
				evaluate(rs, game, in, fp, &e);
			}
		}
		memcpy(v->selectable, e.remaining, e.n_remaining);
		v->n_selectable = e.n_remaining;
		/* the stage select's page: every stage of the set, the counterpick list in its order, then
		 * any starter it lacks */
		memcpy(v->page, rs->counterpicks, rs->n_counterpicks);
		v->n_page = rs->n_counterpicks;
		for (i = 0; i < 5; ++i) {
			if (!has(v->page, v->n_page, rs->starters[i]))
				v->page[v->n_page++] = rs->starters[i];
		}
		if (e.step_idx >= 0) {
			const StepInfo *st = &e.steps[e.step_idx];
			const int mine = st->player == rs->local;
			v->type = st->type;
			v->my_turn = (uint8_t)mine;
			v->count = (uint8_t)e.left;
			v->to_sss = 1;
			v->may_lock = 0;
			v->seconds = timer_shown(rs, st->seconds, elapsed(rs, game, e.step_idx, now), mine);
			t_start(&t, v->text, sizeof(v->text));
			if (st->type == RS_STEP_PICK) {
				t_str(&t, mine ? "Pick a stage" : "Opponent is picking");
			} else if (mine) {
				t_str(&t, e.striking ? "Strike " : "Ban ");
				t_num(&t, (uint32_t)e.left);
				t_str(&t, e.left == 1 ? " stage" : " stages");
			} else {
				t_str(&t, e.striking ? "Opponent is striking" : "Opponent is banning");
			}
			t_secs(&t, v->seconds);
		} else {
			/* the stage is decided and the characters are locked in (after a draw the last game's,
			 * so the CSS locks in again at once) */
			v->stage = e.stage;
			v->type = RS_STEP_DONE;
			v->time_up = 1;
		}
	}
	publish(rs, v->game);
	v->play_at_ping = play;
}

/* GS Decide: the session's stage decider (the host sets up only with it; the joiner checks). */
RsDecision rs_decide(RankedSetup *rs, const RsInput *in, uint32_t game)
{
	RsDecision d = {0, 0, RS_NO_STAGE, 0};
	Steps e;
	int fp;
	if (!rs->active)
		return d;
	d.applies = 1;
	if (set_over(rs)) {
		/* the set is decided: no game after it (the connection closes on the CSS) */
		d.wait = 1;
		return d;
	}
	if (rs->resume_game == game) {
		/* a desynced game played again: its stage */
		d.stage = rs->resume_stage;
		d.asl = rs->resume_asl;
		return d;
	}
	fp = free_picker(rs, game, in);
	if (fp == NO_PICKER) {
		d.wait = 1;
		return d;
	}
	evaluate(rs, game, in, fp, &e);
	if (e.step_idx >= 0 || e.stage == RS_NO_STAGE) {
		d.wait = 1;
		return d;
	}
	d.stage = e.stage; /* (PickAsl: 0, no alternate stages in Ranked) */
	return d;
}

int rs_opponent_stalled(const RankedSetup *rs)
{
	return rs->active && rs->opponent_stalled;
}

/* GS TakePingCheckEnd */
const char *rs_take_ping_check_end(RankedSetup *rs, int link_lost, uint32_t now_ms)
{
	RsPing *pc = &rs->ping;
	if (!rs->active || !pc->on || pc->end_taken)
		return 0;
	if (pc->result == PR_DECLINED && (link_lost || now_ms - pc->decided_at >= PING_DECLINE_LINGER_MS)) {
		pc->end_taken = 1;
		return pc->end_text;
	}
	if (pc->result == PR_PENDING && link_lost && rs_lost_link_ends_ping_check(rs, now_ms)) {
		const char *who = rs->names[1 - rs->local];
		Text e;
		pc->end_taken = 1;
		pc->result = PR_DECLINED;
		t_start(&e, pc->end_text, sizeof(pc->end_text));
		t_str(&e, who[0] ? who : "Opponent");
		t_str(&e, " left");
		return pc->end_text;
	}
	return 0;
}

/* GS LeaveIsFree (LeaveIsFreeInPingCheck: PING_CANCEL_SECONDS 1, PING_STUCK_SECONDS 15) */
int rs_leave_is_free(const RankedSetup *rs, uint32_t now_ms)
{
	const RsPing *pc = &rs->ping;
	uint32_t since;
	if (!rs->active || !pc->on || pc->result == PR_DECLINED)
		return 1;
	if (pc->result != PR_PENDING)
		return 0;
	since = now_ms - pc->connected_at;
	return !pc->peer_answered || (pc->own_ms > pc->ms ? pc->own_ms : pc->ms) >= PING_CHECK_MS || since < 1000 ||
	       since >= 15000;
}

/* GS LostLinkEndsPingCheck */
int rs_lost_link_ends_ping_check(RankedSetup *rs, uint32_t now_ms)
{
	RsPing *pc = &rs->ping;
	if (!rs->active || !pc->on || pc->end_taken || (pc->result != PR_PENDING && pc->result != PR_DECLINED))
		return 0;
	if (pc->lost_link_ends_it < 0)
		pc->lost_link_ends_it = (int8_t)rs_leave_is_free(rs, now_ms);
	return pc->lost_link_ends_it;
}

/* ---- the peer's extra (GS GsOf, KindsFrom, PeerPingFrom). Numbers are picojson's (whole numbers
 * as digits), so a value json_u32 does not read is one upstream does not take either. */

int rs_read_extra(const char *text, uint32_t len, RsExtra *out)
{
	const JsonSpan x = {text, len};
	JsonSpan gs, v, item;
	uint32_t n, i;

	memset(out, 0, sizeof(*out));
	out->ping_ms = -1;
	if (len < 2 || text[0] != '{')
		return -1;
	if (json_get(x, "gs", &gs) == 0 && gs.n && gs.p[0] == '{' && json_get(gs, "g", &v) == 0 &&
	    json_u32(v, &out->g) == 0) {
		out->gs = 1;
		if (json_get(gs, "a", &v) == 0 && v.n && v.p[0] == '[') {
			for (i = 0; i < RS_MAX_ACTIONS && json_item(v, i, &item) == 0; ++i) {
				if (json_u32(item, &n) || n < 1 || n > 0xFF)
					break;
				out->a[out->n_a++] = (uint8_t)n;
			}
		}
	}
	if (json_get(x, "pg", &gs) == 0 && gs.n && gs.p[0] == '{') {
		if (json_get(gs, "r", &v) == 0 && json_u32(v, &n) == 0 && n <= 9999)
			out->ping_ms = (int16_t)n;
		if (json_get(gs, "a", &v) == 0 && json_u32(v, &n) == 0 && (n == 1 || n == 2))
			out->ping_answer = (uint8_t)n;
	}
	return 0;
}

/* ---- GB GameStepResponse */

/* GB ToUtf16 + WriteU16Text: UTF-8 to big-endian UTF-16, at most max_units - 1 units ('?' for what
 * does not fit in one unit or is malformed). */
static void put_text(uint8_t *out, const char *s, uint32_t max_units)
{
	const uint32_t n = (uint32_t)strlen(s);
	uint32_t i = 0, u = 0;
	while (i < n && u + 1 < max_units) {
		const uint8_t c = (uint8_t)s[i];
		uint32_t cp = '?', len = 1;
		if (c < 0x80) {
			cp = c;
		} else if ((c & 0xE0) == 0xC0 && i + 1 < n) {
			cp = (uint32_t)(c & 0x1F) << 6 | ((uint8_t)s[i + 1] & 0x3F);
			len = 2;
		} else if ((c & 0xF0) == 0xE0 && i + 2 < n) {
			cp = (uint32_t)(c & 0x0F) << 12 | (uint32_t)((uint8_t)s[i + 1] & 0x3F) << 6 | ((uint8_t)s[i + 2] & 0x3F);
			len = 3;
		} else if ((c & 0xF8) == 0xF0) {
			len = 4;
		}
		out[2 * u] = (uint8_t)(cp >> 8);
		out[2 * u + 1] = (uint8_t)cp;
		++u;
		i += len;
	}
}

void rs_write_step(const RankedSetup *rs, const RsView *v, const RsLock locks[2], uint8_t out[RS_STEP_SIZE])
{
	const uint32_t n = v->n_selectable < GS_MAX_KINDS ? v->n_selectable : GS_MAX_KINDS;
	uint32_t i;
	uint8_t previewed = 0;

	memset(out, 0, RS_STEP_SIZE);
	out[0] = v->active;
	out[1] = v->type;
	out[2] = v->my_turn;
	out[3] = v->count;
	out[4] = v->to_sss;
	out[5] = v->may_lock;
	out[6] = (uint8_t)n;
	out[7] = v->seconds;
	memcpy(out + GS_KINDS, v->selectable, n);
	put_text(out + GS_TEXT, v->text, GS_TEXT_LEN);
	out[GS_TIME_UP] = v->time_up;
	/* the stage select players of a 1v1 set: each player's last lock-in and name, in port order with
	 * the port (a RANDOM lock-in's costume carries COSTUME_RANDOM) */
	if (v->active) {
		int port;
		for (port = 0; port < 2; ++port) {
			const RsLock *l = &locks[port];
			uint8_t *p = out + GS_PREVIEW + 4 + previewed * GS_PREVIEW_SIZE;
			if (!l->present || l->kind == 0xFF)
				continue;
			p[0] = 1;
			p[1] = l->kind;
			p[2] = (uint8_t)(l->css == CSS_RANDOM ? l->costume | COSTUME_RANDOM : l->costume);
			p[3] = (uint8_t)(port == rs->local);
			put_text(p + 4, rs->names[port], NAME_LEN);
			out[GS_PREVIEW_PORTS + previewed] = (uint8_t)(port + 1);
			++previewed;
		}
	}
	out[GS_PREVIEW] = previewed;
	out[GS_PING] = (uint8_t)(v->ping_ms >> 8);
	out[GS_PING + 1] = (uint8_t)v->ping_ms;
	out[GS_PING + 2] = v->my_answer;
	out[GS_PING + 3] = v->peer_answer;
	/* the stage select's page: a set with more stages than a page holds sends none */
	if (v->n_page <= GS_MAX_PAGE) {
		out[GS_PAGE] = (uint8_t)v->n_page;
		for (i = 0; i < v->n_page; ++i)
			out[GS_PAGE_STAGES + i] = v->page[i];
	}
}
