/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * rooms.c: see rooms.h. RO below is upstream core/src/Online/Rooms.cpp, RM RoomMessages.cpp
 * (upstream/brawlonline.net at upstream.lock). Peak+ plays a room's 1v1 games: two players in slots
 * 1 and 2, no Teams, no set; the room CSS's other requests are passed on as Brawl Online's are.
 */
#include <string.h>
#include "rooms.h"
#include "json.h"
#include "online.h"
#include "ppw_net.h"
#ifdef _WIN32
#include <stdio.h>
#else
int sprintf(char *out, const char *fmt, ...); /* the game's (MSL) on the Wii */
#endif

#define PENDING_TIMEOUT_MS 20000 /* RO:72 */
#define ERROR_SHOWN_MS 5000      /* RO:73 */
#define AWAY_LEAVE_MS 5000       /* RO:75 */
#define AWAY_LEAVE_BUSY_MS 30000
#define READY_RETRY_MS 1000      /* RO:81 */
#define READY_REFUSED_MS 3000
#define PICK_SETTLE_MS 250       /* RO:85 */
#define MAX_PICKED_STOCKS 99

/* LOCAL.screen (ppom.h Screen, Rooms.h:41-51) */
enum { SCREEN_MENUS = 1, SCREEN_ONLINE_CSS = 2, SCREEN_ROOM = 3, SCREEN_ONLINE_BUSY = 4, SCREEN_OFFLINE = 6 };

static const char TEXT_LOST[] = "Lost the connection to the server.";
static const char TEXT_NOT_FOUND[] = "Room not found.";
static const char ROOM_CODE_ALPHABET[] = "BCDFGHJKLMNPQRSTVWXZ"; /* RoomMessages.h:26 */

static struct {
	RoomsLogFn log;
	int phase;
	int pending;              /* ROOM_OP_CREATE / ROOM_OP_JOIN waiting for the server, else 0 */
	uint8_t pending_public;
	char pending_code[8];
	int pending_sent;
	uint32_t pending_since;
	int have_view;
	RoomView view;
	char error[ROOM_TEXT_MAX * 2];
	int error_timed;
	uint32_t error_until;
	uint32_t serial;
	char shown[100];
	uint32_t game;            /* the room's next game for this machine (RO s.game) */
	char game_room[8];
	uint8_t pickers;
	uint8_t back_wins[ROOM_SLOTS]; /* RO back_wins: wins sent with room-back until room-state settles */
	int game_active;
	uint8_t team;
	int start_due;
	RoomStart start;
	/* the game's lock-in (RO SetLocalLock) */
	int lock_ready;
	uint8_t lock_game, lock_char, lock_costume, lock_stocks;
	uint32_t pick_changed;
	uint32_t next_ready;
	int next_ready_set;
	uint8_t screen;
	uint32_t away_since;
	int away;
	int was_up;
} r;

static void say(const char *line)
{
	char out[300];
	if (!r.log)
		return;
	sprintf(out, "rooms: %.280s", line);
	r.log(out);
}

static void copy(char *dst, const char *src, uint32_t cap)
{
	uint32_t n = 0;
	while (src && src[n] && n + 1 < cap) {
		dst[n] = src[n];
		++n;
	}
	dst[n] = '\0';
}

static void set_error(const char *text, int timed, uint32_t shown_ms, uint32_t now)
{
	copy(r.error, text, sizeof(r.error));
	r.error_timed = timed;
	r.error_until = now + shown_ms;
	++r.serial;
}

static void clear_room(void)
{
	r.have_view = 0;
	memset(r.back_wins, 0, sizeof(r.back_wins));
	r.phase = ROOM_NONE;
	r.team = 0xFF;
	++r.serial;
}

/* RO RestartAway: the game away from the room CSS (menus, another CSS, offline) counts from now */
static void restart_away(uint32_t now)
{
	r.away = r.screen == SCREEN_MENUS || r.screen == SCREEN_ONLINE_CSS || r.screen == SCREEN_ONLINE_BUSY ||
		 r.screen == SCREEN_OFFLINE;
	r.away_since = now;
}

