/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_session.h: one player's side of a Brawl Online 1v1 Direct session, from "both peers in the
 * session" through the match start to frame 120 (docs/S3_DESIGN.md sections 1-3, step 2 of 7.1).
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
 * off), rooms, Ranked, 2v2, 3-4 players, desync recovery (a desync ends the game, as upstream's
 * does, and the next game starts fresh), Ranked's quit that loses the game, IPv6.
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

typedef struct {
	BoSendFn send;
	BoIoWaitFn io_wait;
	BoLogFn log;          /* may be 0 */
	void *ctx;
	BoMem mem;            /* guest memory (bo_start.h); mem.r.session 0 without PPOnline */
	uint32_t *scratch;    /* for the task walks: BO_START_SCRATCH_WII words on the Wii */
	uint32_t scratch_words;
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
			         timeout's; Brawl Online's default is 2 */
	uint8_t local_pad;    /* the controller (0-3 GameCube, 4-7 Wii Remote) whose buttons are the hold */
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
} BoSessionConfig;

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
} BoLobby;

typedef struct {
	/* the pong filter (PeerData::PongFilter) and smoothed round trip, in us (-1 unknown) */
	uint64_t last_at;
	uint8_t has_last, pending_burst;
	int32_t pending;
	int32_t rtt_us;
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
	BoMatchSetup setup;
	uint8_t last_winner, last_pickers;
	uint16_t last_stage;
	uint32_t pool[BO_STAGES_MAX / 32];
	uint64_t connecting_since, last_state, last_ping, silence_us;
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
	uint8_t sd_stage, game_set_quit, desync_told;
	uint8_t desync_end;    /* the running match ends at the next loop top: the states differ (ours or the peer's "desync") */
	uint8_t desynced;      /* a game of this session ended on a desync (Lobby desynced, GS:469; never cleared) */
	uint8_t after_end;     /* the match ended at game set: our controller plays our port (PadsKeepLocalAfterEnd) */
	uint8_t still[4 * BO_PAD_SIZE];
	uint8_t waiting;
	uint64_t wait_since;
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
	uint32_t pass_wait_us, own_late, behind_prev_late;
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
	uint32_t relinked, ids_moved, sync_flags;
	int relink_result;
} BoSession;

/* 0, or -1 for a config that cannot work (a joiner without the host's address, magic 0). */
int bo_session_init(BoSession *s, const BoSessionConfig *cfg, const BoSessionEnv *env, uint64_t now);
void bo_session_recv(BoSession *s, uint32_t ip, uint16_t port, const uint8_t *data, uint32_t len,
		     uint64_t now);
void bo_session_poll(BoSession *s, uint64_t now);
int bo_session_loop_top(BoSession *s, uint64_t now);
int bo_session_stage_create(BoSession *s, uint64_t now);
void bo_session_end_match(BoSession *s, const char *reason);
/* Stop (GS:10563-10589): leave the session (CLEANUP_CONNECTION): a leave to the peer (with the
 * error of a session that gave up), the session ENDED. */
void bo_session_stop(BoSession *s);

/* SetLocalLock (GS:10283-10306): our lock-in (sent in every state message; its port values cut as
 * the peer cuts them), then the host's decision if both are locked in. `game` is the lobby's next
 * game; a ready lock-in needs a character the game can produce; stage is BO_NO_STAGE, or
 * BO_STAGE_PENDING for a picker before its stage select, or the pick with its asl buttons; asl_high
 * when this game plays the buttons above the asl byte. */
void bo_session_set_lock(BoSession *s, const BoLock *lock);
void bo_session_lobby(const BoSession *s, BoLobby *out);

/* Our player's input for this pass (the latest pad of our controller): call before each loop top
 * of a running match. */
void bo_session_set_local_input(BoSession *s, const uint8_t pad[BO_PAD_SIZE]);

/* DrivesLoop (GS:13970): the countdown, start barrier and running match pace one logic step per pass. */
int bo_session_drives_loop(const BoSession *s);
/* The pads every port reads this pass (4 x 0x40 bytes), or 0 when the game's own pads apply. */
const uint8_t *bo_session_pads(const BoSession *s);
int bo_session_is_host(const BoSession *s);

#endif
