// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// rollback_sound.cpp: see rollback_sound.h. Addresses are Brawl's (RSBE01), the same in P+.
//
// SoundArchivePlayer::detail_SetupSound (0x801C9950) starts every sound: it takes a sound object from one
// of three small pools (the three calls in SITES), prepares it and attaches the game's SoundHandle to it
// (0x801C9C70, r28 the handle, r24 the sound, r29 the sound's id). BasicSound: the handle that holds it
// +0x08, its temporary handle +0x0C, its id +0x78, its link in its pool's list +0xB8; the vtable's +0x18 is
// Stop(frames to fade). SoundArchivePlayer: the pools' lists {count, first link} at +0x3C (sequences), +0x64
// (streams: the music) and +0x8C (waves).

#include "rollback_sound.h"

typedef unsigned int u32;
typedef unsigned char u8;

namespace {
typedef int (*IrqOffFn)();
typedef int (*IrqRestoreFn)(int level);
typedef void (*CacheFn)(void* at, u32 n);
typedef void (*StopFn)(u32 sound, int fade);
typedef int (*PauseFn)(u32 system, int musicToo);
const IrqOffFn IRQ_OFF = (IrqOffFn)0x801DCF10;              // OSDisableInterrupts
const IrqRestoreFn IRQ_RESTORE = (IrqRestoreFn)0x801DCF38;  // OSRestoreInterrupts
const CacheFn DC_FLUSH = (CacheFn)0x801D76E8;               // DCFlushRange
const CacheFn IC_INVALIDATE = (CacheFn)0x801D77CC;          // ICInvalidateRange
// The sound system's own pause (its flag at +0x720): the music at half its volume, the other sounds held; and back.
const PauseFn SND_PAUSE = (PauseFn)0x80076860, SND_RESUME = (PauseFn)0x80076A6C;
const u32 SND_SYSTEM = 0x805A01D0;
const u32 ATTACH = 0x801C9C70;
const u32 ALLOCATORS = 0x801CB13C, ALLOCATORS_END = 0x801CBC60;
const int FADE = 3;  // frames: a sound cut off at once clicks
const u32 POOL_SEQ = 0x40, POOL_STRM = 0x68, POOL_WAVE = 0x90;  // the lists' first links

struct Started {
    u32 id, sound;
    bool music;
};
struct Frame {
    int frame;
    u32 n;
    bool paused;  // the sound system, before this frame
    Started s[24];
};
struct Defer {
    u32 sound, id;
    int frame, fade;
};
const u32 DEFER_MAX = 16;
struct {
    Defer d[DEFER_MAX];
    u32 n;
    bool guessing;
} df;              // BasicSound::Stop deferred while the frame is still a guess
Frame frames[8];   // the sounds of each frame's newest run, by frame % 8
Frame earlier;     // the ones this frame's earlier run started, less those it has started again
Frame* now;        // the frame that runs now
bool again_;       // ... for a second time or more
u32 player;        // the SoundArchivePlayer
int newest;        // the last frame that ran
bool on;

u32& at(u32 a) { return *(u32*)a; }
bool okAddr(u32 a) { return !(a & 3) && ((a >= 0x80000000 && a < 0x817FFFF0) || (a >= 0x90000000 && a < 0x93FFFFF0)); }

bool inPool(u32 sound, u32 pool)
{
    const u32 head = player + pool;
    bool found = false;
    const int level = IRQ_OFF();
    u32 link = player ? at(head) : 0;
    for (u32 n = 0; !found && okAddr(link) && link != head && n < 256; ++n) {
        found = link - 0xB8 == sound;
        link = at(link);
    }
    IRQ_RESTORE(level);
    return found;
}

// Still the sound that was started, and not over.
bool plays(const Started& s)
{
    return s.sound && at(s.sound + 0x78) == s.id &&
           (inPool(s.sound, POOL_WAVE) || inPool(s.sound, POOL_SEQ) || inPool(s.sound, POOL_STRM));
}

// Links to handles that hold another sound by now (a rollback puts the game's handles back).
void cutHandles(u32 sound)
{
    for (u32 off = 8; off <= 12; off += 4)
        if (okAddr(at(sound + off)) && at(at(sound + off)) != sound)
            at(sound + off) = 0;
}

u32 irqOff()
{
    u32 m;
    asm volatile("mfmsr %0" : "=r"(m));
    asm volatile("mtmsr %0" ::"r"(m & ~0x8000u) : "memory");
    return m;
}
void irqRestore(u32 m) { asm volatile("mtmsr %0" ::"r"(m) : "memory"); }

void dropDefers(u32 sound, int from)
{
    const u32 msr = irqOff();
    for (u32 i = 0; i < df.n;) {
        if (df.d[i].sound == sound || df.d[i].frame >= from)
            df.d[i] = df.d[--df.n];
        else
            ++i;
    }
    irqRestore(msr);
}

void flushDefers(int sure)
{
    for (;;) {
        Defer d = {0, 0, 0, 0};
        const u32 msr = irqOff();
        for (u32 i = 0; i < df.n; ++i)
            if (df.d[i].frame < sure) {
                d = df.d[i];
                df.d[i] = df.d[--df.n];
                break;
            }
        irqRestore(msr);
        if (!d.sound)
            return;
        const Started s = {d.id, d.sound, false};
        if (plays(s)) {
            cutHandles(d.sound);
            ((StopFn)at(at(d.sound) + 0x18))(d.sound, d.fade);
        }
    }
}

struct Site {
    u32 at, was, target;
};
void sndAllocCall();
void sndAttachCall();
void sndStopCall();
const Site SITES[5] = {
    {0x801C9BFC, 0x48001CB1, 0x801CB8AC},  // detail_AllocWaveSound
    {0x801C9AAC, 0x48001691, 0x801CB13C},  // detail_AllocSeqSound
    {0x801C9B54, 0x480019A1, 0x801CB4F4},  // detail_AllocStrmSound
    {0x801C9C78, 0x48000B25, 0x801CA79C},  // SoundHandle::detail_AttachSound
    {0x801BC684, 0x9421FFD0, 0x801BC688},  // BasicSound::Stop
};

void put(u32 a, u32 word)
{
    at(a) = word;
    DC_FLUSH((void*)a, 4);
    IC_INVALIDATE((void*)a, 4);
}
}  // namespace

