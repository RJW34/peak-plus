// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// ppo_backend.cpp: the PPOnline backend on the Wii. The PPOnline plugin (Brawl Online's
// game code, linked at boot by PPS1 from /Project+/pf/ppwnet/PPOnlineMain.rel) talks to "Dolphin"
// through the PPOM block in its .data (upstream game-code/PPOnline/include/ppom.h). On Brawl Online's
// Dolphin the other end is core/src/Online/GameBridge.cpp; here it is online/ppo_serve.c, called
// from our loop top. This file: GameBridge's Locate (767-840) on the game's module list, and the log
// (/Project+/ppo_log.txt, rewritten outside matches only, and OSReport "[PPO]").

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

extern "C" {
#include <string.h>
void* FAFopen(const char* path, const char* mode);
int FAFwrite(const void* buf, u32 size, u32 count, void* handle);
int FAFclose(void* handle);
int sprintf(char* out, const char* fmt, ...);
void OSReport(const char* fmt, ...);
extern char MOD_PATCH_DIR[0x18];  // "/Project+/"
}
#include "ppo_backend.h"
#include "snapshot.h"

namespace {

// ppom.h
const u32 MODULE_ID = 20560;    // PPOnline/Makefile RELID
const u32 MAGIC = 0x50504F4D;   // "PPOM"
const u16 MIN_VERSION = 12;     // OLDEST_CORE_VERSION: the oldest header a block carries
const u16 MAX_VERSION = 15;     // VERSION of the plugin online/ppo/build.sh builds (upstream 9e3d7a6)
const u32 HEADER_SIZE = 0x24;
const u32 H_VERSION = 4, H_SIZE = 6, H_MAILBOX_OFF = 8, H_MAILBOX_SIZE = 0xA, H_SESSION_OFF = 0xC,
          H_SESSION_SIZE = 0xE, H_LOCAL_OFF = 0x10, H_LOCAL_SIZE = 0x12;
const u32 MAILBOX_SIZE = 0x410;
const u32 L_ASPECT = 0xF4, L_STANDARD = 0x1A1;
// 4:3 times the video mode's scale (gfCameraManager +0x73C: 686/704, PAL 682/704 or 0.96875), as a float's bits: the
// cameras' 16:9 has the same scale in it, so the ratio is 3/4.
const u32 ASPECT = 0x3FA64D93u, ASPECT_PAL = 0x3FA55555u, SCALE_PAL = 0x3F780000u;

PpoBlock block;
bool started;

// MEM1, and MEM2 below IOS's part.
bool ram(u32 a, u32 n) { return (a >= 0x80000000 && a + n <= 0x81800000) || (a >= 0x90000000 && a + n <= 0x93600000); }
u32 rd32(u32 a) { return *(volatile u32*)a; }
u16 rd16(u32 a) { return *(volatile u16*)a; }

bool inMatch()
{
    u32 mgr = rd32(0x805A0060);  // gfSceneManager
    if (!ram(mgr, 8))
        return false;
    u32 scene = rd32(mgr + 4);
    if (!ram(scene, 4))
        return false;
    u32 n = rd32(scene);
    return ram(n, 8) && memcmp((const void*)n, "scMelee", 8) == 0;
}

// The log: OSReport each line, and the whole log rewritten on the card outside matches (Unranked's
// waiting room is a match: its lines wait for the next write). 6 KB, started over when full.
char logText[6144];
u32 logLen;
bool logDirty;
void writeLog()
{
    if (!logDirty || inMatch())
        return;
    char path[64];
    sprintf(path, "%sppo_log.txt", MOD_PATCH_DIR);
    void* f = FAFopen(path, "w");
    if (!f)
        return;
    FAFwrite(logText, 1, logLen, f);
    FAFclose(f);
    logDirty = false;
}

void logLine(void*, const char* text)
{
    OSReport("[PPO] %s\n", text);
    u32 n = strlen(text);
    if (n > sizeof(logText) - 64)
        n = sizeof(logText) - 64;
    if (logLen + n + 2 > sizeof(logText)) {
        // keep the newer half (from a line start): the lines before a problem are the ones that matter
        u32 cut = logLen / 2;
        while (cut < logLen && logText[cut - 1] != '\n')
            cut++;
        memmove(logText, logText + cut, logLen - cut);
        logLen -= cut;
    }
    memcpy(logText + logLen, text, n);
    logLen += n;
    logText[logLen++] = '\n';
    logDirty = true;
    writeLog();
}

}  // namespace

