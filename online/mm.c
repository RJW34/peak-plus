/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * The client state machine follows SlippWii's so_mm.c and Slippi's SlippiMatchmaking.cpp; the
 * ticket's fields are Brawl Online's (proto.rs CreateTicket).
 */
#include <string.h>
#include "enet/enet.h"
#include "json.h"
#include "mm.h"
#include "ppw_net.h"

#define CONNECT_TIMEOUT_MS 10000
#define TICKET_TIMEOUT_MS 5000
#define LEAVE_TIMEOUT_MS 3000

static struct {
	MmState state;
	uint32_t since_ms;
	ENetHost *host;
	ENetPeer *server;
	char ticket[1536];
	int ticket_len;
	char error[160];
	MmResult result;
	int enet_ready;
} mm;

static void copy(char *dst, const char *src, uint32_t cap)
{
	uint32_t n = 0;
	while (src[n] && n + 1 < cap) {
		dst[n] = src[n];
		++n;
	}
	dst[n] = '\0';
}

static void enter(MmState s)
{
	mm.state = s;
	mm.since_ms = ppw_time_ms();
}

static void destroy_host(void)
{
	if (mm.host)
		enet_host_destroy(mm.host); /* the socket stays open (enet/ppw.c) */
	mm.host = NULL;
	mm.server = NULL;
	memset(mm.ticket, 0, sizeof(mm.ticket)); /* it holds the play key */
	mm.ticket_len = 0;
}

static void fail(const char *text)
{
	copy(mm.error, text, sizeof(mm.error));
	ppw_log(mm.error);
	if (mm.server)
		enet_peer_disconnect_now(mm.server, 0);
	destroy_host();
	enter(MM_ERROR);
}

static void send_json(const char *text, int len)
{
	ENetPacket *p = enet_packet_create(text, (size_t)len, ENET_PACKET_FLAG_RELIABLE);
	if (p && enet_peer_send(mm.server, 0, p) < 0)
		enet_packet_destroy(p);
	enet_host_flush(mm.host);
}

static void format_ip(uint32_t ip, uint16_t port, char *out, uint32_t cap)
{
	ENetAddress a;
	JsonOut o;
	char ipt[16];
	a.host = ip;
	a.port = port;
	enet_address_get_host_ip(&a, ipt, sizeof(ipt));
	jo_init(&o, out, cap);
	jo_raw(&o, ipt);
	jo_raw(&o, ":");
	jo_u32(&o, port);
}

int mm_build_ticket(char *out, uint32_t cap, const MmConfig *c, const MmUser *u, uint8_t mode,
                    const char *target_code, const char *lan_address)
{
	JsonOut o;
	const char *t;
	int first = 1;

	jo_init(&o, out, cap);
	jo_raw(&o, "{");
	jo_key(&o, "type", 1);
	jo_str(&o, "create-ticket");
	jo_key(&o, "user", 0);
	jo_raw(&o, "{");
	jo_key(&o, "uid", 1);
	jo_str(&o, u->uid);
	jo_key(&o, "playKey", 0);
	jo_str(&o, u->play_key);
	jo_key(&o, "connectCode", 0);
	jo_str(&o, u->connect_code ? u->connect_code : "");
	jo_key(&o, "displayName", 0);
	jo_str(&o, u->display_name ? u->display_name : "");
	jo_raw(&o, "}");
	jo_key(&o, "search", 0);
	jo_raw(&o, "{");
	jo_key(&o, "mode", 1);
	jo_u32(&o, mode);
	/* The code as a byte array, as the games send it (ASCII here; mm matches codes width- and
	 * case-insensitively). */
	jo_key(&o, "connectCode", 0);
	jo_raw(&o, "[");
	for (t = target_code ? target_code : ""; *t; ++t) {
		if (!first)
			jo_raw(&o, ",");
		jo_u32(&o, (unsigned char)*t);
		first = 0;
	}
	jo_raw(&o, "]");
	if (mode == MM_MODE_RANKED && c->avoid_uid && c->avoid_uid[0]) {
		jo_key(&o, "avoid", 0);
		jo_raw(&o, "[");
		jo_str(&o, c->avoid_uid);
		jo_raw(&o, "]");
		jo_key(&o, "after", 0);
		jo_str(&o, c->after ? c->after : "");
	}
	jo_raw(&o, "}");
	jo_key(&o, "appVersion", 0);
	jo_str(&o, c->app_version);
	jo_key(&o, "platform", 0);
	jo_str(&o, "wii");
	jo_key(&o, "engine", 0);
	jo_str(&o, "wii");
	jo_key(&o, "engineVersion", 0);
	jo_str(&o, c->engine_version);
	jo_key(&o, "netcode", 0);
	jo_u32(&o, c->netcode);
	jo_key(&o, "ipAddressLan", 0);
	jo_str(&o, lan_address);
	jo_raw(&o, "}");
	return o.overflow ? -1 : (int)o.len;
}

