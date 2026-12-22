/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * Upstream: core/src/Online/Chat.cpp (CH below): OnGroup CH:665-814, OnMessage CH:818-892,
 * ProcessPendingLocked CH:930-966, OnServerMessage CH:983-1032, TakeOutbox CH:1034-1078,
 * OnConnectionLost CH:1080-1086, LeaveMatchGroup CH:1088-1098, Send CH:1129-1160, the ignore file
 * CH:424-450. The names of the drop counters are upstream's.
 */
#include "chat.h"
#include "../json.h"

#define TOKEN 2000u                 /* one message, in the receive limiter's units */
#define TOKENS_MAX (CHAT_RECEIVE_BURST * TOKEN)
#define EPOCH_UNKNOWN 0xFFFFFFFFu

/* ---- small helpers (no libc) ---- */

static uint32_t slen(const char *s)
{
	uint32_t n = 0;
	while (s[n])
		++n;
	return n;
}

static void cpy(void *dst, const void *src, uint32_t n)
{
	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;
	while (n--)
		*d++ = *s++;
}

static void zero(void *dst, uint32_t n)
{
	uint8_t *d = (uint8_t *)dst;
	while (n--)
		*d++ = 0;
}

static int same(const void *a, const void *b, uint32_t n)
{
	const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
	while (n--)
		if (*x++ != *y++)
			return 0;
	return 1;
}

static int streq(const char *a, const char *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return *a == *b;
}

/* Copies a NUL-terminated string into a buffer of cap bytes (cut to fit). */
static void scpy(char *dst, const char *src, uint32_t cap)
{
	uint32_t i = 0;
	for (; src[i] && i + 1 < cap; ++i)
		dst[i] = src[i];
	dst[i] = '\0';
}

static void log3(ChatState *st, const char *a, const char *b, const char *c)
{
	char line[192];
	uint32_t n = 0;
	const char *parts[3];
	int k;
	if (!st->log)
		return;
	parts[0] = a;
	parts[1] = b;
	parts[2] = c;
	for (k = 0; k < 3; ++k)
		for (const char *p = parts[k]; p && *p && n + 1 < sizeof line; ++p)
			line[n++] = *p;
	line[n] = '\0';
	st->log(st->ctx, line);
}

static const char *u32s(char buf[11], uint32_t v)
{
	char t[11];
	int n = 0, i = 0;
	do {
		t[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (n)
		buf[i++] = t[--n];
	buf[i] = '\0';
	return buf;
}

int chat_is_uid(const char *s, uint32_t len)
{
	uint32_t i;
	if (len != CHAT_UID_LEN)
		return 0;
	for (i = 0; i < len; ++i) {
		const char c = s[i];
		if (i == 8 || i == 13 || i == 18 || i == 23) {
			if (c != '-')
				return 0;
		} else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
			return 0;
		}
	}
	return 1;
}

static int is_group_id(const char *s, uint32_t len)
{
	uint32_t i;
	if (len == 0 || len > CHAT_MAX_GROUP_ID)
		return 0;
	for (i = 0; i < len; ++i) {
		const char c = s[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
		      c == '_' || c == ':' || c == '+' || c == '-'))
			return 0;
	}
	return 1;
}

/* ---- JSON strings, as picojson reads them ---- */

static int hexdigit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int quad(const char *p, uint32_t n, uint32_t i, uint32_t *out)
{
	uint32_t k, v = 0;
	if (i + 4 > n)
		return -1;
	for (k = 0; k < 4; ++k) {
		const int h = hexdigit(p[i + k]);
		if (h < 0)
			return -1;
		v = v << 4 | (uint32_t)h;
	}
	*out = v;
	return 0;
}

int chat_json_string(const char *p, uint32_t n, char *out, uint32_t max)
{
	uint32_t i = 1, len = 0;

	if (n < 2 || p[0] != '"')
		return -2;
	for (;;) {
		unsigned char c;
		uint32_t cp;
		if (i >= n)
			return -1;
		c = (unsigned char)p[i++];
		if (c == '"')
			break;
		if (c < 0x20)
			return -1;
		if (c != '\\') {
			if (len >= max)
				return -1;
			out[len++] = (char)c;
			continue;
		}
		if (i >= n)
			return -1;
		c = (unsigned char)p[i++];
		switch (c) {
		case '"': case '\\': case '/': cp = c; break;
		case 'b': cp = '\b'; break;
		case 'f': cp = '\f'; break;
		case 'n': cp = '\n'; break;
		case 'r': cp = '\r'; break;
		case 't': cp = '\t'; break;
		case 'u':
			if (quad(p, n, i, &cp))
				return -1;
			i += 4;
			if (cp >= 0xDC00 && cp <= 0xDFFF)
				return -1; /* the second half of a pair, alone */
			if (cp >= 0xD800 && cp <= 0xDBFF) {
				uint32_t lo;
				if (i + 2 > n || p[i] != '\\' || p[i + 1] != 'u' || quad(p, n, i + 2, &lo) ||
				    lo < 0xDC00 || lo > 0xDFFF)
					return -1;
				i += 6;
				cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
			}
			break;
		default:
			return -1;
		}
		if (cp < 0x80) {
			if (len + 1 > max)
				return -1;
			out[len++] = (char)cp;
		} else if (cp < 0x800) {
			if (len + 2 > max)
				return -1;
			out[len++] = (char)(0xC0 | cp >> 6);
			out[len++] = (char)(0x80 | (cp & 63));
		} else if (cp < 0x10000) {
			if (len + 3 > max)
				return -1;
			out[len++] = (char)(0xE0 | cp >> 12);
			out[len++] = (char)(0x80 | (cp >> 6 & 63));
			out[len++] = (char)(0x80 | (cp & 63));
		} else {
			if (len + 4 > max)
				return -1;
			out[len++] = (char)(0xF0 | cp >> 18);
			out[len++] = (char)(0x80 | (cp >> 12 & 63));
			out[len++] = (char)(0x80 | (cp >> 6 & 63));
			out[len++] = (char)(0x80 | (cp & 63));
		}
	}
	out[len] = '\0';
	return (int)len;
}