/* RO Send: one request, if the connection is up */
static void send(const char *json)
{
	if (online_send(json, (uint32_t)strlen(json)) == 0)
		say(json);
}

/* RM NormalizeLetters: 4 letters of the 20 (ASCII or full width typed), upper case */
static int normalize_code(const char *typed, char *out)
{
	uint32_t n = 0;
	for (; *typed; ++typed) {
		char c = *typed;
		if (c >= 'a' && c <= 'z')
			c = (char)(c - 'a' + 'A');
		const char *a = ROOM_CODE_ALPHABET;
		while (*a && *a != c)
			++a;
		if (!*a || n >= 4)
			return -1;
		out[n++] = c;
	}
	out[n] = 0;
	return n == 4 ? 0 : -1;
}

void rooms_init(RoomsLogFn log)
{
	memset(&r, 0, sizeof(r));
	r.log = log;
	r.game = 1;
	r.team = 0xFF;
	r.lock_char = 0xFF;
}

/* ---- the server's messages (RM ParseMessage, RO Handle) */

static int flag(JsonSpan o, const char *key)
{
	JsonSpan v;
	int b = 0;
	return json_get(o, key, &v) == 0 && json_bool(v, &b) == 0 && b;
}

static int number(JsonSpan o, const char *key, uint32_t max, uint32_t *out)
{
	JsonSpan v;
	return json_get(o, key, &v) == 0 && !json_is_null(v) && json_u32(v, out) == 0 && *out <= max ? 0 : -1;
}

static void text(JsonSpan o, const char *key, char *out, uint32_t cap)
{
	JsonSpan v;
	out[0] = 0;
	if (json_get(o, key, &v) == 0 && json_string(v, out, cap) != 0)
		out[0] = 0;
}

