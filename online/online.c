/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * The online connection (online.h). Its timings and refusals are BO's Dolphin's (Rooms.cpp:64-70,
 * 455-480, 675-700, 724-742, 1700-1830; GameAlive.cpp), its messages are built as RoomMessages.cpp's
 * HelloJson and Spectate.cpp's ReportEnd build them (online/tools/test_online.cpp compares them).
 */
#include <string.h>
#include "enet/enet.h"
#include "json.h"
#include "online.h"
#include "ppw_net.h"

#define CHANNELS 3
#define CONNECT_TIMEOUT_MS 5000
#define HELLO_TIMEOUT_MS 5000
#define BACKOFF_MAX_MS 30000
#define STABLE_ONLINE_MS 60000
#define GAME_ALIVE_EVERY_MS 2000
#define GAME_ALIVE_RANKED_EVERY_MS 500
#define ENDS_KEPT 4

static struct {
	OnlineState state;
	uint32_t since_ms, up_since_ms, next_try_ms, attempts;
	ENetHost *host;
	ENetPeer *server;
	uint32_t server_host;
	uint16_t server_port;
	char uid[40], play_key[80], app_version[24], engine_version[24], chat_key[72];
	uint32_t netcode;
	char error[160];
	int game_alive;          /* this mm takes game-alive (hello-resp) */
	uint32_t connects;
	uint32_t beats, sent_beats, alive_next_ms, alive_connection;
	int alive_ranked;
	char ends[ENDS_KEPT][768];
	uint16_t end_len[ENDS_KEPT];
	uint32_t end_count;
	int (*handler)(const char *text, uint32_t len);
	int (*room_handler)(const char *text, uint32_t len);
	int enet_ready;
} on;

static void copy(char *dst, const char *src, uint32_t cap)
{
	uint32_t n = 0;
	while (src && src[n] && n + 1 < cap) {
		dst[n] = src[n];
		++n;
	}
	dst[n] = '\0';
}

static void enter(OnlineState s)
{
	on.state = s;
	on.since_ms = ppw_time_ms();
}

static void close_host(int now)
{
	if (on.server && on.host) {
		if (now)
			enet_peer_disconnect_now(on.server, 0);
		enet_host_flush(on.host);
	}
	if (on.host)
		enet_host_destroy(on.host); /* closes the second socket */
	on.host = NULL;
	on.server = NULL;
}

uint32_t online_backoff_ms(uint32_t attempts)
{
	uint32_t d = 1000u << (attempts < 5 ? attempts : 5);
	return d > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : d;
}

/* Rooms.cpp OnDropped: down until the next try. */
static void dropped(const char *why)
{
	uint32_t now = ppw_time_ms();
	if (on.state == ONLINE_UP && now - on.up_since_ms > STABLE_ONLINE_MS)
		on.attempts = 0;
	if (why && why[0])
		copy(on.error, why, sizeof(on.error));
	close_host(1);
	on.next_try_ms = now + online_backoff_ms(on.attempts) + ppw_random() % 1000;
	++on.attempts;
	enter(ONLINE_WAITING);
}

static void held(const char *why)
{
	copy(on.error, why, sizeof(on.error));
	ppw_log(on.error);
	close_host(1);
	enter(ONLINE_HELD);
}

int online_build_hello(char *out, uint32_t cap, const OnlineConfig *c)
{
	JsonOut o;
	/* Keys in picojson's (sorted) order, as upstream's HelloJson serializes them. No `game` (P+)
	 * and no `pairRoom` (no 2v2 parties here). */
	jo_init(&o, out, cap);
	jo_raw(&o, "{");
	jo_key(&o, "appVersion", 1);
	jo_str(&o, c->app_version);
	if (c->chat_key && c->chat_key[0]) {
		jo_key(&o, "chatKey", 0);
		jo_str(&o, c->chat_key);
	}
	jo_key(&o, "engine", 0);
	jo_str(&o, "wii");
	if (c->engine_version && c->engine_version[0]) {
		jo_key(&o, "engineVersion", 0);
		jo_str(&o, c->engine_version);
	}
	jo_key(&o, "gameAlive", 0);
	jo_raw(&o, "true");
	jo_key(&o, "netcode", 0);
	jo_u32(&o, c->netcode);
	jo_key(&o, "platform", 0);
	jo_str(&o, "wii");
	jo_key(&o, "type", 0);
	jo_str(&o, "hello");
	jo_key(&o, "user", 0);
	jo_raw(&o, "{");
	jo_key(&o, "playKey", 1);
	jo_str(&o, c->play_key);
	jo_key(&o, "uid", 0);
	jo_str(&o, c->uid);
	jo_raw(&o, "}}");
	return o.overflow ? -1 : (int)o.len;
}