/* The string value of `key` in obj (at most max bytes): its length, -2 missing or not a string,
 * -1 malformed or too long (upstream's Str() is nullopt for all three). */
static int field(JsonSpan obj, const char *key, char *out, uint32_t max)
{
	JsonSpan v;
	if (json_get(obj, key, &v))
		return -2;
	return chat_json_string(v.p, v.n, out, max);
}

/* ---- lines ---- */

static ChatLine *add_line(ChatState *st, uint8_t kind)
{
	ChatLine *l;
	uint32_t i = (st->lines_head + st->lines_count) % CHAT_MAX_LINES;
	if (st->lines_count == CHAT_MAX_LINES)
		st->lines_head = (uint8_t)((st->lines_head + 1) % CHAT_MAX_LINES);
	else
		++st->lines_count;
	l = &st->lines[i];
	zero(l, sizeof *l);
	l->kind = kind;
	++st->lines_serial;
	return l;
}

static void add_system(ChatState *st, const char *a, const char *b, const char *c)
{
	ChatLine *l = add_line(st, CHAT_LINE_SYSTEM);
	const char *parts[3];
	uint32_t n = 0;
	int k;
	parts[0] = a;
	parts[1] = b;
	parts[2] = c;
	for (k = 0; k < 3; ++k)
		for (const char *p = parts[k]; p && *p && n + 1 < CHAT_TEXT_CAP; ++p)
			l->text[n++] = *p;
	l->text[n] = '\0';
}

uint32_t chat_line_count(const ChatState *st)
{
	return st->lines_count;
}

const ChatLine *chat_line(const ChatState *st, uint32_t i)
{
	if (i >= st->lines_count)
		return 0;
	return &st->lines[(st->lines_head + i) % CHAT_MAX_LINES];
}

/* ---- members ---- */

static int find_slot(const ChatState *st, const char *uid)
{
	int i;
	for (i = 0; i < CHAT_MAX_MEMBERS; ++i)
		if (st->members[i].used && streq(st->members[i].uid, uid))
			return i;
	return -1;
}

/* mm's (joining) position of a slot, -1 if it is not in the group. */
static int position(const ChatState *st, int slot)
{
	int i;
	for (i = 0; i < st->nmembers; ++i)
		if (st->order[i] == slot)
			return i;
	return -1;
}

static uint8_t color_of(const ChatState *st, int slot)
{
	const int i = position(st, slot);
	return (uint8_t)(i < 0 ? 0 : i % CHAT_MAX_MEMBERS);
}

const ChatMember *chat_member(const ChatState *st, uint32_t i)
{
	return i < st->nmembers ? &st->members[st->order[i]] : 0;
}

int chat_any_reader(const ChatState *st)
{
	int i;
	for (i = 0; i < CHAT_MAX_MEMBERS; ++i) {
		const ChatMember *m = &st->members[i];
		if (m->used && !streq(m->uid, st->uid) && (m->has_pair || m->pair_pending || m->offer_pending))
			return 1;
	}
	return 0;
}

static void wipe_pair(ChatMember *m)
{
	chat_wipe(m->pair, 32);
	m->has_pair = 0;
	m->pair_pending = 0;
}

static void push_past(ChatMember *m, const uint8_t kx[32], uint64_t seq)
{
	uint32_t i, j;
	for (i = 0; i < m->npast;) {
		if (same(m->past[i].kx, kx, 32)) {
			for (j = i; j + 1 < m->npast; ++j)
				m->past[j] = m->past[j + 1];
			--m->npast;
		} else {
			++i;
		}
	}
	if (m->npast == CHAT_MAX_PAST_KEYS) {
		for (j = 0; j + 1 < m->npast; ++j)
			m->past[j] = m->past[j + 1];
		--m->npast;
	}
	cpy(m->past[m->npast].kx, kx, 32);
	m->past[m->npast].seq = seq;
	++m->npast;
}

/* The member's group key is now kx (has) or none: upstream's "if (kx != m.kx)" block (CH:761-790).
 * A new key starts its sequence numbers over unless it was seen before. */
static void apply_kx(ChatState *st, ChatMember *m, int has, const uint8_t *kx)
{
	uint32_t i;
	if (has == m->has_kx && (!has || same(kx, m->kx, 32)))
		return;
	if (m->has_kx)
		push_past(m, m->kx, m->last_seq);
	m->has_kx = (uint8_t)has;
	if (has)
		cpy(m->kx, kx, 32);
	else
		zero(m->kx, 32);
	wipe_pair(m);
	m->last_seq = 0;
	if (has)
		for (i = 0; i < m->npast; ++i)
			if (same(m->past[i].kx, kx, 32))
				m->last_seq = m->past[i].seq;
	if (has && !streq(m->uid, st->uid))
		m->pair_pending = 1;
	++m->epoch;
}

