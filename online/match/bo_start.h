/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_start.h: what Brawl Online does to the game's memory to start a match the same on two
 * machines (upstream core/src/Rollback/GameplaySession.cpp, written GS below, and
 * core/src/Rollback/GameplayRollback.cpp):
 *
 *   match start   the three RNG seeds from (session seed, match index) (MatchSeeds), the joiner's
 *                 copy of the host's init block (MergeInitBlock), the agreed substage
 *                 (PinSubstage), the screen byte (PinScreenSetting), the task id counter and the
 *                 move of live task ids out of its way (MoveTaskIdsOutOf)
 *   barrier       the host's sync block (ReadSyncBlock) and the joiner's copy of it
 *                 (WriteSyncBlock), the scheduler's task order (TaskOrderNames) and the joiner's
 *                 relink of its own lists into it (ApplyTaskOrder), the held buttons (SampleHold)
 *   countdown     every port's pad (CountdownSlots, without live countdown input)
 *   scenes        IsSceneMelee, IsNextSceneMelee, IsWaitingRoom, IsSimStart
 *
 * Everything goes through BoMem: on the Wii the guest's own addresses (MEM1, and MEM2 below IOS's
 * memory), on the PC a memory image. Memory is read and written byte by byte, big-endian as the
 * game stores it, so any host byte order works and no address needs to be aligned. Plain C99, no
 * allocation, no floating point, no 64-bit division.
 */
#ifndef BO_START_H
#define BO_START_H

#include <stdint.h>
#include "bo_control.h"
#include "bo_setup_hash.h"

/* A pointer to [addr, addr+size) when the whole range may be written, else 0. */
typedef uint8_t *(*BoGuestWPtr)(void *ctx, uint32_t addr, uint32_t size);

typedef struct {
	BoGuest r;     /* reads (and PPOnline's SESSION, for bo_setup_key) */
	BoGuestWPtr w; /* writes; the same ctx as r */
} BoMem;

/* ---- seeds (GS:1869-1877) */

/* std::seed_seq(v, v + s).generate(out, out + n), as the C++ standard defines it ([rand.util.seedseq]). */
void bo_seed_seq(const uint32_t *v, uint32_t s, uint32_t *out, uint32_t n);
/* MatchSeeds: seed_seq{seed, match, 0x50502b31}, 3 words, the first two & 0x7FFFFFFF. */
void bo_match_seeds(uint32_t session_seed, uint32_t match_index, uint32_t out[3]);
/* g_mtRand, g_mtRandOther, rand()'s state (GS:11780-11783). */
void bo_write_seeds(const BoMem *m, const uint32_t seeds[3]);
#define BO_SERIAL_COUNTER_START 0x10000u
#define BO_OBJECT_SERIAL_COUNTER 0x8059C668u

/* ---- init block (gmGlobalModeMelee +0x08, 0x20 bytes; GS:1503-1524, PeerData.cpp:306-331) */

#define BO_INIT_BLOCK_VARIANT 0x14
#define BO_MAX_STAGE_VARIANT 0x0F
/* InitBlock: 0, or -1 when there is no gmGlobalModeMelee (upstream's empty block). */
int bo_init_block(const BoMem *m, uint8_t out[BO_INIT_BLOCK_SIZE]);
/* Writes it back (the joiner's merged block): 0, or -1 when it cannot be written. */
int bo_write_init_block(const BoMem *m, const uint8_t in[BO_INIT_BLOCK_SIZE]);
/* MergeInitBlock for two whole blocks: `mine` with the host's stage variant (+0x14), or `mine`
 * unchanged and 1 returned (rejected) when the host's differs anywhere else or its variant is over
 * 0x0F. out may be mine. */
int bo_merge_init_block(const uint8_t mine[BO_INIT_BLOCK_SIZE], const uint8_t host[BO_INIT_BLOCK_SIZE],
			uint8_t out[BO_INIT_BLOCK_SIZE]);

/* ---- substage and screen (GS:11594-11671, 1176-1205) */

/* PinSubstage with the agreed pick from the match's first seed: where P+ picks the match stage's
 * substage at random, the agreed one, (seed0 >> 8) % range, when file_load (right before P+'s hook
 * at the stage file's load picks: it then takes this one); else the one it already picked, if any,
 * written to STEX-0x7E and the init block's variant. The caller calls it only where upstream's
 * AgreedSubstage has a seed (a Network session, Connected, the host or with the host's seed).
 * Returns the substage, or -1 where P+ does not pick at random (nothing written). *late is set when
 * P+ had picked another one before the agreed one was known. */
int bo_pin_substage(const BoMem *m, uint32_t seed0, int file_load, int *late);
/* The screen byte (gmGlobalRecord menu data +0x838): 0xC0 bits 16:9, 0 4:3; -1 without a record. */
int bo_screen_setting(const BoMem *m);
/* PinScreenSetting: the byte's 0xC0 bits set (16:9). The old byte, or -1 without a record. */
int bo_pin_screen(const BoMem *m);

