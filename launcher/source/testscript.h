/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * testscript.h: the scripted controller of a test build (testscript.c). Not in a release build.
 */
#ifndef LAUNCHER_TESTSCRIPT_H
#define LAUNCHER_TESTSCRIPT_H
#include <stdint.h>
/* 1 when a script is running: *keys is its keys for this frame (the controller is ignored). */
int ts_keys(int idle, int *keys);
void ts_frame_drawn(const uint32_t *fb);
#endif
void ts_init(void);