SndCounts sndCounts;

extern "C" u32 sndGiven;
u32 sndGiven;  // the playing sound that sndAlloc gives the game instead of a new one

// A sound is about to be taken from a pool. Returns where the game goes on: the allocator, detail_SetupSound's
// end with sndGiven, or 0: as if the pool had none left.
extern "C" u32 sndAlloc(u32 handle, u32 id, u32 archivePlayer, u32 back)
{
    u32 allocator = 0;
    for (u32 i = 0; i < 3; ++i)
        if (SITES[i].at + 4 == back)
            allocator = SITES[i].target;
    player = archivePlayer;
    sndGiven = 0;
    ++sndCounts.starts;
    if (!again_)
        return allocator;
    for (u32 i = 0; i < earlier.n; ++i) {
        const Started s = earlier.s[i];
        if (s.id != id)
            continue;
        earlier.s[i] = earlier.s[--earlier.n];
        if (!plays(s)) {
            ++sndCounts.ended;
            return 0;
        }
        // The game's own table of sound effects gives each start its next free handle: the one that holds
        // the sound from the earlier run lets go of it.
        const u32 holder = at(s.sound + 8);
        if (holder != handle && okAddr(holder) && at(holder) == s.sound)
            at(holder) = 0;
        at(s.sound + 8) = 0;
        sndGiven = s.sound;
        ++sndCounts.kept;
        return ATTACH;
    }
    return allocator;
}

extern "C" void sndAttached(u32 sound, u32 id)
{
    // a new use of this object: what an older frame started with it is over
    for (u32 f = 0; f < 8 && sound != sndGiven; ++f)
        for (u32 i = 0; i < frames[f].n; ++i)
            if (frames[f].s[i].sound == sound)
                frames[f].s[i].sound = 0;
    for (u32 i = 0; sound != sndGiven && i < earlier.n; ++i)
        if (earlier.s[i].sound == sound)
            earlier.s[i].sound = 0;
    if (sound != sndGiven && df.n)
        dropDefers(sound, 0x7FFFFFFF);
    if (!now) {
        sndGiven = 0;
        return;
    }
    if (now->n < 24) {
        const Started s = {id, sound, inPool(sound, POOL_STRM)};
        now->s[now->n++] = s;
    } else {
        ++sndCounts.lost;
    }
    sndGiven = 0;
}

