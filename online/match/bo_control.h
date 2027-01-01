/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_control.h: Brawl Online's JSON control messages (the text of a 'C' datagram, or of 'F' pieces
 * put back together: bo_frame.h), for a 1v1 played from a Wii. Upstream: core/src/Rollback/
 * GameplaySession.cpp SendState / HandleControl, SendLeave, SendDesync, SendCountdownInput /
 * HandleCountdownInput, and their JSON helpers (LockJson, SetupJson, SyncBlockJson, ...).
 *
 * The messages, by "t":
 *   "st"     each player's state, every 50 ms on the menus, on change (and every 500 ms) in a
 *            match: who it is, its lock-in, the barrier steps (at_s, applied, at_start, go), the
 *            setup hash; the host adds the seed, the match setup, the init block, and at the
 *            first barrier the sync block, the scheduler's task order and the countdown buttons.
 *   "leave"  the player left (why, and "abort":"quality" when the match was aborted for quality)
 *   "desync" the game states differ from frame f of match m
 *   "cd"     live countdown buttons (only between players whose state says "cdl")
 *
 * The writers produce exactly what Dolphin's picojson writes for the same values (keys in
 * std::map order, whole numbers as digits, picojson's string escapes), so the bytes can be
 * compared with theirs. The reader takes picojson's output (numbers are digits: picojson prints a
 * whole number with "%.f") and checks every value as HandleControl does, once, here.
 *
 * Ranked's, each written only when set, as upstream writes them:
 *   "x"   in "st": the player's GameSetup extra (ranked_setup.h), an object of at most 1,024 bytes
 *   "dsr" in "st": after a desync where the game starts again, the checksums of the last confirmed
 *         frames (RecoveryList), for the host to find the last frame both agree on
 *   "rs"  in the host's setup: the restored values of a desynced game played again (Restore)
 *
 * Not carried (the Wii does not send them, and ignores them from a peer): "px" (P+'s special-mode
 * picks: stamina HP and the All-Star roster, which PPOnline fills only on a room's CSS, OME:830-837;
 * a lock-in's is ignored, a setup with it refused), "slow", "sel" (sent
 * as {}), the desync's "p". Upstream writes "px", "rs", "x" and "dsr" only when they are set, so for
 * every Direct and Unranked lock-in, setup and state our writers give upstream's bytes.
 */
#ifndef BO_CONTROL_H
#define BO_CONTROL_H

#include <stdint.h>

#define BO_NO_STAGE 0xFFFF
#define BO_STAGE_PENDING 0xFFFE
#define BO_NO_TEAM 0xFF
#define BO_PORT_VALUES_SIZE 0x3C
#define BO_INIT_BLOCK_SIZE 0x20
#define BO_GAME_FRAME_SIZE 0x18
#define BO_NAME_MAX 64
#define BO_LEAVE_REASON_MAX 160
#define BO_TASK_NAME_MAX 64
#define BO_HOLD_BUTTONS 0x0F7F
/* Live countdown frames: from cd_from (at least 2) to the start frame (120). */
#define BO_CD_MAX 120
/* Stage-select cursor (GameplaySession.h SssCursor, PPOM v10): page 0..7, x/y in [-4096, 4096]. */
#define BO_SSS_PAGES 8
#define BO_SSS_CURSOR_RANGE 4096

typedef struct {
	uint8_t on;
	uint8_t page;
	uint8_t turns;
	int16_t x, y;
} BoSssCursor;

typedef struct {
	uint8_t ready;
	uint8_t css, kind, costume;
	uint16_t stage; /* BO_NO_STAGE, BO_STAGE_PENDING or a stage kind */
	uint16_t asl;   /* AslWord: the low byte, and above it the buttons "aslh" carries */
	uint8_t asl_high; /* this machine plays the buttons above the byte ("aslh" sent) */
	uint32_t game;
	uint8_t pv[BO_PORT_VALUES_SIZE];
	uint8_t team;
} BoLock;

