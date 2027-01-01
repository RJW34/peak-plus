// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// The Brawl Online session on the Wii: the glue between
// online/match/bo_session.c (portable, PC-tested) and the game. Part of PPWNET_main.rel; netprobe.cpp
// reads the config, brings the network up, then calls sessionStart() and, every loop top,
// sessionLoopTop(). The plugin (PPS1.rel, s1/source/s1.cpp) owns the hooks and calls the rest
// through the table in ppw_api.h.
//
// Everything runs on the game's main thread inside the plugin's hooks, so nothing is locked:
//   - every loop top: the datagrams that came in go to bo_session_recv, then bo_session_loop_top;
//   - when it says BO_WAIT (the joiner's wait for the host's match setup, the barrier, the last
//     countdown frame's load wait, the start barrier), the game is held right there in a loop that
//     receives for 2 ms, asks the session again (which also sends its state every 50 ms and pings:
//     a Brawl Online peer drops a player whose messages stop for 7.2 s) and waits a retrace, except
//     where the session times a start (the start barrier, the joiner's countdown_at), where it only
//     spins;
//   - sends go through the per-frame asynchronous slots (ppw_fast_send), and synchronously when all
//     four are busy (the host's barrier message is 5-6 pieces at once);
//   - every phase change, the peer's barrier flags, the longest gap between two session polls per
//     phase and the Network heap's largest free block go to OSReport;
//   - debug builds only (PPS3_DEBUG=1 sh build.sh): the same lines also go to /Project+/pps3_log.txt
//     (64 KB, written only outside matches, as PPS1 does), and every word the session writes to the
//     game goes through wptr(), which journals the old bytes, so that after each session call the
//     changed words are logged with old and new values. Release builds leave both out: their 84 KB
//     of Network heap is room for Ranked and chat;
//   - the lobby glue (lobby.cpp): leaving P+'s Versus CSS for
//     its stage select locks our player in for the next game; sqVsMelee's match setup (PPS1's hook)
//     locks in again with the stage select's pick, holds the game until the host has decided the
//     game's setup, and writes it and the rules into the game first; back on the CSS the player's
//     own rules come back.

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef unsigned long long u64;

extern "C" {
#include <string.h>
#include "../ppw_net.h"
#include "../match/bo_session.h"
#include "../ppo_serve.h"
#include "../mirror.h"
void* FAFopen(const char* path, const char* mode);
int FAFwrite(const void* buf, u32 size, u32 count, void* handle);
int FAFclose(void* handle);
int sprintf(char* out, const char* fmt, ...);
void OSReport(const char* fmt, ...);
uint32_t OSGetTick(void);
void VIWaitForRetrace(void);
const char* ppw_wii_log(u32* len);
void ppw_wii_arena(u32 out[4]);
extern char MOD_PATCH_DIR[0x18];  // "/Project+/"
}
#include "ppw_api.h"
#include "session.h"
#include "lobby.h"
#include "lowlat.h"
#include "rollback_sound.h"
#include "snapshot.h"
#include "preload.h"
#ifndef PPS3_NOPPO
#include "ppo_backend.h"
#endif

// The session log, journal and test latency: debug builds, but not the rollback test build (PPS3_RBT),
// whose matches are offline. The test latency alone: PPS3_TESTLINK builds.
#if defined(PPS3_DEBUG) && !defined(PPS3_RBT)
#define PPS3_SESSION_DEBUG
#define PPS3_TESTLINK
#endif

#ifdef PPS3_DEBUG
void probeTake();  // netprobe.cpp's timing probe
bool probeDrawHooked();  // it has put its own hooks at 0x800173FC and 0x80017470
#endif
#if defined(PPS3_TESTLINK) && !defined(PPS3_DEBUG)
void latTake(unsigned head, unsigned delay);  // netprobe.cpp's lightweight latency probe
#endif
// Draw-window hooks for snapLogicOnly: 0x800173FC (before render dispatch, between two bl calls)
// and 0x80017470 (right after bl OSGetTick, where both render paths converge). r12, CTR and LR are
// dead at both sites, so each site uses a `bl` to a 4-word MEM1 stub (as preload.cpp's HOOKS); the
// trampoline preserves r0, r3-r31, CR and XER (snapDraw is soft-float, so FPRs are untouched), runs
// the replaced instruction and returns to site + 4 via blr.
extern "C" void drawBeginTramp();
asm(".section .text.drawTramp,\"ax\",@progbits\n"
    "drawBeginTramp:\n\t"
    "stwu 1, -144(1)\n\t"
    "mflr 12\n\t"
    "stw 12, 128(1)\n\t"
    "li 12, 0\n\t"
    "bl .LdrawCommon\n\t"
    "addi 3, 31, -0x1420\n\t"
    "blr\n"
    ".LdrawEnd:\n\t"
    "stwu 1, -144(1)\n\t"
    "mflr 12\n\t"
    "stw 12, 128(1)\n\t"
    "li 12, 1\n\t"
    "bl .LdrawCommon\n\t"
    "lwz 0, 0xF8(22)\n\t"
    "blr\n"
    ".LdrawCommon:\n\t"
    "stw 0, 8(1)\n\t"
    "stmw 3, 12(1)\n\t"
    "mfcr 0\n\t"
    "stw 0, 132(1)\n\t"
    "mfxer 0\n\t"
    "stw 0, 136(1)\n\t"
    "mflr 0\n\t"
    "stw 0, 140(1)\n\t"
    "mr 3, 12\n\t"
    "bl snapDraw\n\t"
    "lwz 0, 140(1)\n\t"
    "mtctr 0\n\t"
    "lwz 0, 136(1)\n\t"
    "mtxer 0\n\t"
    "lwz 0, 132(1)\n\t"
    "mtcrf 0xff, 0\n\t"
    "lwz 0, 128(1)\n\t"
    "mtlr 0\n\t"
    "lmw 3, 12(1)\n\t"
    "lwz 0, 8(1)\n\t"
    "addi 1, 1, 144\n\t"
    "bctr\n"
    ".previous\n");

