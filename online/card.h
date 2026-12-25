/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * card.h: the files a release puts on the SD card outside its update slot, and the settings file's
 * editor. Read by the Peak+ launcher (launcher/), which installs all of them, and by the boot updater
 * (online/wii/update.cpp), which installs the launcher's own files.
 *
 * The signed manifest (update.h) pins card.json by size and SHA-256:
 *   "card": {"size": 812, "sha256": "...", "url": "f/<sha256>.json"}
 * An updater from before the launcher reads only the keys it knows, so the same manifest installs on
 * every Wii. card.json:
 *   {"format": 1, "launcher": "v0.6.0", "news": "one line for the launcher's home screen",
 *    "files": [{"group": "launcher", "path": "apps/project+online/boot.dol", "size": 1, "sha256": "...",
 *               "url": "f/<sha256>.dol"}, ...,
 *              {"group": "pps1", "path": "Project+/pf/plugins/PPS1.rel", "api": 6, ...}],
 *    "pplus": {"version": "3.2.1", "size": 1, "sha256": "...", "url": "f/<sha256>.json"}}
 * "pplus" is optional: when there, it pins pplus.json, the Project+ build Peak+ was tested on:
 *   {"format": 1, "version": "3.2.1", "files": [{"path": "Project+/...", "size", "sha256", "url"}]}
 * A url is relative to the Wii's updateUrl or a full http:// URL (update.h upd_url). Paths are from the
 * card's root, and card_path_ok decides which ones a group may write: nothing a release names can
 * touch the update slots, the account or another homebrew app.
 */
#ifndef PPW_CARD_H
#define PPW_CARD_H
#include <stdint.h>
#include "json.h"
#include "update.h"
#ifdef __cplusplus
extern "C" {
#endif
#define CARD_JSON_MAX 4096
#define CARD_PATH_MAX 96
#define LAUNCHER_DIR "apps/project+online/"
#define LAUNCHER_MARK "PEAKPLUS_LAUNCHER" /* in the launcher's boot.dol: tells it from Project+'s launcher */
enum { CARD_LAUNCHER = 0, CARD_PPS1, CARD_PPLUS };
typedef struct {
	int group;
	char path[CARD_PATH_MAX];
	uint32_t size, api;
	uint8_t sha256[32];
	char url[UPD_URL_MAX];
} CardFile;
/* A file pinned by size and hash: the manifest's "card", card.json's "pplus". */
typedef struct {
	uint32_t size;
	uint8_t sha256[32];
	char url[UPD_URL_MAX];
} CardRef;
/* manifest.json's "card": 0 when the manifest has one. */
int card_ref(JsonSpan obj, const char *key, CardRef *out);
typedef struct {
	char launcher[24];
	char news[160];
	char pplus[16]; /* "" when card.json has no "pplus" */
	CardRef pplus_ref;
} CardInfo;
/* card.json's top level (format 1): 0 when it is one. */
int card_info(const char *text, uint32_t len, CardInfo *out);
/* File `index` of a "files" list (card.json's or pplus.json's; pplus.json's have no group and are
 * CARD_PPLUS). 0 when there is one and it is valid: a known group, a path card_path_ok allows, a size
 * above 0, a 64-digit hash and a url. 1 past the end, -1 for an entry that is not valid (a release with
 * one is refused whole). */
/* One entry of a "files" list (its object), checked as card_entry checks it. */
int card_entry_parse(JsonSpan entry, int pplus_list, CardFile *out);
int card_entry(const char *text, uint32_t len, uint32_t index, int pplus_list, CardFile *out);
/* Whether `group` may write `path` (from the card's root, no leading slash). */
int card_path_ok(int group, const char *path);

/* ppw_net.json's editor: text (len bytes, NUL-terminated, cap bytes in all) gets "key": value, `value`
 * being JSON text (true, 3, "x"). A key that is there has its value replaced in place, everything else
 * kept byte for byte; a new key goes before the closing brace. The new length, 0 when the text is not
 * an object or the result does not fit. */
uint32_t card_config_set(char *text, uint32_t len, uint32_t cap, const char *key, const char *value);
/* The key's value removed with its key (and one comma), the rest kept. The new length (len when the key
 * was not there), 0 when the text is not an object. */
uint32_t card_config_remove(char *text, uint32_t len, const char *key);
#ifdef __cplusplus
}
#endif
#endif
