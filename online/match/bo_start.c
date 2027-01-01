/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_start.c: the match start's memory work, ported from Brawl Online (see bo_start.h). GS =
 * upstream core/src/Rollback/GameplaySession.cpp, GR = core/src/Rollback/GameplayRollback.cpp, at
 * the commit upstream.lock names.
 */
#include "bo_start.h"

/* Addresses (GameplayRollback.h Addr, GS constants) */
#define SCENE_MANAGER_PTR 0x805A0060u
#define APPLICATION_PTR 0x8059FFACu
#define APP_FRAME_COUNTER_OFF 0x100u
#define GAME_FRAME 0x901812A0u
#define MTRAND_DEFAULT_SEED 0x805A00BCu
#define MTRAND_OTHER_SEED 0x805A0424u
#define LIBC_RAND_NEXT 0x8059FF58u
#define GAME_GLOBAL_PTR 0x805A00E0u
#define GG_MODE_MELEE 0x08u
#define GG_RECORD 0x24u
#define RECORD_SCREEN (0x810u + 0x28u)
#define SCREEN_BITS 0xC0u
#define TASK_SCHEDULER_PTR 0x805A0068u
#define INIT_BLOCK_OFFSET 0x08u
#define STAGE_PTR 0x80B8A428u
#define STAGE_START_POS 0x1B4u
#define STEX 0x8053F000u
#define STEX_MAGIC 0x53544558u
#define STEX_STAGE (STEX - 0x80u)
#define STEX_PICKED (STEX - 0x7Eu)
#define MM_STAGE_KIND (INIT_BLOCK_OFFSET + 0x12u)
#define MM_PLAYERS 0x98u
#define MM_PLAYER_SIZE 0x5Cu
#define STAGE_ONLINE_TRAINING 0x37u
#define TASK_ID_OFF 0x28u
#define TASK_NEXT_OFF 8u
#define SCHED_LISTS 0x14u
#define SCHED_LIST_COUNT 17u
#define SCHED_SUSPEND_LIST 0x130u
#define KEPT_TASK_ID_BASE 0x7FFF0000u
#define NAME_UNKNOWN 0xFF /* a task name that reads "?" */

/* ---- guest access (GR:53-103: IsMemAddr, Guest::Ptr / U32 / Ptr32) */

/* IsMemAddr: [a, a+n) inside MEM1 or MEM2 (all 64 MB of it, as Dolphin maps it). */
static int mem_addr(uint32_t a, uint32_t n)
{
	if (a >= 0x80000000u && a < 0x81800000u && n <= 0x81800000u - a)
		return 1;
	return a >= 0x90000000u && a < 0x94000000u && n <= 0x94000000u - a;
}

static const uint8_t *rp(const BoMem *m, uint32_t a, uint32_t n)
{
	return m->r.ptr(m->r.ctx, a, n);
}

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static int rd32(const BoMem *m, uint32_t a, uint32_t *v)
{
	const uint8_t *p = rp(m, a, 4);
	if (!p)
		return 0;
	*v = be32(p);
	return 1;
}

/* Guest::Ptr32: a word that must look like a MEM1/MEM2 address */
static int ptr32(const BoMem *m, uint32_t a, uint32_t *v)
{
	return rd32(m, a, v) && mem_addr(*v, 1);
}

static uint32_t u32_or0(const BoMem *m, uint32_t a)
{
	uint32_t v;
	return rd32(m, a, &v) ? v : 0;
}

/* WriteU32 (GS:1170-1174, Dolphin's CopyToEmu): nothing where it cannot be written */
static int wr32(const BoMem *m, uint32_t a, uint32_t v)
{
	uint8_t *p = m->w(m->r.ctx, a, 4);
	if (!p)
		return -1;
	put32(p, v);
	return 0;
}

static int wr8(const BoMem *m, uint32_t a, uint8_t v)
{
	uint8_t *p = m->w(m->r.ctx, a, 1);
	if (!p)
		return -1;
	*p = v;
	return 0;
}

/* ModeMeleeAddr (GS:1509-1515) */
static int mode_melee(const BoMem *m, uint32_t *mm)
{
	uint32_t gg;
	return ptr32(m, GAME_GLOBAL_PTR, &gg) && ptr32(m, gg + GG_MODE_MELEE, mm);
}

/* ---- seeds */

/* [rand.util.seedseq] generate; T(x) = x ^ (x >> 27); everything mod 2^32. */
void bo_seed_seq(const uint32_t *v, uint32_t s, uint32_t *out, uint32_t n)
{
	uint32_t t, p, q, mcount, k, i;
	if (n == 0)
		return;
	for (i = 0; i < n; ++i)
		out[i] = 0x8b8b8b8bu;
	t = n >= 623 ? 11 : n >= 68 ? 7 : n >= 39 ? 5 : n >= 7 ? 3 : (n - 1) / 2;
	p = (n - t) / 2;
	q = p + t;
	mcount = s + 1 > n ? s + 1 : n;
	for (k = 0; k < mcount; ++k) {
		uint32_t x = out[k % n] ^ out[(k + p) % n] ^ out[(k + n - 1) % n];
		uint32_t r1 = 1664525u * (x ^ (x >> 27));
		uint32_t r2 = r1 + (k == 0 ? s : k <= s ? k % n + v[k - 1] : k % n);
		out[(k + p) % n] += r1;
		out[(k + q) % n] += r2;
		out[k % n] = r2;
	}
	for (k = mcount; k < mcount + n; ++k) {
		uint32_t x = out[k % n] + out[(k + p) % n] + out[(k + n - 1) % n];
		uint32_t r3 = 1566083941u * (x ^ (x >> 27));
		uint32_t r4 = r3 - k % n;
		out[(k + p) % n] ^= r3;
		out[(k + q) % n] ^= r4;
		out[k % n] = r4;
	}
}

