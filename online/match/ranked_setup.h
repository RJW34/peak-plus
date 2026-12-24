/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ranked_setup.h: Brawl Online's Ranked 1v1 game setup: game 1's blind
 * characters, the ping check, stage striking 1-2-1, the winner's two bans and the loser's
 * counterpick, the characters of games 2+ (winner first), the step timers, the restart of a
 * desynced game, the MK stage clause, the status lines and PPOnline's GameStep. Upstream:
 * core/src/Online/GameSetup.cpp (GS below) and SetFormat.cpp (SF), their headers, and GameBridge.cpp
 * GameStepResponse (GB:1053-1130) for the GP_FETCH_STEP payload (game-code PPOnline include/ppom.h
 * GameStep, 0x130 bytes).
 *
 * Only what a Ranked set of two players reaches is here: Begin with mm's starters and stages, sides
 * of one player on in-game ports 0 (host) and 1 (joiner), Ranked's format (best of 3, strikes
 * 1-2-1 with the host first, 2 bans, Dave's stupid rule), no alternate stages played. Rooms, 2v2,
 * other formats, TakeStepReport, OnGameNotCounted and Status are left out.
 *
 * Single-threaded, no allocation, no floats, no clock of its own. The caller (the PPOM backend and
 * the session, R3) gives every call what upstream reads from Gprb::Session at that moment, in an
 * RsInput: the lobby (GetLobby), both ports' lock-ins (GetPlayerLock), the peer's extra as last
 * heard (GetPlayerExtra, read once on receipt with rs_read_extra), the round trip measured for the
 * ping check (GetLinkRoundTrip) and the time in milliseconds of any monotonic clock.
 *
 *   rs_begin             a Ranked set's session starts (GameSetup::Begin + SetPortNames: rs_set_names)
 *   rs_current           GP_FETCH_STEP, every frame of the Ranked CSS and stage select (also runs the
 *                        step timers and makes a timed-out step's random choice)
 *   rs_write_step        the GameStep payload of that view
 *   rs_act               GP_COMPLETE_STEP: a strike, ban or pick, or the ping popup's answer
 *   rs_decide            the session's stage decider: the host sets a game up only with it, and the
 *                        joiner checks the host's setup against it
 *   rs_on_game_result    a game ended with GAME SET (or Ranked's quit, which loses)
 *   rs_on_game_restarting a game desynced and is played again (SetDesyncRecovery)
 *   rs_end               the set is over or left
 *
 * Our extra (what upstream's SetLocalExtra gets, carried as "x" in our control messages; R1) is
 * rs->extra, rs->extra_len bytes, exactly as picojson serializes upstream's; rs->extra_seq changes
 * whenever it does. rs_begin and rs_end set it to {}.
 */
#ifndef RANKED_SETUP_H
#define RANKED_SETUP_H

#include <stdint.h>

#define RS_MAX_ACTIONS 64 /* GS MAX_ACTIONS: a player's actions for one game, ours and a peer's */
#define RS_MAX_KINDS 255  /* stage kinds are 1-255: no list holds more distinct ones */
#define RS_NAME_MAX 64    /* a player's name, bytes (BO_NAME_MAX) */
#define RS_TEXT_MAX 160   /* a status line, bytes with the NUL (the longest is about 105) */
#define RS_EXTRA_MAX 400  /* our extra, bytes with the NUL (64 actions: about 330) */
#define RS_NO_STAGE 0xFFFF
#define RS_RESUME_SECONDS 45      /* GameSetup.h RESUME_SECONDS */
#define RS_PING_ANSWER_SECONDS 15 /* GameSetup.h PING_ANSWER_SECONDS */
#define RS_PING_ACT_PLAY 0xF1     /* GP_COMPLETE_STEP's kinds for the ping popup's answers */
#define RS_PING_ACT_CANCEL 0xF2
#define RS_STEP_SIZE 0x130        /* ppom.h GameStep */

/* SetFormat.h StepType (ppom.h StepType) */
enum { RS_STEP_NONE = 0, RS_STEP_STRIKE = 1, RS_STEP_PICK = 2, RS_STEP_CHAR = 3, RS_STEP_DONE = 4,
       RS_STEP_RESUME = 5, RS_STEP_PING = 6 };
/* GameSetup.h PingAnswer */
enum { RS_PING_NONE = 0, RS_PING_PLAY = 1, RS_PING_CANCEL = 2 };

/* A port's lock-in (GetPlayerLock: ours as the game last wrote it, the peer's as last heard). */
typedef struct {
	uint8_t present;  /* 0: none (upstream's nullopt: the peer not heard or gone) */
	uint8_t ready;    /* locked in for `game` */
	uint8_t css;      /* CSS id: 0x29 is RANDOM */
	uint8_t kind;     /* gmCharacterKind, 0xFF none */
	uint8_t costume;  /* for the GameStep's stage select players only */
	uint32_t game;    /* the session's game (1-based) it is for */
} RsLock;

/* GetLobby's part the setup reads. */
typedef struct {
	uint8_t active;       /* a network session exists */
	uint8_t connected;    /* the peer has been heard and has not left */
	uint8_t in_match;     /* barrier .. running */
	uint8_t disconnected; /* the session ended because the peer left or went silent */
	uint8_t setup_ready;  /* the setup of `game` is decided (host) or received (joiner) */
	uint32_t game;        /* the session's next game (1-based) */
} RsLobby;

/* The peer's extra as rs_read_extra reads it: what GS's GsOf / KindsFrom / PeerPingFrom take of it. */
typedef struct {
	uint8_t gs;      /* "gs" is an object with a whole "g" (else nothing of "gs" counts) */
	uint32_t g;      /* the session game its actions are for */
	uint8_t n_a;     /* its actions ("gs"."a"), up to the first that is not a stage kind */
	uint8_t a[RS_MAX_ACTIONS];
	int16_t ping_ms; /* "pg"."r", 0-9999: its round trip (0 none measured); -1: not sent */
	uint8_t ping_answer; /* "pg"."a": RS_PING_PLAY / RS_PING_CANCEL, else RS_PING_NONE */
} RsExtra;

typedef struct {
	RsLobby lobby;
	RsLock locks[2];      /* by in-game port: 0 the host, 1 the joiner */
	const RsExtra *peer;  /* the peer's extra as last heard; 0: none ({}) */
	int32_t link_us;      /* GetLinkRoundTrip: the median of the first pings, us; -1 none */
	uint32_t link_samples;/* how many pings measured it */
	uint32_t now_ms;
} RsInput;

/* GameSetup.h View: what the game shows and allows right now (GP_FETCH_STEP). */
typedef struct {
	uint8_t active;   /* a ranked set is on and the next game's setup is not finished */
	uint8_t type;     /* RS_STEP_* */
	uint8_t my_turn;
	uint8_t count;    /* selections left in this step */
	uint8_t to_sss;   /* a stage step: the game belongs on the stage select */
	uint8_t may_lock; /* CSS: START may lock in now */
	uint8_t time_up;  /* CSS: lock in now with the character on the CSS (no START needed) */
	uint8_t seconds;  /* seconds left in this step (0: no timer) */
	uint16_t n_selectable, n_page;
	uint8_t selectable[RS_MAX_KINDS]; /* the stages that can still be struck / picked */
	uint8_t page[RS_MAX_KINDS];       /* a stage step's page: every stage of the set */
	uint16_t stage;   /* the decided stage, RS_NO_STAGE */
	uint32_t game;
	uint16_t ping_ms; /* the ping popup: the set's round trip, ms */
	uint8_t my_answer, peer_answer; /* RS_PING_* */
	/* This call: both players chose to play at a high round trip. The session's match quality then
	 * no longer counts the round trip (upstream's SetQualityIgnorePing(true), called here). */
	uint8_t play_at_ping;
	char text[RS_TEXT_MAX]; /* the status line, UTF-8 ("" = the game's own) */
} RsView;

/* Gprb::Session::StageDecision */
typedef struct {
	uint8_t applies; /* 0: no set (the usual rule) */
	uint8_t wait;    /* the stage is not decided yet: hold the setup back */
	uint16_t stage;
	uint16_t asl;    /* AslWord (always 0: Ranked plays no alternate stages) */
} RsDecision;

typedef struct {
	uint8_t on, started;
	uint32_t since;      /* measuring since */
	int32_t own_ms;      /* ours, published (0: none measured); -1 not yet */
	int32_t ms;          /* the set's (both known); -1 not yet */
	uint32_t open_at;    /* the popup opened */
	uint8_t answer;      /* ours, RS_PING_* */
	uint8_t timed_out;   /* we did not answer in time */
	uint8_t result;      /* GS PingResult: 0 pending, 1 clear, 2 play, 3 declined */
	uint8_t end_taken;
	uint32_t decided_at;
	uint32_t connected_at;     /* the set began (rs_begin's now_ms) */
	uint8_t peer_answered;     /* a ping of ours was answered (Gprb::Session::PeerAnswered) */
	int8_t lost_link_ends_it;  /* rs_lost_link_ends_ping_check's answer once asked; -1 not yet */
	char end_text[RS_TEXT_MAX];
} RsPing;

typedef struct {
	uint8_t active;
	uint8_t local;           /* this player's side and in-game port: 0 the host, 1 the joiner */
	uint8_t mk_clause;       /* the rules' MK stage clause */
	uint8_t both_pick_first; /* game 1 starts with both choosing characters (set by rs_begin) */
	uint8_t starters[5];     /* the set's lists, each stage once (their distinct stage kinds in order) */
	uint8_t counterpicks[RS_MAX_KINDS];
	uint16_t n_counterpicks;
	/* SetState */
	uint8_t wins[2];
	uint8_t last_winner;     /* in-game port, 0xFE a draw, 0xFF none yet */
	uint16_t last_win_stage[2];
	uint32_t first_game;     /* the set's game of the session's game 1 (down by one per restart) */
	char names[2][RS_NAME_MAX + 1]; /* by in-game port, "" not known */
	uint32_t act_game;       /* the session game our actions are for */
	uint8_t n_actions;
	uint8_t actions[RS_MAX_ACTIONS];
	uint16_t pick_asl;       /* our last pick's alternate-stage buttons (published as "l"/"lh") */
	uint32_t timer_game;
	int32_t timer_step;
	uint32_t timer_start;
	uint32_t auto_actions;   /* steps that ran out and were done for us */
	uint8_t opponent_stalled;
	uint32_t resume_game;    /* the session game that plays a desynced game again, 0 none */
	uint16_t resume_stage, resume_asl;
	RsPing ping;
	uint32_t extra_len, extra_seq;
	char extra[RS_EXTRA_MAX];
	/* A step that ran out is done with a random stage: random_below(random_ctx, n) in [0, n), or,
	 * left 0, a xorshift seeded by rs_begin. Set it after rs_begin. */
	uint32_t (*random_below)(void *ctx, uint32_t n);
	void *random_ctx;
	uint32_t rng;
} RankedSetup;

/* A Ranked set starts (GameSetup::Begin, the starters/stages form, for Project+): our in-game port
 * (1 the joiner, anything else the host), mm's "starters" and "stages" (n 0: none). Starters that
 * are not exactly five different stages fall back to P+'s five; stages with fewer than four
 * different ones to P+'s legal list (Session::DefaultStages). `seed` seeds the random stage of a
 * step that runs out; `now_ms` is when the players connected. The names are cleared (rs_set_names). */
void rs_begin(RankedSetup *rs, int local_port, const uint16_t *starters, uint32_t n_starters,
	      const uint16_t *stages, uint32_t n_stages, int mk_clause, uint32_t seed, uint32_t now_ms);
/* SetPortNames: the players' names by in-game port (UTF-8, cut to RS_NAME_MAX bytes; 0 or "": not
 * known, "Opponent" is shown). */
void rs_set_names(RankedSetup *rs, const char *port0, const char *port1);
void rs_end(RankedSetup *rs);
int rs_is_active(const RankedSetup *rs);
/* The set is won (no more games), or there is no set. */
int rs_set_done(const RankedSetup *rs);
/* The set's game a session game is (a desynced game played again keeps its number). */
uint32_t rs_set_game_of(const RankedSetup *rs, uint32_t session_game);

/* GP_FETCH_STEP. */
void rs_current(RankedSetup *rs, const RsInput *in, RsView *v);
/* GP_COMPLETE_STEP: we strike, ban or pick `kind`, or answer the ping popup (RS_PING_ACT_*); `asl` is
 * the AslWord of the request's buttons. 1 when taken, 0 when refused. */
int rs_act(RankedSetup *rs, const RsInput *in, uint8_t kind, uint16_t asl);
/* The stage decider for the session's `game`. */
RsDecision rs_decide(RankedSetup *rs, const RsInput *in, uint32_t game);
/* A game ended: the winner's in-game port (0xFE a draw) and its stage. */
void rs_on_game_result(RankedSetup *rs, uint8_t winner, uint16_t stage);
/* The session's `session_game` desynced: the next session game plays it again on `stage` (`asl`)
 * with the same characters, once both players ready up (RS_STEP_RESUME). */
void rs_on_game_restarting(RankedSetup *rs, uint32_t session_game, uint16_t stage, uint16_t asl);
/* The opponent's step ran out long ago without their game completing it (Slippi's wait timeout):
 * the caller treats the opponent as gone. */
int rs_opponent_stalled(const RankedSetup *rs);
/* The set ended in its ping check: the line to show, once (0: not now). A decline is taken 1.5 s
 * after it is known, so the other machine hears the answer first; `link_lost` (the peer's session
 * is gone): at once, and while the check is undecided too ("<name> left"). */
const char *rs_take_ping_check_end(RankedSetup *rs, int link_lost, uint32_t now_ms);
/* The peer's session is gone: whether that ends the set as its ping check's end (declined already,
 * or left while leaving was free: rs_take_ping_check_end, void), not as an opponent's leave. Decided
 * at the first call after the link is lost, then kept for the set. */
int rs_lost_link_ends_ping_check(RankedSetup *rs, uint32_t now_ms);
/* This player leaves now, before the set's character step: whether that is free (1 without a ping
 * check). Leaving in the ping check counts as any other leave once the opponent's name is on
 * screen: free only in its first second, at a high ping, past 15 s, or when the peer never
 * answered a ping. */
int rs_leave_is_free(const RankedSetup *rs, uint32_t now_ms);

/* The peer's extra (the object its control message carries as "x"): 0 when it is an object. A
 * value that is not leaves `out` empty ({}), as does nothing heard. */
int rs_read_extra(const char *text, uint32_t len, RsExtra *out);
/* PPOnline's GameStep (GP_FETCH_STEP's payload, RS_STEP_SIZE bytes, big-endian) for `v`, with the
 * stage select players from `locks` (by in-game port) and rs's names, as GameStepResponse writes it. */
void rs_write_step(const RankedSetup *rs, const RsView *v, const RsLock locks[2], uint8_t out[RS_STEP_SIZE]);
/* GameSetup::CharacterName for P+ v3.2's roster ("a character" for any other kind). */
const char *rs_character_name(uint8_t kind);
/* P+'s five starters and its legal list (DefaultStarters, Session::DefaultStages). */
extern const uint8_t rs_default_starters[5];
extern const uint8_t rs_default_stages[15];

#endif
