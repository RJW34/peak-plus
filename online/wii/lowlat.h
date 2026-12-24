// lowlat.h: lower controller-to-picture latency in online matches ("lowLatency" in ppw_net.json, default 7).
//   bit 1 (A): the controller is read at the loop top, right before the frame takes its input, not on
//              the pad thread's own 60 Hz alarm (whose phase against the picture drifts: 0-16.7 ms old).
//   bit 2 (B): each frame's picture is copied to the TV's frame buffer as soon as the frame ends, not at
//              the next frame's render start after a refresh's wait: shown one refresh (16.7 ms) sooner.
//   bit 4 (C): raises the Wii's SI hardware controller poll rate (SIPOLL 0xCC006430) from 60 Hz to
//              240-480 Hz during the match so PADRead sees a <=2-4 ms old hardware sample.
// None changes what the game computes: inputs are still taken once per loop pass. Only while the
// session's match runs; a frame that misses its refresh turns B off for the match (step-down).
#ifndef PPW_LOWLAT_H
#define PPW_LOWLAT_H

void llConfig(unsigned bits);           // 0-7, from ppw_net.json (default 7)
void llLoopTop(bool running);           // the very start of each loop pass (the previous frame's end)
void llPadPass();                       // right before the session takes our controller (A)
void llWaitTick();                      // in the session's waits, about every 16 ms (A keeps the pad thread going)
void llNoteWait();                      // the session waited for the peer in this pass (not our own lateness)
unsigned llMode();                      // the bits in use now
// The match's line ("low latency: ..."), written into out (at least 300 bytes); 0 when it was never on.
bool llMatchLine(char* out);
// For the timing probe: the game's frame buffer and retrace count, and a call after each early copy
// with the slot it filled.
unsigned char* llFrameBuffer();
unsigned llRetraces();
extern void (*llCopyHook)(unsigned slot);

#endif