typedef struct {
	uint8_t present, kind, costume, team;
	uint8_t pv[BO_PORT_VALUES_SIZE];
} BoSetupPlayer;

/* GameplaySession.h Restore: a desynced game started again (SetDesyncRecovery) with each port's
 * stocks and damage and the timer of the agreed frame. Values in Restore's ranges (RestoreFromJson
 * refuses others): stocks 0-99, damage a float's bits in 0-999 (-0 too), frames_left at most
 * BO_RESTORE_FRAMES_MAX. checksum 0 with valid: the restarted game's own start values again. */
#define BO_RESTORE_STOCKS_MAX 99
#define BO_RESTORE_DAMAGE_MAX 0x4479C000u /* 999.0f */
#define BO_RESTORE_FRAMES_MAX (99u * 60 * 60)
typedef struct {
	uint8_t valid;
	uint8_t stocks[4];
	uint32_t frame;    /* the agreed session (GekkoNet) frame, at most 0x7FFFFFFF */
	uint32_t checksum;
	uint32_t damage[4];
	uint32_t frames_left; /* 0: the match has no time limit */
} BoRestore;

typedef struct {
	uint32_t game; /* 0: none */
	uint16_t stage, asl;
	uint8_t teams, team_colors, num_players;
	BoSetupPlayer players[4];
	BoRestore restore;
} BoMatchSetup;

#define BO_EXTRA_MAX 1024      /* "x": a peer's larger one is ignored (GS:3977) */
#define BO_RECOVERY_WINDOW 240 /* "dsr": GS RECOVERY_WINDOW checksums at most */

typedef struct {
	uint8_t game_frame[BO_GAME_FRAME_SIZE];
	uint32_t app, rng[3], serial, start_pos[4];
	uint8_t has_start_pos;
} BoSync;

/* Our "st" message. Fields marked (opt) go only when set, as SendState sends them. */
typedef struct {
	uint8_t host;
	uint8_t slot;
	const char *name;
	const char *game_id;  /* SConfig's game id, "RSBE01" for Brawl NTSC-U */
	uint32_t match;       /* games played so far in the session */
	uint8_t at_s, applied, at_start, go;
	uint64_t setup_hash;
	BoLock lock;
	uint8_t winner;
	uint8_t behind;
	uint8_t suggestions;  /* "sg": takes 'S' datagrams (the Wii does not) */
	uint8_t wii;          /* "pw": a Peak+ Wii: 1 waits for inputs, 2 rolls back too (Brawl Online
				 ignores the key; another Peak+ Wii picks its delay by it) */
	uint8_t no_sp;        /* 1: leave "sp" out, so peers send 1200-byte pieces, not 548 (a Wii
				 receives 548-byte pieces with loss: S3 step 4); 0: "sp":1 as upstream */
	/* (opt, with at_s) the buttons held at the barrier; cdl: takes "cd" messages */
	uint16_t hold;
	uint8_t cdl;
	/* (opt) at the first barrier: the setup key and what else the hash covers */
	const uint8_t *setup_key;
	uint32_t setup_key_len, setup_start;
	uint8_t setup_cv;
	/* (opt) host only */
	uint8_t have_seed;
	uint32_t seed;
	const BoMatchSetup *match_setup;  /* when set and its game is not 0 */
	const uint8_t *init_block;        /* BO_INIT_BLOCK_SIZE bytes */
	uint32_t init_match;
	/* (opt) host at the first barrier, until every joiner applied them */
	const BoSync *sync;
	uint32_t ports;                   /* the match's ports, a bit each */
	uint32_t task_lists;
	const uint16_t *task_counts;      /* names in each list */
	const char *const *task_names;    /* all names, list after list */
	const char *task_packed;          /* or (task_names 0) the same names, each NUL-terminated,
					     one after another (BoTaskOrder.names) */
	uint8_t holds_valid;
	uint16_t holds[4];
	uint32_t holds_until, cd_ahead;   /* (opt) when not 0 */
	/* (opt) Ranked: our extra ("x", extra_len 0: none), already picojson's text of an object; after
	 * a desync where the game starts again (dsr 1), our checksums of frames dsr_from.. ("dsr") */
	const char *extra;
	uint32_t extra_len;
	uint8_t dsr;
	uint32_t dsr_match, dsr_from, dsr_n;
	const uint32_t *dsr_crcs;
	/* (opt) outside a match: our stage-select cursor ("sc": [page, x, y, turns]) */
	BoSssCursor sss_cursor;
} BoState;

