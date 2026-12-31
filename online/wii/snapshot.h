// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// snapshot.h: saving and restoring the game's state on the Wii's own CPU, the way rolling back a frame
// needs. Nothing here knows about the network: a caller captures at a loop top, before a frame it is
// not sure of, and restores to that capture when it wants the frame again.
//
// The state is Brawl Online's rollback set (its heaps by name, its fixed ranges in the game's data,
// the data and bss of every loaded module but ours), less the heaps a 1v1 leaves empty, which hold
// the engine's own storage. Only what changed is copied:
//   - during a match the game's memory above the first 4 MB is reached through a page table
//     instead of the BATs, so the CPU marks each page it writes (the PTE's C bit);
//   - every page of the state starts write-protected: its first write faults once, and that fault
//     copies the page as it was, so only pages the match ever writes take room;
//   - there is one copy of each of those pages, the state at the last capture. A capture or a restore
//     looks only at the pages written since then, and moves only the 256-byte blocks of them that
//     differ (each block's hash is kept with its copy).
// The storage is borrowed for the match from the fighter 3 and 4 heaps (resources, second
// resources and instances), which must be empty when the engine starts; it is all given back when
// it stops. No game memory is ever written except by a restore.

#ifndef PPW_SNAPSHOT_H
#define PPW_SNAPSHOT_H

typedef unsigned int u32;

// How written pages are found. FAULTS is the design; the others are what is left on a machine that
// does not raise protection faults or does not keep C bits (they cost far more and are only there so
// a restore can still be checked).
enum { SNAP_OFF = 0, SNAP_FAULTS = 1, SNAP_CBITS = 2 };

// Captures or restores, added up; times in ticks.
struct SnapOp {
    u32 n, ticks, ticksMax, pages, pagesMax, blocks;  // blocks: of 256 bytes, that differed and were moved
    // Of the time: finding the written pages, writing their lines out of the data cache, waiting for the
    // DMA, hashing.
    u32 scan, clean, wait, hash;
};
struct SnapStats {
    u32 mode;
    u32 pages, part, runs, low, borrowed;  // state pages tracked; of them shared with other data; ranges; left out
    u32 slots, copies;                     // 4 KB copies there is room for, and in use at the end
    u32 htab, sdr1, sr8, sr9, r1, stackFrom;      // the page table's address, SDR1, the segments' VSIDs, our stack, the main loop's frame
    u32 bats[16], batsSet[16];                    // DBAT0-7 (upper, lower) before and during
    u32 faults, faultTicks, faultMax, lost, spurious;
    u32 late;                 // pages found written with no copy from before
    u32 hid2, captures, anew;  // snapAnew's calls
    u32 most;                  // the most copies there were at a capture
    u32 fpu;                   // tests: snapAnew's calls with a thread's record on a page of the set due to be written by the OS
    u32 irqMax;               // the longest time interrupts waited for a capture or restore, in ticks
    SnapOp op[2][2];          // [captures, restores][every written page, those the logic wrote (snapLogicOnly)]
    u32 draws, drawPages, drawTicks;  // snapDraw's calls, the pages only draws wrote, its time
    u32 verified, badAt, badLive, badCopy;  // pages snapVerify compared; the last word that differed
};

// Starts the engine for this match. false, with the reason in `why` (at least 96 bytes), when it
// cannot: the heaps it borrows are in use, the memory layout is not the one expected, no room.
// `spare` bytes (0x1000s) of what it borrows are left to the caller, at snapSpare() until snapStop.
bool snapStart(char* why, u32 spare);
void* snapSpare();
void snapStop();
bool snapOn();
u32 snapStubs();  // room for a few short stubs in MEM1 while the engine is on (224 bytes, 32-byte aligned)
const SnapStats& snapStats();
// Captures the state now, as `tag` (the caller's frame), in place of the last capture. false: there was no room
// for a page's copy, and there is nothing to go back to until the next capture, which starts anew.
bool snapCapture(u32 tag);
u32 snapTag();  // the capture's tag (~0u: none)
// Back to the capture. Returns the pages looked at, or -1 when a page had no room for its copy, -2 when one
// written since then had no copy from before (only without first-write faults), -3 when there is no capture.
int snapRestore();
// Every copy let go of, the last capture with them, and a new start: after something wrote to the state that
// is not the CPU (the disc), which marks no page as written.
void snapAnew();
// A load begins that nothing will ever go back over: until the next capture (which starts anew) what is written
// for the first time needs no copy.
void snapOpen();
// Copies len & ~31 bytes by the locked cache's DMA, four times as fast as the CPU can. No: the engine is off, or one of
// the two is not aligned to 32 bytes.
bool snapCopy(void* dst, const void* src, u32 len);
// Leaves out the pages only a draw has written: no logic reads what a draw writes, and the next draw
// writes it again. The caller says when each draw starts and ends (snapDraw).
void snapLogicOnly(bool on);
extern "C" void snapDraw(bool end);

// For checking: the pages of the last capture or restore that differ from their copy, over the state's
// bytes (right after it, before the game runs on).
u32 snapVerify();
// The name of the part of the state an address is in ("Effect", "DOL ranges", ...).
const char* snapGroup(u32 addr);

// The state's ranges, for anyone who wants the same set: each heap of the set by name (g its index
// in the name list, < SNAP_HEAPS), the fixed ranges (g SNAP_G_DOL) and the loaded modules' data and
// bss (g SNAP_G_REL; ours left out). `mods`, when not 0, gets "id:bytes" for each module.
enum { SNAP_HEAPS = 41, SNAP_G_DOL = SNAP_HEAPS, SNAP_G_REL, SNAP_GROUPS };
void snapRanges(void (*add)(u32 a, u32 e, u32 g), char* mods, u32 modsCap);
// PPOnline's mailbox and LOCAL, which the network side writes (from, to): never put back.
extern u32 snapHole[2];
const char* snapGroupName(u32 g);

#endif
