/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_session.h: one player's side of a Brawl Online 1v1 Direct session, from "both peers in the
 * session" through the match start to frame 120.
 * Upstream: core/src/Rollback/GameplaySession.cpp (GS below): NetThread GS:4381-4709,
 * HandleControl GS:3772-4137, SendState GS:3230-3392, SendLeave GS:2188-2205, OnPeerLeft
 * GS:3467-3530, OnLoopTop's network part GS:12521-13110, ApplyMatchStart GS:11682-11797,
 * OnStageCreate GS:13159-13216, EndRunning GS:5566-5837.
 *
 * Single-threaded, no allocation, no clock of its own. The game's loop top drives it:
 *
 *   bo_session_recv(s, ip, port, data, len, now)   every datagram that came in (any order)
 *   bo_session_loop_top(s, now)                    once per loop-top pass
 *       BO_RUN:  run the frame as usual (the pads in bo_session_pads() when it says so)
 *       BO_WAIT: do not run the frame; feed the datagrams that come, then call it again soon (a
 *                barrier, the joiner's wait for the host's init block, the start barrier)
 *   bo_session_stage_create(s, now)                from the stage constructor hook (same values)
 *   bo_session_end_match(s, reason)                when a running match ends (EndRunning)
 *   bo_session_poll(s, now)                        the network duties alone (keep-alive state
 *                                                  every 50 ms, pings, timeouts), for a caller
 *                                                  that has no loop top for a while
 *
 * Every call does the network duties first, so a caller that only calls bo_session_loop_top (and
 * recv) keeps the session alive. Times are microseconds of any monotonic clock.
 *
 * Scope: host and joiner of an unported 1v1 (host P1, joiner P2), through the running match (S4:
 * GekkoNet inputs without prediction, bo_lockstep.h; desync checks; the end at game set). Not here:
 * the live countdown input ("cd"; this side never sends "cdl", so a Brawl Online host leaves it
 * off), rooms, 2v2, 3-4 players, IPv6. Outside Ranked a desync ends the game, as upstream's does,
 * and the next game starts fresh.
 *
 * Ranked (cfg.ranked; what Online/Ranked.cpp sets on the session, RK:402-418:
 * SetQuitLoses, SetQualityAbort, SetDesyncRecovery, SetDesyncLimit(3)). All of it is off otherwise.
 *   - The GameSetup extra: bo_session_set_extra (ours, "x" in our state); the peer's as last heard
 *     in s->peer.x (x_len bytes, x_seq counts its changes): rs_read_extra it when x_seq moves.
 *   - The stage decider: env.decide (SetStageDecider): the host sets a game up with it, the joiner
 *     logs a setup of the host's that differs from it (GS:4023-4031).
 *   - Desync recovery: every frame's checksum, stocks, damage and timer are kept (the last
 *     BO_REC_RING frames). A desync sends our checksums of the last confirmed frames ("dsr") until
 *     the next game starts; the host sets the same game up again (same players and stage) with
 *     the values of the last frame both agree on ("rs", DecideRestart GS:2924-2999); the joiner
 *     checks them against its own record (and plays them either way, as upstream). The game
 *     applies the setup's `restore` (SESSION restore, players[i].restoreStocks/restoreDamage,
 *     rules.restoreFrames: GameBridge PutRestore).
 *   - Desync limit: the third desync of the session cancels the game (s->desync_cancelled, the game
 *     shows BO_DESYNC_CANCEL_TEXT; the result says cancelled; the set ends).
 *   - Match quality (UpdateMatchQuality GS:7619-7714): every 150 frames from frame 120 a debt for
 *     the interval's slowness or round trip; at 30 we leave with "abort":"quality" and the session
 *     ends as a disconnect (s->quality_aborted, s->quality_cause); a peer's such leave in a match
 *     ends ours the same way. bo_session_quality_ignore_ping once both chose to play at a high
 *     ping. bo_session_early: an end now is reported early (Lobby.early).
 *   - A pause-screen quit loses the game for the quitter (SetQuitLoses).
 * The game result (GameResult, for the reporter): s->result, s->result_seq counts them.
 *
 * A quit that ends the match (the pause screen's L+R+A+START, Unranked's client pause): not counted,
 * as upstream's Unranked and Direct; with L+R+Y held (P+'s salty runback, PPOnline's SESSION quitBy
 * and quitRunback) every machine sets the next game up as the same match itself (EndRunning
 * GS:5662-5701, 5820-5830), and PPOnline goes from the match straight into it.
 *
 * The lobby (GS:2463-3200, GS:10283-10306, GetLobby GS:10441-10516), between games on the CSS:
 *   bo_session_set_lock(s, &lock)   our lock-in for the next game (SetLocalLock), whenever it
 *                                   changes: the character locked, the stage picked, unlocked
 *   bo_session_lobby(s, &view)      the next game, whether the peer is locked in for it (a Direct
 *                                   picker's CSS then goes to the stage select), who picks its
 *                                   stage, and its setup once the host decided it (the CSS leaves
 *                                   for the match only then, and plays that setup)
 * The host decides each game's setup (MaybeDecideSetup) as soon as both players are locked in for
 * it; the joiner takes the host's. After a game set both remember the winner and who picks next.
 *
 * The running match: before each loop top the caller gives our player's input sampled now
 * (bo_session_set_local_input); bo_session_loop_top returns BO_WAIT until the peer's input for the
 * frame is here, then BO_RUN with every port's pads for the frame in bo_session_pads().
 *
 * Rollback (cfg.rollback, with env.save and env.load, against Brawl Online's Dolphin, or another Peak+ Wii
 * that has it too): the session keeps the match's pace itself. A loop top that comes before the frame is due (s->due) gets
 * BO_WAIT; then the controller is read and sent, and the frame waits up to patience_us for the peer's
 * input. After that the game's state is saved, unless a guess is open already, and the frame runs on a
 * guess: the peer's last input again, as GekkoNet predicts. When the real one comes and the game would
 * have read it differently, the loop top goes back to the saved state and the next loop passes run those
 * frames again (s->rerun: not for showing), then the new one. At most cfg.rollback frames run past the
 * saved one; then the game waits. The peer is only told of frames that ran with its real inputs.
 */
#ifndef BO_SESSION_H
#define BO_SESSION_H

#include <stdint.h>
#include "bo_control.h"
#include "bo_frame.h"
#include "bo_gekko.h"
#include "bo_lockstep.h"
#include "bo_setup_hash.h"
#include "bo_start.h"

enum {
	BO_PH_CONNECTING,   /* the peer not heard yet */
	BO_PH_CONNECTED,    /* menus; the match start (seeds, init block) happens here */
	BO_PH_BARRIER,      /* at game frame 1: setup hash, the host's sync block and task order */
	BO_PH_COUNTDOWN,    /* frames 1-119, every port's pad from the barrier's holds */
	BO_PH_START_BARRIER,/* frame 120 reached: wait for the peer and GekkoNet's handshake */
	BO_PH_RUNNING,      /* frame 120 on (S4) */
	BO_PH_ENDED,        /* the peer left: the session is over */
	BO_PH_ERROR         /* the session gave up (error()): a leave was or will be sent */
};

enum { BO_RUN = 0, BO_WAIT = 1 };

/* A datagram to ip:port (host byte order values; the caller's socket sends it). */
typedef void (*BoSendFn)(void *ctx, uint32_t ip, uint16_t port, const uint8_t *data, uint32_t len);
/* The last countdown frame's load wait (RunIoWait, GS:13537-13601): 0 when no load is in flight
 * (or after waiting for it), else 1: the loop top stays and asks again. May be 0 (no wait). */
typedef int (*BoIoWaitFn)(void *ctx);
typedef void (*BoLogFn)(void *ctx, const char *line);
/* Gprb::Session::StageDecision: applies 0, the usual rule (picks, then random); wait, the stage is
 * not decided yet (hold the setup back); else stage / asl (AslWord). */
typedef struct {
	uint8_t applies, wait;
	uint16_t stage, asl;
} BoStageDecision;
typedef BoStageDecision (*BoDecideFn)(void *ctx, uint32_t game);
/* The live mirror's view of a match, where Brawl Online's replay recorder sees it: START when the
 * match runs (Gprb BeginReplay; frame -1, data 0), PADS with each frame's pads as the game gets them
 * (OnPass; 4 * BO_PAD_SIZE bytes), CRC with each frame's checksum (OnSave; one uint32_t), END when it
 * ends (EndReplay; data: the reason). */
/* PPOnline's SESSION: who quit (1-4, 0 none), from the pause screen */
#define BO_SESSION_QUIT_BY 0x21Du
enum { BO_MIRROR_START = 0, BO_MIRROR_PADS = 1, BO_MIRROR_CRC = 2, BO_MIRROR_END = 3 };
typedef void (*BoMirrorFn)(void *ctx, int event, int32_t frame, const void *data);

typedef struct {
	BoSendFn send;
	BoIoWaitFn io_wait;
	BoLogFn log;          /* may be 0 */
	void *ctx;
	BoMem mem;            /* guest memory (bo_start.h); mem.r.session 0 without PPOnline */
	uint32_t *scratch;    /* for the task walks: BO_START_SCRATCH_WII words on the Wii */
	uint32_t scratch_words;
	BoDecideFn decide;    /* Ranked's stage decider (rs_decide), or 0 */
	BoMirrorFn mirror;    /* the live mirror (online/mirror.h), or 0 */
	/* Rollback (both or neither): save keeps the game's state as it is now, the start of GekkoNet frame
	 * `frame`, in place of the last one kept (0: it cannot, and the match goes on without rollback); load
	 * goes back to it (0: it cannot, and the game ends as a desync). arm (may be 0): at the match's
	 * barrier, with the game loaded and held; 0: save and load will not work in this match. loading (may be
	 * 0): the game has asked for a file, and io_wait has not begun to read it: load takes that back, but
	 * nothing io_wait has read. */
	int (*save)(void *ctx, int32_t frame);
	int (*load)(void *ctx);
	int (*arm)(void *ctx);
	int (*loading)(void *ctx);
	/* (may be 0) Whether the game is preparing a song now. wait: io_wait waits for songs too, from now on. */
	int (*music)(void *ctx, int wait);
	/* (may be 0) How many us after `at` the TV refreshes next (1 to a frame); 0: not known now. */
	uint32_t (*to_refresh)(void *ctx, uint64_t at);
	/* (may be 0) The player's screen setting is about to be set to 16:9 for the match. */
	void (*pin)(void *ctx);
} BoSessionEnv;

typedef struct {
	uint8_t host;         /* 1: the host (P1, decides the seed and the match), 0: the joiner (P2) */
	uint32_t peer_ip;     /* the joiner needs it; a host may know it (0: from whoever sends first) */
	uint16_t peer_port;
	const char *name;     /* shown to the peer; kept by pointer */
	const char *game_id;  /* "RSBE01" */
	uint32_t session_seed;/* the host's (random; std::random_device upstream) */
	uint32_t control_id;  /* first control message id (random upstream) */
	uint16_t gekko_magic; /* GekkoNet session magic, not 0 */
	int input_delay;      /* our input delay in frames (0-9): GekkoNet's local delay, and the silence
			         timeout's; Brawl Online's default is 2. Negative: chosen at each match start
			         from the round trip (bo_auto_delay) */
	uint8_t local_pad;    /* the controller (0-3 GameCube, 4-7 Wii Remote) whose buttons are the hold */
	uint8_t no_lead;         /* 1: the Wii waits for the Dolphin's inputs itself (the old rule, no lead) */
#ifdef PPS3_TESTLINK
	uint32_t no_step_games;  /* a bit for each match that leaves out the frames more at once after a stall */
#endif
	int8_t test_local_delay; /* tests: 1 + our own input delay at most, the rest as lead (0: off) */
	int8_t test_lead;        /* tests: the lead with test_local_delay, frames (-128: what it saves) */
	uint16_t test_stage;  /* tests: the host's random stage for every game when it is in the pool (0: drawn) */
	uint8_t advertise_sp; /* 1: "sp" in our state (peers then send us 548-byte pieces); 0 (the Wii):
			         left out, peers send 1200-byte pieces (S3 step 4 on a Wii: 548-byte pieces
			         lost ~1%, 1200-byte ones none). We send 548-byte pieces to a peer with "sp". */
	uint8_t pin_screen;   /* 1: set the screen byte to 16:9 at the match start as upstream does;
			         0: refuse to start a match unless it already is (S3_DESIGN section 2) */
	uint32_t never_heard_us; /* end the session when the peer is never heard for this long while
			         connecting; 0: upstream's 20 s. Longer for a Direct test whose two machines
			         are booted by hand */
	/* The match options, as mm's get-ticket-resp gives them (Matchmaking.cpp:1393-1460, engine.rs
	 * 3690-3714; ConnectOptions GS.h:270-290). Direct: anyone_picks and alternate_stages; Unranked:
	 * neither; pick_from_stages is a room's. */
	const uint16_t *stages;   /* the random stages' list ("stages"), kept by pointer, each a versus
				     stage (ValidStageKind, which Matchmaking.cpp:1402-1413 checks as it
				     reads mm's reply: the glue's part); num_stages 0: P+ v3.2's legal list */
	uint32_t num_stages;      /* at most BO_STAGES_MAX */
	uint8_t anyone_picks;     /* "anyonePicks": both players pick every game's stage, the first pick
				     the host sees is played */
	uint8_t pick_from_stages; /* "pickFromStages": a pick that is not on `stages` is drawn instead */
	uint8_t alternate_stages; /* "alternateStages": a pick plays the alternate its held buttons select */
	uint8_t ranked;           /* a Ranked set (mode 0): the rules above */
	/* A room's game (GameplayOnlineBackend.cpp:91-142): our in-game port + 1 (the room slot, 1 or
	 * 2: the session pairs a port with its neighbour), 0: the host P1, the joiner P2; and the ports
	 * (bits) that pick its first game's stage (the room's last loser). The room's host decides. */
	uint8_t room_slot;
	uint8_t initial_pickers;
	uint8_t rollback;     /* frames the match may run ahead of the peer's input (0-7; 0: never) */
	uint32_t patience_us; /* with rollback: how long a frame waits for it (what a drawn frame leaves free) */
} BoSessionConfig;

#define BO_REC_RING 256 /* frames of checksums and restore values kept (> BO_RECOVERY_WINDOW + 8) */
#define BO_DESYNC_LIMIT 3 /* Ranked.cpp DESYNC_LIMIT */
#define BO_QUALITY_ABORT_DEBT 30
#define BO_QUALITY_ABORT_TEXT "Match quality low, aborted."
#define BO_DESYNC_CANCEL_TEXT "Game cancelled"
/* PeerData::QualityCause */
enum { BO_CAUSE_LINK = 0, BO_CAUSE_SELF = 1, BO_CAUSE_PEER = 2 };
/* GameEnd */
enum { BO_END_GAME_SET = 0, BO_END_QUIT = 1, BO_END_RUNBACK = 2, BO_END_DESYNC = 3 };

/* GameResult of a 1v1 (ports 0 and 1): a game that ended with GAME SET or a pause-screen quit
 * (both read from the state both machines ended on), or a desync. */
typedef struct {
	uint8_t end;       /* BO_END_* */
	uint8_t quitter;   /* port of the player who quit (quit, runback), else 0xFF */
	uint8_t winner;    /* port, 0xFE a draw, 0xFF none (a quit that does not count, a desync) */
	uint8_t pickers;   /* ports (bits) that pick the next stage */
	uint8_t cancelled; /* a desync: the session's last allowed (the set is over) */
	uint8_t present[2], char_kind[2];
	int32_t stocks[2];
	uint32_t damage[2]; /* a float's bits */
	uint32_t game;     /* the session's game (1-based) */
	uint16_t stage, asl;
	uint32_t frames;   /* game frames the match ran */
} BoGameResult;

/* A frame's record (FrameRecord's part a desync restart reads): ports 0 and 1. */
typedef struct {
	int32_t frame; /* -1: none */
	uint32_t checksum, frames_left;
	uint32_t stocks[2], damage[2];
} BoFrameRec;

/* A RecoveryList: the checksums of frames from .. from + n - 1 (0: no record), of match `match`. */
typedef struct {
	uint8_t valid;
	uint32_t match, from, n;
	uint32_t crcs[BO_RECOVERY_WINDOW];
} BoRecovery;

#define BO_STAGES_MAX 256 /* Matchmaking.cpp:1411 */

/* The lobby as the game's CSS needs it (GetLobby, GS:10441-10516) */
typedef struct {
	uint32_t game;         /* NextGame: the game to lock in for (1-based) */
	uint8_t remote_ready;  /* the peer is locked in for it (remoteReady) */
	uint8_t pickers;       /* ports (bits) that pick its stage (StagePickers): both in Direct; in
				  Unranked the last game's loser, but PPOnline never picks there
				  (OME:1019-1037, stagePicker() is Direct's and Teams' only) */
	uint8_t last_winner;   /* the last game's winner's port, 0xFE a draw, 0xFF none yet */
	const BoMatchSetup *setup; /* the setup of `game` once decided (host) or received (joiner), else 0 */
	const uint16_t *stages; /* AllowedStages: mm's list, else P+'s (anyone picks: START's random) */
	uint32_t num_stages;
	BoSssCursor sss_cursors[4]; /* other players' stage-select cursors by in-game port (none in a match) */
} BoLobby;

/* A window of BO_PACE_WINDOW frames: the middle one of how late the inputs came, how many came after
 * patience_us, and how many would have with a frame less of input delay. */
#define BO_PACE_WINDOW 16
#define BO_PACE_RING 32
typedef struct {
	int32_t window; /* -1: none yet */
	int32_t late_us;
	uint8_t missed, tight, delay;
} BoPace;

#define BO_LINK_SAMPLES 8 /* GameplaySession.h PING_CHECK_SAMPLES */
typedef struct {
	/* the pong filter (PeerData::PongFilter) and smoothed round trip, in us (-1 unknown) */
	uint64_t last_at;
	uint8_t has_last, pending_burst;
	int32_t pending;
	int32_t rtt_us;
	/* the first BO_LINK_SAMPLES round trips the filter passed (GS:4535-4537), for Ranked's ping check */
	int32_t first[BO_LINK_SAMPLES], last[BO_LINK_SAMPLES];
	uint32_t samples;
} BoRtt;

typedef struct {
	uint32_t ip;
	uint16_t port;
	uint8_t has_ip;    /* control messages count only from this address (any port until confirmed) */
	uint8_t confirmed; /* ip:port is the peer's: everything else from it counts too */
	uint8_t seen, left, kept_by_datagrams;
	uint64_t last_heard, last_packet; /* last whole control message, last datagram of any kind */
	uint8_t have_packet;
	char left_reason[200];
	uint8_t small_pieces, gekko_bundles;
	uint8_t wii; /* the peer is a Peak+ Wii ("pw"), so no lead is asked of it: 1 it waits for inputs, 2 it
	                rolls back */
	char name[BO_NAME_MAX + 1];
	uint8_t at_s, applied, at_start, go;
	uint32_t match_index;
	uint16_t hold;
	uint8_t hold_valid, hold_after, cd_ok;
	uint8_t has_init;
	uint32_t init_match;
	uint8_t init_block[BO_INIT_BLOCK_SIZE];
	uint64_t setup_hash;
	uint32_t setup_key_len; /* its key's length (the key itself is not kept) */
	uint32_t session_seed;
	uint32_t match_ports;
	uint8_t sync_valid, task_order_valid, holds_valid;
	BoSync sync;
	uint16_t holds[4];
	uint32_t holds_until, cd_ahead;
	BoRtt rtt;
	BoTaskOrder task_order;
	BoLock lock;            /* its lock-in (LockFromJson) */
	uint8_t behind;         /* its state's "behind" (BO_ABSENT: never said, counts as behind) */
	uint32_t x_len, x_seq;  /* its extra ("x") as last heard, and how often it changed */
	char x[BO_EXTRA_MAX + 1];
	BoRecovery recovery;    /* its "dsr" */
	BoSssCursor sss_cursor; /* its "sc" as last heard */
	uint64_t sss_cursor_at;
} BoPeer;

typedef struct {
	BoSessionConfig cfg;
	BoSessionEnv env;
	int phase;
	char error[200];
	uint8_t disconnected, leave_sent, peer_left;
	char peer_left_reason[200];
	uint8_t local_slot;
	BoPeer peer;
	uint8_t have_seed;
	uint32_t session_seed, match_index;
	uint8_t did_frame0, await_scene_exit;
	/* the lobby: our lock-in, the setup of the next game (or the last one), the last game's result,
	 * the random stages not played yet (bit i: the allowed list's stage i) and the last one played */
	BoLock lock;
	BoSssCursor local_sss_cursor;
	BoMatchSetup setup;
	uint8_t last_winner, last_pickers;
	uint16_t last_stage;
	uint32_t pool[BO_STAGES_MAX / 32];
	uint64_t connecting_since, last_state, last_ping, silence_us, polled_at, answer_from;
	uint8_t ticked, pinged;
	uint8_t waiting_init;
	uint64_t init_wait_since;
	/* our barrier steps and values */
	uint8_t at_s, applied, at_start, go;
	uint64_t setup_hash;
	uint32_t setup_key_len;
	uint8_t setup_key[BO_SETUP_KEY_MAX + 5];
	uint8_t has_init;
	uint32_t init_match;
	uint8_t init_block[BO_INIT_BLOCK_SIZE];
	uint32_t match_ports;
	uint8_t sync_valid;
	BoSync sync;
	BoTaskOrder task_order; /* the host's own, sent at the barrier */
	uint16_t hold;
	uint8_t holds_valid;
	uint16_t holds[4];
	uint32_t holds_until;
	uint8_t barrier_host_left; /* HostSlot() at the barrier's entry: the peer (0) or us (1) */
	uint64_t barrier_since;
	uint8_t has_countdown_at, has_start_at;
	uint64_t countdown_at, start_at;
	/* the countdown's pads (CountdownSlots), every port */
	uint8_t pads_valid;
	uint8_t pads[4 * BO_PAD_SIZE];
	/* GekkoNet, from the countdown on (CreateGekko .. DestroyGekko): its handshake, then the match */
	uint8_t gekko;
	BoLockstep run;
	/* the running match */
	uint8_t local_input[BO_PAD_SIZE]; /* our player's input sampled for this pass (the caller's) */
	uint8_t local_valid;
	int32_t crc_done;      /* the newest frame whose checksum went to GekkoNet (-1: none) */
	int32_t game_set_frame, sd_tie_frame, sd_clear_frame; /* GS:9702-9779 (-1: none) */
	int32_t timeout_decided_frame;
	uint8_t sd_stage, game_set_quit, desync_told;
	uint8_t music;         /* a song is being prepared: no guesses */
	uint8_t desync_end;    /* the running match ends at the next loop top: the states differ (ours or the peer's "desync") */
	uint8_t desynced;      /* the last match ended on a desync, until its scene is left (Lobby desynced, GS:469) */
	uint8_t after_end;     /* the match ended at game set: our controller plays our port (PadsKeepLocalAfterEnd) */
	uint8_t still[4 * BO_PAD_SIZE];
	uint8_t waiting;
	uint64_t wait_since;
	/* Rollback. kept: the frame whose start is saved (at or before run.sure while a guess is open); guess:
	 * the pad the peer's port got in each guessed frame. */
	uint8_t armed;         /* from the barrier on: this side can roll back in this match */
	uint8_t rollback_failed; /* !go_back() ended the last game: a desync restart plays without rollback */
	uint8_t rerun;         /* this pass runs a frame again: nothing of it is shown */
	uint8_t loose;         /* past the game set, without the peer's input: nothing is checked any more */
	int32_t kept, final_n; /* final_n: frames whose checksum went to GekkoNet */
	int32_t kept_game_set, kept_sd_tie, kept_sd_clear;
	uint8_t kept_sd_stage, kept_quit;
	uint8_t guess[BO_LS_REWIND][BO_PAD_SIZE];
	uint32_t guessed, rollbacks, reruns, deepest, redo_differ;
	uint8_t pass_reran;    /* frames were run again in this pass */
	uint8_t paced;         /* with another Wii that rolls back: both keep the pace (pace_act) */
	uint8_t catch_up;      /* the frames that may still run at once, undrawn, to make up for lost time */
	/* The pace of two Wiis that roll back (bo_session.c): when the next new frame is due, and how late the
	 * peer's inputs come after the frame that needs them was due. */
	uint64_t due;
	uint32_t top_us[BO_PACE_RING], seen_us[BO_PACE_RING]; /* by frame: when it was due, when its input came */
	int32_t late_us[BO_PACE_RING];
	BoPace pace, peer_pace;     /* the last window, ours and the peer's */
	int32_t pace_done;          /* the last window acted on */
	uint32_t pace_in;           /* pace packets of the peer's in this match */
	int32_t pace_scatter;       /* how well our window's middle is known */
	int32_t hold_frame, delay_frame; /* the last frame held back; the frame the delay last changed at */
	int32_t stall_window, usual_us; /* against a PC: the window that tells whether it came out of our stall early (0: none); the middle lateness before */
	uint32_t hold_left, hold_step, held_us;
	uint32_t slower_us;     /* a frame of ours takes so much longer, as the other side cannot keep up (follow) */
	int32_t follow_window, follow_us, refresh_calm;
	uint8_t followed;
	uint8_t short_windows, loose_windows, loose_need; /* in a row, for more and for less input delay (a PC: lead) */
	int32_t wait_least; /* against a PC: the lead that the match began with, or our input delay when we roll back */
	int32_t counter_base;  /* game frame counter - GekkoNet frame at the start (119) */
	/* counters for the caller's log */
	uint32_t run_frames, run_waits, wait_ms_max, wait_ms_total, frames_unchecked, counter_moved;
	/* what a player sees: a loop pass (loop top to loop top) longer than 1.5 frames showed a frame
	 * twice or more (frames_lost counts the extra frames); waits by length (up to 2 ms, 8 ms, one
	 * frame, two frames, longer); frames of the peer's input in hand beyond the one a frame needed
	 * when it ran (0, 1, 2 or more) */
	uint64_t pass_at;
	int32_t pass_frame;
	uint32_t frames_lost, long_passes, pass_max_ms;
	/* our state's "behind" (UpdatePeerFollow GS:7425-7443): every TIME_SYNC_INTERVAL frames after
	 * HARD_SYNC_UNTIL, more than half of the interval's loop passes ran over one frame + LATE_MS
	 * without a wait for the peer of over 2 ms in them (upstream: late frames without a rollback
	 * before them, this machine's own speed). A Brawl Online peer follows our speed only while we
	 * say so (PeerBehind); a constant false told it never to. */
	uint32_t pass_wait_us, pass_hold_us, own_late, behind_prev_late;
#ifdef PPS3_TESTLINK
	int32_t slow_frame, slow_here, slow_behind; /* the late spot under way: its first frame, the peer's inputs at hand, frames behind */
	uint32_t slow_us, slow_given;
#endif
	uint32_t given_up;      /* frames of lost time not made up for (rollback against a PC) */
	int32_t behind_prev_frame;
	uint8_t behind;
	uint32_t wait_hist[5], spare_hist[3];
	uint32_t timer_last;    /* the match timer at the last loop top (bo_remaining_frames; 0: none) */
	uint32_t timer_raised;  /* times it went up (P+'s overtime, below) */
	uint64_t ms_base_us;
	uint32_t ms, ms_rem;
	/* our state message: the text's hash tells a changed one (SendState) */
	uint32_t control_id, state_id, state_first;
	int state_repeats;
	uint8_t state_sent_once;
	uint32_t state_len;
	uint64_t state_hash, state_sent_at;
	char text[BO_CONTROL_MAX + 1];
	uint8_t dgram[BO_DATAGRAM_MAX];
	uint8_t genc[BO_GEKKO_MAX_RAW_INPUTS + 64]; /* one GekkoNet message, encoded */
	BoControlIn in;
	BoReasm reasm;
	BoReasmSlot reasm_slots[2]; /* keyed by address and message id: two messages in progress */
	char end_reason[64];
	/* counters for the caller's log */
	uint32_t relinked, task_counter, sync_flags;
	int relink_result;
	/* Ranked (see the top) */
	uint32_t extra_len;
	char extra[BO_EXTRA_MAX + 1];
	BoFrameRec rec[BO_REC_RING];   /* by frame % BO_REC_RING */
	uint8_t recovery_pending;      /* the next game plays the desynced one again */
	BoRecovery recovery;           /* our checksums, sent as "dsr" while pending */
	BoMatchSetup recovery_setup;   /* the desynced game's setup */
	uint32_t session_desyncs;
	uint8_t desync_cancelled;      /* the last match's desync was the session's last allowed */
	uint8_t quality_ignore_ping, quality_aborted, quality_cause, past_early, poor_start, early_bad;
	int32_t q_frame;               /* the quality interval's first frame (-1: not started) */
	uint64_t q_at;
	uint32_t q_ping_sum, q_pings, q_own_late;
	int32_t q_debt, q_cause_debt[3];
	BoGameResult result;
	uint32_t result_seq;
	uint32_t test_bad_crc;         /* tests: 1 + a frame whose checksum is sent wrong once (0: none) */
} BoSession;

/* 0, or -1 for a config that cannot work (a joiner without the host's address, magic 0). */
int bo_session_init(BoSession *s, const BoSessionConfig *cfg, const BoSessionEnv *env, uint64_t now);
void bo_session_recv(BoSession *s, uint32_t ip, uint16_t port, const uint8_t *data, uint32_t len,
		     uint64_t now);
void bo_session_poll(BoSession *s, uint64_t now);
int bo_session_loop_top(BoSession *s, uint64_t now);
int bo_session_stage_create(BoSession *s, uint64_t now);
/* From the hook at the stage file's load (before P+ picks a random substage): the agreed one. */
void bo_session_stage_file_load(BoSession *s);
void bo_session_end_match(BoSession *s, const char *reason);
/* Stop (GS:10563-10589): leave the session (CLEANUP_CONNECTION): a leave to the peer (with the
 * error of a session that gave up), the session ENDED. */
void bo_session_stop(BoSession *s);
/* Gives up on the session (Error): the peer is told, the game sees a disconnect. */
void bo_session_give_up(BoSession *s, const char *why);
/* The input delay a negative input_delay picks for a round trip (us; negative: none measured yet). */
int bo_auto_delay(int32_t rtt_us);
/* The same between two Wiis that both roll back. */
int bo_rollback_delay(int32_t rtt_us);
/* The automatic delay with a lead (the default): see bo_session.c. */
#define BO_LEAD_MAX 6
void bo_auto_lead(int32_t rtt_us, int *delay, int *lead);
/* ... against a Dolphin when we roll back too: no lead. */
int bo_share_delay(int32_t rtt_us);

/* SetLocalLock (GS:10283-10306): our lock-in (sent in every state message; its port values cut as
 * the peer cuts them), then the host's decision if both are locked in. `game` is the lobby's next
 * game; a ready lock-in needs a character the game can produce; stage is BO_NO_STAGE, or
 * BO_STAGE_PENDING for a picker before its stage select, or the pick with its asl buttons; asl_high
 * when this game plays the buttons above the asl byte. */
void bo_session_set_lock(BoSession *s, const BoLock *lock);
void bo_session_lobby(const BoSession *s, BoLobby *out);
/* SetLocalSssCursor (GS:10844): our stage-select cursor, sent as "sc" outside a match only. */
void bo_session_set_sss_cursor(BoSession *s, const BoSssCursor *cursor);

/* Our player's input for this pass (the latest pad of our controller): call before each loop top
 * of a running match. */
void bo_session_set_local_input(BoSession *s, const uint8_t pad[BO_PAD_SIZE]);

/* DrivesLoop (GS:13970): the countdown, start barrier and running match pace one logic step per pass. */
int bo_session_drives_loop(const BoSession *s);
/* The pads every port reads this pass (4 x 0x40 bytes), or 0 when the game's own pads apply. */
const uint8_t *bo_session_pads(const BoSession *s);
int bo_session_is_host(const BoSession *s);

/* Ranked: our GameSetup extra (rs->extra, picojson's text of an object, at most BO_EXTRA_MAX
 * bytes; "{}" or len 0: none), sent in our state as "x" (SetLocalExtra). Call when rs->extra_seq
 * changes. */
void bo_session_set_extra(BoSession *s, const char *json, uint32_t len);
/* SetQualityIgnorePing: both players chose to play at a high round trip (RsView.play_at_ping). */
void bo_session_quality_ignore_ping(BoSession *s, int ignore);
/* Lobby.early: the set's first seconds, or its first match poor from its start. */
int bo_session_early(const BoSession *s);
/* GetLinkRoundTrip (GS:10337-10356): the median of the peer's first BO_LINK_SAMPLES round trips, us
 * (the mean of the middle two for an even count, rounded down), -1 with none or a peer that left;
 * *samples how many it has measured (0 then). */
int32_t bo_session_link_us(const BoSession *s, uint32_t *samples);

/* PeerData's match quality, without floats. An interval of `frames` frames (at most 5000) that took
 * `wall_us` and sampled `pings` round trips summing to `ping_sum` ms (pings 0: none counted):
 * QualityDebt(ratio, avg ping, lenient) and IntervalCause(..., own_behind, peer_behind), for ratio
 * = wall_us / (frames * 16683.33 us), the same answer as upstream's doubles for every such input. */
int bo_quality_debt(uint32_t wall_us, uint32_t frames, uint32_t ping_sum, uint32_t pings, int lenient);
int bo_interval_cause(uint32_t wall_us, uint32_t frames, uint32_t ping_sum, uint32_t pings, int lenient,
		      int own_behind, int peer_behind);
/* RunCause over the debt each cause added since the debt was last 0 (BO_CAUSE_* order). */
int bo_run_cause(const int32_t debt[3]);
/* RestoreOf: the restore values of frame record `rec` for the players of `st`. */
void bo_restore_of(const BoFrameRec *rec, const BoMatchSetup *st, BoRestore *r);

#endif