/* A replay's SETP (Gprb BeginReplay): the match's start as a replay plays it again, in the text
 * Brawl Online writes (picojson's, keys in order; no "cd": this side never takes live countdown
 * input). */
typedef struct {
	uint32_t sim, start_frame, match_index, seed, ports, local_slot, host_slot;
	const uint8_t *init;              /* the host's init block, BO_INIT_BLOCK_SIZE bytes */
	const uint8_t *setup_key;
	uint32_t setup_key_len;
	uint64_t setup_hash;
	const BoSync *sync;               /* the host's */
	uint32_t task_lists;              /* the host's task order */
	const uint16_t *task_counts;
	const char *task_packed;
	uint8_t sync_task_order, gone, holds_valid;
	const uint16_t *holds;            /* 4 */
	const BoMatchSetup *match_setup;  /* when set and its game is not 0 */
	const uint8_t *session;           /* PPOnline's SESSION as the game built the match from it */
	uint32_t session_len;
} BoSetp;

/* Each writer returns the text's length (no NUL counted; one is written), 0 if cap is too small. */
uint32_t bo_write_setp(const BoSetp *in, char *out, uint32_t cap);
uint32_t bo_write_state(const BoState *st, char *out, uint32_t cap);
uint32_t bo_write_leave(uint8_t slot, const char *why, int quality_abort, char *out, uint32_t cap);
/* SendDesync's first message ({"t":"desync","v":1,"m":..,"f":..}, its own key order). */
uint32_t bo_write_desync(uint32_t match, uint32_t frame, char *out, uint32_t cap);
/* "cd": our buttons from cd_from on (own[0 .. n_own)), and as host the agreed rows. */
uint32_t bo_write_cd(uint32_t match, uint32_t cd_from, const uint16_t *own, uint32_t n_own,
		     const uint16_t (*agreed)[4], uint32_t n_agreed, int host, char *out, uint32_t cap);

enum { BO_CT_OTHER, BO_CT_ST, BO_CT_LEAVE, BO_CT_DESYNC, BO_CT_CD };
#define BO_ABSENT 0xFF

/* What a message had (BoControlIn.has). */
#define BO_HAS_SLOT (1u << 1)
#define BO_HAS_NAME (1u << 2)
#define BO_HAS_MATCH (1u << 3)
#define BO_HAS_SEED (1u << 4)
#define BO_HAS_SETUP (1u << 6)
#define BO_HAS_SETUP_KEY (1u << 7)
#define BO_HAS_HOLD (1u << 8)
#define BO_HAS_INIT (1u << 9)
#define BO_HAS_LOCK (1u << 10)
#define BO_HAS_MATCH_SETUP (1u << 11)
#define BO_HAS_WINNER (1u << 12)
#define BO_HAS_PORTS (1u << 13)
#define BO_HAS_SYNC (1u << 14)
#define BO_HAS_TASKS (1u << 15)
#define BO_HAS_HOLDS (1u << 16)
#define BO_HAS_CD_OWN (1u << 18)
#define BO_HAS_CD_AGREED (1u << 19)
#define BO_HAS_DESYNC_F (1u << 20)
#define BO_HAS_X (1u << 21)
#define BO_HAS_DSR (1u << 22)
#define BO_HAS_SC (1u << 23)