/* MatchSeeds (GS:1869-1877) */
void bo_match_seeds(uint32_t session_seed, uint32_t match_index, uint32_t out[3])
{
	uint32_t v[3];
	v[0] = session_seed;
	v[1] = match_index;
	v[2] = 0x50502b31u;
	bo_seed_seq(v, 3, out, 3);
	out[0] &= 0x7fffffffu;
	out[1] &= 0x7fffffffu;
}

void bo_write_seeds(const BoMem *m, const uint32_t seeds[3])
{
	wr32(m, MTRAND_DEFAULT_SEED, seeds[0]);
	wr32(m, MTRAND_OTHER_SEED, seeds[1]);
	wr32(m, LIBC_RAND_NEXT, seeds[2]);
}

/* ---- init block */

/* InitBlock (GS:1517-1524) */
int bo_init_block(const BoMem *m, uint8_t out[BO_INIT_BLOCK_SIZE])
{
	uint32_t mm, i;
	const uint8_t *p;
	if (!mode_melee(m, &mm) || !(p = rp(m, mm + INIT_BLOCK_OFFSET, BO_INIT_BLOCK_SIZE)))
		return -1;
	for (i = 0; i < BO_INIT_BLOCK_SIZE; ++i)
		out[i] = p[i];
	return 0;
}

/* GS:11744-11750: the merged block written over mm+0x08 */
int bo_write_init_block(const BoMem *m, const uint8_t in[BO_INIT_BLOCK_SIZE])
{
	uint32_t mm, i;
	uint8_t *p;
	if (!mode_melee(m, &mm) || !(p = m->w(m->r.ctx, mm + INIT_BLOCK_OFFSET, BO_INIT_BLOCK_SIZE)))
		return -1;
	for (i = 0; i < BO_INIT_BLOCK_SIZE; ++i)
		p[i] = in[i];
	return 0;
}

/* MergeInitBlock (PeerData.cpp:306-331) */
int bo_merge_init_block(const uint8_t mine[BO_INIT_BLOCK_SIZE], const uint8_t host[BO_INIT_BLOCK_SIZE],
			uint8_t out[BO_INIT_BLOCK_SIZE])
{
	uint32_t i;
	int rejected = host[BO_INIT_BLOCK_VARIANT] > BO_MAX_STAGE_VARIANT;
	for (i = 0; i < BO_INIT_BLOCK_SIZE; ++i)
		rejected |= i != BO_INIT_BLOCK_VARIANT && mine[i] != host[i];
	for (i = 0; i < BO_INIT_BLOCK_SIZE; ++i)
		out[i] = i == BO_INIT_BLOCK_VARIANT && !rejected ? host[i] : mine[i];
	return rejected;
}

/* ---- scenes */

/* GR:132-151: the online waiting room (Online Training, fewer than two players) */
int bo_waiting_room(const BoMem *m)
{
	uint32_t mm, i;
	int players = 0;
	const uint8_t *p;
	if (!mode_melee(m, &mm) || !(p = rp(m, mm, MM_PLAYERS + 4 * MM_PLAYER_SIZE)))
		return 0;
	if (((uint32_t)p[0x1A] << 8 | p[0x1B]) != STAGE_ONLINE_TRAINING)
		return 0;
	for (i = 0; i < 4; ++i)
		players += p[MM_PLAYERS + i * MM_PLAYER_SIZE + 1] <= 1; /* human or CPU */
	return players < 2;
}

/* CStr(name, 32) == "scMelee" for the scene whose pointer is at `at` (GR:105-122, 158-174) */
static int scene_is_melee(const BoMem *m, uint32_t at)
{
	static const char want[8] = "scMelee";
	uint32_t scene, name, i;
	const uint8_t *p;
	if (!ptr32(m, at, &scene) || !ptr32(m, scene, &name) || !(p = rp(m, name, 8)))
		return 0;
	for (i = 0; i < 8; ++i) {
		if (p[i] != (uint8_t)want[i])
			return 0;
	}
	return 1;
}

int bo_scene_melee(const BoMem *m)
{
	uint32_t mgr;
	return ptr32(m, SCENE_MANAGER_PTR, &mgr) && scene_is_melee(m, mgr + 4) && !bo_waiting_room(m);
}

int bo_next_scene_melee(const BoMem *m)
{
	uint32_t mgr;
	return ptr32(m, SCENE_MANAGER_PTR, &mgr) && scene_is_melee(m, mgr + 8) && !bo_waiting_room(m);
}

uint32_t bo_frame_counter(const BoMem *m)
{
	return u32_or0(m, GAME_FRAME + 4);
}

/* IsSimStart (GS:8186-8192) */
int bo_is_sim_start(const BoMem *m, uint32_t *fc)
{
	const uint32_t f = u32_or0(m, GAME_FRAME + 4), pc = u32_or0(m, GAME_FRAME + 0x14);
	*fc = f;
	return f == 1 && pc > f;
}

/* ---- substage and screen */

int bo_pin_substage(const BoMem *m, uint32_t seed0, int file_load, int *late)
{
	/* AgreedSubstage (GS:11608-11641), Network branch */
	const uint8_t *stex = rp(m, STEX_STAGE, 0x80 + 0x17 + 1), *stage = 0, *file, *picked, *variant;
	uint32_t mm = 0, magic, flags, operation, range, agreed, was_picked, was, now;
	const int have_mm = mode_melee(m, &mm);
	*late = 0;
	if (have_mm)
		stage = rp(m, mm + MM_STAGE_KIND, 2);
	if (!stex || !stage || !rd32(m, STEX, &magic) || magic != STEX_MAGIC || bo_waiting_room(m))
		return -1;
	file = stex + 0x80;
	flags = (uint32_t)file[0x14] << 8 | file[0x15];
	operation = file[0x16];
	range = file[0x17];
	if (stex[0] != stage[0] || stex[1] != stage[1] || (flags & (0x20 | 0x08)) || operation == 0 ||
	    operation == 0xFF || range == 0)
		return -1;
	agreed = (seed0 >> 8) % range;
	/* PinSubstage (GS:11644-11671) */
	picked = rp(m, STEX_PICKED, 1);
	variant = have_mm ? rp(m, mm + INIT_BLOCK_OFFSET + BO_INIT_BLOCK_VARIANT, 1) : 0;
	if (!picked || !variant)
		return -1;
	was_picked = *picked;
	was = *variant;
	now = file_load || was_picked == 0xFF ? agreed : was_picked;
	if (now != was_picked)
		wr8(m, STEX_PICKED, (uint8_t)now);
	if (now != was)
		wr8(m, mm + INIT_BLOCK_OFFSET + BO_INIT_BLOCK_VARIANT, (uint8_t)now);
	*late = now != agreed;
	return (int)now;
}