/* ---- leaving ---- */

static void leave(ChatState *st, const char *why)
{
	int i;
	if (st->kind == CHAT_NONE)
		return;
	log3(st, "left ", st->group, why);
	chat_wipe(st->key_secret, 32);
	for (i = 0; i < CHAT_MAX_MEMBERS; ++i) {
		const uint32_t epoch = st->members[i].epoch;
		chat_wipe(st->members[i].pair, 32);
		zero(&st->members[i], sizeof st->members[i]);
		st->members[i].epoch = epoch + 1;
	}
	st->kind = CHAT_NONE;
	st->group[0] = '\0';
	st->nmembers = 0;
	st->key_ready = 0;
	st->kx_sig_ready = 0;
	st->key_check_due = 0;
	st->key_sent = 0;
	st->seq = 0;
	st->npending = 0;
	st->lines_head = st->lines_count = 0;
	++st->lines_serial;
	st->rejoin_due = st->rejoin_sent = 0;
	st->queue_head = st->queue_count = 0;
	++st->members_serial;
}

/* ---- sending JSON ---- */

static void jo_hex(JsonOut *o, const uint8_t *b, uint32_t n)
{
	static const char digits[] = "0123456789abcdef";
	char two[3];
	uint32_t i;
	two[2] = '\0';
	for (i = 0; i < n; ++i) {
		two[0] = digits[b[i] >> 4];
		two[1] = digits[b[i] & 15];
		jo_raw(o, two);
	}
}

static void emit(ChatState *st, JsonOut *o)
{
	if (o->overflow) {
		log3(st, "outgoing message too long: dropped", 0, 0);
		return;
	}
	if (st->send)
		st->send(st->ctx, o->buf, o->len);
}

static void begin(ChatState *st, JsonOut *o, const char *type)
{
	jo_init(o, st->json, sizeof st->json);
	jo_raw(o, "{");
	jo_key(o, "type", 1);
	jo_str(o, type);
	jo_key(o, "group", 0);
	jo_str(o, st->group);
}

/* ---- chat-group ---- */

static int parse_members(ChatState *st, JsonSpan arr, uint32_t *count, const char **why)
{
	char kxh[129], sigh[129];
	uint32_t i, j, n = 0;
	JsonSpan item;

	if (arr.n == 0 || arr.p[0] != '[') {
		*why = "members is not an array";
		return -1;
	}
	while (json_item(arr, n, &item) == 0) {
		if (++n > CHAT_MAX_MEMBERS)
			break;
	}
	if (n == 0 || n > CHAT_MAX_MEMBERS) {
		*why = "member count";
		return -1;
	}
	for (i = 0; i < n; ++i) {
		ChatParsedMember *m = &st->parsed[i];
		char raw[65];
		int ul, nl, cl, kl, xl, sl;
		json_item(arr, i, &item);
		if (item.n == 0 || item.p[0] != '{') {
			*why = "member is not an object";
			return -1;
		}
		/* Names and codes are cleaned as upstream's CleanOr: a name with nothing left is "?". Their
		 * byte limits (64, 32) are mm's; cleaning never makes text longer. */
		ul = field(item, "uid", m->uid, CHAT_UID_LEN);
		nl = field(item, "displayName", raw, 64);
		if (nl >= 0 && chat_clean(raw, (uint32_t)nl, CHAT_MAX_NAME_CODE_POINTS, 64, m->name, CHAT_NAME_CAP) < 0)
			scpy(m->name, "?", CHAT_NAME_CAP);
		cl = field(item, "connectCode", raw, 32);
		if (cl >= 0 && chat_clean(raw, (uint32_t)cl, CHAT_MAX_NAME_CODE_POINTS, 32, m->code, CHAT_CODE_CAP) < 0)
			m->code[0] = '\0';
		kl = field(item, "idKey", kxh, 64);
		if (ul < 0 || !chat_is_uid(m->uid, (uint32_t)ul) || nl < 0 || cl < 0 || kl < 0) {
			*why = "member fields";
			return -1;
		}
		for (j = 0; j < i; ++j) {
			if (streq(st->parsed[j].uid, m->uid)) {
				*why = "duplicate member";
				return -1;
			}
		}
		if (kl != 64 || chat_unhex(m->id_key, kxh, 64, 32) != 32) {
			*why = "idKey";
			return -1;
		}
		m->has_kx = 0;
		xl = field(item, "kx", kxh, 64);
		sl = field(item, "kxSig", sigh, 128);
		if (xl != -2 && sl != -2) {
			if (xl != 64 || sl != 128 || chat_unhex(m->kx, kxh, 64, 32) != 32 ||
			    chat_unhex(m->sig, sigh, 128, 64) != 64) {
				*why = "kx";
				return -1;
			}
			m->has_kx = 1;
		}
	}
	*count = n;
	return 0;
}

