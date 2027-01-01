/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 */
#include <string.h>
#include "bo_control.h"
#include "../json.h"

#define CONTROL_MAX 16384

/* ---- Writing, as picojson serializes ---- */

static void ch(JsonOut *o, char c)
{
	char t[2] = {c, 0};
	jo_raw(o, t);
}

/* picojson's serialize_str */
static void str(JsonOut *o, const char *s)
{
	static const char hex[] = "0123456789abcdef";
	ch(o, '"');
	for (; *s; ++s) {
		unsigned char c = (unsigned char)*s;
		switch (c) {
		case '"': jo_raw(o, "\\\""); break;
		case '\\': jo_raw(o, "\\\\"); break;
		case '/': jo_raw(o, "\\/"); break;
		case '\b': jo_raw(o, "\\b"); break;
		case '\f': jo_raw(o, "\\f"); break;
		case '\n': jo_raw(o, "\\n"); break;
		case '\r': jo_raw(o, "\\r"); break;
		case '\t': jo_raw(o, "\\t"); break;
		default:
			if (c < 0x20 || c == 0x7F) {
				jo_raw(o, "\\u00");
				ch(o, hex[c >> 4]);
				ch(o, hex[c & 15]);
			} else {
				ch(o, (char)c);
			}
		}
	}
	ch(o, '"');
}

static void hexs(JsonOut *o, const uint8_t *b, uint32_t n)
{
	static const char hex[] = "0123456789abcdef";
	uint32_t i;
	ch(o, '"');
	for (i = 0; i < n; ++i) {
		ch(o, hex[b[i] >> 4]);
		ch(o, hex[b[i] & 15]);
	}
	ch(o, '"');
}

static void key(JsonOut *o, const char *k, int *first)
{
	jo_key(o, k, *first);
	*first = 0;
}

static void kbool(JsonOut *o, const char *k, int v, int *first)
{
	key(o, k, first);
	jo_raw(o, v ? "true" : "false");
}

static void knum(JsonOut *o, const char *k, uint32_t v, int *first)
{
	key(o, k, first);
	jo_u32(o, v);
}

static void kstr(JsonOut *o, const char *k, const char *v, int *first)
{
	key(o, k, first);
	str(o, v);
}

static void khex(JsonOut *o, const char *k, const uint8_t *b, uint32_t n, int *first)
{
	key(o, k, first);
	hexs(o, b, n);
}

static void i32(JsonOut *o, int32_t v)
{
	if (v < 0) {
		ch(o, '-');
		jo_u32(o, (uint32_t)(-v));
	} else {
		jo_u32(o, (uint32_t)v);
	}
}

static void nums(JsonOut *o, const uint32_t *v, uint32_t n)
{
	uint32_t i;
	ch(o, '[');
	for (i = 0; i < n; ++i) {
		if (i)
			ch(o, ',');
		jo_u32(o, v[i]);
	}
	ch(o, ']');
}

static uint8_t asl_low(uint16_t asl)
{
	return (uint8_t)asl;
}

static uint8_t asl_high(uint16_t asl)
{
	return (asl & 0x80) ? 0 : (uint8_t)((asl >> 8) & 0x1F);
}

static uint32_t done(JsonOut *o)
{
	return o->overflow ? 0 : o->len;
}

/* LockJson */
static void lock_json(JsonOut *o, const BoLock *l)
{
	int first = 1;
	ch(o, '{');
	knum(o, "asl", asl_low(l->asl), &first);
	if (l->asl_high)
		knum(o, "aslh", asl_high(l->asl), &first);
	knum(o, "costume", l->costume, &first);
	knum(o, "css", l->css, &first);
	knum(o, "game", l->game, &first);
	knum(o, "kind", l->kind, &first);
	khex(o, "pv", l->pv, BO_PORT_VALUES_SIZE, &first);
	kbool(o, "ready", l->ready, &first);
	knum(o, "stage", l->stage, &first);
	knum(o, "team", l->team, &first);
	ch(o, '}');
}

/* SetupJson (without "px") */
static void setup_json(JsonOut *o, const BoMatchSetup *st)
{
	int first = 1, short_form = 1, port, any = 0;
	ch(o, '{');
	knum(o, "asl", asl_low(st->asl), &first);
	if (asl_high(st->asl))
		knum(o, "aslh", asl_high(st->asl), &first);
	knum(o, "game", st->game, &first);
	for (port = 0; port < 4; ++port) {
		const BoSetupPlayer *pl = &st->players[port];
		if (pl->present && (port >= st->num_players || pl->team != BO_NO_TEAM))
			short_form = 0;
	}
	key(o, "players", &first);
	ch(o, '[');
	for (port = 0; port < 4; ++port) {
		const BoSetupPlayer *pl = &st->players[port];
		if (!pl->present)
			continue;
		if (any++)
			ch(o, ',');
		ch(o, '[');
		jo_u32(o, pl->kind);
		ch(o, ',');
		jo_u32(o, pl->costume);
		ch(o, ',');
		hexs(o, pl->pv, BO_PORT_VALUES_SIZE);
		if (!short_form) {
			ch(o, ',');
			jo_u32(o, pl->team);
			ch(o, ',');
			jo_u32(o, (uint32_t)port);
		}
		ch(o, ']');
	}
	ch(o, ']');
	if (st->restore.valid) {
		/* the agreed frame, its checksum, per port the stocks and the damage (the float's bits),
		 * and the timer */
		const BoRestore *r = &st->restore;
		uint8_t d[16];
		uint32_t s4[4];
		int f2 = 1;
		for (port = 0; port < 4; ++port) {
			s4[port] = r->stocks[port];
			d[4 * port] = (uint8_t)(r->damage[port] >> 24);
			d[4 * port + 1] = (uint8_t)(r->damage[port] >> 16);
			d[4 * port + 2] = (uint8_t)(r->damage[port] >> 8);
			d[4 * port + 3] = (uint8_t)r->damage[port];
		}
		key(o, "rs", &first);
		ch(o, '{');
		knum(o, "c", r->checksum, &f2);
		khex(o, "d", d, 16, &f2);
		knum(o, "f", r->frame, &f2);
		key(o, "s", &f2);
		nums(o, s4, 4);
		knum(o, "t", r->frames_left, &f2);
		ch(o, '}');
	}
	knum(o, "stage", st->stage, &first);
	if (st->teams && st->team_colors)
		kbool(o, "teamColors", 1, &first);
	if (st->teams)
		kbool(o, "teams", 1, &first);
	ch(o, '}');
}