static int screen_addr(const BoMem *m, uint32_t *a)
{
	uint32_t gg, record;
	if (!ptr32(m, GAME_GLOBAL_PTR, &gg) || !ptr32(m, gg + GG_RECORD, &record) ||
	    !rp(m, record + RECORD_SCREEN, 1))
		return 0;
	*a = record + RECORD_SCREEN;
	return 1;
}

int bo_screen_setting(const BoMem *m)
{
	uint32_t a;
	return screen_addr(m, &a) ? *rp(m, a, 1) : -1;
}

/* PinScreenSetting (GS:1188-1205) */
int bo_pin_screen(const BoMem *m)
{
	uint32_t a;
	uint8_t was, now;
	if (!screen_addr(m, &a))
		return -1;
	was = *rp(m, a, 1);
	now = (uint8_t)((was & ~SCREEN_BITS) | SCREEN_BITS);
	if (now != was)
		wr8(m, a, now);
	return was;
}

/* ---- sync block */

/* StageStartPosAddr (GS:1778-1785) */
static int start_pos_addr(const BoMem *m, uint32_t *a)
{
	uint32_t stage;
	if (!ptr32(m, STAGE_PTR, &stage) || !rp(m, stage + STAGE_START_POS, 16))
		return 0;
	*a = stage + STAGE_START_POS;
	return 1;
}

/* ReadSyncBlock (GS:1787-1806) */
void bo_read_sync(const BoMem *m, BoSync *b)
{
	const uint8_t *p = rp(m, GAME_FRAME, BO_GAME_FRAME_SIZE);
	uint32_t i, app, sp;
	for (i = 0; i < BO_GAME_FRAME_SIZE; ++i)
		b->game_frame[i] = p ? p[i] : 0;
	b->app = ptr32(m, APPLICATION_PTR, &app) ? u32_or0(m, app + APP_FRAME_COUNTER_OFF) : 0;
	b->rng[0] = u32_or0(m, MTRAND_DEFAULT_SEED);
	b->rng[1] = u32_or0(m, MTRAND_OTHER_SEED);
	b->rng[2] = u32_or0(m, LIBC_RAND_NEXT);
	b->serial = u32_or0(m, BO_OBJECT_SERIAL_COUNTER);
	b->has_start_pos = (uint8_t)start_pos_addr(m, &sp);
	for (i = 0; i < 4; ++i)
		b->start_pos[i] = b->has_start_pos ? u32_or0(m, sp + 4 * i) : 0;
}

/* PeerData::IsPermutation (PeerData.cpp:382-385): the same four words in any order */
static int is_permutation(const uint32_t a[4], const uint32_t b[4])
{
	int i, j, na, nb;
	for (i = 0; i < 4; ++i) {
		na = nb = 0;
		for (j = 0; j < 4; ++j) {
			na += a[j] == a[i];
			nb += b[j] == a[i];
		}
		if (na != nb)
			return 0;
	}
	return 1;
}

/* WriteSyncBlock (GS:1808-1866) */
static int live_tasks(const BoMem *m, uint32_t *scratch, uint32_t scratch_words);

uint32_t bo_write_sync(const BoMem *m, const BoSync *b, uint32_t *scratch, uint32_t scratch_words,
		       uint32_t *counter)
{
	uint32_t flags = 0, i, app, sp;
	const uint8_t *mine = rp(m, GAME_FRAME, BO_GAME_FRAME_SIZE);
	if (mine) {
		uint8_t frame[BO_GAME_FRAME_SIZE];
		uint8_t *dst;
		for (i = 0; i < BO_GAME_FRAME_SIZE; ++i)
			frame[i] = mine[i];
		for (i = 0; i < 4; ++i) {
			frame[0x04 + i] = b->game_frame[0x04 + i];
			frame[0x14 + i] = b->game_frame[0x14 + i];
		}
		/* std::isfinite of the big-endian float: exponent not all ones */
		if (((be32(b->game_frame + 0x0C) >> 23) & 0xFF) != 0xFF) {
			for (i = 0; i < 4; ++i)
				frame[0x0C + i] = b->game_frame[0x0C + i];
		}
		for (i = 0; i < 4; ++i) {
			if (frame[i] != b->game_frame[i] || frame[0x08 + i] != b->game_frame[0x08 + i] ||
			    frame[0x10 + i] != b->game_frame[0x10 + i])
				flags |= BO_SYNC_GF_DIFFERS;
		}
		dst = m->w(m->r.ctx, GAME_FRAME, BO_GAME_FRAME_SIZE);
		if (dst) {
			for (i = 0; i < BO_GAME_FRAME_SIZE; ++i)
				dst[i] = frame[i];
		}
	}
	if (ptr32(m, APPLICATION_PTR, &app))
		wr32(m, app + APP_FRAME_COUNTER_OFF, b->app);
	wr32(m, MTRAND_DEFAULT_SEED, b->rng[0]);
	wr32(m, MTRAND_OTHER_SEED, b->rng[1]);
	wr32(m, LIBC_RAND_NEXT, b->rng[2]);
	/* the host's task id counter, or above this match's tasks when theirs have ids from there up
	 * (TaskIdCounterFrom): none of them is given another id at the barrier */
	{
		const int n = live_tasks(m, scratch, scratch_words);
		uint32_t next = b->serial;
		if (n == BO_RELINK_REFUSED)
			flags |= BO_SYNC_IDS_REFUSED;
		for (i = 0; n > 0 && i < (uint32_t)n; ++i) {
			const uint32_t id = scratch[2 * i + 1] == 0xFFFFFFFFu ? 0 : scratch[2 * i + 1];
			if (id >= next && id < KEPT_TASK_ID_BASE)
				next = id + 1;
		}
		wr32(m, BO_OBJECT_SERIAL_COUNTER, next);
		*counter = next;
	}
	if (start_pos_addr(m, &sp) && b->has_start_pos) {
		uint32_t cur[4];
		int same = 1;
		for (i = 0; i < 4; ++i) {
			cur[i] = u32_or0(m, sp + 4 * i);
			same &= cur[i] == b->start_pos[i];
		}
		if (!same && !is_permutation(cur, b->start_pos)) {
			flags |= BO_SYNC_START_KEPT;
		} else if (!same) {
			for (i = 0; i < 4; ++i)
				wr32(m, sp + 4 * i, b->start_pos[i]);
			flags |= BO_SYNC_START_TAKEN;
		}
	}
	return flags;
}

