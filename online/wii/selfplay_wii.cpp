// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// PPWPLAY.rel, for tests only and in no release: a Wii that plays online by itself. A test puts it on the card as
// /Project+/pf/ppwnet/PPWCHAT.rel, with "chat": true in ppw_net.json: the main module then links it in the chat
// module's place (chat_load.cpp) and calls it every loop top, and is itself the build under test, unchanged.
//
// It presses port 1's buttons on the menus, by the script in /Project+/selfplay.txt; in a match the
// input is PPS1's ("testInput": true). After so many games, or so many minutes, or when the game has stood still for
// too long, it leaves for the Homebrew Channel, where the PC reaches the Wii again (tools/wii_lab.py).
//
// selfplay.txt, one a line: "games N", "minutes N", "still N" (seconds without a loop top), and the presses:
// "press SCENE AT LENGTH BUTTONS X Y": SCENE 0 the main menu, 1 the character select before the first game, 2 the same
// after a game, 3 the stage select; AT and LENGTH in frames since the scene began, BUTTONS in hex (PAD_BUTTON_*), X
// and Y the stick; "every SCENE N": the scene's presses again every N frames.

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef signed char s8;

extern "C" {
#include "../chat/chat_api.h"
int sprintf(char* out, const char* fmt, ...);
u32 OSGetTick(void);
void DCFlushRange(void* p, u32 n);
void ICInvalidateRange(void* p, u32 n);
void* memset(void* p, int c, unsigned long n);
int strcmp(const char* a, const char* b);
void* FAFopen(const char* path, const char* mode);
int FAFread(void* buf, u32 size, u32 count, void* handle);
int FAFclose(void* handle);
int IOS_Open(const char* path, u32 mode);
int IOS_Ioctlv(int fd, u32 cmd, u32 in, u32 out, void* vec);
int IOS_Close(int fd);
extern char MOD_PATCH_DIR[0x18];  // "/Project+/"
}

