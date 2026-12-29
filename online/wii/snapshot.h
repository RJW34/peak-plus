// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// snapshot.h: saving and restoring the game's state on the Wii's own CPU, frame by frame, the way
// rolling back a frame needs. Nothing here knows about the network: a caller captures at each loop
// top and restores to an earlier capture when it wants a frame again.
//
// The state is Brawl Online's rollback set (its heaps by name, its fixed ranges in the game's data,
// the data and bss of every loaded module but ours), less the heaps a 1v1 leaves empty, which hold
// the engine's own storage. Only what changed is copied:
//   - during a match the game's memory above the first 4 MB is reached through a page table
//     instead of the BATs, so the CPU marks each page it writes (the PTE's C bit);
//   - every page of the state starts write-protected: its first write faults once, and that fault
//     copies the page as it was (the base), so only pages the match ever writes take room;
//   - a capture copies the pages written since the last one, keeping the older copy as that
//     capture's undo record; a restore writes the newest copies back and then the undo records of
//     every later capture, each page once.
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

struct SnapStats {
    u32 mode;
    u32 pages, part, runs, low, borrowed;  // state pages tracked; of them shared with other data; ranges; left out
    u32 slots, slotsFree, slotsLow, slotsLocked;  // 4 KB copies: in all, free now, the fewest free, held by copies
    u32 htab, sdr1, sr8, sr9, r1, stackFrom;      // the page table's address, SDR1, the segments' VSIDs, our stack, the main loop's frame
    u32 bats[16], batsSet[16];                    // DBAT0-7 (upper, lower) before and during
    u32 faults, faultTicks, faultMax, lost, spurious;
    u32 captures, capPages, capPagesMax, capTicks, capTicksMax, scanTicks;
    u32 restores, resPages, resPagesMax, resTicks, resTicksMax;
    u32 late, dropped, full;  // pages found written with no earlier copy; captures dropped for room; captures refused
    u32 dma, hid2;            // copies by the locked cache's DMA (1) or by the CPU (0); HID2 at the start
    // At the start, 32 pages each (free copies written, the game's pages only read), in ticks: from MEM1 to
    // MEM2 by the CPU and by DMA, from MEM2 to MEM1 by the CPU and by DMA (DMA with Brawl's locked cache
    // kept aside and put back); and the DMA's copies that were not exact.
    u32 bench[4], benchBad;
};

// Starts the engine for this match. false, with the reason in `why` (at least 96 bytes), when it
// cannot: the heaps it borrows are in use, the memory layout is not the one expected, no room.
bool snapStart(char* why);
void snapStop();
bool snapOn();
const SnapStats& snapStats();
// Captures the state now, as `tag` (the caller's frame). false: no room even after dropping the
// oldest captures.
bool snapCapture(u32 tag);
// The newest capture's tag (~0u: none) and how many are held.
u32 snapNewest();
u32 snapHeld();
// Back to the capture `tag`; the later captures are dropped. Returns the pages written back, or -1
// when there is no such capture, -2 when it was restored but a page written since then had no copy
// from before (only without first-write faults), -3 when the engine lost a page (no room for a
// first copy) and restores are off for the match.
int snapRestore(u32 tag);

// For checking a restore: a hash of every page that has a copy (the pages the match has written),
// over the bytes of the state only. snapMark keeps them; snapCheck hashes again and compares. It
// returns the pages that differ, puts the first `cap` of their addresses in `bad`, and the pages
// with a copy now that had none at the mark in `*extra`.
u32 snapMark();
u32 snapCheck(u32* bad, u32 cap, u32* extra);
// The name of the part of the state an address is in ("Effect", "DOL ranges", ...).
const char* snapGroup(u32 addr);

// The state's ranges, for anyone who wants the same set: each heap of the set by name (g its index
// in the name list, < SNAP_HEAPS), the fixed ranges (g SNAP_G_DOL) and the loaded modules' data and
// bss (g SNAP_G_REL; ours left out). `mods`, when not 0, gets "id:bytes" for each module.
enum { SNAP_HEAPS = 41, SNAP_G_DOL = SNAP_HEAPS, SNAP_G_REL, SNAP_GROUPS };
void snapRanges(void (*add)(u32 a, u32 e, u32 g), char* mods, u32 modsCap);
const char* snapGroupName(u32 g);

#endif