namespace {

typedef void* (*AllocFn)(int heap, u32 size);
typedef u32 (*MaxFreeFn)(int heap);
const AllocFn HEAP_ALLOC = (AllocFn)0x800249E4;        // gfHeapManager::alloc(HeapType, u32)
const MaxFreeFn HEAP_MAX_FREE = (MaxFreeFn)0x80024A34;  // gfHeapManager::getMaxFreeSize (PPOnline special_box.cpp)
const int HEAP_NETWORK = 6;
const u32 TICKS_PER_MS = 60750;  // 243 MHz bus / 4
typedef void (*VoidFn)();
typedef void (*MotorFn)(int port, u32 command);
const MotorFn PAD_MOTOR = (MotorFn)0x802162A4;   // PADControlMotor: 0 off, 1 on
const MotorFn WPAD_MOTOR = (MotorFn)0x8021A558;  // WPADControlMotor: the same for a Wii Remote
const VoidFn GX_DRAW_DONE = (VoidFn)0x801F0A30;  // GXDrawDone: waits until the GPU has drawn everything

#ifdef PPS3_SESSION_DEBUG
const u32 LOG_SIZE = 64 * 1024;
const u32 JOURNAL_MAX = 512;
#else
const u32 LOG_SIZE = 0;
const u32 JOURNAL_MAX = 0;
#endif
const u32 SCRATCH_WORDS = BO_START_SCRATCH_WII;  // 64 KB

struct JEntry {
    u32 addr, size;
    u8 old[BO_INIT_BLOCK_SIZE];  // the largest write the session makes (the init block)
};

#ifdef PPW_MEMTEST
// Memory test build (PPW_MEMTEST=1 sh build.sh): the module padded
// to the plugin's 384 KB read limit, MEMTEST_RUNTIME more taken from the Network heap at the session
// start (Ranked's state, an HTTPS connection, chat's state), and the memory lines in ppw_net_log.txt.
// Never released.
extern "C" volatile const u8 memtestPad[PPW_MEMTEST_PAD] = {1};
const u32 MEMTEST_RUNTIME = 64 * 1024;
#endif

BoSession* S;
u32* scratch;
char* logBuf;
u32 logLen, logDropped;
bool logDirty;
u32 lastLogWrite;
JEntry* journal;
u32 jCount, jOver, jRefused;
const PpwHost* host;
const SessionConfig* conf;

u64 usNow;
u32 lastTick, tickRem;
bool timeInit;

int lastPhase = -2;
u32 lastPeerFlags = 0xFFFFFFFF;
u8 lastHaveSeed;
u64 lastPollAt;
u32 maxGap[8];  // per phase, us
u32 syncSends, received;
u32 longHolds;  // the running match's waits of two frames or more (logged up to 40 a match)
u64 padFor;     // rollback: the frame (when it is due) our controller was read for
u32 loadWaits;  // retraces spent waiting for loads
u32 loadKinds[4];   // ... for files, sound effects, songs; and the loop tops with a song being prepared, waited for or not
int loadFrames[2];  // ... in the running match: the first and the last frame with any of it
int guessFrom;  // tests in Dolphin: no guesses before this frame
u32 undrawn;    // ... new frames that ran without a picture, because they would have ended too late
u64 drawnFrom;  // ... when the drawn pass that runs now went on after our loop top (0: it draws nothing)
u32 drawnUs;    // ... how long such a pass takes, about

// the lobby glue
u32 localPad;      // our controller: the config's "pad", then the one the CSS player held
int lastScene = -1;
bool built;        // lobbyApply wrote this game's setup into the game (restored back on the CSS)
u8 padsNoStart[4 * BO_PAD_SIZE];  // an Unranked match's pads without START

const char* const PHASES[] = {"connecting", "connected", "barrier", "countdown", "start barrier", "running", "ended", "error"};
const char* phaseName(int p) { return p >= 0 && p < 8 ? PHASES[p] : "none"; }

// A monotonic microsecond clock from the 32-bit tick (no 64-bit division: a runtime call here).
u64 nowUs()
{
    u32 t = OSGetTick();
    if (!timeInit) {
        lastTick = t;
        timeInit = true;
    }
    tickRem += t - lastTick;
    lastTick = t;
    u32 whole = tickRem / 243;  // 243 ticks = 4 us
    tickRem -= whole * 243;
    usNow += whole * 4u;
    return usNow;
}

bool validAddr(u32 a, u32 n)
{
    // MEM1, and MEM2 below 0x93600000 (above it is IOS's on a Wii), as PPS1's validAddr.
    return (a >= 0x80000000 && a + n <= 0x81800000 && a + n > a) || (a >= 0x90000000 && a + n <= 0x93600000 && a + n > a);
}

// A console set to 4:3: a match is played with everybody's 16:9 cameras, and PPOnline puts this console's own back after
// it (its setupMatch, restoreStandardCamera). It draws the match for a 4:3 screen while it is told to.
bool drawn43;
void crumb(const char* text);

void draw43(bool on)
{
#ifndef PPS3_NOPPO
    if (on == drawn43)
        return;
    drawn43 = on;
    ppoStandard(on);
#ifdef PPS3_TESTLINK
    crumb(on ? "screen: this match is drawn for 4:3" : "screen: as it was");
#endif
#endif
}

#ifdef PPS3_TESTLINK
// Every match's summary lines, for /Project+/ppw_results.txt (ppw_net_log.txt keeps its newest few KB only).
char results[8192];  // (with 32 KB a Wii had no room left for the match)
u32 resultsLen;

void keepResult(const char* text)
{
    static const char* const KEPT[] = {"bo_session: input delay", "bo_session: the running match", "bo_session: frames shown",
                                       "bo_session: rollback", "bo_session: lead now", "bo_session: session ended",
                                       "bo_session: desync", "bo_session: late at", "bo_session: the match was quit",
                                       "bo_session: game ", "bo_session: the game's frame counter", "rollback:", "low latency:", "test latency:", "latency:"};
    const u32 n = (u32)strlen(text);
    for (u32 i = 0; i < sizeof(KEPT) / sizeof(KEPT[0]); ++i)
        if (!memcmp(text, KEPT[i], strlen(KEPT[i])) && resultsLen + n + 2 < sizeof(results)) {
            memcpy(results + resultsLen, text, n);
            resultsLen += n;
            results[resultsLen++] = '\n';
            return;
        }
}
#endif

void logLine(const char* text)
{
    OSReport("[PPS3] %s\n", text);
#ifdef PPS3_TESTLINK
    keepResult(text);
#endif
#ifdef PPW_MEMTEST
    if (!memcmp(text, "memory", 6) || !memcmp(text, "phase", 5))
        ppw_log(text);
#endif
    logDirty = true;  // also brings ppw_net_log.txt up to date (maybeWriteLog)
    if (!logBuf)
        return;
    char ms[16];
    int k = sprintf(ms, "%u ms  ", ppw_time_ms());
    u32 n = (u32)strlen(text);
    if (logLen + (u32)k + n + 1 >= LOG_SIZE - 64) {
        if (!logDropped) {
            const char* full = "(log full: later lines only in OSReport)\n";
            u32 m = (u32)strlen(full);
            memcpy(logBuf + logLen, full, m);
            logLen += m;
        }
        ++logDropped;
        return;
    }
    memcpy(logBuf + logLen, ms, (u32)k);
    logLen += (u32)k;
    memcpy(logBuf + logLen, text, n);
    logLen += n;
    logBuf[logLen++] = '\n';
}

void writeFile(const char* name, const char* text, u32 len, const char* mode = "w")
{
    char path[64];
    sprintf(path, "%s%s", MOD_PATCH_DIR, name);
    void* f = FAFopen(path, mode);
    if (!f)
        return;
    FAFwrite(text, 1, len, f);
    FAFclose(f);
}

#ifdef PPS3_TESTLINK
void writeResults()
{
    static bool begun;
    if (!resultsLen)
        return;
    writeFile("ppw_results.txt", results, resultsLen, begun ? "a" : "w");
    begun = true;
    resultsLen = 0;
}
#endif

// ---- guest memory for bo_start / bo_session

const uint8_t* rptr(void*, uint32_t a, uint32_t n) { return validAddr(a, n) ? (const uint8_t*)a : 0; }

uint8_t* wptr(void*, uint32_t a, uint32_t n)
{
    if (!validAddr(a, n)) {
        ++jRefused;
        return 0;
    }
    if (!JOURNAL_MAX)
        return (uint8_t*)a;
    if (n <= BO_INIT_BLOCK_SIZE) {
        u32 i = 0;
        while (i < jCount && !(journal[i].addr == a && journal[i].size == n))
            ++i;
        if (i == jCount) {
            if (jCount < JOURNAL_MAX) {
                journal[jCount].addr = a;
                journal[jCount].size = n;
                memcpy(journal[jCount].old, (const void*)a, n);
                ++jCount;
            } else {
                ++jOver;
            }
        }
    } else {
        ++jOver;
    }
    return (uint8_t*)a;
}

void hex(char* out, const u8* p, u32 n)
{
    static const char d[] = "0123456789abcdef";
    for (u32 i = 0; i < n; ++i) {
        out[2 * i] = d[p[i] >> 4];
        out[2 * i + 1] = d[p[i] & 15];
    }
    out[2 * n] = 0;
}

// Every word the last session call wrote, old -> new (an unchanged word is counted, not listed).
void flushJournal(const char* where)
{
    if (!JOURNAL_MAX || (!jCount && !jOver && !jRefused))
        return;
    char line[320], a[2 * BO_INIT_BLOCK_SIZE + 1], b[2 * BO_INIT_BLOCK_SIZE + 1];
    u32 changed = 0;
    for (u32 i = 0; i < jCount; ++i) {
        const JEntry& e = journal[i];
        if (memcmp(e.old, (const void*)e.addr, e.size) == 0)
            continue;
        ++changed;
        hex(a, e.old, e.size);
        hex(b, (const u8*)e.addr, e.size);
        sprintf(line, "  write %08x (%u): %s -> %s", e.addr, e.size, a, b);
        logLine(line);
    }
    sprintf(line, "guest writes at the %s: %u changed, %u unchanged, %u not journaled, %u refused (bad address)", where,
            changed, jCount - changed, jOver, jRefused);
    logLine(line);
    jCount = jOver = jRefused = 0;
}

// ---- the session's environment

#ifdef PPS3_TESTLINK
// testLatencyMs: datagrams both ways wait in one queue until due (a full queue, or a datagram over
// 320 bytes, goes at once). Kept small: on a Wii the session's block has ~40 KB to spare, and the
// match's datagrams are short; only the menus' setup pieces are longer.
struct Held {
    u64 due;
    u32 ip;
    u16 port, n;
    u8 out, d[320];
};
const u32 HELD_MAX = 64;
Held* held;
u32 heldHead, heldCount, heldFull;
u64 spikeFrom;  // when the last hiccup of the link began (testSpikeMs)

void sendNow(uint32_t ip, uint16_t port, const uint8_t* d, uint32_t n);

bool hold(bool out, uint32_t ip, uint16_t port, const uint8_t* d, uint32_t n)
{
    if (!held || !(conf->testLinkGames >> (S->match_index & 31) & 1))
        return false;
    if (out && ppw_random() % 100 < conf->testLossPct)
        return true;
    if (heldCount == HELD_MAX || n > sizeof(held[0].d)) {
        ++heldFull;
        return false;
    }
    Held& h = held[(heldHead + heldCount++) % HELD_MAX];
    const u64 now = nowUs();
    h.due = now + conf->testLatencyMs * 1000u + ppw_random() % (conf->testJitterMs * 1000u + 1);
    if (conf->testSpikeMs && S->phase == BO_PH_RUNNING) {
        if (now - spikeFrom >= conf->testSpikeEveryMs * 1000u)
            spikeFrom = now;
        if (h.due < spikeFrom + conf->testSpikeMs * 1000u)
            h.due = spikeFrom + conf->testSpikeMs * 1000u;
    }
    h.ip = ip;
    h.port = port;
    h.n = (u16)n;
    h.out = out;
    memcpy(h.d, d, n);
    return true;
}

// The datagrams now due, in order (each direction's order is kept: one delay for all).
void releaseHeld(u64 now)
{
    while (heldCount && held[heldHead].due <= now) {
        Held& h = held[heldHead];
        if (h.out)
            sendNow(h.ip, h.port, h.d, h.n);
        else {
            bo_session_recv(S, h.ip, h.port, h.d, h.n, now);
            ++received;
        }
        heldHead = (heldHead + 1) % HELD_MAX;
        --heldCount;
    }
}
#endif

void sendNow(uint32_t ip, uint16_t port, const uint8_t* d, uint32_t n)
{
    if (ppw_fast_send(ip, port, d, n) == 0)
        return;
    // all four asynchronous slots are still in IOS: send it now (the host's barrier message)
    PpwSlice sl = {d, n};
    ppw_sock_sendv(ip, port, &sl, 1);
    ++syncSends;
}

void sendFn(void*, uint32_t ip, uint16_t port, const uint8_t* d, uint32_t n)
{
#ifdef PPS3_TESTLINK
    if (hold(true, ip, port, d, n))
        return;
#endif
    sendNow(ip, port, d, n);
}

// The game's file manager (0x8059FFF4) has a request in one of its two queues.
bool readsFiles()
{
    const u32 files = *(volatile u32*)0x8059FFF4;
    for (u32 off = 8; files && off <= 0xC; off += 4) {
        const u32 queue = *(volatile u32*)(files + off), entries = queue ? *(volatile u32*)(queue + 0x18) : 0;
        if (entries && *(volatile unsigned short*)(entries + 2))
            return true;
    }
    return false;
}

// Those, or the sound loader (g_sndSystem +0xB98) has a group queued or in work: a frame that is still a guess
// must not get what it asked for.
int loadingFn(void*)
{
    const u32 snd = *(volatile u32*)0x805A01D0, loader = snd ? *(volatile u32*)(snd + 0xB98) : 0;
    const u32 queued = loader ? *(volatile u32*)(loader + 0xCC8) : 0, busy = loader ? *(volatile u32*)(loader + 0xCCC) : 0;
    return readsFiles() || (queued <= 0x95 && busy <= 0x95 && queued + busy);
}

// After the disc has written to memory (which marks no page as written) the copies start anew.
void crumb(const char* text);
bool discReads;
u64 discSince;
void discBegins()
{
    if (discReads)
        return;
    discReads = true;
    discSince = nowUs();
    if (S->phase == BO_PH_RUNNING)
        snapOpen();
}
void discDone()
{
    if (!discReads)
        return;
    discReads = false;
    snapAnew();
#ifdef PPS3_TESTLINK
    char files[300], line[400];
    preNote(files, sizeof(files));
    if (S->phase == BO_PH_RUNNING) {
        sprintf(line, "rollback: a load before frame %d took %u us (FPU %u):%s", S->run.head, (u32)(nowUs() - discSince), snapStats().fpu, files);
        crumb(line);
    }
#endif
}

void noteLoad(int kind)
{
    if (S->phase != BO_PH_RUNNING)
        return;
    if (!(loadKinds[0] | loadKinds[1] | loadKinds[2] | loadKinds[3]))
        loadFrames[0] = S->run.head;
    loadFrames[1] = S->run.head;
    ++loadKinds[kind];
}

bool reading, ioBusy, ranAgain;  // the session waits for a load (waitLoop); ioWaitFn; motorsAfterRerun
int ioWaitFn(void*)
{
    static u32 at;  // one step a retrace
    if (!host || !host->ioStep)
        return reading = ioBusy;
    if (ioBusy && llRetraces() == at) {
        // (but a file that is there already goes on at once, and so does the match with the last one)
        const bool files = readsFiles();
        if (files)
            ((void (*)(u32))0x80022F84)(*(volatile u32*)0x8059FFF4);  // gfFileIOManager::update
        if (!files || loadingFn(0))
            return reading = ioBusy;
    }
    at = llRetraces();
    if (readsFiles())
        discBegins();
    ioBusy = host->ioStep() != 0;
    loadWaits += ioBusy;
    if (ioBusy)
        noteLoad(readsFiles() ? 0 : S->music ? 2 : 1);
    if (!ioBusy)
        discDone();
    return reading = ioBusy;
}

int musicFn(void*, int wait)
{
    const int song = host && host->version >= 8 ? host->music(wait) : 0;
    if (song)
        noteLoad(3);
    return song;
}

uint32_t toRefreshFn(void*, uint64_t at)
{
#ifdef PPS3_TESTLINK
    if (conf->testNoAlignGames >> (S->match_index & 31) & 1)
        return 0;
#endif
    const u32 since = llSinceRefresh();
    return since ? 16683 - (since + 60 * 16683 + (u32)(at - nowUs())) % 16683 : 0;
}

void logFn(void*, const char* line) { logLine(line); }
void pinFn(void*)
{
    const u32 gg = *(volatile u32*)0x805A00E0, record = validAddr(gg, 0x28) ? *(volatile u32*)(gg + 0x24) : 0;
    if (validAddr(record, 0x839) && !(*(volatile u8*)(record + 0x838) & 0x80))  // gmGlobalRecord: Options > Screen; 0x80 wide
        draw43(true);
}

void mirrorFn(void*, int event, int32_t frame, const void* data) { mirror_event(S, event, frame, data); }

u32 gameFrame() { return bo_frame_counter(&S->env.mem); }

void gapNote(u64 now)
{
    if (lastPollAt && S->phase >= 0 && S->phase < 8) {
        u64 d = now - lastPollAt;
        u32 g = d > 0xFFFFFFFFull ? 0xFFFFFFFFu : (u32)d;
        if (g > maxGap[S->phase])
            maxGap[S->phase] = g;
    }
    lastPollAt = now;
}

u64 drainedAt;
u32 drain(u64 now)  // how many came
{
    u32 came = 0;
    drainedAt = now;
    static u8 buf[1504] __attribute__((aligned(32)));
    uint32_t h;
    uint16_t p;
    int n;
    while ((n = ppw_fast_recv(&h, &p, buf, sizeof(buf))) > 0) {
        ++came;
#ifdef PPS3_TESTLINK
        if (hold(false, h, p, buf, (u32)n))
            continue;
#endif
        bo_session_recv(S, h, p, buf, (u32)n, now);
        ++received;
    }
#ifdef PPS3_TESTLINK
    releaseHeld(nowUs());
#endif
    return came;
}

// After a longer time without a look, what came meanwhile is still in IOS: the requests had come back empty before
// it. The session makes up for a lost frame only with inputs it has.
void drainAll()
{
    for (u32 k = 0, came = 0; k < 8 && (k < 2 || came); ++k) {
        ((void (*)(long long))0x801E1A80)(TICKS_PER_MS / 2);  // OSSleepTicks
        came = drain(nowUs());
    }
}

u32 peerFlags()
{
    const BoPeer& p = S->peer;
    return (u32)p.seen | (u32)p.at_s << 1 | (u32)p.applied << 2 | (u32)p.at_start << 3 | (u32)p.go << 4 |
           (u32)p.has_init << 5 | (u32)p.sync_valid << 6 | (u32)p.holds_valid << 7 | (u32)p.task_order_valid << 8 |
           (u32)p.hold_valid << 9 | (u32)p.left << 10 | (u32)p.kept_by_datagrams << 11;
}

void peerLine(const char* what)
{
    char line[400];
    const BoPeer& p = S->peer;
    sprintf(line, "%s: seen %u at_s %u applied %u at_start %u go %u | init %u (match %u) sync %u holds %u tasks %u hold %u | "
                  "left %u kept-by-datagrams %u | peer match %u, our match %u, rtt %d us",
            what, p.seen, p.at_s, p.applied, p.at_start, p.go, p.has_init, p.init_match, p.sync_valid, p.holds_valid,
            p.task_order_valid, p.hold_valid, p.left, p.kept_by_datagrams, p.match_index, S->match_index, p.rtt.rtt_us);
    logLine(line);
}

// The release has no session log: the lines that place a stuck match start go to the network log too.
void crumb(const char* text)
{
    logLine(text);
#ifndef PPS3_SESSION_DEBUG
    ppw_log(text);
#endif
}

void writeLogs()
{
    if (LOG_SIZE && logBuf)
        writeFile("pps3_log.txt", logBuf, logLen);
    u32 len;
    const char* t = ppw_wii_log(&len);
    writeFile("ppw_net_log.txt", t, len);
#ifdef PPS3_TESTLINK
    writeResults();
#endif
    logDirty = false;
    lastLogWrite = ppw_time_ms();
}

// A hold of 10 s or more is a stuck start: the logs go to the card then, though it is a match's
// scene (no file is loading while the session holds the game), so a freeze leaves its trace.
void writeLogsIfStuck(u32 heldMs)
{
    if (heldMs >= 10000)
        writeLogs();
}

void noteState()
{
    char line[400];
    int ph = S->phase;
    if (ph != lastPhase) {
        u32 gap = lastPhase >= 0 && lastPhase < 8 ? maxGap[lastPhase] : 0;
        sprintf(line, "phase: %s -> %s (game frame %u; longest gap between polls in %s: %u.%u ms; Network heap largest free block %u)",
                phaseName(lastPhase), phaseName(ph), gameFrame(), phaseName(lastPhase), gap / 1000, gap % 1000 / 100,
                HEAP_MAX_FREE(HEAP_NETWORK));
        crumb(line);
        if (ph >= 0 && ph < 8)
            maxGap[ph] = 0;
        if (ph == BO_PH_BARRIER) {
            // our setup key, so two logs show which field differs when the setup hashes do
            char h[2 * 96 + 1];
            sprintf(line, "setup key, %u bytes (bo_setup_hash.h lists its fields in order):", S->setup_key_len);
            logLine(line);
            for (u32 off = 0; off < S->setup_key_len; off += 96) {
                const u32 n = S->setup_key_len - off < 96 ? S->setup_key_len - off : 96;
                hex(h, S->setup_key + off, n);
                sprintf(line, "  %04x %s", off, h);
                logLine(line);
            }
        }
        if (ph == BO_PH_ERROR || ph == BO_PH_ENDED) {
            sprintf(line, "session %s: %s", ph == BO_PH_ERROR ? "error" : "ended", S->error[0] ? S->error : "-");
            crumb(line);
        }
        lastPhase = ph;
    }
    u32 f = peerFlags();
    if (f != lastPeerFlags) {
        peerLine("peer");
        lastPeerFlags = f;
    }
    if (S->have_seed != lastHaveSeed) {
        sprintf(line, "session seed %08x (%s)", S->session_seed, S->cfg.host ? "ours, as host" : "the host's");
        logLine(line);
        lastHaveSeed = S->have_seed;
    }
}

void statsLine(const char* what)
{
    char line[400];
    PpwFastStats f;
    ppw_fast_stats(&f);
    sprintf(line, "%s: datagrams in %u; fast sends %u (busy %u, errors %u), synchronous sends %u; recv errors %u, last error %d; "
                  "longest gaps between polls (ms) connected %u, barrier %u, countdown %u, start barrier %u, running %u",
            what, received, f.sent, f.send_busy, f.send_errors, syncSends, f.recv_errors, f.last_error,
            maxGap[BO_PH_CONNECTED] / 1000, maxGap[BO_PH_BARRIER] / 1000, maxGap[BO_PH_COUNTDOWN] / 1000,
            maxGap[BO_PH_START_BARRIER] / 1000, maxGap[BO_PH_RUNNING] / 1000);
    logLine(line);
}

// Our player's input for this loop pass (the running match, its first frame's from the countdown on, and after
// its game set our controller plays on): the controller's latest, or PPS1's generated test input.
void giveLocalInput()
{
    if (S->phase != BO_PH_RUNNING && S->phase != BO_PH_START_BARRIER && S->phase != BO_PH_COUNTDOWN && !(S->after_end && S->phase == BO_PH_CONNECTED))
        return;
    if (!host || host->version < 2 || !host->localPad)
        return;
    u8 pad[BO_PAD_SIZE];
    // our controller: the one that locked in (the glue's lockIn, PPOnline's LOCAL lock-in), else the config's
    if (host->localPad(conf->testInput ? -1 : (int)S->cfg.local_pad, S->local_slot, pad)) {
#ifdef PPS3_DEBUG
        probeTake();
#endif
#if defined(PPS3_TESTLINK) && !defined(PPS3_DEBUG)
        latTake((u32)S->run.head, (u32)S->run.delay);
#endif
#ifdef PPS3_TESTLINK
        // pause for testPauseFrames (default 300 = 5 s), then unpause (counted in session frames)
        if (conf->testPauseFrame && S->phase == BO_PH_RUNNING && (u32)S->run.head >= conf->testPauseFrame) {
            const u32 at = (u32)S->run.head - conf->testPauseFrame;
            const u32 dur = conf->testPauseFrames ? conf->testPauseFrames : 300;
            if (at < 18 + dur) {
                memset(pad, 0, sizeof(pad));
                const u32 b = (at < 9 || at >= 9 + dur) ? 0x1000 : 0;
                pad[2] = pad[6] = pad[10] = (u8)(b >> 8);
                pad[3] = pad[7] = pad[11] = (u8)b;
            }
        }
        // pause, then L+R+A+START (0x1160) or L+R+A+Y+START (0x1960, Salty Runback)
        if (conf->testQuitFrame && (conf->testQuitGames >> (S->match_index & 31) & 1) &&
            S->phase == BO_PH_RUNNING && (u32)S->run.head >= conf->testQuitFrame) {
            const u32 at = ((u32)S->run.head - conf->testQuitFrame) % 240;
            memset(pad, 0, sizeof(pad));
            const u32 quitBtn = conf->testRunback ? 0x1960 : 0x1160;
            const u32 b = at < 9 ? 0x1000 : at >= 90 && at < 126 ? quitBtn : 0;
            pad[2] = pad[6] = pad[10] = (u8)(b >> 8);
            pad[3] = pad[7] = pad[11] = (u8)b;
        }
        // the first match ends as if the two games differed
        if (conf->testDesyncFrame && !S->match_index && S->phase == BO_PH_RUNNING && (u32)S->run.head >= conf->testDesyncFrame)
            S->desync_end = 1;
        // off the stage: the stick to the right for 9 s and to the left for 7, a jump (X) every 0.5 s
        if (conf->testWalkFrame && S->phase == BO_PH_RUNNING && (u32)S->run.head >= conf->testWalkFrame) {
            const u32 at = (u32)S->run.head - conf->testWalkFrame;
            memset(pad, 0, sizeof(pad));
            pad[2] = pad[6] = pad[10] = at % 30 < 3 ? 4 : 0;
            pad[0x30] = (u8)(signed char)(at % 960 < 540 ? 100 : -100);
        }
#endif
        bo_session_set_local_input(S, pad);
    }
}

// ---- rollback: the session's save and load are the snapshot engine's, which runs from the match's barrier
// until the session's part of the match is over.

bool rolls() { return S->phase == BO_PH_RUNNING && S->run.guesses; }

bool drawOn;
const struct {
    u32 at, was;
} DRAW[2] = {{0x800173FC, 0x387FEBE0}, {0x80017470, 0x801600F8}};  // addi r3,r31,-0x1420; lwz r0,0xF8(r22)

// stubs != 0: install the two draw hooks via 4-word MEM1 stubs; stubs == 0: restore original words.
__attribute__((noinline)) bool drawHooks(u32 stubs)
{
    if (stubs) {
        if (drawOn || *(volatile u32*)DRAW[0].at != DRAW[0].was || *(volatile u32*)DRAW[1].at != DRAW[1].was)
            return drawOn;
    } else if (!drawOn) {
        return false;
    }
    u32 msr;
    asm volatile("mfmsr %0" : "=r"(msr));
    asm volatile("mtmsr %0" ::"r"(msr & ~0x8000u) : "memory");
    for (u32 k = 0; k < 2; ++k) {
        const u32 at = DRAW[k].at, stub = stubs + 16 * k;
        if (stubs) {
            volatile u32* s = (volatile u32*)stub;
            const u32 to = (u32)drawBeginTramp + 28 * k;  // 7 instructions before .LdrawEnd
            s[0] = 0x3D800000 | (to >> 16);               // lis r12, to@h
            s[1] = 0x618C0000 | (to & 0xFFFF);            // ori r12, r12, to@l
            s[2] = 0x7D8903A6;                            // mtctr r12
            s[3] = 0x4E800420;                            // bctr
        }
        *(volatile u32*)at = stubs ? (0x48000001 | ((stub - at) & 0x03FFFFFC)) : DRAW[k].was;
        asm volatile("dcbst 0,%0; sync; icbi 0,%0" ::"r"(at) : "memory");
    }
    if (stubs)  // stubs is 32-byte aligned (snapStubs() + 160): both 16-byte stubs share one cache line
        asm volatile("dcbst 0,%0; sync; icbi 0,%0" ::"r"(stubs) : "memory");
    asm volatile("sync; isync" ::: "memory");
    asm volatile("mtmsr %0" ::"r"(msr) : "memory");
    drawOn = stubs != 0;
    return drawOn;
}

int armFn(void*)
{
#ifdef PPS3_TESTLINK
    if (!(conf->testRollbackGames >> (S->match_index & 31) & 1))
        return 0;
#endif
    char why[120], line[200];
    const bool ok = snapStart(why, preWanted() ? PRE_ROOM : 0);
    guessFrom = 30;
    const bool snd = ok && sndStart(snapStubs());
    if (ok) {
        preStart(snapStubs() + SND_STUBS, snapSpare());
        if (drawHooks(snapStubs() + SND_STUBS + PRE_STUBS))
            snapLogicOnly(true);
#ifdef PPS3_DEBUG
        else if (probeDrawHooked())
            snapLogicOnly(true);
#endif
    }
    sprintf(line, "rollback: %s%s", !ok ? "not in this match: " : snd ? "ready" : "ready, but the sound code is not Brawl's",
            ok ? "" : why);
    crumb(line);
    return ok;
}

int saveFn(void*, int32_t frame) { return snapCapture((u32)frame); }

#ifdef PPS3_TESTLINK
u32 drawWait, drawWaitMost;  // us, for the graphics chip before a step back
#endif
int loadFn(void*)
{
#ifdef PPS3_TESTLINK
    const u32 t = OSGetTick();
#endif
    GX_DRAW_DONE();  // what the last picture is drawn from changes now
#ifdef PPS3_TESTLINK
    const u32 us = (OSGetTick() - t) * 4 / 243;
    drawWait += us;
    drawWaitMost = us > drawWaitMost ? us : drawWaitMost;
#endif
    const int r = snapRestore();
    if (r < 0) {
        const SnapStats& s = snapStats();
        char line[160];
        sprintf(line, "rollback: cannot go back: %s (copies %u of %u, lost %u, late %u, started anew %u)",
                r == -1 ? "no room for a page's copy" : r == -2 ? "a page written with no copy from before it (a Dolphin)"
                                                                : "no save since the copies started anew",
                s.copies, s.slots, s.lost, s.late, s.anew);
        crumb(line);
    }
    return r >= 0;
}

void resetPerMatch()
{
    discReads = ioBusy = ranAgain = false;
    drawnFrom = 0;
    undrawn = loadWaits = loadKinds[0] = loadKinds[1] = loadKinds[2] = loadKinds[3] = 0;
}

void rollbackEnd()
{
    if (!snapOn() || (S && (S->phase == BO_PH_BARRIER ||
                            ((S->phase == BO_PH_COUNTDOWN || S->phase == BO_PH_START_BARRIER || S->phase == BO_PH_RUNNING) &&
                             S->run.guesses))))
        return;
    drawHooks(0);
    preStop();
    sndStop();
    snapStop();
    const SnapStats& s = snapStats();
    const u32 lo = (s.op[0][1].n | s.op[1][1].n) != 0;
    const SnapOp &c = s.op[0][lo], &r = s.op[1][lo];
    char line[480];
    sprintf(line, "rollback: engine off; copies %u of %u, at most %u, first writes %u (longest %u us), lost %u, late %u; saves %u: %u us, "
                  "longest %u, pages %u; loads %u: %u us, longest %u, pages %u; interrupts held up to %u us; new frames not drawn (late) %u, retraces waited for loads %u, started anew %u",
            s.copies, s.slots, s.most, s.faults, s.faultMax * 4 / 243, s.lost, s.late, c.n, c.n ? c.ticks / c.n * 4 / 243 : 0,
            c.ticksMax * 4 / 243, c.n ? c.pages / c.n : 0, r.n, r.n ? r.ticks / r.n * 4 / 243 : 0, r.ticksMax * 4 / 243,
            r.n ? r.pages / r.n : 0, s.irqMax * 4 / 243, undrawn, loadWaits, s.anew);
    crumb(line);
    sprintf(line, "rollback: sounds started %u, kept through a re-run %u, over by then %u, faded out %u, stops left out %u, "
                  "not noted %u, pauses taken back %u",
            sndCounts.starts, sndCounts.kept, sndCounts.ended, sndCounts.faded, sndCounts.stopsLeft, sndCounts.lost, sndCounts.pauses);
    crumb(line);
#ifdef PPS3_TESTLINK
    sprintf(line, "rollback: waited for the graphics chip before %u steps back: %u us, longest %u", r.n, drawWait, drawWaitMost);
    crumb(line);
    drawWait = drawWaitMost = 0;
#endif
    if (loadKinds[0] | loadKinds[1] | loadKinds[2] | loadKinds[3]) {
        sprintf(line, "rollback: loads in the match, frames %d to %d: waited %u retraces for files, %u for sounds, %u for songs; "
                      "a song was being prepared at %u loop tops",
                loadFrames[0], loadFrames[1], loadKinds[0], loadKinds[1], loadKinds[2], loadKinds[3]);
        crumb(line);
    }
    resetPerMatch();
}

// A rumble that only a wrong guess started goes on: the frames that ran again never knew of it. Once they
// have run, the controllers do what the game's pad system thinks they do (after Brawl Online's SyncLocalMotor).
void motorsAfterRerun()
{
    if (S->rerun) {
        ranAgain = true;
    } else if (ranAgain) {
        ranAgain = false;
        const u32 pads = *(volatile u32*)0x805A0040;  // gfPadSystem
        for (u32 p = 0; p < 8 && pads; ++p)
            (p < 4 ? PAD_MOTOR : WPAD_MOTOR)(p & 3, *(volatile unsigned short*)(pads + 0xB58 + 2 * p) ? 1 : 0);
    }
}

// A match that rolls back reads our controller when its next frame is due, not before.
// (`now` is the session's: with a later one here, a frame that came due between the two sent the last one's buttons again)
void localInputNow(u64 now)
{
    if (S->phase == BO_PH_RUNNING && S->run.guesses) {
        if (now < S->due || padFor == S->due)
            return;
        padFor = S->due;
    }
    llPadPass();
    giveLocalInput();
}

// The game held at the loop top (or in the stage constructor) until the session says BO_RUN. In the
// running match that is a wait for the peer's input, logged when it is two frames or more (a frame
// the players saw twice; a shorter one fits in the frame's idle time): the session counts them all
// and logs their lengths at the match's end. In memory only: the card is written after the match.
void waitLoop(bool stage)
{
    char line[400];
    const int startPhase = S->phase;
    const bool running = startPhase == BO_PH_RUNNING;
    const u64 t0 = nowUs();
    u32 noteAt = ppw_time_ms() + (running ? 1000 : 5000), n = 0;
    if (!running) {
        sprintf(line, "holding the game (%s, %s, game frame %u)", stage ? "stage constructor" : "loop top",
                phaseName(startPhase), gameFrame());
        crumb(line);
    }
    if (running)
        llNoteWait();
    for (;;) {
        llWaitTick();
        const u32 tk = OSGetTick();
        // running: the peer's input is what we wait for (or our next frame's time), so poll every 0.5 ms
        const bool early = running && rolls() && nowUs() < S->due;
        if (early && preBusy() && nowUs() + 1500 < S->due)  // (the card is read ahead by a thread below ours)
            ((void (*)(long long))0x801E1A80)(TICKS_PER_MS / 2);  // OSSleepTicks
        const bool longAgo = running && rolls() && nowUs() - drainedAt > 5000;  // a file was read or copied
        do
            drain(nowUs());
        while (OSGetTick() - tk < (running ? TICKS_PER_MS / 2 : 2 * TICKS_PER_MS) && !(early && nowUs() >= S->due));
        if (longAgo)
            drainAll();
        const u64 now = nowUs();
        if (S->phase == BO_PH_START_BARRIER || (running && rolls()))
            localInputNow(now);
        gapNote(now);
        reading = false;
        const int r = stage ? bo_session_stage_create(S, now) : bo_session_loop_top(S, now);
        flushJournal(stage ? "stage constructor (waiting)" : "loop top (waiting)");
        noteState();
        ++n;
        if (r == BO_RUN)
            break;
        if ((int)(ppw_time_ms() - noteAt) >= 0) {
            sprintf(line, "still holding at %s after %u ms", phaseName(S->phase), (u32)(now - t0) / 1000);
            if (running)
                logLine(line);
            else
                crumb(line);
            peerLine("  peer");
            noteAt += 5000;
            writeLogsIfStuck((u32)(now - t0) / 1000);
        }
        // a timed start (the start barrier, the joiner's countdown_at) and the running match's
        // inputs are polled by the tick; but not while the game loads a file: with the network asked
        // without a pause, a Wii does not get to read its card (Zelda's files were not there after 10 s)
        if (reading && running && nowUs() - t0 < 50000)  // (files read ahead are there after a few of these)
            ((void (*)(long long))0x801E1A80)(TICKS_PER_MS);  // OSSleepTicks: the threads below ours read the card
        else if (reading || !(S->phase == BO_PH_START_BARRIER || S->phase == BO_PH_RUNNING ||
              (S->phase == BO_PH_BARRIER && S->has_countdown_at)))
            VIWaitForRetrace();
    }
    const u32 held = (u32)(nowUs() - t0);  // us (wraps after 71 minutes)
    if (!running || (held >= 33367 && ++longHolds <= 40)) {  // at most 40 a match: the log is 64 KB
        sprintf(line, "held the game %u ms (%u polls), from %s to %s, game frame %u", held / 1000, n,
                phaseName(startPhase), phaseName(S->phase), gameFrame());
        if (running)
            logLine(line);
        else
            crumb(line);
    }
    if (host && host->paceOnce)
        host->paceOnce();
}

// ---- the lobby glue

bool picksStage(const BoLobby& lb) { return conf->direct && ((lb.pickers >> S->local_slot) & 1); }

// Our lock-in for the lobby's next game from the CSS records (and the stage select's pick)
bool lockIn(u16 stage, u16 asl)
{
    BoLobby lb;
    bo_session_lobby(S, &lb);
    BoLock l;
    unsigned port, pad;
    char line[200];
    const char* why = lobbyCssLock(localPad, lb.game, stage, &l, &port, &pad);
    if (why) {
        sprintf(line, "lobby: no lock-in for game %u: %s", lb.game, why);
        logLine(line);
        return false;
    }
#ifdef PPS3_DEBUG
    if (conf->testFighter)
        l.kind = (u8)conf->testFighter;
#endif
    l.asl = asl;
    localPad = pad & 7;  // the session reads our player's input from the controller they played the CSS with
    S->cfg.local_pad = (uint8_t)localPad;
    sprintf(line, "lobby: locked in for game %u from CSS port %u (controller %u): char %x costume %x, stage %x asl %x",
            lb.game, port + 1, localPad, l.kind, l.costume, l.stage, l.asl);
    logLine(line);
    bo_session_set_lock(S, &l);
    return true;
}

// Every loop top: the CSS left for the stage select locks in (a picker's stage to come), back on
// the CSS it unlocks while the game's setup is not decided, and the player's rules come back.
void lobbyStep()
{
    const int sc = lobbyScene();
    if (sc == lastScene)
        return;
    BoLobby lb;
    bo_session_lobby(S, &lb);
    if ((sc == LOBBY_CSS || sc == LOBBY_AWAY) && built) {
        logLine(lobbyRestore() ? "lobby: the player's rules, Code Menu and runback switches restored"
                               : "lobby: nothing saved to restore");
        built = false;
    }
    if (sc == LOBBY_CSS && !lb.setup && S->lock.ready) {
        BoLock u;
        memset(&u, 0, sizeof(u));
        u.css = u.kind = 0xFF;
        u.stage = BO_NO_STAGE;
        u.team = BO_NO_TEAM;
        bo_session_set_lock(S, &u);
    } else if (sc == LOBBY_SSS && lastScene == LOBBY_CSS && !lb.setup) {
        lockIn(picksStage(lb) ? BO_STAGE_PENDING : BO_NO_STAGE, 0);
    }
    lastScene = sc;
}

// The log goes to the card only outside matches and away from a scene change, at most every 3 s.
void maybeWriteLog()
{
    if (!logDirty || ppw_time_ms() - lastLogWrite < 3000)
        return;
    const BoMem* m = &S->env.mem;
    if (bo_scene_melee(m) || bo_next_scene_melee(m) || bo_waiting_room(m))
        return;
    writeLogs();
}

}  // namespace

