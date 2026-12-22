/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 */
#include <string.h>
#include "bo_setup_hash.h"

/* xxHash 0.8.2 (BSD-2-Clause, see NOTICE), inlined: one-shot XXH3 only, no allocation. */
#define XXH_INLINE_ALL
#define XXH_NO_STREAM
#define XXH_NO_STDLIB
#ifdef __PPC__
/* The Wii: the game's REL linker (OSLink) refuses a module whose image is less aligned than the REL
 * asks, and the heap gives 32 bytes. XXH3's 64-byte-aligned secret would make the REL ask for 64.
 * Its scalar code, the only one built for the Wii, needs no alignment. */
#define XXH_ALIGN(n)
#endif
#include "xxhash.h"

#define GAME_GLOBAL_PTR 0x805A00E0u
#define GG_MODE_MELEE 0x08u
#define MODE_MELEE_SIZE 0x320u
#define PAD_CONFIG 0x805B7480u
#define PAD_CONFIG_KEY_SIZE 0xB9u
#define WII_PADS 4u
#define GG_SET_RULE 0x1Cu
#define SET_RULE_KEY_SIZE 0x10u
#define SET_RULE_HANDICAP 5u
#define HANDICAP_STOCK_CONTROL 2u
#define SET_RULE_DAMAGE_GAUGE 0xCu
#define MM_PLAYERS 0x98u
#define MM_PLAYER_SIZE 0x5Cu
#define MM_PLAYER_HANDICAP 0x26u
#define MM_HAZARD 0x29u
#define MM_HAZARD_OFF 0x20u
#define MM_ITEM_SWITCH 0x30u
#define ITEM_SWITCH_SIZE 0x10u
#define CODE_MENU 0x804E0000u
#define CODE_MENU_MAX 0x10000u
#define CODE_MENU_VALUE 8u
#define CODE_MENU_DEFAULT 0x10u
#define CODE_MENU_PAGE_HEADER 0x14u
#define LOCAL_CODE_MENU_KEY_VALUE 0x42480000u
#define SESSION_PLAYERS_OFF 0x0Cu
#define SESSION_PLAYER_SIZE 0x80u
#define SESSION_RESTORE 0x21Fu
#define SESSION_PLAYER_RESTORE_STOCKS 0x3Cu
#define SESSION_PLAYER_RESTORE_DAMAGE 0x7Cu
#define SESSION_RESTORE_FRAMES 0x234u
#define SPECIAL_ROWS_AT 0x18u
#define SPECIAL_ROWS 8u
#define SPECIAL_OTHER 7u
#define OTHER_ALL_STAR 2u
#define ALL_STAR_TABLE 0x80588000u
#define ALL_STAR_SIZE (4u * 0xA0u)
#define ALL_STAR_TABLE2 0x80588300u
#define ALL_STAR_SIZE2 (4u * 0x70u)
#define PPLUS_SPECIAL_HOOK 0x806DF23Cu

/* Guest::Ptr / U32 / Ptr32 (GameplayRollback.cpp): only MEM1 and MEM2. */
static int is_mem(uint32_t addr, uint32_t size)
{
	uint64_t end = (uint64_t)addr + size;
	return (addr >= 0x80000000u && end <= 0x81800000u) || (addr >= 0x90000000u && end <= 0x94000000u);
}

static const uint8_t *gptr(const BoGuest *g, uint32_t addr, uint32_t size)
{
	return is_mem(addr, size) ? g->ptr(g->ctx, addr, size) : 0;
}

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* A u32 that must look like a MEM1/MEM2 pointer; 0 otherwise. */
static uint32_t gptr32(const BoGuest *g, uint32_t addr)
{
	const uint8_t *p = gptr(g, addr, 4);
	uint32_t v = p ? be32(p) : 0;
	return p && is_mem(v, 1) ? v : 0;
}

typedef struct {
	uint8_t *p;
	uint32_t len, cap;
	int overflow;
} Key;

static void put(Key *k, const uint8_t *src, uint32_t n)
{
	if (k->len + n > k->cap) {
		k->overflow = 1;
		return;
	}
	while (n--)
		k->p[k->len++] = *src++;
}

static void put1(Key *k, uint8_t b)
{
	put(k, &b, 1);
}

static int starts_with(const uint8_t *t, uint32_t n, const char *prefix)
{
	uint32_t i;
	for (i = 0; prefix[i]; ++i) {
		if (i >= n || t[i] != (uint8_t)prefix[i])
			return 0;
	}
	return 1;
}

static int contains(const uint8_t *t, uint32_t n, const char *needle)
{
	uint32_t i;
	for (i = 0; i < n; ++i) {
		if (starts_with(t + i, n - i, needle))
			return 1;
	}
	return 0;
}

