// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// session.cpp's entry points, for netprobe.cpp (PPWNET_main.rel).

#ifndef PPW_SESSION_H
#define PPW_SESSION_H

extern "C" {
#include "../match/bo_session.h"
}

struct PpwHost;
struct MmRules;

const unsigned DELAY_AUTO = 0xFF;

struct SessionConfig {
    bool host;           // "role": "host" (P1, picks the seed) or "joiner" (P2)
    char peer[40];       // "peer": "a.b.c.d:port" (a joiner's host; optional for a host)
    unsigned localPort;  // "localPort": the UDP port we bind (0: a random one, joiner only)
    char name[32];       // "name" (or "displayName"): shown to the peer
    unsigned pad;        // "pad": the controller whose held buttons are the barrier's hold (0-3 GameCube, 4-7 Wii Remote)
    unsigned waitSeconds;// "waitSeconds": how long to wait for a never-heard peer (0: upstream's 20 s)
    unsigned delay;      // "delay": our input delay in frames, 0-9; absent (DELAY_AUTO): from each
                         // match's round trip, 2 or more (bo_auto_delay)
    bool testInput;      // "testInput": our player plays PPS1's generated input, not the controller
    unsigned noLead;         // "lead": false (the Wii waits for the other player's inputs itself)
    int testLocalDelay;      // "testLocalDelay" (PPS3_DEBUG builds only): -1 off
    int testLead;            // "testLead" (+ "testLeadNeg"), -128 when not given
    unsigned testStage;      // "testStage" (PPS3_DEBUG and PPS3_TESTLINK builds): the stage: our pick, and the host's random one when in the pool
    unsigned rollback;       // "rollback": how many frames a match may run ahead of the peer's input, 0-7
                             // (0, the default: every frame waits), with a PC or a Wii that has it too
    unsigned testLatencyMs;  // "testLatencyMs" (PPS3_TESTLINK builds only): each datagram held this long
                             // each way, as a distant opponent's would be
    unsigned testJitterMs, testLossPct;  // and up to so much longer; so many of our datagrams lost
    unsigned testSpikeMs, testSpikeEveryMs;  // in a match, every so often, none gets through for so long
    unsigned testLinkGames;  // "testLinkGames": only in these games of the session (bit n: game n), default all
    unsigned testRollbackGames;  // "testRollbackGames" (the same builds): rollback only in these, default all
    unsigned testLateHeaps;  // "testLateHeaps" (the same builds): a costume's memory always from fighter 4's heap
    unsigned testShiftMs;    // "testShiftMs" (the same builds): the match's clock is moved so much at frame 120
    unsigned testNoAlignGames;  // "testNoAlignGames": in these the match's clock isn't brought in step with the TV
    unsigned testFighter;    // the character number our player locks in, whoever was picked (0: as picked)
    unsigned testQuitFrame;  // "autoPlaySeconds" (PPS3_DEBUG builds), "testQuitFrame": our player quits the match then
    unsigned testNoStep;     // "testNoStep" (PPS3_TESTLINK): a bit for each match without the frames more at once after a stall
    unsigned testWalkFrame;  // "testWalkFrame" (PPS3_TESTLINK): from this frame on our player walks off the stage
    unsigned testQuitGames;  // "testQuitGames" (PPS3_TESTLINK): a bit for each match in which testQuitFrame counts (default all)
    unsigned testDesyncFrame;  // "testDesyncFrame" (PPS3_TESTLINK): the first match ends as a desync then
    bool testRunback;        // "testRunback" (PPS3_TESTLINK): testQuitFrame quits with Y as well, for a Salty Runback
    unsigned testPauseFrame, testPauseFrames;  // (PPS3_TESTLINK): our player pauses at this frame, for so many (default 300)
    // The lobby glue (lobby.cpp): the match set up from P+'s Versus CSS and the session's lobby
    bool lobby;          // "lobby" (default true); false: both machines set up by hand, as before S4's glue
    bool direct;         // "mode": Direct (else Unranked: no stage picks, no pause)
    // The match options: mm's (netprobe fills them from get-ticket-resp), else Direct's or
    // Unranked's own (engine.rs 3690-3714) and P+'s legal stages
    unsigned short stages[256];  // versus stages only (Matchmaking.cpp:1402-1413)
    unsigned numStages;
    bool anyonePicks, pickFromStages, alternateStages;
    const MmRules* rules;  // 0: P+'s competitive set
    bool ranked;           // a Ranked set: the session's Ranked rules, and PPOnline's backend decides the stages
    unsigned roomSlot;     // a room's game: our slot 1-2 (BoSessionConfig.room_slot), 0: not a room's
    unsigned roomPickers;  // ... the ports (bits) that pick its first stage
    unsigned ppoSession;   // PPOnline's SESSION block (its address), whose restore fields the setup key
                           // reads as Brawl Online's does; 0 without PPOnline
};

// Once the network is up. false with the reason in why (200 bytes).
bool sessionStart(const SessionConfig* c, const PpwHost* host, char* why);
void sessionLoopTop();
void sessionStageCreate();
void sessionStageFileLoad();
void sessionPoll();
void sessionMatchEnded();
int sessionPhase();
// The running session (0 none), for PPOnline's backend; and its stop (a leave to the peer).
BoSession* sessionHandle();
void sessionStop();
const unsigned char* sessionPads();
int sessionMatchInfo(unsigned seeds[3], unsigned* index);
int sessionHolds(unsigned short out[4], unsigned* until);
int sessionVsSetup(int stageKind);
void sessionVsSetupDone();
const unsigned char* sessionPadLayout(int player);
#if defined(PPS3_TESTLINK) && !defined(PPS3_DEBUG)
void sessionKeepResult(const char* text, bool flush);
#endif

#endif