/* RM's room-state (validated as RM:440-700 does, the fields a 1v1 room CSS shows) */
static int parse_view(JsonSpan o, RoomView *v)
{
	JsonSpan slots, e, p, x;
	char word[24];
	uint32_t n, i;
	memset(v, 0, sizeof(*v));
	text(o, "code", v->code, sizeof(v->code));
	if (normalize_code(v->code, v->code) != 0)
		return -1;
	v->is_public = (uint8_t)flag(o, "public");
	v->friends = (uint8_t)flag(o, "friends");
	v->invite = (uint8_t)flag(o, "invite");
	v->teams = (uint8_t)flag(o, "teams");
	v->team_colors = (uint8_t)flag(o, "teamColors");
	v->random_teams = (uint8_t)flag(o, "randomTeams");
	text(o, "kind", word, sizeof(word));
	v->twos = strcmp(word, "twos") == 0;
	text(o, "mode", word, sizeof(word));
	v->mode = strcmp(word, "ffa") == 0 ? RM_FFA : strcmp(word, "teams") == 0 ? RM_TEAMS : RM_1V1;
	text(o, "status", word, sizeof(word));
	v->status = strcmp(word, "starting") == 0 ? RS_STARTING : strcmp(word, "in-game") == 0 ? RS_IN_GAME
		    : strcmp(word, "searching") == 0 ? RS_SEARCHING : RS_WAITING;
	if (number(o, "you", ROOM_SLOTS, &n) != 0 || n < 1)
		return -1;
	v->you = (uint8_t)n;
	v->host = number(o, "host", ROOM_SLOTS, &n) == 0 && n >= 1 ? (uint8_t)n : 0;
	if (number(o, "pickers", 0x0F, &n) == 0) {
		v->has_pickers = 1;
		v->pickers = (uint8_t)n;
	}
	text(o, "statusText", v->status_text, sizeof(v->status_text));
	if (json_get(o, "set", &x) == 0 && !json_is_null(x))
		v->set_on = 1;
	if (json_get(o, "ruleset", &x) == 0 && !json_is_null(x)) {
		JsonSpan st, a, id;
		char name[96];
		if (number(x, "bestOf", 7, &n) == 0) {
			v->best_of = (uint8_t)n;
			v->set_on = n > 0;
		}
		text(x, "stageChoice", word, sizeof(word));
		v->strikes = strcmp(word, "strike") == 0;
		/* RM:536-541 and GB's RoomPlay: an unknown choice is loser picks */
		v->choice = (uint8_t)(v->strikes ? 1 : strcmp(word, "random") == 0 ? 2 : strcmp(word, "loser-picks-list") == 0 ? 3
				      : strcmp(word, "anyone-picks") == 0 ? 4 : 0);
		/* the code as NormalizeRulesetCode leaves it: letters, upper case, at most 6 */
		text(x, "code", name, sizeof(name));
		for (i = n = 0; name[i] && n < 6; ++i) {
			const char c = name[i] >= 'a' && name[i] <= 'z' ? (char)(name[i] - 32) : name[i];
			if (c >= 'A' && c <= 'Z')
				v->rs_code[n++] = c;
		}
		/* the name as GB WriteUtf8Name: control characters as '?', at most 31 bytes, no character cut */
		text(x, "name", name, sizeof(name));
		for (i = n = 0; name[i] && n < sizeof(v->rs_name) - 1; ++i)
			v->rs_name[n++] = (unsigned char)name[i] < 0x20 || name[i] == 0x7F ? '?' : name[i];
		while (n > 0 && name[n] && ((unsigned char)name[n] & 0xC0) == 0x80)
			--n; /* the cut fell inside a character: drop its first bytes too */
		v->rs_name[n] = 0;
		v->custom = !v->rs_code[0] && strcmp(v->rs_name, "P+ default") != 0;
		if (json_get(x, "stages", &st) == 0 && !json_is_null(st)) {
			int half;
			for (half = 0; half < 2; ++half) {
				if (json_get(st, half ? "counterpicks" : "starters", &a) != 0)
					continue;
				for (i = 0; json_item(a, i, &id) == 0; ++i) {
					if (json_u32(id, &n) == 0 && n >= 1 && n <= 0xFF)
						v->stages[half * 32 + n / 8] |= (uint8_t)(1u << (n % 8));
				}
			}
		}
		if (json_get(x, "strikes", &a) == 0 && a.n > 0 && a.p[0] == '[') {
			for (i = 0; json_item(a, i, &id) == 0; ++i) {
				if (json_u32(id, &n) != 0 || n < 1 || n > 0xFF || i >= sizeof(v->strike_turns)) {
					v->strike_count = 0;
					break;
				}
				v->strike_turns[v->strike_count++] = (uint8_t)n;
			}
		}
		/* RM:571-573: MAX_BANS = 3 */
		v->bans = number(x, "bans", 3, &n) == 0 ? (uint8_t)n : 0;
		v->dsr = (uint8_t)flag(x, "dsr");
		v->alternate_stages = (uint8_t)flag(x, "alternateStages");
		v->has_ruleset = 1;
	}
	/* the room's match rules: shown on the room CSS's RULES page (unusable ones are left out) */
	{
		char err[96];
		if (mm_parse_rules(o, &v->rules, err, sizeof(err)) != 0)
			memset(&v->rules, 0, sizeof(v->rules));
	}
	if (json_get(o, "slots", &slots) != 0)
		return -1;
	for (i = 0; json_item(slots, i, &e) == 0; ++i) {
		RoomSlot *sl;
		if (number(e, "slot", ROOM_SLOTS, &n) != 0 || n < 1)
			return -1;
		sl = &v->slots[n - 1];
		sl->open = (uint8_t)flag(e, "open");
		sl->host = (uint8_t)flag(e, "host");
		sl->team = sl->character = 0xFF;
		if (json_get(e, "player", &p) != 0 || json_is_null(p))
			continue;
		sl->taken = 1;
		text(p, "displayName", sl->name, sizeof(sl->name));
		text(p, "connectCode", sl->code, sizeof(sl->code));
		sl->ready = (uint8_t)flag(p, "ready");
		sl->in_game = (uint8_t)flag(p, "inGame");
		sl->sitting_out = (uint8_t)flag(p, "sittingOut");
		sl->watching = (uint8_t)flag(p, "watching");
		if (json_get(p, "sittingOut", &x) == 0)
			v->sit_out_known = 1;
		if (number(p, "team", 2, &n) == 0)
			sl->team = (uint8_t)n;
		if (number(p, "character", 255, &n) == 0) {
			sl->character = (uint8_t)n;
			sl->costume = number(p, "costume", 255, &n) == 0 ? (uint8_t)n : 0;
		}
		sl->stocks = number(p, "stocks", MAX_PICKED_STOCKS, &n) == 0 ? (uint8_t)n : 0;
		sl->wins = number(p, "wins", 0xFFFFFF, &n) == 0 ? (uint8_t)(n > 255 ? 255 : n) : 0;
	}
	if (!v->slots[v->you - 1].taken)
		return -1;
	return 0;
}