// Whether BasicSound::Stop leaves this sound alone. (Not when an allocator makes room: it asks until it has.)
extern "C" u32 sndKeep(u32 sound, u32 back, int fade)
{
    if (!now)
        return 0;
    if (back >= ALLOCATORS && back < ALLOCATORS_END) {
        if (df.n)
            dropDefers(sound, 0x7FFFFFFF);
        if (again_)
            cutHandles(sound);
        return 0;
    }
    if (again_) {
        bool ahead = false;
        for (u32 i = 0; i < earlier.n; ++i)
            ahead = ahead || earlier.s[i].sound == sound;
        for (u32 f = 0; f < 8; ++f)
            for (u32 i = 0; frames[f].frame > now->frame && i < frames[f].n; ++i)
                ahead = ahead || frames[f].s[i].sound == sound;
        if (ahead) {
            ++sndCounts.stopsLeft;
            return 1;
        }
    }
    if (!df.guessing)
        return 0;
    const u32 msr = irqOff();
    u32 slot = df.n;
    for (u32 i = 0; i < df.n; ++i)
        if (df.d[i].sound == sound)
            slot = i;
    if (slot < DEFER_MAX) {
        const Defer d = {sound, at(sound + 0x78), now->frame, fade};
        df.d[slot] = d;
        if (slot == df.n)
            ++df.n;
        irqRestore(msr);
        ++sndCounts.stopsLeft;
        return 1;
    }
    irqRestore(msr);
    return 0;
}

namespace {
__attribute__((naked)) void sndAllocCall()
{
    asm volatile(
        "stwu 1, -64(1)\n\t"
        "mflr 0\n\t"
        "stw 0, 68(1)\n\t"
        "stw 3, 8(1)\n\t"
        "stw 4, 12(1)\n\t"
        "stw 5, 16(1)\n\t"
        "stw 6, 20(1)\n\t"
        "stw 7, 24(1)\n\t"
        "stw 8, 28(1)\n\t"
        "stw 9, 32(1)\n\t"
        "stw 10, 36(1)\n\t"
        "mr 3, 28\n\t"
        "mr 4, 8\n\t"
        "mr 5, 27\n\t"
        "mr 6, 0\n\t"
        "bl sndAlloc\n\t"
        "mtctr 3\n\t"
        "cmpwi 3, 0\n\t"
        "lwz 0, 68(1)\n\t"
        "mtlr 0\n\t"
        "lwz 3, 8(1)\n\t"
        "lwz 4, 12(1)\n\t"
        "lwz 5, 16(1)\n\t"
        "lwz 6, 20(1)\n\t"
        "lwz 7, 24(1)\n\t"
        "lwz 8, 28(1)\n\t"
        "lwz 9, 32(1)\n\t"
        "lwz 10, 36(1)\n\t"
        "addi 1, 1, 64\n\t"
        "bne 1f\n\t"
        "li 3, 0\n\t"
        "blr\n"
        "1:\n\t"
        "lis 12, sndGiven@ha\n\t"
        "lwz 12, sndGiven@l(12)\n\t"
        "cmpwi 12, 0\n\t"
        "beq 2f\n\t"
        "mr 24, 12\n"
        "2:\n\t"
        "bctr\n\t");
}

__attribute__((naked)) void sndAttachCall()
{
    asm volatile(
        "stwu 1, -32(1)\n\t"
        "mflr 0\n\t"
        "stw 0, 36(1)\n\t"
        "stw 3, 8(1)\n\t"
        "stw 4, 12(1)\n\t"
        "mr 3, 4\n\t"
        "mr 4, 29\n\t"
        "bl sndAttached\n\t"
        "lwz 0, 36(1)\n\t"
        "mtlr 0\n\t"
        "lwz 3, 8(1)\n\t"
        "lwz 4, 12(1)\n\t"
        "addi 1, 1, 32\n\t"
        "lis 12, 0x801C\n\t"
        "ori 12, 12, 0xA79C\n\t"
        "mtctr 12\n\t"
        "bctr\n\t");
}

__attribute__((naked)) void sndStopCall()
{
    asm volatile(
        "stwu 1, -32(1)\n\t"
        "mflr 0\n\t"
        "stw 0, 36(1)\n\t"
        "stw 3, 8(1)\n\t"
        "stw 4, 12(1)\n\t"
        "mr 5, 4\n\t"
        "mr 4, 0\n\t"
        "bl sndKeep\n\t"
        "cmpwi 3, 0\n\t"
        "lwz 0, 36(1)\n\t"
        "mtlr 0\n\t"
        "lwz 3, 8(1)\n\t"
        "lwz 4, 12(1)\n\t"
        "addi 1, 1, 32\n\t"
        "bnelr\n\t"
        "stwu 1, -48(1)\n\t"  // Stop's first instruction
        "lis 12, 0x801B\n\t"
        "ori 12, 12, 0xC688\n\t"
        "mtctr 12\n\t"
        "bctr\n\t");
}
}  // namespace