/* ---- tasks */

/* TASK_LISTS (GS:1601-1611): head base, prev and next offsets, count */
static const struct {
	uint32_t head, prev, next, count;
} kinds[3] = {{0x14, 4, 8, 17}, {0x58, 0xC, 0x10, 40}, {0xF8, 0x14, 0x18, 14}};

/* A task's name as ReadTaskLists reads it (GS:1626-1628): "" when +0 is not a pointer (*np = 0,
 * length 0), else the bytes up to the NUL within 48 (the length), else "?" (NAME_UNKNOWN). */
static uint32_t task_name(const BoMem *m, uint32_t t, uint32_t *np)
{
	uint32_t i;
	const uint8_t *p;
	if (!ptr32(m, t, np)) {
		*np = 0;
		return 0;
	}
	for (i = 0; i < BO_TASK_NAME_READ; ++i) {
		if (!(p = rp(m, *np + i, 1)))
			return NAME_UNKNOWN;
		if (!*p)
			return i;
	}
	return NAME_UNKNOWN;
}

int bo_task_order_names(const BoMem *m, BoTaskOrder *out)
{
	uint32_t sched = 0, li = 0, k, i, len = 0;
	const int have = ptr32(m, TASK_SCHEDULER_PTR, &sched);
	out->lists = BO_TASK_LISTS;
	for (k = 0; k < 3; ++k) {
		for (i = 0; i < kinds[k].count; ++i, ++li) {
			uint32_t t = 0, n = 0, np, nl, c, j;
			int ok = have && ptr32(m, sched + kinds[k].head + 4 * i, &t);
			for (; ok && n < BO_TASK_WALK_MAX; ++n) {
				nl = task_name(m, t, &np);
				c = nl == NAME_UNKNOWN ? 1 : nl;
				if (len + c + 1 > BO_TASK_ORDER_TEXT)
					return -1;
				if (nl == NAME_UNKNOWN)
					out->names[len] = '?';
				for (j = 0; j < c && nl != NAME_UNKNOWN; ++j)
					out->names[len + j] = (char)*rp(m, np + j, 1);
				len += c;
				out->names[len++] = 0;
				ok = ptr32(m, t + kinds[k].next, &t);
			}
			out->counts[li] = (uint16_t)n;
		}
	}
	out->len = len;
	return 0;
}

/* The name at *pos of a task order (moved past it) and its length. */
static const char *want_name(const BoTaskOrder *w, uint32_t *pos, uint32_t *len)
{
	const char *s = w->names + *pos;
	uint32_t n = 0;
	while (*pos + n < w->len && s[n])
		++n;
	*len = n;
	*pos += n + (*pos + n < w->len);
	return s;
}

/* Our task's name (np, nl as task_name gives them) equals a wanted one */
static int name_eq(const BoMem *m, uint32_t np, uint32_t nl, const char *w, uint32_t wl)
{
	uint32_t i;
	const uint8_t *p;
	if (nl == NAME_UNKNOWN)
		return wl == 1 && w[0] == '?';
	if (nl != wl)
		return 0;
	for (i = 0; i < nl; ++i) {
		if (!(p = rp(m, np + i, 1)) || *p != (uint8_t)w[i])
			return 0;
	}
	return 1;
}

/* ApplyTaskOrder (GS:1655-1700). Upstream reads every list first (ReadTaskLists), then writes list
 * by list; here the reads and checks of every list come first and build the plan (each changed
 * list's head word and new order) in the scratch, and only a complete plan is written, in
 * upstream's order of writes: so the memory afterwards is upstream's, and nothing is written when
 * a check fails. */