// ---- called by netprobe.cpp

bool sessionStart(const SessionConfig* c, const PpwHost* h, char* why)
{
    host = h;
    conf = c;
    uint32_t peerIp = 0;
    u32 peerPort = 0;
    if (c->peer[0]) {
        char ip[24];
        u32 i = 0;
        while (c->peer[i] && c->peer[i] != ':' && i < sizeof(ip) - 1) {
            ip[i] = c->peer[i];
            ++i;
        }
        ip[i] = 0;
        for (u32 j = i + 1; c->peer[i] == ':' && c->peer[j] >= '0' && c->peer[j] <= '9'; ++j)
            peerPort = peerPort * 10 + (u32)(c->peer[j] - '0');
        if (ppw_resolve(ip, &peerIp) != 0 || peerPort == 0 || peerPort > 65535) {
            sprintf(why, "peer must be a dotted address and a port, like 192.168.1.10:43210 (got %s)", c->peer);
            return false;
        }
    }
    if (!c->host && !peerIp) {
        sprintf(why, "a joiner needs the host's address: \"peer\": \"a.b.c.d:port\"");
        return false;
    }
    if (ppw_sock_open((uint16_t)c->localPort) != 0) {
        sprintf(why, "could not open the socket on local port %u", c->localPort);
        return false;
    }
    ppw_fast_reset();
#ifdef PPS3_TESTLINK
    const u32 heldBytes = c->testLatencyMs || c->testJitterMs || c->testLossPct || c->testSpikeMs ? HELD_MAX * sizeof(Held) : 0;
#else
    const u32 heldBytes = 0;
#endif
    const u32 need = sizeof(BoSession) + SCRATCH_WORDS * 4 + LOG_SIZE + JOURNAL_MAX * sizeof(JEntry) + heldBytes + 5 * 32;
    const u32 freeBefore = HEAP_MAX_FREE(HEAP_NETWORK);
#ifdef PPW_MEMTEST
    static void* extra;
    char mline[160];
    if (!extra) {
        extra = HEAP_ALLOC(HEAP_NETWORK, MEMTEST_RUNTIME);
        sprintf(mline, "memory test: pad %u bytes (first %u), runtime %u bytes %s; largest free block %u before, %u after",
                (u32)PPW_MEMTEST_PAD, (u32)memtestPad[0], MEMTEST_RUNTIME, extra ? "taken" : "NOT TAKEN", freeBefore,
                HEAP_MAX_FREE(HEAP_NETWORK));
        logLine(mline);
    }
#endif
    // One block for the boot: PPOnline's searches start a session each (sessionStop in between).
    static u8* block;
    if (!block)
        block = (u8*)HEAP_ALLOC(HEAP_NETWORK, need);
    if (!block) {
        sprintf(why, "no room for the session's %u bytes in the Network heap (largest free block %u)", need, freeBefore);
        return false;
    }
    memset(block, 0, need);
    S = 0;
    logLen = logDropped = 0;
    jCount = jOver = jRefused = 0;
    lastPhase = -2;
    lastPeerFlags = 0xFFFFFFFF;
    lastHaveSeed = 0;
    lastScene = -1;
    built = false;
    syncSends = received = longHolds = 0;
    resetPerMatch();
    for (int i = 0; i < 8; ++i)
        maxGap[i] = 0;
    u8* p = (u8*)(((u32)block + 31) & ~31u);
    logBuf = LOG_SIZE ? (char*)p : 0;
    p += LOG_SIZE;
    S = (BoSession*)p;
    p += (sizeof(BoSession) + 31) & ~31u;
    scratch = (u32*)p;
    p += SCRATCH_WORDS * 4;
    journal = JOURNAL_MAX ? (JEntry*)p : 0;
#ifdef PPS3_TESTLINK
    p += (JOURNAL_MAX * sizeof(JEntry) + 31) & ~31u;
    held = heldBytes ? (Held*)p : 0;
    heldHead = heldCount = heldFull = 0;
#endif

    char line[400];
    char delayText[12];
    if (c->delay == DELAY_AUTO)
        sprintf(delayText, "auto");
    else
        sprintf(delayText, "%u", c->delay);
    sprintf(line, "PPS3 session log. Direct session as %s, local port %u, peer %s, pad %u, input delay %s%s",
            c->host ? "host" : "joiner", ppw_sock_port(), c->peer[0] ? c->peer : "(whoever sends first)", c->pad,
            delayText, c->testInput ? ", our player plays generated test input" : "");
    logLine(line);
#ifdef PPS3_TESTLINK
    if (heldBytes) {
        sprintf(line, "test latency: every datagram held %u ms each way, up to %u ms longer, %u%% of ours lost; none through for %u ms every %u ms",
                c->testLatencyMs, c->testJitterMs, c->testLossPct, c->testSpikeMs, c->testSpikeEveryMs);
        logLine(line);
    }
#endif
    sprintf(line, "memory: session %u + scratch %u + log %u + journal %u bytes = %u from the Network heap at %08x "
                  "(largest free block %u before, %u after)",
            (u32)sizeof(BoSession), SCRATCH_WORDS * 4, LOG_SIZE, JOURNAL_MAX * (u32)sizeof(JEntry), need, (u32)block, freeBefore,
            HEAP_MAX_FREE(HEAP_NETWORK));
    crumb(line);

    BoSessionConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.host = c->host ? 1 : 0;
    cfg.peer_ip = peerIp;
    cfg.peer_port = (uint16_t)peerPort;
    cfg.name = c->name;
    cfg.game_id = "RSBE01";
    cfg.session_seed = ppw_random();
    cfg.control_id = ppw_random();
    cfg.gekko_magic = (uint16_t)(ppw_random() % 0xFFFF + 1);
    cfg.input_delay = c->delay == DELAY_AUTO ? -1 : (int)c->delay;
    cfg.test_stage = (uint16_t)c->testStage;
    cfg.test_local_delay = (int8_t)(c->testLocalDelay + 1);
    cfg.no_lead = c->noLead ? 1 : 0;
#ifdef PPS3_TESTLINK
    cfg.no_step_games = c->testNoStep;
#endif
    cfg.test_lead = (int8_t)c->testLead;
    cfg.local_pad = (uint8_t)(c->pad & 7);
    cfg.advertise_sp = 0;  // peers send us 1200-byte pieces
    // Set the screen byte to 16:9 (0xC0) at each match start, as upstream's PinScreenSetting does
    // (GS:1188, no camera call). The planned refusal unless the byte is already 0xC0 could never pass:
    // under P+ 3.2.1 a 16:9 Wii and Dolphin both give 0x40 (pps1 wii_run3, dolphin_run1, 2026-12-20).
    cfg.pin_screen = 1;
    cfg.never_heard_us = c->waitSeconds > 3600 ? 3600000000u : c->waitSeconds * 1000000u;
    cfg.stages = c->stages;
    cfg.num_stages = c->numStages;
    cfg.anyone_picks = c->anyonePicks ? 1 : 0;
    cfg.pick_from_stages = c->pickFromStages ? 1 : 0;
    cfg.alternate_stages = c->alternateStages ? 1 : 0;
    cfg.ranked = c->ranked ? 1 : 0;
    cfg.room_slot = (uint8_t)c->roomSlot;
    cfg.initial_pickers = (uint8_t)c->roomPickers;
    cfg.rollback = (uint8_t)c->rollback;
    cfg.patience_us = 8000;  // a drawn pass leaves about this much of a frame
    BoSessionEnv env;
    memset(&env, 0, sizeof(env));
    env.send = sendFn;
    env.io_wait = ioWaitFn;
    env.log = logFn;
    env.pin = pinFn;
    env.ctx = 0;
    env.mem.r.ptr = rptr;
    env.mem.r.ctx = 0;
    env.mem.r.session = c->ppoSession;  // 0: no PPOnline
    env.mem.w = wptr;
    env.scratch = scratch;
    env.scratch_words = SCRATCH_WORDS;
    env.decide = c->ranked ? ppo_serve_decide : 0;  // GameSetup (ppo_serve.c, ranked_setup.c)
    env.mirror = mirror_on() ? mirrorFn : 0;
    env.save = saveFn;
    env.load = loadFn;
    env.arm = armFn;
    env.loading = loadingFn;
    env.music = musicFn;
    env.to_refresh = toRefreshFn;
    if (bo_session_init(S, &cfg, &env, nowUs()) != 0) {
        sprintf(why, "bo_session_init refused the config");
        S = 0;
        return false;
    }
    sprintf(line, "session started: name %s, gekko magic %04x%s", c->name, cfg.gekko_magic,
            c->host ? "" : " (the seed comes from the host)");
    logLine(line);
    lastPollAt = 0;
    localPad = c->pad & 7;
    if (c->lobby) {
        sprintf(line, "lobby glue on: %s, %u stages (0: P+'s list)%s%s%s, rules %s, Code Menu defaults of %d value lines",
                c->direct ? "Direct" : "Unranked", c->numStages, c->anyonePicks ? ", anyone picks" : "",
                c->pickFromStages ? ", picks from the stages" : "", c->alternateStages ? ", alternate stages" : "",
                c->rules ? "from mm" : "P+'s competitive set", lobbyReadDefaults());
        logLine(line);
    }
    noteState();
    maybeWriteLog();
    return true;
}

