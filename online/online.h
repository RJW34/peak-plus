/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * online.h: the online connection to Brawl Online's mm (BO's
 * docs/rooms-protocol.md section 2, core/src/Online/Rooms.cpp and GameAlive.cpp). A running,
 * logged-in game keeps it open the whole time, matches included: `hello`, then `game-alive` while
 * the game runs (every 2 s, every 500 ms in a Ranked set), `spectate-end` after each Ranked game,
 * and chat both ways. mm drops it after 10 s unheard, so it must be polled at
 * least every few seconds; it has its own ENet host on ppw_net's second socket, apart from the
 * ticket's and the match's.
 *
 * Dropped connections come back by themselves after 1, 2, 4 ... 30 s (plus up to 1 s at random),
 * starting over once a connection lasted 60 s, as BO's Dolphin does. "Signed in from another game."
 * and "This account is banned." stop it until online_start is called again.
 */
#ifndef PPW_ONLINE_H
#define PPW_ONLINE_H

#include <stdint.h>

typedef enum {
	ONLINE_OFF,        /* never started, or stopped */
	ONLINE_WAITING,    /* down; the next try is due at a time of its own */
	ONLINE_CONNECTING, /* ENet connect sent */
	ONLINE_HELLO,      /* hello sent, waiting for hello-resp */
	ONLINE_UP,
	ONLINE_HELD        /* refused for good (online_error()): no more tries */
} OnlineState;

typedef struct {
	uint32_t server_host; /* network order */
	uint16_t server_port; /* 43113 */
	const char *uid, *play_key;
	const char *app_version, *engine_version;
	uint32_t netcode;
	const char *chat_key; /* 64 hex digits, or 0: no chat on this connection */
} OnlineConfig;

/* Copies the config (the play key too: it is wiped on online_stop). 0 when started. */
int online_start(const OnlineConfig *config);
void online_stop(void);
/* Services the connection; ranked: a Ranked set is under way (game-alive every 500 ms). */
OnlineState online_poll(int ranked);
OnlineState online_state(void);
/* The last refusal or drop, for the player ("" when none). */
const char *online_error(void);
/* The game ran a frame (BO's GameAlive::Beat): game-alive is sent only while beats come. */
void online_beat(void);
/* Sends one JSON message reliably on channel 0. 0 when sent; -1 when the connection is not up. */
int online_send(const char *json, uint32_t len);
/* Messages that are not the connection's own (chat's) go here first; nonzero: taken. */
void online_set_handler(int (*handler)(const char *text, uint32_t len));
/* Brawl Online's room messages (rooms.c), offered before the handler above. */
void online_set_room_handler(int (*handler)(const char *text, uint32_t len));

/* One Ranked game's end as this player's game saw it (BO's Spectate.cpp Uploader::ReportEnd). */
typedef struct {
	const char *match_id;
	uint8_t game_uid[16];
	const char *end_method; /* "game", "quit", ... */
	uint8_t winner_port;    /* 1-4, 0: a draw or none */
	uint8_t quitter_port;   /* 1-4, 0: none */
	uint8_t set_game;       /* 1-99, 0: not a Ranked set's game */
	uint8_t player_count;
	struct {
		uint8_t port;
		const char *uid;
	} players[2];
	const char *perf; /* a JSON object, or 0 */
} OnlineGameEnd;

/* Queues the game's spectate-end; sent at once when up, else when the connection is back (the
 * last 4 are kept, as upstream). 0 when queued. */
int online_report_game_end(const OnlineGameEnd *end);

/* Exposed for tests. Length, or -1 when it did not fit. */
int online_build_hello(char *out, uint32_t cap, const OnlineConfig *config);
int online_build_game_end(char *out, uint32_t cap, const OnlineGameEnd *end);
/* BO's GameAlive::Service: the game-alive message due at now_ms, or 0. */
const char *online_game_alive(uint32_t now_ms, int online, uint32_t connection, int ranked);
/* The wait before try number `attempts` (0 first) after a drop, without the random part. */
uint32_t online_backoff_ms(uint32_t attempts);

#endif