namespace {

typedef void* (*AllocFn)(int heap, u32 size);
typedef void* (*NewFn)(u32 size);
typedef int (*DisableFn)();
typedef void (*RestoreFn)(int level);
typedef int (*CreateThreadFn)(void* thread, void* (*fn)(void*), void* arg, void* stackTop, u32 stack, int priority, u16 attr);
typedef int (*ResumeThreadFn)(void* thread);
typedef void (*SleepFn)(long long ticks);
typedef int (*IoctlvRebootFn)(int fd, u32 cmd, u32 in, u32 out, void* vec);
const AllocFn HEAP_ALLOC = (AllocFn)0x800249E4;                       // gfHeapManager::alloc(HeapType, u32)
const NewFn OPERATOR_NEW = (NewFn)0x8000C8AC;                         // operator new(u32): the default heap
const DisableFn OS_DISABLE = (DisableFn)0x801DCF10;                   // OSDisableInterrupts
const RestoreFn OS_RESTORE = (RestoreFn)0x801DCF38;                   // OSRestoreInterrupts
const CreateThreadFn CREATE_THREAD = (CreateThreadFn)0x801E0CFC;      // OSCreateThread
const ResumeThreadFn RESUME_THREAD = (ResumeThreadFn)0x801E1364;      // OSResumeThread
const SleepFn SLEEP = (SleepFn)0x801E1A80;                            // OSSleepTicks
const IoctlvRebootFn IOCTLV_REBOOT = (IoctlvRebootFn)0x8021316C;      // IOS_IoctlvReboot
const int HEAP_THREAD = 0x3A;                                         // MEM1
const u32 TICKS_PER_S = 60750000;
// gfPadSystem::updateSystem's end (chat_wii.cpp's second hook)
const u32 PADS_AT = 0x8002A4D8, PADS_WORD = 0x38000000, PADS_NEXT = 0x39610020;

const PpwChatHost* host;
void say(const char* line) { host->log(line); }

#define HOOK_OF "selfplay"
#include "inline_hook.h"

enum { MENU, CSS, CSS_AGAIN, SSS, SCENES };
struct Press {
    u32 scene, at, len, buttons;
    int x, y;
};
Press presses[48];
u32 count, every[SCENES], games, minutes, still = 90;

int scene = -1;
bool inMatch, hooked;
volatile bool leaving;
u32 t, played, before, endedAt;
volatile u32 tops;  // loop tops so far

bool isPtr(u32 p) { return (p >= 0x80000000 && p < 0x81800000) || (p >= 0x90000000 && p < 0x94000000); }

int sceneNow()
{
    const u32 mgr = *(volatile u32*)0x805A0060, o = isPtr(mgr) ? *(volatile u32*)(mgr + 4) : 0;
    const char* name = isPtr(o) ? *(const char* const*)o : 0;
    if (!isPtr((u32)name))
        return -1;
    return !strcmp(name, "muMenuMain") ? MENU
         : !strcmp(name, "scSelctCharacter") ? (played ? CSS_AGAIN : CSS)
         : !strcmp(name, "scSelStage") ? SSS : -1;
}

// ---- leaving

const u32 VIEW = 0xD8;  // a ticket view
const char esPath[32] __attribute__((aligned(32))) = "/dev/es";
u8 views[16 * VIEW + 32] __attribute__((aligned(32)));
u32 title[8] __attribute__((aligned(32))), n[8] __attribute__((aligned(32)));
struct Vec {
    void* p;
    u32 len;
};
Vec vec[4] __attribute__((aligned(32)));

// Starts the Homebrew Channel, whichever is installed, as its own programs' exit does. Returns only if it could not.
int leave()
{
    static const u32 LOW[] = {0x4C554C5A, 0x4F484243, 0xAF1BF516, 0x4A4F4449, 0x48415858};
    const int fd = IOS_Open(esPath, 0);
    int r = fd;
    for (u32 i = 0; fd >= 0 && i < sizeof(LOW) / 4; ++i) {
        title[0] = 0x00010001;
        title[1] = LOW[i];
        n[0] = 0;
        vec[0].p = title;
        vec[0].len = 8;
        vec[1].p = n;
        vec[1].len = 4;
        r = IOS_Ioctlv(fd, 0x12, 1, 1, vec);  // how many ticket views
        if (r < 0 || !n[0] || n[0] > 16)
            continue;
        vec[2].p = views;
        vec[2].len = n[0] * VIEW;
        r = IOS_Ioctlv(fd, 0x13, 2, 1, vec);  // the views
        if (r < 0)
            continue;
        vec[1].p = views;
        vec[1].len = VIEW;
        r = IOCTLV_REBOOT(fd, 0x08, 2, 0, vec);  // launch
    }
    if (fd >= 0)
        IOS_Close(fd);
    return r;
}

u8 thread[0x320] __attribute__((aligned(32))), stack[0x1000] __attribute__((aligned(32)));

// Above the game's own threads: runs even while the main one is stuck in a loop.
void* watch(void*)
{
    for (u32 seen = 0, same = 0;;) {
        SLEEP(2ll * TICKS_PER_S);
        same = tops == seen ? same + 2 : 0;
        seen = tops;
        if (same >= still && !leaving) {
            leaving = true;
            leave();
        }
    }
    return 0;
}

// ---- the presses

void put(u32 pad, u32 b, int x, int y)
{
    if (!isPtr(pad))
        return;
    volatile u32* w = (volatile u32*)pad;
    w[0] = w[1] = w[2] = b;
    w[3] = w[5] = b & ~before;
    w[4] = before & ~b;
    memset((void*)(pad + 0x18), 0, 0x40 - 0x18);  // no Wii Remote, a GameCube controller without an error
    *(volatile s8*)(pad + 0x30) = (s8)x;
    *(volatile s8*)(pad + 0x31) = (s8)y;
}

}  // namespace

extern "C" void ppwplay_pads()
{
    const u32 ps = *(volatile u32*)0x805A0040;
    if (!isPtr(ps) || leaving)
        return;
    const int now = inMatch ? -1 : sceneNow();
    if (now != scene) {
        scene = now;
        t = 0;
    }
    if (now < 0 || (games && played >= games)) {  // (in a match these hold both players' input, from the session)
        before = 0;
        return;
    }
    u32 b = 0;
    int x = 0, y = 0;
    const u32 at = every[now] ? t % every[now] : t;
    for (u32 i = 0; i < count; ++i)
        if (presses[i].scene == (u32)now && at >= presses[i].at && at < presses[i].at + presses[i].len) {
            b |= presses[i].buttons;
            x = presses[i].x;
            y = presses[i].y;
        }
    ++t;
    for (u32 a = 0x244; a < 0x844; a += 0x200)
        put(ps + a, b, x, y);
    for (u32 a = 0x844; a < 0x944; a += 0x40)
        put(ps + a, b, x, y);
    before = b;
}