int rooms_handle(const char *msg_text, uint32_t len)
{
	JsonSpan o = {msg_text, len};
	char type[24], line[200], code[8], word[ROOM_TEXT_MAX * 2];
	const uint32_t now = ppw_time_ms();
	text(o, "type", type, sizeof(type));
	if (memcmp(type, "room-", 5) != 0)
		return 0;
	if (strcmp(type, "room-state") == 0) {
		RoomView v;
		int new_room;
		if (parse_view(o, &v) != 0) {
			say("invalid room-state");
			return 1;
		}
		new_room = !r.have_view || strcmp(r.view.code, v.code) != 0;
		r.view = v;
		r.have_view = 1;
		if (new_room || v.status != RS_IN_GAME)
			memset(r.back_wins, 0, sizeof(r.back_wins));
		r.phase = ROOM_IN;
		r.team = v.slots[v.you - 1].team;
		if (r.pending) {
			r.pending = 0;
			r.error[0] = 0;
		}
		if (new_room) {
			/* RO:539-556: a new room's games start over, its count too unless it is the same room */
			r.pickers = 0;
			if (strcmp(v.code, r.game_room) != 0) {
				r.game = 1;
				copy(r.game_room, v.code, sizeof(r.game_room));
			}
			restart_away(now);
			sprintf(line, "in room %s (slot %u, host %u)", v.code, v.you, v.host);
			say(line);
		}
		/* the server's ready is the truth: a send is due only if it differs from the game's */
		if (!r.next_ready_set || (int32_t)(r.next_ready - (now + 100)) > 0)
			r.next_ready = now + 100;
		r.next_ready_set = 1;
		++r.serial;
	} else if (strcmp(type, "room-error") == 0) {
		char op[24];
		text(o, "op", op, sizeof(op));
		text(o, "error", word, sizeof(word));
		sprintf(line, "room-error %s: %.120s", op, word);
		say(line);
		if (strcmp(op, "room-create") == 0 || strcmp(op, "room-join") == 0) {
			r.pending = 0;
			r.phase = r.have_view ? ROOM_IN : ROOM_NONE;
		}
		if (strcmp(op, "room-ready") == 0) {
			r.next_ready = now + READY_REFUSED_MS;
			r.next_ready_set = 1;
		}
		set_error(word[0] ? word : "The server refused it.", 1, ERROR_SHOWN_MS, now);
	} else if (strcmp(type, "room-left") == 0) {
		text(o, "code", code, sizeof(code));
		text(o, "reason", word, sizeof(word));
		sprintf(line, "room-left %s%s%.100s", code, word[0] ? ": " : "", word);
		say(line);
		if (r.have_view && (!code[0] || strcmp(code, r.view.code) == 0)) {
			clear_room();
			if (word[0])
				set_error(word, 0, 0, now);
		}
	} else if (strcmp(type, "room-start") == 0) {
		JsonSpan ps, e;
		uint32_t n, i;
		RoomStart st;
		memset(&st, 0, sizeof(st));
		text(o, "code", st.code, sizeof(st.code));
		text(o, "matchId", st.match_id, sizeof(st.match_id));
		sprintf(line, "room-start %s %s", st.code, st.match_id);
		say(line);
		if (!r.have_view || r.phase != ROOM_IN || strcmp(st.code, r.view.code) != 0 || !st.match_id[0]) {
			say("room-start for another room: ignored");
			return 1;
		}
		if (r.game_active) {
			say("room-start while a room game runs: ignored");
			return 1;
		}
		if (json_get(o, "players", &ps) == 0 && !json_is_null(ps)) {
			for (i = 0; json_item(ps, i, &e) == 0; ++i) {
				if (json_u32(e, &n) == 0 && n >= 1 && n <= ROOM_SLOTS)
					st.players |= (uint8_t)(1u << (n - 1));
			}
			/* RO:629-636: sitting this game out: no ticket */
			if (!(st.players & (1u << (r.view.you - 1)))) {
				say("room-start: sitting this game out");
				return 1;
			}
		}
		st.host = number(o, "host", ROOM_SLOTS, &n) == 0 && n >= 1 ? (uint8_t)n : r.view.host;
		st.pickers = number(o, "pickers", 0x0F, &n) == 0 ? (uint8_t)n : r.view.has_pickers ? r.view.pickers : r.pickers;
		r.start = st;
		r.start_due = 1;
		r.game_active = 1;
		++r.serial;
	} else if (strcmp(type, "room-unreachable") == 0) {
		say("room-unreachable: two players of the room's game could not connect");
	}
	return 1;
}

