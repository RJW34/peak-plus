/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * update.h: the updater's portable half: the signed manifest
 * and the rule for taking it, the URLs and the HTTP/1.0 pieces. The Wii's half (the socket, the SD
 * card, the state machine stepped each frame) is online/wii/update.cpp; both are linked into the
 * updater's own module, PPWUPD.rel, which is in memory only at boot. The PC tests run this one
 * (online/match/test/test_update.cpp). tools/sign_manifest.py writes what this reads.
 *
 * manifest.json (one per channel, next to manifest.sig: 64 raw bytes, the Ed25519 signature of
 * manifest.json's exact bytes):
 *   {"format": 1, "serial": 38, "channel": "stable", "version": "v0.4.1", "brawlOnline": "0.2.64",
 *    "netcode": 2, "ppom": 15, "api": 5, "pps1": 5, "notes": "...",
 *    "files": [{"name": "PPWNET_main.rel", "size": 231424, "sha256": "...", "url": "f/<sha256>.rel"},
 *              {"name": "PPWUPD.rel", ...}, {"name": "PPOnlineMain.rel", ...}],
 *    "extraFiles": [{"name": "PPWCHAT.rel", ...}]}
 * Exactly those four files, each once: a manifest with any other is refused. "files" holds the three
 * PPS1 loads (UPD_FILE_NAMES), "extraFiles" the chat module: an updater from before the chat module
 * reads "files" alone and refuses a name it does not know there, so a release it installs has the
 * three files, and the slot's installed.txt no PPWCHAT.rel line. This updater then adds the chat module
 * to the slot it runs from (update.cpp decide).
 * A file's url is either "http://host[:port]/path" or relative to the updateUrl the Wii was given
 * (ppw_net.json), so one signed manifest works on any mirror.
 */
#ifndef PPW_UPDATE_H
#define PPW_UPDATE_H

#include <stdint.h>
#include "update_slots.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UPD_MANIFEST_MAX 4096
#define UPD_URL_MAX 192

/* A release's files: PPS1's three (update_slots.h, UPD_MAIN to UPD_PPO), then the chat module, which
 * the main module links (online/wii/chat_load.cpp) and PPS1 never reads. */
#define UPD_CHAT 3 /* PPWCHAT.rel */
#define UPD_ALL 4
const char *upd_file_name(int k);

typedef struct {
	uint32_t format, serial, pps1, netcode, ppom, api;
	char channel[16];
	char version[24];
	char brawl_online[24];
	char notes[112];
	uint32_t size[UPD_ALL];
	uint8_t sha256[UPD_ALL][32];
	char url[UPD_ALL][UPD_URL_MAX];
} UpdManifest;

enum {
	UPD_TAKE = 0,          /* newer, for us: download it */
	UPD_BAD_SIGNATURE,     /* not signed with our key: never taken */
	UPD_BAD_MANIFEST,      /* signed, but not a manifest this build reads */
	UPD_OTHER_CHANNEL,     /* signed for another channel */
	UPD_NOT_NEWER,         /* serial not above what is installed (or a replayed old one) */
	UPD_MARKED_BAD,        /* the serial two boots failed with */
	UPD_NEEDS_PPS1         /* needs a newer PPS1.rel than the one installed: a manual install */
};
const char *upd_result_name(int r);

/* The signature over the exact bytes first (nothing unsigned is parsed), then the manifest, then the
 * rule: our channel, a serial above `installed` (the highest one on the card) and not `bad`, a PPS1
 * no newer than `pps1` (PPS1's PPW_API_VERSION). *m is filled from UPD_OTHER_CHANNEL on. */
int upd_manifest_check(const char *text, uint32_t len, const uint8_t sig[64], const uint8_t key[32], const char *channel,
		       uint32_t installed, uint32_t bad, uint32_t pps1, UpdManifest *m);

/* installed.txt's line for the chat module, "PPWCHAT.rel <size> <sha256>", written after the three files'
 * lines (upd_installed_format). PPS1's reader skips a line it does not know (upd_installed_parse), so
 * the slot stays valid for every PPS1. 0 when text has the line; *size and sha256 are then its own. */
int upd_installed_chat(const char *text, uint32_t len, uint32_t *size, uint8_t sha256[32]);
/* That line added to the end of text (len bytes, NUL-terminated, cap in all): the new length, 0 when it
 * does not fit. */
uint32_t upd_installed_add_chat(char *text, uint32_t len, uint32_t cap, uint32_t size, const uint8_t sha256[32]);

typedef struct {
	char host[64];
	uint16_t port;
	char path[UPD_URL_MAX];
} UpdUrl;

/* `ref` ("http://host[:port]/path", or a path relative to `base`, which must be absolute) into out.
 * 0 when it is a plain-HTTP URL that fits. */
int upd_url(const char *base, const char *ref, UpdUrl *out);

/* GET request for u (HTTP/1.0, Connection: close). Its length, 0 when cap is too small. */
uint32_t upd_http_request(const UpdUrl *u, char *out, uint32_t cap);

/* The response head in buf[0..len): 1 when it is complete (*status, *length: Content-Length or -1,
 * *head: its size including the blank line), 0 when more is needed, -1 when it is not HTTP. */
int upd_http_head(const char *buf, uint32_t len, int *status, int32_t *length, uint32_t *head);

#ifdef __cplusplus
}
#endif

#endif
