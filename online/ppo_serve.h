/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ppo_serve.h: the Dolphin half of Brawl Online's PPOM channel (PPOnline/include/ppom.h), done by
 * our own code for the PPOnline plugin. Portable C: the Wii's main module
 * (online/wii/ppo_backend.cpp) gives it the block in the game's memory; a PC test gives it a buffer
 * laid out the same way (big-endian). A port of GameBridge.cpp's Service (1420-1790), FindOpponent
 * (941-1014), MatchStateResponse (871-915) and SyncSession's LOCAL and SESSION (2597-3076), with
 * Brawl Online's OnlineClient/Matchmaking replaced by ours: mm.c, then p2p.c, then the session
 * (bo_session) on the released port, as the Option B path does.
 *
 * Stage 2 of that plan: the search and the connection (Direct by code, Unranked), and the lobby as
 * far as "connected": LOCAL's state, port, peer name; SESSION's mode, game, names, codes, stage
 * pickers, rules and anyone-picks stages. Stage 3: the game's lock-in (LOCAL) into the session every
 * step, the controller that locked in as the session's local pad, the session's setup of the next
 * game into SESSION (MATCH_READY: stage, asl, players' characters, costumes and port values), and a
 * desync's byte. The match itself is the session's (the main module's loop top and PPS1's hooks).
 *
 * Ranked: FIND_OPPONENT mode 0, GP_FETCH_STEP and
 * GP_COMPLETE_STEP through ranked_setup.c (GameSetup), GET_MATCH_STATE's Ranked ends (the set over,
 * the ping check's end, the end notices), the restore of a desynced game into SESSION, the online
 * connection to mm (online.c: game-alive, a spectate-end per game), and the reports with GET_RANK's
 * rating (ranked_report.c). Refused when "ranked" is false or there is no accounts server for the
 * reports (ranked_allowed).
 *
 * Chat (PpoEnv.chat): the online connection carries a chatKey, chat-* messages go
 * to the chat member before anything else reads them, its frame runs every loop top (its public-key
 * work only on the menus), CLEANUP_CONNECTION leaves the match's group.
 */
#ifndef PPW_PPO_SERVE_H
#define PPW_PPO_SERVE_H

#include <stdint.h>
#include "mm.h"
#include "match/bo_session.h"
#include "chat/chat_api.h"

/* The PPOM block's parts as they are in this process's memory (ppom.h Header offsets). */
typedef struct {
	uint8_t *mailbox;        /* 0x410 bytes */
	uint8_t *local;          /* LOCAL */
	uint32_t local_size;
	uint8_t *session;        /* SESSION */
	uint32_t session_size;
	uint16_t version;        /* the header's (12-15) */
} PpoBlock;

/* The account (ppw_net.json): what GET_ONLINE_STATUS reports and mm's ticket carries. */
typedef struct {
	char server[64];         /* mm's host name or address; empty: no account */
	uint16_t port;           /* 43113 */
	char uid[64];
	char play_key[96];
	char connect_code[16];
	char display_name[32];
	char app_version[16];    /* the Brawl Online release whose netcode we speak */
	uint32_t netcode;
	uint8_t ranked;          /* "ranked" (default on): Ranked may be searched */
	char accounts[96];       /* "accounts": the accounts server for Ranked's reports, http://host[:port]
				    or https://host[:port] (default https://brawlonline.net with BO's mm) */
#ifdef PPS3_TESTLINK
	char direct_target[16];  /* "target" (test builds): jump to Direct CSS with this code preset (no keypad) */
#endif
} PpoAccount;

typedef struct {
	/* The session with the player mm found, on our released port (GB's OnConnected ->
	 * Session::Start): the session, or 0 with the reason in why (200 bytes). A Ranked match
	 * (match->mode MM_MODE_RANKED): the session's cfg.ranked = 1 and env.decide = ppo_serve_decide. */
	BoSession *(*start)(void *ctx, const MmResult *match, uint32_t peer_host, uint16_t peer_port, char *why);
	/* Leaves it (CLEANUP_CONNECTION, a new search, the peer gone): bo_session_stop and forget it. */
	void (*stop)(void *ctx, BoSession *s);
	void (*log)(void *ctx, const char *line);
	void *ctx;
	/* mm refused the search because our build is outdated (netcode 0: "Close Dolphin and update to
	 * ...", BO mm messages.rs update_to) or our netcode differs (1: "... plays a newer version"): the
	 * line for the CSS from what the update check at boot came to (the newest release needs a manual
	 * install; the check could not finish, so a restart checks again), or 0 when it has none: the
	 * backend's own line. May be 0 itself. */
	const char *(*update_line)(void *ctx, int netcode);
	/* The chat member (chat_api.h), initialised, or 0: no chat. Used only on an
	 * mm that is not Brawl Online's (the same rule as Ranked's): then the online connection is
	 * started for chat too (Direct and Unranked included), with its chatKey. */
	const PpwChat *chat;
} PpoEnv;

/* Once the block is found. Starts the network when the account is complete (the search waits for
 * it). Copies the account. */
void ppo_serve_init(const PpoBlock *block, const PpoAccount *account, const PpoEnv *env);
/* Every loop top (GameBridge's OnFrameEnd): the search one step on, at most one response, then
 * LOCAL and SESSION (SESSION only outside a match). */
void ppo_serve_step(void);

/* For logs and tests: the search's state (PPOM MmState 0-5) and the session, 0 none. */
int ppo_serve_mm_state(void);
const BoSession *ppo_serve_session(void);
/* The smoothed round trip to the other player in ms while a match is played (barrier to its end),
 * -1 when there is none or it is not measured yet. */
int32_t ppo_serve_ping_ms(void);

/* The session's stage decider for a Ranked set (BoSessionEnv.decide): ranked_setup.c's rs_decide. */
BoStageDecision ppo_serve_decide(void *ctx, uint32_t game);

#endif