/* ---- the room CSS's requests (GB RoomResponse, RO Submit) */

int rooms_submit(uint8_t op, uint8_t arg, uint8_t arg2, const char *typed)
{
	char json[160];
	const uint32_t now = ppw_time_ms();
	if (op == ROOM_OP_POLL)
		return 0;
	r.error[0] = 0;
	++r.serial;
	switch (op) {
	case ROOM_OP_CREATE:
		if (arg == 2) {
			set_error("Peak+ plays 1v1 rooms only.", 0, 0, now);
			return -1;
		}
		r.pending = ROOM_OP_CREATE;
		r.pending_public = arg == 1;
		break;
	case ROOM_OP_JOIN:
		if (normalize_code(typed, r.pending_code) != 0) {
			set_error(TEXT_NOT_FOUND, 0, 0, now);
			return 0;
		}
		r.pending = ROOM_OP_JOIN;
		break;
	case ROOM_OP_LEAVE:
		r.pending = 0;
		if (r.have_view)
			send("{\"type\":\"room-leave\"}");
		clear_room();
		say("the game leaves the room");
		return 0;
	case ROOM_OP_TEAMS:
		if (arg != 0) {
			set_error("Peak+ plays 1v1 rooms without teams.", 1, ERROR_SHOWN_MS, now);
			return -1;
		}
		copy(json, "{\"type\":\"room-teams\",\"on\":false,\"colors\":false}", sizeof(json));
		goto pass_on;
	case ROOM_OP_SLOT:
		if (arg >= ROOM_SLOTS)
			return -1;
		sprintf(json, "{\"type\":\"room-slot\",\"slot\":%u,\"open\":%s}", arg + 1u, arg2 ? "true" : "false");
		goto pass_on;
	case ROOM_OP_PUBLIC:
		if (arg > 3)
			return -1;
		sprintf(json, "{\"type\":\"room-public\",\"public\":%s%s}", arg == 1 ? "true" : "false",
			arg == 3 ? ",\"invite\":true" : arg == 2 ? ",\"friends\":true" : "");
		goto pass_on;
	case ROOM_OP_TEAM:
		if (arg > 2)
			return -1;
		sprintf(json, "{\"type\":\"room-team\",\"team\":%u}", arg);
		goto pass_on;
	case ROOM_OP_SIT_OUT:
		if (arg >= ROOM_SLOTS)
			return -1;
		sprintf(json, "{\"type\":\"room-sit-out\",\"slot\":%u,\"sitOut\":%s}", arg + 1u, arg2 ? "true" : "false");
		goto pass_on;
	default:
		/* the RULES menu's edits, sets, rulesets and stage lists: not in this build */
		set_error("Peak+ can't change a room's rules yet.", 1, ERROR_SHOWN_MS, now);
		return -1;
	}
	r.pending_sent = 0;
	r.pending_since = now;
	if (r.phase != ROOM_IN)
		r.phase = ROOM_JOINING;
	return 0;
pass_on:
	if (!r.have_view || online_state() != ONLINE_UP) {
		set_error("You are not in a room.", 1, ERROR_SHOWN_MS, now);
		return 0;
	}
	send(json);
	return 0;
}

