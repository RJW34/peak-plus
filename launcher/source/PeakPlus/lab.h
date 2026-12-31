/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * lab.h: test builds only (make LAB=1, never a release). Before the game starts, the launcher asks the PC
 * (tools/wii_lab.py) on the local network what to do: read, write and compare files in Peak+'s and
 * Project+'s own folders on the card, then start the game.
 */
#ifndef LAUNCHER_LAB_H
#define LAUNCHER_LAB_H
#ifdef __cplusplus
extern "C" {
#endif
/* pc: "address:port", or NULL (then Project+/lab.txt says). 1: start the game; 0: go home; -1: no PC (any more). */
int lab_run(const char *pc);
#ifdef __cplusplus
}
#endif
#endif