namespace {

int number(const char*& s, int base)
{
    while (*s == ' ')
        ++s;
    const bool neg = *s == '-';
    s += neg;
    int v = 0;
    for (;; ++s) {
        const int d = *s >= '0' && *s <= '9' ? *s - '0' : base == 16 && *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : -1;
        if (d < 0)
            break;
        v = v * base + d;
    }
    return neg ? -v : v;
}

bool word(const char*& s, const char* w)
{
    const char* p = s;
    while (*w && *p == *w)
        ++p, ++w;
    if (*w || *p != ' ')
        return false;
    s = p;
    return true;
}

int init(const char*, uint32_t, const char*, const void*, uint32_t)
{
    static char text[2048];
    char path[64], line[160];
    sprintf(path, "%sselfplay.txt", MOD_PATCH_DIR);
    void* f = FAFopen(path, "r");
    const int len = f ? FAFread(text, 1, sizeof(text) - 1, f) : -1;
    if (f)
        FAFclose(f);
    for (const char* s = text; len > 0 && *s;) {
        if (word(s, "games"))
            games = number(s, 10);
        else if (word(s, "minutes"))
            minutes = number(s, 10);
        else if (word(s, "still"))
            still = number(s, 10);
        else if (word(s, "every")) {
            const u32 c = number(s, 10);
            if (c < SCENES)
                every[c] = number(s, 10);
        } else if (word(s, "press") && count < sizeof(presses) / sizeof(presses[0])) {
            Press& p = presses[count++];
            p.scene = number(s, 10);
            p.at = number(s, 10);
            p.len = number(s, 10);
            p.buttons = number(s, 16);
            p.x = number(s, 10);
            p.y = number(s, 10);
        }
        while (*s && *s != '\n')
            ++s;
        s += *s == '\n';
    }
    sprintf(line, "selfplay: %d bytes of %s: %u presses, %u games, %u minutes at most, %u s without a frame at most", len,
            path, count, games, minutes, still);
    say(line);
    return 0;
}

const char* keyHex() { return ""; }
int onMessage(const char*, uint32_t) { return 0; }
void nothing() {}

u32 seconds;  // since init, from the tick (which wraps after 70 s)
u32 tickWas;

void frame(int, int in_match, int)
{
    char line[160];
    static u32 frames, part;
    const u32 now = OSGetTick();
    if (tickWas)
        part += now - tickWas;
    tickWas = now;
    while (part >= TICKS_PER_S) {
        part -= TICKS_PER_S;
        ++seconds;
    }
    ++tops;
    if (!hooked && !in_match && ++frames >= 120) {
        hooked = true;
        installHook("pad", PADS_AT, PADS_WORD, PADS_NEXT, ppwplay_pads);
        CREATE_THREAD(thread, watch, 0, stack + sizeof(stack), sizeof(stack), 4, 1);
        RESUME_THREAD(thread);
    }
    if (inMatch && !in_match) {
        ++played;
        endedAt = seconds;
        sprintf(line, "selfplay: game %u over after %u s", played, seconds);
        say(line);
    }
    inMatch = in_match != 0;
    if (leaving || inMatch)
        return;
    const bool all = games && played >= games && seconds - endedAt >= 12;  // (the main module writes its results first)
    if (all || (minutes && seconds >= minutes * 60)) {
        static u32 wait;
        if (!wait++) {
            sprintf(line, "selfplay: leaving after %u games, %u s", played, seconds);
            say(line);
        }
        if (wait < 180)  // the log's turn
            return;
        leaving = true;
        const int r = leave();
        sprintf(line, "selfplay: no Homebrew Channel to go to (%d)", r);
        say(line);
    }
}

const PpwChat API = {PPW_CHAT_MAGIC, PPW_CHAT_VERSION, init, keyHex, onMessage, frame, nothing, nothing};

}  // namespace

extern "C" {
const PpwChat* _prolog(const PpwChatHost* h)
{
    if (!h || h->magic != PPW_CHAT_MAGIC || h->version < PPW_CHAT_VERSION)
        return 0;
    host = h;
    return &API;
}
void _epilog() {}
void _unresolved() {}
}