int bo_apply_task_order(const BoMem *m, const BoTaskOrder *want, uint32_t *scratch, uint32_t scratch_words)
{
	uint32_t *addr = scratch, *namep = scratch + BO_TASK_WALK_MAX;
	uint8_t *nlen = (uint8_t *)(scratch + 2 * BO_TASK_WALK_MAX);
	uint32_t *used = scratch + 2 * BO_TASK_WALK_MAX + BO_TASK_WALK_MAX / 4;
	uint32_t *plan = used + BO_TASK_WALK_MAX / 32;
	uint32_t plan_cap, plan_n = 0, sched, li = 0, k, i, wpos = 0;
	int changed = 0, failed = 0;

	if (scratch_words < BO_START_SCRATCH_MIN)
		return BO_RELINK_REFUSED;
	plan_cap = scratch_words - (uint32_t)(plan - scratch);
	if (!ptr32(m, TASK_SCHEDULER_PTR, &sched) || want->lists != BO_TASK_LISTS)
		return -1;
	for (k = 0; k < 3 && !failed; ++k) {
		for (i = 0; i < kinds[k].count && !failed; ++i, ++li) {
			uint32_t t = 0, n = 0, j, e, start = wpos, wl, *order;
			const uint32_t head = sched + kinds[k].head + 4 * i;
			const char *w;
			int ok = ptr32(m, head, &t), same;
			for (; ok && n < BO_TASK_WALK_MAX; ++n) {
				addr[n] = t;
				nlen[n] = (uint8_t)task_name(m, t, &namep[n]);
				ok = ptr32(m, t + kinds[k].next, &t);
			}
			/* names == want[li] */
			same = n == want->counts[li];
			for (j = 0; j < want->counts[li]; ++j) {
				w = want_name(want, &wpos, &wl);
				if (same && !name_eq(m, namep[j], nlen[j], w, wl))
					same = 0;
			}
			if (same)
				continue;
			/* the sorted names differ: -1, the lists before this one relinked */
			if (n != want->counts[li]) {
				failed = 1;
				break;
			}
			if (plan_n + 2 + n > plan_cap)
				return BO_RELINK_REFUSED;
			plan[plan_n] = li;
			plan[plan_n + 1] = n;
			order = plan + plan_n + 2;
			for (j = 0; j < (n + 31) / 32; ++j)
				used[j] = 0;
			/* each wanted name takes our first unused task of that name (the pools' deque) */
			wpos = start;
			for (j = 0; j < n && !failed; ++j) {
				w = want_name(want, &wpos, &wl);
				for (e = 0; e < n; ++e) {
					if (!(used[e / 32] >> (e % 32) & 1) && name_eq(m, namep[e], nlen[e], w, wl))
						break;
				}
				if (e == n) {
					failed = 1;
					break;
				}
				used[e / 32] |= 1u << (e % 32);
				order[j] = addr[e];
			}
			if (failed)
				break;
			/* every word this list's relink writes */
			if (!m->w(m->r.ctx, head, 4))
				return BO_RELINK_REFUSED;
			for (j = 0; j < n; ++j) {
				if (!m->w(m->r.ctx, order[j] + kinds[k].prev, 4) ||
				    !m->w(m->r.ctx, order[j] + kinds[k].next, 4))
					return BO_RELINK_REFUSED;
			}
			plan_n += 2 + n;
			++changed;
		}
	}
	/* the plan, written as upstream writes it */
	for (k = 0; k < plan_n;) {
		const uint32_t l = plan[k], n = plan[k + 1], *order = plan + k + 2;
		uint32_t kind = l < 17 ? 0 : l < 57 ? 1 : 2, j;
		const uint32_t idx = l - (kind == 0 ? 0 : kind == 1 ? 17 : 57);
		wr32(m, sched + kinds[kind].head + 4 * idx, order[0]);
		for (j = 0; j < n; ++j) {
			wr32(m, order[j] + kinds[kind].prev, j ? order[j - 1] : 0);
			wr32(m, order[j] + kinds[kind].next, j + 1 < n ? order[j + 1] : 0);
		}
		k += 2 + n;
	}
	return failed ? -1 : changed;
}

/* LiveTasks: every task in the scheduler's lists and its id, in the scratch in pairs (an id that
 * cannot be read as 0xFFFFFFFF). Their number, or BO_RELINK_REFUSED when they do not fit. */
static int live_tasks(const BoMem *m, uint32_t *scratch, uint32_t scratch_words)
{
	uint32_t sched, n = 0, i, j;
	if (!ptr32(m, TASK_SCHEDULER_PTR, &sched))
		return 0;
	for (i = 0; i <= SCHED_LIST_COUNT; ++i) {
		const uint32_t head = i < SCHED_LIST_COUNT ? SCHED_LISTS + 4 * i : SCHED_SUSPEND_LIST;
		uint32_t t = 0, c;
		int ok = ptr32(m, sched + head, &t);
		for (c = 0; ok && c < BO_TASK_WALK_MAX; ++c) {
			for (j = 0; j < n && scratch[2 * j] != t; ++j)
				;
			if (j < n) /* seen.insert(t) failed: this walk ends */
				break;
			if (2 * n + 2 > scratch_words)
				return BO_RELINK_REFUSED;
			scratch[2 * n] = t;
			if (!rd32(m, t + TASK_ID_OFF, &scratch[2 * n + 1]))
				scratch[2 * n + 1] = 0xFFFFFFFFu;
			++n;
			ok = ptr32(m, t + TASK_NEXT_OFF, &t);
		}
	}
	return (int)n;
}

/* MoveTaskIdsOutOf: the tasks and their ids as read before any write (live_tasks; an unreadable id
 * is neither kept nor moved). An id given out here is always below the next one tried, so "held"
 * needs only the ids read. */
int bo_move_task_ids(const BoMem *m, uint32_t counter, uint32_t *scratch, uint32_t scratch_words)
{
	uint32_t n, i, j, next = KEPT_TASK_ID_BASE;
	int moved = 0;
	const int got = live_tasks(m, scratch, scratch_words);
	if (got <= 0)
		return got;
	n = (uint32_t)got;
	for (i = 0; i < n; ++i) {
		const uint32_t id = scratch[2 * i + 1];
		if (id >= counter && id < KEPT_TASK_ID_BASE && !m->w(m->r.ctx, scratch[2 * i] + TASK_ID_OFF, 4))
			return BO_RELINK_REFUSED;
	}
	for (i = 0; i < n; ++i) {
		const uint32_t id = scratch[2 * i + 1];
		if (id < counter || id >= KEPT_TASK_ID_BASE)
			continue;
		for (j = 0; j < n;) { /* while (kept.contains(next)) ++next */
			const uint32_t h = scratch[2 * j + 1];
			if (h == next && h >= KEPT_TASK_ID_BASE && h < 0x80000000u) {
				++next;
				j = 0;
			} else {
				++j;
			}
		}
		wr32(m, scratch[2 * i] + TASK_ID_OFF, next);
		++next;
		++moved;
	}
	return moved;
}

