// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// ppw_api.h: how the plugin (PPS1.rel, s1/source/s1.cpp, in P+'s 64 KB plugin heap), the main
// module (PPWNET_main.rel, online/wii/netprobe.cpp + session.cpp, linked into the game's Network
// heap by the plugin 20 s after boot) and the updater (PPWUPD.rel, online/wii/update.cpp, linked by
// the plugin at boot, before PPOnline and the main module, and unlinked again before either is) call
// each other. The plugin owns every hook; the main module owns the network for online play and the
// Brawl Online session (online/match/bo_session.h); the updater owns nothing that outlives it. The
// plugin calls the updater's _prolog(host) at boot, runs its check to the end and unlinks it, then
// calls the main module's _prolog(host) once and keeps the table it returns. All three are built with
// the same compiler, so the structs below are shared as they are.

#ifndef PPW_API_H
#define PPW_API_H

#include <stdint.h>

// "PPW6": changed with version 6, whose tables are not those of 4 and 5 (development builds only, never
// released): a PPS1 of 4 or 5 refuses a main module of 6 instead of calling past the end of its table.
#define PPW_API_MAGIC 0x50505736u
// 2: the running match (S4): PpwHost::localPad; 3: the lobby glue (vsSetup, padLayout); 4: PPS1 loads
// updates from /Project+/pf/ppwnet/slot1|slot2 and keeps boot.txt (online/update_slots.h), and takes
// a main module whose table is this version or newer; 5 (development only): the updater was its own
// module, linked after the main module and stepped on the menus; 6: the updater runs at boot, before
// PPOnline and the main module are linked, so a release it installs runs in the same boot
// (PpwHost::update, PpwMain::netState, PpwUpd 2), and PPS1 confirms the boot in boot.txt.
//
// From 6 on PPS1 is not auto-updated, while the main module is: a
// newer main module must keep working with this PPS1. So the two tables only grow, at their ends; PPS1
// accepts a main table of its own version or newer, and the main module reads PpwHost::version before
// using a field added after 6. A release whose main module needs a newer PPS1 says so in its manifest
// ("pps1", PPW_PPS1_NEEDED below): an older PPS1 does not load it, and the Wii asks for a manual install.
#define PPW_API_VERSION 8u
// The oldest main module table PPS1 runs (6: no new entry points were added since).
#define PPW_MAIN_MIN 6u
// PpwHost::hookAt's limit: hooks the main module may have at once.
#define PPW_HOOKS_MAX 8
// The oldest PPS1 (its PpwHost::version) this main module runs with: the manifest's "pps1"
// (tools/sign_manifest.py reads it here). 6: an older PPS1 would not run the updater at boot.
#define PPW_PPS1_NEEDED 6u

// What the updater's check at boot came to (PpwUpd::result, PpwHost::update). PPW_UPD_NONE: nothing
// newer, no check (no updateUrl, updates off, no account) or the updater not there.
enum { PPW_UPD_NONE = 0, PPW_UPD_INSTALLED = 1, PPW_UPD_MANUAL = 2, PPW_UPD_FAILED = 3 };

// The session's phases as the plugin sees them (bo_session.h BO_PH_*; -1: no session).
enum {
    PPW_PH_NONE = -1,
    PPW_PH_CONNECTING = 0,
    PPW_PH_CONNECTED,
    PPW_PH_BARRIER,
    PPW_PH_COUNTDOWN,
    PPW_PH_START_BARRIER,
    PPW_PH_RUNNING,
    PPW_PH_ENDED,
    PPW_PH_ERROR
};

// The plugin's services for the main module. May be 0 (the old standalone loader passes none).
struct PpwHost {
    unsigned magic, version;
    // One step of Brawl Online's RunIoWait (PPS1's loadsPending/ioWait): 0 when nothing is loading
    // (or this wait gave up after 600 steps), else 1 after one file manager update: the caller
    // waits a retrace (keeping the network going) and asks again.
    int (*ioStep)();
    // The loop pass that waited runs one logic step (the pacing hooks), as a Dolphin wait
    // freezes emulated time instead of letting the game catch up afterwards.
    void (*paceOnce)();
    // (version 2) Our player's input now, 0x40 bytes into out: controller `pad`'s latest (0-3
    // GameCube, 4-7 Wii Remote, as the pad thread left it before PPS1 wrote the slots), or with
    // pad < 0 PPS1's generated test input for port `slot` (the same generator as record mode, a
    // function of the game frame). 0: none (out untouched).
    int (*localPad)(int pad, int slot, unsigned char* out);
    // (version 6) What the update check at boot came to (PPW_UPD_*), and for PPW_UPD_INSTALLED and
    // PPW_UPD_MANUAL the release's version in `version` (at most 23 characters and a NUL): the main
    // module's lines for PPOnline's CSS when mm refuses this build (ppo_serve.c fail_refused).
    int (*update)(char version[24]);
    // (version 7) Hooks, so that a release changes what it hooks without a new PPS1.rel. hookAt: from
    // now on, right before the instruction at `addr` runs, fn(regs) is called, regs pointing at that
    // moment's r3..r31 (regs[0] is r3), which fn may change (0 when the stub is not the one expected:
    // nothing to read). The instruction then runs as it would have. One hook an address: a second
    // hookAt there only changes fn. 1: hooked, 0: refused (a relative branch there, an address not in
    // MEM1/MEM2, or PPW_HOOKS_MAX in use). fn runs on whatever thread runs the code: keep it short.
    int (*hookAt)(unsigned addr, void (*fn)(unsigned* regs));
    // replaceFunc: calls to the function at `addr` go to fn; *orig (if not 0) gets a callable original.
    int (*replaceFunc)(unsigned addr, void* fn, void** orig);
    // writeCode: the instruction word at `addr`, with the caches made to see it. 1: written.
    int (*writeCode)(unsigned addr, unsigned word);
    // (version 8) Whether the game is preparing a song (a music stream) now. wait: ioStep waits for songs too, as
    // it does from each match's start on.
    int (*music)(int wait);
};