static void on_group(ChatState *st, JsonSpan o, uint32_t now)
{
	char group[CHAT_MAX_GROUP_ID + 1], kind_name[9], you[CHAT_UID_LEN + 1];
	char left[CHAT_MAX_MEMBERS][CHAT_NAME_CAP];
	JsonSpan g, members;
	const char *why = 0;
	uint32_t n = 0, i, nleft = 0;
	int gl, kl, yl, kind, fresh, mine = 0, changed = 0;

	if (json_get(o, "group", &g) || json_is_null(g)) {
		leave(st, " (server)");
		return;
	}
	gl = field(o, "group", group, CHAT_MAX_GROUP_ID);
	kl = field(o, "kind", kind_name, 8);
	yl = field(o, "you", you, CHAT_UID_LEN);
	kind = kl < 0 ? CHAT_NONE : streq(kind_name, "room") ? CHAT_ROOM : streq(kind_name, "match") ? CHAT_MATCH : CHAT_NONE;
	if (json_get(o, "members", &members) || parse_members(st, members, &n, &why) != 0 || gl < 0 ||
	    !is_group_id(group, (uint32_t)gl) || kind == CHAT_NONE || yl < 0 || !streq(you, st->uid)) {
		++st->counters.bad_groups;
		log3(st, "chat-group refused: ", why ? why : "fields", 0);
		return;
	}
	for (i = 0; i < n; ++i)
		mine += streq(st->parsed[i].uid, st->uid);
	if (mine != 1) {
		++st->counters.bad_groups;
		log3(st, "chat-group refused: not a member", 0, 0);
		return;
	}

	fresh = st->kind == CHAT_NONE || !streq(group, st->group);
	if (!fresh && (st->rejoin_sent || st->rejoin_due)) {
		st->rejoin_due = st->rejoin_sent = 0;
		log3(st, "rejoined ", st->group, 0);
		add_system(st, "Reconnected.", 0, 0);
	}
	if (fresh) {
		char num[11];
		leave(st, " (new group)");
		st->kind = (uint8_t)kind;
		scpy(st->group, group, sizeof st->group);
		chat_rng_mix(&st->rng, group, (uint32_t)gl);
		chat_rng_bytes(&st->rng, st->key_secret, 32);
		st->key_ready = 0; /* its public half: chat_step */
		++st->counters.groups;
		changed = 1;
		log3(st, "in ", st->group, u32s(num, n));
	}

	/* Who left (their slots are freed first: a newcomer may take one); their lines come after the
	 * joins', as upstream's. */
	for (i = 0; i < CHAT_MAX_MEMBERS; ++i) {
		ChatMember *m = &st->members[i];
		uint32_t j;
		int kept = 0;
		if (!m->used)
			continue;
		for (j = 0; j < n; ++j)
			kept |= streq(st->parsed[j].uid, m->uid);
		if (kept)
			continue;
		if (!streq(m->uid, st->uid))
			scpy(left[nleft++], m->name, CHAT_NAME_CAP);
		{
			const uint32_t epoch = m->epoch;
			chat_wipe(m->pair, 32);
			zero(m, sizeof *m);
			m->epoch = epoch + 1;
		}
		changed = 1;
	}

	for (i = 0; i < n; ++i) {
		const ChatParsedMember *p = &st->parsed[i];
		const int is_me = streq(p->uid, st->uid);
		int slot = find_slot(st, p->uid);
		ChatMember *m;
		if (slot < 0) {
			uint32_t epoch;
			for (slot = 0; st->members[slot].used; ++slot)
				;
			m = &st->members[slot];
			epoch = m->epoch;
			zero(m, sizeof *m);
			m->epoch = epoch + 1;
			m->used = 1;
			m->tokens = TOKENS_MAX;
			if (!is_me) {
				m->refilled_ms = now;
				if (!fresh)
					add_system(st, p->name, " joined", 0);
			}
			changed = 1;
		}
		m = &st->members[slot];
		st->order[i] = (uint8_t)slot;
		if (is_me && !same(p->id_key, st->identity.pub, 32))
			log3(st, "the server shows another identity key for this player", 0, 0);
		scpy(m->uid, p->uid, sizeof m->uid);
		scpy(m->name, p->name, sizeof m->name);
		scpy(m->code, p->code, sizeof m->code);
		if (!same(m->id_key, p->id_key, 32)) {
			m->has_kx = 0;
			zero(m->kx, 32);
			wipe_pair(m);
			m->last_seq = 0;
			m->npast = 0;
			m->checked = 0;
			m->offer_pending = 0;
			cpy(m->id_key, p->id_key, 32);
			++m->epoch;
		}
		/* The offered group key: upstream verifies it here; the answer is known when this
		 * (kx, kxSig) was checked before, or when it is our own; else chat_step checks it. */
		if (!p->has_kx) {
			m->offer_pending = 0;
			apply_kx(st, m, 0, 0);
		} else if (m->checked && same(m->checked_kx, p->kx, 32) && same(m->checked_sig, p->sig, 64)) {
			m->offer_pending = 0;
			if (m->checked_ok) {
				apply_kx(st, m, 1, p->kx);
			} else {
				++st->counters.bad_keys;
				apply_kx(st, m, 0, 0);
			}
		} else if (is_me && st->key_ready && st->kx_sig_ready && same(p->id_key, st->identity.pub, 32) &&
			   same(p->kx, st->key_pub, 32) && same(p->sig, st->kx_sig, 64)) {
			m->offer_pending = 0;
			apply_kx(st, m, 1, p->kx);
		} else {
			m->offer_pending = 1;
			cpy(m->offer_kx, p->kx, 32);
			cpy(m->offer_sig, p->sig, 64);
		}
	}
	st->nmembers = (uint8_t)n;
	if (!fresh)
		for (i = 0; i < nleft; ++i)
			add_system(st, left[i], " left", 0);
	if (changed)
		++st->members_serial;
	st->key_check_due = 1;
	st->key_check_ms = now;
}

