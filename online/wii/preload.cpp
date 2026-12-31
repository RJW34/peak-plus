// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// preload.cpp: Zelda's and Sheik's files, read ahead of a change in a match with rollback.
//
// A change reads the other one's motion file (3 to 4 MB) and costume. Offline the match goes on meanwhile; online
// both sides wait for it, half a second from a Wii's card. So the other one's two files are read a piece a frame
// into memory a 1v1 has to spare, by a thread below all of the game's, and the game's read gets them from there.
//
// gfFileIO::readSDFile (0x8001CBF4) opens a file, gives it memory and reads it whole with one FAFread, on the file
// thread, the path in r31: that call is ours. The card library has a lock of its own, and nothing of it is in the
// state that goes back. The thread's block and stack are in `room`, which is not either.
#include <string.h>
#include "preload.h"

extern "C" int sprintf(char* out, const char* fmt, ...);
extern "C" unsigned preRead(unsigned char* dst, unsigned one, unsigned size, void* f, const char* path);
extern "C" void preReadCall();

void snapOpen();  // snapshot.h

namespace {
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef u32 (*ReadFn)(void* dst, u32 size, u32 count, void* f);
typedef void* (*OpenFn)(const char* path, const char* mode);
typedef int (*SeekFn)(void* f, int to, int whence);
typedef int (*CloseFn)(void* f);
typedef void (*CacheFn)(void* a, u32 n);
typedef int (*CreateThreadFn)(void* thread, void* (*fn)(void*), void* arg, void* stackTop, u32 stack, int priority, u16 attr);
typedef int (*ThreadFn)(void* thread);
typedef int (*JoinFn)(void* thread, void** value);
const ReadFn FAF_READ = (ReadFn)0x803EBEE4;
const OpenFn FAF_OPEN = (OpenFn)0x803EBEB8;
const SeekFn FAF_SEEK = (SeekFn)0x803EBEE8;
const CloseFn FAF_CLOSE = (CloseFn)0x803EBE8C;
const CacheFn DC_FLUSH = (CacheFn)0x801D76E8;       // DCFlushRange
const CacheFn IC_INVALIDATE = (CacheFn)0x801D77CC;  // ICInvalidateRange
const CreateThreadFn CREATE_THREAD = (CreateThreadFn)0x801E0CFC;
const ThreadFn RESUME_THREAD = (ThreadFn)0x801E1364, SUSPEND_THREAD = (ThreadFn)0x801E15FC;
const JoinFn JOIN_THREAD = (JoinFn)0x801E1224;

const u32 READ_AT = 0x8001CD50, READ_WAS = 0x483CF195;  // bl FAFread
const u32 PIECE = 0x8000, THREAD = 0x320, STACK = 0x2000;
enum { ZELDA = 0x0E, SHEIK = 0x0F };
const char* const NAMES[2] = {"FitZelda", "FitSheik"};

struct File {
    char name[24];  // "": nothing
    u8* at;
    volatile u32 have;
    volatile bool whole;
} files[2];
u8 *mem, *thread;
int next;        // the one to have ready: 0 Zelda, 1 Sheik
char tail[16];   // its costume, "00.pac"
volatile bool planned, quit;
bool on;
u32 calm;  // loop tops since a change

struct Note {
    char name[24];
    u32 size, kept, us;
} notes[4];
volatile u32 noted, told;

inline u32 tick()
{
    u32 t;
    asm volatile("mftb %0" : "=r"(t));
    return t;
}
void put(u32 at, u32 word)
{
    *(volatile u32*)at = word;
    DC_FLUSH((void*)at, 4);
    IC_INVALIDATE((void*)at, 4);
}

// The match's record of player p (0x98 into the match's setup): its character first, its colour at +5.
const u8* record(u32 p)
{
    const u32 gg = *(volatile u32*)0x805A00E0, mm = gg ? *(volatile u32*)(gg + 8) : 0;
    return mm ? (const u8*)(mm + 0x98 + p * 0x5C) : 0;
}
int form(const u8* r) { return r && r[0] == ZELDA ? 0 : r && r[0] == SHEIK ? 1 : -1; }

void* readAhead(void*)
{
    void* f = 0;
    u32 i = 2;
    while (!quit) {
        SUSPEND_THREAD(thread);
        if (quit)
            break;
        if (!planned) {
            planned = true;
            if (f)
                FAF_CLOSE(f);
            f = 0;
            i = 0;
            for (u32 k = 0; k < 2; ++k)
                files[k].name[0] = 0;
        }
        if (i == 2)
            continue;
        File& o = files[i];
        if (!f) {
            char path[80];
            o.have = 0;
            o.whole = false;
            o.at = i && files[0].name[0] ? files[0].at + ((files[0].have + 31) & ~31u) : mem;
            sprintf(path, "A:/Project+/pf/fighter/%s/%s%s", next ? "sheik" : "zelda", NAMES[next], i ? tail : "MotionEtc.pac");
            f = FAF_OPEN(path, "r");
            if (!f) {
                ++i;
                continue;
            }
            strncpy(o.name, strrchr(path, '/') + 1, sizeof(o.name) - 1);
        }
        const u32 room = (u32)(thread - (o.at + o.have)), n = room < PIECE ? 0 : FAF_READ(o.at + o.have, 1, PIECE, f);
        if (n - 1 < PIECE)
            o.have += n;
        if (n != PIECE) {  // its end (or no more room: the rest comes from the card)
            o.whole = room >= PIECE;
            FAF_CLOSE(f);
            f = 0;
            ++i;
        }
    }
    if (f)
        FAF_CLOSE(f);
    return 0;
}
}  // namespace

