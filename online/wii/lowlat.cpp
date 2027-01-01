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
typedef void (*RetraceFn)(u32 count);
typedef RetraceFn (*SetRetraceFn)(RetraceFn fn);
const IrqOffFn IRQ_OFF = (IrqOffFn)0x801DCF10;           // OSDisableInterrupts
const IrqRestoreFn IRQ_RESTORE = (IrqRestoreFn)0x801DCF38;  // OSRestoreInterrupts
const CacheFn DC_FLUSH = (CacheFn)0x801D76E8;            // DCFlushRange
const CacheFn IC_INVALIDATE = (CacheFn)0x801D77CC;       // ICInvalidateRange
const FbFn FB_COPY = (FbFn)0x80023ECC;                   // gfFrameBuffer's copy to the next slot's XFB
const CbFn SET_DRAW_DONE_CB = (CbFn)0x801F0CE8;          // GXSetDrawDoneCallback
const VoidFn SET_DRAW_DONE = (VoidFn)0x801F0998;         // GXSetDrawDone
const ResumeFn RESUME = (ResumeFn)0x801E1364;            // OSResumeThread
const SetRetraceFn SET_RETRACE_CB = (SetRetraceFn)0x801E8034;  // the callback gfFrameBuffer's is set with
const VoidFn DRAW_DONE_CB = (VoidFn)0x80023D90;          // marks the last copied slot copied (2)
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
const Patch P_S = {0x80017918, 0x4800C1CD, 0x60000000};  // paced: the drawn pass without sync
const Patch P_NOCLEAR = {0x80023FD0, 0x38800001, 0x38800000};  // the copy without its EFB clear
// A pass without a picture: the main loop takes the path of the game's error screen (gfApplication+0xED bit
// 0x10, read here), without the wait for a frame buffer at its start (only the one for the GPU, as what it draws
// from may be freed next: GXDrawDone), without all it draws (gfErrorManager's almost white background over the
// whole screen, its message and the fade: the EFB may hold a picture that is not copied yet) and without the
// draw-sync token at its end.
const Patch P_U[4] = {
    {0x80017404, 0x881700ED, 0x38000010},
    {0x80017420, 0x4800C6C5, 0x481D9611},
    {0x8001742C, 0x806DBB90, 0x4800001C},  // on at 0x80017448
    {0x800174F0, 0x4800C781, 0x60000000},
};
volatile u32* const SI_POLL = (volatile u32*)0xCC006430;       // Wii Serial Interface poll register (X/Y/EN/VBCPY)
typedef volatile unsigned short VReg;
VReg* const VI = (VReg*)0xCC002000;                             // the video interface's registers
VReg* const VI_NEXT = (VReg*)0x804DE550;                        // the system library's copy, written at a refresh