/* ---- chat-msg (arrival: the cheap checks; chat_step does the rest) ---- */

static void on_message(ChatState *st, JsonSpan o, uint32_t now)
{
	char group[CHAT_MAX_GROUP_ID + 1], from[CHAT_UID_LEN + 1], hex[2 * CHAT_MAX_BOX_BYTES + 1];
	ChatMember *m = 0;
	ChatQueued *q;
	int hl, slot = -1, len;

	if (field(o, "group", group, CHAT_MAX_GROUP_ID) < 0 || field(o, "from", from, CHAT_UID_LEN) < 0 ||
	    (hl = field(o, "box", hex, 2 * CHAT_MAX_BOX_BYTES)) < 0) {
		++st->counters.drop_json;
		return;
	}
	if (st->kind != CHAT_NONE && streq(group, st->group))
		slot = find_slot(st, from);
	if (slot >= 0)
		m = &st->members[slot];
	if (!m || streq(m->uid, st->uid) || !(m->has_pair || m->pair_pending || m->offer_pending)) {
		++st->counters.drop_member;
		return;
	}
	if (st->queue_count == CHAT_MAX_QUEUED) {
		++st->counters.drop_queue;
		return;
	}
	q = &st->queue[(st->queue_head + st->queue_count) % CHAT_MAX_QUEUED];
	len = chat_unhex(q->box, hex, (uint32_t)hl, CHAT_MAX_BOX_BYTES);
	if (len < 0) {
		++st->counters.drop_box;
		return;
	}
	q->used = 1;
	q->slot = (uint8_t)slot;
	q->epoch = m->offer_pending ? EPOCH_UNKNOWN : m->epoch;
	q->now_ms = now;
	q->len = (uint16_t)len;
	scpy(q->from, from, sizeof q->from);
	++st->queue_count;
}

/* ---- incoming ---- */

int chat_on_server_message(ChatState *st, const char *json, uint32_t len, uint32_t now_ms)
{
	JsonSpan o, t;
	char type[33], text[201], op[33], from[CHAT_UID_LEN + 1];
	uint32_t i;
	int found = 0, tl;

	/* A cheap look first: everything else on the connection is someone else's. */
	if (len > CHAT_MAX_PACKET)
		return 0;
	for (i = 0; i + 6 <= len && !found; ++i)
		found = same(json + i, "\"chat-", 6);
	if (!found)
		return 0;
	o.p = json;
	o.n = len;
	while (o.n && (*o.p == ' ' || *o.p == '\t' || *o.p == '\n' || *o.p == '\r'))
		++o.p, --o.n;
	if (o.n == 0 || o.p[0] != '{' || json_get(o, "type", &t))
		return 0;
	tl = chat_json_string(t.p, t.n, type, 32);
	if (tl < 5 || !same(type, "chat-", 5))
		return 0;

	++st->counters.received;
	if (streq(type, "chat-group")) {
		on_group(st, o, now_ms);
	} else if (streq(type, "chat-msg")) {
		on_message(st, o, now_ms);
	} else if (streq(type, "chat-error")) {
		const int el = field(o, "error", text, 200);
		const int ol = field(o, "op", op, 32);
		if (ol >= 0 && streq(op, "chat-rejoin")) {
			if (st->rejoin_sent)
				leave(st, " (rejoin refused)");
		} else if (st->kind != CHAT_NONE && el >= 0) {
			ChatLine *l = add_line(st, CHAT_LINE_SYSTEM);
			if (chat_clean(text, (uint32_t)el, CHAT_MAX_MESSAGE_CODE_POINTS, CHAT_MAX_MESSAGE_BYTES,
				       l->text, CHAT_TEXT_CAP) < 0)
				scpy(l->text, "Chat error.", CHAT_TEXT_CAP);
		}
	} else if (streq(type, "chat-reported")) {
		const int fl = field(o, "from", from, CHAT_UID_LEN);
		if (st->kind != CHAT_NONE && fl >= 0 && chat_is_uid(from, (uint32_t)fl)) {
			const int slot = find_slot(st, from);
			add_system(st, "Reported ", slot >= 0 ? st->members[slot].name : "that player", ".");
		}
	} else {
		++st->counters.drop_json;
	}
	return 1;
}

/* ---- chat_step ---- */

static int me_slot(const ChatState *st)
{
	return find_slot(st, st->uid);
}

