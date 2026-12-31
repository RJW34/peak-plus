// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// rollback_sound.h: the game's sounds in a match that rolls back. The sound system is not part of what a
// rollback puts back, so a frame that runs again must not start its sounds twice:
//   - a sound the frame's earlier run started and that still plays is given to the game again, not started;
//     one that has ended since stays silent;
//   - a sound only the corrected run starts plays;
//   - a sound only the wrong run started fades out;
//   - a frame that runs again does not stop a sound that it, or a later frame, is still to start.
// After Brawl Online's bookkeeping (OnSoundAlloc, OnSoundAttached, OnSoundStop and RunSoundStops in its
// GameplaySession.cpp, GPL-2.0-or-later), here as calls the game's own code makes.
#ifndef PPW_ROLLBACK_SOUND_H
#define PPW_ROLLBACK_SOUND_H

const unsigned SND_STUBS = 96;  // bytes
// Puts the calls into the game's sound code, by way of `stubs` (SND_STUBS bytes in MEM1). false: the code is
// not Brawl's, and nothing is changed.
bool sndStart(unsigned stubs);
void sndStop();
// At the loop top, before each frame of the match runs, for the first time or again.
// sure: first unconfirmed frame (frame >= sure means speculative; stops are deferred until confirmed).
void sndFrame(int frame, bool again, int sure = 0x7FFFFFFF);
struct SndCounts {
    unsigned starts, kept, ended, faded, stopsLeft, lost, pauses;
};
extern SndCounts sndCounts;
// Before any wait at the loop top: fade out sounds only the just-finished rerun's earlier run started.
void sndEndFrame();

#endif