int online_build_game_end(char *out, uint32_t cap, const OnlineGameEnd *e)
{
	static const char hex[] = "0123456789abcdef";
	char uid[33];
	JsonOut o;
	uint32_t i;

	for (i = 0; i < 16; ++i) {
		uid[i * 2] = hex[e->game_uid[i] >> 4];
		uid[i * 2 + 1] = hex[e->game_uid[i] & 15];
	}
	uid[32] = '\0';
	jo_init(&o, out, cap);
	jo_raw(&o, "{");
	jo_key(&o, "endMethod", 1);
	jo_str(&o, e->end_method);
	jo_key(&o, "gameUid", 0);
	jo_str(&o, uid);
	jo_key(&o, "isTeams", 0);
	jo_raw(&o, "false");
	jo_key(&o, "matchId", 0);
	jo_str(&o, e->match_id);
	if (e->perf) {
		jo_key(&o, "perf", 0);
		jo_raw(&o, e->perf);
	}
	jo_key(&o, "players", 0);
	jo_raw(&o, "[");
	for (i = 0; i < e->player_count && i < 2; ++i) {
		jo_raw(&o, i ? ",{" : "{");
		jo_key(&o, "port", 1);
		jo_u32(&o, e->players[i].port);
		jo_key(&o, "uid", 0);
		jo_str(&o, e->players[i].uid);
		jo_raw(&o, "}");
	}
	jo_raw(&o, "]");
	if (e->quitter_port) {
		jo_key(&o, "quitterPort", 0);
		jo_u32(&o, e->quitter_port);
	}
	if (e->set_game) {
		jo_key(&o, "setGame", 0);
		jo_u32(&o, e->set_game);
	}
	jo_key(&o, "type", 0);
	jo_str(&o, "spectate-end");
	if (e->winner_port) {
		jo_key(&o, "winnerPort", 0);
		jo_u32(&o, e->winner_port);
	}
	jo_raw(&o, "}");
	return o.overflow ? -1 : (int)o.len;
}

static void send_raw(const char *text, uint32_t len)
{
	ENetPacket *p = enet_packet_create(text, len, ENET_PACKET_FLAG_RELIABLE);
	if (p && enet_peer_send(on.server, 0, p) < 0)
		enet_packet_destroy(p);
}

int online_send(const char *json, uint32_t len)
{
	if (on.state != ONLINE_UP)
		return -1;
	send_raw(json, len);
	enet_host_flush(on.host);
	return 0;
}

static void send_ends(void)
{
	uint32_t i;
	for (i = 0; i < on.end_count; ++i)
		send_raw(on.ends[i], on.end_len[i]);
	on.end_count = 0;
}

int online_report_game_end(const OnlineGameEnd *e)
{
	int n;
	if (on.end_count == ENDS_KEPT) {
		memmove(on.ends[0], on.ends[1], sizeof(on.ends[0]) * (ENDS_KEPT - 1));
		memmove(on.end_len, on.end_len + 1, sizeof(on.end_len[0]) * (ENDS_KEPT - 1));
		--on.end_count;
	}
	n = online_build_game_end(on.ends[on.end_count], sizeof(on.ends[0]), e);
	if (n < 0)
		return -1;
	on.end_len[on.end_count++] = (uint16_t)n;
	if (on.state == ONLINE_UP) {
		send_ends();
		enet_host_flush(on.host);
	}
	return 0;
}

static void connect_now(void)
{
	ENetAddress a;
	if (!on.enet_ready) {
		if (enet_ppw_initialize() != 0) {
			held("could not start ENet");
			return;
		}
		on.enet_ready = 1;
	}
	enet_ppw_second_socket();
	on.host = enet_host_create(NULL, 1, CHANNELS, 0, 0);
	if (!on.host) {
		dropped("could not open the online connection's socket");
		return;
	}
	a.host = on.server_host;
	a.port = on.server_port;
	on.server = enet_host_connect(on.host, &a, CHANNELS, 0);
	if (!on.server) {
		dropped("could not start connecting to mm");
		return;
	}
	enet_peer_timeout(on.server, 32, 5000, 10000);
	enet_host_flush(on.host);
	++on.connects;
	enter(ONLINE_CONNECTING);
}

int online_start(const OnlineConfig *c)
{
	online_stop();
	on.server_host = c->server_host;
	on.server_port = c->server_port;
	copy(on.uid, c->uid, sizeof(on.uid));
	copy(on.play_key, c->play_key, sizeof(on.play_key));
	copy(on.app_version, c->app_version, sizeof(on.app_version));
	copy(on.engine_version, c->engine_version, sizeof(on.engine_version));
	copy(on.chat_key, c->chat_key, sizeof(on.chat_key));
	on.netcode = c->netcode;
	on.error[0] = '\0';
	on.attempts = 0;
	connect_now();
	return on.state == ONLINE_CONNECTING ? 0 : -1;
}

void online_stop(void)
{
	close_host(1);
	memset(on.play_key, 0, sizeof(on.play_key));
	on.end_count = 0;
	enter(ONLINE_OFF);
}