// The main module's entry points. Every function is called on the game's main thread.
struct PpwMain {
    unsigned magic, version;
    // Every loop top (before PPS1's own work): the network start-up, the tests (echo, cap, mm) and,
    // with a session, bo_session's loop top, including its waits (the joiner's wait for the host's
    // match setup, the barrier, the start barrier), which hold the game here.
    void (*step)();
    // 1 when ppw_net.json configures a Direct session: PPS1 then leaves the match start (seeds,
    // substage, serial counter, task ids) and the countdown's pads to it. 0: record mode (PPS1 v5).
    int (*sessionMode)();
    // From the stage constructor hook (session mode). May wait like step().
    void (*stageCreate)();
    // The session's phase (PPW_PH_*).
    int (*phase)();
    // Every port's pads for the frame this loop pass makes (4 x 0x40 bytes), or 0: the countdown's,
    // the running match's (both players' inputs, ports nobody plays unplugged), and after the
    // match's game set every player standing still but ours, until the scene ends.
    const unsigned char* (*pads)();
    // 1 when the session started this match (its match start ran): its RNG seeds and match index.
    int (*matchInfo)(unsigned seeds[3], unsigned* matchIndex);
    // 1 when the barrier fixed the holds (every port's held buttons and controller type): them, and
    // in *until the game frame they are kept until in the running match (Brawl Online's
    // HoldsAfterCountdown, "holds_until"; 0: not after the countdown).
    int (*holds)(unsigned short out[4], unsigned* until);
    // The network duties alone (states every 50 ms, pings, timeouts), for PPS1's load waits.
    void (*poll)();
    // PPS1 saw the match scene end.
    void (*matchEnded)();
    // (version 3, session mode) Right before sqVsMelee's match setup, with the stage select's pick:
    // the session's setup of the game written into the game (online/wii/lobby.cpp), held here
    // until the host has decided it. Returns the stage to set the match up on.
    int (*vsSetup)(int stageKind);
    // (version 3, session mode) Right after that setup: what goes into the match it made.
    void (*vsSetupDone)();
    // (version 3, session mode) The match's layout (0x2D bytes) for `player`'s controller, or 0:
    // the one the game gives it.
    const unsigned char* (*padLayout)(int player);
    // (version 6) The network the main module starts for online play: 1 up, 0 still starting (or not
    // started yet), -1 it will not come up (no account in ppw_net.json, or its start failed). PPS1's
    // boot confirmation waits for it (s1.cpp confirmStep).
    int (*netState)();
};

// The updater's entry points (PPWUPD.rel, online/wii/update.cpp). Its _prolog(const PpwHost*) returns this table, or 0 when the host is older than 6. It
// installs no hooks and keeps nothing outside its own module, and starts the network itself (IOS's
// /dev/net/ip/top, as the main module does), so unlinking it and freeing the block it was linked into
// gives back everything it took; the network it started stays up in IOS for the main module.
#define PPW_UPD_MAGIC 0x50505755u  // "PPWU"
#define PPW_UPD_VERSION 2u
struct PpwUpd {
    unsigned magic, version;
    // One step of the check. PPS1 calls it in a loop at boot, with a 1 ms sleep between calls, until
    // it returns 0 (checked, installed, nothing to do, failed, no updateUrl, no account), or for at
    // most 90 s. Every wait inside it is bounded (the network's start, connecting, a silent server).
    int (*step)();
    // Before PPS1 unlinks it, always: with why (not 0: the check was cut short) it ends what is going on
    // (the socket, an open file; a slot being written keeps no installed.txt); then it closes its IOS
    // descriptor and writes its log (/Project+/ppw_update.txt).
    void (*stop)(const char* why);
    // What it came to (PPW_UPD_*), and the release's version for INSTALLED and MANUAL.
    int (*result)(char version[24]);
};

#endif