// Has no frame run so far been a guess (preload.cpp)?
bool nothingGuessed() { return S && S->run.sure >= S->run.frame; }

void sessionLoopTop()
{
    if (!S)
        return;
    u64 now = nowUs();
    if (drawnFrom) {  // (20 ms at most: a frame that starts on time always draws)
        const u32 us = (u32)(now - drawnFrom);
        drawnUs = (drawnUs * 7 + (us < 20000 ? us : 20000)) / 8;
    }
    if (rolls()) {
        sndEndFrame();
        motorsAfterRerun();
    }
    gapNote(now);
    drain(now);
    if (rolls() && S->phase == BO_PH_RUNNING && now > S->due + 16683)
        drainAll();
    now = nowUs();
    if (conf->lobby)
        lobbyStep();
    localInputNow(now);
    if (drawn43 && !bo_scene_melee(&S->env.mem) && !bo_next_scene_melee(&S->env.mem))
        draw43(false);
    const int r = bo_session_loop_top(S, now);
#ifdef PPS3_TESTLINK
    static int seenFrame;
    if (rolls() && S->run.head != seenFrame) {
        seenFrame = S->run.head;
        if (seenFrame == 120)
            S->due += conf->testShiftMs * 1000u;
        if (llSinceRefresh() && (seenFrame == 60 || seenFrame == 119 || seenFrame == 121 || seenFrame % 600 == 180)) {
            char line[120];
            sprintf(line, "low latency: the TV refreshes %u us after frame %d is due",
                    16683 - (llSinceRefresh() + 60 * 16683 + (u32)(S->due - nowUs())) % 16683, seenFrame);
            crumb(line);
        }
    }
#endif
    flushJournal("loop top");
    noteState();
    if (r == BO_WAIT)
        waitLoop(false);
    // s->due is the next frame's time by now. A frame that would end long after it gives its picture up: our
    // input for the next one would reach the peer late.
    drawnFrom = 0;
    if (rolls())
        sndFrame(S->run.frame - 1, S->rerun, S->loose ? S->run.frame : S->run.sure);
    if (rolls() && (S->rerun || (long long)(nowUs() + drawnUs - S->due) > 8000)) {
        llDraw(false);
        undrawn += !S->rerun;
    } else {
        llFlush();
        if (rolls())
            drawnFrom = nowUs();
    }
    if (!readsFiles())
        preStep();
    // the countdown's copies are never used: they make room for the pages a match writes, before it starts
    if (S->phase == BO_PH_COUNTDOWN && snapOn()) {
        if (loadingFn(0))
            discReads = true;
        else
            discDone();
        if (gameFrame() % 4 == 0)
            snapCapture(0);
    }
#if defined(PPS3_DEBUG) || defined(PPS3_TESTLINK)
    // In Dolphin a page first written after a save has no copy, and a match's first frames write many, as do
    // those after the copies started anew: no guesses until they have theirs.
    if (rolls() && snapStats().mode != SNAP_FAULTS) {
        static u32 anew;
        if (anew != snapStats().anew) {
            anew = snapStats().anew;
            guessFrom = S->run.head + 30;
        }
        S->cfg.patience_us = S->run.head < guessFrom ? 500000 : 8000;
        if (S->run.head < guessFrom && S->run.sure >= S->run.frame)
            snapCapture(0);
    }
#endif
    rollbackEnd();
    maybeWriteLog();
}

