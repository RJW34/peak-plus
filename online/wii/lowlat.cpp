// lowlat.cpp: see lowlat.h. Addresses are Brawl's (RSBE01), the same in P+; every patched word is
// checked against Brawl's own before it is written, and nothing is done on a mismatch.
//
// The game's frame buffer (gfFrameBuffer, *(r13 - 0x4424)): slot count +4, slot shown +5, last copied
// +6, next to copy +7, per slot a state word at +0xC + 8 * slot (0 free, 1 copy queued, 2 copied, 3
// shown) and its XFB at +0x10 + 8 * slot, flags +0x74 (0x08: copies on). Stock, gfFrameBuffer::sync
// (0x80023AE4, at the start of each frame's render) waits for a free slot, then copies the previous
// frame's picture into it (0x80023ECC, with an EFB clear) and queues it; the VI callback (0x80023CA8)
// shows a copied slot at the next retrace. So a finished picture waits a whole refresh in the EFB.
// B copies it at the loop top instead (the frame just ended), with the same bookkeeping, and turns
// sync's own bookkeeping off (its copy still runs, into the free slot, for its EFB clear only).
// A: the pad thread (gfPadReadThread) runs one pass per tick of a 60 Hz alarm (0x80028B20 resumes
// it). With A the alarm no longer resumes it; the loop top does (OSResumeThread: the pad thread has
// the higher priority, so its pass runs to its own suspend inside the call).
typedef unsigned int u32;
typedef unsigned char u8;

extern "C" {
int sprintf(char* out, const char* fmt, ...);
void OSReport(const char* fmt, ...);
u32 OSGetTick(void);
}
#include "lowlat.h"