/* CodeMenuValueLines + AppendCodeMenuValues. */
static void code_menu_values(const BoGuest *g, Key *k)
{
	const uint8_t *m = gptr(g, CODE_MENU, CODE_MENU_MAX);
	const uint32_t end = CODE_MENU_MAX - 0x20;
	uint32_t main_page, o;

	if (!m)
		return;
	main_page = be32(m + 4);
	if (main_page < CODE_MENU + 0x40 || main_page >= CODE_MENU + end || (main_page & 3))
		return;
	o = main_page - CODE_MENU;
	if ((m[o] << 8 | m[o + 1]) != 0)
		return;
	while (o < end) {
		const uint8_t *l, *t;
		uint32_t size, type, text, at, options, tn, percent, i;
		int bad = 0;

		if ((m[o] << 8 | m[o + 1]) == 0)
			o += CODE_MENU_PAGE_HEADER;
		if (o >= end)
			break;
		l = m + o;
		size = (uint32_t)l[0] << 8 | l[1];
		type = l[2];
		text = (uint32_t)l[5] << 8 | l[6];
		if (size < 8 || (size & 3) || type > 8)
			break;
		at = o;
		o += size;
		if (type > 2 || size < 0x20 || size > 0x1000 || at + size > CODE_MENU_MAX)
			continue;
		if (text < 0x1C || text >= size)
			continue;
		options = be32(m + at + 0x18);
		if (type == 0 ? (options < CODE_MENU || options >= CODE_MENU + CODE_MENU_MAX) : text != 0x20)
			continue;
		t = l + text;
		tn = size - text;
		if (!((t[0] >= 'A' && t[0] <= 'Z') || (t[0] >= 'a' && t[0] <= 'z')))
			continue;
		for (percent = 0; percent < tn && t[percent] != '%'; ++percent)
			;
		if (percent == tn)
			continue;
		for (i = 0; i < percent; ++i)
			bad |= t[i] < 0x20 || t[i] >= 0x7F;
		if (bad || contains(t, percent, "Character Select"))
			continue;
		if (starts_with(t, percent, "Volume Ratio:")) {
			const uint8_t v[4] = {0x42, 0x48, 0x00, 0x00}; /* LOCAL_CODE_MENU_KEY_VALUE */
			put(k, v, 4);
		} else {
			const uint8_t *v = gptr(g, CODE_MENU + at +
				(starts_with(t, percent, "Autoskip Results Screen:") ? CODE_MENU_DEFAULT : CODE_MENU_VALUE), 4);
			if (v)
				put(k, v, 4);
		}
	}
}

