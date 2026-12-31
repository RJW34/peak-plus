// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// preload.cpp: Zelda's and Sheik's files, read ahead of a change in a match with rollback.
//
// A change reads the other one's motion file (3 to 4 MB) and costume, and 5 frames later a portrait. Offline the
// match goes on meanwhile; online both sides wait for it, half a second from a Wii's card. So the other one's
// files are read a piece a frame into memory a 1v1 has to spare, by a thread below all of the game's, and the game
// gets them from there. Finding a file takes the card library 30 to 50 ms, twice for each: a file that is there
// whole is opened, measured and read without the card.
//
// The game's reads all go through four functions of that library (gfFileIO::readSDFile, 0x8001CBF4), on the file
// thread: these are ours in a match. The library has a lock of its own, and nothing of it is in the state that goes
// back. The thread's block and stack are in `room`, which is not either.
#include <string.h>
#include "preload.h"

extern "C" int sprintf(char* out, const char* fmt, ...);
void snapOpen();  // snapshot.h
bool snapCopy(void* dst, const void* src, unsigned len);
bool nothingGuessed();  // session.cpp

namespace {
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef u32 (*ReadFn)(void* dst, u32 size, u32 count, void* f);
typedef void* (*OpenFn)(const char* path, const char* mode);
typedef int (*StatFn)(const char* path, u32* st);  // its first word: the file's size
typedef int (*SeekFn)(void* f, int to, int whence);
typedef int (*CloseFn)(void* f);
typedef void (*CacheFn)(void* a, u32 n);
typedef int (*CreateThreadFn)(void* thread, void* (*fn)(void*), void* arg, void* stackTop, u32 stack, int priority, u16 attr);
typedef int (*ThreadFn)(void* thread);
typedef int (*JoinFn)(void* thread, void** value);
// FAFread, FAFopen, FAFstat, FAFseek and FAFclose without their entries, which are ours
const ReadFn FAF_READ = (ReadFn)0x803EB6E0;
const OpenFn FAF_OPEN = (OpenFn)0x803EB644;
const StatFn FAF_STAT = (StatFn)0x803EB7C4;
const SeekFn FAF_SEEK = (SeekFn)0x803EB708;
const CloseFn FAF_CLOSE = (CloseFn)0x803EB620;
const CacheFn DC_FLUSH = (CacheFn)0x801D76E8;       // DCFlushRange
const CacheFn IC_INVALIDATE = (CacheFn)0x801D77CC;  // ICInvalidateRange
const CreateThreadFn CREATE_THREAD = (CreateThreadFn)0x801E0CFC;
const ThreadFn RESUME_THREAD = (ThreadFn)0x801E1364, SUSPEND_THREAD = (ThreadFn)0x801E15FC;
const JoinFn JOIN_THREAD = (JoinFn)0x801E1224;
int (*const ATOI)(const char*) = (int (*)(const char*))0x803FC704;
void (*const SLEEP_TICKS)(long long) = (void (*)(long long))0x801E1A80;  // OSSleepTicks

const u32 PIECE = 0x10000, THREAD = 0x320, STACK = 0x2000, FILES = 5;
enum { ZELDA = 0x0E, SHEIK = 0x0F };
const char* const NAMES[2] = {"FitZelda", "FitSheik"};

struct File {
    char name[24];  // "": nothing
    u8* at;
    volatile u32 have;
    volatile bool whole;
} files[FILES];  // the portrait, the motions, the costume
u8 *mem, *thread;
int cur[2], changed;  // each player's form (0 Zelda, 1 Sheik, -1 neither); player whose costume just came (-1 none)
char tail[2][16], face[2][2][24];  // their costumes ("00.pac") and portraits [player][form]
volatile bool on, planned, quit, busy;
volatile u32 held;  // our open files and in-progress copies from `mem`
volatile u32 calm;  // loop tops since a change
void* card;     // the file the game has open on the card, if it is one of theirs
char asked[24];  // its name

struct Note {
    char name[24];
    u32 size, kept, us, wrong;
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

inline u32 irqOff()
{
    u32 msr;
    asm volatile("mfmsr %0" : "=r"(msr));
    asm volatile("mtmsr %0" ::"r"(msr & ~0x8000u) : "memory");
    return msr;
}
inline void irqRestore(u32 msr) { asm volatile("mtmsr %0" ::"r"(msr) : "memory"); }

// Is there something to read, and nobody reading what we have? (After a change the match first reads a portrait.)
bool work() { return !held && (planned ? busy : calm > 10); }

void* readAhead(void*)
{
    void* f = 0;
    char path[80];
    u32 i = FILES;
    for (;;) {
        const u32 msr = irqOff();  // no interrupt between the look at `quit` and the sleep: preStop wakes us only once
        if (!quit && !work())
            SUSPEND_THREAD(thread);
        irqRestore(msr);
        if (quit)
            break;
        if (!work())
            continue;
        if (!planned) {
            planned = busy = true;
            if (f)
                FAF_CLOSE(f);
            f = 0;
            i = 0;
            for (u32 k = 0; k < FILES; ++k) {
                files[k].name[0] = 0;
                files[k].whole = false;
            }
        }
        File& o = files[i];
        if (!f) {
            const int p = i == 2 ? (cur[0] >= 0 ? 0 : 1) : (i == 1 || i == 4), w = cur[p] >= 0 ? !cur[p] : -1;
            o.have = 0;
            o.at = i ? files[i - 1].at + ((files[i - 1].have + 31) & ~31u) : mem;
            if (w < 0 || (p == 1 && cur[0] == cur[1] && !strcmp(tail[0], tail[1])) || (i == 2 && cur[0] >= 0 && cur[1] >= 0 && cur[0] != cur[1])) {
                busy = ++i != FILES;
                continue;
            }
            if (i >= 2)
                sprintf(path, "A:/Project+/pf/fighter/%s/%s%s", w ? "sheik" : "zelda", NAMES[w], i == 2 ? "MotionEtc.pac" : tail[p]);
            else
                sprintf(path, "A:/Project+/pf/info/portrite/%s", face[p][w]);
            f = FAF_OPEN(path, "r");
            if (f)
                strncpy(o.name, strrchr(path, '/') + 1, sizeof(o.name) - 1);
        }
        const u32 room = (u32)(thread - (o.at + o.have)), n = f && room >= PIECE ? FAF_READ(o.at + o.have, 1, PIECE, f) : 0;
        if (n - 1 < PIECE)
            o.have += n;
        if (n != PIECE) {  // its end (or no more room: the rest comes from the card)
            u32 st[8];
            if (f) {
                FAF_CLOSE(f);
                o.whole = o.have && FAF_STAT(path, st) == 0 && st[0] == o.have;
            }
            f = 0;
            busy = ++i != FILES;
        }
    }
    if (f)
        FAF_CLOSE(f);
    return 0;
}

const char* nameOf(const char* path)
{
    const char* slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}
File* wholeOne(const char* path)
{
    for (u32 k = 0; k < FILES; ++k)
        if (files[k].whole && strcmp(files[k].name, nameOf(path)) == 0)
            return &files[k];
    return 0;
}
bool isOurs(void* f) { return f >= (void*)files && f < (void*)(files + FILES); }

// ---- the library's four, on the file thread, which is above ours

void* preOpen(const char* path, const char* mode)
{
    const char* name = nameOf(path);
    const bool portrait = memcmp(name, "InfFace", 7) == 0;
    const int theirs = portrait ? changed : -1;
    changed = portrait ? -1 : changed;
    const u32 msr = irqOff();
    File* o = on ? wholeOne(path) : 0;
    if (o)
        ++held;
    // Both players may be one of the two: then the game has the form's files already and only asks for its portrait
    // (50 numbers from 651 for Zelda, from 701 for Sheik).
    const int number = portrait ? ATOI(name + 7) : 0, who = number > 650 && number <= 750 ? number > 700 : -1;
    if (on && who >= 0 && theirs < 0) {
        const int p = cur[0] == !who && (cur[1] != !who || strcmp(face[0][who], name) == 0) ? 0 : cur[1] == !who ? 1 : -1;
        if (p >= 0) { cur[p] = who; planned = false; }
    }
    irqRestore(msr);
    if (o)
        return o;
    void* f = FAF_OPEN(path, mode);
    if (on && f && (portrait || memcmp(name, NAMES[0], 8) == 0 || memcmp(name, NAMES[1], 8) == 0)) {
        card = f;
        strncpy(asked, name, sizeof(asked) - 1);
        if (theirs >= 0)
            strncpy(face[theirs][cur[theirs]], name, sizeof(face[0][0]) - 1);
    }
    return f;
}

int preStat(const char* path, u32* st)
{
    if (const File* o = wholeOne(path)) {
        st[0] = o->have;
        return 0;
    }
    return FAF_STAT(path, st) ? -1 : 0;
}

int preClose(void* f)
{
    if (isOurs(f)) {
        --held;
        return 0;
    }
    if (f == card)
        card = 0;
    return FAF_CLOSE(f) ? -1 : 0;
}

// The costume comes last: from here on the other one is next.
void came(const char* name)
{
    for (int k = 0; k < 2; ++k)
        if (memcmp(name, NAMES[k], 8) == 0 && ((name[8] >= '0' && name[8] <= '9') || name[8] == 'A')) {  // (P+'s AltR and AltZ)
            const int p = cur[0] == !k && (cur[1] != !k || strcmp(tail[0], name + 8) == 0) ? 0 : cur[1] >= 0 ? 1 : 0;
            cur[p] = k;
            strncpy(tail[p], name + 8, sizeof(tail[0]) - 1);
            planned = false;
            changed = p;
        }
}

// A piece counts once it is read whole.
u32 preRead(u8* dst, u32 one, u32 count, void* f)
{
    const bool ours = isOurs(f);
    if (!ours && (!f || f != card))
        return FAF_READ(dst, one, count, f);
    const u32 t = tick(), size = one * count;
    const char* name = ours ? ((File*)f)->name : asked;
    u32 kept = 0, wrong = 0;
    const u32 msr = irqOff();
    const bool useMem = ours || on;
    if (useMem)
        ++held;
    irqRestore(msr);
    if (useMem) {
        snapOpen();
        for (u32 k = 0; k < FILES; ++k) {
            const File& o = files[k];
            if (strcmp(o.name, name) != 0 || o.have > size)
                continue;
            kept = ours ? o.have : o.have & ~31u;
            // 4 KB at a time, fetched 256 bytes ahead; its lines go out together, and what was read leaves the cache
            const u32 lines = kept & ~31u;
            for (u32 at = snapCopy(dst, o.at, lines) ? lines : 0; at < lines; at += 0x1000) {
                const u32 end = lines - at < 0x1000 ? lines : at + 0x1000;
                for (u32 a = at; a < end; a += 32) {
                    const u32* from = (const u32*)(o.at + a);
                    u32* to = (u32*)(dst + a);
                    asm volatile("dcbt 0,%0; dcbz 0,%1" ::"r"(from + 64), "r"(to) : "memory");
                    for (u32 w = 0; w < 8; ++w)
                        to[w] = from[w];
                }
                for (u32 a = at; a < end; a += 32)
                    asm volatile("dcbf 0,%0; dcbf 0,%1" ::"r"(dst + a), "r"(o.at + a) : "memory");
            }
            asm volatile("sync" ::: "memory");
            memcpy(dst + lines, o.at + lines, kept - lines);
#ifdef PPS3_TESTLINK
            for (u32 a = 0; a < lines; a += 516)  // (all of them would take as long as the copy did before)
                wrong += *(u32*)(dst + a) != *(const u32*)(o.at + a);
#endif
        }
        --held;
    }
    u32 n = kept;
    if (!ours && kept < size && (!kept || FAF_SEEK(f, kept, 0) == 0))
        n += FAF_READ(dst + kept, 1, size - kept, f);
    Note& o = notes[noted % 4];
    strncpy(o.name, name, sizeof(o.name) - 1);
    o.size = size;
    o.kept = kept;
    o.wrong = wrong;
    o.us = (tick() - t) / 243 * 4;
    ++noted;
    came(name);
    return n;
}

// gfArchive::update's copy of a file the other player's fighter has in memory already (its name is 0x28 into the
// archive). Written for the first time page by page it takes 100 ms.
const u32 CLONE_AT = 0x80015944, CLONE_WAS = 0x4BFEE9F5;  // bl memcpy
void preClone(u8* dst, const u8* src, u32 size, const char* archive)
{
#ifdef PPS3_TESTLINK
    const u32 t = tick();
#endif
    u32 fast = 0;
    if (size >= 0x10000 && nothingGuessed()) {
        snapOpen();
        fast = snapCopy(dst, src, size) ? size & ~31u : 0;
    }
    memcpy(dst + fast, src + fast, size - fast);
    const char* name = nameOf(archive + 0x28);
#ifdef PPS3_TESTLINK
    Note& o = notes[noted % 4];
    strncpy(o.name, name, sizeof(o.name) - 1);
    o.size = size;
    o.kept = fast;
    o.wrong = memcmp(dst, src, size) != 0;
    o.us = (tick() - t) / 243 * 4;
    ++noted;
#endif
    came(name);
}

const struct {
    u32 at, was;
    void* to;
} HOOKS[4] = {{0x803EBEB8, 0x9421FFF0, (void*)preOpen},
              {0x803EBF6C, 0x9421FFF0, (void*)preStat},
              {0x803EBEE4, 0x4BFFF7FC, (void*)preRead},
              {0x803EBE8C, 0x9421FFF0, (void*)preClose}};
}  // namespace

bool preWanted() { return form(record(0)) >= 0 || form(record(1)) >= 0; }

void preStart(unsigned stubs, void* room)
{
    if (on || !room)
        return;
    for (u32 k = 0; k < 4; ++k)
        if (*(volatile u32*)HOOKS[k].at != HOOKS[k].was)
            return;
    if (*(volatile u32*)CLONE_AT != CLONE_WAS)
        return;
    for (u32 p = 0; p < 2; ++p)
        if ((cur[p] = form(record(p))) >= 0) {
            sprintf(tail[p], "%02d.pac", record(p)[5]);
            for (u32 k = 0; k < 2; ++k)
                sprintf(face[p][k], "InfFace%04d.brres", (k ? 701 : 651) + record(p)[5]);
        }
    if (cur[0] < 0 && cur[1] < 0)
        return;
    memset(files, 0, sizeof(files));
    mem = (u8*)room;
    thread = mem + PRE_ROOM - THREAD - STACK;
    planned = quit = false;
    changed = -1;
    held = 0;
    busy = true;
    card = 0;
    calm = 60;
    noted = told = 0;
    if (!CREATE_THREAD(thread, readAhead, 0, mem + PRE_ROOM, STACK, 24, 0))
        return;
    on = true;
    for (u32 k = 0; k < 4; ++k) {
        const u32 stub = stubs + 16 * k, to = (u32)HOOKS[k].to;
        put(stub, 0x3D800000 | to >> 16);           // lis r12
        put(stub + 4, 0x618C0000 | (to & 0xFFFF));  // ori r12
        put(stub + 8, 0x7D8903A6);                  // mtctr r12
        put(stub + 12, 0x4E800420);                 // bctr
        put(HOOKS[k].at, 0x48000000 | ((stub - HOOKS[k].at) & 0x03FFFFFC));
    }
    const u32 stub = stubs + 64;
    put(stub, 0x3D800000 | (u32)preClone >> 16);
    put(stub + 4, 0x618C0000 | ((u32)preClone & 0xFFFF));
    put(stub + 8, 0x7D8903A6);
    put(stub + 12, 0x7F26CB78);  // mr r6, r25: the archive
    put(stub + 16, 0x4E800420);
    put(CLONE_AT, 0x48000001 | ((stub - CLONE_AT) & 0x03FFFFFC));
    RESUME_THREAD(thread);
}

void preStep()
{
    calm = planned ? 0 : calm + 1;
    if (on && work())
        RESUME_THREAD(thread);
}

bool preBusy() { return on && work(); }

void preStop()
{
    if (!on)
        return;
    const u32 msr = irqOff();
    on = false;
    for (u32 k = 0; k < FILES; ++k)
        files[k].whole = false;
    irqRestore(msr);
    for (u32 k = 0; k < 4; ++k) {
        for (u32 ms = 0; k == 2 && held && ms < 1000; ++ms)  // (no file of ours is opened any more: one still open or copying finishes first)
            SLEEP_TICKS(60750);
        put(HOOKS[k].at, HOOKS[k].was);
    }
    put(CLONE_AT, CLONE_WAS);
    quit = true;
    RESUME_THREAD(thread);
    JOIN_THREAD(thread, 0);
}

void preNote(char* text, unsigned cap)
{
    text[0] = 0;
    for (; told != noted; ++told)
        if (noted - told <= 4 && strlen(text) + 80 < cap)
            sprintf(text + strlen(text), " %s %u bytes (%u ready, %u wrong) %u us;", notes[told % 4].name, notes[told % 4].size,
                    notes[told % 4].kept, notes[told % 4].wrong, notes[told % 4].us);
}