/* The group's deferred key work (upstream does it all in OnGroup). 1 while some is left. */
static int key_work(ChatState *st, uint32_t *budget)
{
	int i, left = 0;
	if (st->kind == CHAT_NONE)
		return 0;
	if (!st->key_ready) {
		if (!*budget)
			return 1;
		chat_group_public(st->key_pub, st->key_secret);
		st->key_ready = 1;
		--*budget;
		++st->counters.pk_ops;
	}
	for (i = 0; i < CHAT_MAX_MEMBERS; ++i) {
		ChatMember *m = &st->members[i];
		uint32_t n;
		int ok;
		if (!m->used || !m->offer_pending)
			continue;
		if (!*budget) {
			left = 1;
			continue;
		}
		n = chat_kx_message(st->msg, st->group, m->offer_kx);
		ok = chat_verify(m->id_key, m->offer_sig, st->msg, n);
		--*budget;
		++st->counters.pk_ops;
		m->checked = 1;
		m->checked_ok = (uint8_t)ok;
		cpy(m->checked_kx, m->offer_kx, 32);
		cpy(m->checked_sig, m->offer_sig, 64);
		m->offer_pending = 0;
		if (ok) {
			apply_kx(st, m, 1, m->offer_kx);
		} else {
			++st->counters.bad_keys;
			apply_kx(st, m, 0, 0);
		}
	}
	for (i = 0; i < CHAT_MAX_MEMBERS; ++i) {
		ChatMember *m = &st->members[i];
		if (!m->used || !m->pair_pending)
			continue;
		if (!*budget) {
			left = 1;
			continue;
		}
		m->pair_pending = 0;
		if (chat_pair_key(m->pair, st->key_secret, st->key_pub, m->kx, st->group) == 0)
			m->has_pair = 1;
		else
			++st->counters.bad_keys;
		--*budget;
		++st->counters.pk_ops;
	}
	if (left)
		return 1;
	if (st->key_check_due) {
		const int s = me_slot(st);
		const ChatMember *me = s >= 0 ? &st->members[s] : 0;
		if (me && (!me->has_kx || !same(me->kx, st->key_pub, 32)) &&
		    !(st->key_sent && (uint32_t)(st->key_check_ms - st->key_sent_ms) < CHAT_KEY_RESEND_MS)) {
			JsonOut o;
			if (!st->kx_sig_ready) {
				uint32_t n;
				if (!*budget)
					return 1;
				n = chat_kx_message(st->msg, st->group, st->key_pub);
				chat_identity_sign(&st->identity, st->msg, n, st->kx_sig);
				st->kx_sig_ready = 1;
				--*budget;
				++st->counters.pk_ops;
			}
			begin(st, &o, "chat-key");
			jo_key(&o, "kx", 0);
			jo_raw(&o, "\"");
			jo_hex(&o, st->key_pub, 32);
			jo_raw(&o, "\"");
			jo_key(&o, "sig", 0);
			jo_raw(&o, "\"");
			jo_hex(&o, st->kx_sig, 64);
			jo_raw(&o, "\"}");
			emit(st, &o);
			st->key_sent = 1;
			st->key_sent_ms = st->key_check_ms;
		}
		st->key_check_due = 0;
	}
	return 0;
}

/* One of our lines (ProcessPendingLocked): signed once, sealed for every member with a pair key. */
static void send_pending(ChatState *st, const char *text)
{
	const uint32_t tl = slen(text);
	uint8_t sig[64], nonce[24];
	uint32_t n, pl, i;
	int boxes = 0;
	JsonOut o;

	n = chat_sig_message(st->msg, st->group, st->uid, ++st->seq, text, tl);
	chat_identity_sign(&st->identity, st->msg, n, sig);
	++st->counters.pk_ops;
	pl = chat_plaintext_encode(st->plain, st->seq, sig, text, tl);
	begin(st, &o, "chat-send");
	jo_key(&o, "boxes", 0);
	jo_raw(&o, "{");
	for (i = 0; i < st->nmembers; ++i) {
		const ChatMember *m = &st->members[st->order[i]];
		uint32_t al, bl;
		if (streq(m->uid, st->uid) || !m->has_pair)
			continue;
		chat_rng_bytes(&st->rng, nonce, 24);
		al = chat_box_ad(st->ad, st->group, st->uid, m->uid);
		bl = chat_seal(st->box, m->pair, nonce, st->ad, al, st->plain, pl);
		jo_key(&o, m->uid, boxes == 0);
		jo_raw(&o, "\"");
		jo_hex(&o, st->box, bl);
		jo_raw(&o, "\"");
		++boxes;
	}
	chat_wipe(st->plain, pl);
	if (!boxes) {
		add_system(st, "Nobody can read chat yet.", 0, 0);
		return;
	}
	jo_raw(&o, "}}");
	emit(st, &o);
	++st->counters.sent;
}