/* RO Line */
static const char *line_of(uint32_t now, int *error, char *buf)
{
	*error = 0;
	if (r.error[0] && (!(r.error_timed && r.phase == ROOM_IN) || (int32_t)(now - r.error_until) < 0)) {
		*error = 1;
		return r.error;
	}
	if (r.phase == ROOM_JOINING && r.pending) {
		const int up = online_state() == ONLINE_UP && r.pending_sent;
		if (r.pending == ROOM_OP_CREATE)
			return up ? "Creating a room" : "Connecting to the server";
		sprintf(buf, "%s%s", up ? "Joining room " : "Connecting to room ", r.pending_code);
		return buf;
	}
	if (r.phase == ROOM_IN && r.have_view)
		return r.view.status_text;
	return "";
}

void rooms_status(uint8_t *p, uint32_t now)
{
	char buf[48], shown[100];
	int error, i;
	const char *t = line_of(now, &error, buf);
	sprintf(shown, "%.96s%c", t, error ? 1 : 2);
	if (strcmp(shown, r.shown) != 0) {
		copy(r.shown, shown, sizeof(r.shown));
		++r.serial;
	}
	p[0] = (uint8_t)r.phase;
	p[1] = (uint8_t)error;
	p[2] = r.have_view ? (uint8_t)(r.view.you - 1) : 0xFF;
	p[3] = 0;
	p[4] = (uint8_t)(r.serial >> 24);
	p[5] = (uint8_t)(r.serial >> 16);
	p[6] = (uint8_t)(r.serial >> 8);
	p[7] = (uint8_t)r.serial;
	/* UTF-8 into UTF-16BE ('?' outside ASCII), at most 63 units and the NUL */
	for (i = 0; t[i] && i < ROOM_TEXT_MAX - 1; ++i) {
		const unsigned char c = (unsigned char)t[i];
		p[8 + 2 * i] = 0;
		p[9 + 2 * i] = c < 0x80 ? c : '?';
	}
	p[8 + 2 * i] = p[9 + 2 * i] = 0;
}

/* ---- every frame (RO Thread) */

void rooms_set_lock(int ready, uint8_t game, uint8_t character, uint8_t costume, uint8_t stocks, uint32_t now)
{
	if (character != r.lock_char || costume != r.lock_costume)
		r.pick_changed = now;
	r.lock_ready = ready;
	r.lock_game = game;
	r.lock_char = character;
	r.lock_costume = costume;
	r.lock_stocks = stocks;
}

/* RO:1959-2020: the lock-in -> room-ready, when it differs from what the server shows */
static void send_ready(uint32_t now)
{
	const RoomView *v = &r.view;
	const RoomSlot *me = &v->slots[v->you - 1];
	const int may = v->status == RS_WAITING || (v->status == RS_IN_GAME && !me->in_game);
	const int want_ready = r.lock_ready && r.lock_game == (uint8_t)r.game && r.lock_char != 0xFF && !me->sitting_out;
	const int placed = r.lock_game == (uint8_t)r.game && r.lock_char != 0xFF && (want_ready || v->sit_out_known);
	const int want_char = placed ? r.lock_char : -1;
	const int pick_differs = (want_char < 0 ? me->character != 0xFF : me->character != want_char || me->costume != r.lock_costume);
	const int settled = want_ready || now - r.pick_changed >= PICK_SETTLE_MS;
	const int stocks = want_ready && me->stocks && r.lock_stocks >= 1 && r.lock_stocks <= MAX_PICKED_STOCKS ? r.lock_stocks : 0;
	char json[160], *o = json;
	if (!may || (int32_t)(now - r.next_ready) < 0)
		return;
	if (want_ready == me->ready && !(want_ready && stocks && stocks != me->stocks) &&
	    !(pick_differs && (want_ready || v->sit_out_known) && settled))
		return;
	o += sprintf(o, "{\"type\":\"room-ready\",\"ready\":%s", want_ready ? "true" : "false");
	if (want_char >= 0)
		o += sprintf(o, ",\"character\":%d,\"costume\":%u", want_char, r.lock_costume);
	if (stocks)
		o += sprintf(o, ",\"stocks\":%d", stocks);
	copy(o, "}", 2);
	send(json);
	r.next_ready = now + READY_RETRY_MS;
}

