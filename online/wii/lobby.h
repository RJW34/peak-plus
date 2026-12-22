// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// lobby.cpp's entry points, for session.cpp: P+'s offline Versus menus as Brawl Online's lobby needs
// them (docs/S4_DESIGN.md "The lobby glue").

#ifndef PPW_LOBBY_H
#define PPW_LOBBY_H

extern "C" {
#include "../mm.h"
#include "../match/bo_control.h"
#include "../match/bo_start.h"
}

enum { LOBBY_AWAY, LOBBY_CSS, LOBBY_SSS, LOBBY_OTHER };

// Where the game is: not in sqVsMelee (AWAY), on its character select, its stage select, or another
// of its scenes (the match, the results).
int lobbyScene();
// Our lock-in from the Versus CSS as it was left (lockIn, OME:789-847): ready for `game` with
// `stage` (BO_NO_STAGE, BO_STAGE_PENDING or a pick; asl 0). The player is the human whose
// controller is `pad`, else the human on the lowest port. 0, or why not (a constant text). *port:
// the CSS port it was read from, *padOut that player's controller (0-3 GameCube, 4-7 Wii Remote).
const char* lobbyCssLock(unsigned pad, unsigned game, unsigned short stage, BoLock* out, unsigned* port, unsigned* padOut);
// The asl word of the stage select's pick (the buttons P+'s ASL Helper kept for it).
unsigned short lobbyPickAsl();
// The stage select's data (GameGlobal+0x14): +0x22 the stage it picked, which sqVsMelee's setup reads.
unsigned char* lobbyStageSel();
// Once, on the menus before any match: the Code Menu's defaults as its file has them (OME:1610-1613).
// How many value lines (later calls only return it).
int lobbyReadDefaults();
// Right before sqVsMelee's setup: the setup into the CSS records and the rules into the game
// (OMA setupMatch 486-741, OME applyRules 1740-1807); rules 0: P+'s competitive set. The player's
// own values are saved first.
void lobbyApply(const BoMatchSetup* st, const MmRules* rules, bool direct);
// Right after it: what upstream writes into the match the setup made (OMA:668-724).
void lobbyAfterSetup(const BoMatchSetup* st);
// The player's own rules, Code Menu and runback switches back (OME restoreRules 1653-1668). false
// when nothing was saved.
bool lobbyRestore();
// ipPadConfig's layout for `player` in the match lobbyApply set up, or 0: the game's own (the
// default, as no record has a tag).
const unsigned char* lobbyPadLayout(int player);
// Every loop top of an Unranked match: P+'s pause hold off (OMA noPause 1208-1224), and START out
// of the pads the slots get (OMA clientPause 1694-1699).
void lobbyNoPause(unsigned char* pads);

void lobbyLog(const char* line);  // session.cpp

#endif
