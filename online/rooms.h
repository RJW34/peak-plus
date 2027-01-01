/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * rooms.h: Brawl Online's rooms on the online connection, as its Dolphin keeps them
 * (core/src/Online/Rooms.cpp; the messages are docs/rooms-protocol.md's). The room CSS's requests come
 * in through rooms_submit, the server's messages through rooms_handle (online.c's room handler), and
 * ppo_serve.c reads the room back to write SESSION and LOCAL and to play the room's games.
 */
#ifndef PPW_ROOMS_H
#define PPW_ROOMS_H

#include <stdint.h>
#include "mm.h"

#define ROOM_SLOTS 4
#define ROOM_TEXT_MAX 64

enum { ROOM_NONE = 0, ROOM_JOINING = 1, ROOM_IN = 2 };          /* ppom.h RoomPhase */
enum { RS_WAITING = 0, RS_STARTING = 1, RS_IN_GAME = 2, RS_SEARCHING = 3 }; /* SESSION roomStatus */
enum { RM_1V1 = 0, RM_FFA = 1, RM_TEAMS = 2 };                   /* SESSION roomMode */

/* The room CSS's ops (ppom.h RoomOp) */
enum {
	ROOM_OP_POLL = 0, ROOM_OP_CREATE = 1, ROOM_OP_JOIN = 2, ROOM_OP_LEAVE = 3, ROOM_OP_SLOT = 4,
	ROOM_OP_TEAMS = 5, ROOM_OP_PUBLIC = 6, ROOM_OP_TEAM = 7, ROOM_OP_SIT_OUT = 13
};

typedef struct {
	uint8_t open, host, taken;
	uint8_t ready, in_game, sitting_out, watching;
	uint8_t team;          /* 0-2, 0xFF none */
	uint8_t character;     /* 0xFF none */
	uint8_t costume, stocks;
	uint8_t wins;
	char name[48], code[16];
} RoomSlot;

typedef struct {
	char code[8];
	uint8_t is_public, friends, invite, teams, team_colors, random_teams, twos;
	uint8_t mode, status;
	uint8_t you, host;     /* slots 1-4 */
	uint8_t has_pickers, pickers;
	uint8_t set_on;        /* the room plays a set ("set" or the ruleset's bestOf) */
	uint8_t strikes;       /* the ruleset strikes its stages */
	uint8_t sit_out_known; /* the server sends sittingOut (it shows picks before the ready) */
	char status_text[96];
	/* what the room plays (its ruleset), shown on the room CSS and used by the loser's stage select */
	uint8_t has_ruleset, best_of, choice, custom; /* choice: PPOM RoomPlay's (0 loser picks .. 4 anyone picks) */
	char rs_code[8];       /* up to 6 letters */
	char rs_name[32];      /* UTF-8, at most 31 bytes */
	uint8_t stages[64];    /* PPOM RoomStages: starters, then counterpicks, a bit per stage id */
	uint8_t bans, dsr, alternate_stages, strike_count;
	uint8_t strike_turns[16];   /* RoomMessages::MAX_STRIKE_TURNS */
	MmRules rules;         /* the room's match rules (present 0: none, or ones the Wii does not play) */
	RoomSlot slots[ROOM_SLOTS];
} RoomView;

/* room-start for this machine: the game to play now */
typedef struct {
	char code[8];
	char match_id[96];
	uint8_t host;          /* the game's host slot 1-4 */
	uint8_t players;       /* the slots (bits 0-3: slot 1-4) that play it */
	uint8_t pickers;       /* ports (bits) that pick its first stage */
} RoomStart;

typedef void (*RoomsLogFn)(const char *line);

void rooms_init(RoomsLogFn log);
/* online.c's room handler: 1 when the message was a room message (taken), else 0. */
int rooms_handle(const char *text, uint32_t len);
/* One request of the room CSS (rooms-game-interface.md): its answer is rooms_status. The code is
 * ROOM_OP_JOIN's, as typed (ASCII). Returns 0, or -1 for an op this build does not take (the
 * line says why). */
int rooms_submit(uint8_t op, uint8_t arg, uint8_t arg2, const char *code);
/* The RoomStatus payload: phase, error, this player's slot - 1 (0xFF none), pad, serial (u32 BE),
 * the line (UTF-16BE, 64 units with the NUL). */
void rooms_status(uint8_t *payload, uint32_t now_ms);

/* Every frame: the connection's state, the game's screen (LOCAL.screen) and its lock-in. Sends what
 * is due; returns 1 with *start filled once a room game is to start (room-start). */
int rooms_step(int online_up, uint8_t screen, uint32_t now_ms, RoomStart *start);
void rooms_set_lock(int ready, uint8_t game, uint8_t character, uint8_t costume, uint8_t stocks, uint32_t now_ms);

/* The room's game is over (Rooms.cpp EndGame): played or not, an error for the line (0: none), the
 * stage pickers it ended with (-1: none), each slot's wins in it (0: none), and whether the server
 * hears room-back. */
void rooms_game_end(int played, const char *error, int pickers, const uint8_t *wins, int back, uint32_t now_ms);
/* A room game's connect failed: the line, shown longer. */
void rooms_set_error(const char *text, uint32_t shown_ms, uint32_t now_ms);

int rooms_phase(void);
const RoomView *rooms_view(void);    /* 0 outside a room */
uint32_t rooms_game(void);           /* the room's next game number for this machine */
uint8_t rooms_pickers(void);         /* who picks the next game's stage */
int rooms_game_active(void);         /* a room game is being played (room-start .. its end) */
uint8_t rooms_team(void);            /* this player's colour (0xFF none) */
const uint8_t *rooms_unsettled_wins(void); /* wins sent in room-back until mm's waiting room-state */

#endif
