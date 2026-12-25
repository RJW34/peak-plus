/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * sd.h: the SD card (libfat, "sd:/"), and what is installed on it. Paths given to these functions are
 * from the card's root without "sd:/" ("Project+/ppw_net.json").
 */
#ifndef LAUNCHER_SD_H
#define LAUNCHER_SD_H
#include <stdint.h>
#include "update_slots.h"
int sd_init(void);
/* The whole file into buf (NUL-terminated); its length, -1 when it is missing or bigger than cap - 1. */
int sd_read(const char *path, char *buf, uint32_t cap);
/* data written to path through path.tmp (written, read back and checked, then renamed over path). */
int sd_write(const char *path, const void *data, uint32_t len);
int sd_exists(const char *path);
/* The file's size and SHA-256: 0 when it is there. */
int sd_hash(const char *path, uint32_t *size, uint8_t sha256[32]);
/* Every folder on the way to path's file. */
void sd_mkdirs(const char *path);
int sd_copy(const char *from, const char *to);
/* The file holds these bytes somewhere. */
int sd_contains(const char *path, const char *marker);
/* In every build of this launcher: tells it apart from Project+'s own launcher. */
/* path.tmp renamed over path (the old one removed first). */
int sd_commit_tmp(const char *path);
void sd_full(const char *path, char *out, uint32_t cap); /* "sd:/" + path */

/* What is on the card, for the home screen and the installer. */
typedef struct {
	int have_config;         /* Project+/ppw_net.json */
	char code[24], name[40]; /* the account's connect code and display name */
	char channel[16], url[96];
	int updates_on;
	char app_version[24];    /* ppw_net.json's appVersion */
	UpdInstalled slot[2];
	int slot_valid[2];
	char slot_bo[2][24];     /* each slot's manifest.json "brawlOnline" */
	UpdBoot boot;            /* boot.txt */
	int running;             /* the slot PPS1 will most likely run (0: the hand-installed files) */
	char peak_version[24];   /* that one's version ("v0.5.4"), "" when unknown */
	char bo_version[24];     /* the Brawl Online version the Wii will claim */
	char pplus_version[16];  /* Project+/info.xml <version> */
	int have_pps1, have_pplus_launcher;
	char pplus_launcher[64]; /* the Project+ launcher Play starts (from the card's root) */
	char pplus_argv0[64];    /* the path it is told it was started from (its folder holds boot.elf) */
} CardStatus;
#define LAUNCHER_HOME "apps/project+online/" /* card.h LAUNCHER_DIR */
void sd_status(CardStatus *s);
#endif