/* ---- pads */

/* IsWiiPad (GR:2224-2229) */
int bo_is_wii_pad(const uint8_t pad[BO_PAD_SIZE])
{
	return pad[0x3C] == 0 && pad[0x3D] == 0 && pad[0x3E] == 0 && pad[0x3F] >= 1 && pad[0x3F] <= 3;
}

/* SampleHold (GS:8221-8229) */
uint16_t bo_sample_hold(const uint8_t pad[BO_PAD_SIZE])
{
	const uint16_t type = bo_is_wii_pad(pad) ? (uint16_t)(pad[0x3F] << BO_HOLD_TYPE_SHIFT) : 0;
	if (pad[0x38] != 0)
		return type;
	return (uint16_t)((((uint32_t)pad[2] << 8 | pad[3]) & BO_HOLD_BUTTONS) | type);
}

/* CountdownSlots (GS:8665-8688) with CountdownLive always 0 */
void bo_countdown_slots(uint32_t ports, int holds_valid, const uint16_t holds[4],
			uint8_t out[4 * BO_PAD_SIZE])
{
	uint32_t port, i;
	if (!ports)
		ports = 0x3;
	for (i = 0; i < 4 * BO_PAD_SIZE; ++i)
		out[i] = 0;
	for (port = 0; port < 4; ++port) {
		uint8_t *pad = out + port * BO_PAD_SIZE;
		uint16_t hold;
		if (!(ports & (1u << port))) {
			pad[0x38] = 0xFF;
			continue;
		}
		hold = (uint16_t)(holds_valid ? holds[port] & BO_HOLD_BUTTONS : 0);
		pad[2] = pad[6] = (uint8_t)(hold >> 8);
		pad[3] = pad[7] = (uint8_t)hold;
		if (holds_valid)
			pad[0x3F] = (uint8_t)((holds[port] & BO_HOLD_TYPE_MASK) >> BO_HOLD_TYPE_SHIFT);
	}
}

/* ---- the running match (S4) */

void bo_sanitize_pad(uint8_t pad[BO_PAD_SIZE])
{
	const uint8_t err = pad[0x38];
	uint32_t off;
	if (pad[0x3C] != 0 || pad[0x3D] != 0 || pad[0x3E] != 0 || pad[0x3F] > 3)
		pad[0x3C] = pad[0x3D] = pad[0x3E] = pad[0x3F] = 0;
	if (err != 0x00 && err != 0xFF && err != 0xFE && err != 0xFD)
		pad[0x38] = 0;
	/* !isfinite(f) || fabs(f) > 1e6f: on the magnitude's bits, both are "above 1e6's" (0x49742400):
	 * IEEE floats of one sign order as their bits do, and Inf/NaN (exponent 0xFF) are above it */
	for (off = 0x18; off <= 0x2C; off += 4) {
		if ((be32(pad + off) & 0x7FFFFFFFu) > 0x49742400u)
			pad[off] = pad[off + 1] = pad[off + 2] = pad[off + 3] = 0;
	}
}

void bo_keep_port_type(uint8_t pad[BO_PAD_SIZE], uint16_t hold)
{
	const uint8_t type = (uint8_t)((hold & BO_HOLD_TYPE_MASK) >> BO_HOLD_TYPE_SHIFT);
	if (type == 0 || bo_is_wii_pad(pad))
		return;
	pad[0x3C] = pad[0x3D] = pad[0x3E] = 0;
	pad[0x3F] = type;
}

void bo_holds_after_countdown(uint8_t pad[BO_PAD_SIZE], uint16_t hold, uint32_t game_frame,
			      uint32_t holds_until)
{
	const uint16_t b = (uint16_t)(hold & BO_HOLD_BUTTONS);
	if (!holds_until || game_frame >= holds_until)
		return;
	pad[2] |= (uint8_t)(b >> 8);
	pad[3] |= (uint8_t)b;
	pad[6] |= (uint8_t)(b >> 8);
	pad[7] |= (uint8_t)b;
}

#define FT_ENTRIES_PTR 0x80624780u
#define FT_ENTRY_COUNT 0x80624784u
#define FT_ENTRY_SIZE 0x244u
#define OWNER_LEDGE_GRABS 0x8F0u
#define SESSION_LEDGE_GRAB_LIMIT 0x2E9u
#define MODE_MELEE_SIZE_READ 0x320u /* MODE_MELEE_SIZE: ReadFighterFields needs the whole struct mapped */

/* zlib's CRC-32 register fed one host-order (little-endian) word: XOR it in, step 32 bits */
static uint32_t crc_word(uint32_t crc, uint32_t v)
{
	int i;
	crc ^= v;
	for (i = 0; i < 32; ++i)
		crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
	return crc;
}

