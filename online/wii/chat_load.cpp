// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// chat_load.cpp (main module): links the chat module, /Project+/pf/ppwnet/PPWCHAT.rel
// (online/wii/chat_wii.cpp), into the Network heap as PPS1 links this
// module (s1.cpp loadMain: gfModule::create, then its _prolog only if OSLink linked it), and starts
// its chat member with the card's identity, /Project+/chat-identity.key (64 hex digits, written by
// tools/install_account.ps1). The table it returns goes to ppo_serve.c (PpoEnv.chat), which uses it only
// on an mm that is not Brawl Online's. The file is read into the MenuInstance heap (where sy_core
// reads plugins), else the Network heap, and freed once linked; the module stays for the session.

typedef unsigned int u32;

extern "C" {
#include <string.h>
#include "../chat/chat_api.h"
#include "../online.h"
#include "../ppw_net.h"
void* FAFopen(const char* path, const char* mode);
int FAFread(void* buf, u32 size, u32 count, void* handle);
int FAFclose(void* handle);
int sprintf(char* out, const char* fmt, ...);
u32 OSGetTick(void);
extern char MOD_PATCH_DIR[0x18];  // "/Project+/"
}
#include "chat_load.h"

namespace {

typedef void* (*AllocFn)(int heap, u32 size);
typedef void (*FreeFn)(void* p);
typedef void* (*GetHeapFn)(int heap);
typedef void* (*ModuleCreateFn)(void* heap, void* buffer, u32 size);
typedef long long (*GetTimeFn)();
const AllocFn HEAP_ALLOC = (AllocFn)0x800249E4;                   // gfHeapManager::alloc(HeapType, u32)
const FreeFn HEAP_FREE = (FreeFn)0x80024A4C;                      // gfHeapManager::free
const GetHeapFn HEAP_GET = (GetHeapFn)0x800249CC;                 // gfHeapManager::getHeap(HeapType)
const ModuleCreateFn MODULE_CREATE = (ModuleCreateFn)0x800264D8;  // gfModule::create(heap, buf, size)
const GetTimeFn OS_GET_TIME = (GetTimeFn)0x801E1B34;              // OSGetTime
const int HEAP_NETWORK = 6, HEAP_MENU_INSTANCE = 0x2A;
const u32 REL_ID = 21302;               // online/wii/build.sh
const u32 FILE_MAX = 128 * 1024;        // PPWCHAT.rel is about 92 KB

typedef const PpwChat* (*ChatPrologFn)(const PpwChatHost*);
const PpwChatHost HOST = {PPW_CHAT_MAGIC, PPW_CHAT_VERSION, online_send, ppw_log, ppw_time_ms};

}  // namespace

const PpwChat* chatLoad(const char* uid)
{
    char path[64], line[220];
    static char key[257] __attribute__((aligned(32)));
    sprintf(path, "%schat-identity.key", MOD_PATCH_DIR);
    void* f = FAFopen(path, "r");
    int keyLen = f ? FAFread(key, 1, sizeof(key) - 1, f) : -1;
    if (f)
        FAFclose(f);
    if (keyLen <= 0) {
        ppw_log("chat: off: no /Project+/chat-identity.key (tools/install_account.ps1 writes it)");
        return 0;
    }
    sprintf(path, "%spf/ppwnet/PPWCHAT.rel", MOD_PATCH_DIR);
    f = FAFopen(path, "r");
    if (!f) {
        memset(key, 0, sizeof(key));
        ppw_log("chat: off: no /Project+/pf/ppwnet/PPWCHAT.rel");
        return 0;
    }
    u32* buf = (u32*)HEAP_ALLOC(HEAP_MENU_INSTANCE, FILE_MAX);
    if (!buf)
        buf = (u32*)HEAP_ALLOC(HEAP_NETWORK, FILE_MAX);
    int n = buf ? FAFread(buf, 1, FILE_MAX, f) : -1;
    FAFclose(f);
    const PpwChat* api = 0;
    const char* no = 0;
    u32 at = 0;
    if (!buf)
        no = "no room to read it";
    else if (n <= 0x4C || (u32)n >= FILE_MAX || buf[0] != REL_ID)
        no = "is not a whole PPWCHAT.rel";
    else {
        u32** module = (u32**)MODULE_CREATE(HEAP_GET(HEAP_NETWORK), buf, (u32)n);
        // OSLink makes the header's prolog an address only if it linked the module: never call into
        // an unlinked file (s1.cpp loadMain's check).
        at = module && *module ? (u32)*module : 0;
        const u32 prolog = at ? (*module)[0x34 / 4] : 0;
        if (!at)
            no = "was refused by gfModule::create";
        else if (prolog < at || prolog >= at + (u32)n)
            no = "was not linked by the game";
        else if (!(api = ((ChatPrologFn)prolog)(&HOST)) || api->magic != PPW_CHAT_MAGIC || api->version < PPW_CHAT_VERSION)
            no = "is not the version this module calls (install the PPWNET_main.rel and PPWCHAT.rel of one build)";
    }
    if (buf)
        HEAP_FREE(buf);
    if (!no) {
        // Group keys and nonces: the identity seed and this moment (chat_member.c init).
        struct {
            long long time;
            u32 tick, random[4], stack;
        } entropy;
        entropy.time = OS_GET_TIME();
        entropy.tick = OSGetTick();
        for (int i = 0; i < 4; i++)
            entropy.random[i] = ppw_random();
        entropy.stack = (u32)&entropy;
        if (api->init(key, (u32)keyLen, uid, &entropy, sizeof(entropy)) != 0)
            no = "could not start: chat-identity.key is not 64 hex digits, or the account has no uid";
    }
    memset(key, 0, sizeof(key));
    if (no) {
        sprintf(line, "chat: off: PPWCHAT.rel (%d bytes) %s", n, no);
        ppw_log(line);
        return 0;
    }
    sprintf(line, "chat: PPWCHAT.rel (%d bytes) linked at %08x; chat key %.16s...", n, at, api->key_hex());
    ppw_log(line);
    return api;
}
