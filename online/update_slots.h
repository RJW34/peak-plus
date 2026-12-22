/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * update_slots.h: the two small files on the SD card that tie the updater (online/wii/update.cpp,
 * PPWUPD.rel) to the loader that picks what to run (PPS1, s1/source/s1.cpp), and the rule that picks
 * it.
 *
 *   /Project+/pf/ppwnet/PPWNET_main.rel, PPWUPD.rel, PPOnlineMain.rel, PPWCHAT.rel   the hand-installed
 *                                                                                      files ("factory")
 *   /Project+/pf/ppwnet/slot1/, slot2/   a release each, written by the updater: PPWNET_main.rel,
 *       PPWUPD.rel, PPOnlineMain.rel, PPWCHAT.rel, manifest.json, manifest.sig, installed.txt (written
 *       last)
 *   /Project+/pf/ppwnet/boot.txt         what PPS1 loaded this boot, and the tries
 *
 * installed.txt (plain lines, so PPS1 needs no JSON):
 *   serial 38
 *   version v0.4.1
 *   pps1 5
 *   PPWNET_main.rel 231424 <sha256, 64 hex digits>
 *   PPWUPD.rel 52480 <sha256>
 *   PPOnlineMain.rel 365368 <sha256>
 *   PPWCHAT.rel 92048 <sha256>   the chat module, which the main module links (online/wii/chat_load.cpp)
 *                                and PPS1 never reads: upd_installed_parse skips the line, as it skips
 *                                any it does not know (online/update.c upd_installed_chat reads it)
 * boot.txt:
 *   boot 38 2          this boot's serial and slot (0 0: the factory files)
 *   confirmed 0        1 once PPS1 saw the release run 30 s on the menus with all three files
 *                      linked (s1.cpp ppo::confirmStep)
 *   fail 38 1          the serial whose boots did not confirm, and how many in a row
 *   bad 38             the serial two such boots marked bad (never loaded again)
 *
 * Plain C with no library calls at all: PPS1 links against the game's symbols only, and the PC tests
 * (online/match/test/test_update.cpp) run it as it is.
 */
#ifndef PPW_UPDATE_SLOTS_H
#define PPW_UPDATE_SLOTS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* In the order PPS1 hashes them at boot: PPOnlineMain.rel last, since its bytes stay in the buffer
 * that links it. */
#define UPD_FILES 3
#define UPD_MAIN 0 /* PPWNET_main.rel */
#define UPD_UPD 1  /* PPWUPD.rel, the updater */
#define UPD_PPO 2  /* PPOnlineMain.rel */
extern const char *const UPD_FILE_NAMES[UPD_FILES];

typedef struct {
	uint32_t serial;
	uint32_t pps1;             /* the oldest PPS1 (its PPW_API_VERSION) the release runs with */
	char version[24];
	uint32_t size[UPD_FILES];
	uint8_t sha256[UPD_FILES][32];
} UpdInstalled;

/* 0 when the text holds a serial above 0 and both files with their size and hash. */
int upd_installed_parse(const char *text, uint32_t len, UpdInstalled *out);
/* The text, NUL-terminated; its length, 0 when cap is too small. */
uint32_t upd_installed_format(const UpdInstalled *in, char *out, uint32_t cap);

typedef struct {
	int present;               /* boot.txt was there with a boot line */
	uint32_t serial, slot;     /* the boot it describes */
	uint32_t confirmed;
	uint32_t reached;          /* the release's main module linked and ran (written about 1 s after) */
	uint32_t fail_serial, fail_count;
	uint32_t bad;
} UpdBoot;

void upd_boot_parse(const char *text, uint32_t len, UpdBoot *out);
uint32_t upd_boot_format(const UpdBoot *in, char *out, uint32_t cap);

/* PPS1 at boot, on the last boot's record: a slot boot that never got as far as `reached` counts one
 * failure of its serial (two in a row mark it bad); a confirmed boot clears its serial's count. A boot
 * that reached its main module but was not confirmed (turned off on the menus) counts nothing either
 * way. Returns the serial to leave out this boot (the one that just failed), 0 none. */
uint32_t upd_boot_count(UpdBoot *b);

/* The slots worth trying this boot, best first: valid (installed.txt parsed), not bad, not `skip`,
 * needing no newer PPS1 than `pps1` (PPS1's PPW_API_VERSION), highest serial first. Fills order[]
 * with slot numbers (1, 2) and returns how many; the factory files come after them. */
int upd_boot_order(const UpdBoot *b, uint32_t skip, const UpdInstalled slots[2], const int valid[2], uint32_t pps1,
		   int order[2]);

/* 64 hex digits into 32 bytes: 0 when they are exactly that. */
int upd_hex32(const char *hex, uint8_t out[32]);
/* "a" == "b" for n bytes */
int upd_same(const void *a, const void *b, uint32_t n);

#ifdef __cplusplus
}
#endif

#endif