/* SyncBlockJson */
static void sync_json(JsonOut *o, const BoSync *b)
{
	int first = 1;
	ch(o, '{');
	knum(o, "app", b->app, &first);
	khex(o, "game_frame", b->game_frame, BO_GAME_FRAME_SIZE, &first);
	key(o, "rng", &first);
	nums(o, b->rng, 3);
	knum(o, "serial", b->serial, &first);
	if (b->has_start_pos) {
		key(o, "start_pos", &first);
		nums(o, b->start_pos, 4);
	}
	ch(o, '}');
}

/* The task lists: per list an array of its names */
static void tasks_json(JsonOut *o, uint32_t lists, const uint16_t *counts, const char *const *names, const char *packed)
{
	uint32_t l, k, at = 0;
	ch(o, '[');
	for (l = 0; l < lists; ++l) {
		if (l)
			ch(o, ',');
		ch(o, '[');
		for (k = 0; k < counts[l]; ++k) {
			if (k)
				ch(o, ',');
			if (names) {
				str(o, names[at++]);
			} else {
				str(o, packed);
				packed += strlen(packed) + 1;
			}
		}
		ch(o, ']');
	}
	ch(o, ']');
}

uint32_t bo_write_setp(const BoSetp *in, char *out, uint32_t cap)
{
	JsonOut o;
	int first = 1, i;
	uint32_t holds[4];

	jo_init(&o, out, cap);
	ch(&o, '{');
	kbool(&o, "gone", in->gone, &first);
	for (i = 0; i < 4; ++i)
		holds[i] = in->holds_valid ? in->holds[i] : 0;
	key(&o, "holds", &first);
	nums(&o, holds, 4);
	knum(&o, "host_slot", in->host_slot, &first);
	khex(&o, "init", in->init, BO_INIT_BLOCK_SIZE, &first);
	knum(&o, "local_slot", in->local_slot, &first);
	knum(&o, "match_index", in->match_index, &first);
	if (in->match_setup && in->match_setup->game != 0) {
		key(&o, "match_setup", &first);
		setup_json(&o, in->match_setup);
	}
	knum(&o, "ports", in->ports, &first);
	knum(&o, "seed", in->seed, &first);
	khex(&o, "session", in->session, in->session_len, &first);
	{
		/* "%016x", not hex bytes: the same text for a big-endian u64 */
		static const char hex[] = "0123456789abcdef";
		char t[17];
		for (i = 0; i < 16; ++i)
			t[i] = hex[(in->setup_hash >> (60 - 4 * i)) & 15];
		t[16] = 0;
		kstr(&o, "setup_hash", t, &first);
	}
	khex(&o, "setup_key", in->setup_key, in->setup_key_len, &first);
	knum(&o, "sim", in->sim, &first);
	knum(&o, "start_frame", in->start_frame, &first);
	key(&o, "sync", &first);
	sync_json(&o, in->sync);
	kbool(&o, "sync_task_order", in->sync_task_order, &first);
	key(&o, "tasks", &first);
	tasks_json(&o, in->task_lists, in->task_counts, 0, in->task_packed);
	knum(&o, "v", 1, &first);
	ch(&o, '}');
	return done(&o);
}