void sessionStageCreate()
{
    if (!S)
        return;
    u64 now = nowUs();
    gapNote(now);
    drain(now);
    logLine("stage constructor");
    const int r = bo_session_stage_create(S, nowUs());
    flushJournal("stage constructor");
    noteState();
    if (r == BO_WAIT)
        waitLoop(true);
}

void sessionStageFileLoad()
{
    if (!S)
        return;
    bo_session_stage_file_load(S);
    flushJournal("stage file load");
}

void sessionPoll()
{
    if (!S)
        return;
    u64 now = nowUs();
    gapNote(now);
    drain(now);
    bo_session_poll(S, nowUs());
    noteState();
}

void sessionMatchEnded()
{
    if (!S)
        return;
    char line[560];
    sprintf(line, "the match scene ended at game frame %u (session phase %s)", gameFrame(), phaseName(S->phase));
    logLine(line);
    bo_session_end_match(S, "the match scene ended");
    if (!bo_next_scene_melee(&S->env.mem))
        draw43(false);
    rollbackEnd();
    flushJournal("match end");
    noteState();
    statsLine("after the match");
    {
        u32 a[4];
        ppw_wii_arena(a);
        sprintf(line, "memory after the match: online arena %u of %u bytes in use, peak %u, %u refused; Network heap "
                      "largest free block %u",
                a[0], a[2], a[1], a[3], HEAP_MAX_FREE(HEAP_NETWORK));
        crumb(line);
    }
    if (llMatchLine(line))
        crumb(line);
#ifdef PPS3_TESTLINK
    if (held) {
        sprintf(line, "test latency: %u datagrams went at once (queue full or over 320 bytes)", heldFull);
        logLine(line);
        heldFull = 0;
    }
#endif
    for (int i = 0; i < 8; ++i)
        maxGap[i] = 0;
    longHolds = 0;
    resetPerMatch();
}