static void field(JsonSpan obj, const char *key, char *out, uint32_t cap)
{
	JsonSpan v;
	out[0] = '\0';
	if (json_get(obj, key, &v) == 0)
		json_string(v, out, cap);
}

/* ---- the match's rules: ParseRules (upstream core/src/Online/MatchRules.cpp:54-230) */

/* A number with at most one decimal that is not 0 (damageRatio, "0.5" to "2.0"), in tenths */
static int tenths(JsonSpan v, uint32_t *out)
{
	uint32_t n = 0, i, dot = 0, decimals = 0;
	for (i = 0; i < v.n; ++i) {
		const char c = v.p[i];
		if (c == '.' && !dot && i > 0) {
			dot = 1;
		} else if (c < '0' || c > '9' || n > 1000) {
			return -1;
		} else if (!dot || decimals++ == 0) {
			n = n * 10 + (uint32_t)(c - '0');
		} else if (c != '0') {
			return -1;
		}
	}
	if (!v.n || (dot && !decimals))
		return -1;
	*out = dot ? n : n * 10;
	return 0;
}

/* GetByte: absent keeps the default, else a whole number lo-hi */
static int rule_byte(JsonSpan o, const char *key, uint32_t lo, uint32_t hi, uint8_t *out)
{
	JsonSpan v;
	uint32_t n;
	if (json_get(o, key, &v) != 0)
		return 0;
	if (json_u32(v, &n) != 0 || n < lo || n > hi)
		return -1;
	*out = (uint8_t)n;
	return 0;
}

/* GetFlag */
static int rule_flag(JsonSpan o, const char *key, uint8_t *out)
{
	JsonSpan v;
	int b;
	if (json_get(o, key, &v) != 0)
		return 0;
	if (json_bool(v, &b) != 0)
		return -1;
	*out = (uint8_t)b;
	return 0;
}

/* -1 (error set) for rules that are there but unusable: the match is refused, as upstream refuses
 * it. Upstream also refuses a key it does not know. The Wii refuses the keys it knows but does not
 * carry too (special, staminaType, stockControl, scoreDisplay, damageGauge, mkStageClause): the
 * server sends each only when it is not its default, and P+'s Direct and Unranked send none. */
