// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// PPWNET loader: the plugin P+ loads (Project+/pf/plugins/PPWNET.rel). It has to stay tiny: P+
// gives every plugin, and sy_core itself, one 64 KB heap (Syringe, id 0x3C, made by P+'s
// Source/Community/Syringe.asm), and the network code with its buffers didn't fit (P+ froze at
// boot). So this only hooks the top of the main loop; 20 s after boot (1200 passes) it reads the
// real code, Project+/pf/ppwnet/PPWNET_main.rel, into the game's Network heap, links it there as
// sy_core links plugins (gfModule::create), and from then on calls its step function each pass.
// What happened goes to Project+/ppwnet_loader.txt.
//
// Superseded for S3 by PPS1.rel (s1/source/s1.cpp), which carries this loader together with PPS1's
// hooks and the session's. Kept for the network tests without PPS1 (echo, cap, mm): it passes no
// host services, so the main module runs no session from here. Never install both plugins: they
// hook the same loop top.

typedef unsigned int u32;
typedef unsigned long size_t;

extern "C" {
void* FAFopen(const char* path, const char* mode);
int FAFread(void* buf, u32 size, u32 count, void* handle);
int FAFwrite(const void* buf, u32 size, u32 count, void* handle);
int FAFclose(void* handle);
int sprintf(char* out, const char* fmt, ...);
void OSReport(const char* fmt, ...);
extern char MOD_PATCH_DIR[0x18];  // "/Project+/"
}
#include "ppw_api.h"

class CoreApi {
public:
    virtual void syInlineHook(const u32 address, const void* replacement);
    virtual void syInlineHookRel(const u32 offset, const void* replacement, int moduleId);
};

namespace {

typedef void* (*AllocFn)(int heap, u32 size);
typedef void (*FreeFn)(void* p);
typedef void* (*GetHeapFn)(int heap);
typedef void* (*ModuleCreateFn)(void* heap, void* buffer, size_t size);
const AllocFn HEAP_ALLOC = (AllocFn)0x800249E4;         // gfHeapManager::alloc(HeapType, u32)
const FreeFn HEAP_FREE = (FreeFn)0x80024A4C;            // gfHeapManager::free
const GetHeapFn HEAP_GET = (GetHeapFn)0x800249CC;       // gfHeapManager::getHeap(HeapType)
const ModuleCreateFn MODULE_CREATE = (ModuleCreateFn)0x800264D8;  // gfModule::create(heap, buf, size)
const int HEAP_NETWORK = 6;
const u32 HOOK_LOOP_TOP = 0x800171B4;  // top of the main game loop (as PPS1)
const u32 MAX_MAIN = 256 * 1024;  // the file's read buffer (taken while linking, then freed)

typedef const PpwMain* (*MainPrologFn)(const PpwHost*);
typedef void (*StepFn)();

u32 frames;
StepFn mainStep;
bool tried;

void note(const char* text)
{
    char path[64];
    OSReport("[PPWNET] %s\n", text);
    sprintf(path, "%sppwnet_loader.txt", MOD_PATCH_DIR);
    void* f = FAFopen(path, "w");
    if (!f)
        return;
    u32 n = 0;
    while (text[n])
        n++;
    FAFwrite(text, 1, n, f);
    FAFclose(f);
}

void loadMain()
{
    char path[64], line[128];
    sprintf(path, "%spf/ppwnet/PPWNET_main.rel", MOD_PATCH_DIR);
    void* f = FAFopen(path, "r");
    if (!f) {
        note("loader: could not open pf/ppwnet/PPWNET_main.rel");
        return;
    }
    u32* buf = (u32*)HEAP_ALLOC(HEAP_NETWORK, MAX_MAIN);
    if (!buf) {
        FAFclose(f);
        note("loader: no room in the Network heap to read the main code");
        return;
    }
    int n = FAFread(buf, 1, MAX_MAIN, f);
    FAFclose(f);
    if (n <= 0x40 || (u32)n >= MAX_MAIN) {
        HEAP_FREE(buf);
        sprintf(line, "loader: read %d bytes of PPWNET_main.rel (expected 64 bytes to 256 KB)", n);
        note(line);
        return;
    }
    // gfModule::create copies the module into the heap and links it (OSLink), as for plugins.
    u32** module = (u32**)MODULE_CREATE(HEAP_GET(HEAP_NETWORK), buf, (size_t)n);
    HEAP_FREE(buf);
    if (!module || !*module) {
        note("loader: gfModule::create failed for PPWNET_main.rel");
        return;
    }
    // OSLink makes the header's prolog an address only if it linked the module (it refuses one whose
    // image is less aligned than the REL asks): never call into an unlinked file.
    u32 prologAt = (*module)[0x34 / 4];
    if (prologAt < (u32)*module || prologAt >= (u32)*module + (u32)n) {
        sprintf(line, "loader: the game did not link PPWNET_main.rel (prolog %08x, module %08x)", prologAt, (u32)*module);
        note(line);
        return;
    }
    MainPrologFn prolog = (MainPrologFn)prologAt;
    const PpwMain* api = prolog(0);
    mainStep = api && api->magic == PPW_API_MAGIC && api->version == PPW_API_VERSION ? api->step : 0;
    sprintf(line, "loader: PPWNET_main.rel (%d bytes) linked at %08x, step %08x\n", n, (u32)*module, (u32)mainStep);
    note(line);
}

// P+ v3.2.1's sy_core makes inline hook stubs that restore r0 and LR swapped (see s1.cpp).
__attribute__((noinline)) void fixStub(u32* ret)
{
    if (ret[0] == 0x80010008 && ret[1] == 0x7C0803A6 && ret[2] == 0x80010094) {
        ret[0] = 0x80010094;
        ret[2] = 0x80010008;
        for (u32 i = 0; i < 3; i += 2)
            asm volatile("dcbst 0, %0; sync; icbi 0, %0" ::"r"(&ret[i]) : "memory");
        asm volatile("sync; isync" ::: "memory");
    }
}

void onLoopTop()
{
    u32 cr, ctr, xer;
    asm volatile("mfcr %0; mfctr %1; mfxer %2" : "=r"(cr), "=r"(ctr), "=r"(xer)::"memory");
    fixStub((u32*)__builtin_return_address(0));
    if (mainStep)
        mainStep();
    else if (!tried && ++frames >= 1200) {
        tried = true;
        loadMain();
    }
    asm volatile("mtcrf 0xff, %0; mtctr %1; mtxer %2" ::"r"(cr), "r"(ctr), "r"(xer) : "memory");
}

struct PluginMeta {
    char name[20];
    char author[20];
    int version[3];
    int syVersion[3];
    void (*main)(CoreApi*);
};
const PluginMeta META = {"PPWNET", "pplus-wii-online", {0, 1, 2}, {0, 6, 0}, 0};

}  // namespace

extern "C" {
const PluginMeta* _prolog(CoreApi* api)
{
    api->syInlineHook(HOOK_LOOP_TOP, (void*)onLoopTop);
    return &META;
}
void _epilog() {}
void _unresolved() {}
}
