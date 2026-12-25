/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * install.h: Update. inst_check fetches the channel's signed manifest (the key compiled into every Wii,
 * online/update_key.h) and the card.json it pins, and works out what is out of date; inst_install
 * installs it: PPS1.rel first (a release may need it), then the release into an update slot exactly
 * as the Wii's own updater does (online/wii/update.cpp: four files, manifest.json, manifest.sig, and
 * installed.txt last), then the Project+ build Peak+ was tested on, then this launcher (boot.dol last).
 * Every file is downloaded beside its place, checked against the size and SHA-256 the signed manifest
 * pins, read back from the card, and only then renamed into place. Both run on a thread
 * (main.c); the screen reads the Inst as it goes.
 */
#ifndef LAUNCHER_INSTALL_H
#define LAUNCHER_INSTALL_H
#include <stdint.h>
#include "update.h"
#include "card.h"
enum { INST_IDLE = 0, INST_BUSY, INST_CHECKED, INST_DONE, INST_FAILED };
typedef struct {
	volatile int state;
	char doing[120];              /* what is happening now */
	volatile uint32_t done, size; /* the current download */
	char error[200];
	/* inst_check's findings */
	int checked;
	UpdManifest man;
	int verdict;                  /* upd_manifest_check's */
	int have_card;
	CardInfo card;
	int need_release, need_pps1, need_launcher, need_pplus;
	int blocked_pps1;             /* the release needs a newer PPS1.rel and nothing offers one */
	char summary[3][96];          /* lines for the Updates screen */
	/* inst_install's */
	int installed_release, installed_pps1, installed_launcher, installed_pplus;
} Inst;
extern Inst inst;
void inst_check(void);
void inst_install(void);
int inst_anything(void); /* something to install */
#endif