bool sndStart(u32 stubs)
{
    for (u32 i = 0; i < 5; ++i)
        if (at(SITES[i].at) != SITES[i].was)
            return false;
    for (u32 i = 0; i < 8; ++i) {
        frames[i].frame = -1;
        frames[i].n = 0;
    }
    earlier.n = 0;
    now = 0;
    df.n = 0;
    again_ = df.guessing = false;
    player = sndGiven = 0;
    newest = -1;
    SndCounts none = {0, 0, 0, 0, 0, 0, 0};
    sndCounts = none;
    // A branch does not reach from the game's code to ours: each goes by way of a stub near it.
    const u32 calls[3] = {(u32)sndAllocCall, (u32)sndAttachCall, (u32)sndStopCall};
    for (u32 i = 0; i < 3; ++i) {
        at(stubs + 16 * i) = 0x3D800000 | calls[i] >> 16;         // lis r12
        at(stubs + 16 * i + 4) = 0x618C0000 | (calls[i] & 0xFFFF);  // ori r12
        at(stubs + 16 * i + 8) = 0x7D8903A6;                       // mtctr r12
        at(stubs + 16 * i + 12) = 0x4E800420;                      // bctr
    }
    DC_FLUSH((void*)stubs, SND_STUBS);
    IC_INVALIDATE((void*)stubs, SND_STUBS);
    for (u32 i = 0; i < 5; ++i) {
        const u32 stub = stubs + 16 * (i < 3 ? 0 : i - 2);
        put(SITES[i].at, 0x48000000 | ((stub - SITES[i].at) & 0x03FFFFFC) | (i < 4 ? 1 : 0));
    }
    on = true;
    return true;
}

// The frame that ran last is over: what only its earlier run started fades out. (Not the music: the game's
// own record of it is not rolled back either.)
static void endFrame()
{
    again_ = df.guessing = false;
    for (u32 i = 0; i < earlier.n; ++i) {
        const Started s = earlier.s[i];
        if (s.music || !plays(s))
            continue;
        cutHandles(s.sound);
        ((StopFn)at(at(s.sound) + 0x18))(s.sound, FADE);
        ++sndCounts.faded;
    }
    earlier.n = 0;
    now = 0;
}

void sndEndFrame()
{
    if (on)
        endFrame();
}

void sndStop()
{
    if (!on)
        return;
    endFrame();
    if (df.n)
        flushDefers(0x7FFFFFFF);
    for (u32 i = 0; i < 5; ++i)
        put(SITES[i].at, SITES[i].was);
    on = false;
}

void sndFrame(int frame, bool again, int sure)
{
    if (!on)
        return;
    endFrame();
    if (again && df.n)
        dropDefers(0, frame);
    if (df.n)
        flushDefers(sure);
    now = &frames[frame & 7];
    // Its pause is not in what a rollback restores: back before the frame that paused, the sounds go on again.
    const u32 system = at(SND_SYSTEM);
    const bool paused = system && *(u8*)(system + 0x720);
    if (again && frame <= newest && now->frame == frame && paused != now->paused) {
        (paused ? SND_RESUME : SND_PAUSE)(system, 1);
        ++sndCounts.pauses;
    } else {
        now->paused = paused;
    }
    newest = frame;
    if (again && now->frame == frame)
        earlier = *now;
    now->frame = frame;
    now->n = 0;
    again_ = again;
    df.guessing = frame >= sure;
}
