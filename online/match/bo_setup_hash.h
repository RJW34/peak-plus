/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_setup_hash.h: Brawl Online's setup key and setup hash (upstream core/src/Rollback/
 * GameplaySession.cpp SetupKey, AppendCodeMenuValues, AppendSpecialModes, HashSetupKey). Both
 * machines compare the hash at the match's first barrier (the state message's "setup"); a
 * different hash ends the session there ("match setup differs").
 *
 * The key, in order (gmGlobalModeMelee `mm` = *(*(0x805A00E0) + 8), GameGlobal `gg` = *0x805A00E0):
 *   1. mm+0x08..+0x28 (the init block), with its byte 3 |= 0x02 (damage gauge hidden)
 *   2. per port 0-3 (player = mm+0x98+i*0x5C): +0 character, +1 state, +4 stocks, +5 costume,
 *      and +0x0B team only when the init block's +0x0B (teams) is non-zero
 *   3. g_PadConfig 0x805B7480: per pad 0-3 its 12 bytes, or, when one of +0xB5..+0xB8 is 4 + pad
 *      (a player plays that pad's Wii Remote), XXH3-128 of the Wii layout at +0x30 + pad*0x21
 *      (0x21 bytes) folded to 12 bytes: high64 big-endian, then the top 4 bytes of low64; then
 *      +0xB5..+0xB8 (player -> pad)
 *   4. the set rule *(gg+0x1C), 16 bytes with +0xC zeroed; when its +5 is 2 (stock control), per
 *      port the player's +0x26 and +0x27
 *   5. mm+0x29 & 0x20 (hazards off)
 *   6. mm+0x30..+0x40 (item switch)
 *   7. P+'s Code Menu (0x804E0000): per value line, in menu order, its 4 value bytes (+8); a
 *      "Volume Ratio:" line gives 0x42480000, an "Autoskip Results Screen:" line its default
 *      (+0x10); the "Character Select" lines are left out
 *   8. only when PPOnline's SESSION has its restore byte (+0x21F) set: per port the restored
 *      stocks (player +0x3C) and damage (+0x7C, 4 bytes), then the frames left (+0x234)
 *   9. only when one of the set rule's Special Versus rows (+0x18..+0x1F) is set: the 8 rows; per
 *      port +0x1B & ~0x40, +0x1C, +0x22..+0x26, +0x3C..+0x44, +0x48..+0x4C; mm+0x50..+0x54.
 *      Upstream means to add, with All-Star (row 7 == 2) on a P+ build (0x806DF23C holds a
 *      branch), the roster tables 0x80588000 (0x280 bytes) and 0x80588300 (0x1C0 bytes), but it
 *      reads 0x806DF23C through Guest::Ptr32, which takes only a MEM1/MEM2 address, and a branch
 *      instruction (0x48......) never is one: the tables never enter the key. Kept so here.
 * Memory is read big-endian as the game stores it; the key is raw guest bytes.
 *
 * The hash: XXH3-64 (seed 0) of key || start frame (u32 big-endian) || countdown input version
 * (u8); 0 for an empty key. Brawl Online's values today: start frame 120, version 2. The hash goes
 * on the wire as 16 lowercase hex digits.
 */
#ifndef BO_SETUP_HASH_H
#define BO_SETUP_HASH_H

#include <stdint.h>

#define BO_SETUP_START_FRAME 120
#define BO_SETUP_COUNTDOWN_VERSION 2
/* The largest key a peer's state may carry (GameplaySession: setup_key parsed up to 4096). */
#define BO_SETUP_KEY_MAX 4096

/* Guest memory: a pointer to [addr, addr+size), or 0 where it is not mapped. On the Wii this is the
 * address itself (inside MEM1/MEM2); on the PC a test image. */
typedef const uint8_t *(*BoGuestPtr)(void *ctx, uint32_t addr, uint32_t size);

typedef struct {
	BoGuestPtr ptr;
	void *ctx;
	uint32_t session; /* PPOnline's SESSION block (GameBridge::SessionAddress), 0: none */
} BoGuest;

/* Builds the key into key[0 .. cap). Returns its length; 0 when there is no game (no
 * gmGlobalModeMelee) or it does not fit. */
uint32_t bo_setup_key(const BoGuest *g, uint8_t *key, uint32_t cap);

/* The hash of key[0 .. len). key must have room for 5 more bytes after len (written there). */
uint64_t bo_setup_hash(uint8_t *key, uint32_t len, uint32_t start_frame, uint8_t countdown_version);

/* A game's id, the same in every player's record of it (GameplaySession.cpp:11905-11919): XXH3-128
 * of the match id's bytes, then the session's game, seed and match index (each little-endian), then
 * the match's setup key (key_len at most BO_SETUP_KEY_MAX); the high half first, big-endian. */
void bo_game_uid(const char *match_id, uint32_t game, uint32_t seed, uint32_t match_index, const uint8_t *key,
		 uint32_t key_len, uint8_t out[16]);

#endif
