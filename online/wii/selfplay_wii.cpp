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
// selfplay.txt, one a line: "games N", "minutes N", "still N" (seconds without a loop top), "first N" (home when no
// game has started after N seconds: a press went nowhere), and the presses:
// "press SCENE AT LENGTH BUTTONS X Y": SCENE 0 the main menu, 1 the character select before the first game, 2 the same
// after a game, 3 the stage select; AT and LENGTH in frames since the scene began, BUTTONS in hex (PAD_BUTTON_*), X
// and Y the stick; "every SCENE N": the scene's presses again every N frames.
// "tell HEX": the PC's address, which then hears of this Wii every 2 s (port 4297), and where every thread is once the
// game stands still; "crash N": game N crashes on purpose, to try that.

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
int IOS_Ioctl(int fd, u32 cmd, void* in, u32 inLen, void* out, u32 outLen);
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
typedef void (*CrashFn)(u16 type, u32* context, u32 dsisr, u32 dar);
typedef void* (*SetErrorHandlerFn)(u16 type, CrashFn fn);
const SetErrorHandlerFn SET_ERROR_HANDLER = (SetErrorHandlerFn)0x801D87BC;  // OSSetErrorHandler
const int HEAP_THREAD = 0x3A;                                         // MEM1
typedef u32 (*MaxFreeFn)(int heap);
const MaxFreeFn HEAP_MAX_FREE = (MaxFreeFn)0x80024A34;                // gfHeapManager::getMaxFreeSize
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
u32 count, every[SCENES], games, minutes, still = 90, firstBy, tellTo, crashGame;

int scene = -1;
const char* sceneName = "none";
bool inMatch, hooked;
volatile bool leaving;
u32 t, played, before, endedAt;
volatile u32 tops;  // loop tops so far
volatile u32 seconds;  // since init, from the tick (which wraps after 70 s)
const int HEAPS = 0x47;
u32 rooms[HEAPS];  // the heaps' largest free blocks, 20 s into the match
volatile bool roomsNew;

bool isPtr(u32 p) { return (p >= 0x80000000 && p < 0x81800000) || (p >= 0x90000000 && p < 0x94000000); }