namespace {
typedef int (*IrqOffFn)();
typedef int (*IrqRestoreFn)(int level);
typedef void (*CacheFn)(void* at, u32 n);
typedef void (*FbFn)(void* fb);
typedef void (*CbFn)(void* fn);
typedef void (*VoidFn)();
typedef int (*ResumeFn)(void* thread);
const IrqOffFn IRQ_OFF = (IrqOffFn)0x801DCF10;           // OSDisableInterrupts
const IrqRestoreFn IRQ_RESTORE = (IrqRestoreFn)0x801DCF38;  // OSRestoreInterrupts
const CacheFn DC_FLUSH = (CacheFn)0x801D76E8;            // DCFlushRange
const CacheFn IC_INVALIDATE = (CacheFn)0x801D77CC;       // ICInvalidateRange
const FbFn FB_COPY = (FbFn)0x80023ECC;                   // gfFrameBuffer's copy to the next slot's XFB
const CbFn SET_DRAW_DONE_CB = (CbFn)0x801F0CE8;          // GXSetDrawDoneCallback
const VoidFn SET_DRAW_DONE = (VoidFn)0x801F0998;         // GXSetDrawDone
const ResumeFn RESUME = (ResumeFn)0x801E1364;            // OSResumeThread
const u32 DRAW_DONE_CB = 0x80023D90;                     // marks the last copied slot copied (2)
const u32 TICKS_PER_MS = 243000 / 4;                     // the bus clock / 4 / 1000

struct Patch {
    u32 at, stock, patched;
};
const Patch P_A = {0x80028B50, 0x481B8815, 0x60000000};  // the alarm's OSResumeThread of the pad thread
const Patch P_B[3] = {
    {0x80023BA8, 0x481CD141, 0x60000000},  // sync: no draw-done callback for its copy
    {0x80023BDC, 0x40820048, 0x48000048},  // sync: no slot bookkeeping
    {0x80023C24, 0x481CCD75, 0x60000000},  // sync: no GXSetDrawDone
};
const Patch P_NOCLEAR = {0x80023FD0, 0x38800001, 0x38800000};  // the copy without its EFB clear
volatile u32* const SI_POLL = (volatile u32*)0xCC006430;       // Wii Serial Interface poll register (X/Y/EN/VBCPY)

u32 want_ = 7;  // ppw_net.json's bits (default: A + B + C)
u32 mode_;      // in use now
bool running_, aOff, bOff, cOff, everOn;
bool waited;    // the session waited for the peer in this pass
u32 lastRetrace, passes, copies, skips, skipRun, late, lateAt[3], stepDown, padPasses, padNotRun, refused;
u32 siSavedXY, siTargetXY, siOrig, siNew, siReapply;

u32 sda()
{
    u32 r;
    asm volatile("mr %0, 13" : "=r"(r));
    return r;
}
u8* frameBuffer() { return *(u8**)(sda() - 0x4424); }
u32 retraces() { return *(volatile u32*)(sda() - 0x3BD4); }  // VIGetRetraceCount's
u8* padThread()
{
    const u32 o = *(u32*)(sda() - 0x43E0);
    const u32 t = o ? *(u32*)(o + 0xB54) : 0;
    return t ? (u8*)(t + 8) : 0;
}
volatile int* suspendCount(u8* thread) { return (volatile int*)(thread + 0x2CC); }  // OSThread.suspend

// Writes one instruction word (interrupts off, out of the data cache, the instruction cache dropped).
void put(u32 at, u32 word)
{
    *(volatile u32*)at = word;
    DC_FLUSH((void*)at, 4);
    IC_INVALIDATE((void*)at, 4);
}

bool swap(const Patch& p, bool on)
{
    const u32 from = on ? p.stock : p.patched, to = on ? p.patched : p.stock;
    const int level = IRQ_OFF();
    const bool ok = *(volatile u32*)p.at == from;
    if (ok)
        put(p.at, to);
    IRQ_RESTORE(level);
    if (!ok) {
        ++refused;
        OSReport("[LOWLAT] %08x holds %08x, not %08x: left alone\n", p.at, *(volatile u32*)p.at, from);
    }
    return ok;
}

bool setA(bool on)
{
    if (on && !padThread())
        return false;
    return swap(P_A, on);
}

bool setB(bool on)
{
    if (on) {
        // all three or none
        for (u32 i = 0; i < 3; ++i)
            if (*(volatile u32*)P_B[i].at != P_B[i].stock || *(volatile u32*)P_NOCLEAR.at != P_NOCLEAR.stock) {
                ++refused;
                OSReport("[LOWLAT] the frame buffer's code is not Brawl's (%08x): no early copies\n", P_B[i].at);
                return false;
            }
    }
    bool ok = true;
    for (u32 i = 0; i < 3; ++i)
        ok = swap(P_B[i], on) && ok;
    return ok;
}

// C: raise the Wii's SI hardware auto-poll rate (0xCC006430: bits 25..16 = X lines between polls,
// bits 15..8 = Y polls/frame, bits 7..0 = EN/VBCPY). Stock is ~1 poll/frame (0-16.7 ms old when
// PADRead runs); 4-8 polls/frame (240-480 Hz) keeps the hardware buffer <=2-4 ms old while keeping
// X >= 32 lines (well above the ~8-line 4-port transfer time) and preserving EN/VBCPY bits.
bool setC(bool on)
{
    if (on) {
        const int level = IRQ_OFF();
        const u32 cur = *SI_POLL;
        const u32 x = (cur >> 16) & 0x3FFu;
        const u32 y = (cur >> 8) & 0xFFu;
        bool ok = false;
        if ((cur & 0xFC000000u) == 0 && (cur & 0xF0u) != 0 && y >= 1 && y < 4 && x >= 100 && x <= 600) {
            const u32 total = x * y;
            const u32 newY = total >= 256 ? 8u : 4u;
            const u32 newX = total / newY;
            if (newX >= 32) {
                siSavedXY = cur & 0x03FFFF00u;
                siTargetXY = (newX << 16) | (newY << 8);
                siOrig = cur;
                siNew = siTargetXY | (cur & 0xFFu);
                *SI_POLL = siNew;
                ok = true;
            }
        }
        IRQ_RESTORE(level);
        if (!ok)
            OSReport("[LOWLAT] SIPOLL %08x left alone\n", cur);
        return ok;
    }
    if (siSavedXY) {
        const int level = IRQ_OFF();
        const u32 cur = *SI_POLL;
        *SI_POLL = siSavedXY | (cur & 0xFFu);
        siSavedXY = siTargetXY = 0;
        IRQ_RESTORE(level);
    }
    return true;
}

// B at the loop top: the frame that just ended goes to the free slot now, as sync would have done
// at the next render.
void earlyCopy()
{
    u8* fb = frameBuffer();
    if (!fb || !(fb[0x74] & 0x08) || fb[4] < 2 || fb[4] > 3 || fb[7] >= fb[4]) {
        ++skips;
        ++skipRun;
        return;
    }
    const int level = IRQ_OFF();
    volatile u32* state = (volatile u32*)(fb + 0xC + 8 * fb[7]);
    if (*state == 0) {
        SET_DRAW_DONE_CB((void*)DRAW_DONE_CB);
        put(P_NOCLEAR.at, P_NOCLEAR.patched);
        FB_COPY(fb);
        put(P_NOCLEAR.at, P_NOCLEAR.stock);
        *state = 1;
        fb[6] = fb[7];
        fb[7] = (u8)((fb[7] + 1) % fb[4]);
        SET_DRAW_DONE();
        if (llCopyHook)
            llCopyHook(fb[6]);
        ++copies;
        skipRun = 0;
    } else {
        ++skips;
        ++skipRun;
    }
    IRQ_RESTORE(level);
}

// B's step-down: a pass that took two refreshes or more on our own (not a wait for the peer) shows a
// picture twice where stock would have absorbed it. Three within 600 passes, or three skipped copies
// in a row, and B is off for the rest of the match.
void stepDownCheck()
{
    const u32 r = retraces();
    if (lastRetrace && r - lastRetrace >= 2 && !waited) {
        lateAt[late % 3] = passes;
        ++late;
        if (late >= 3 && passes - lateAt[late % 3] < 600)
            bOff = true;
    }
    lastRetrace = r;
    if (skipRun >= 3)
        bOff = true;
    if (bOff && !stepDown)
        stepDown = passes;
}
}  // namespace

