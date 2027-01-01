/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * mm.h: Brawl Online matchmaking client (Slippi's ENet + JSON ticket protocol, with Brawl
 * Online's fields; their server/crates/common/src/proto.rs). Never blocks: call mm_poll() every
 * frame. Timeouts follow Slippi's client: 10 s to connect, 5 s for the create-ticket reply, none
 * while queued, 3 s to leave the server once matched.
 *
 * The Wii says what it is: platform "wii", engine "wii". mm holds it to the newest release at or
 * above the appVersion it sends, and pairs it only with games of the same netcode.
 */
#ifndef PPW_MM_H
#define PPW_MM_H

#include <stdint.h>
#include "json.h"

typedef enum {
	MM_IDLE,
	MM_CONNECTING, /* to the mm server */
	MM_JOINING,    /* ticket sent, waiting for create-ticket-resp */
	MM_WAITING,    /* queued, waiting for get-ticket-resp */
	MM_LEAVING,    /* matched, disconnecting from mm */
	MM_MATCHED,    /* done: mm_result(); the socket stays open on the same port */
	MM_ERROR       /* done: mm_error() */
} MmState;

/* Modes (proto.rs Mode) */
enum { MM_MODE_RANKED = 0, MM_MODE_UNRANKED = 1, MM_MODE_DIRECT = 2, MM_MODE_TEAMS = 3 };

typedef struct {
	const char *uid;
	const char *play_key;
	const char *display_name; /* optional */
	const char *connect_code; /* optional: the player's own */
} MmUser;

typedef struct {
	uint32_t server_host; /* network order */
	uint16_t server_port; /* 43113 */
	uint16_t local_port;  /* 0: random in 41000-50999 */
	uint32_t lan_ip;      /* 0: ppw_local_ip() */
	const char *app_version;    /* the Brawl Online release whose netcode this speaks */
	const char *engine_version; /* this client's own version */
	uint32_t netcode;           /* Brawl Online's NETCODE_VERSION (2 at 9e3d7a6) */
	/* Ranked, after a set that ended in its ping check (Matchmaking.cpp:953-966): that opponent's
	 * uid as search.avoid and the set's match id as search.after; 0 or "": none */
	const char *avoid_uid, *after;
	/* A room's game (mode MM_MODE_TEAMS, the room code as the target): the game's host slot 1-4
	 * and the ports (bits) that pick its first stage, from room-start; copied into the result */
	uint8_t room_host, room_pickers;
} MmConfig;

#define MM_MAX_PLAYERS 4

typedef struct {
	char uid[40];
	char display_name[48];
	char connect_code[16];
	char ip[48];     /* ip:port as mm saw it */
	char ip_lan[48]; /* ip:port the player reported */
	uint32_t port;   /* controller port 1-4 */
	int is_local;
} MmPlayer;

#define MM_STAGES_MAX 256  /* Matchmaking.cpp:1411 */
#define MM_HAZARD_STAGES 8 /* MatchRules.h MAX_HAZARD_STAGES */

/* get-ticket-resp's "rules" (upstream MatchRules.h / MatchRules.cpp ParseRules), as P+ plays them
 * in Direct and Unranked: the fields server/config/rulesets.json and the server's hazards_for can
 * give. present 0: the reply had none (an older server), and the game plays P+'s competitive set. */
typedef struct MmRules {
	uint8_t present;
	uint8_t style;          /* 0 time, 1 stock, 2 coin */
	uint8_t stocks;         /* 1-99 */
	uint8_t time_minutes;   /* 0-99 (coin 1-99) */
	uint8_t damage_ratio;   /* tenths, 5-20 */
	uint8_t team_attack;
	uint8_t pause_normal;   /* 1 "normal", 0 "hold" */
	uint8_t item_frequency; /* 0-6 */
	uint8_t item_switch[8];
	uint8_t hazards;
	uint8_t hazard_stages[MM_HAZARD_STAGES]; /* the stages whose hazards are the other way; 0 after the last */
	uint8_t auto_l_cancel, input_assist;
	uint8_t ledge_grab_limit; /* 0: off (MatchRules::ledge_grab_limit) */
} MmRules;

typedef struct {
	char match_id[96];
	int is_host;
	int player_count;
	MmPlayer players[MM_MAX_PLAYERS];
	uint16_t local_port;
	/* The match options (Matchmaking.cpp:1393-1475; engine.rs 3690-3714): the random stages as mm
	 * sent them (any kind 1-0xFFFF: the glue keeps the versus stages), and the flags */
	uint16_t stages[MM_STAGES_MAX];
	uint32_t num_stages;
	int anyone_picks, pick_from_stages, alternate_stages;
	/* Ranked: the starters struck for game 1 (proto.rs:211-213; Matchmaking.cpp:1415-1426 keeps
	 * at most 16), any kind 1-0xFFFF as mm sent them */
	uint16_t starters[16];
	uint32_t num_starters;
	uint8_t mode;  /* the search's (MM_MODE_*) */
	uint8_t room_host, room_pickers; /* MmConfig's: a room's game when room_host is not 0 */
	int has_set;   /* the ticket plays a room's set ("set"), which Peak+ does not */
	MmRules rules;
	/* The whole get-ticket-resp (stages, rules, ...), for the session. */
	char response[8192];
	uint32_t response_len;
} MmResult;

/* 0 when the search started. */
int mm_start(const MmConfig *config, const MmUser *user, uint8_t mode, const char *target_code);
MmState mm_poll(void);
MmState mm_state(void);
const MmResult *mm_result(void);
const char *mm_error(void);
/* Cancels a search (leaving mm) or forgets a finished one. Leaves the socket open. */
void mm_stop(void);

/* Exposed for tests: the create-ticket JSON. Length, or -1 if it did not fit. */
int mm_build_ticket(char *out, uint32_t cap, const MmConfig *config, const MmUser *user, uint8_t mode,
                    const char *target_code, const char *lan_address);
/* Exposed for tests: fills result from a get-ticket-resp; 0 on a match, else error is set (also for
 * rules this client cannot play: Matchmaking.cpp refuses the match then). */
/* a message's "rules" (a ticket's or a room's); -1 with error for rules this Wii does not play */
int mm_parse_rules(JsonSpan msg, MmRules *rules, char *error, uint32_t error_cap);
int mm_parse_ticket_resp(const char *text, uint32_t len, MmResult *result, char *error, uint32_t error_cap);

#endif
