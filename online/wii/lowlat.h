// lowlat.h: lower controller-to-picture latency in online matches ("lowLatency" in ppw_net.json, default 3).
//   bit 1 (A): the controller is read at the loop top, right before the frame takes its input, not on
//              the pad thread's own 60 Hz alarm (whose phase against the picture drifts: 0-16.7 ms old).
//   bit 2 (B): each frame's picture is copied to the TV's frame buffer as soon as the frame ends, not at
//              the next frame's render start after a refresh's wait: shown one refresh (16.7 ms) sooner.
//   bit 4 (C): raises the Wii's SI hardware controller poll rate (SIPOLL 0xCC006430) from 60 Hz to
//              240-480 Hz during the match so PADRead sees a <=2-4 ms old hardware sample.
// None changes what the game computes: inputs are still taken once per loop pass. Only while the
// session's match runs; a frame that misses its refresh turns B off for the match (step-down).
//
// A match that rolls back (llPaced) runs by the session's clock instead of the TV's. A is always on in it, and
// this file does the whole of the frame buffer's work: a frame's picture is copied as soon as one of the two
// buffers is free, the game never waits for a refresh, and a pass can run without its picture (llDraw).
#ifndef PPW_LOWLAT_H
#define PPW_LOWLAT_H

void llConfig(unsigned bits);           // 0-7, from ppw_net.json (default 3)
void llLoopTop(bool running);           // the very start of each loop pass (the previous frame's end)
void llPadPass();                       // right before the session takes our controller (A)
void llWaitTick();                      // in the session's waits, each time (A keeps the pad thread going, and
                                        // a paced match's picture goes to the buffer that got free)
void llNoteWait();                      // the session waited for the peer in this pass (not our own lateness)
unsigned llSinceRefresh();              // us since the TV's last refresh; 0: only known in a paced match
unsigned llMode();                      // the bits in use now
void llPaced(bool on);                  // before llLoopTop: this match rolls back
// Whether the pass that starts now draws its frame; without, it only runs the frame's logic. Until the next
// loop top. false: the main loop is not Brawl's, and every pass draws.
bool llDraw(bool draw);
void llFlush();                         // before a pass that draws: a picture still not copied takes the place
                                        // of the one that waits for its refresh
// The match's line ("low latency: ..."), written into out (at least 300 bytes); 0 when it was never on.
bool llMatchLine(char* out);
// For the timing probe: the game's frame buffer and retrace count, and a call after each early copy
// with the slot it filled.
unsigned char* llFrameBuffer();
bool llWillDraw();
unsigned llRetraces();
extern void (*llCopyHook)(unsigned slot);

#endif