bool ppoFind()
{
    // GameBridge Locate: the OS module list (head at 0x800030C8; OSModuleInfo id +0, next +4,
    // section count +0xC, section table +0x10 of {offset | executable bit, size}), our id, then a
    // header with our magic in one of its data sections. The first one found is the newest.
    u32 module = rd32(0x800030C8);
    for (int n = 0; module && n < 64; n++) {
        if (!ram(module, 0x40))
            return false;
        if (rd32(module) == MODULE_ID) {
            const u32 count = rd32(module + 0xC), sections = rd32(module + 0x10);
            if (!count || count > 32 || !ram(sections, count * 8))
                return false;
            for (u32 s = 0; s < count; s++) {
                const u32 offset = rd32(sections + 8 * s), size = rd32(sections + 8 * s + 4);
                if (!offset || (offset & 1) || size < HEADER_SIZE + MAILBOX_SIZE || !ram(offset, size))
                    continue;
                for (u32 a = offset; a + HEADER_SIZE <= offset + size; a += 4) {
                    const u16 version = rd16(a + H_VERSION);
                    if (rd32(a) != MAGIC || version < MIN_VERSION || version > MAX_VERSION)
                        continue;
                    const u32 blockSize = rd16(a + H_SIZE), mbOff = rd16(a + H_MAILBOX_OFF);
                    const u32 sOff = rd16(a + H_SESSION_OFF), sSize = rd16(a + H_SESSION_SIZE);
                    const u32 lOff = rd16(a + H_LOCAL_OFF), lSize = rd16(a + H_LOCAL_SIZE);
                    if (mbOff < HEADER_SIZE || rd16(a + H_MAILBOX_SIZE) != MAILBOX_SIZE ||
                        mbOff + MAILBOX_SIZE > blockSize || sOff + sSize > blockSize || lOff + lSize > blockSize ||
                        a + blockSize > offset + size)
                        continue;
                    block.mailbox = (u8*)(a + mbOff);
                    block.local = lSize ? (u8*)(a + lOff) : 0;
                    block.local_size = lSize;
                    block.session = sSize ? (u8*)(a + sOff) : 0;
                    block.session_size = sSize;
                    block.version = version;
                    snapHole[0] = a + mbOff;
                    snapHole[1] = a + (lSize ? lOff + lSize : mbOff + MAILBOX_SIZE);
                    return true;
                }
            }
            return false;
        }
        module = rd32(module + 4);
    }
    return false;
}

void ppoStart(const PpoAccount* account, const PpoEnv* sessionOps)
{
    char line[200];
    PpoEnv env = *sessionOps;
    env.log = logLine;
    started = block.mailbox != 0;
    sprintf(line, "PPOnline found: PPOM v%u, mailbox at %08x (posted %u, read %u), LOCAL at %08x, SESSION at %08x. "
                  "Stage 3 backend: search, connect, lock-in, MATCH_READY, the match by the session",
            block.version, (u32)block.mailbox, block.mailbox ? rd32((u32)block.mailbox) : 0,
            block.mailbox ? rd32((u32)block.mailbox + 4) : 0, (u32)block.local, (u32)block.session);
    logLine(0, line);
    if (started)
        ppo_serve_init(&block, account, &env);
}

void ppoStep()
{
    if (!started)
        return;
    ppo_serve_step();
    writeLog();  // lines held back during a match (the waiting room)
}

unsigned ppoSessionBlock() { return started ? (unsigned)block.session : 0; }

void ppoStandard(bool on)
{
    if (!started || block.version < 15 || block.local_size <= L_STANDARD)
        return;
    const u32 cameras = rd32(0x8059FFC0);  // gfCameraManager
    *(volatile u32*)(block.local + L_ASPECT) = !on ? 0 : ram(cameras, 0x740) && rd32(cameras + 0x73C) == SCALE_PAL ? ASPECT_PAL : ASPECT;
    block.local[L_STANDARD] = on;
}