/* The queue's oldest line: 1 when it is finished (shown or dropped), 0 when it waits for budget. */
static int receive_one(ChatState *st, ChatQueued *q, uint32_t *budget)
{
	const int slot = find_slot(st, q->from);
	ChatMember *m = slot >= 0 ? &st->members[slot] : 0;
	uint8_t sig[64];
	uint64_t seq;
	uint32_t al, n, elapsed, tokens;
	int pl, cl;
	ChatLine *l;

	if (!m || (q->epoch != EPOCH_UNKNOWN && q->epoch != m->epoch)) {
		++st->counters.drop_stale;
		return 1;
	}
	if (!m->has_pair) {
		++st->counters.drop_member;
		return 1;
	}
	al = chat_box_ad(st->ad, st->group, m->uid, st->uid);
	pl = chat_open(st->plain, m->pair, st->ad, al, q->box, q->len);
	if (pl < 0) {
		++st->counters.drop_box;
		return 1;
	}
	if (chat_plaintext_decode(st->plain, (uint32_t)pl, &seq, sig)) {
		++st->counters.drop_plaintext;
		return 1;
	}
	if (seq <= m->last_seq) {
		++st->counters.drop_replay;
		return 1;
	}
	if (!*budget)
		return 0;
	--*budget;
	++st->counters.pk_ops;
	n = chat_sig_message(st->msg, st->group, m->uid, seq, (const char *)st->plain + CHAT_PLAINTEXT_HEADER,
			     (uint32_t)pl - CHAT_PLAINTEXT_HEADER);
	if (!chat_verify(m->id_key, sig, st->msg, n)) {
		++st->counters.drop_signature;
		return 1;
	}
	m->last_seq = seq;

	/* Per-sender rate, at the time the line arrived (mm limits too; this holds if it doesn't). */
	elapsed = (int32_t)(q->now_ms - m->refilled_ms) > 0 ? q->now_ms - m->refilled_ms : 0;
	if (elapsed > TOKENS_MAX)
		elapsed = TOKENS_MAX;
	tokens = m->tokens + elapsed * 3;
	m->tokens = tokens > TOKENS_MAX ? TOKENS_MAX : tokens;
	m->refilled_ms = q->now_ms;
	if (m->tokens < TOKEN) {
		++st->counters.drop_rate;
		return 1;
	}
	m->tokens -= TOKEN;

	cl = chat_clean((const char *)st->plain + CHAT_PLAINTEXT_HEADER, (uint32_t)pl - CHAT_PLAINTEXT_HEADER,
			CHAT_MAX_MESSAGE_CODE_POINTS, CHAT_MAX_MESSAGE_BYTES, (char *)st->box, CHAT_TEXT_CAP);
	chat_wipe(st->plain, (uint32_t)pl);
	if (cl < 0) {
		++st->counters.drop_text;
		return 1;
	}
	++st->counters.accepted;
	l = add_line(st, CHAT_LINE_MESSAGE);
	cpy(l->text, st->box, (uint32_t)cl + 1);
	scpy(l->uid, m->uid, sizeof l->uid);
	scpy(l->name, m->name, sizeof l->name);
	l->color = color_of(st, slot);
	l->hidden = m->hidden;
	return 1;
}

int chat_step(ChatState *st, uint32_t now_ms, uint32_t max_pk)
{
	uint32_t budget = max_pk;

	/* Online again after a drop in a match group: ask for it back (a room's comes with the room). */
	if (st->kind == CHAT_MATCH && st->rejoin_due) {
		JsonOut o;
		uint32_t i;
		char num[11];
		begin(st, &o, "chat-rejoin");
		jo_key(&o, "members", 0);
		jo_raw(&o, "[");
		for (i = 0; i < st->nmembers; ++i) {
			if (i)
				jo_raw(&o, ",");
			jo_str(&o, st->members[st->order[i]].uid);
		}
		jo_raw(&o, "]}");
		emit(st, &o);
		st->rejoin_due = 0;
		st->rejoin_sent = 1;
		st->rejoin_sent_ms = now_ms;
		log3(st, "asked to rejoin ", st->group, u32s(num, st->nmembers));
	} else if (st->rejoin_due) {
		st->rejoin_due = 0;
		st->rejoin_sent = 1;
		st->rejoin_sent_ms = now_ms;
	} else if (st->rejoin_sent && now_ms - st->rejoin_sent_ms > CHAT_REJOIN_WAIT_MS) {
		leave(st, " (rejoin timed out)");
	}

	if (key_work(st, &budget))
		return 1;
	while (st->npending) {
		char text[CHAT_TEXT_CAP];
		uint32_t i;
		if (st->kind == CHAT_NONE) {
			st->npending = 0;
			break;
		}
		if (!budget)
			return 1;
		scpy(text, st->pending[0], sizeof text);
		for (i = 0; i + 1 < st->npending; ++i)
			cpy(st->pending[i], st->pending[i + 1], CHAT_TEXT_CAP);
		--st->npending;
		--budget;
		send_pending(st, text);
	}
	while (st->queue_count) {
		ChatQueued *q = &st->queue[st->queue_head];
		if (!receive_one(st, q, &budget))
			return 1;
		q->used = 0;
		st->queue_head = (uint8_t)((st->queue_head + 1) % CHAT_MAX_QUEUED);
		--st->queue_count;
	}
	return 0;
}

/* ---- the player's side ---- */