BoSession* sessionHandle() { return S; }

// Leaves the session (PPOnline's CLEANUP_CONNECTION, a new search, the peer gone): bo_session_stop's
// leave to the peer, the log written, and the session forgotten (its block stays for the next one).
void sessionStop()
{
    if (!S)
        return;
    char line[300];
    bo_session_stop(S);
    sprintf(line, "session stopped in phase %s: %s", phaseName(lastPhase), S->error);
    logLine(line);
    noteState();
    statsLine("at the stop");
    logDirty = true;
    lastLogWrite = 0;
    maybeWriteLog();
    draw43(false);
    S = 0;
    rollbackEnd();
    ppw_fast_reset();
}

int sessionPhase() { return S ? S->phase : PPW_PH_NONE; }

// An Unranked match the glue set up plays without pause: START out of every pad (and P+'s hold off)
const unsigned char* sessionPads()
{
    const u8* p = S ? bo_session_pads(S) : 0;
    if (!p || !built || conf->direct)
        return p;
    memcpy(padsNoStart, p, sizeof(padsNoStart));
    lobbyNoPause(padsNoStart);
    return padsNoStart;
}

int sessionMatchInfo(unsigned seeds[3], unsigned* index)
{
    if (!S || !S->did_frame0)
        return 0;
    bo_match_seeds(S->session_seed, S->match_index, seeds);
    *index = S->match_index;
    return 1;
}