uint32_t bo_setup_key(const BoGuest *g, uint8_t *out, uint32_t cap)
{
	Key key = {out, 0, cap, 0}, *k = &key;
	const uint8_t *p, *cfg, *r, *restore;
	uint32_t gg, mm, rule, i;

	gg = gptr32(g, GAME_GLOBAL_PTR);
	mm = gg ? gptr32(g, gg + GG_MODE_MELEE) : 0;
	p = mm ? gptr(g, mm, MODE_MELEE_SIZE) : 0;
	if (!p)
		return 0;
	put(k, p + 0x08, 0x20);
	if (k->overflow)
		return 0;
	out[0x0B - 0x08] |= 0x02; /* the damage gauge hidden, on every build */
	for (i = 0; i < 4; ++i) {
		const uint8_t *pl = p + MM_PLAYERS + i * MM_PLAYER_SIZE;
		put1(k, pl[0]);
		put1(k, pl[1]);
		put1(k, pl[4]);
		put1(k, pl[5]);
		if (p[0x08 + 0x0B] != 0)
			put1(k, pl[0x0B]);
	}
	cfg = gptr(g, PAD_CONFIG, PAD_CONFIG_KEY_SIZE);
	if (cfg) {
		uint32_t pad;
		for (pad = 0; pad < 4; ++pad) {
			const uint8_t *layout = cfg + pad * 12;
			uint8_t folded[12];
			if (cfg[0xB5] == WII_PADS + pad || cfg[0xB6] == WII_PADS + pad ||
			    cfg[0xB7] == WII_PADS + pad || cfg[0xB8] == WII_PADS + pad) {
				XXH128_hash_t h = XXH3_128bits(cfg + 0x30 + pad * 0x21, 0x21);
				int b;
				for (b = 0; b < 8; ++b)
					folded[b] = (uint8_t)(h.high64 >> (56 - 8 * b));
				for (b = 0; b < 4; ++b)
					folded[8 + b] = (uint8_t)(h.low64 >> (56 - 8 * b));
				layout = folded;
			}
			put(k, layout, 12);
		}
		put(k, cfg + 0xB5, 4);
	}
	rule = gptr32(g, gg + GG_SET_RULE);
	r = rule ? gptr(g, rule, SET_RULE_KEY_SIZE) : 0;
	if (r) {
		put(k, r, SET_RULE_KEY_SIZE);
		if (!k->overflow)
			out[k->len - SET_RULE_KEY_SIZE + SET_RULE_DAMAGE_GAUGE] = 0;
		if (r[SET_RULE_HANDICAP] == HANDICAP_STOCK_CONTROL) {
			for (i = 0; i < 4; ++i)
				put(k, p + MM_PLAYERS + i * MM_PLAYER_SIZE + MM_PLAYER_HANDICAP, 2);
		}
	}
	put1(k, p[MM_HAZARD] & MM_HAZARD_OFF);
	put(k, p + MM_ITEM_SWITCH, ITEM_SWITCH_SIZE);
	code_menu_values(g, k);
	restore = g->session ? gptr(g, g->session + SESSION_RESTORE, 1) : 0;
	if (restore && *restore) {
		const uint8_t *v;
		for (i = 0; i < 4; ++i) {
			uint32_t pl = g->session + SESSION_PLAYERS_OFF + i * SESSION_PLAYER_SIZE;
			if ((v = gptr(g, pl + SESSION_PLAYER_RESTORE_STOCKS, 1)) != 0)
				put1(k, *v);
			if ((v = gptr(g, pl + SESSION_PLAYER_RESTORE_DAMAGE, 4)) != 0)
				put(k, v, 4);
		}
		if ((v = gptr(g, g->session + SESSION_RESTORE_FRAMES, 4)) != 0)
			put(k, v, 4);
	}
	/* AppendSpecialModes (rule is read again there, as Ptr32 of the same word) */
	r = rule ? gptr(g, rule + SPECIAL_ROWS_AT, SPECIAL_ROWS) : 0;
	if (r && (r[0] | r[1] | r[2] | r[3] | r[4] | r[5] | r[6] | r[7])) {
		uint32_t hook;
		const uint8_t *t;
		put(k, r, SPECIAL_ROWS);
		for (i = 0; i < 4; ++i) {
			const uint8_t *pl = p + MM_PLAYERS + i * MM_PLAYER_SIZE;
			put1(k, (uint8_t)(pl[0x1B] & ~0x40));
			put(k, pl + 0x1C, 1);
			put(k, pl + 0x22, 4);
			put(k, pl + 0x3C, 8);
			put(k, pl + 0x48, 4);
		}
		put(k, p + 0x50, 4);
		/* Upstream reads the hook with Ptr32, which takes only a MEM1/MEM2 pointer: a branch
		 * (opcode 18, 0x48xxxxxx) never is one, so the roster tables never go in. Kept so. */
		hook = gptr32(g, PPLUS_SPECIAL_HOOK);
		if (r[SPECIAL_OTHER] == OTHER_ALL_STAR && hook && (hook >> 26) == 18) {
			if ((t = gptr(g, ALL_STAR_TABLE, ALL_STAR_SIZE)) != 0)
				put(k, t, ALL_STAR_SIZE);
			if ((t = gptr(g, ALL_STAR_TABLE2, ALL_STAR_SIZE2)) != 0)
				put(k, t, ALL_STAR_SIZE2);
		}
	}
	return k->overflow ? 0 : k->len;
}

uint64_t bo_setup_hash(uint8_t *key, uint32_t len, uint32_t start_frame, uint8_t countdown_version)
{
	if (len == 0)
		return 0;
	key[len] = (uint8_t)(start_frame >> 24);
	key[len + 1] = (uint8_t)(start_frame >> 16);
	key[len + 2] = (uint8_t)(start_frame >> 8);
	key[len + 3] = (uint8_t)start_frame;
	key[len + 4] = countdown_version;
	return XXH3_64bits(key, len + 5);
}

void bo_game_uid(const char *match_id, uint32_t game, uint32_t seed, uint32_t match_index, const uint8_t *key,
		 uint32_t key_len, uint8_t out[16])
{
	static uint8_t id[128 + 12 + BO_SETUP_KEY_MAX];
	const uint32_t v[3] = {game, seed, match_index};
	uint32_t n = 0, i;
	XXH128_hash_t h;
	while (match_id[n] && n < 128) {
		id[n] = (uint8_t)match_id[n];
		++n;
	}
	for (i = 0; i < 12; ++i)
		id[n++] = (uint8_t)(v[i / 4] >> (8 * (i % 4)));
	memcpy(id + n, key, key_len);
	h = XXH3_128bits(id, n + key_len);
	for (i = 0; i < 8; ++i) {
		out[i] = (uint8_t)(h.high64 >> (56 - 8 * i));
		out[8 + i] = (uint8_t)(h.low64 >> (56 - 8 * i));
	}
}