typedef struct {
	int type;
	uint32_t has;
	/* st; a flag or step that was absent (or not a bool / number) is BO_ABSENT */
	uint8_t host, slot;
	char name[BO_NAME_MAX + 1]; /* cut to BO_NAME_MAX bytes as TruncateName does */
	uint8_t gb, sp, sg, pw;
	uint32_t match, seed;
	uint8_t at_s, applied, at_start, go, behind;
	uint64_t setup_hash;
	const char *setup_key_hex; /* into the text; bo_hex() it */
	uint32_t setup_key_len;    /* bytes */
	uint32_t setup_start;      /* 0xFFFFFFFF: absent */
	uint32_t setup_cv;         /* 0xFFFFFFFF: absent */
	uint16_t hold;
	uint8_t hold_after, cd_ok; /* read with "hold" */
	uint8_t init_block[BO_INIT_BLOCK_SIZE];
	uint32_t init_match;
	BoLock lock;
	BoMatchSetup match_setup;
	uint8_t winner;
	uint32_t ports;
	BoSync sync;
	const char *tasks;         /* the "tasks" array's text, for bo_tasks_next */
	uint32_t tasks_len, task_lists;
	uint16_t holds[4];
	uint32_t holds_until, cd_ahead;
	const char *x;             /* "x": an object of at most BO_EXTRA_MAX bytes, into the text */
	uint32_t x_len;
	uint32_t dsr_m, dsr_from, dsr_n; /* "dsr": its match, first frame and checksums (dsr_n <= */
	const char *dsr_hex;       /* BO_RECOVERY_WINDOW, 8 hex digits each, into the text) */
	BoSssCursor sss_cursor;    /* "sc": stage-select cursor */
	/* leave */
	char why[BO_LEAVE_REASON_MAX + 1];
	uint8_t quality_abort;
	/* desync (match, frame) and cd (match, cd_from) */
	uint32_t m, f;
	uint16_t cd_own[BO_CD_MAX];
	uint32_t n_cd_own;
	uint16_t cd_agreed[BO_CD_MAX][4];
	uint32_t n_cd_agreed;
} BoControlIn;

/* Reads one control message (at most 16 KiB, else refused). 0 when it is a JSON object (`in`
 * filled with what it carries, malformed fields left out), -1 otherwise. What depends on the
 * session (the seed and match setup count only from the host; hold and holds only at our barrier
 * of the same match; a "cd" only for our match and cd_from, with at most our countdown's frames)
 * is the caller's to check. Character and stage kinds are checked against P+ v3.2's lists
 * (PeerData::ValidCharKind / ValidStageKind without a build list). */
int bo_read_control(const char *text, uint32_t len, BoControlIn *in);

/* Walks the "tasks" lists: call with *pos = 0; each call gives the next name (NUL-terminated,
 * "?" for one that is not a string or longer than BO_TASK_NAME_MAX, as TaskListsFromJson does)
 * and its list index. 0 per name, 1 at the end. */
int bo_tasks_next(const BoControlIn *in, uint32_t *pos, uint32_t *list, char name[BO_TASK_NAME_MAX + 1]);

/* PeerData::ValidCharKind / ValidStageKind without a build list (P+ v3.2's): what the reader checks
 * a peer's kinds against, for the glue's own lock-in and mm's stage list (Matchmaking.cpp:1402-1413). */
int bo_valid_char_kind(uint32_t kind);
int bo_valid_stage_kind(uint32_t kind);

/* PeerData::SanitizePortValues: what a peer's port values are cut to on receipt (and our own, as
 * SetLocalLock does, so both machines hold the same bytes). */
void bo_sanitize_port_values(uint8_t pv[BO_PORT_VALUES_SIZE]);

/* n bytes of hex (2n digits) into out: 0, or -1 for a non-hex digit. */
int bo_hex(const char *hex, uint32_t n, uint8_t *out);

#endif