/* ReadFighterFields (GR:287-360): per player {instance, damage, stocks, x, y, status} */
static void fighter_fields(const BoMem *m, uint32_t ft[4][6], uint32_t grabs[4])
{
	uint32_t ports = 0, players = 0, count, entries, mm, seen = 0, k, p, i;
	const uint8_t *mmp;
	for (p = 0; p < 4; ++p) {
		for (i = 0; i < 6; ++i)
			ft[p][i] = 0;
		ft[p][0] = 0xFF;
		if (grabs)
			grabs[p] = 0;
	}
	/* ReadFighterFields: only the match's own entries (the first n, n the setup's players) */
	if (ptr32(m, FT_ENTRIES_PTR, &entries)) {
		if (mode_melee(m, &mm) && (mmp = rp(m, mm, MODE_MELEE_SIZE_READ)) != 0) {
			for (p = 0; p < 4; ++p) {
				const uint8_t state = mmp[MM_PLAYERS + p * MM_PLAYER_SIZE + 1];
				if (state == 0 || state == 1)
					ports |= 1u << p;
			}
		}
		for (p = 0; p < 4; ++p)
			players += (ports >> p) & 1u;
		count = u32_or0(m, FT_ENTRY_COUNT);
		if (count > 9)
			count = 9;
		if (count > players)
			count = players;
		for (k = 0; k < count; ++k) {
			const uint32_t entry = entries + k * FT_ENTRY_SIZE;
			uint32_t id, player, owner, data, fighter, acc, en, posture, status;
			const uint8_t *inst;
			if (!rd32(m, entry + 0x04, &id) || !rd32(m, entry + 0x58, &player) || id == 0xFFFFFFFFu ||
			    player >= 4 || !(ports & (1u << player)) || (seen & (1u << player)))
				continue;
			seen |= 1u << player;
			inst = rp(m, entry + 0x0A, 1);
			ft[player][0] = inst ? *inst : 0xFF;
			if (ptr32(m, entry + 0x28, &owner) && ptr32(m, owner, &data)) {
				ft[player][1] = u32_or0(m, data + 0x24);
				ft[player][2] = u32_or0(m, data + 0x34);
				if (grabs)
					grabs[player] = u32_or0(m, data + OWNER_LEDGE_GRABS);
			}
			if (ft[player][0] < 4 && ptr32(m, entry + 0x34 + 8 * ft[player][0], &fighter) &&
			    ptr32(m, fighter + 0x60, &acc) && ptr32(m, acc + 0xD8, &en)) {
				if (ptr32(m, en + 0x0C, &posture)) {
					ft[player][3] = u32_or0(m, posture + 0x0C);
					ft[player][4] = u32_or0(m, posture + 0x10);
				}
				if (ptr32(m, en + 0x70, &status))
					ft[player][5] = u32_or0(m, status + 0x34);
			}
		}
	}
}

static uint32_t checksum(const BoMem *m, uint32_t parts[5], uint32_t ft[4][6])
{
	uint32_t p, i, fighters = ~0u, crc, frame, rng[3];
	fighter_fields(m, ft, 0);
	for (p = 0; p < 4; ++p) {
		for (i = 0; i < 6; ++i)
			fighters = crc_word(fighters, ft[p][i]);
	}
	fighters = ~fighters;
	frame = u32_or0(m, GAME_FRAME + 4);
	rng[0] = u32_or0(m, MTRAND_DEFAULT_SEED);
	rng[1] = u32_or0(m, MTRAND_OTHER_SEED);
	rng[2] = u32_or0(m, LIBC_RAND_NEXT);
	crc = crc_word(~0u, frame);
	for (i = 0; i < 3; ++i)
		crc = crc_word(crc, rng[i]);
	crc = ~crc_word(crc, fighters);
	if (parts) {
		parts[0] = frame;
		parts[1] = rng[0];
		parts[2] = rng[1];
		parts[3] = rng[2];
		parts[4] = fighters;
	}
	return crc;
}

uint32_t bo_frame_checksum(const BoMem *m, uint32_t parts[5])
{
	uint32_t ft[4][6];
	return checksum(m, parts, ft);
}

uint32_t bo_frame_record(const BoMem *m, uint32_t damage[4], uint32_t stocks[4])
{
	uint32_t ft[4][6], p;
	const uint32_t crc = checksum(m, 0, ft);
	for (p = 0; p < 4; ++p) {
		damage[p] = ft[p][1];
		stocks[p] = ft[p][2];
	}
	return crc;
}

/* A float's bits as a number that orders as the float does (-0 and +0 equal; no NaN in a damage) */
static int32_t float_order(uint32_t b)
{
	return (b & 0x80000000u) ? -(int32_t)(b & 0x7FFFFFFFu) : (int32_t)b;
}

uint8_t bo_game_winner(const BoMem *m, uint32_t ports, int sd_stage, uint32_t damage[4], uint32_t stocks[4])
{
	uint32_t ft[4][6], grabs[4], gg, mm, info, a, b, p;
	uint8_t place[4] = {0, 0, 0, 0}, over = 0;
	const uint8_t *mmp, *res, *lim;
	int32_t sa, sb, da, db;
	int oa, ob;
	fighter_fields(m, ft, grabs);
	for (p = 0; p < 4; ++p) {
		if (damage)
			damage[p] = ft[p][1];
		if (stocks)
			stocks[p] = ft[p][2];
	}
	/* CheckLedgeGrabs (GS:5479-5493): stock time-out (not sudden death) under SESSION's limit */
	if (!sd_stage && m->r.session && (lim = rp(m, m->r.session + SESSION_LEDGE_GRAB_LIMIT, 1)) != 0 &&
	    *lim != 0 && bo_stock_timeout(m)) {
		for (p = 0; p < 4; ++p) {
			if ((ports & (1u << p)) && grabs[p] > *lim)
				over |= (uint8_t)(1u << p);
		}
	}
	/* ReadScorePlaces (GS:5316-5345): on the clock (not stock, gmGlobalModeMelee +0x09's top 3
	 * bits), each port's place by the game's score (gmResultInfo, GameGlobal +0x18) */
	if (ptr32(m, GAME_GLOBAL_PTR, &gg) && ptr32(m, gg + GG_MODE_MELEE, &mm) &&
	    (mmp = rp(m, mm, MODE_MELEE_SIZE_READ)) != 0 && (mmp[0x09] >> 5) != 1 && ptr32(m, gg + 0x18, &info) &&
	    (res = rp(m, info, 0x24 + 4 * 0x2AC)) != 0) {
		for (p = 0; p < 4; ++p) {
			const uint8_t *pr = res + 0x24 + p * 0x2AC;
			if (pr[0] == mmp[MM_PLAYERS + p * MM_PLAYER_SIZE] && pr[0x0E] < 4)
				place[p] = (uint8_t)(pr[0x0E] + 1);
		}
	}
	/* ReadGameResult's two-player rule (GS:5389-5410): the score on the clock, then more stocks,
	 * then (both still in) less damage; both out of stocks, or equal, a draw */
	for (a = 0; a < 3 && !((ports >> a) & 1u); ++a)
		;
	for (b = 3; b > 0 && !((ports >> b) & 1u); --b)
		;
	sa = (int32_t)ft[a][2];
	sb = (int32_t)ft[b][2];
	da = float_order(ft[a][1]);
	db = float_order(ft[b][1]);
	oa = (over >> a) & 1;
	ob = (over >> b) & 1;
	if (oa != ob)
		return (uint8_t)(oa ? b : a);
	if (place[a] && place[b] && place[a] != place[b])
		return (uint8_t)(place[a] < place[b] ? a : b);
	if (sa != sb)
		return (uint8_t)(sa > sb ? a : b);
	if (sa <= 0 || da == db)
		return 0xFE;
	return (uint8_t)(da < db ? a : b);
}