static void on_message(const char *text, uint32_t len)
{
	JsonSpan msg = {text, len}, v;
	char type[24], error[160];
	int b;

	if (on.room_handler && on.room_handler(text, len))
		return;
	if (on.handler && on.handler(text, len))
		return;
	type[0] = error[0] = '\0';
	if (json_get(msg, "type", &v) == 0)
		json_string(v, type, sizeof(type));
	if (json_get(msg, "error", &v) == 0)
		json_string(v, error, sizeof(error));
	if (strcmp(type, "hello-resp") == 0 && on.state == ONLINE_HELLO) {
		if (error[0]) {
			ppw_log(error);
			dropped(error); /* e.g. "Close Dolphin and update to ...": tried again later */
			return;
		}
		on.game_alive = json_get(msg, "gameAlive", &v) == 0 && json_bool(v, &b) == 0 && b;
		on.up_since_ms = ppw_time_ms();
		on.error[0] = '\0';
		enter(ONLINE_UP);
		send_ends();
		enet_host_flush(on.host);
	} else if (strcmp(type, "error") == 0) {
		if (strcmp(error, "Signed in from another game.") == 0 || strcmp(error, "This account is banned.") == 0)
			held(error);
		else if (error[0])
			copy(on.error, error, sizeof(on.error));
	}
	/* Room messages and the rest: not ours. */
}

OnlineState online_poll(int ranked)
{
	ENetEvent ev;
	uint32_t now = ppw_time_ms(), elapsed;

	if (on.state == ONLINE_WAITING && (int32_t)(now - on.next_try_ms) >= 0)
		connect_now();
	if (!on.host)
		return on.state;

	while (on.host && enet_host_service(on.host, &ev, 0) > 0) {
		switch (ev.type) {
		case ENET_EVENT_TYPE_CONNECT: {
			char hello[512];
			OnlineConfig c;
			int n;
			memset(&c, 0, sizeof(c));
			c.uid = on.uid;
			c.play_key = on.play_key;
			c.app_version = on.app_version;
			c.engine_version = on.engine_version;
			c.netcode = on.netcode;
			c.chat_key = on.chat_key;
			n = online_build_hello(hello, sizeof(hello), &c);
			if (n < 0) {
				held("the hello did not fit");
				return on.state;
			}
			send_raw(hello, (uint32_t)n);
			memset(hello, 0, sizeof(hello)); /* it holds the play key */
			enet_host_flush(on.host);
			enter(ONLINE_HELLO);
			break;
		}
		case ENET_EVENT_TYPE_RECEIVE:
			if (ev.channelID == 0)
				on_message((const char *)ev.packet->data, (uint32_t)ev.packet->dataLength);
			enet_packet_destroy(ev.packet);
			break;
		case ENET_EVENT_TYPE_DISCONNECT:
			dropped(on.error[0] ? 0 : "lost the connection to mm");
			return on.state;
		default:
			break;
		}
	}
	if (!on.host)
		return on.state;

	/* Read the clock again: enter() above may have stamped a time later than `now`. */
	elapsed = ppw_time_ms() - on.since_ms;
	if (on.state == ONLINE_CONNECTING && elapsed > CONNECT_TIMEOUT_MS)
		dropped("could not reach mm");
	else if (on.state == ONLINE_HELLO && elapsed > HELLO_TIMEOUT_MS)
		dropped("mm did not answer the hello");
	else {
		const char *alive = online_game_alive(now, on.state == ONLINE_UP && on.game_alive, on.connects, ranked);
		if (alive) {
			send_raw(alive, (uint32_t)strlen(alive));
			enet_host_flush(on.host);
		}
	}
	return on.state;
}

const char *online_game_alive(uint32_t now, int online, uint32_t connection, int ranked)
{
	if (!online)
		return 0;
	if (connection != on.alive_connection || ranked != on.alive_ranked) {
		on.alive_connection = connection;
		on.alive_ranked = ranked;
		on.alive_next_ms = now;
	}
	if ((int32_t)(now - on.alive_next_ms) < 0 || on.beats == on.sent_beats)
		return 0; /* not due, or no beat since the last one: the game stopped running */
	on.sent_beats = on.beats;
	on.alive_next_ms = now + (ranked ? GAME_ALIVE_RANKED_EVERY_MS : GAME_ALIVE_EVERY_MS);
	return ranked ? "{\"type\":\"game-alive\",\"ranked\":true}" : "{\"type\":\"game-alive\"}";
}

OnlineState online_state(void) { return on.state; }
const char *online_error(void) { return on.error; }
void online_beat(void) { ++on.beats; }
void online_set_handler(int (*handler)(const char *text, uint32_t len)) { on.handler = handler; }
void online_set_room_handler(int (*handler)(const char *text, uint32_t len)) { on.room_handler = handler; }