void (*llCopyHook)(unsigned slot);
void llConfig(unsigned bits) { want_ = bits & 7; }
unsigned llMode() { return mode_; }
unsigned char* llFrameBuffer() { return frameBuffer(); }
unsigned llRetraces() { return retraces(); }
void llNoteWait() { waited = true; }

void llLoopTop(bool running)
{
    if (running && !running_) {
        aOff = bOff = cOff = false;
        lastRetrace = passes = copies = skips = skipRun = late = stepDown = padPasses = padNotRun = 0;
        siOrig = siNew = siReapply = 0;
        everOn = false;
    }
    running_ = running;
    const u32 want = running ? want_ & ~((aOff ? 1u : 0u) | (bOff ? 2u : 0u) | (cOff ? 4u : 0u)) : 0;
    if (running)
        ++passes;
    if (want != mode_) {
        // switched at a loop top, with nothing else this pass (the early copy waits for the next)
        u32 now = mode_;
        if ((want ^ mode_) & 1) {
            if (setA(want & 1))
                now ^= 1;
            else if (want & 1)
                aOff = true;
        }
        if ((want ^ mode_) & 2) {
            if (setB(want & 2))
                now ^= 2;
            else if (want & 2)
                bOff = true;
        }
        if ((want ^ mode_) & 4) {
            if (setC(want & 4))
                now ^= 4;
            else if (want & 4)
                cOff = true;
        }
        mode_ = now;
        everOn = everOn || now;
        lastRetrace = 0;
        waited = false;
        return;
    }
    if ((mode_ & 4) && siTargetXY && (*SI_POLL & 0x03FFFF00u) != siTargetXY) {
        const int level = IRQ_OFF();
        *SI_POLL = siTargetXY | (*SI_POLL & 0xFFu);
        IRQ_RESTORE(level);
        ++siReapply;
    }
    if (mode_ & 2) {
        stepDownCheck();
        if (!bOff)
            earlyCopy();
    }
    waited = false;
}

void llPadPass()
{
    if (!(mode_ & 1))
        return;
    u8* t = padThread();
    if (!t || *suspendCount(t) != 1) {
        ++padNotRun;  // not suspended where it should be: leave it to its alarm
        aOff = true;
        return;
    }
    RESUME(t);
    if (*suspendCount(t) != 1) {
        ++padNotRun;  // the pass did not run to its suspend inside the call
        aOff = true;
    } else {
        ++padPasses;
    }
}

void llWaitTick()
{
    static u32 last;
    if (!(mode_ & 1))
        return;
    const u32 t = OSGetTick();
    if (t - last >= 16 * TICKS_PER_MS) {
        last = t;
        llPadPass();
    }
}

bool llMatchLine(char* out)
{
    if (!everOn && !want_)
        return false;
    sprintf(out,
            "low latency: asked %u, end %u; copies %u, skip %u, late %u%s%u; pad %u, miss %u; "
            "SI %08x->%08x (re %u); passes %u; ref %u",
            want_, mode_, copies, skips, late, stepDown ? ", off@" : ", sd ", stepDown,
            padPasses, padNotRun, siOrig, siNew, siReapply, passes, refused);
    return true;
}