u32 want_ = 3;  // ppw_net.json's bits (default: A + B)
u32 mode_;      // in use now
bool running_, aOff, bOff, cOff, everOn;
bool waited;    // the session waited for the peer in this pass
u32 lastRetrace, passes, copies, skips, skipRun, late, lateAt[3], stepDown, padPasses, padNotRun, refused;
u32 siSavedXY, siTargetXY, siOrig, siNew, siReapply;
// A match that rolls back (paced). One of the two buffers is on the TV, so a picture can be copied once the
// one before it is shown. When SURPLUS pictures in a row were drawn 2 ms or more before that refresh, the next
// one replaces the one that waits for it, or all of them would come a refresh late from then on.
const u32 SURPLUS = 30;
bool pacedWant, paced, undrawn;
bool pending;          // the last picture is not copied yet
volatile u32 drawnAt;  // ... and when the GPU was done with it (0: not yet)
RetraceFn retraceWas;
volatile u32 retraceAt;
u32 surplus, replaced, undrawnPasses, overWaiting;  // ... of them, begun while a picture waited in the EFB
volatile u32 shownAgain;                             // refreshes with no new picture
volatile bool missed;                                // the last refresh was one
u32 lateFlips;                                       // ... that got theirs after all
u32 missedBy[6];                                     // the others' came up to 0.5, 1, 2, 4, 8 ms after it, or more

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
        if ((cur & 0xFC000000u) == 0 && (cur & 0xF0u) != 0 && y >= 1 && y < 6 && x >= 32 && x <= 600) {
            siSavedXY = cur & 0x03FFFF00u;
            siTargetXY = (*(volatile unsigned short*)0xCC00206Cu & 1u) ? 0x00410800u : 0x002B0600u;
            siOrig = cur;
            siNew = siTargetXY | (cur & 0xFFu);
            *SI_POLL = siNew;
            ok = true;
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

volatile u32& slotState(u8* fb, u32 slot) { return *(volatile u32*)(fb + 0xC + 8 * slot); }

void onRetrace(u32 count)
{
    retraceAt = OSGetTick();
    u8* fb = frameBuffer();
    bool fresh = false;
    for (u32 i = 0; i < fb[4]; ++i)
        fresh = fresh || slotState(fb, i) == 2;
    shownAgain += !fresh;
    missed = !fresh;
    if (retraceWas)
        retraceWas(count);
}

// A picture done just after the refresh it was for still goes up in it (as SlippWii's late_flip: its author saw each
// one up to 1.15 ms late come out whole on a capture card). A refresh's interrupt comes at a field's first line, and the
// TV's hardware takes the buffer's address up to where the picture starts, 21 lines on. Not in 480p: nobody measured it.
void lateFlip()
{
    const u32 second = VI[0x30 / 2] & 0x7FF, line = VI[0x2C / 2] & 0x7FF;  // the second field's first line; now
    if (!missed || second >= 300 || line - (line < second ? 1 : second) >= 16)
        return;
    missed = false;
    --shownAgain;
    ++lateFlips;
    retraceWas(0);  // the game's own: this buffer is shown, the one before it free
    for (u32 i = 0x1C; i < 0x28; i += i & 2 ? 6 : 2)  // what the refresh writes: both fields' addresses
        VI[i / 2] = VI_NEXT[i / 2];
}

// The GPU is done (paced): with a copy, or with the drawing of a picture that has no buffer yet.
void onFinish()
{
    u8* fb = frameBuffer();
    if (slotState(fb, fb[6]) == 1) {
        DRAW_DONE_CB();  // (takes itself out)
        SET_DRAW_DONE_CB((void*)onFinish);
        lateFlip();
#ifdef PPS3_TESTLINK
        if (missed) {
            const u32 by = (OSGetTick() - retraceAt) * 2 / TICKS_PER_MS;
            ++missedBy[by < 1 ? 0 : by < 2 ? 1 : by < 4 ? 2 : by < 8 ? 3 : by < 16 ? 4 : 5];
            missed = false;
        }
#endif
    } else if (pending && !drawnAt) {
        drawnAt = OSGetTick() | 1;
    }
}

// The picture that ended last, into this slot, the EFB cleared after it (paced; interrupts off).
void copyTo(u8* fb, u32 slot)
{
    fb[7] = (u8)slot;
    FB_COPY(fb);
    slotState(fb, slot) = 1;
    fb[6] = (u8)slot;
    fb[7] = (u8)((slot + 1) % fb[4]);
    SET_DRAW_DONE();
    if (llCopyHook)
        llCopyHook(slot);
    ++copies;
    pending = false;
}

void tryCopy()
{
    if (!pending)
        return;
    u8* fb = frameBuffer();
    const int level = IRQ_OFF();
    if (slotState(fb, fb[7]) == 0) {
        surplus = drawnAt && (int)(retraceAt - drawnAt) >= (int)(2 * TICKS_PER_MS) ? surplus + 1 : 0;
        copyTo(fb, fb[7]);
    } else if (surplus >= SURPLUS && drawnAt && slotState(fb, fb[6]) == 2) {
        surplus = 0;
        ++replaced;
        copyTo(fb, fb[6]);
    }
    IRQ_RESTORE(level);
}

void setPaced()
{
    const u8* fb = frameBuffer();
    if (pacedWant && (!fb || !(fb[0x74] & 0x08) || fb[4] < 2 || fb[7] >= fb[4] || !swap(P_S, true)))
        return;
    if (!pacedWant)
        swap(P_S, false);
    paced = pacedWant;
    pending = false;
    surplus = 0;
    if (paced) {
        retraceAt = OSGetTick();
        retraceWas = SET_RETRACE_CB(onRetrace);
        SET_DRAW_DONE_CB((void*)onFinish);
    } else {
        SET_RETRACE_CB(retraceWas);
        const u8* f = frameBuffer();  // (its callback only for a copy still under way)
        SET_DRAW_DONE_CB(f && slotState((u8*)f, f[6]) == 1 ? (void*)DRAW_DONE_CB : 0);
    }
}

// Paced, at the loop top. The game's own way back only with a picture in the EFB, which its sync copies.
void picture(bool drew)
{
    if (pacedWant != paced && drew)
        setPaced();
    if (!paced)
        return;
    if (drew) {
        drawnAt = 0;
        pending = true;
    }
    tryCopy();
    if (pending && drew)
        SET_DRAW_DONE();  // (sets drawnAt)
    if (!pacedWant)
        llFlush();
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
bool llWillDraw() { return !undrawn; }
unsigned llRetraces() { return retraces(); }
void llNoteWait() { waited = true; }
unsigned llSinceRefresh() { return paced ? (OSGetTick() - retraceAt) * 4 / 243 + 1 : 0; }

void llPaced(bool on) { pacedWant = on; }

bool llDraw(bool draw)
{
    if (draw != undrawn)
        return true;
    for (u32 i = 0; i < 4; ++i)
        if (*(volatile u32*)P_U[i].at != (draw ? P_U[i].patched : P_U[i].stock)) {
            ++refused;
            return false;
        }
    for (u32 i = 0; i < 4; ++i)
        swap(P_U[i], !draw);
    undrawn = !draw;
    undrawnPasses += undrawn;
    overWaiting += undrawn && pending;
    return true;
}

void llFlush()
{
    if (!paced || !pending)
        return;
    for (const u32 t0 = OSGetTick(); !drawnAt && OSGetTick() - t0 < 50 * TICKS_PER_MS;)
        ;
    tryCopy();
    if (!pending)
        return;
    u8* fb = frameBuffer();
    const int level = IRQ_OFF();
    ++replaced;
    copyTo(fb, slotState(fb, fb[7]) == 0 ? fb[7] : fb[6]);
    IRQ_RESTORE(level);
}

void llLoopTop(bool running)
{
    const bool drew = !undrawn;
    llDraw(true);
    if (running && !running_) {
        aOff = bOff = cOff = false;
        lastRetrace = passes = copies = skips = skipRun = late = stepDown = padPasses = padNotRun = 0;
        siOrig = siNew = siReapply = 0;
        replaced = undrawnPasses = overWaiting = shownAgain = lateFlips = 0;
        for (u32& n : missedBy)
            n = 0;
        everOn = false;
    }
    running_ = running;
    picture(drew);
    const u32 want = running ? (pacedWant ? (want_ | 1u) & ~2u : want_) & ~((aOff ? 1u : 0u) | (bOff ? 2u : 0u) | (cOff ? 4u : 0u)) : 0;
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

u32 padAt;  // the last pad pass made here
void llPadPass()
{
    padAt = OSGetTick();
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
    tryCopy();
    // (a paced match makes its own when a frame is due)
    if (mode_ & 1 && OSGetTick() - padAt >= (paced ? 50 : 16) * TICKS_PER_MS)
        llPadPass();
}

bool llMatchLine(char* out)
{
    if (!everOn && !want_)
        return false;
    const u8* fb = frameBuffer();
    out += sprintf(out,
            "low latency: asked %u, end %u; copies %u, skip %u, late %u%s%u; pad %u, miss %u; "
            "SI %08x->%08x (re %u); passes %u; ref %u; buffers %u; replaced %u, undrawn %u (%u over a waiting one), refreshes without a new picture %u",
            want_, mode_, copies, skips, late, stepDown ? ", off@" : ", sd ", stepDown,
            padPasses, padNotRun, siOrig, siNew, siReapply, passes, refused, fb ? fb[4] : 0, replaced, undrawnPasses, overWaiting, shownAgain);
#ifdef PPS3_TESTLINK
    sprintf(out, "; fields of %u lines, late flips %u; late up to 0.5 ms %u, 1: %u, 2: %u, 4: %u, 8: %u, more: %u", VI[0x30 / 2] & 0x7FF, lateFlips, missedBy[0], missedBy[1],
            missedBy[2], missedBy[3], missedBy[4], missedBy[5]);
#endif
    return true;
}