int rooms_step(int online_up, uint8_t screen, uint32_t now, RoomStart *start)
{
	char json[64];
	if (screen != r.screen) {
		r.screen = screen;
		restart_away(now);
	}
	/* RO OnDropped: the server took us out of any room */
	if (r.was_up && !online_up) {
		if (r.have_view || r.pending) {
			say("the connection to the server dropped: out of the room");
			r.pending = 0;
			clear_room();
			set_error(TEXT_LOST, 0, 0, now);
		}
	}
	r.was_up = online_up;
	if (r.pending && now - r.pending_since > PENDING_TIMEOUT_MS) {
		say("no answer to the create or join");
		r.pending = 0;
		r.phase = r.have_view ? ROOM_IN : ROOM_NONE;
		set_error(online_up ? "The server did not answer." : "Can't reach the server.", 0, 0, now);
	}
	if (!online_up)
		return 0;
	if (r.pending && !r.pending_sent) {
		if (r.pending == ROOM_OP_CREATE)
			sprintf(json, "{\"type\":\"room-create\",\"public\":%s,\"remembered\":true}", r.pending_public ? "true" : "false");
		else
			sprintf(json, "{\"type\":\"room-join\",\"code\":\"%s\"}", r.pending_code);
		send(json);
		r.pending_sent = 1;
		++r.serial;
	}
	if (r.phase == ROOM_IN && r.have_view && !r.game_active)
		send_ready(now);
	/* RO:2041-2050: the game away from the room CSS too long leaves the room */
	if (r.phase == ROOM_IN && r.have_view && !r.game_active && r.away &&
	    now - r.away_since > (r.screen == SCREEN_ONLINE_BUSY ? AWAY_LEAVE_BUSY_MS : AWAY_LEAVE_MS)) {
		say("the game left the room CSS: leaving the room");
		send("{\"type\":\"room-leave\"}");
		clear_room();
	}
	if (r.start_due) {
		r.start_due = 0;
		*start = r.start;
		return 1;
	}
	return 0;
}

void rooms_game_end(int played, const char *error, int pickers, const uint8_t *wins, int back, uint32_t now)
{
	char json[120], line[200], *o = json;
	if (!r.game_active)
		return;
	r.game_active = 0;
	restart_away(now);
	r.game += 1;
	if ((r.game & 0xFF) == 0)  /* the lock-in carries the number in a byte; 0 is none */
		++r.game;
	if (pickers >= 0)
		r.pickers = (uint8_t)(pickers & 0x0F);
	memset(r.back_wins, 0, sizeof(r.back_wins));
	if (back && r.have_view) {
		o += sprintf(o, "{\"type\":\"room-back\",\"pickers\":%u", r.pickers);
		if (wins) {
			memcpy(r.back_wins, wins, sizeof(r.back_wins));
			o += sprintf(o, ",\"wins\":[%u,%u,%u,%u]", wins[0], wins[1], wins[2], wins[3]);
		}
		copy(o, "}", 2);
		send(json);
	}
	if (error && error[0])
		set_error(error, 1, ERROR_SHOWN_MS, now);
	++r.serial;
	sprintf(line, "room game %s (%.100s); next game %u, pickers 0x%x", played ? "over" : "failed",
		error && error[0] ? error : "ok", r.game, r.pickers);
	say(line);
}

void rooms_set_error(const char *text_shown, uint32_t shown_ms, uint32_t now) { set_error(text_shown, 1, shown_ms, now); }

int rooms_phase(void) { return r.phase; }
const RoomView *rooms_view(void) { return r.phase == ROOM_IN && r.have_view ? &r.view : 0; }
uint32_t rooms_game(void) { return r.game; }
uint8_t rooms_pickers(void) { return r.have_view && r.view.has_pickers ? r.view.pickers : r.pickers; }
int rooms_game_active(void) { return r.game_active; }
uint8_t rooms_team(void) { return r.team; }
const uint8_t *rooms_unsettled_wins(void) { return r.back_wins; }