/* ---- scenes (GameplayRollback.cpp:138-174, GS:8186-8192) */

int bo_waiting_room(const BoMem *m);
int bo_scene_melee(const BoMem *m);      /* the current scene is scMelee, not the waiting room */
int bo_next_scene_melee(const BoMem *m); /* a change to scMelee is pending, not the waiting room */
/* IsSimStart: frame counter (0x901812A4) == 1 and the persistent counter (+0x10) above it. *fc gets
 * the frame counter (0 when unreadable). */
int bo_is_sim_start(const BoMem *m, uint32_t *fc);
uint32_t bo_frame_counter(const BoMem *m);

/* ---- sync block (GS:176-187, 1775-1866) */

/* ReadSyncBlock into out (every field; has_start_pos when the stage exists). */
void bo_read_sync(const BoMem *m, BoSync *out);
/* What bo_write_sync did, for the log (bits). */
#define BO_SYNC_GF_DIFFERS 0x1        /* g_GameFrame +0/+8/+0x10 differ from the host's (kept ours) */
#define BO_SYNC_START_TAKEN 0x2       /* took the host's fighter start points */
#define BO_SYNC_START_KEPT 0x4        /* the host's start points are not ours shuffled: kept ours */
#define BO_SYNC_IDS_REFUSED 0x8       /* too many tasks for the scratch: the host's counter as it is */
/* WriteSyncBlock: g_GameFrame's counters (and the frame delta if finite), the app counter, RNGs,
 * the task id counter (TaskIdCounterFrom: the host's, or above every id of this match's tasks),
 * then the start points (only a permutation of ours). *counter gets the task id counter written.
 * Each write is skipped where the memory cannot be written, as Dolphin's CopyToEmu skips it. */
uint32_t bo_write_sync(const BoMem *m, const BoSync *b, uint32_t *scratch, uint32_t scratch_words,
		       uint32_t *counter);

/* ---- tasks (GS:1601-1773) */

/* gfTaskScheduler's lists: 17 category (+0x14), 40 group (+0x58), 14 priority (+0xF8). */
#define BO_TASK_LISTS 71
#define BO_TASK_WALK_MAX 4096       /* a walk stops after this many tasks */
#define BO_TASK_NAME_READ 48        /* a name without its NUL within this many bytes reads "?" */
#define BO_TASK_LISTS_MAX 128       /* PeerData::MAX_TASK_LISTS: what a host's message may carry */
#define BO_TASK_ORDER_TEXT 16384    /* BO_CONTROL_MAX: a message's names never take more */

/* A task order: per list the number of names, and all names NUL-terminated, list after list. */
typedef struct {
	uint32_t lists;
	uint16_t counts[BO_TASK_LISTS_MAX];
	uint32_t len;                  /* bytes of names[] in use */
	char names[BO_TASK_ORDER_TEXT];
} BoTaskOrder;

/* TaskOrderNames: the 71 lists' names in link order ("" for a task whose +0 is not a pointer,
 * "?" for a name not ended within 48 bytes). 0, or -1 when the names do not fit names[] (a
 * message that large could not be sent: PeerData::MAX_CONTROL_SIZE). */
int bo_task_order_names(const BoMem *m, BoTaskOrder *out);

/* Scratch for the walks below: BO_START_SCRATCH_MIN words at least; a relink also keeps its plan
 * (two words, then one per task, for each list it changes) and the id move its list of tasks there. */
#define BO_START_SCRATCH_MIN (2 * BO_TASK_WALK_MAX + BO_TASK_WALK_MAX / 4 + BO_TASK_WALK_MAX / 32 + 2)
#define BO_START_SCRATCH_WII 16384  /* 64 KB: what the Wii module gives it */
#define BO_RELINK_REFUSED (-2)

/* ApplyTaskOrder, planned then written: the lists relinked so their names are `want`'s order
 * (same-name tasks keep their order). Returns the number of lists changed, or -1 where upstream
 * returns -1: no scheduler, `want` has other than 71 lists, or a list's names differ from want's
 * (then, as upstream, the lists before it are relinked and the rest are not). BO_RELINK_REFUSED:
 * nothing written, because a word the plan writes cannot be written or the plan did not fit the
 * scratch (upstream would have written what it could). */
int bo_apply_task_order(const BoMem *m, const BoTaskOrder *want, uint32_t *scratch, uint32_t scratch_words);

/* MoveTaskIdsOutOf: every live task (the 17 category lists, then the suspended list at +0x130;
 * each walk up to 4096 tasks and up to a task seen before) whose id (+0x28) is in [counter,
 * 0x7FFF0000) gets the lowest id from 0x7FFF0000 up that no live task holds. Returns how many
 * moved, or BO_RELINK_REFUSED (nothing written) when a task's id cannot be written or the tasks
 * do not fit the scratch (one word each). */
int bo_move_task_ids(const BoMem *m, uint32_t counter, uint32_t *scratch, uint32_t scratch_words);

