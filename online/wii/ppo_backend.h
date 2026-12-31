// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// ppo_backend.h: the Dolphin half of Brawl Online's PPOM channel (PPOnline/include/ppom.h), done by
// our main module on the Wii for the PPOnline plugin PPS1 links at boot.
// This file finds the block in the game's memory and keeps the log; the contract itself (the
// mailbox, the search through mm, P2P and the session, LOCAL and SESSION) is online/ppo_serve.c,
// portable, and run on the PC by online/tools/ppoprobe.c.

#ifndef PPO_BACKEND_H
#define PPO_BACKEND_H

extern "C" {
#include "../ppo_serve.h"
}

// 1 when PPOnline is loaded: its module (REL id 20560) is on the OS module list with a PPOM block
// this backend can serve (GameBridge.cpp Locate). Then ppoStart() once and ppoStep() each loop top.
bool ppoFind();
// The account (copied) and the session's start and stop (netprobe.cpp, on session.cpp); the log
// entry of sessionOps is ignored (this file keeps the log).
void ppoStart(const PpoAccount* account, const PpoEnv* sessionOps);
// Every loop top: the search, PPOnline's mailbox (one response per frame), LOCAL and SESSION.
void ppoStep();
// The SESSION block's address (0 none), for the session's setup key (bo_setup_hash reads its restore).
unsigned ppoSessionBlock();
// Whether PPOnline draws the match for a 4:3 screen (its local_aspect.cpp; the cameras stay the 16:9 ones).
void ppoStandard(bool on);

#endif