ChatSendResult chat_send(ChatState *st, const char *text, uint32_t len, uint32_t now_ms)
{
	char clean[CHAT_TEXT_CAP];
	uint32_t i, recent = 0;
	int cl, slot;
	ChatLine *l;

	cl = chat_clean(text, len, CHAT_MAX_MESSAGE_CODE_POINTS, CHAT_MAX_MESSAGE_BYTES, clean, sizeof clean);
	if (cl < 0)
		return CHAT_EMPTY;
	if (st->kind == CHAT_NONE)
		return CHAT_NO_GROUP;
	if (!chat_any_reader(st))
		return CHAT_NO_READERS;
	while (st->nsent && now_ms - st->sent_times[0] > 60000) {
		for (i = 0; i + 1 < st->nsent; ++i)
			st->sent_times[i] = st->sent_times[i + 1];
		--st->nsent;
	}
	for (i = 0; i < st->nsent; ++i)
		recent += now_ms - st->sent_times[i] < 5000;
	if (recent >= CHAT_SEND_BURST || st->nsent >= CHAT_SEND_PER_MINUTE || st->npending >= CHAT_MAX_PENDING)
		return CHAT_TOO_FAST;
	st->sent_times[st->nsent++] = now_ms;
	scpy(st->pending[st->npending++], clean, CHAT_TEXT_CAP);

	slot = me_slot(st);
	l = add_line(st, CHAT_LINE_OWN);
	scpy(l->uid, st->uid, sizeof l->uid);
	scpy(l->name, slot >= 0 ? st->members[slot].name : "You", sizeof l->name);
	scpy(l->text, clean, sizeof l->text);
	l->color = color_of(st, slot);
	return CHAT_SENT;
}

void chat_leave_match(ChatState *st)
{
	JsonOut o;
	if (st->kind != CHAT_MATCH)
		return;
	begin(st, &o, "chat-leave");
	jo_raw(&o, "}");
	emit(st, &o);
	leave(st, " (session ended)");
}

void chat_connection_lost(ChatState *st)
{
	int i;
	if (st->kind == CHAT_NONE)
		return;
	if (!st->rejoin_due && !st->rejoin_sent) {
		log3(st, "connection lost in ", st->group, "; rejoining when back online");
		add_system(st, "Lost the connection to the server. Reconnecting...", 0, 0);
	}
	st->rejoin_due = 1;
	st->rejoin_sent = 0;
	st->key_sent = 0;
	for (i = 0; i < CHAT_MAX_MEMBERS; ++i) {
		ChatMember *m = &st->members[i];
		if (!m->used)
			continue;
		if (m->has_kx)
			push_past(m, m->kx, m->last_seq);
		m->has_kx = 0;
		zero(m->kx, 32);
		wipe_pair(m);
		m->last_seq = 0;
		m->offer_pending = 0;
		++m->epoch;
	}
}

/* ---- setup ---- */

void chat_init(ChatState *st, const uint8_t identity_seed[32], const uint8_t random_seed[32],
	       const char *uid, ChatSendFn send, ChatLogFn log, void *ctx)
{
	zero(st, sizeof *st);
	st->send = send;
	st->log = log;
	st->ctx = ctx;
	scpy(st->uid, uid, sizeof st->uid);
	chat_identity_init(&st->identity, identity_seed);
	chat_hex(st->identity_hex, st->identity.pub, 32);
	chat_rng_init(&st->rng, random_seed);
}

void chat_mix_entropy(ChatState *st, const void *data, uint32_t len)
{
	chat_rng_mix(&st->rng, data, len);
}

const char *chat_key_hex(const ChatState *st)
{
	return st->identity_hex;
}

/* ---- the ignore list ---- */

/* Calls back for each of the list's first CHAT_MAX_HIDDEN uids; -1 when it is not the format. */
static int hidden_walk(const char *json, uint32_t len, ChatState *st, const char *uid, int *found)
{
	JsonSpan root, list, item;
	char u[CHAT_UID_LEN + 1];
	uint32_t i, count = 0;

	if (len > 64 * 1024)
		return -1;
	root.p = json;
	root.n = len;
	if (json_get(root, "hidden", &list) || list.n == 0 || list.p[0] != '[')
		return -1;
	for (i = 0; count < CHAT_MAX_HIDDEN && json_item(list, i, &item) == 0; ++i) {
		const int ul = chat_json_string(item.p, item.n, u, CHAT_UID_LEN);
		int k;
		if (ul < 0 || !chat_is_uid(u, (uint32_t)ul))
			continue;
		++count;
		if (uid && streq(u, uid))
			*found = 1;
		if (st)
			for (k = 0; k < CHAT_MAX_MEMBERS; ++k)
				if (st->members[k].used && streq(st->members[k].uid, u))
					found[1 + k] = 1;
	}
	return 0;
}

int chat_hidden_contains(const char *json, uint32_t len, const char *uid)
{
	int found[1 + CHAT_MAX_MEMBERS] = {0};
	if (hidden_walk(json, len, 0, uid, found))
		return -1;
	return found[0];
}

int chat_hidden_apply(ChatState *st, const char *json, uint32_t len)
{
	int found[1 + CHAT_MAX_MEMBERS] = {0}, k;
	if (hidden_walk(json, len, st, 0, found))
		return -1;
	for (k = 0; k < CHAT_MAX_MEMBERS; ++k)
		st->members[k].hidden = (uint8_t)found[1 + k];
	return 0;
}

void chat_set_hidden(ChatState *st, const char *uid, int hidden)
{
	const int slot = find_slot(st, uid);
	if (slot >= 0)
		st->members[slot].hidden = (uint8_t)(hidden != 0);
}

int chat_all_others_hidden(const ChatState *st)
{
	uint32_t i;
	int others = 0;
	for (i = 0; i < st->nmembers; ++i) {
		const ChatMember *m = &st->members[st->order[i]];
		if (streq(m->uid, st->uid))
			continue;
		if (!m->hidden)
			return 0;
		others = 1;
	}
	return others;
}