uint32_t bo_write_state(const BoState *st, char *out, uint32_t cap)
{
	JsonOut o;
	int first = 1;
	const int barrier_sync = st->host && st->sync;

	jo_init(&o, out, cap);
	ch(&o, '{');
	kbool(&o, "applied", st->applied, &first);
	kbool(&o, "at_s", st->at_s, &first);
	kbool(&o, "at_start", st->at_start, &first);
	kbool(&o, "behind", st->behind, &first);
	if (barrier_sync && st->holds_valid && st->cd_ahead)
		knum(&o, "cd_ahead", st->cd_ahead, &first);
	if (st->at_s && st->cdl)
		knum(&o, "cdl", 1, &first);
	if (st->dsr) {
		int f2 = 1;
		uint32_t i;
		key(&o, "dsr", &first);
		ch(&o, '{');
		key(&o, "crc", &f2);
		ch(&o, '"');
		for (i = 0; i < st->dsr_n; ++i) {
			static const char hex[] = "0123456789abcdef";
			int sh;
			for (sh = 28; sh >= 0; sh -= 4)
				ch(&o, hex[(st->dsr_crcs[i] >> sh) & 15]);
		}
		ch(&o, '"');
		knum(&o, "from", st->dsr_from, &f2);
		knum(&o, "m", st->dsr_match, &f2);
		ch(&o, '}');
	}
	kstr(&o, "game", st->game_id, &first);
	knum(&o, "gb", 1, &first);
	kbool(&o, "go", st->go, &first);
	if (st->at_s) {
		knum(&o, "hold", st->hold, &first);
		kbool(&o, "hold_after", 1, &first);
	}
	if (barrier_sync && st->holds_valid) {
		uint32_t h[4] = {st->holds[0], st->holds[1], st->holds[2], st->holds[3]};
		key(&o, "holds", &first);
		nums(&o, h, 4);
		if (st->holds_until)
			knum(&o, "holds_until", st->holds_until, &first);
	}
	kbool(&o, "host", st->host, &first);
	if (st->host && st->init_block) {
		khex(&o, "init", st->init_block, BO_INIT_BLOCK_SIZE, &first);
		knum(&o, "init_match", st->init_match, &first);
	}
	key(&o, "lock", &first);
	lock_json(&o, &st->lock);
	knum(&o, "match", st->match, &first);
	if (st->host && st->match_setup && st->match_setup->game != 0) {
		key(&o, "match_setup", &first);
		setup_json(&o, st->match_setup);
	}
	kstr(&o, "name", st->name, &first);
	if (barrier_sync)
		knum(&o, "ports", st->ports, &first);
	if (st->wii)
		knum(&o, "pw", st->wii, &first);
	if (st->sss_cursor.on) {
		const BoSssCursor *c = &st->sss_cursor;
		key(&o, "sc", &first);
		ch(&o, '[');
		jo_u32(&o, c->page);
		ch(&o, ',');
		i32(&o, c->x);
		ch(&o, ',');
		i32(&o, c->y);
		ch(&o, ',');
		jo_u32(&o, c->turns);
		ch(&o, ']');
	}
	if (st->host && st->have_seed)
		knum(&o, "seed", st->seed, &first);
	key(&o, "sel", &first);
	jo_raw(&o, "{}");
	{
		uint8_t h[8];
		int i;
		for (i = 0; i < 8; ++i)
			h[i] = (uint8_t)(st->setup_hash >> (56 - 8 * i));
		khex(&o, "setup", h, 8, &first);
	}
	if (st->at_s && st->setup_key && st->setup_key_len) {
		knum(&o, "setup_cv", st->setup_cv, &first);
		khex(&o, "setup_key", st->setup_key, st->setup_key_len, &first);
		knum(&o, "setup_start", st->setup_start, &first);
	}
	if (st->suggestions)
		knum(&o, "sg", 1, &first);
	knum(&o, "slot", st->slot, &first);
	if (!st->no_sp)
		knum(&o, "sp", 1, &first);
	if (barrier_sync) {
		key(&o, "sync", &first);
		sync_json(&o, st->sync);
	}
	kstr(&o, "t", "st", &first);
	if (barrier_sync) {
		key(&o, "tasks", &first);
		tasks_json(&o, st->task_lists, st->task_counts, st->task_names, st->task_packed);
	}
	knum(&o, "v", 1, &first);
	knum(&o, "winner", st->winner, &first);
	if (st->extra_len) {
		key(&o, "x", &first);
		jo_raw(&o, st->extra);
	}
	ch(&o, '}');
	return done(&o);
}

uint32_t bo_write_leave(uint8_t slot, const char *why, int quality_abort, char *out, uint32_t cap)
{
	JsonOut o;
	int first = 1;
	char reason[BO_LEAVE_REASON_MAX + 1];
	uint32_t i;

	/* PeerData::LeaveReason */
	for (i = 0; why && why[i] && i < BO_LEAVE_REASON_MAX; ++i)
		reason[i] = why[i] < 0x20 || why[i] > 0x7E ? '?' : why[i];
	reason[i] = 0;
	jo_init(&o, out, cap);
	ch(&o, '{');
	if (quality_abort)
		kstr(&o, "abort", "quality", &first);
	knum(&o, "slot", slot, &first);
	kstr(&o, "t", "leave", &first);
	knum(&o, "v", 1, &first);
	if (why && why[0])
		kstr(&o, "why", reason, &first);
	ch(&o, '}');
	return done(&o);
}

uint32_t bo_write_desync(uint32_t match, uint32_t frame, char *out, uint32_t cap)
{
	JsonOut o;

	jo_init(&o, out, cap);
	jo_raw(&o, "{\"t\":\"desync\",\"v\":1,\"m\":");
	jo_u32(&o, match);
	jo_raw(&o, ",\"f\":");
	jo_u32(&o, frame);
	ch(&o, '}');
	return done(&o);
}

/* CountdownRuns: [value, count, value, count, ...] */
static void runs(JsonOut *o, const uint16_t *v, uint32_t n, uint32_t stride)
{
	uint32_t i = 0, k;
	int any = 0;
	ch(o, '[');
	while (i < n) {
		for (k = i + 1; k < n && v[k * stride] == v[i * stride]; ++k)
			;
		if (any++)
			ch(o, ',');
		jo_u32(o, v[i * stride]);
		ch(o, ',');
		jo_u32(o, k - i);
		i = k;
	}
	ch(o, ']');
}

uint32_t bo_write_cd(uint32_t match, uint32_t cd_from, const uint16_t *own, uint32_t n_own,
		     const uint16_t (*agreed)[4], uint32_t n_agreed, int host, char *out, uint32_t cap)
{
	JsonOut o;
	int first = 1, port;

	jo_init(&o, out, cap);
	ch(&o, '{');
	if (host) {
		key(&o, "a", &first);
		ch(&o, '[');
		for (port = 0; port < 4; ++port) {
			if (port)
				ch(&o, ',');
			runs(&o, n_agreed ? &agreed[0][port] : 0, n_agreed, 4);
		}
		ch(&o, ']');
	}
	knum(&o, "f", cd_from, &first);
	knum(&o, "m", match, &first);
	key(&o, "o", &first);
	runs(&o, own, n_own, 1);
	kstr(&o, "t", "cd", &first);
	knum(&o, "v", 1, &first);
	ch(&o, '}');
	return done(&o);
}