/* ---- pads (GS:8201-8229, 8665-8688; GameplayRollback.cpp:2224-2229) */

#define BO_PAD_SIZE 0x40
#define BO_PAD_STATUS 0x805BAD00u  /* gfPadSystem's pads: GameCube 0-3, Wii Remotes 4-7 */
#define BO_HOLD_TYPE_SHIFT 12
#define BO_HOLD_TYPE_MASK 0x3000
#define BO_HOLD_MASK (BO_HOLD_BUTTONS | BO_HOLD_TYPE_MASK)
#define BO_HOLDS_AFTER_UNTIL 140
#define BO_HOLDS_AFTER_MAX 180

int bo_is_wii_pad(const uint8_t pad[BO_PAD_SIZE]);
/* SampleHold of one pad's bytes: the digital buttons (& 0x0F7F, 0 with a pad error) and, for a
 * Wii controller, its type in bits 12-13. */
uint16_t bo_sample_hold(const uint8_t pad[BO_PAD_SIZE]);
/* CountdownSlots without live countdown input: ports outside `ports` (0: P1 and P2) unplugged,
 * the others their hold's buttons at +2/+3 and +6/+7 and (with holds) its type at +0x3F. */
void bo_countdown_slots(uint32_t ports, int holds_valid, const uint16_t holds[4],
			uint8_t out[4 * BO_PAD_SIZE]);

/* ---- the running match (S4): what each frame's pads, checksum and end read */

/* PeerData::SanitizePad (PeerData.cpp:387-405): a type word outside 0-3 becomes 0 (GameCube), an
 * error byte other than 00/FF/FE/FD becomes 0, a float at 0x18-0x2C that is not finite or over 1e6
 * in size becomes 0 (tested on its bits: no floating point). */
void bo_sanitize_pad(uint8_t pad[BO_PAD_SIZE]);
/* KeepPortType (GS:8271-8280): a port whose barrier hold says Wii controller keeps that type when
 * its input is not a Wii controller's (the zero input of the delay's first frames). */
void bo_keep_port_type(uint8_t pad[BO_PAD_SIZE], uint16_t hold);
/* HoldsAfterCountdown (GS:8252-8266) for one port: the hold's buttons ORed in at +2/+3 and +6/+7
 * while game frame < holds_until. */
void bo_holds_after_countdown(uint8_t pad[BO_PAD_SIZE], uint16_t hold, uint32_t game_frame,
			      uint32_t holds_until);

/* FrameChecksum (GS:1879-1898) with ReadFighterFields and FightersCrc (GameplayRollback.cpp): the
 * zlib CRC-32 of the game frame, the three RNG words and the CRC of the match's fighters' fields,
 * each value as 4 little-endian bytes (Dolphin hashes host-order words on a little-endian PC).
 * `parts`, when not 0, gets the game frame, the RNGs and the fighters' CRC. */
uint32_t bo_frame_checksum(const BoMem *m, uint32_t parts[5]);
/* The same checksum, and what FrameChecksum records beside it for a desync restart: per port (by
 * player number, ReadFighterFields) the damage (a float's bits) and the stocks. */
uint32_t bo_frame_record(const BoMem *m, uint32_t damage[4], uint32_t stocks[4]);

/* ReadGameResult's winner of a two-player match (GS:5347-5411) on the ports in `ports` (two bits):
 * the port, or 0xFE for a draw. At a stock time-out (when sd_stage == 0) under SESSION's ledge grab
 * limit (0x2E9), a player over the limit loses unless both are; then on the clock the game's own
 * place by score, then more stocks, then less damage. A NaN damage (never in a game) would not
 * compare as upstream's float does. `damage` and `stocks` (or 0) get every port's, as the result
 * reports them. */
uint8_t bo_game_winner(const BoMem *m, uint32_t ports, int sd_stage, uint32_t damage[4], uint32_t stocks[4]);

/* GameplayRollback.cpp:387-460, the state at a loop top (the end of the frame before): */
int bo_game_set(const BoMem *m);             /* IsGameSet: the rule operator's game set byte */
int bo_sudden_death_follows(const BoMem *m); /* SuddenDeathFollows: a tie that goes to sudden death */
/* RankedFirstAddr (GR:569-579): writes 1 to end a decided stock time-out without sudden death */
int bo_clear_sudden_death_tie(const BoMem *m);
int bo_scene_shows_game_set(const BoMem *m); /* SceneShowsGameSet: scMelee's state flag 0x80 */
int bo_quit_requested(const BoMem *m);       /* IsQuitRequested: the pause screen's quit */
/* StockTimeOut (GR:581-595): stock match with a time limit whose timer reached 0 */
int bo_stock_timeout(const BoMem *m);
/* RemainingFrames (GR:431-445): the match timer (stOperatorRuleMelee +0xE0) in frames; 0 with no
 * time limit (or no match), 1 once it ran out */
uint32_t bo_remaining_frames(const BoMem *m);

#endif