int mm_parse_rules(JsonSpan msg, MmRules *r, char *error, uint32_t cap)
{
	static const char *const known[] = {"style", "stocks", "timeMinutes", "damageRatio", "teamAttack", "pause",
					    "itemFrequency", "itemSwitch", "hazards", "autoLCancel", "inputAssist",
					    "hazardStages", "ledgeGrabLimit"};
	static const uint8_t item_switch[8] = {0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
	JsonSpan o, k, v, e;
	char text[16];
	uint32_t i, j, n;
	memset(r, 0, sizeof(*r));
	if (json_get(msg, "rules", &o) != 0 || json_is_null(o))
		return 0;
	for (i = 0; json_key(o, i, &k) == 0; ++i) {
		for (j = 0; j < sizeof(known) / sizeof(known[0]); ++j) {
			if (strlen(known[j]) == k.n && memcmp(known[j], k.p, k.n) == 0)
				break;
		}
		if (j == sizeof(known) / sizeof(known[0])) {
			copy(error, "mm's rules have one this Wii does not play (special, stock control, ...)", cap);
			return -1;
		}
	}
	if (o.n == 0 || o.p[0] != '{')
		goto invalid;
	r->present = 1;
	r->style = 1;
	r->stocks = 4;
	r->time_minutes = 8;
	r->damage_ratio = 10;
	r->team_attack = 1;
	r->pause_normal = 1;
	memcpy(r->item_switch, item_switch, sizeof(item_switch));
	if (json_get(o, "style", &v) == 0) {
		json_string(v, text, sizeof(text));
		if (!strcmp(text, "time"))
			r->style = 0;
		else if (!strcmp(text, "coin"))
			r->style = 2;
		else if (strcmp(text, "stock"))
			goto invalid;
	}
	if (json_get(o, "pause", &v) == 0) {
		json_string(v, text, sizeof(text));
		if (strcmp(text, "normal") && strcmp(text, "hold"))
			goto invalid;
		r->pause_normal = !strcmp(text, "normal");
	}
	if (rule_byte(o, "stocks", 1, 99, &r->stocks) || rule_byte(o, "timeMinutes", r->style == 2, 99, &r->time_minutes) ||
	    rule_byte(o, "itemFrequency", 0, 6, &r->item_frequency) || rule_flag(o, "teamAttack", &r->team_attack) ||
	    rule_flag(o, "hazards", &r->hazards) || rule_flag(o, "autoLCancel", &r->auto_l_cancel) ||
	    rule_flag(o, "inputAssist", &r->input_assist) ||
	    rule_byte(o, "ledgeGrabLimit", 0, 0xFF, &r->ledge_grab_limit))
		goto invalid;
	if (json_get(o, "damageRatio", &v) == 0) {
		if (tenths(v, &n) || n < 5 || n > 20)
			goto invalid;
		r->damage_ratio = (uint8_t)n;
	}
	if (json_get(o, "itemSwitch", &v) == 0) {
		for (i = 0; i < 8; ++i) {
			if (json_item(v, i, &e) || json_u32(e, &n) || n > 0xFF)
				goto invalid;
			r->item_switch[i] = (uint8_t)n;
		}
		if (json_item(v, 8, &e) == 0)
			goto invalid;
	}
	if (json_get(o, "hazardStages", &v) == 0) {
		if (v.n == 0 || v.p[0] != '[' || json_item(v, MM_HAZARD_STAGES, &e) == 0)
			goto invalid;
		for (i = 0; json_item(v, i, &e) == 0; ++i) {
			if (json_u32(e, &n) || n < 1 || n > 0xFF)
				goto invalid;
			for (j = 0; j < i; ++j) {
				if (r->hazard_stages[j] == n)
					goto invalid;
			}
			r->hazard_stages[i] = (uint8_t)n;
		}
	}
	return 0;
invalid:
	memset(r, 0, sizeof(*r));
	copy(error, "Invalid rules from the server.", cap);
	return -1;
}

int mm_parse_ticket_resp(const char *text, uint32_t len, MmResult *r, char *error, uint32_t error_cap)
{
	JsonSpan msg = {text, len}, v, players, p;
	char type[32];
	uint32_t i;

	field(msg, "type", type, sizeof(type));
	if (strcmp(type, "get-ticket-resp") != 0) {
		copy(error, "unexpected message from mm", error_cap);
		return -1;
	}
	if (json_get(msg, "error", &v) == 0 && !json_is_null(v)) {
		json_string(v, error, error_cap);
		if (!error[0])
			copy(error, "mm refused the search", error_cap);
		return -1;
	}
	field(msg, "matchId", r->match_id, sizeof(r->match_id));
	if (!r->match_id[0]) {
		copy(error, "mm's reply has no match", error_cap);
		return -1;
	}
	r->is_host = 0;
	if (json_get(msg, "isHost", &v) == 0)
		json_bool(v, &r->is_host);
	r->player_count = 0;
	if (json_get(msg, "players", &players) == 0) {
		for (i = 0; i < MM_MAX_PLAYERS && json_item(players, i, &p) == 0; ++i) {
			MmPlayer *pl = &r->players[i];
			field(p, "uid", pl->uid, sizeof(pl->uid));
			field(p, "displayName", pl->display_name, sizeof(pl->display_name));
			field(p, "connectCode", pl->connect_code, sizeof(pl->connect_code));
			field(p, "ipAddress", pl->ip, sizeof(pl->ip));
			field(p, "ipAddressLan", pl->ip_lan, sizeof(pl->ip_lan));
			pl->port = 0;
			if (json_get(p, "port", &v) == 0)
				json_u32(v, &pl->port);
			pl->is_local = 0;
			if (json_get(p, "isLocalPlayer", &v) == 0)
				json_bool(v, &pl->is_local);
			r->player_count++;
		}
	}
	if (r->player_count < 2) {
		copy(error, "mm's reply has fewer than two players", error_cap);
		return -1;
	}
	/* the match options (Matchmaking.cpp:1393-1475): GetInt(0, 0xFFFF) and not 0 for a stage,
	 * GetBool for a flag (absent or not a bool: false) */
	r->num_stages = 0;
	if (json_get(msg, "stages", &v) == 0) {
		uint32_t k;
		for (i = 0; r->num_stages < MM_STAGES_MAX && json_item(v, i, &p) == 0; ++i) {
			if (json_u32(p, &k) == 0 && k >= 1 && k <= 0xFFFF)
				r->stages[r->num_stages++] = (uint16_t)k;
		}
	}
	r->num_starters = 0;
	if (json_get(msg, "starters", &v) == 0) {
		uint32_t k;
		for (i = 0; r->num_starters < 16 && json_item(v, i, &p) == 0; ++i) {
			if (json_u32(p, &k) == 0 && k >= 1 && k <= 0xFFFF)
				r->starters[r->num_starters++] = (uint16_t)k;
		}
	}
	r->anyone_picks = r->pick_from_stages = r->alternate_stages = 0;
	if (json_get(msg, "anyonePicks", &v) == 0)
		json_bool(v, &r->anyone_picks);
	if (json_get(msg, "pickFromStages", &v) == 0)
		json_bool(v, &r->pick_from_stages);
	if (json_get(msg, "alternateStages", &v) == 0)
		json_bool(v, &r->alternate_stages);
	r->has_set = json_get(msg, "set", &v) == 0 && !json_is_null(v);
	if (mm_parse_rules(msg, &r->rules, error, error_cap) != 0)
		return -1;
	r->response_len = len < sizeof(r->response) - 1 ? len : (uint32_t)sizeof(r->response) - 1;
	memcpy(r->response, text, r->response_len);
	r->response[r->response_len] = '\0';
	return 0;
}

int mm_start(const MmConfig *c, const MmUser *u, uint8_t mode, const char *target_code)
{
	ENetAddress bind_address, server_address;
	char lan[48];
	uint32_t lan_ip;

	if (!mm.enet_ready) {
		if (enet_ppw_initialize() != 0)
			return -1;
		mm.enet_ready = 1;
	}
	mm_stop();
	memset(&mm.result, 0, sizeof(mm.result));
	mm.result.mode = mode;
	mm.result.room_host = c->room_host;
	mm.result.room_pickers = c->room_pickers;
	mm.error[0] = '\0';

	if (ppw_sock_open(c->local_port) != 0) {
		fail("could not open the UDP socket");
		return -1;
	}
	bind_address.host = ENET_HOST_ANY;
	bind_address.port = ppw_sock_port();
	mm.host = enet_host_create(&bind_address, 1, 3, 0, 0);
	if (!mm.host) {
		fail("could not create the ENet host");
		return -1;
	}
	mm.result.local_port = ppw_sock_port();

	/* The LAN address lets a player behind the same public address reach us directly. */
	lan_ip = c->lan_ip ? c->lan_ip : ppw_local_ip();
	if (lan_ip)
		format_ip(lan_ip, mm.result.local_port, lan, sizeof(lan));
	else
		lan[0] = '\0';
	mm.ticket_len = mm_build_ticket(mm.ticket, sizeof(mm.ticket), c, u, mode, target_code, lan);
	if (mm.ticket_len < 0) {
		fail("the ticket did not fit");
		return -1;
	}

	server_address.host = c->server_host;
	server_address.port = c->server_port;
	mm.server = enet_host_connect(mm.host, &server_address, 3, 0);
	if (!mm.server) {
		fail("could not start connecting to mm");
		return -1;
	}
	enet_host_flush(mm.host);
	enter(MM_CONNECTING);
	return 0;
}

static void on_message(const char *text, uint32_t len)
{
	JsonSpan msg = {text, len}, v;
	char type[32], error[160];

	field(msg, "type", type, sizeof(type));
	if (mm.state == MM_JOINING && strcmp(type, "create-ticket-resp") == 0) {
		if (json_get(msg, "error", &v) == 0 && !json_is_null(v)) {
			json_string(v, error, sizeof(error));
			fail(error[0] ? error : "mm refused the ticket");
			return;
		}
		enter(MM_WAITING);
		return;
	}
	if ((mm.state == MM_WAITING || mm.state == MM_JOINING) && strcmp(type, "get-ticket-resp") == 0) {
		if (mm_parse_ticket_resp(text, len, &mm.result, error, sizeof(error)) != 0) {
			fail(error);
			return;
		}
		enet_peer_disconnect(mm.server, 0);
		enet_host_flush(mm.host);
		enter(MM_LEAVING);
	}
	/* Anything else (other message types) is ignored. */
}

MmState mm_poll(void)
{
	ENetEvent ev;
	uint32_t elapsed;

	if (!mm.host)
		return mm.state;

	while (mm.host && enet_host_service(mm.host, &ev, 0) > 0) {
		switch (ev.type) {
		case ENET_EVENT_TYPE_CONNECT:
			if (mm.state == MM_CONNECTING) {
				send_json(mm.ticket, mm.ticket_len);
				memset(mm.ticket, 0, sizeof(mm.ticket));
				enter(MM_JOINING);
			}
			break;
		case ENET_EVENT_TYPE_RECEIVE:
			on_message((const char *)ev.packet->data, (uint32_t)ev.packet->dataLength);
			if (ev.packet)
				enet_packet_destroy(ev.packet);
			break;
		case ENET_EVENT_TYPE_DISCONNECT:
			if (mm.state == MM_LEAVING) {
				destroy_host();
				enter(MM_MATCHED);
			} else {
				fail("mm closed the connection");
			}
			return mm.state;
		default:
			break;
		}
	}

	elapsed = ppw_time_ms() - mm.since_ms;
	if (mm.state == MM_CONNECTING && elapsed > CONNECT_TIMEOUT_MS)
		fail("could not reach mm");
	else if (mm.state == MM_JOINING && elapsed > TICKET_TIMEOUT_MS)
		fail("mm did not answer the ticket");
	else if (mm.state == MM_LEAVING && elapsed > LEAVE_TIMEOUT_MS) {
		/* Matched all the same: mm just did not acknowledge the goodbye. */
		destroy_host();
		enter(MM_MATCHED);
	}
	return mm.state;
}

MmState mm_state(void) { return mm.state; }
const MmResult *mm_result(void) { return &mm.result; }
const char *mm_error(void) { return mm.error; }

void mm_stop(void)
{
	if (mm.server && mm.host) {
		enet_peer_disconnect_now(mm.server, 0);
		enet_host_flush(mm.host);
	}
	destroy_host();
	enter(MM_IDLE);
}