/* ---- Reading ---- */

static const char *ws(const char *p, const char *end)
{
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
		++p;
	return p;
}

/* Past the value at p (a string, array, object or bare token), or 0 when it is malformed. */
static const char *skip(const char *p, const char *end)
{
	int depth = 0;
	p = ws(p, end);
	if (p >= end)
		return 0;
	if (*p != '"' && *p != '[' && *p != '{') {
		while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' &&
		       *p != '\n' && *p != '\r')
			++p;
		return p;
	}
	for (; p < end; ++p) {
		if (*p == '"') {
			for (++p; p < end && *p != '"'; ++p) {
				if (*p == '\\')
					++p;
			}
			if (p >= end)
				return 0;
			if (depth == 0)
				return p + 1;
		} else if (*p == '[' || *p == '{') {
			++depth;
		} else if (*p == ']' || *p == '}') {
			if (--depth == 0)
				return p + 1;
		}
	}
	return 0;
}

/* The next item of the array whose text continues at *p (after '[' or a previous item): 0 and the
 * item, 1 at its end, -1 if malformed. */
static int next_item(const char **p, const char *end, JsonSpan *item)
{
	const char *q = ws(*p, end), *e;
	if (q < end && *q == ',')
		q = ws(q + 1, end);
	if (q >= end)
		return -1;
	if (*q == ']') {
		*p = q + 1;
		return 1;
	}
	e = skip(q, end);
	if (!e)
		return -1;
	item->p = q;
	item->n = (uint32_t)(e - q);
	*p = e;
	return 0;
}

static int array_start(JsonSpan v, const char **p, const char **end)
{
	const char *q = ws(v.p, v.p + v.n);
	if (q >= v.p + v.n || *q != '[')
		return -1;
	*p = q + 1;
	*end = v.p + v.n;
	return 0;
}

static int get(JsonSpan obj, const char *k, JsonSpan *v)
{
	return json_get(obj, k, v);
}

/* JsonUInt(v, max) */
static int uint_max(JsonSpan obj, const char *k, uint32_t max, uint32_t *out)
{
	JsonSpan v;
	uint32_t n;
	if (get(obj, k, &v) || json_u32(v, &n) || n > max)
		return -1;
	*out = n;
	return 0;
}

/* Signed whole number in [-lim, lim] (PeerData::ParseSssCursor x/y). */
static int s16_range(JsonSpan v, int16_t lim, int16_t *out)
{
	int neg = 0;
	uint32_t n;
	if (v.n > 0 && v.p[0] == '-') {
		neg = 1;
		++v.p;
		--v.n;
	}
	if (json_u32(v, &n) || n > (uint32_t)lim)
		return -1;
	*out = (int16_t)(neg ? -(int32_t)n : (int32_t)n);
	return 0;
}

/* JsonNum(o, k, max, def) */
static uint32_t num_def(JsonSpan obj, const char *k, uint32_t max, uint32_t def)
{
	uint32_t n;
	return uint_max(obj, k, max, &n) ? def : n;
}