int sessionHolds(unsigned short out[4], unsigned* until)
{
    if (!S || !S->holds_valid)
        return 0;
    for (int i = 0; i < 4; ++i)
        out[i] = S->holds[i];
    *until = S->holds_until;
    return 1;
}

void lobbyLog(const char* line) { logLine(line); }

// PPS1's hook on sqVsMelee's setup, with the stage select's pick: lock in with it (a picker), hold
// until the host has decided the game's setup, write it into the game and set the match up on its
// stage. Without a setup (no lock-in, the session over) the match is set up as the menus left it.
int sessionVsSetup(int stageKind)
{
    if (!S || !conf->lobby)
        return stageKind;
    BoLobby lb;
    bo_session_lobby(S, &lb);
    char line[200];
    // The stage select leaves its pick at GameGlobal+0x14 +0x22 and calls the setup with 0 (seen
    // in Dolphin); PPOnline's own call passes the stage (online_match.cpp afterSelStage, setupMatch).
    u8* st = lobbyStageSel();
    if (!bo_valid_stage_kind((u32)stageKind) && st)
        stageKind = *(u16*)(st + 0x22);
#ifdef PPS3_TESTLINK
    if (conf->testStage)
        stageKind = conf->testStage;
#endif
    if (!lb.setup) {
        const bool picks = picksStage(lb);
        const bool valid = bo_valid_stage_kind((u32)stageKind) != 0;
        sprintf(line, "lobby: sqVsMelee's setup called with stage kind 0x%x (%s), picker %d", (u32)stageKind,
                valid ? "valid" : "not a stage kind", picks ? 1 : 0);
        crumb(line);
        if (!lockIn(picks && valid ? (u16)stageKind : BO_NO_STAGE, picks && valid ? lobbyPickAsl() : 0)) {
            logLine("lobby: the match is set up as the menus left it, without the session's setup");
            return stageKind;
        }
        sprintf(line, "lobby: holding sqVsMelee's setup for game %u until the host has decided it (peer locked in: %u)",
                lb.game, lb.remote_ready);
        crumb(line);
        const u32 t0 = ppw_time_ms();
        u32 noteAt = t0 + 5000;
        u32 bothSince = 0;  // when both players were first seen locked in with no setup yet
        for (;;) {
            const u32 tk = OSGetTick();
            do
                drain(nowUs());
            while (OSGetTick() - tk < 2 * TICKS_PER_MS);
            const u64 now = nowUs();
            gapNote(now);
            bo_session_poll(S, now);
            noteState();
            bo_session_lobby(S, &lb);
            if (lb.setup || S->phase == BO_PH_ENDED || S->phase == BO_PH_ERROR)
                break;
            // The host decides as soon as both are locked in; 15 s after that with no setup it never
            // will: give up, so the game shows the disconnect and goes back to the menu.
            if (!lb.remote_ready || !S->lock.ready)
                bothSince = 0;
            else if (!bothSince)
                bothSince = ppw_time_ms() | 1;
            else if (ppw_time_ms() - bothSince > 15000) {
                bo_session_give_up(S, "both players locked in, but the game's setup never came");
                noteState();
                break;
            }
            // The game is frozen while this holds: never longer than 90 s, even when a lock-in was
            // never heard (the peer's connection alive but its lobby stuck).
            if (ppw_time_ms() - t0 > 90000) {
                bo_session_give_up(S, "the game's setup never came (90 s)");
                noteState();
                break;
            }
            if ((int)(ppw_time_ms() - noteAt) >= 0) {
                sprintf(line, "lobby: still holding for game %u's setup after %u ms (peer locked in: %u)", lb.game,
                        ppw_time_ms() - t0, lb.remote_ready);
                crumb(line);
                peerLine("  peer");
                noteAt += 5000;
                writeLogsIfStuck(ppw_time_ms() - t0);
            }
            VIWaitForRetrace();
        }
        sprintf(line, "lobby: held %u ms: %s", ppw_time_ms() - t0, lb.setup ? "the setup is here" : "the session is over");
        crumb(line);
        if (!lb.setup)
            return stageKind;
    }
    lobbyApply(lb.setup, conf->rules, conf->direct);
    built = true;
    if (st)
        *(u16*)(st + 0x22) = lb.setup->stage;
    return lb.setup->stage;
}

void sessionVsSetupDone()
{
    if (S && built)
        lobbyAfterSetup(&S->setup);
}

const unsigned char* sessionPadLayout(int player) { return S && built ? lobbyPadLayout(player) : 0; }

#if defined(PPS3_TESTLINK) && !defined(PPS3_DEBUG)
void sessionKeepResult(const char* text, bool flush)
{
    OSReport("[PPS3] %s\n", text);
    keepResult(text);
    if (flush)
        writeResults();
}
#endif