int sceneNow()
{
    const u32 mgr = *(volatile u32*)0x805A0060, o = isPtr(mgr) ? *(volatile u32*)(mgr + 4) : 0;
    const char* name = isPtr(o) ? *(const char* const*)o : 0;
    if (!isPtr((u32)name))
        return -1;
    sceneName = name;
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

// ---- telling the PC

// The first crash. Its thread is parked where it was: the game stands still, but the others go on, so the PC hears of it
// and the Wii still goes home.
u32 crash[7], crashes;  // type, at, lr, dsisr, dar, sp, thread
u8 parkStack[0x400] __attribute__((aligned(32)));
void park()
{
    for (;;)
        SLEEP(TICKS_PER_S);
}

void onCrash(u16 type, u32* c, u32 dsisr, u32 dar)
{
    if (!crashes++) {
        const u32 what[7] = {type, c[0x198 / 4], c[0x84 / 4], dsisr, dar, c[1], *(volatile u32*)0x800000E4};
        for (u32 i = 0; i < 7; ++i)
            crash[i] = what[i];
    }
    c[1] = (u32)parkStack + sizeof(parkStack) - 16;
    c[0x198 / 4] = (u32)park;
    c[0x19C / 4] |= 0x8002;  // interrupts on
}

char text[1400] __attribute__((aligned(32)));
u32 textLen, to[16] __attribute__((aligned(32)));
Vec toVec[4] __attribute__((aligned(32)));
int top = -1, sock = -1;

void send()
{
    memset(to, 0, sizeof(to));
    to[0] = sock;
    to[2] = 1;
    to[3] = 0x08020000 | 4297;  // {length, AF_INET, port}
    to[4] = tellTo;
    toVec[0].p = text;
    toVec[0].len = textLen;
    toVec[1].p = to;
    toVec[1].len = 40;
    DCFlushRange(text, sizeof(text));
    DCFlushRange(to, sizeof(to));
    if (textLen)
        IOS_Ioctlv(top, 0x0D, 2, 0, toVec);  // SENDTO
    textLen = 0;
}

void callers(u32 sp)
{
    for (u32 i = 0; i < 9 && isPtr(sp) && !(sp & 3); ++i) {
        sp = *(volatile u32*)sp;
        if (isPtr(sp) && !(sp & 3))
            textLen += sprintf(text + textLen, " %08x", *(volatile u32*)(sp + 4));
    }
}

void* tell(void*)
{
    static const char ip[32] __attribute__((aligned(32))) = "/dev/net/ip/top";
    for (u32 seen = 0, same = 0;;) {
        SLEEP(2ll * TICKS_PER_S);
        same = tops == seen ? same + 2 : 0;
        seen = tops;
        if (sock < 0) {  // (by then the main module has the network up)
            if (!inMatch && seconds < 30)
                continue;
            if (top < 0)
                top = IOS_Open(ip, 0);
            to[0] = 2;  // AF_INET, SOCK_DGRAM
            to[1] = 2;
            to[2] = 0;
            DCFlushRange(to, sizeof(to));
            sock = top < 0 ? -1 : IOS_Ioctl(top, 0x0F, to, 12, 0, 0);  // SOCKET
            if (sock < 0)
                continue;
        }
        textLen = sprintf(text, "tops %u, game %u%s, still for %u s, crashes %u", seen, played + 1, inMatch ? "" : " (menus)",
                          same, crashes);
        if (!inMatch)
            textLen += sprintf(text + textLen, ", scene %d (%.24s) for %u frames, Network heap %u free in one piece", scene, sceneName, t,
                               HEAP_MAX_FREE(6));
        if (crashes) {
            textLen += sprintf(text + textLen, ": type %u at %08x lr %08x dsisr %08x dar %08x sp %08x thread %08x", crash[0],
                               crash[1], crash[2], crash[3], crash[4], crash[5], crash[6]);
            callers(crash[5]);
        }
        send();
        if (roomsNew) {
            roomsNew = false;
            textLen = sprintf(text, "heaps (number:KB:largest free KB)");
            for (int i = 1; i < HEAPS; ++i)
                if (const u32 size = *(volatile u32*)(0x80494958 + 16 * i + 8))  // g_HeapInfos
                    textLen += sprintf(text + textLen, " %d:%u:%u", i, size >> 10, rooms[i] >> 10);
            send();
        }
        if (same < 4 || same > 12)
            continue;
        for (u32 m = *(volatile u32*)0x800030C8; isPtr(m) && textLen < 1300; m = *(volatile u32*)(m + 4))  // modules
            textLen += sprintf(text + textLen, "%u:%08x ", *(volatile u32*)m, m);
        send();
        u32 k = 0;
        for (u32 th = *(volatile u32*)0x800000DC; isPtr(th) && k < 40; th = *(volatile u32*)(th + 0x2FC), ++k) {
            const volatile u32* c = (const volatile u32*)th;
            textLen += sprintf(text + textLen, "thread %08x state %u suspended %d priority %d at %08x lr %08x:", th,
                               *(const volatile u16*)(th + 0x2C8), c[0x2CC / 4], c[0x2D0 / 4], c[0x198 / 4], c[0x84 / 4]);
            callers(c[1]);
            textLen += sprintf(text + textLen, "\n");
            if (textLen > 1150)
                send();
        }
        send();
    }
    return 0;
}

u8 tellThread[0x320] __attribute__((aligned(32))), tellStack[0x1000] __attribute__((aligned(32)));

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
    if (!inMatch && now < 0 && !strcmp(sceneName, "scPrizeInfo") && !leaving) {  // "you got ...": A, once in two seconds
        const u32 b = t++ % 120 >= 90 && t % 120 < 102 ? 0x100 : 0;
        for (u32 a = 0x244; a < 0x844; a += 0x200)
            put(ps + a, b, 0, 0);
        for (u32 a = 0x844; a < 0x944; a += 0x40)
            put(ps + a, b, 0, 0);
        before = b;
        return;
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
    static char file[2048];
    char path[64], line[160];
    sprintf(path, "%sselfplay.txt", MOD_PATCH_DIR);
    void* f = FAFopen(path, "r");
    const int len = f ? FAFread(file, 1, sizeof(file) - 1, f) : -1;
    if (f)
        FAFclose(f);
    for (const char* s = file; len > 0 && *s;) {
        if (word(s, "games"))
            games = number(s, 10);
        else if (word(s, "minutes"))
            minutes = number(s, 10);
        else if (word(s, "still"))
            still = number(s, 10);
        else if (word(s, "first"))
            firstBy = number(s, 10);
        else if (word(s, "tell"))
            tellTo = number(s, 16);
        else if (word(s, "crash"))
            crashGame = number(s, 10);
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
        static const u8 types[] = {2, 3, 5, 6, 15};  // DSI, ISI, alignment, program, protection
        for (u32 i = 0; tellTo && i < sizeof(types); ++i)
            SET_ERROR_HANDLER(types[i], onCrash);
        if (tellTo) {
            CREATE_THREAD(tellThread, tell, 0, tellStack + sizeof(tellStack), sizeof(tellStack), 5, 1);
            RESUME_THREAD(tellThread);
        }
    }
    if (inMatch && !in_match) {
        ++played;
        endedAt = seconds;
        sprintf(line, "selfplay: game %u over after %u s", played, seconds);
        say(line);
    }
    inMatch = in_match != 0;
    static u32 matchTops;
    matchTops = inMatch ? matchTops + 1 : 0;
    if (crashGame == played + 1 && matchTops == 900)
        *(volatile u32*)0x00000010 = 1;
    if (matchTops == 1200 && tellTo) {
        for (int i = 1; i < HEAPS; ++i)
            rooms[i] = *(volatile u32*)(0x80494958 + 16 * i + 4) ? HEAP_MAX_FREE(i) : 0;
        roomsNew = true;
    }
    if (leaving || inMatch)
        return;
    const bool all = games && played >= games && seconds - endedAt >= 12;  // (the main module writes its results first)
    if (all || (minutes && seconds >= minutes * 60) || (firstBy && !played && seconds >= firstBy)) {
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