static uint8_t bool_or_absent(JsonSpan obj, const char *k)
{
	JsonSpan v;
	int b;
	return get(obj, k, &v) || json_bool(v, &b) ? BO_ABSENT : (uint8_t)b;
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

int bo_hex(const char *hex, uint32_t n, uint8_t *out)
{
	uint32_t i;
	for (i = 0; i < n; ++i) {
		int hi = hexval(hex[2 * i]), lo = hexval(hex[2 * i + 1]);
		if (hi < 0 || lo < 0)
			return -1;
		out[i] = (uint8_t)(hi << 4 | lo);
	}
	return 0;
}

/* ParseHex(string at k, n bytes): a JSON string of exactly 2n hex digits (picojson never escapes
 * one, so the raw text between the quotes is it). */
static int hex_field(JsonSpan obj, const char *k, uint32_t n, uint8_t *out)
{
	JsonSpan v;
	if (get(obj, k, &v) || v.n != 2 * n + 2 || v.p[0] != '"' || v.p[v.n - 1] != '"')
		return -1;
	return bo_hex(v.p + 1, n, out);
}

static int valid_char_kind(uint32_t k)
{
	return k <= 0x11 || (k >= 0x13 && k <= 0x2B) || k == 0x32 || k == 0x33 || k == 0x35;
}

static int valid_costume(uint32_t c)
{
	uint32_t alt = c & 0xC0;
	return (c & ~alt) <= 0x1F && alt != 0xC0;
}

static int valid_team(uint32_t t)
{
	return t <= 2 || t == 0xFF;
}

static int valid_stage_kind(uint32_t k)
{
	if (k < 0x01 || k > 0x7F || (k >= 0x26 && k <= 0x28) || (k >= 0x34 && k <= 0x36) ||
	    (k >= 0x38 && k <= 0x3F))
		return 0;
	return 1;
}

int bo_valid_char_kind(uint32_t kind)
{
	return valid_char_kind(kind);
}

int bo_valid_stage_kind(uint32_t kind)
{
	return valid_stage_kind(kind);
}

void bo_sanitize_port_values(uint8_t pv[BO_PORT_VALUES_SIZE])
{
	pv[0] &= 0x01;
	pv[1] = 0;
	if (pv[0x39] > 99)
		pv[0x39] = 0;
	if (pv[0x3A] > 13)
		pv[0x3A] = 0;
	pv[0x3B] &= 0x01;
}

/* PortValuesFromHex */
static void port_values(JsonSpan v, uint8_t pv[BO_PORT_VALUES_SIZE])
{
	uint32_t i;
	if (v.n != 2 * BO_PORT_VALUES_SIZE + 2 || v.p[0] != '"' || bo_hex(v.p + 1, BO_PORT_VALUES_SIZE, pv)) {
		for (i = 0; i < BO_PORT_VALUES_SIZE; ++i)
			pv[i] = 0;
		return;
	}
	bo_sanitize_port_values(pv);
}

static uint16_t asl_word(uint8_t low, uint8_t high)
{
	return (low & 0x80) ? low : (uint16_t)((high & 0x1F) << 8 | low);
}

/* LockFromJson */
static void read_lock(JsonSpan o, BoLock *l)
{
	JsonSpan v;
	uint32_t high, team;
	int b;

	l->ready = !get(o, "ready", &v) && !json_bool(v, &b) && b;
	l->css = (uint8_t)num_def(o, "css", 0xFF, 0xFF);
	l->kind = (uint8_t)num_def(o, "kind", 0xFF, 0xFF);
	l->costume = (uint8_t)num_def(o, "costume", 0xFF, 0);
	l->stage = (uint16_t)num_def(o, "stage", 0xFFFF, BO_NO_STAGE);
	l->asl_high = !uint_max(o, "aslh", 0xFF, &high);
	l->asl = asl_word((uint8_t)num_def(o, "asl", 0xFF, 0), l->asl_high ? (uint8_t)high : 0);
	l->game = num_def(o, "game", 0xFFFFFFFF, 0);
	v.p = "";
	v.n = 0;
	get(o, "pv", &v);
	port_values(v, l->pv);
	l->team = !uint_max(o, "team", 0xFF, &team) && valid_team(team) ? (uint8_t)team : BO_NO_TEAM;
	if (!valid_char_kind(l->kind) || !valid_costume(l->costume)) {
		l->ready = 0;
		l->kind = 0xFF;
		l->costume = 0;
	}
	if (l->stage != BO_NO_STAGE && l->stage != BO_STAGE_PENDING && !valid_stage_kind(l->stage)) {
		l->stage = BO_NO_STAGE;
		l->asl = 0;
	}
}

/* RestoreFromJson: every value in the range the game can play, else -1 (the setup is refused) */
static int read_restore(JsonSpan o, BoRestore *r)
{
	JsonSpan v, item;
	const char *it, *end;
	uint8_t d[16];
	uint32_t n, port;
	if (*o.p != '{' || uint_max(o, "f", 0x7FFFFFFF, &r->frame) || uint_max(o, "c", 0xFFFFFFFF, &r->checksum) ||
	    uint_max(o, "t", BO_RESTORE_FRAMES_MAX, &r->frames_left) || get(o, "s", &v) || array_start(v, &it, &end) ||
	    hex_field(o, "d", 16, d))
		return -1;
	for (port = 0; port < 4; ++port) {
		const uint32_t bits = (uint32_t)d[4 * port] << 24 | (uint32_t)d[4 * port + 1] << 16 |
				      (uint32_t)d[4 * port + 2] << 8 | d[4 * port + 3];
		/* d >= 0.0f && d <= 999.0f: -0 too, no NaN */
		if (next_item(&it, end, &item) || json_u32(item, &n) || n > BO_RESTORE_STOCKS_MAX ||
		    (bits > BO_RESTORE_DAMAGE_MAX && bits != 0x80000000u))
			return -1;
		r->stocks[port] = (uint8_t)n;
		r->damage[port] = bits;
	}
	if (next_item(&it, end, &item) != 1)
		return -1;
	r->valid = 1;
	return 0;
}

/* SetupFromJson; a setup with "px" (special-mode picks) is refused: the Wii plays none, and none
 * comes in Direct, Unranked or Ranked (see bo_control.h). */
static int read_setup(JsonSpan o, BoMatchSetup *st)
{
	JsonSpan players, p, v;
	const char *it, *end;
	uint32_t index = 0, kind, costume, team, port, n;
	int b, r, present = 0, two = 0;
	uint8_t first_team = BO_NO_TEAM;

	memset(st, 0, sizeof(*st));
	st->game = num_def(o, "game", 0xFFFFFFFF, 0);
	st->stage = (uint16_t)num_def(o, "stage", 0xFFFF, BO_NO_STAGE);
	st->asl = asl_word((uint8_t)num_def(o, "asl", 0xFF, 0), (uint8_t)num_def(o, "aslh", 0xFF, 0));
	if (st->game == 0 || !valid_stage_kind(st->stage) || get(o, "players", &players) ||
	    array_start(players, &it, &end) || !get(o, "px", &v) ||
	    (!get(o, "rs", &v) && read_restore(v, &st->restore)))
		return -1;
	st->teams = !get(o, "teams", &v) && !json_bool(v, &b) && b;
	st->team_colors = st->teams && !get(o, "teamColors", &v) && !json_bool(v, &b) && b;
	while ((r = next_item(&it, end, &p)) == 0) {
		JsonSpan e[5];
		const char *pi, *pend;
		BoSetupPlayer *pl;
		if (index >= 4 || array_start(p, &pi, &pend))
			return -1;
		for (n = 0; n < 6 && (r = next_item(&pi, pend, &e[n < 5 ? n : 4])) == 0; ++n)
			;
		if (r < 0 || n < 3 || n > 5)
			return -1;
		team = BO_NO_TEAM;
		port = index++;
		if (json_u32(e[0], &kind) || kind > 0xFF || json_u32(e[1], &costume) || costume > 0xFF ||
		    (n >= 4 && (json_u32(e[3], &team) || team > 0xFF)) ||
		    (n == 5 && (json_u32(e[4], &port) || port > 0xFF)) || !valid_char_kind(kind) ||
		    !valid_costume(costume) || !valid_team(team) || port >= 4 || st->players[port].present)
			return -1;
		pl = &st->players[port];
		pl->present = 1;
		pl->kind = (uint8_t)kind;
		pl->costume = (uint8_t)costume;
		port_values(e[2], pl->pv);
		pl->team = st->teams ? (uint8_t)team : BO_NO_TEAM;
		if (st->teams && pl->team == BO_NO_TEAM)
			return -1;
		++st->num_players;
	}
	if (r < 0)
		return -1;
	/* Online::GameSetup::DecideTeams: three or more players of at least two colours (every team
	 * is 0-2 here already) */
	for (port = 0; port < 4; ++port) {
		const BoSetupPlayer *pl = &st->players[port];
		if (!pl->present)
			continue;
		++present;
		if (first_team == BO_NO_TEAM)
			first_team = pl->team;
		else if (pl->team != first_team)
			two = 1;
	}
	if (st->teams && (present <= 2 || !two))
		return -1;
	return st->num_players < 2 ? -1 : 0;
}

/* `n` u32s of the array at k: 1 absent, 0 read, -1 malformed */
static int words(JsonSpan o, const char *k, uint32_t *out, uint32_t n)
{
	JsonSpan v, item;
	const char *it, *end;
	uint32_t i;
	if (get(o, k, &v))
		return 1;
	if (array_start(v, &it, &end))
		return -1;
	for (i = 0; i < n; ++i) {
		if (next_item(&it, end, &item) || json_u32(item, &out[i]))
			return -1;
	}
	return next_item(&it, end, &item) == 1 ? 0 : -1;
}

/* JSON number at k, absent = 0: 0 read, -1 malformed */
static int num_or_zero(JsonSpan o, const char *k, uint32_t *out)
{
	JsonSpan v;
	*out = 0;
	return get(o, k, &v) ? 0 : json_u32(v, out);
}

/* SyncBlockFromJson */
static int read_sync(JsonSpan o, BoSync *b)
{
	int rng, sp;
	memset(b, 0, sizeof(*b));
	if (hex_field(o, "game_frame", BO_GAME_FRAME_SIZE, b->game_frame))
		return -1;
	rng = words(o, "rng", b->rng, 3);
	sp = words(o, "start_pos", b->start_pos, 4);
	if (num_or_zero(o, "app", &b->app) || num_or_zero(o, "serial", &b->serial) || rng < 0 || sp < 0)
		return -1;
	b->has_start_pos = sp == 0;
	return 0;
}

/* TaskListsFromJson's shape: at most 128 lists of at most 4096 items. The number of lists. */
static int check_tasks(JsonSpan v)
{
	JsonSpan list, name;
	const char *it, *end, *li, *lend;
	int r, lists = 0, names, rn;
	if (array_start(v, &it, &end))
		return -1;
	while ((r = next_item(&it, end, &list)) == 0) {
		if (++lists > 128 || array_start(list, &li, &lend))
			return -1;
		names = 0;
		while ((rn = next_item(&li, lend, &name)) == 0) {
			if (++names > 4096)
				return -1;
		}
		if (rn < 0)
			return -1;
	}
	return r < 0 ? -1 : lists;
}

/* CountdownRunsFrom into out (stride apart): the count, or -1 */
static int32_t read_runs(JsonSpan v, uint16_t *out, uint32_t stride, uint32_t max)
{
	JsonSpan a, b;
	const char *it, *end;
	uint32_t n = 0, val, cnt, i;
	int r;
	if (array_start(v, &it, &end))
		return -1;
	while ((r = next_item(&it, end, &a)) == 0) {
		if (next_item(&it, end, &b) || json_u32(a, &val) || val > 0xFFFF || json_u32(b, &cnt) ||
		    cnt == 0 || cnt > max || n + cnt > max)
			return -1;
		for (i = 0; i < cnt; ++i)
			out[(n + i) * stride] = (uint16_t)(val & BO_HOLD_BUTTONS);
		n += cnt;
	}
	return r < 0 ? -1 : (int32_t)n;
}

int bo_read_control(const char *text, uint32_t len, BoControlIn *in)
{
	JsonSpan o = {text, len}, v;
	char t[8], buf[BO_NAME_MAX * 4 + 8];
	uint32_t n;

	memset(in, 0, sizeof(*in));
	in->host = in->gb = in->sp = in->sg = in->pw = BO_ABSENT;
	in->at_s = in->applied = in->at_start = in->go = in->behind = BO_ABSENT;
	in->setup_start = in->setup_cv = 0xFFFFFFFF;
	{
		const char *p = ws(text, text + len);
		if (len == 0 || len > CONTROL_MAX || p >= text + len || *p != '{' || !skip(p, text + len))
			return -1;
	}
	in->type = BO_CT_OTHER;
	if (!get(o, "t", &v) && !json_string(v, t, sizeof(t))) {
		if (!strcmp(t, "st")) in->type = BO_CT_ST;
		else if (!strcmp(t, "leave")) in->type = BO_CT_LEAVE;
		else if (!strcmp(t, "desync")) in->type = BO_CT_DESYNC;
		else if (!strcmp(t, "cd")) in->type = BO_CT_CD;
	}
	if (!uint_max(o, "slot", 0xFF, &n) && n < 4) {
		in->slot = (uint8_t)n;
		in->has |= BO_HAS_SLOT;
	}

	if (in->type == BO_CT_LEAVE) {
		uint32_t i;
		if (!get(o, "abort", &v) && !json_string(v, t, sizeof(t)) && !strcmp(t, "quality"))
			in->quality_abort = 1;
		if (!get(o, "why", &v) && !json_string(v, in->why, sizeof(in->why))) {
			for (i = 0; in->why[i]; ++i) {
				if ((unsigned char)in->why[i] < 0x20 || (unsigned char)in->why[i] > 0x7E)
					in->why[i] = '?';
			}
		}
		return 0;
	}
	if (in->type == BO_CT_DESYNC || in->type == BO_CT_CD) {
		if (!uint_max(o, "m", 0xFFFFFFFF, &in->m))
			in->has |= BO_HAS_MATCH;
		if (!uint_max(o, "f", in->type == BO_CT_CD ? 0xFFFF : 999999999, &in->f))
			in->has |= BO_HAS_DESYNC_F;
		if (in->type == BO_CT_CD) {
			int32_t c = !get(o, "o", &v) ? read_runs(v, in->cd_own, 1, BO_CD_MAX) : -1;
			if (c >= 0) {
				in->n_cd_own = (uint32_t)c;
				in->has |= BO_HAS_CD_OWN;
			}
			if (!get(o, "a", &v)) {
				/* CountdownAgreedFrom: exactly 4 ports of equally long runs */
				const char *it, *end;
				JsonSpan port;
				int k = 0, r = 0;
				int32_t rows = -1;
				if (!array_start(v, &it, &end)) {
					for (; k < 4 && (r = next_item(&it, end, &port)) == 0; ++k) {
						c = read_runs(port, &in->cd_agreed[0][k], 4, BO_CD_MAX);
						if (c < 0 || (k > 0 && c != rows))
							break;
						rows = c;
					}
					if (k == 4 && next_item(&it, end, &port) == 1) {
						in->n_cd_agreed = (uint32_t)rows;
						in->has |= BO_HAS_CD_AGREED;
					}
				}
			}
		}
		return 0;
	}

	/* "st" (and any other message HandleControl reads as a state) */
	in->host = bool_or_absent(o, "host");
	in->behind = bool_or_absent(o, "behind");
	in->at_s = bool_or_absent(o, "at_s");
	in->applied = bool_or_absent(o, "applied");
	in->at_start = bool_or_absent(o, "at_start");
	in->go = bool_or_absent(o, "go");
	if (!uint_max(o, "gb", 0xFFFFFFFF, &n)) in->gb = n >= 1;
	if (!uint_max(o, "sp", 0xFFFFFFFF, &n)) in->sp = n >= 1;
	if (!uint_max(o, "sg", 0xFFFFFFFF, &n)) in->sg = n >= 1;
	if (!uint_max(o, "pw", 0xFFFFFFFF, &n)) in->pw = (uint8_t)(n < 2 ? n : 2);
	if (!get(o, "name", &v) && !json_string(v, buf, sizeof(buf))) {
		/* PeerData::TruncateName: 64 bytes, not inside a UTF-8 sequence */
		n = (uint32_t)strlen(buf);
		if (n > BO_NAME_MAX) {
			n = BO_NAME_MAX;
			while (n > 0 && ((unsigned char)buf[n] & 0xC0) == 0x80)
				--n;
		}
		memcpy(in->name, buf, n);
		in->name[n] = 0;
		in->has |= BO_HAS_NAME;
	}
	if (!uint_max(o, "match", 0xFFFFFFFF, &in->match))
		in->has |= BO_HAS_MATCH;
	if (!uint_max(o, "seed", 0xFFFFFFFF, &in->seed))
		in->has |= BO_HAS_SEED;
	if (!uint_max(o, "hold", 0xFFFF, &n)) {
		in->hold = (uint16_t)n;
		in->hold_after = bool_or_absent(o, "hold_after") == 1;
		in->cd_ok = !uint_max(o, "cdl", 0xFF, &n) && n >= 1;
		in->has |= BO_HAS_HOLD;
	}
	if (!hex_field(o, "init", BO_INIT_BLOCK_SIZE, in->init_block) &&
	    !uint_max(o, "init_match", 0xFFFFFFFF, &in->init_match))
		in->has |= BO_HAS_INIT;
	{
		uint8_t h[8];
		int i;
		if (!hex_field(o, "setup", 8, h)) {
			for (i = 0; i < 8; ++i)
				in->setup_hash = in->setup_hash << 8 | h[i];
			in->has |= BO_HAS_SETUP;
		}
	}
	if (!get(o, "setup_key", &v) && v.n >= 2 && v.p[0] == '"' && v.p[v.n - 1] == '"' && v.n % 2 == 0 &&
	    (v.n - 2) / 2 <= 4096) {
		uint32_t i;
		int ok = 1;
		for (i = 1; i + 1 < v.n; ++i)
			ok &= hexval(v.p[i]) >= 0;
		if (ok) {
			in->setup_key_hex = v.p + 1;
			in->setup_key_len = (v.n - 2) / 2;
			if (uint_max(o, "setup_start", 0xFFFFFFFF, &in->setup_start))
				in->setup_start = 0xFFFFFFFF;
			if (uint_max(o, "setup_cv", 0xFF, &in->setup_cv))
				in->setup_cv = 0xFFFFFFFF;
			in->has |= BO_HAS_SETUP_KEY;
		}
	}
	if (!get(o, "lock", &v) && v.p[0] == '{') {
		read_lock(v, &in->lock);
		in->has |= BO_HAS_LOCK;
	}
	if (!get(o, "match_setup", &v) && v.p[0] == '{' && !read_setup(v, &in->match_setup))
		in->has |= BO_HAS_MATCH_SETUP;
	if (!uint_max(o, "winner", 0xFF, &n)) {
		in->winner = (uint8_t)n;
		in->has |= BO_HAS_WINNER;
	}
	if (!uint_max(o, "ports", 0xF, &in->ports))
		in->has |= BO_HAS_PORTS;
	if (!get(o, "sync", &v) && v.p[0] == '{' && !read_sync(v, &in->sync))
		in->has |= BO_HAS_SYNC;
	/* another module's state (GameSetup's strikes): only a small object is kept (its text: what
	 * picojson writes is what it serializes back to, the size upstream caps) */
	if (!get(o, "x", &v) && v.p[0] == '{' && v.n <= BO_EXTRA_MAX) {
		in->x = v.p;
		in->x_len = v.n;
		in->has |= BO_HAS_X;
	}
	/* the checksums after a desync: at most BO_RECOVERY_WINDOW, 8 hex digits each */
	if (!get(o, "dsr", &v) && v.p[0] == '{') {
		JsonSpan c = {0, 0};
		uint32_t i;
		int ok = !uint_max(v, "m", 0xFFFFFFFF, &in->dsr_m) && !uint_max(v, "from", 0x7FFFFFFF, &in->dsr_from) &&
			 !get(v, "crc", &c) && c.n >= 2 && c.p[0] == '"' && c.p[c.n - 1] == '"' && (c.n - 2) % 8 == 0 &&
			 (c.n - 2) / 8 <= BO_RECOVERY_WINDOW;
		for (i = 1; ok && i + 1 < c.n; ++i)
			ok = hexval(c.p[i]) >= 0;
		if (ok) {
			in->dsr_hex = c.p + 1;
			in->dsr_n = (c.n - 2) / 8;
			in->has |= BO_HAS_DSR;
		}
	}
	if (!get(o, "tasks", &v)) {
		int lists = check_tasks(v);
		if (lists >= 0) {
			in->tasks = v.p;
			in->tasks_len = v.n;
			in->task_lists = (uint32_t)lists;
			in->has |= BO_HAS_TASKS;
		}
	}
	{
		uint32_t h[4];
		if (words(o, "holds", h, 4) == 0 && h[0] <= 0xFFFF && h[1] <= 0xFFFF && h[2] <= 0xFFFF &&
		    h[3] <= 0xFFFF) {
			int i;
			for (i = 0; i < 4; ++i)
				in->holds[i] = (uint16_t)h[i];
			in->holds_until = num_def(o, "holds_until", 0xFFFF, 0);
			in->cd_ahead = num_def(o, "cd_ahead", 0xFFFF, 0);
			in->has |= BO_HAS_HOLDS;
		}
	}
	/* PeerData::ParseSssCursor: [page, x, y] or [page, x, y, turns] */
	if (!get(o, "sc", &v)) {
		const char *it, *end;
		JsonSpan a[4], extra;
		uint32_t page, turns = 0;
		int16_t x, y;
		int r4;
		if (!array_start(v, &it, &end) && !next_item(&it, end, &a[0]) && !next_item(&it, end, &a[1]) &&
		    !next_item(&it, end, &a[2]) && (r4 = next_item(&it, end, &a[3])) >= 0 &&
		    (r4 == 1 || (!json_u32(a[3], &turns) && turns <= 0xFF && next_item(&it, end, &extra) == 1)) &&
		    !json_u32(a[0], &page) && page < BO_SSS_PAGES && !s16_range(a[1], BO_SSS_CURSOR_RANGE, &x) &&
		    !s16_range(a[2], BO_SSS_CURSOR_RANGE, &y)) {
			in->sss_cursor.on = 1;
			in->sss_cursor.page = (uint8_t)page;
			in->sss_cursor.turns = (uint8_t)turns;
			in->sss_cursor.x = x;
			in->sss_cursor.y = y;
			in->has |= BO_HAS_SC;
		}
	}
	return 0;
}

int bo_tasks_next(const BoControlIn *in, uint32_t *pos, uint32_t *list, char name[BO_TASK_NAME_MAX + 1])
{
	/* *pos: offset into the tasks text of the next name (0: start); *list follows along. */
	const char *end = in->tasks + in->tasks_len, *p;
	JsonSpan item;
	int r;

	if (!(in->has & BO_HAS_TASKS))
		return 1;
	if (*pos == 0) {
		p = ws(in->tasks, end) + 1; /* past the outer '[' */
		*list = 0;
		r = next_item(&p, end, &item);
		if (r)
			return 1;
		p = ws(item.p, end) + 1; /* into the first list */
	} else {
		p = in->tasks + *pos;
	}
	for (;;) {
		r = next_item(&p, end, &item);
		if (r == 0)
			break;
		/* the end of a list: on to the next one */
		r = next_item(&p, end, &item);
		if (r)
			return 1;
		++*list;
		p = ws(item.p, end) + 1;
	}
	*pos = (uint32_t)(p - in->tasks);
	{
		/* json_string drops what does not fit: room for a whole escape past the longest name, so
		 * a longer one always comes out longer */
		char buf[BO_TASK_NAME_MAX * 3 + 4];
		if (json_string(item, buf, sizeof(buf)) || strlen(buf) > BO_TASK_NAME_MAX) {
			buf[0] = '?';
			buf[1] = 0;
		}
		memcpy(name, buf, strlen(buf) + 1);
	}
	return 0;
}