// On the file thread, which is above ours: a piece counts once it is read whole.
extern "C" unsigned preRead(unsigned char* dst, unsigned one, unsigned size, void* f, const char* path)
{
    const u32 t = tick();
    const char* slash = strrchr(path, '/');
    const char* name = slash ? slash + 1 : path;
    u32 kept = 0;
    snapOpen();
    for (u32 k = 0; k < 2; ++k) {
        const File& o = files[k];
        if (!o.name[0] || strcmp(o.name, name) != 0 || o.have > size || (o.whole && o.have != size))
            continue;
        kept = o.have & ~31u;
        for (u32 a = 0; a < kept; a += 32) {
            const u32 *from = (const u32*)(o.at + a);
            u32* to = (u32*)(dst + a);
            asm volatile("dcbt 0,%0; dcbz 0,%1" ::"r"(from + 16), "r"(to) : "memory");
            for (u32 w = 0; w < 8; ++w)
                to[w] = from[w];
            asm volatile("dcbf 0,%0" ::"r"(to) : "memory");
        }
        asm volatile("sync" ::: "memory");
    }
    u32 n = kept;
    if (kept < size && (!kept || FAF_SEEK(f, kept, 0) == 0))
        n += FAF_READ(dst + kept, one, size - kept, f);
    // the costume comes last: from here on the other one is next
    for (int k = 0; k < 2; ++k)
        if (memcmp(name, NAMES[k], 8) == 0 && ((name[8] >= '0' && name[8] <= '9') || name[8] == 'A')) {  // (P+'s AltR and AltZ)
            next = !k;
            strncpy(tail, name + 8, sizeof(tail) - 1);
            planned = false;
        }
    Note& o = notes[noted % 4];
    strncpy(o.name, name, sizeof(o.name) - 1);
    o.size = size;
    o.kept = kept;
    o.us = (tick() - t) / 243 * 4;
    ++noted;
    return n;
}

extern "C" __attribute__((naked)) void preReadCall()
{
    asm volatile("mr 7, 31\n\tb preRead\n\t");
}

bool preWanted() { return form(record(0)) >= 0 || form(record(1)) >= 0; }

void preStart(unsigned stub, void* room)
{
    if (on || !room || *(volatile u32*)READ_AT != READ_WAS)
        return;
    const u8* r = record(form(record(0)) >= 0 ? 0 : 1);
    if (form(r) < 0)
        return;
    next = !form(r);
    sprintf(tail, "%02d.pac", r[5]);
    memset(files, 0, sizeof(files));
    mem = (u8*)room;
    thread = mem + PRE_ROOM - THREAD - STACK;
    planned = quit = false;
    calm = 60;
    noted = told = 0;
    const u32 to = (u32)preReadCall;
    put(stub, 0x3D800000 | to >> 16);          // lis r12
    put(stub + 4, 0x618C0000 | (to & 0xFFFF));  // ori r12
    put(stub + 8, 0x7D8903A6);                 // mtctr r12
    put(stub + 12, 0x4E800420);                // bctr
    put(READ_AT, 0x48000001 | ((stub - READ_AT) & 0x03FFFFFC));
    CREATE_THREAD(thread, readAhead, 0, mem + PRE_ROOM, STACK, 24, 0);
    RESUME_THREAD(thread);
    on = true;
}

void preStep()
{
    calm = planned ? 0 : calm + 1;
    if (on && (planned || calm > 60))  // (a second after a change: the match reads a portrait right after it)
        RESUME_THREAD(thread);
}

void preStop()
{
    if (!on)
        return;
    on = false;
    put(READ_AT, READ_WAS);
    quit = true;
    RESUME_THREAD(thread);
    JOIN_THREAD(thread, 0);
}

void preNote(char* text, unsigned cap)
{
    text[0] = 0;
    for (; told != noted; ++told)
        if (noted - told <= 4 && strlen(text) + 80 < cap)
            sprintf(text + strlen(text), " %s %u bytes (%u ready) %u us;", notes[told % 4].name, notes[told % 4].size,
                    notes[told % 4].kept, notes[told % 4].us);
}