#define SCM_OPERATOR_RULE_MELEE 0x54u
#define OPR_IS_GAME_SET 0x74u
#define OPR_CONDITION 0x44u
#define OPR_RESULT_INFO 0xCCu
#define SCM_STATE_FLAGS 0xD8u
#define SCM_GAME_SET_FLAG 0x80u
#define SCM_OPERATOR_INFO 0x68u
#define OPI_FLAGS 0x11Bu
#define OPI_QUIT 0x30u

/* CurrentScene with IsSceneMelee: the scene's pointer, 0 when it is not scMelee or is the waiting room */
static int melee_scene(const BoMem *m, uint32_t *scene)
{
	uint32_t mgr;
	return ptr32(m, SCENE_MANAGER_PTR, &mgr) && scene_is_melee(m, mgr + 4) && !bo_waiting_room(m) &&
	       ptr32(m, mgr + 4, scene);
}

int bo_game_set(const BoMem *m)
{
	uint32_t scene, rule;
	const uint8_t *p;
	return melee_scene(m, &scene) && ptr32(m, scene + SCM_OPERATOR_RULE_MELEE, &rule) &&
	       (p = rp(m, rule + OPR_IS_GAME_SET, 1)) != 0 && *p != 0;
}

int bo_sudden_death_follows(const BoMem *m)
{
	uint32_t scene, rule, cond, info;
	const uint8_t *c, *r;
	uint8_t kind;
	if (!melee_scene(m, &scene) || !ptr32(m, scene + SCM_OPERATOR_RULE_MELEE, &rule) ||
	    !ptr32(m, rule + OPR_CONDITION, &cond) || !ptr32(m, rule + OPR_RESULT_INFO, &info) ||
	    !(c = rp(m, cond, 0x15)) || !(r = rp(m, info, 0x11)))
		return 0;
	kind = (uint8_t)((c[8] >> 2) & 0x3F);
	if (kind != 0 && kind != 1 && kind != 0xE && kind != 0x17 && kind != 0x18 && kind != 0x1C)
		return 0;
	if (c[0x14] != 0)
		return 0;
	return (r[2] != 0 ? r[0x10] : r[0xF]) > 1;
}

int bo_clear_sudden_death_tie(const BoMem *m)
{
	uint32_t scene, rule, info;
	const uint8_t *r;
	uint8_t *p;
	if (!m->w || !melee_scene(m, &scene) || !ptr32(m, scene + SCM_OPERATOR_RULE_MELEE, &rule) ||
	    !ptr32(m, rule + OPR_RESULT_INFO, &info) || !(r = rp(m, info, 0x11)))
		return 0;
	if (!(p = m->w(m->r.ctx, info + (r[2] != 0 ? 0x10u : 0x0Fu), 1)))
		return 0;
	*p = 1;
	return 1;
}

int bo_scene_shows_game_set(const BoMem *m)
{
	uint32_t scene;
	const uint8_t *p;
	return melee_scene(m, &scene) && (p = rp(m, scene + SCM_STATE_FLAGS, 1)) != 0 &&
	       (*p & SCM_GAME_SET_FLAG) != 0;
}

#define MM_TIME_LIMIT 0x20u
#define OPR_REMAINING_FRAMES 0xE0u

int bo_stock_timeout(const BoMem *m)
{
	uint32_t scene, mm, limit, rule, left;
	const uint8_t *mmp;
	if (!melee_scene(m, &scene) || !mode_melee(m, &mm) || !(mmp = rp(m, mm, MODE_MELEE_SIZE_READ)) ||
	    (mmp[0x09] >> 5) != 1 || !rd32(m, mm + MM_TIME_LIMIT, &limit) || (int32_t)limit <= 0)
		return 0;
	return ptr32(m, scene + SCM_OPERATOR_RULE_MELEE, &rule) &&
	       rd32(m, rule + OPR_REMAINING_FRAMES, &left) && left == 0;
}

uint32_t bo_remaining_frames(const BoMem *m)
{
	uint32_t scene, mm, limit, rule, left = 0;
	if (!melee_scene(m, &scene) || !mode_melee(m, &mm) || !rd32(m, mm + MM_TIME_LIMIT, &limit) || (int32_t)limit <= 0)
		return 0;
	if (ptr32(m, scene + SCM_OPERATOR_RULE_MELEE, &rule))
		left = u32_or0(m, rule + OPR_REMAINING_FRAMES);
	return left > 1 ? left : 1;
}

int bo_quit_requested(const BoMem *m)
{
	static const char want[20] = "StOperatorInfoMelee";
	uint32_t scene, info, name, i;
	const uint8_t *p;
	if (!melee_scene(m, &scene) || !ptr32(m, scene + SCM_OPERATOR_INFO, &info) || !ptr32(m, info, &name) ||
	    !(p = rp(m, name, 20)))
		return 0;
	for (i = 0; i < 20; ++i) {
		if (p[i] != (uint8_t)want[i])
			return 0;
	}
	p = rp(m, info + OPI_FLAGS, 1);
	return p && (*p & OPI_QUIT) != 0;
}
