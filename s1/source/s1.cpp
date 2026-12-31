// S1: does a real Wii stay in sync with Dolphin running Project+?
//
// A Syriinge plugin. Install it as /Project+/pf/plugins/PPS1.rel and play a match. It:
//   1. seeds the game's three RNGs to fixed values when a match scene starts (scMelee::start), when
//      the stage is constructed (it shuffles the fighters' start points with g_mtRand) and when the
//      match's frame counter resets to 1, as Brawl Online's gameplay session does
//      (core/src/Rollback/GameplaySession.cpp, ApplyMatchStart; docs/gameplay-rollback-status.md
//      on the stage constructor);
//   2. drives every human port with generated input that depends only on the match index, the port
//      and the game frame, pinned to the game frame the way Brawl Online does it
//      (core/src/Rollback/GameplayRollback.cpp, PadsOnLoopTop + GprbPadThreadLoopHook): the slots
//      are written at the loop top and after every pad-thread update, and bit 0x08 of
//      gfPadSystem+0x34 is cleared so the game takes its pads from the slots, not the pad
//      thread's asynchronous queue;
//   3. makes every loop pass run exactly one logic step (Brawl Online's GprbPacingElapsedHook and
//      GprbPacingStepsHook: r20 = 1 and the pacing accumulator = rate): a machine that falls behind
//      slows down instead of skipping frames with stale input;
//   4. at the match scene's start does what Brawl Online's ApplyMatchStart does there without a
//      peer, except the 16:9 screen pin (recorded instead: see onSceneStartBody),
//      a random substage pinned (PinSubstage), the task id counter at 0x10000 with live task ids
//      moved out of its way (MoveTaskIdsOutOf); stage modules read a fixed clock (PPOnline's
//      stage_clock.cpp), and from the frame the session would start at, the loop top waits for
//      file and sound loads and music streams being prepared (RunIoWait), so a load ends between
//      the same two frames everywhere;
//   5. records each game frame Brawl Online's desync checksum (FrameChecksum) and its own hash of
//      the same fields (the fighters' state, the RNGs and the frame: ReadFighterFields), with a
//      full row every SNAP_EVERY frames;
//   6. writes it all to /Project+/pps1_mNN.bin when the match scene ends (NN = matches since boot),
//      and /Project+/pps1_boot.txt after the first match.
// tools/s1_compare.py compares two of those files (Wii and Dolphin).
//
// Since 0.3 (S3) this plugin also carries the network loader: 2 s
// after boot it links /Project+/pf/ppwnet/PPWNET_main.rel (online/wii) into the Network heap and
// calls it from these hooks through the table in online/wii/ppw_api.h, so PPS1 and the network
// module are one install with one loop-top hook. What the module does depends on
// /Project+/ppw_net.json:
//   - record mode (only with "mode": "record"; since 2026-12-21 a missing config or PPOnline no longer
//     means record mode, and offline matches are left alone): exactly PPS1 v5, as
//     above; the module (if loaded) starts no network;
//   - session mode ("role": "host" or "joiner"): the module's Brawl Online session (bo_session) does
//     the match start at the loop top before the scene change (seeds from the session seed, the
//     joiner's copy of the host's init block, the substage, the serial counter, the task ids), the
//     barrier at frame 1 (setup hash, the host's sync block and task order), the countdown's pads for
//     every port (the barrier's holds), the last countdown frame's load wait and the start barrier,
//     holding the game at the loop top while it waits. PPS1 then does not seed anything itself (no
//     match start at scMelee::start, no second seeding at frame 1, the stage constructor goes to the
//     session), still paces one step per pass, and from frame 120 drives the human ports with its
//     generated input (the barrier's held buttons added up to "holds_until", as Brawl Online's
//     HoldsAfterCountdown) and records every frame as above: two machines that played one session
//     give two files tools/s1_compare.py can compare (design 6.x, test mode). The load waits from frame
//     119 keep the network going and start again at the next loop top after 600 retraces.
//
// Since PPOnline stage 1 PPS1 also links Brawl Online's PPOnline plugin at
// boot when /Project+/pf/ppwnet/PPOnlineMain.rel is there (ppo::load, near the end), and then leaves
// PPOnline the hooks it owns (OSGetTime, the pad config setter, the snapshot) and does not install the
// offline Versus CSS's lobby glue hooks (sqVsMelee's setup, the one-player CSS check). The main
// module serves PPOnline's PPOM mailbox (online/wii/ppo_backend.cpp). Without the file: as before.
//
// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34. Approach and addresses follow Brawl Online (github.com/sarahkittyy/
// brawlonline.net); see NOTICE.
//
// Addresses are NTSC-U Rev 1 (RSBE01), from Brawl Online's core and game code (commit 9e3d7a6742,
// upstream.lock). Every pointer read from game memory is range checked: a bad read on a real Wii is
// a crash.
//
// Not done here, unlike Brawl Online's session: what needs a peer
// (the host's init block and sync block, the joiner's task relink); the substage pin at the stage
// file's load (P+'s own hook branches from that instruction); the
// countdown's held buttons (PPS1 drives every frame); the controller layouts and Code Menu are
// compared or left to the tester, not written.

#ifndef PPS1_PATCH  // the release's patch number (s1/build.sh)
#define PPS1_PATCH 0
#endif

typedef unsigned int u32;
typedef int s32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef signed char s8;

extern "C" {
void* FAFopen(const char* path, const char* mode);
int FAFwrite(const void* buf, u32 size, u32 count, void* handle);
int FAFclose(void* handle);
void OSReport(const char* fmt, ...);
int sprintf(char* out, const char* fmt, ...);
extern char MOD_PATCH_DIR[0x18];  // P+'s mod folder, "/Project+/" (what sy_core loads plugins from)
int FAFread(void* buf, u32 size, u32 count, void* handle);
u32 OSGetTick();
void OSSleepTicks(long long ticks);
void ICInvalidateRange(void* p, u32 n);
}
#include "../../online/wii/ppw_api.h"
#include "../../online/update_slots.h"
#include "../../online/crypto/sha256.h"

// Syriinge's CoreApi: only the vtable order matters (lib/Syriinge/include/sy_core.h).
typedef void (*ModuleLoadCB)(void* info);  // gfModuleInfo*
class CoreApi {
public:
    virtual void syInlineHook(const u32 address, const void* replacement);
    virtual void syInlineHookRel(const u32 offset, const void* replacement, int moduleId);
    virtual void sySimpleHook(const u32 address, const void* replacement);
    virtual void sySimpleHookRel(const u32 offset, const void* replacement, int moduleId);
    virtual void syReplaceFunc(const u32 address, const void* replacement, void** original);
    virtual void syReplaceFuncRel(const u32 offset, const void* replacement, void** original, int moduleId);
    virtual void moduleLoadEventSubscribe(ModuleLoadCB cb);
};

// The stage clock (hkGetTime's assembly reads these, hence C names).
extern "C" {
u32 pps1_clockStart = 0, pps1_clockEnd = 0;  // the code of the stage module loaded last, [start, end)
u8 pps1_clockOn = 1;                         // always: a stage can be built before scMelee::start, and
                                             // only stage modules read the fixed time
u32 pps1_clockReads = 0;                     // times a stage module got the fixed time
void* pps1_origGetTime = 0;
extern u8 pps1_cssOneEntry;  // hookCssEntries' gate
}
namespace ppo {
extern char note[1280];  // the PPOnline loader's result (below), written out at the first loop top
void crumb(const char* step);  // a boot breadcrumb on the card (ppo_loader.txt)
extern bool loaded;     // PPOnline linked at boot: its matches are the session's or its own
// The release this boot runs (ppo::chooseSlot): its folder under
// /Project+/ ("pf/ppwnet/" for the hand-installed files, "pf/ppwnet/slotN/" for an update), and for a
// slot the main module's and the updater's sizes and SHA-256s that loadMain and tryUpdater check
// the buffers they read against. boot: boot.txt as chooseSlot wrote it (confirmStep marks it).
extern char dir[24];
extern int slot;
extern u32 mainSize, updSize;
extern u8 mainSha[32], updSha[32];
extern UpdBoot boot;
}

namespace {

// ---- game addresses ----
const u32 GAME_FRAME_COUNTER = 0x901812A0 + 4;  // g_GameFrame.frameCounter: reset to 1 at the match's start
const u32 GAME_FRAME_PERSISTENT = 0x901812A0 + 0x14;  // g_GameFrame.persistentFrameCounter
const u32 MTRAND_DEFAULT_SEED = 0x805A00BC;
const u32 MTRAND_OTHER_SEED = 0x805A0424;
const u32 LIBC_RAND_NEXT = 0x8059FF58;
const u32 OBJECT_SERIAL_COUNTER = 0x8059C668;
const u32 GAME_GLOBAL_PTR = 0x805A00E0;
const u32 SCENE_MANAGER_PTR = 0x805A0060;  // gfSceneManager* (GameplayRollback.h)
const u32 GG_MODE_MELEE = 0x08;
const u32 GG_SET_RULE = 0x1C;
const u32 GG_RECORD = 0x24;
const u32 RECORD_SCREEN = 0x810 + 0x28;  // 0xC0 bits: 16:9 / 4:3 (GameplaySession.cpp PinScreenSetting)
const u32 MODE_MELEE_SIZE = 0x320;
const u32 PAD_SYSTEM_PTR = 0x805A0040;   // gfPadSystem*
const u32 PAD_SYS_FLAGS = 0x34;          // bit 0x08: updateGame takes the game pads from the queue
const u32 PAD_STATUS = 0x805BAD00;
const u32 PAD_STRIDE = 0x40;
const u32 PAD_CONFIG = 0x805B7480;
const u32 FT_ENTRIES_PTR = 0x80624780;  // -> ftEntry[9], stride 0x244
const u32 FT_ENTRY_COUNT = 0x80624784;

const u32 HOOK_LOOP_TOP = 0x800171B4;    // top of the main game loop (li r25,1)
const u32 HOOK_PAD_THREAD = 0x8002BA84;  // pad thread, after updateLow and P+'s post-processing
const u32 HOOK_PACING_1 = 0x800172D0;    // mainLoop: before consumeFrameCounter(r20)
const u32 HOOK_PACING_2 = 0x8001730C;    // mainLoop: before the accumulator update
const u32 SCENE_START_OFF = 0x16218;     // sora_scene: scMelee::start (Brawlback's StartSceneMelee)
const u32 SCENE_EXIT_OFF = 0x1BBE8;      // sora_scene: scMelee::exit (Brawlback's ExitSceneMelee)
const int MODULE_SORA_SCENE = 1;
const u32 CSS_LOADER_OFF = 0xD260;       // sora_scene: scSelctCharacter::process's `lwz r3,0x414(r3)` (hookCssUnstarted)
const u32 STAGE_CTOR_OFF = 0x238BDC;     // sora_melee: __ct__7stMelee (0x809435F0, Brawl Online's GprbStageCreateHook)
// sora_scene: sqVsMelee's match setup, fn(seq, stageKind) at 0x806DCE94 (Brawl Online's VS_SETUP,
// online_match.cpp:183; its comment's "text+0x218E40" is a slip: 0x806F882C = text+0x3D2D8 there
// puts the text at 0x806BB554, and docs/nplayer/setup.md has text+0x21940). No P+ code hooks its
// first instruction (RSBE01/BOOST/NETPLAY.GCT scanned, 2026-12-20).
const u32 VS_SETUP_OFF = 0x21940;
const u32 HOOK_PAD_CONFIG_SET = 0x80110550;  // `bl fn_8004A2C8` (ipPadConfig's setter) in fn_801104C4
const u32 HOOK_SNAPSHOT = 0x800F16DC;        // IfPhoto's `cmpwi r30,0` once it takes a snapshot
const int MODULE_SORA_MELEE = 27;
const u32 STAGE_PTR = 0x80B8A428;        // the stage; +0x1B4: the fighters' start points (4 words)
const u32 STAGE_START_POINTS = 0x1B4;
const u32 HOOK_OS_GET_TIME = 0x801E1B34; // OSGetTime, replaced (PPOnline stage_clock.cpp)

// The match start (core/src/Rollback/GameplaySession.cpp: ApplyMatchStart, MoveTaskIdsOutOf,
// PinSubstage; game-code/PPOnline/source/online_match.cpp: setupMatch).
const u32 TASK_SCHEDULER_PTR = 0x805A0068;
const u32 SERIAL_COUNTER_START = 0x10000;
const u32 TASK_ID_OFF = 0x28, TASK_NEXT_OFF = 8;
const u32 SCHED_LISTS = 0x14, SCHED_LIST_COUNT = 17, SCHED_SUSPEND_LIST = 0x130;
const u32 KEPT_TASK_ID_BASE = 0x7FFF0000;
const u32 STEX = 0x8053F000;  // P+'s stage parameter file; -0x80 the stage it is for, -0x7E P+'s pick
const u32 STEX_MAGIC = 0x53544558;
const u32 STEX_STAGE = STEX - 0x80, STEX_PICKED = STEX - 0x7E;
const u32 MM_STAGE_KIND = 0x08 + 0x12;  // gmGlobalModeMelee init block +0x12
const u32 MM_VARIANT = 0x08 + 0x14;     // init block +0x14: the substage
const u32 NO_SUBSTAGE = 0xFFFFFFFF;

// Loads in a match (GameplaySession.cpp: RunIoWait, FileIoPending, SoundLoadPending).
typedef void (*FileIoUpdateFn)(u32 mgr);
typedef void (*VoidFn)();
const u32 FILE_IO_MANAGER_PTR = 0x8059FFF4;
const FileIoUpdateFn FILE_IO_UPDATE = (FileIoUpdateFn)0x80022F84;  // gfFileIOManager::update
const VoidFn VI_WAIT_FOR_RETRACE = (VoidFn)0x801E892C;
const u32 SND_SYSTEM_PTR = 0x805A01D0, SND_LOADER = 0xB98;
// The music streams (GameplaySession.cpp: StreamPreparePending): the SoundArchivePlayer inside
// sndSystem (GameplayRollback.h SND_ARCHIVE_PLAYER; upstream takes the same object from
// detail_SetupSound's r27), its stream SoundInstanceManager's list {+4 count, +8 first node}, a
// sound's priority-list link, StrmPlayer's flags (setup, active, started, prepared) and task error.
const u32 SND_ARCHIVE_PLAYER = 0x18C, SND_STRM_MANAGER = 0x60, SND_PRIORITY_LINK = 0xB8;
const u32 STRM_PLAYER_FLAGS = 0x190, STRM_PLAYER_TASK_ERROR = 0x194;
const u32 IO_WAIT_MAX = 600;   // retraces
const u32 START_FRAME = 120;   // DEFAULT_START_FRAME: the session's first frame, where waits begin

typedef void* (*AllocFn)(int heap, u32 size);
typedef void (*FreeFn)(void* p);
const AllocFn HEAP_ALLOC = (AllocFn)0x800249E4;  // gfHeapManager::alloc(HeapType, u32)
const FreeFn HEAP_FREE = (FreeFn)0x80024A4C;     // gfHeapManager::free
const int HEAP_NETWORK = 6;  // MEM2; P+ also copies costumes into it while loading (bug #75), so we
                             // take our block only once the match runs and give it back at its end

// ---- recording ----
const u32 MAX_FRAMES = 30000;  // 8 min 20 s
const u32 SNAP_EVERY = 120;
const u32 MAX_SNAPS = MAX_FRAMES / SNAP_EVERY;
const u32 FILE_MAGIC = 0x50505331;  // "PPS1"
const u32 FILE_VERSION = 5;

struct Row {             // 112 bytes, big-endian as in memory
    u32 frame;
    u32 rng[3];          // g_mtRand, g_mtRandOther, libc rand
    u32 ft[4][6];        // per port: instance, damage, stocks, pos x, pos y, action (0xFF.. none)
};

struct Header {
    u32 magic, version, headerSize, rowSize;
    u32 matchIndex, inputSeed, humanPorts, snapEvery;
    u32 seeds[3], serialAtArm, serialAtStart;
    u32 firstFrame, lastFrame, framesRecorded, framesOutOfRange;
    u32 multiStepCount, firstMultiStep, padHookOk, loopHookOk;
    u32 pacingHookOk, allocOk, snapCount, maxFrames;
    u32 screenByte, padConfigHash, padQueueClears, counterWentBack;
    u32 rngAtStart[3];  // the RNGs as the load and frame 1 left them, before the second seeding
    u32 pacingSkipped;  // pacing hook calls that found an unexpected stub layout and did nothing
    u32 stageSeeds;     // times the stage constructor seeded the RNGs for this match
    u32 startPoints[4]; // the start point table as the stage left it, at frame 1
    u32 accumWrites;    // pacing accumulator writes (0: the second pacing hook never acted)
    u32 padsHeld;       // loop tops where the injected ports' slots still held the bytes we wrote
    u32 padsChanged;    // loop tops where something else had rewritten them since
    u32 firstPadChange; // the game frame of the first of those, 0xFFFFFFFF if none
    u32 screenWas;      // the screen setting byte before the 16:9 pin (screenByte: after it)
    u32 cameraSet;      // the camera's aspect setter ran
    u32 tasksMoved;     // live tasks whose ids the counter's reset would hand out again
    u32 substageAgreed; // the substage the pin chose, NO_SUBSTAGE where P+ doesn't pick at random
    u32 substageAtStart;// init block +0x14 at frame 1
    u32 substageLate;   // pins that found P+ had picked another one already
    u32 ioWaits, ioRetraces, ioTimeouts;  // loop tops that waited for loads, retraces, waits cut off
    u32 clockHookOk;    // OSGetTime replaced
    u32 clockReads;     // stage module reads of the clock that got the fixed time
    u8 setRule[16];
    u8 modeMelee[MODE_MELEE_SIZE];  // gmGlobalModeMelee at the match start: the setup both runs must share
};

static_assert(sizeof(Row) == 112, "Row layout is tools/s1_compare.py's");
static_assert(sizeof(Header) == 57 * 4 + MODE_MELEE_SIZE, "Header layout is tools/s1_compare.py's");

struct PadGen {
    u32 seed;
    u32 rng;
    u32 frame;  // the next frame this generator makes
    u32 hold;
    u16 buttons, prev;
    s8 sx, sy, cx, cy;
    u8 lt, rt;
};

struct State {
    Header header;    // first, so the 32-byte alignment below is the header's (written to SD from here)
    bool armed;
    bool started;
    bool sawMelee;    // a loop top in scMelee since arming (the end is the first one after that elsewhere)
    bool bootWritten;
    u32 matchIndex;   // matches since boot
    u32 lastFrame;
    u32* hashes;      // MAX_FRAMES, 0 = not recorded (in the Network heap block)
    u32* checksums;   // MAX_FRAMES, Brawl Online's FrameChecksum (same block)
    Row* snaps;       // MAX_SNAPS (same block)
    u32 stageSeeds;   // stage constructions seen since the last match ended
    u32 substageLate; // (the stage can be built before the match scene starts: kept here until its end)
    bool ioWaitOff;   // a wait ran out: no more this match
    bool strmWaitOff; // a music stream never got prepared within a wait: no more stream waits this match
    bool strmGoOn;    // the main module's: the game goes on while a music stream is prepared
    PadGen gen[4];
    u8 cur[4][PAD_STRIDE];  // the pads of the frame being made
    bool curValid;
    u32 injectPorts;
    u32 writePorts;    // the ports whose slots are written: injectPorts, or all four in a session's countdown
    bool sessionMatch; // this match was armed in session mode (the main module's session runs it)
    bool paceOnce;     // this loop pass waited for the session: run one logic step (pacing hooks)
    u32 ioSteps;       // ioStep's retraces in the load wait under way
} s __attribute__((aligned(32)));  // the header is written to SD from here

bool hookOk[5];  // loop top, pad thread, pacing 1, pacing 2, OSGetTime

// The main module (online/wii/loader.cpp's job before 0.3): linked into the Network heap 2 s after
// the first loop top (on the title screen, before anyone can reach a search), then called each loop
// top. Never in a match scene: PPOnline's search screen is one, so a player who reached it before the
// link (it was 20 s until 0.4) had no network until they left it.
const u32 LOAD_AFTER_PASSES = 120;
const PpwMain* mainApi;
u32 bootPasses;
bool loadTried;
// The updater (PPWUPD.rel, runUpdater): it ran at boot.
bool updLinked;      // this boot's release's updater linked (a slot boot is confirmed only then)
int updKind;         // what its check came to (PPW_UPD_*), for the main module (PpwHost::update)
char updVersion[24];
char updNote[1024];  // this boot's lines, written to /Project+/ppwupd_loader.txt outside matches
bool updNoteNew;

// Session mode: the module has a Direct session configured (and its start did not fail).
inline bool sessionOn() { return mainApi && mainApi->sessionMode(); }

// Record mode (the PPS1 sync test: generated input on every human port, fixed seeds) only when
// /Project+/ppw_net.json says "mode": "record". Before, no usable config or a PPOnline that failed to
// load also meant record mode, and then a player's offline matches played themselves. Read once, at
// the first match that would need it.
bool recordWanted()
{
    static int wanted = -1;
    if (wanted >= 0)
        return wanted;
    wanted = 0;
    char path[64];
    static char text[1024];  // the file is about 400 bytes
    sprintf(path, "%sppw_net.json", MOD_PATCH_DIR);
    void* f = FAFopen(path, "r");
    if (!f)
        return false;
    const int n = FAFread(text, 1, sizeof(text) - 1, f);
    FAFclose(f);
    text[n > 0 ? n : 0] = 0;
    // "mode", then a colon and spaces, then "record" (matched by hand: no libc string calls here)
    const char key[] = "\"mode\"", val[] = "\"record\"";
    for (const char* p = text; *p && !wanted; p++) {
        int i = 0;
        while (key[i] && p[i] == key[i])
            i++;
        if (key[i])
            continue;
        const char* v = p + i;
        while (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n' || *v == ':')
            v++;
        int j = 0;
        while (val[j] && v[j] == val[j])
            j++;
        if (!val[j])
            wanted = 1;
    }
    OSReport("[PPS1] ppw_net.json %s record mode: offline matches %s\n", wanted ? "asks for" : "does not ask for",
             wanted ? "are driven and recorded" : "are left alone");
    return wanted;
}

// ---- helpers ----
inline bool validAddr(u32 a, u32 n)
{
    // MEM1, and MEM2 below 0x93600000 (above it is IOS's on a Wii: OS global 0x80003120 under Brawl).
    return (a >= 0x80000000 && a + n <= 0x81800000) || (a >= 0x90000000 && a + n <= 0x93600000);
}
inline u32 rd32(u32 a) { return validAddr(a, 4) && !(a & 3) ? *(volatile u32*)a : 0; }
const u32 HOME_MENU = 0x805A0090;  // gfHomeMenu* g_gfHomeMenu (Brawl Online's online_match.cpp)
typedef int (*HomeSetBanFn)(void*, u32, u32);
const HomeSetBanFn HOME_MENU_SET_BAN = (HomeSetBanFn)0x80037D44;  // gfHomeMenu::setBan(on, bit)
inline u8 rd8(u32 a) { return validAddr(a, 1) ? *(volatile u8*)a : 0; }
inline void wr32(u32 a, u32 v) { *(volatile u32*)a = v; }

void zero(void* p, u32 n)
{
    u8* b = (u8*)p;
    while (n--)
        *b++ = 0;
}
void copy(void* d, const void* src, u32 n)
{
    u8* o = (u8*)d;
    const u8* i = (const u8*)src;
    while (n--)
        *o++ = *i++;
}

bool same(const void* a, const void* b, u32 n)
{
    const volatile u8* x = (const volatile u8*)a;
    const u8* y = (const u8*)b;
    for (u32 i = 0; i < n; i++) {
        if (x[i] != y[i])
            return false;
    }
    return true;
}

u32 fnv(const void* p, u32 n, u32 h = 0x811C9DC5)
{
    const u8* b = (const u8*)p;
    while (n--) {
        h ^= *b++;
        h *= 0x01000193;
    }
    return h;
}

u32 xorshift(u32& x)
{
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

// P+ v3.2.1's sy_core makes inline hook stubs that restore r0 and LR swapped (Brawl Online's
// PPOnlineLoader fixInlineStub). `ret` is our return address: the stub's words after its `bl`.
// Put v3.2.0's order back before we return into them. Not inlined: the hooks rely on it being a
// real call (onPacing needs its own stack frame).
__attribute__((noinline)) void fixStub(u32* ret)
{
    if (ret[0] == 0x80010008 && ret[1] == 0x7C0803A6 && ret[2] == 0x80010094) {
        ret[0] = 0x80010094;
        ret[2] = 0x80010008;
        for (u32 i = 0; i < 3; i += 2) {
            asm volatile("dcbst 0, %0; sync; icbi 0, %0" ::"r"(&ret[i]) : "memory");
        }
        asm volatile("sync; isync" ::: "memory");
    }
}

// The match's fixed values: every run of the test seeds the same, so the Wii and Dolphin start equal.
void matchSeeds(u32 index, u32 out[3])
{
    u32 x = 0x2545F491 ^ (index * 0x9E3779B9);
    for (int i = 0; i < 3; i++)
        out[i] = xorshift(x) & 0x7FFFFFFF;
}

void writeSeeds()
{
    wr32(MTRAND_DEFAULT_SEED, s.header.seeds[0]);
    wr32(MTRAND_OTHER_SEED, s.header.seeds[1]);
    wr32(LIBC_RAND_NEXT, s.header.seeds[2]);
}

u32 inputSeed(u32 index) { return 0x5EED0001 + index * 0x01000193; }

void genReset(PadGen& g)
{
    u32 seed = g.seed;
    zero(&g, sizeof(g));
    g.seed = seed;
    g.rng = seed ? seed : 1;
}

// Generated input: a pure function of (match, port, frame). Holds each choice for 1-24 frames.
// No Start (pause) and no D-pad.
void genStep(PadGen& g)
{
    g.prev = g.buttons;
    if (g.hold == 0) {
        u32 r = xorshift(g.rng);
        g.hold = 1 + (r % 24);
        r = xorshift(g.rng);
        if ((r & 7) < 2) {
            g.sx = 0;
            g.sy = 0;
        } else {
            g.sx = (s8)((s32)(r >> 8 & 0xFF) * 200 / 255 - 100);
            g.sy = (s8)((s32)(r >> 16 & 0xFF) * 200 / 255 - 100);
        }
        r = xorshift(g.rng);
        g.cx = 0;
        g.cy = 0;
        if ((r & 0xF) < 2) {
            switch ((r >> 4) & 3) {
            case 0: g.cx = 100; break;
            case 1: g.cx = -100; break;
            case 2: g.cy = 100; break;
            default: g.cy = -100; break;
            }
        }
        r = xorshift(g.rng);
        u16 b = 0;
        if ((r & 0xFF) < 40) b |= 0x0100;          // A
        if ((r >> 8 & 0xFF) < 40) b |= 0x0200;     // B
        if ((r >> 16 & 0xFF) < 25) b |= 0x0400;    // X
        if ((r >> 24 & 0xFF) < 15) b |= 0x0800;    // Y
        r = xorshift(g.rng);
        if ((r & 0xFF) < 20) b |= 0x0010;          // Z
        if ((r >> 8 & 0xFF) < 25) b |= 0x0040;     // L
        if ((r >> 16 & 0xFF) < 10) b |= 0x0020;    // R
        g.buttons = b;
        g.lt = (b & 0x0040) ? 0x96 : 0;
        g.rt = (b & 0x0020) ? 0x96 : 0;
    }
    g.hold--;
    g.frame++;
}

// The generated pad of `frame` for `port`. If the counter went back (sudden death, a reset), start
// the generator again from its seed: the pads stay a function of the frame alone.
void genPad(u32 port, u32 frame, u8* p)
{
    {
        PadGen& g = s.gen[port];
        if (g.frame > frame + 1) {
            genReset(g);
            s.header.counterWentBack++;
        }
        while (g.frame <= frame)
            genStep(g);
        zero(p, PAD_STRIDE);
        u32 b = g.buttons;
        u32 pressed = b & ~(u32)g.prev;
        u32 released = (u32)g.prev & ~b;
        copy(p + 0x00, &b, 4);
        copy(p + 0x04, &b, 4);
        copy(p + 0x08, &b, 4);
        copy(p + 0x0C, &pressed, 4);
        copy(p + 0x10, &released, 4);
        copy(p + 0x14, &pressed, 4);
        p[0x30] = (u8)g.sx;
        p[0x31] = (u8)g.sy;
        p[0x32] = (u8)g.cx;
        p[0x33] = (u8)g.cy;
        p[0x34] = g.lt;
        p[0x35] = g.rt;
        // 0x38 error = 0 (none), 0x3F type = 0 (GameCube controller)
    }
}

// The pads of `frame` for every driven port (record mode).
void makePads(u32 frame)
{
    for (u32 port = 0; port < 4; port++) {
        if (s.injectPorts & (1u << port))
            genPad(port, frame, s.cur[port]);
    }
    s.curValid = true;
}

// Every controller's pad as the pad thread read it, before PPS1 writes the slots (Brawl Online's
// pad thread hook keeps the same, PadsOnPadThread). The pad thread writes, the main thread reads: a
// sequence count, odd while a copy is under way, lets the reader see a whole one.
volatile u32 capSeq;
u8 cap[8][PAD_STRIDE];
u32 capCount;

void capturePads()
{
    capSeq++;
    asm volatile("" ::: "memory");
    copy(cap, (const void*)PAD_STATUS, sizeof(cap));
    asm volatile("" ::: "memory");
    capSeq++;
    capCount++;
}

// ppw_api.h PpwHost::localPad
int localPadFn(int pad, int slot, unsigned char* out)
{
    if (pad < 0) {
        if (slot < 0 || slot > 3)
            return 0;
        genPad((u32)slot, rd32(GAME_FRAME_COUNTER) + 1, out);
        return 1;
    }
    if (pad > 7 || !capCount)
        return 0;
    for (int tries = 0; tries < 8; tries++) {
        const u32 a = capSeq;
        asm volatile("" ::: "memory");
        copy(out, cap[pad], PAD_STRIDE);
        asm volatile("" ::: "memory");
        if (!(a & 1) && capSeq == a)
            return 1;
    }
    return 1;  // (the pad thread kept writing: the last copy, near enough)
}

void writePads()
{
    if (!s.curValid)
        return;
    for (u32 port = 0; port < 4; port++) {
        if (s.writePorts & (1u << port))
            copy((void*)(PAD_STATUS + port * PAD_STRIDE), s.cur[port], PAD_STRIDE);
    }
}

// gfPadSystem::updateGame fills the game pads from the pad thread's queue while this bit is set (as
// in a match); clear, it copies them from the slots (Brawl Online, PadsOnLoopTop).
void useSlots()
{
    u32 sys = rd32(PAD_SYSTEM_PTR);
    if (!validAddr(sys + PAD_SYS_FLAGS, 1))
        return;
    volatile u8* flags = (volatile u8*)(sys + PAD_SYS_FLAGS);
    if (*flags & 0x08) {
        *flags = *flags & ~0x08;
        s.header.padQueueClears++;
    }
}

void readRow(Row& row, u32 frame)
{
    zero(&row, sizeof(row));
    row.frame = frame;
    row.rng[0] = rd32(MTRAND_DEFAULT_SEED);
    row.rng[1] = rd32(MTRAND_OTHER_SEED);
    row.rng[2] = rd32(LIBC_RAND_NEXT);
    for (u32 p = 0; p < 4; p++)
        row.ft[p][0] = 0xFF;

    // Same walk as Brawl Online's ReadFighterFields: only the match's own entries count.
    u32 ports = 0;
    u32 mm = rd32(rd32(GAME_GLOBAL_PTR) + GG_MODE_MELEE);
    if (validAddr(mm, MODE_MELEE_SIZE)) {
        for (u32 port = 0; port < 4; port++) {
            u8 state = rd8(mm + 0x98 + port * 0x5C + 1);  // 0 human, 1 CPU, 3 none
            if (state == 0 || state == 1)
                ports |= 1u << port;
        }
    }
    u32 players = 0;
    for (u32 p = 0; p < 4; p++)
        players += (ports >> p) & 1;
    u32 entries = rd32(FT_ENTRIES_PTR);
    u32 count = rd32(FT_ENTRY_COUNT);
    if (count > 9) count = 9;
    if (count > players) count = players;
    if (!validAddr(entries, 9 * 0x244))
        return;
    u32 seen = 0;
    for (u32 k = 0; k < count; k++) {
        u32 entry = entries + k * 0x244;
        u32 entryId = rd32(entry + 0x04);
        u32 player = rd32(entry + 0x58);
        if (entryId == 0xFFFFFFFF || player >= 4 || !(ports & (1u << player)) || (seen & (1u << player)))
            continue;
        seen |= 1u << player;
        u32* f = row.ft[player];
        f[0] = rd8(entry + 0x0A);
        u32 data = rd32(rd32(entry + 0x28));
        if (data) {
            f[1] = rd32(data + 0x24);
            f[2] = rd32(data + 0x34);
        }
        if (f[0] < 4) {
            u32 en = rd32(rd32(rd32(entry + 0x34 + 8 * f[0]) + 0x60) + 0xD8);
            if (en) {
                u32 posture = rd32(en + 0x0C);
                if (posture) {
                    f[3] = rd32(posture + 0x0C);
                    f[4] = rd32(posture + 0x10);
                }
                u32 status = rd32(en + 0x70);
                if (status)
                    f[5] = rd32(status + 0x34);
            }
        }
    }
}

// zlib's CRC-32 (Brawl Online's Common::UpdateCRC32), fed one u32 at a time as the four bytes it
// has in a little-endian host's memory: Dolphin's host is little-endian and Brawl Online hashes
// host-order values. That CRC takes each byte's low bit first and the bytes in order, so XOR-ing
// the whole value in and stepping 32 bits takes a little-endian word's bytes in their order.
// `crc` is the running register (start ~0, finish with ~).
u32 crcWord(u32 crc, u32 v)
{
    crc ^= v;
    for (int i = 0; i < 32; i++)
        crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
    return crc;
}

// Brawl Online's FrameChecksum (core/src/Rollback/GameplaySession.cpp) over the same values:
// CRC-32 of the game frame, the three RNG words and FightersCrc (GameplayRollback.cpp: CRC-32 of the
// 4 x 6 fighter fields, port by port), every value as 4 little-endian bytes.
u32 frameChecksum(const Row& row)
{
    u32 fighters = ~0u;
    for (u32 p = 0; p < 4; p++) {
        for (u32 k = 0; k < 6; k++)
            fighters = crcWord(fighters, row.ft[p][k]);
    }
    u32 crc = crcWord(~0u, row.frame);
    for (int i = 0; i < 3; i++)
        crc = crcWord(crc, row.rng[i]);
    return ~crcWord(crc, ~fighters);
}

// The scheduler's 17 task lists and its list of tasks not linked yet, in Brawl Online's order
// (MoveTaskIdsOutOf). Each walk stops at a bad pointer or after 4096 tasks.
u32 schedHead(u32 sched, u32 i) { return sched + (i < SCHED_LIST_COUNT ? SCHED_LISTS + 4 * i : SCHED_SUSPEND_LIST); }

bool taskIdHeld(u32 sched, u32 id)
{
    for (u32 i = 0; i <= SCHED_LIST_COUNT; i++) {
        u32 t = rd32(schedHead(sched, i));
        for (int n = 0; n < 4096 && validAddr(t, TASK_ID_OFF + 4); n++) {
            if (rd32(t + TASK_ID_OFF) == id)
                return true;
            t = rd32(t + TASK_NEXT_OFF);
        }
    }
    return false;
}

// Brawl Online's MoveTaskIdsOutOf (their bug #627): every live gfTask whose id the counter will hand
// out again gets the lowest free id from KEPT_TASK_ID_BASE up. A task id is free when no live task
// holds it, which is Brawl Online's set of kept ids (those at or above the base, the ones given out
// here included), found by walking the lists again instead of keeping a set.
u32 moveTaskIds(u32 counter)
{
    u32 sched = rd32(TASK_SCHEDULER_PTR);
    if (!validAddr(sched, SCHED_SUSPEND_LIST + 4))
        return 0;
    u32 next = KEPT_TASK_ID_BASE, moved = 0;
    for (u32 i = 0; i <= SCHED_LIST_COUNT; i++) {
        u32 t = rd32(schedHead(sched, i));
        for (int n = 0; n < 4096 && validAddr(t, TASK_ID_OFF + 4); n++) {
            u32 id = rd32(t + TASK_ID_OFF);
            if (id >= counter && id < KEPT_TASK_ID_BASE) {
                while (taskIdHeld(sched, next))
                    next++;
                wr32(t + TASK_ID_OFF, next++);
                moved++;
            }
            t = rd32(t + TASK_NEXT_OFF);
        }
    }
    return moved;
}

// Brawl Online's AgreedSubstage: where P+ picks the match stage's substage at random (its STEX is
// the stage's, without "keep" or "dual load" and with a random operation and range), the one from
// the match's first seed; NO_SUBSTAGE elsewhere.
u32 agreedSubstage(u32 mm, u32 seed0)
{
    if (!validAddr(mm, MODE_MELEE_SIZE) || rd32(STEX) != STEX_MAGIC)
        return NO_SUBSTAGE;
    u32 flags = rd8(STEX + 0x14) << 8 | rd8(STEX + 0x15);
    u32 operation = rd8(STEX + 0x16), range = rd8(STEX + 0x17);
    if (rd8(STEX_STAGE) != rd8(mm + MM_STAGE_KIND) || rd8(STEX_STAGE + 1) != rd8(mm + MM_STAGE_KIND + 1) ||
        (flags & (0x20 | 0x08)) || operation == 0 || operation == 0xFF || range == 0)
        return NO_SUBSTAGE;
    return (seed0 >> 8) % range;
}

// Brawl Online's PinSubstage at the match start and at the stage's construction (file_load false):
// P+ takes the agreed substage if it hasn't picked one for this stage yet; the init block says the
// one it has.
void pinSubstage(u32 seed0)
{
    u32 mm = rd32(rd32(GAME_GLOBAL_PTR) + GG_MODE_MELEE);
    u32 agreed = agreedSubstage(mm, seed0);
    if (agreed == NO_SUBSTAGE)
        return;
    u8 picked = rd8(STEX_PICKED);
    u8 now = picked == 0xFF ? (u8)agreed : picked;
    *(volatile u8*)STEX_PICKED = now;
    *(volatile u8*)(mm + MM_VARIANT) = now;
    if (now != agreed)
        s.substageLate++;
}

// Brawl Online's StreamPreparePending (GameplaySession.cpp 13491-13523): music streams set up and
// active but not prepared (nor failed). A sudden death starts the music again and Brawl rebuilds the
// stage once its stream is prepared, which takes longer on the machine whose song comes from the SD
// card (each machine draws its own song, online.cpp useOwnTracklists): without this wait the stage
// was rebuilt a frame apart on the two machines (upstream bug report #215).
u32 streamsPending()
{
    u32 snd = rd32(SND_SYSTEM_PTR);
    if (!snd)
        return 0;
    const u32 sentinel = snd + SND_ARCHIVE_PLAYER + SND_STRM_MANAGER + 8;
    u32 node = rd32(sentinel);
    u32 n = 0;
    for (int k = 0; node && node != sentinel && k < 16; ++k) {
        const u32 sound = node - SND_PRIORITY_LINK;
        const u32 flags = rd32(sound + STRM_PLAYER_FLAGS);
        const bool setup = (flags >> 24) != 0, active = ((flags >> 16) & 0xFF) != 0;
        const bool prepared = (flags & 0xFF) != 0;
        const bool failed = (rd32(sound + STRM_PLAYER_TASK_ERROR) >> 24) != 0;
        if (setup && active && !prepared && !failed)
            ++n;
        node = rd32(node);
    }
    return n;
}

// A wait that ran out with a stream still not prepared: no more waits for streams this match
// (RunIoWait: strm_wait_off).
void streamWaitTimedOut()
{
    if (s.strmWaitOff || s.strmGoOn || !streamsPending())
        return;
    s.strmWaitOff = true;
    OSReport("[PPS1] a music stream was still not prepared after %u retraces: no more waits for streams this match\n",
             IO_WAIT_MAX);
}

// Brawl Online's FileIoPending + SoundLoadPending (+ StreamPreparePending, RunIoWait): file requests
// queued or being read, sound groups queued or loading, music streams being prepared.
u32 loadsPending()
{
    u32 n = 0;
    u32 mgr = rd32(FILE_IO_MANAGER_PTR);
    if (mgr) {
        for (u32 off = 8; off <= 0xC; off += 4) {
            u32 q = rd32(mgr + off);
            u32 uq = q ? rd32(q + 0x18) : 0;
            if (uq)
                n += rd32(uq) & 0xFFFF;
        }
    }
    u32 snd = rd32(SND_SYSTEM_PTR);
    u32 loader = snd ? rd32(snd + SND_LOADER) : 0;
    if (loader) {
        u32 queued = rd32(loader + 0xCC8), loading = rd32(loader + 0xCCC);
        if (queued <= 0x95 && loading <= 0x95)
            n += queued + loading;
    }
    if (!s.strmWaitOff && !s.strmGoOn)
        n += streamsPending();
    return n;
}

// Brawl Online's RunIoWait: at the loop top, while anything is loading, the game's file manager
// update and a retrace, in turn, until it's done; no game frame runs meanwhile, so the load ends
// between the same two frames on every machine. Brawl Online starts waiting again at the next loop
// top after 600 retraces; PPS1 stops waiting for the rest of the match (the file then says so).
void ioWait()
{
    if (s.ioWaitOff || !loadsPending())
        return;
    Header& h = s.header;
    h.ioWaits++;
    for (u32 n = 0;;) {
        u32 mgr = rd32(FILE_IO_MANAGER_PTR);
        if (mgr)
            FILE_IO_UPDATE(mgr);
        if (!loadsPending())
            break;
        VI_WAIT_FOR_RETRACE();
        h.ioRetraces++;
        if (++n >= IO_WAIT_MAX) {
            h.ioTimeouts++;
            streamWaitTimedOut();
            s.ioWaitOff = true;
            break;
        }
        if (!loadsPending())
            break;
    }
}

// Session mode: one step of the same wait, for the main module and for the loop-top wait below
// (which keep the network going between steps): 0 when nothing is loading (or after 600 steps of
// one wait: Brawl Online then waits again at the next loop top), else 1 after a file manager
// update: the caller waits a retrace and asks again.
int ioStep()
{
    Header& h = s.header;
    if (!loadsPending()) {
        s.ioSteps = 0;
        return 0;
    }
    if (!s.ioSteps)
        h.ioWaits++;
    u32 mgr = rd32(FILE_IO_MANAGER_PTR);
    if (mgr)
        FILE_IO_UPDATE(mgr);
    if (!loadsPending()) {
        s.ioSteps = 0;
        return 0;
    }
    if (++s.ioSteps >= IO_WAIT_MAX) {
        h.ioTimeouts++;
        streamWaitTimedOut();
        s.ioSteps = 0;
        return 0;
    }
    h.ioRetraces++;
    return 1;
}

void paceOnceFn() { s.paceOnce = true; }

int musicFn(int wait)
{
    s.strmGoOn = !wait;
    return streamsPending() != 0;
}


void record(u32 frame)
{
    Header& h = s.header;
    if (h.firstFrame == 0xFFFFFFFF)
        h.firstFrame = frame;
    h.lastFrame = frame;
    if (!s.hashes)
        return;
    if (frame >= MAX_FRAMES) {
        h.framesOutOfRange++;
        return;
    }
    Row row;
    readRow(row, frame);
    if (!s.hashes[frame])
        h.framesRecorded++;
    s.hashes[frame] = fnv(&row, sizeof(row)) | 1;  // 0 means "not recorded"
    s.checksums[frame] = frameChecksum(row);
    if (frame % SNAP_EVERY == 0) {
        copy(&s.snaps[frame / SNAP_EVERY], &row, sizeof(row));
        if (frame / SNAP_EVERY + 1 > h.snapCount)
            h.snapCount = frame / SNAP_EVERY + 1;
    }
}

void writeBootFile()
{
    char path[64];
    sprintf(path, "%spps1_boot.txt", MOD_PATCH_DIR);
    void* f = FAFopen(path, "w");
    if (!f)
        return;
    char line[200];
    int n = sprintf(line, "PPS1 0.3.%u (file format %u) loaded. loop hook %d, pad hook %d, pacing hooks %d %d, clock hook %d; "
                    "main module %s, %s mode\n",
                    PPS1_PATCH, FILE_VERSION, hookOk[0], hookOk[1], hookOk[2], hookOk[3], hookOk[4],
                    mainApi ? "linked" : "not linked", sessionOn() ? "session" : "record");
    FAFwrite(line, 1, n, f);
    FAFclose(f);
}

void writeFile()
{
    char path[64];
    sprintf(path, "%spps1_m%02d.bin", MOD_PATCH_DIR, (int)(s.matchIndex & 0xFF));
    void* f = FAFopen(path, "w");
    if (!f) {
        OSReport("[PPS1] could not open %s\n", path);
        return;
    }
    const Header& h = s.header;
    // FAFwrite's and FAFclose's return values aren't documented anywhere we know of: log them, and
    // let the compare tool's size check judge the file.
    int w1 = FAFwrite(&h, sizeof(Header), 1, f), w2 = 0, w3 = 0, w4 = 0;
    if (s.hashes) {
        w2 = FAFwrite(s.hashes, 4, MAX_FRAMES, f);
        w3 = FAFwrite(s.checksums, 4, MAX_FRAMES, f);
        w4 = FAFwrite(s.snaps, sizeof(Row), MAX_SNAPS, f);
    }
    int c = FAFclose(f);
    OSReport("[PPS1] wrote %s: FAFwrite %d %d %d %d, FAFclose %d\n", path, w1, w2, w3, w4, c);
    OSReport("[PPS1] wrote %s: frames %u-%u, %u recorded, %u multi-step\n", path, h.firstFrame, h.lastFrame,
             h.framesRecorded, h.multiStepCount);
}

// ---- hook bodies ----

void onSceneStartBody()
{
    if (s.armed)
        return;
    Header& h = s.header;
    zero(&h, sizeof(h));
    h.magic = FILE_MAGIC;
    h.version = FILE_VERSION;
    h.headerSize = sizeof(Header);
    h.rowSize = sizeof(Row);
    h.matchIndex = s.matchIndex;
    h.inputSeed = inputSeed(s.matchIndex);
    h.snapEvery = SNAP_EVERY;
    h.maxFrames = MAX_FRAMES;
    h.firstFrame = 0xFFFFFFFF;
    h.firstMultiStep = 0xFFFFFFFF;
    h.firstPadChange = 0xFFFFFFFF;
    h.loopHookOk = hookOk[0];
    h.padHookOk = hookOk[1];
    h.pacingHookOk = hookOk[2] && hookOk[3];
    h.clockHookOk = hookOk[4];
    h.serialAtArm = rd32(OBJECT_SERIAL_COUNTER);
    // Session mode: the session did the match start at the loop top before this scene began; the
    // file records its seeds and match index (the input's seed too, so both machines drive alike).
    const bool session = sessionOn();
    s.sessionMatch = session;
    if (session) {
        unsigned index = 0;
        if (mainApi->matchInfo(h.seeds, &index)) {
            h.matchIndex = index;
            h.inputSeed = inputSeed(index);
        } else {
            // (under PPOnline: its waiting room beside a live session; armed anyway, harmless: the
            // session gives it no pads and ends no match on it)
            OSReport("[PPS1] session mode, but the session did not start this match: not seeded\n");
        }
    } else if (ppo::loaded || !recordWanted()) {
        // PPOnline's matches without a session (its waiting room, a local match), and any offline
        // match unless ppw_net.json asks for record mode: the game's own, never seeded, driven or
        // recorded by PPS1
        return;
    } else {
        matchSeeds(s.matchIndex, h.seeds);
    }

    // Brawl Online's match start, in its order (ApplyMatchStart): the substage, the RNG seeds, the
    // task id counter and the live task ids out of its way. Brawl Online also pins the screen at
    // 16:9 and reframes the camera from its character select; PPS1 doesn't switch a console's video
    // mode mid-load (never tried on hardware). It records the setting instead, and the compare
    // tool refuses two runs whose settings differ (the camera depends on it).
    if (!session)
        pinSubstage(h.seeds[0]);
    u32 gg = rd32(GAME_GLOBAL_PTR);
    u32 record = rd32(gg + GG_RECORD);
    if (validAddr(record + RECORD_SCREEN, 1)) {
        volatile u8* screen = (volatile u8*)(record + RECORD_SCREEN);
        h.screenWas = h.screenByte = *screen;
    } else {
        h.screenWas = h.screenByte = 0xFFFFFFFF;
    }
    if (!session) {
        writeSeeds();
        wr32(OBJECT_SERIAL_COUNTER, SERIAL_COUNTER_START);
        h.tasksMoved = moveTaskIds(SERIAL_COUNTER_START);
    }
    pps1_clockReads = 0;
    s.ioWaitOff = false;
    s.strmWaitOff = s.strmGoOn = false;

    // The setup both machines must share: rules, controller layouts.
    u32 rule = rd32(gg + GG_SET_RULE);
    if (validAddr(rule, 16))
        copy(h.setRule, (const void*)rule, 16);
    // The GameCube layouts (4 x 12 bytes) and player -> pad (+0xB5, 4 bytes). Not the Wii Remote
    // layouts between: Brawl Online keys those only when a Wii pad plays.
    h.padConfigHash = fnv((const void*)PAD_CONFIG, 0x30) ^ fnv((const void*)(PAD_CONFIG + 0xB5), 4);

    // Drive the human ports; CPUs play themselves.
    s.injectPorts = 0;
    u32 mm = rd32(gg + GG_MODE_MELEE);
    if (validAddr(mm, MODE_MELEE_SIZE)) {
        copy(h.modeMelee, (const void*)mm, MODE_MELEE_SIZE);
        for (u32 port = 0; port < 4; port++) {
            if (rd8(mm + 0x98 + port * 0x5C + 1) == 0)
                s.injectPorts |= 1u << port;
        }
    }
    h.humanPorts = s.injectPorts;
    s.writePorts = s.injectPorts;
    s.ioSteps = 0;
    for (u32 port = 0; port < 4; port++) {
        s.gen[port].seed = h.inputSeed ^ ((port + 1) * 0x9E3779B9);
        genReset(s.gen[port]);
    }
    s.hashes = 0;
    s.checksums = 0;
    s.snaps = 0;
    s.curValid = false;
    s.started = false;
    s.sawMelee = false;
    s.lastFrame = 0xFFFFFFFF;
    s.armed = true;
    OSReport("[PPS1] match %u armed (%s mode, match index %u): seeds %08x %08x %08x, human ports %x\n", s.matchIndex,
             session ? "session" : "record", h.matchIndex, h.seeds[0], h.seeds[1], h.seeds[2], s.injectPorts);
}

// The match runs (its frame counter was reset): the fighters are loaded, so the costume copies are
// out of the Network heap. Take the recording block now and seed the RNGs again, so the load's
// length on each machine can't matter.
void onMatchRuns()
{
    Header& h = s.header;
    u32 bytes = MAX_FRAMES * 8 + MAX_SNAPS * sizeof(Row);
    u8* block = (u8*)HEAP_ALLOC(HEAP_NETWORK, bytes);
    if (block) {
        zero(block, bytes);
        s.hashes = (u32*)block;
        s.checksums = (u32*)(block + MAX_FRAMES * 4);
        s.snaps = (Row*)(block + MAX_FRAMES * 8);
        h.allocOk = 1;
    } else {
        OSReport("[PPS1] no room for %u bytes in the Network heap: this match is not recorded\n", bytes);
    }
    u32 stage = rd32(STAGE_PTR);
    if (validAddr(stage + STAGE_START_POINTS, 16)) {
        for (int i = 0; i < 4; i++)
            h.startPoints[i] = rd32(stage + STAGE_START_POINTS + 4 * i);
    }
    h.rngAtStart[0] = rd32(MTRAND_DEFAULT_SEED);
    h.rngAtStart[1] = rd32(MTRAND_OTHER_SEED);
    h.rngAtStart[2] = rd32(LIBC_RAND_NEXT);
    if (!s.sessionMatch)  // Brawl Online does not seed here: in a session the host's RNGs stand
        writeSeeds();
    h.serialAtStart = rd32(OBJECT_SERIAL_COUNTER);
    u32 mm = rd32(rd32(GAME_GLOBAL_PTR) + GG_MODE_MELEE);
    h.substageAgreed = agreedSubstage(mm, h.seeds[0]);
    h.substageAtStart = validAddr(mm, MODE_MELEE_SIZE) ? rd8(mm + MM_VARIANT) : 0xFFFFFFFF;
}

void onSceneExitBody()
{
    if (!s.armed)
        return;
    s.armed = false;
    s.started = false;
    s.sawMelee = false;
    s.curValid = false;
    s.header.stageSeeds = s.stageSeeds;
    s.stageSeeds = 0;
    s.header.substageLate = s.substageLate;
    s.substageLate = 0;
    s.header.clockReads = pps1_clockReads;
    if (s.sessionMatch && mainApi)
        mainApi->matchEnded();
    writeFile();
    if (!s.bootWritten) {
        // Not at plugin load (inside sy_core's FAFsfirst/FAFsnext loop over the plugins) and not at
        // the scene start (the game is reading the match's files): next to the match's own file.
        writeBootFile();
        s.bootWritten = true;
    }
    if (s.hashes)
        HEAP_FREE(s.hashes);
    s.hashes = 0;
    s.checksums = 0;
    s.snaps = 0;
    s.matchIndex++;
}

// The current scene's name is scMelee (gfSceneManager at 0x805A0060: +4 the current scene, whose
// first word points to its name; Brawl Online's CurrentSceneName).
bool inMeleeScene()
{
    u32 scene = rd32(rd32(SCENE_MANAGER_PTR) + 4);
    u32 name = rd32(scene);
    if (!validAddr(name, 8))
        return false;
    const char* n = (const char*)name;
    const char* want = "scMelee";
    for (int i = 0; i < 8; i++)
        if (n[i] != want[i])
            return false;
    return true;
}

void loadMain();
void confirmStep();

// /Project+/<name> holds `text` (replaced).
void writeSdText(const char* name, const char* text)
{
    char path[64];
    sprintf(path, "%s%s", MOD_PATCH_DIR, name);
    void* f = FAFopen(path, "w");
    if (!f)
        return;
    u32 n = 0;
    while (text[n])
        n++;
    FAFwrite(text, 1, n, f);
    FAFclose(f);
}

void onLoopTopBody()
{
    s.paceOnce = false;
    // The PPOnline loader ran at boot, inside sy_core's walk of the plugin folder: its result goes
    // to the card here, once.
    static bool firstTop = true;
    if (firstTop && ppo::loaded) {
        firstTop = false;
        ppo::crumb("the first loop top ran");
    }
    if (ppo::note[0] && !inMeleeScene()) {
        writeSdText("ppo_loader.txt", ppo::note);
        ppo::note[0] = 0;
    }
    if (updNoteNew && !inMeleeScene()) {
        writeSdText("ppwupd_loader.txt", updNote);
        updNoteNew = false;
    }
    // The main module first: the network, and in session mode the session's loop top (which can
    // hold the game here, and writes the match start before the scene changes to scMelee).
    if (mainApi) {
        // While the main module is resident, ban the HOME Menu (gfHomeMenu ban bit 6, as Brawl
        // Online does in its online matches: online_match.cpp banHomeMenu). The game preloads
        // /system/homebutton/home_eng.pac (852,576 bytes) into the Network heap on every pause and
        // at every match's end; with the module there it no longer fits, and the failed read hung
        // the game at the end of the first match (Dolphin, 2026-12-20). With any ban bit the
        // preload returns at once and HOME shows the game's "cannot be used" icon.
        u32 homeMenu = rd32(HOME_MENU);
        if (validAddr(homeMenu, 4))
            HOME_MENU_SET_BAN((void*)homeMenu, 1, 6);
        mainApi->step();
        // One entered CSS panel may start while the session is in its menus (hookCssEntries).
        pps1_cssOneEntry = sessionOn() && mainApi->phase() == PPW_PH_CONNECTED;
        confirmStep();
    } else if (!loadTried && ++bootPasses >= LOAD_AFTER_PASSES && !inMeleeScene()) {
        loadTried = true;
        loadMain();
    }
    if (!s.armed)
        return;
    // The match scene has ended. The hook on scMelee::exit (Brawlback's offset) is installed but
    // never runs under P+ 3.2.1 (seen in Dolphin, 2026-12-20), so the end is found here, at the
    // first loop top in another scene (scMemoryChange, before the results).
    if (!inMeleeScene()) {
        if (s.sawMelee)
            onSceneExitBody();
        return;
    }
    s.sawMelee = true;
    u32 frame = rd32(GAME_FRAME_COUNTER);
    // The counter keeps the last match's value until the new match resets it to 1. Brawl Online's
    // IsSimStart: 1, with the persistent counter past it (not a 0 read during the load).
    if (!s.started) {
        if (frame != 1 || rd32(GAME_FRAME_PERSISTENT) <= 1)
            return;
        s.started = true;
        onMatchRuns();
    }
    // From the loop top that makes the session's first frame, before the frame's checksum (Brawl
    // Online: RunIoWait at the countdown's last loop top and every running one, then the checksum).
    if (frame + 1 >= START_FRAME) {
        if (!s.sessionMatch) {
            ioWait();
        } else {
            // session mode: the network keeps going while it waits (a peer drops a player silent for 7.2 s)
            while (ioStep()) {
                mainApi->poll();
                VI_WAIT_FOR_RETRACE();
            }
        }
    }
    if (frame != s.lastFrame) {
        if (s.lastFrame != 0xFFFFFFFF && frame > s.lastFrame + 1) {
            // More than one game frame in one loop pass (the pacing hooks should prevent it).
            Header& h = s.header;
            if (!h.multiStepCount)
                h.firstMultiStep = frame;
            h.multiStepCount++;
        }
        record(frame);
        s.lastFrame = frame;
    }
    // Did the slots still hold the bytes we wrote last pass? If something else rewrote them (the pad
    // queue, the controller thread), the game may have read other input. This can't show what the
    // game read, only that nothing overwrote our bytes in between.
    if (s.curValid) {
        bool held = true;
        for (u32 port = 0; port < 4; port++) {
            if ((s.writePorts & (1u << port)) &&
                !same((const void*)(PAD_STATUS + port * PAD_STRIDE), s.cur[port], PAD_STRIDE))
                held = false;
        }
        Header& h = s.header;
        if (held) {
            h.padsHeld++;
        } else {
            if (!h.padsChanged)
                h.firstPadChange = frame;
            h.padsChanged++;
        }
    }
    // The pads of the frame this pass makes. In a session match, every port's from the session
    // whenever it has them: the countdown's (the barrier's holds, unplugged where nobody plays),
    // the running match's (both players' inputs, our own from localPadFn), and after the game set
    // ours alone; else the generated input.
    const u8* sessionPads = s.sessionMatch ? mainApi->pads() : 0;
    if (sessionPads) {
        copy(s.cur, sessionPads, 4 * PAD_STRIDE);
        s.writePorts = 0xF;
        s.curValid = true;
    } else if (s.sessionMatch) {
        // the session has no pads for this pass (before its countdown, after a quit or a lost
        // peer): the game's own, as Brawl Online's PadsOnLoopTop leaves them
        s.curValid = false;
        return;
    } else {
        makePads(frame + 1);
        s.writePorts = s.injectPorts;
    }
    writePads();
    useSlots();
}

// The stage's constructor shuffles the fighters' start points with g_mtRand, during the load. On a
// path that builds the stage before scMelee::start runs, that would use an unseeded RNG; seed here
// too, with this match's seeds (Brawl Online's ApplyMatchStart "at the stage's construction").
void onStageCreateBody()
{
    if (sessionOn()) {  // the session's OnStageCreate (seeds again, or the match start if it did not run)
        s.stageSeeds++;
        mainApi->stageCreate();
        return;
    }
    if (ppo::loaded || !recordWanted())  // PPOnline's own match, or no record mode: left alone
        return;
    u32 seeds[3];
    matchSeeds(s.matchIndex, seeds);
    wr32(MTRAND_DEFAULT_SEED, seeds[0]);
    wr32(MTRAND_OTHER_SEED, seeds[1]);
    wr32(LIBC_RAND_NEXT, seeds[2]);
    s.stageSeeds++;
    pinSubstage(seeds[0]);
}

// Brawl Online's stage clock (game-code/PPOnline/source/stage_clock.cpp): during a match, a stage
// module that reads OSGetTime gets the same fixed time on every machine (Smashville's time of day,
// Rainbow Cruise), 2001-06-13 12:30; every other caller gets the console's clock. The stage's code
// range is noted as its module loads (gfModuleInfo +0x1A the name, header +0xC the section count,
// +0x10 the section table: {offset, bit 0 executable; size}).
void onModuleLoaded(void* infoPtr)
{
    u32 info = (u32)infoPtr;
    if (!validAddr(info, 0x1D) || rd8(info + 0x1A) != 's' || rd8(info + 0x1B) != 't' || rd8(info + 0x1C) != '_')
        return;
    u32 h = rd32(rd32(info));  // gfModule* -> gfModuleHeader*
    if (!validAddr(h, 0x14))
        return;
    u32 count = rd32(h + 0xC), table = rd32(h + 0x10);
    if (table < h)
        table += h;  // an offset until the module is linked
    u32 start = 0xFFFFFFFF, end = 0;
    for (u32 i = 0; i < count && i < 32; i++) {
        u32 off = rd32(table + 8 * i), size = rd32(table + 8 * i + 4);
        if (!(off & 1) || !size)
            continue;
        u32 a = off & ~1u;
        if (a < h)
            a += h;
        if (a < start) start = a;
        if (a + size > end) end = a + size;
    }
    if (start < end) {
        pps1_clockEnd = end;  // (only the main thread changes the range; the alarm reads it)
        pps1_clockStart = start;
    }
}

// OSGetTime's replacement. Naked, using only r3-r5, cr0 and ctr, as OSGetTime itself; LR is still
// the caller's (Syriinge enters it with a plain branch).
__attribute__((naked)) void hkGetTime()
{
    asm volatile(
        "mflr 5\n\t"
        "lis 4, pps1_clockStart@ha\n\t"
        "lwz 4, pps1_clockStart@l(4)\n\t"
        "cmplw 5, 4\n\t"
        "blt 1f\n\t"
        "lis 4, pps1_clockEnd@ha\n\t"
        "lwz 4, pps1_clockEnd@l(4)\n\t"
        "cmplw 5, 4\n\t"
        "bge 1f\n\t"
        "lis 4, pps1_clockOn@ha\n\t"
        "lbz 4, pps1_clockOn@l(4)\n\t"
        "cmpwi 4, 0\n\t"
        "beq 1f\n\t"
        "lis 4, pps1_clockReads@ha\n\t"
        "lwz 5, pps1_clockReads@l(4)\n\t"
        "addi 5, 5, 1\n\t"
        "stw 5, pps1_clockReads@l(4)\n\t"
        "lis 3, 0x0009\n\t"  // 0x0009DFCD_9ADF2180: 2001-06-13 12:30 in OSGetTime's ticks (stage_clock.cpp)
        "ori 3, 3, 0xDFCD\n\t"
        "lis 4, 0x9ADF\n\t"
        "ori 4, 4, 0x2180\n\t"
        "blr\n\t"
        "1:\n\t"
        "lis 5, pps1_origGetTime@ha\n\t"
        "lwz 5, pps1_origGetTime@l(5)\n\t"
        "mtctr 5\n\t"
        "bctr\n\t");
}

void onPadThreadBody()
{
    capturePads();
    if (s.armed && s.started)
        writePads();
}

// Syriinge's inline hook stubs save r0, r3-r31 and LR, not CR, CTR, XER or the FPRs, and a hook can
// sit where any of them is live. PPS1 itself uses no FPRs (soft float), but the game functions the
// hooks call do (the camera's aspect setter, the heap, file and SD calls): the volatile f0-f13 are
// saved around the body too, as Brawlback's hooks do (Utils::SaveRegs). Each hook fixes P+ v3.2.1's
// stub first.
__attribute__((noinline)) void saveFprs(double* f)
{
    asm volatile("stfd 0,0(%0); stfd 1,8(%0); stfd 2,16(%0); stfd 3,24(%0); stfd 4,32(%0); stfd 5,40(%0); "
                 "stfd 6,48(%0); stfd 7,56(%0); stfd 8,64(%0); stfd 9,72(%0); stfd 10,80(%0); stfd 11,88(%0); "
                 "stfd 12,96(%0); stfd 13,104(%0)" ::"b"(f) : "memory");
}
__attribute__((noinline)) void restoreFprs(const double* f)
{
    asm volatile("lfd 0,0(%0); lfd 1,8(%0); lfd 2,16(%0); lfd 3,24(%0); lfd 4,32(%0); lfd 5,40(%0); "
                 "lfd 6,48(%0); lfd 7,56(%0); lfd 8,64(%0); lfd 9,72(%0); lfd 10,80(%0); lfd 11,88(%0); "
                 "lfd 12,96(%0); lfd 13,104(%0)" ::"b"(f) : "memory");
}
#define HOOK(name)                                                                                   \
    void name()                                                                                      \
    {                                                                                                \
        u32 cr, ctr, xer;                                                                            \
        double fprs[14];                                                                             \
        asm volatile("mfcr %0; mfctr %1; mfxer %2" : "=r"(cr), "=r"(ctr), "=r"(xer)::"memory");      \
        fixStub((u32*)__builtin_return_address(0));                                                  \
        saveFprs(fprs);                                                                              \
        name##Body();                                                                                \
        restoreFprs(fprs);                                                                           \
        asm volatile("mtcrf 0xff, %0; mtctr %1; mtxer %2" ::"r"(cr), "r"(ctr), "r"(xer) : "memory"); \
    }
HOOK(onSceneStart)
HOOK(onSceneExit)
HOOK(onLoopTop)
HOOK(onPadThread)
HOOK(onStageCreate)

CoreApi* installApi;  // sy_core's, kept from s1Install

// ppw_api.h PpwHost::hookAt: PPW_HOOKS_MAX inline hooks the main module fills, each calling its fn
// with the r3..r31 the stub saved (sy_core 0.6.0's stub: stwu r1,-0x90(r1) ... stmw r3,0xC(r1), bl;
// see pacing below), and saving what the stub does not (as HOOK does).
typedef void (*ModHookFn)(unsigned* regs);
ModHookFn modHookFn[PPW_HOOKS_MAX];
u32 modHookAt[PPW_HOOKS_MAX];
// One body for every slot. The stub saved neither CR, CTR, XER nor the FPRs: nothing between the
// stub's bl and here touches them (a call and a frame do not). ret is the slot's return address (in
// the stub), stubSp the stub's r1.
__attribute__((noinline)) void modHook(u32 i, u32* ret, u32* stubSp)
{
    u32 cr, ctr, xer;
    double fprs[14];
    asm volatile("mfcr %0; mfctr %1; mfxer %2" : "=r"(cr), "=r"(ctr), "=r"(xer)::"memory");
    fixStub(ret);
    saveFprs(fprs);
    unsigned* regs = ret[-6] == 0x9421FF70 && ret[-4] == 0xBC61000C ? (unsigned*)(stubSp + 0xC / 4) : 0;
    if (modHookFn[i])
        modHookFn[i](regs);
    restoreFprs(fprs);
    asm volatile("mtcrf 0xff, %0; mtctr %1; mtxer %2" ::"r"(cr), "r"(ctr), "r"(xer) : "memory");
}
// A slot: its own frame (the asm after the call keeps it from being a tail call), whose back chain is
// the stub's r1.
#define MOD_HOOK(n)                                                                                    \
    __attribute__((noinline)) void modHook##n()                                                        \
    {                                                                                                  \
        modHook(n, (u32*)__builtin_return_address(0), *(u32**)__builtin_frame_address(0));             \
        asm volatile("" ::: "memory");                                                                 \
    }
MOD_HOOK(0) MOD_HOOK(1) MOD_HOOK(2) MOD_HOOK(3) MOD_HOOK(4) MOD_HOOK(5) MOD_HOOK(6) MOD_HOOK(7)
void (*const MOD_HOOKS[PPW_HOOKS_MAX])() = {modHook0, modHook1, modHook2, modHook3,
                                            modHook4, modHook5, modHook6, modHook7};
bool hookable(u32 addr);
int hookAtFn(unsigned addr, void (*fn)(unsigned* regs))
{
    u32 i, free = PPW_HOOKS_MAX;
    for (i = 0; i < PPW_HOOKS_MAX; i++) {
        if (modHookAt[i] == addr) {
            modHookFn[i] = fn;
            return 1;
        }
        if (!modHookAt[i] && free == PPW_HOOKS_MAX)
            free = i;
    }
    if (!installApi || !fn || free == PPW_HOOKS_MAX || !validAddr(addr, 4) || !hookable(addr))
        return 0;
    modHookFn[free] = fn;
    modHookAt[free] = addr;
    installApi->syInlineHook(addr, (const void*)MOD_HOOKS[free]);
    OSReport("[PPS1] the main module hooked %08x (%u in use)\n", addr, free + 1);
    return 1;
}
int replaceFuncFn(unsigned addr, void* fn, void** orig)
{
    if (!installApi || !fn || !validAddr(addr, 4))
        return 0;
    installApi->syReplaceFunc(addr, fn, orig);
    OSReport("[PPS1] the main module replaced the function at %08x\n", addr);
    return 1;
}
int writeCodeFn(unsigned addr, unsigned word)
{
    if ((addr & 3) || !validAddr(addr, 4))
        return 0;
    *(volatile u32*)addr = word;
    ((void (*)(void*, u32))0x801D76E8)((void*)addr, 4);  // DCFlushRange
    ICInvalidateRange((void*)addr, 4);
    return 1;
}

// One logic step per loop pass (Brawl Online's GprbPacingElapsedHook at 0x800172D0 sets r20 = 1, the
// VI fields elapsed; GprbPacingStepsHook at 0x8001730C also sets the accumulator gfApplication+0xFC
// to the rate at +0xF8, so the pass makes exactly one gameProc call). The stub stored r3-r31 at
// 0xC(its r1) (stmw r3,0xC(r1)) and lmw restores them after we return: r20 is at 0x50, r23 (the
// gfApplication) at 0x5C. The stub's r1 is our frame's back chain (we have a frame: fixStub is a
// real call). Only with the stub sy_core 0.6.0 makes: stwu r1,-0x90(r1) ... stmw r3,0xC(r1), bl.
// Inlined into each hook so that frame 0 / return address 0 are the hook's own (a separate call
// could become a tail call with no frame of its own).
static inline __attribute__((always_inline)) void pacing(bool steps)
{
    u32 cr, ctr, xer;
    asm volatile("mfcr %0; mfctr %1; mfxer %2" : "=r"(cr), "=r"(ctr), "=r"(xer)::"memory");
    u32* ret = (u32*)__builtin_return_address(0);
    fixStub(ret);
    if ((s.armed && s.started) || s.paceOnce) {
        if (ret[-6] != 0x9421FF70 || ret[-4] != 0xBC61000C) {
            s.header.pacingSkipped++;
        } else {
            u32* stub = *(u32**)__builtin_frame_address(0);
            stub[0x50 / 4] = 1;  // r20
            if (steps) {
                u32 app = stub[0x5C / 4];  // r23
                if (validAddr(app + 0xF8, 8)) {
                    *(volatile u32*)(app + 0xFC) = *(volatile u16*)(app + 0xF8);
                    s.header.accumWrites++;
                }
            }
        }
    }
    asm volatile("mtcrf 0xff, %0; mtctr %1; mtxer %2" ::"r"(cr), "r"(ctr), "r"(xer) : "memory");
}

__attribute__((noinline)) void onPacingElapsed() { pacing(false); }
__attribute__((noinline)) void onPacingSteps() { pacing(true); }

// A hook replaces one instruction and runs it from a trampoline, unrelocated: never hook a
// relative branch (opcodes 16, 18).
bool hookable(u32 addr)
{
    u32 op = *(volatile u32*)addr >> 26;
    return op != 16 && op != 18;
}

// ---- the main module loader (was online/wii/loader.cpp, the PPWNET plugin)

typedef void* (*GetHeapFn)(int heap);
typedef void* (*ModuleCreateFn)(void* heap, void* buffer, u32 size);
typedef void* (*PoolCreateFn)(void* at, u32 size, const char* name);
typedef int (*UnlinkFn)(void* header);
typedef u32 (*MaxFreeFn)(void* pool);
const GetHeapFn HEAP_GET = (GetHeapFn)0x800249CC;                 // gfHeapManager::getHeap(HeapType)
const ModuleCreateFn MODULE_CREATE = (ModuleCreateFn)0x800264D8;  // gfModule::create(heap, buf, size)
const PoolCreateFn POOL_CREATE = (PoolCreateFn)0x800259A4;        // gfMemoryPool::create(at, size, name)
const UnlinkFn OS_UNLINK = (UnlinkFn)0x801DDEAC;                  // OSUnlink(OSModuleHeader*)
const MaxFreeFn HEAP_MAX_FREE = (MaxFreeFn)0x8002606C;            // gfMemoryPool::getMaxFreeBlockSize
// The main module's read buffer: 256 KB (PPWNET_main.rel is about 232 KB), and 384 KB for a later,
// larger release. Freed once the main module is linked.
const u32 MAIN_READ = 256 * 1024, MAIN_READ_MAX = 384 * 1024;
const u32 UPD_FILE_MAX = 96 * 1024;  // PPWUPD.rel (about 62 KB)
typedef const PpwMain* (*MainPrologFn)(const PpwHost*);
typedef const PpwUpd* (*UpdPrologFn)(const PpwHost*);
int hostUpdate(char version[24])
{
    copy(version, updVersion, sizeof(updVersion));
    return updKind;
}
const PpwHost HOST = {PPW_API_MAGIC, PPW_API_VERSION, ioStep, paceOnceFn, localPadFn, hostUpdate, hookAtFn,
                      replaceFuncFn, writeCodeFn, musicFn};

void loaderNote(const char* text)
{
    OSReport("[PPS1] %s\n", text);
    writeSdText("ppwnet_loader.txt", text);
}

// The Network heap's free list (gfMemoryPool: the sentinel block at +0x20, each free block's header
// {pool, size with the 0x20-byte header, next free}, in address order and back to the sentinel at
// the end): its total, its block count, the largest block and where it is, and the first blocks.
int heapWalk(char* o)
{
    u8* pool = (u8*)HEAP_GET(HEAP_NETWORK);
    if (!validAddr((u32)pool, 0x30))
        return sprintf(o, "Network heap: not found");
    const u32 sentinel = *(u32*)(pool + 0x20);
    u32 total = 0, count = 0, largest = 0, largestAt = 0;
    char* const start = o;
    char list[160];
    char* l = list;
    list[0] = 0;
    for (u32 b = rd32(sentinel + 8), prev = sentinel; validAddr(b, 0x20) && b > prev && count < 400;
         prev = b, b = rd32(b + 8)) {
        const u32 size = rd32(b + 4) - 0x20;
        total += size;
        if (size > largest) {
            largest = size;
            largestAt = b;
        }
        if (count < 8)
            l += sprintf(l, " %08x:%u", b, size);
        count++;
    }
    o += sprintf(o, "Network heap free %u in %u blocks, largest %u at %08x (getMaxFreeBlockSize %u); first:%s", total,
                 count, largest, largestAt, HEAP_MAX_FREE(pool), list);
    return (int)(o - start);
}

// ---- the updater (PPWUPD.rel, online/wii/update.cpp)
//
// It runs at boot, inside this plugin's load (ppo::load: sy_core links plugins from a gfTask's process
// in the game's first loop passes, before the title screen), before PPOnline and the main module are
// linked, so a release it installs is the one this boot links: no restart. It is linked into one block
// of the Network heap (the file at its start, a gfMemoryPool over the rest for its gfModule block),
// stepped in a loop until its check is over, unlinked (OSUnlink: nothing imports from it) and the block
// freed, before anything else is taken from the heap: PPOnline and the main module land where they
// would without it. It installs no hooks and starts the network itself; the main module keeps none of
// its code, only what PPS1 hands on of its result (PpwHost::update). One check per boot.
const u32 UPD_BLOCK = 192 * 1024;  // the file (at most UPD_FILE_MAX), then the pool its module is made in
const u32 UPD_HOLD_MS = 90 * 1000; // the whole check at most; the updater's own limits come first
const u32 TICKS_PER_MS = 60750;    // OSGetTick: the 243 MHz bus / 4

void updSay(const char* text)
{
    OSReport("[PPS1] %s\n", text);
    u32 n = 0, len = 0;
    while (updNote[n])
        n++;
    while (text[len] && len < sizeof(updNote) - 2)
        len++;
    if (n + len + 2 > sizeof(updNote))
        n = 0;  // started over: the card has the earlier lines
    copy(updNote + n, text, len);
    updNote[n + len] = '\n';
    updNote[n + len + 1] = 0;
    updNoteNew = true;
}

// Every table of the REL (the section table, each section, the import table and each import's
// relocations, to its end mark) lies inside the n bytes read. OSLink trusts them: a PPWUPD.rel cut
// short on the card would have it read past the file, into the pool the module goes in. (From a slot
// the file's hash is checked first; the hand-installed file has only this.)
bool relFits(const u8* r, u32 n)
{
    const u32 count = *(const u32*)(r + 0x0C), table = *(const u32*)(r + 0x10);
    const u32 rel = *(const u32*)(r + 0x24), imp = *(const u32*)(r + 0x28), impSize = *(const u32*)(r + 0x2C);
    if (count > 64 || table > n || count * 8 > n - table || rel > n || imp > n || impSize > n - imp ||
        *(const u32*)(r + 0x48) > n)
        return false;
    for (u32 i = 0; i < count; i++) {
        const u32 at = *(const u32*)(r + table + i * 8) & ~1u, size = *(const u32*)(r + table + i * 8 + 4);
        if (at && (at > n || size > n - at))
            return false;
    }
    // Each import's relocations run to an R_RVL_STOP (type 203) inside the file.
    for (u32 i = 0; i + 8 <= impSize; i += 8) {
        u32 at = *(const u32*)(r + imp + i + 4);
        while (at <= n - 8 && r[at + 2] != 203)
            at += 8;
        if (at > n - 8)
            return false;
    }
    return true;
}

// The n bytes read from a slot are the file its installed.txt names (size and SHA-256).
bool slotFileOk(const void* buf, u32 n, u32 size, const u8* sha)
{
    u8 digest[32];
    PpwSha256 h;
    ppw_sha256_init(&h);
    ppw_sha256_update(&h, buf, n);
    ppw_sha256_final(&h, digest);
    return n == size && upd_same(digest, sha, 32);
}

// This boot's PPWUPD.rel (ppo::dir) read into buf and linked in a pool over the rest of it (cap bytes
// in all). 0 when it is linked (*u its table, *header its OSModuleHeader), else why not.
const char* tryUpdater(u8* buf, u32 cap, int& n, u32& asks, u32& header, const PpwUpd*& u)
{
    char path[64];
    sprintf(path, "%s%sPPWUPD.rel", MOD_PATCH_DIR, ppo::dir);
    void* f = FAFopen(path, "r");
    if (!f)
        return "is not there";
    n = FAFread(buf, 1, UPD_FILE_MAX, f);
    FAFclose(f);
    if (n <= 0x4C || (u32)n >= UPD_FILE_MAX || *(u32*)buf != 21300 || !relFits(buf, (u32)n))
        return "is not a whole PPWUPD.rel";
    if (ppo::slot && !slotFileOk(buf, (u32)n, ppo::updSize, ppo::updSha))
        return "is not the file its installed.txt names";
    // gfModule::create asks fixSize (+0x48) + .bss (+0x20) + 0xCC in one block; the pool's own header
    // and its block headers take about 0xA0 more.
    asks = *(u32*)(buf + 0x48) + *(u32*)(buf + 0x20) + 0xCC;
    const u32 poolAt = ((u32)buf + (u32)n + 31) & ~31u, poolSize = (u32)buf + cap - poolAt;
    void* pool = poolSize > 0x200 ? POOL_CREATE((void*)poolAt, poolSize, "PPWUPD") : 0;
    if (!pool || HEAP_MAX_FREE(pool) < asks + 0x40)
        return "does not fit in its block";
    u32** module = (u32**)MODULE_CREATE(pool, buf, (u32)n);
    if (!module || !*module)
        return "was refused by gfModule::create";
    // Never call into a file OSLink refused (it is then not on the module list either): loadMain's check.
    header = (u32)*module;
    const u32 prologAt = (*module)[0x34 / 4];
    if (prologAt < header || prologAt >= header + (u32)n)
        return "was not linked by the game";
    u = ((UpdPrologFn)prologAt)(&HOST);
    if (!u || u->magic != PPW_UPD_MAGIC || u->version < PPW_UPD_VERSION) {
        OS_UNLINK((void*)header);
        return "is not the version this plugin calls (unlinked again)";
    }
    return 0;
}

// Links this boot's PPWUPD.rel and, with check, runs its check to the end: step() in a loop, 1 ms
// apart, for at most UPD_HOLD_MS (the boot is held here: the screen shows what the game showed last);
// then unlinks it and frees its block. Without check it is only linked and unlinked again: after an
// install, the new release's updater must have linked before its boot can be confirmed (confirmStep).
void runUpdater(bool check)
{
    static const char* const KINDS[] = {"nothing installed", "installed", "needs a manual install", "failed"};
    char line[640];
    updLinked = false;
    u8* block = (u8*)HEAP_ALLOC(HEAP_NETWORK, UPD_BLOCK);
    if (!block) {
        updSay("PPS1 updater: no room for PPWUPD.rel in the Network heap: no update check this boot");
        return;
    }
    int n = 0;
    u32 asks = 0, header = 0;
    const PpwUpd* u = 0;
    const char* no = tryUpdater(block, UPD_BLOCK, n, asks, header, u);
    char* o = line + sprintf(line, "PPS1 updater: %sPPWUPD.rel (%d bytes, asks %u) %s", ppo::dir, n, asks,
                             no ? no : "linked");
    if (no) {
        o += sprintf(o, ": no update check this boot. ");
    } else {
        o += sprintf(o, " at %08x in the block %08x (%u bytes)", header, (u32)block, UPD_BLOCK);
        if (check) {
            ppo::crumb("the update check (PPWUPD.rel) runs; its steps: ppw_update.txt");
            u32 last = OSGetTick(), rem = 0, ms = 0;
            int more;
            while ((more = u->step()) != 0 && ms < UPD_HOLD_MS) {
                OSSleepTicks(TICKS_PER_MS);
                const u32 now = OSGetTick();
                rem += now - last;
                last = now;
                ms += rem / TICKS_PER_MS;
                rem %= TICKS_PER_MS;
            }
            u->stop(more ? "PPS1 cut the check at 90 s" : 0);
            updKind = u->result(updVersion);
            if (updKind < PPW_UPD_NONE || updKind > PPW_UPD_FAILED)
                updKind = PPW_UPD_FAILED;
            o += sprintf(o, "; the check held the boot %u ms (OSGetTick): %s%s%s", ms, KINDS[updKind],
                         updKind == PPW_UPD_INSTALLED || updKind == PPW_UPD_MANUAL ? " " : "",
                         updKind == PPW_UPD_INSTALLED || updKind == PPW_UPD_MANUAL ? updVersion : "");
        } else {
            o += sprintf(o, "; only linked (the release installed this boot)");
        }
        const int r = OS_UNLINK((void*)header);
        updLinked = true;
        o += sprintf(o, "; OSUnlink %d. ", r);
    }
    // The block may hold code next (PPOnline is linked into the Network heap on a Wii): the updater's
    // lines out of the instruction cache.
    ICInvalidateRange(block, UPD_BLOCK);
    HEAP_FREE(block);
    o += sprintf(o, "Block freed: ");
    heapWalk(o);
    updSay(line);
}

// Reads PPWNET_main.rel from this boot's folder (ppo::dir: pf/ppwnet/, or the update slot ppo::load
// chose) into the Network heap and links it there as sy_core links plugins (gfModule::create). From a
// slot, the bytes read must be the ones its installed.txt names (checked at boot too). Without the
// file PPS1 stays in record mode.
void loadMain()
{
    char path[64], line[400];
    sprintf(path, "%s%sPPWNET_main.rel", MOD_PATCH_DIR, ppo::dir);
    u32 cap = MAIN_READ;
    u32* buf = 0;
    int n = 0;
    // 256 KB first, the block a boot before the updater took (the same place, so the same hole when
    // it is freed); a file that fills it is read again into 384 KB.
    for (;;) {
        void* f = FAFopen(path, "r");
        if (!f) {
            sprintf(line, "PPS1 loader: no %sPPWNET_main.rel: record mode only", ppo::dir);
            loaderNote(line);
            return;
        }
        buf = (u32*)HEAP_ALLOC(HEAP_NETWORK, cap);
        if (!buf) {
            FAFclose(f);
            loaderNote("PPS1 loader: no room in the Network heap to read PPWNET_main.rel: record mode only");
            return;
        }
        n = FAFread(buf, 1, cap, f);
        FAFclose(f);
        if ((u32)n < cap || cap == MAIN_READ_MAX)
            break;
        HEAP_FREE(buf);
        cap = MAIN_READ_MAX;
    }
    if (n <= 0x40 || (u32)n >= cap) {
        HEAP_FREE(buf);
        sprintf(line, "PPS1 loader: read %d bytes of PPWNET_main.rel (expected 64 bytes to 384 KB): record mode only", n);
        loaderNote(line);
        return;
    }
    if (ppo::slot && !slotFileOk(buf, (u32)n, ppo::mainSize, ppo::mainSha)) {
        HEAP_FREE(buf);
        sprintf(line, "PPS1 loader: %sPPWNET_main.rel (%d bytes) is not the file its installed.txt names: not "
                      "loaded (delete pf/ppwnet/slot1 and slot2 on a PC to go back to the hand-installed files)",
                ppo::dir, n);
        loaderNote(line);
        return;
    }
    u32** module = (u32**)MODULE_CREATE(HEAP_GET(HEAP_NETWORK), buf, (u32)n);
    HEAP_FREE(buf);  // gfModule::create copied what it keeps
    if (!module || !*module) {
        loaderNote("PPS1 loader: gfModule::create failed for PPWNET_main.rel: record mode only");
        return;
    }
    // OSLink makes the header's prolog an address only if it linked the module (it refuses one whose
    // image is less aligned than the REL asks): never call into an unlinked file.
    u32 prologAt = (*module)[0x34 / 4];
    if (prologAt < (u32)*module || prologAt >= (u32)*module + (u32)n) {
        sprintf(line, "PPS1 loader: the game did not link PPWNET_main.rel (prolog %08x, module %08x): record mode only", prologAt, (u32)*module);
        loaderNote(line);
        return;
    }
    MainPrologFn prolog = (MainPrologFn)prologAt;
    const PpwMain* api = prolog(&HOST);
    // A newer main module than this PPS1 is fine: the table only grows (ppw_api.h).
    if (!api || api->magic != PPW_API_MAGIC || api->version < PPW_MAIN_MIN) {
        sprintf(line, "PPS1 loader: %sPPWNET_main.rel (%d bytes) is not the version this plugin calls (table %08x): "
                      "record mode only. Install the PPS1.rel and PPWNET_main.rel of one build.", ppo::dir, n, (u32)api);
        loaderNote(line);
        return;
    }
    mainApi = api;
    char* o = line + sprintf(line, "PPS1 loader: %sPPWNET_main.rel (%d bytes) linked at %08x, API %u, read buffer "
                                   "(%u bytes) freed. ", ppo::dir, n, (u32)*module, api->version, cap);
    heapWalk(o);
    loaderNote(line);
}

// The boot's confirmation (boot.txt "confirmed 1"; online/update_slots.h): once this boot's release
// has run 30 s on the menus (1800 loop passes outside matches) since the main module linked, with its
// updater linked at boot, and the main module's network up, or known not to come up (no account, or
// its start failed), or 120 s passed. A release that crashes, or whose main module or updater does not
// link, never reaches its main module's first second (boot.txt "reached"), and two boots like that
// roll it back (ppo::chooseSlot); a boot turned off after that second counts nothing either way.
void confirmStep()
{
    static u32 menuPasses;
    UpdBoot& b = ppo::boot;
    if (!b.present || b.confirmed || !ppo::loaded || (ppo::slot && !updLinked) || inMeleeScene())
        return;
    ++menuPasses;
    char text[400];
    // About 1 s in, the release has linked and runs: from now on a power-off before the confirmation
    // is not held against it (boot.txt "reached 1"; upd_boot_count).
    if (menuPasses == 60 && ppo::slot) {
        b.reached = 1;
        if (upd_boot_format(&b, text, sizeof(text)))
            writeSdText("pf/ppwnet/boot.txt", text);
    }
    const int net = mainApi->netState();
    if (menuPasses < 1800 || (net == 0 && menuPasses < 7200))
        return;
    b.confirmed = 1;
    if (upd_boot_format(&b, text, sizeof(text)))
        writeSdText("pf/ppwnet/boot.txt", text);
    char* o = text + sprintf(text, "this boot (serial %u, %s) confirmed after %u loop passes on the menus (network %s). ",
                             b.serial, b.slot ? (b.slot == 1 ? "slot 1" : "slot 2") : "the hand-installed files",
                             menuPasses, net > 0 ? "up" : net < 0 ? "not coming up" : "still starting");
    heapWalk(o);
    updSay(text);
}

// ---- the lobby glue's hooks (API 3, online/wii/lobby.cpp)

// sqVsMelee's setup: in session mode the main module writes the session's setup into the CSS
// records and the rules first (holding the game until the host has decided it), and the match is
// set up on the stage it returns; then what upstream writes into the match the setup made.
typedef void (*VsSetupFn)(void* seq, int stageKind);
VsSetupFn origVsSetup;
void hkVsSetup(void* seq, int stageKind)
{
    const bool glue = sessionOn();
    if (glue)
        stageKind = mainApi->vsSetup(stageKind);
    origVsSetup(seq, stageKind);
    if (glue)
        mainApi->vsSetupDone();
}

}  // namespace

// fn_801104C4 gives each player's controller its layout at the match's start (OMA:1866-1874): in a
// session match each port gets its player's layout from the setup (online_match.cpp
// pponline_setPadConfig 1902-1916, without its vBrawl C-stick conversion: P+ has the hook it is for).
typedef void (*PadConfigSetFn)(void* cfg, int player, int pad, const u8* layout);
extern "C" void pps1_setPadConfig(void* cfg, int player, int pad, const u8* layout)
{
    const u8* own = sessionOn() ? mainApi->padLayout(player) : 0;
    ((PadConfigSetFn)0x8004A2C8)(cfg, player, pad, own ? own : layout);
}
// OMA hookPadConfigSet (1920-1934): the call's arguments are in r3-r6; the function saved LR.
__attribute__((naked)) void hookPadConfigSet()
{
    asm volatile("lis 12, pps1_setPadConfig@ha\n\t"
                 "addi 12, 12, pps1_setPadConfig@l\n\t"
                 "mtctr 12\n\t"
                 "bctrl\n\t"
                 "lis 12, 0x8011\n\t"
                 "ori 12, 12, 0x0554\n\t"
                 "mtctr 12\n\t"
                 "bctr\n\t");
}

// No snapshot in a session match (OMA pponline_noSnapshot 1573-1578, hookSnapshot 1583-1600): the
// NAND album write is one machine's alone and stalls it.
// sel_char's ready check (fn_10_AA74, text+0xAA74): Versus needs two entered panels (text+0xAB5C
// cmpwi r6,2, which P+'s "1 Player Matches in Time Mode only" GCT code replaces, so a lone player
// can start only on Time). In a session's menus our player alone may start on any rule: the lobby
// glue writes both players at sqVsMelee's setup. Hooked on the bge after it (text+0xAB60 =
// 0x8068D424; P+'s C2 code owns 0x8068D420 and branches back here with its cr0). r12, cr1 and ctr
// are dead there; r3 and r0 are live.
extern "C" {
u8 pps1_cssOneEntry = 0;
}
__attribute__((naked)) void hookCssEntries()
{
    asm volatile("lis 12, pps1_cssOneEntry@ha\n\t"
                 "lbz 12, pps1_cssOneEntry@l(12)\n\t"
                 "cmpwi 1, 12, 0\n\t"
                 "beq 1, 1f\n\t"
                 "cmpwi 1, 6, 1\n\t"      // a session's menus: one entered panel is enough
                 "bge 1, 2f\n\t"
                 "1:\n\t"
                 "bge 0, 2f\n\t"          // the original bge, on P+'s / Brawl's cr0
                 "lis 12, 0x8068\n\t"
                 "ori 12, 12, 0xD428\n\t" // not ready
                 "mtctr 12\n\t"
                 "bctr\n\t"
                 "2:\n\t"
                 "lis 12, 0x8068\n\t"
                 "ori 12, 12, 0xD448\n\t" // the remaining checks
                 "mtctr 12\n\t"
                 "bctr\n\t");
}

// The character select run without its start.
// PPOnline's CSS tick runs from the pad update and goes by the scene manager's current scene's
// name alone; when the CSS comes back with the game's setup already in SESSION (Direct, after the
// picker's stage select) it leaves at once (leaveCss: gfSceneManager +0x288 = 2) before the scene
// manager has started the CSS. gfSceneManager::process (0x8002D1DC) then skips the module load and
// scSelctCharacter::start but still calls its process (0x8002D278) before its exit. The process
// (sora_scene fn_1_D240, 0x806C8794) finds no task (+0x400 = 0, as the last exit left it) and polls
// its file loader, +0x414, which the last exit set to 0: isReady (fn_1_3E50) does lbz r4,0x1C(r3)
// at 0x806BF3B8 on 0. Dolphin with the MMU off reads 0 there (not ready: the process returns 0);
// a Wii takes a DSI (DAR 0x1C; AsyncRSP's hook on the call at 0x806C87B8 is in the stack). Hooked
// on the load of +0x414: with no loader, the process's own "not loaded yet" return (0x806C88E0,
// its epilogue with r3 = 0), which is what Dolphin did. Else on to 0x806C87B8 (AsyncRSP's hook on
// the isReady call). r12, ctr and cr0 are dead there; LR too on the skip path (the epilogue
// reloads it). sora_scene is resident at .text 0x806BB554 (AsyncRSP and PPOnline rely on it too).
extern "C" {
u32 pps1_cssUnstarted = 0;
void pps1_noteCssUnstarted()
{
    ++pps1_cssUnstarted;
    OSReport("[PPS1] the CSS was left before its start: its process skipped (%u)\n", pps1_cssUnstarted);
}
}
__attribute__((naked)) void hookCssUnstarted()
{
    asm volatile("lwz 3, 0x414(3)\n\t"     // the original instruction
                 "cmpwi 3, 0\n\t"
                 "beq 1f\n\t"
                 "lis 12, 0x806C\n\t"
                 "ori 12, 12, 0x87B8\n\t" // the isReady call
                 "mtctr 12\n\t"
                 "bctr\n\t"
                 "1:\n\t"
                 "lis 12, pps1_noteCssUnstarted@ha\n\t"
                 "addi 12, 12, pps1_noteCssUnstarted@l\n\t"
                 "mtctr 12\n\t"
                 "bctrl\n\t"
                 "lis 12, 0x806C\n\t"
                 "ori 12, 12, 0x88E0\n\t" // return 0: not loaded yet
                 "mtctr 12\n\t"
                 "bctr\n\t");
}

extern "C" int pps1_noSnapshot() { return s.armed && s.sessionMatch ? 1 : 0; }
__attribute__((naked)) void hookSnapshot()
{
    asm volatile("lis 12, pps1_noSnapshot@ha\n\t"
                 "addi 12, 12, pps1_noSnapshot@l\n\t"
                 "mtctr 12\n\t"
                 "bctrl\n\t"
                 "cmpwi 3, 0\n\t"
                 "lis 12, 0x800F\n\t"
                 "beq 1f\n\t"
                 "ori 12, 12, 0x1728\n\t"
                 "mtctr 12\n\t"
                 "bctr\n\t"
                 "1:\n\t"
                 "cmpwi 30, 0\n\t"
                 "ori 12, 12, 0x16E0\n\t"
                 "mtctr 12\n\t"
                 "bctr\n\t");
}

// ---- costume scratch
// P+ decompresses every costume through a block of the Network heap (CompressPAC.asm, li r9,6 @
// 0x8084FE2C); our main module lives there too, so a costume bigger than its largest free block
// (default Sheik 975 KB) hung the load. The one alloc of that block (0x80015CBC in fn_800158D8,
// freed again in the same call) comes here: the Network heap when the block fits, as before, else
// FighterTechqniq (Brawl's own choice before P+), else StageResoruce, else the heaps of fighters 4 and 3: in a
// match (Zelda and Sheik change) the first two can be full on a big stage. Nothing simulated changes.
const u32 SCRATCH_SITE = 0x80015CBC;
const u32 SCRATCH_ORIG = 0x4800FF9D;  // bl 0x80025C58, gfMemoryPool::alloc(pool, size, align)
u32 scratchMoved = 0, scratchStuck = 0;

extern "C" void* pps1_scratchAlloc(void* pool, u32 size, int align)
{
    typedef void* (*PoolAllocFn)(void* pool, u32 size, int align);
    typedef u32 (*MaxFreeFn)(void* pool);
    typedef void* (*GetHeapFn2)(int heap);
    const PoolAllocFn alloc = (PoolAllocFn)0x80025C58;
    const MaxFreeFn maxFree = (MaxFreeFn)0x8002606C;  // gfMemoryPool::getMaxFreeBlockSize
    const GetHeapFn2 getHeap = (GetHeapFn2)0x800249CC;
    const u32 room = size + 0x40;
    if (pool && pool == getHeap(HEAP_NETWORK) && maxFree(pool) >= room)
        OSReport("[PPS1] costume scratch %u bytes: fits the Network heap (%u)\n", size, maxFree(pool));
    if (pool && pool == getHeap(HEAP_NETWORK) && maxFree(pool) < room) {
        static const int ids[] = {0x1F /* FighterTechqniq */, 0x11 /* StageResoruce */, 0x15, 0x14 /* Fighter4, 3 */};
        void* use = 0;
        for (u32 i = 0; i < sizeof(ids) / sizeof(ids[0]) && !use; ++i) {
            void* p = getHeap(ids[i]);
            if (p && maxFree(p) >= room)
                use = p;
        }
        OSReport("[PPS1] costume scratch %u bytes: Network heap has %u, %s\n", size, maxFree(pool),
                 use ? (use == getHeap(0x1F)   ? "taken from FighterTechqniq"
                        : use == getHeap(0x11) ? "taken from StageResoruce"
                                               : "taken from an empty fighter's")
                     : "no heap has room (the load will hang)");
        if (use) {
            pool = use;
            ++scratchMoved;
        } else {
            ++scratchStuck;
        }
    }
    return alloc(pool, size, align);
}

void patchScratchAlloc()
{
    typedef void (*CacheFn)(void* p, u32 n);
    volatile u32* site = (volatile u32*)SCRATCH_SITE;
    if (*site != SCRATCH_ORIG) {
        OSReport("[PPS1] costume scratch: 0x80015CBC holds %08x, not the expected call: not patched\n", *site);
        return;
    }
    *site = 0x48000001 | (((u32)pps1_scratchAlloc - SCRATCH_SITE) & 0x03FFFFFC);
    ((CacheFn)0x801D76E8)((void*)SCRATCH_SITE, 4);  // DCFlushRange
    ((CacheFn)0x801D77CC)((void*)SCRATCH_SITE, 4);  // ICInvalidateRange
}

// ---- PPOnline: Brawl Online's online menus, linked by us
//
// /Project+/pf/ppwnet/PPOnlineMain.rel (online/ppo/build.sh: BO's PPOnline game code, unchanged,
// Project+ only) is linked here, at boot from PPS1's _prolog, at the moment BO's own loader links it
// (upstream game-code/PPOnlineLoader/source/loader.cpp, MIT, _prolog 447-453). BO's PPOnline.rel
// must never be installed on a Wii: its loader puts the plugin in the MEM2 IOS keeps for itself, and
// its only guard (iosRoom, loader.cpp:313) passes on a real Wii.
//
// Why here and not in the main module: the plugin installs every hook in its _prolog through the
// CoreApi it is given (PPOnline/source/rel.cpp _prolog), which only a Syriinge plugin gets, at boot,
// before the hooked modules load; our main module is linked 20 s after boot, too late for the boot
// and menu hooks. And the thunks must be in MEM1 (below), which PPS1 is.
//
// Where: one gfModule::create (one block of fixSize + .bss + 0xCC) from the Sound heap's free space
// (727 KB free in every logged scene, outside BO's rollback set), else
// the Network heap; never IOS memory. The file is read into MenuInstance, where sy_core reads
// plugins (Syriinge plugin.cpp loadPlugin), and freed once linked.
//
// The plugin runs from MEM2, more than 32 MB from the game's code, so every hook goes through a
// thunk in MEM1 (loader.cpp 15-21): this ThunkApi is a port of loader.cpp's (98-292) with its
// fixInlineStub (P+ v3.2.1's swapped inline stub words, 23-42), fixStub and pointAtThunk (the low
// aliases, 59-73). Not ported: pluginHeap (the IOS pool, 304-345) and leaveModuleList (the loader's
// own module, 386-404; ours is PPS1, which stays). PPOnline stays on the OS module list: the main
// module's PPOM backend finds its block there, as Dolphin's GameBridge does.
namespace ppo {
typedef void (*CacheFn)(void* p, u32 n);
const CacheFn DC_FLUSH = (CacheFn)0x801D76E8;       // DCFlushRange
const CacheFn IC_INVALIDATE = (CacheFn)0x801D77CC;  // ICInvalidateRange
typedef void* (*NewFn)(u32 size);
const NewFn OPERATOR_NEW = (NewFn)0x8000C8AC;       // operator new(u32): the default heap
typedef u32 (*MaxFreeFn)(void* pool);
const MaxFreeFn MAX_FREE = (MaxFreeFn)0x8002606C;   // gfMemoryPool::getMaxFreeBlockSize
const int HEAP_SOUND = 5, HEAP_MENU_INSTANCE = 0x2A, HEAP_THREAD = 0x3A;
const u32 REL_ID = 20560;          // PPOnline/Makefile RELID: the PPOM block's module
const u32 MAX_FILE = 512 * 1024;   // the read buffer (Project+ only 365 KB, BO's full build 406 KB)
// What the Sound heap must keep free after the plugin. At this point in the boot P+ on Dolphin has
// about 1.76 MB free there, a real Wii only 776 KB (2026-12-20); the Sound heap then fills by about
// 1 MB more by the main menu. With 256 KB kept, the Wii's Direct CSS ran out of it and crashed
// (437 KB left after the plugin). 1 MB: the Wii takes the Network heap, Dolphin keeps the Sound heap.
const u32 SOUND_KEEP = 0x100000;
const u32 POOL_SLACK = 0x40;       // the pool's own block header

// The objects Brawl's Wi-Fi login makes and BO's faked login never does.
// muWifiInterfaceTask::connect (0x800C9B44) calls Network::create (0x801462C0),
// which makes g_Network's four objects (0x8049EBE0 +0x30..+0x3C) in the Network heap; three are
// also in r13 globals. BO's login skips connect, so all stay 0, and the Wi-Fi CSS's task code reads
// and writes through them: at each CSS entry 0x801491E8 (stw to the DWC manager +0x3498, the
// winning percentage) and 0x80145BB8 (lwz from the match object +0x20). Dolphin with the MMU off
// reads 0 there and drops the stores; a Wii takes a DSI (2026-12-20, WITH FRIENDS -> DIRECT 1V1).
// Zeroed blocks of the objects' sizes stand in: every read still gives 0, as on Dolphin, and the
// stores land in them. Nothing compares these pointers with 0 but Network::create (which would
// replace them) and Network's shutdown (0x80146574, only past state 0, which only create leaves);
// the four field checks (0x800C9D44, 0x800CD51C, 0x800CF390, 0x800D0150) read 0 from either.
struct StandIn {
    u32 global;  // its r13 global, or 0
    u32 field;   // its g_Network field
    u32 size;    // what Network::create allocates for it
};
const u32 G_NETWORK = 0x8049EBE0;
const StandIn STAND_INS[] = {
    {0x805A0434, 0x30, 0x3558},  // DWC manager (constructor 0x80149AA0), r13-0x3FEC
    {0x805A0390, 0x34, 0x045C},  // 0x8013D8A8's object, r13-0x4090
    {0x805A03A8, 0x38, 0x486C},  // the match object (0x80143ACC), r13-0x4078
    {0, 0x3C, 0x0110},           // made in Network::create itself
};

// loader.cpp:100-103 (THUNKS 128 there; PPOnline has about 100 hook calls; the loader logs how many it used).
const int THUNKS = 160;
const u32 FIX_STUB_MAX = 0x80;
const u32 LOW_ALIAS_END = 0x81000000;
u32 (*thunks)[4] = 0;
u32* fixStubCopy = 0;
int used = 0;
bool outOfThunks = false;
CoreApi* coreApi = 0;
char note[1280];  // the loader's result (about 720 bytes at most), written to /Project+/ppo_loader.txt at the first loop top
bool loaded = false;
char dir[24] = "pf/ppwnet/";
int slot = 0;
u32 mainSize = 0, updSize = 0;
u8 mainSha[32], updSha[32];
UpdBoot boot;

// loader.cpp fixInlineStub (115-143): run from its copy in the thunk block, never from here.
extern "C" __attribute__((naked)) void ppo_fixInlineStub()
{
    asm volatile(
        "mflr 12\n\t"
        "lwz 0, 0(12)\n\t"
        "xoris 0, 0, 0x8001\n\t"
        "cmplwi 0, 0x0008\n\t"
        "bnectr\n\t"
        "lwz 0, 8(12)\n\t"
        "xoris 0, 0, 0x8001\n\t"
        "cmplwi 0, 0x0094\n\t"
        "bnectr\n\t"
        "lis 0, 0x8001\n\t"
        "ori 0, 0, 0x0094\n\t"
        "stw 0, 0(12)\n\t"
        "lis 0, 0x8001\n\t"
        "ori 0, 0, 0x0008\n\t"
        "stw 0, 8(12)\n\t"
        "li 0, 8\n\t"
        "dcbst 0, 12\n\t"
        "dcbst 12, 0\n\t"
        "sync\n\t"
        "icbi 0, 12\n\t"
        "icbi 12, 0\n\t"
        "isync\n\t"
        "bctr\n\t");
}

const u32 LWZ_R0_8 = 0x80010008, LWZ_R0_94 = 0x80010094;

// loader.cpp fixStub (151-165): fixInlineStub's fix made where sy_core placed the stub.
void fixPlacedStub(u32 target, const void* thunk)
{
    if (!thunk)
        return;
    const u32 b = *(const u32*)target;
    if ((b & 0xFC000003) != 0x48000000)
        return;
    s32 disp = (s32)(b & 0x03FFFFFC);
    if (disp & 0x02000000)
        disp -= 0x04000000;
    u32* bl = (u32*)(target + disp) + 6;
    if (*bl != (0x48000001 | (((u32)thunk - (u32)bl) & 0x03FFFFFC)))
        return;
    if (bl[1] != LWZ_R0_8 || bl[3] != LWZ_R0_94)
        return;
    bl[1] = LWZ_R0_94;
    bl[3] = LWZ_R0_8;
    DC_FLUSH(bl, 16);
    IC_INVALIDATE(bl, 16);
}

// loader.cpp makeThunks (169-198): the block from the Thread heap (below 0x81000000, reachable
// from the low aliases), else the default heap.
bool makeThunks()
{
    if (thunks)
        return true;
    const u32* stub = (const u32*)&ppo_fixInlineStub;
    u32 words = 0;
    while (words < FIX_STUB_MAX / 4 && stub[words] != 0x4E800420)  // bctr
        words++;
    if (words >= FIX_STUB_MAX / 4) {
        OSReport("[PPS1] PPOnline: fixInlineStub has no end\n");
        return false;
    }
    words++;
    const u32 size = THUNKS * 16 + FIX_STUB_MAX;
    u32* block = (u32*)HEAP_ALLOC(HEAP_THREAD, size);
    if (block && (u32)block + size > LOW_ALIAS_END) {
        HEAP_FREE(block);
        block = 0;
    }
    if (!block)
        block = (u32*)OPERATOR_NEW(size);
    if (!block) {
        OSReport("[PPS1] PPOnline: no memory for the hook thunks\n");
        return false;
    }
    zero(block, size);
    thunks = (u32 (*)[4])block;
    fixStubCopy = block + THUNKS * 4;
    for (u32 i = 0; i < words; i++)
        fixStubCopy[i] = stub[i];
    DC_FLUSH(fixStubCopy, words * 4);
    IC_INVALIDATE(fixStubCopy, words * 4);
    return true;
}

// loader.cpp pointAtThunk (202-214).
void pointAtThunk(u32 address, const void* thunkAddr)
{
    const u32 t = (u32)thunkAddr;
    if (address < 0x80000000 || address >= 0x81800000 || t + 16 > LOW_ALIAS_END)
        return;
    const u32 w = *(u32*)address;
    if (w >> 26 != 18 || (w & 3) != 0)
        return;
    const s32 off = (s32)t - (s32)address;
    if (off < -0x02000000 || off >= 0x02000000)
        return;
    *(u32*)address = 0x48000000 | ((u32)off & 0x03FFFFFC);
    DC_FLUSH((void*)address, 4);
    IC_INVALIDATE((void*)address, 4);
}

// loader.cpp thunk (216-237): lis r12 / ori r12 / mtctr r12 / bctr (an inline hook's ends in a
// branch to the copy of fixInlineStub). PPOnline's rel.cpp RelStubs::fix recognises these words.
const void* thunk(const void* target, bool inlineHook = false)
{
    const u32 t = (u32)target;
    if (t < 0x90000000 && !inlineHook)
        return target;
    if (!makeThunks())
        return 0;
    if (used >= THUNKS) {
        OSReport("[PPS1] PPOnline: out of hook thunks\n");
        outOfThunks = true;
        return 0;
    }
    u32* w = thunks[used++];
    w[0] = 0x3D800000 | (t >> 16);
    w[1] = 0x618C0000 | (t & 0xFFFF);
    w[2] = 0x7D8903A6;
    w[3] = 0x4E800420;
    if (inlineHook)
        w[3] = 0x48000000 | (((u32)fixStubCopy - (u32)&w[3]) & 0x03FFFFFC);
    DC_FLUSH(w, 16);
    IC_INVALIDATE(w, 16);
    return w;
}

// loader.cpp ThunkApi (239-283): laid out as CoreApi (same virtual functions in the same order), so
// the plugin uses it as one. Defined outside the class: no inline function, no COMDAT section.
class ThunkApi {
public:
    virtual void syInlineHook(const u32 address, const void* replacement);
    virtual void syInlineHookRel(const u32 offset, const void* replacement, int moduleId);
    virtual void sySimpleHook(const u32 address, const void* replacement);
    virtual void sySimpleHookRel(const u32 offset, const void* replacement, int moduleId);
    virtual void syReplaceFunc(const u32 address, const void* replacement, void** original);
    virtual void syReplaceFuncRel(const u32 offset, const void* replacement, void** original, int moduleId);
    virtual void moduleLoadEventSubscribe(ModuleLoadCB cb);
};
// sy_core never writes a new hook's code out of the data cache (P+ v3.2.1's sy_core.rel, read
// 2026-12-20: _replaceFunc and _inlineHook call ICInvalidateRange on the target and nothing else;
// no DCFlushRange anywhere in the module). Its Trampoline (the original first instruction and a
// branch back), its Hook's branch word and its InlineHook stub are stores to fresh heap blocks, and
// the patched target is a store too: all of them sit in the Wii's write-back data cache until the
// lines are evicted, while instruction fetches read memory; Dolphin by default does not model that.
// A target only goes live once its own line is evicted, normally long after the stubs; but
// pointAtThunk (above) flushes the target at once, so the next call fetched the trampoline and
// stub from stale memory. OSGetTime (PPOnline's stage clock) is called by the pad and monitor
// threads and OS code within microseconds, and every non-stage call goes on to the trampoline: the
// Wii died there with no exception screen (2026-12-20). So every hook below runs with interrupts
// off (nothing can call the target half-made), writes the trampoline and stub out first and the
// target last. (Dolphin models the cache only with Advanced > "Enable Write-Back Cache".)
typedef int (*IrqOffFn)();
typedef int (*IrqRestoreFn)(int level);
const IrqOffFn OS_DISABLE_INTERRUPTS = (IrqOffFn)0x801DCF10;
const IrqRestoreFn OS_RESTORE_INTERRUPTS = (IrqRestoreFn)0x801DCF38;
// From the word the target branches to: P+'s InlineHook stub is 11 words (0x38-byte block from
// +0xC), the layout in BO's Syriinge headers 13; cover both.
const u32 INLINE_STUB_BYTES = 13 * 4;

void flushCode(u32 at, u32 n)
{
    DC_FLUSH((void*)at, n);
    IC_INVALIDATE((void*)at, n);
}
// Where sy_core's patch at `address` branches (its Hook's branch word or InlineHook stub), or 0.
u32 patchedTo(u32 address)
{
    const u32 b = *(const u32*)address;
    if ((b & 0xFC000003) != 0x48000000)
        return 0;
    s32 disp = (s32)(b & 0x03FFFFFC);
    if (disp & 0x02000000)
        disp -= 0x04000000;
    return address + disp;
}

void ThunkApi::syInlineHook(const u32 address, const void* replacement)
{
    const void* t = thunk(replacement, true);
    const int level = OS_DISABLE_INTERRUPTS();
    coreApi->syInlineHook(address, t);
    fixPlacedStub(address, t);
    const u32 stub = patchedTo(address);
    if (stub)
        flushCode(stub, INLINE_STUB_BYTES);
    flushCode(address, 4);
    OS_RESTORE_INTERRUPTS(level);
}
// A module's hooks are patched by sy_core when the module loads (doPatchesOnModule), unflushed as
// above; they go live when the module text's line is evicted.
void ThunkApi::syInlineHookRel(const u32 offset, const void* replacement, int moduleId)
{
    coreApi->syInlineHookRel(offset, thunk(replacement, true), moduleId);
}
void ThunkApi::sySimpleHook(const u32 address, const void* replacement)
{
    const void* t = thunk(replacement);
    const int level = OS_DISABLE_INTERRUPTS();
    coreApi->sySimpleHook(address, t);
    const u32 hook = patchedTo(address);
    if (hook)
        flushCode(hook, 4);
    pointAtThunk(address, t);
    flushCode(address, 4);
    OS_RESTORE_INTERRUPTS(level);
}
void ThunkApi::sySimpleHookRel(const u32 offset, const void* replacement, int moduleId)
{
    coreApi->sySimpleHookRel(offset, thunk(replacement), moduleId);
}
void ThunkApi::syReplaceFunc(const u32 address, const void* replacement, void** original)
{
    const void* t = thunk(replacement);
    const int level = OS_DISABLE_INTERRUPTS();
    coreApi->syReplaceFunc(address, t, original);
    if (original && *original)
        flushCode((u32)*original, 8);  // the Trampoline: the original instruction, the branch back
    const u32 hook = patchedTo(address);
    if (hook)
        flushCode(hook, 4);
    pointAtThunk(address, t);
    flushCode(address, 4);
    OS_RESTORE_INTERRUPTS(level);
}
void ThunkApi::syReplaceFuncRel(const u32 offset, const void* replacement, void** original, int moduleId)
{
    coreApi->syReplaceFuncRel(offset, thunk(replacement), original, moduleId);
}
void ThunkApi::moduleLoadEventSubscribe(ModuleLoadCB cb)
{
    coreApi->moduleLoadEventSubscribe((ModuleLoadCB)thunk((const void*)cb));
}
ThunkApi thunkApi;

// A breadcrumb for a boot that dies on a Wii (2026-12-20: the Wii crashed during boot with
// PPOnline, before any log): the note so far plus the step about to run, written to the card at
// once (the note itself only goes out at the first loop top).
void crumb(const char* step)
{
    char path[64], line[96];
    sprintf(path, "%sppo_loader.txt", MOD_PATCH_DIR);
    void* f = FAFopen(path, "w");
    if (!f)
        return;
    u32 n = 0;
    while (note[n])
        n++;
    FAFwrite(note, 1, n, f);
    n = (u32)sprintf(line, "  step: %.80s\n", step);
    FAFwrite(line, 1, n, f);
    FAFclose(f);
}

// /Project+/<name> into text, NUL-terminated: its length, or -1 when it is not there.
int readText(const char* name, char* text, u32 cap)
{
    char path[64];
    sprintf(path, "%s%s", MOD_PATCH_DIR, name);
    void* f = FAFopen(path, "r");
    if (!f)
        return -1;
    const int n = FAFread(text, 1, cap - 1, f);
    FAFclose(f);
    text[n > 0 ? n : 0] = 0;
    return n;
}

// /Project+/<name> whole into buf, and its SHA-256: its length, or -1 (not there, or cap or more).
int readHashed(const char* name, u8* buf, u32 cap, u8 digest[32])
{
    char path[64];
    sprintf(path, "%s%s", MOD_PATCH_DIR, name);
    void* f = FAFopen(path, "r");
    if (!f)
        return -1;
    const int n = FAFread(buf, 1, cap, f);
    FAFclose(f);
    if (n <= 0 || (u32)n >= cap)
        return -1;
    PpwSha256 h;
    ppw_sha256_init(&h);
    ppw_sha256_update(&h, buf, (u32)n);
    ppw_sha256_final(&h, digest);
    return n;
}

// The last boot's record (boot.txt) into `boot`: a slot boot that never confirmed counts one failure
// of its serial (two in a row mark it bad). Returns the serial to leave out this boot (0: none).
u32 countLastBoot(char*& o)
{
    static char text[512];  // the plugin's stack is small
    const int n = readText("pf/ppwnet/boot.txt", text, sizeof(text));
    upd_boot_parse(text, n > 0 ? (u32)n : 0, &boot);
    const UpdBoot last = boot;
    const u32 skip = upd_boot_count(&boot);
    o += sprintf(o, "PPS1 updates: last boot serial %u %s%s; bad %u\n", last.serial,
                 !last.present ? "(none)" : last.confirmed ? "confirmed" : "not confirmed",
                 skip ? ": left out this boot" : "", boot.bad);
    return skip;
}

// This boot's release (online/update_slots.h): the newest update slot that
// is valid, not bad, not `skip` (the one that just failed), needs no newer PPS1 than this one and whose
// three files hash as its installed.txt says; else the hand-installed files. boot.txt records the
// choice before anything is linked, so a release that crashes now or at the main module's link is left
// out at the next boot. Run again after the updater installed a release (the same boot's record). The
// files are hashed in buf, PPOnlineMain.rel last: returns its length when the chosen slot's is in buf
// (0: the hand-installed one, which load() reads).
int chooseSlot(u8* buf, u32 cap, char*& o, u32 skip)
{
    static char text[512];
    UpdInstalled in[2];
    int valid[2], order[2], ppoLen = 0;
    char name[48];
    for (int k = 0; k < 2; k++) {
        sprintf(name, "pf/ppwnet/slot%d/installed.txt", k + 1);
        const int n = readText(name, text, sizeof(text));
        valid[k] = n > 0 && upd_installed_parse(text, (u32)n, &in[k]) == 0;
    }
    const int count = upd_boot_order(&boot, skip, in, valid, PPW_API_VERSION, order);
    o += sprintf(o, "  slot 1 %s %u, slot 2 %s %u\n", valid[0] ? in[0].version : "-", valid[0] ? in[0].serial : 0,
                 valid[1] ? in[1].version : "-", valid[1] ? in[1].serial : 0);
    slot = 0;
    sprintf(dir, "pf/ppwnet/");
    for (int k = 0; k < count && !slot; k++) {
        const int sl = order[k];
        const UpdInstalled& c = in[sl - 1];
        bool ok = true;
        for (int f = 0; f < UPD_FILES && ok; f++) {
            u8 digest[32];
            sprintf(name, "pf/ppwnet/slot%d/%s", sl, UPD_FILE_NAMES[f]);
            const int got = readHashed(name, buf, cap, digest);
            ok = got == (int)c.size[f] && upd_same(digest, c.sha256[f], 32);
            if (!ok)
                o += sprintf(o, "  slot %d: %s does not match its installed.txt: skipped\n", sl, UPD_FILE_NAMES[f]);
            else if (f == UPD_PPO)
                ppoLen = got;
        }
        if (ok) {
            slot = sl;
            mainSize = c.size[UPD_MAIN];
            updSize = c.size[UPD_UPD];
            for (int i = 0; i < 32; i++) {
                mainSha[i] = c.sha256[UPD_MAIN][i];
                updSha[i] = c.sha256[UPD_UPD][i];
            }
            sprintf(dir, "pf/ppwnet/slot%d/", sl);
        }
    }
    boot.present = 1;
    boot.serial = slot ? in[slot - 1].serial : 0;
    boot.slot = (u32)slot;
    boot.confirmed = boot.reached = 0;
    if (upd_boot_format(&boot, text, sizeof(text)))
        writeSdText("pf/ppwnet/boot.txt", text);
    o += sprintf(o, "  this boot: %s (serial %u)\n", slot ? dir : "the hand-installed files", boot.serial);
    return slot ? ppoLen : 0;
}

// Links PPOnlineMain.rel and runs its _prolog (its hooks go in through thunkApi). True when the
// plugin is running: PPS1 then leaves the hooks PPOnline owns to it (s1Install).
bool load(CoreApi* api)
{
    char path[64];
    char* o = note;
    u8* buf = (u8*)HEAP_ALLOC(HEAP_MENU_INSTANCE, MAX_FILE);
    if (!buf)
        buf = (u8*)HEAP_ALLOC(HEAP_NETWORK, MAX_FILE);
    if (!buf) {
        sprintf(note, "PPS1 PPOnline loader: no room to read PPOnlineMain.rel: not loaded\n");
        return false;
    }
    // The last boot's logs become last_<name>, and the logs are emptied, before this boot writes
    // anything: each name then holds this boot only, and last_ the boot before it (a boot that
    // failed is still there to read after the next one).
    static const char* const LOGS[] = {"ppo_loader.txt", "ppwupd_loader.txt", "ppw_update.txt", "ppwnet_loader.txt",
                                       "ppo_log.txt", "ppw_net_log.txt", "pps3_log.txt"};
    for (u32 i = 0; i < sizeof(LOGS) / sizeof(LOGS[0]); i++) {
        sprintf(path, "%s%s", MOD_PATCH_DIR, LOGS[i]);
        void* f = FAFopen(path, "r");
        if (!f)
            continue;
        const int n = FAFread(buf, 1, MAX_FILE, f);
        FAFclose(f);
        if ((f = FAFopen(path, "w")))
            FAFclose(f);
        sprintf(path, "%slast_%s", MOD_PATCH_DIR, LOGS[i]);
        if ((f = FAFopen(path, "w"))) {
            if (n > 0)
                FAFwrite(buf, 1, (u32)n, f);
            FAFclose(f);
        }
    }
    {
        void* syringe = HEAP_GET(0x3C);  // sy_core's heap, which this plugin is in
        o += sprintf(o, "PPS1 %u: Syringe heap largest free %u; game frames before this plugin's load %u\n",
                     PPW_API_VERSION, syringe ? MAX_FREE(syringe) : 0, rd32(GAME_FRAME_PERSISTENT));
    }
    crumb("choosing the release (boot.txt, update slots)");
    const u32 skip = countLastBoot(o);
    int n = chooseSlot(buf, MAX_FILE, o, skip);
    // The update check, before PPOnline and the main module are linked: a release it installs is the
    // one this boot runs. Its lines: ppwupd_loader.txt.
    crumb("the update check (PPWUPD.rel)");
    runUpdater(true);
    if (updKind == PPW_UPD_INSTALLED) {
        crumb("choosing the release again: one was installed");
        o += sprintf(o, "  the updater installed %s: choosing again\n", updVersion);
        n = chooseSlot(buf, MAX_FILE, o, skip);
        crumb("linking the new release's PPWUPD.rel");
        runUpdater(false);
    }
    if (!n) {
        crumb("opening pf/ppwnet/PPOnlineMain.rel");
        sprintf(path, "%s%sPPOnlineMain.rel", MOD_PATCH_DIR, dir);
        void* f = FAFopen(path, "r");
        if (!f) {
            HEAP_FREE(buf);
            sprintf(o, "PPS1 PPOnline loader: no pf/ppwnet/PPOnlineMain.rel: not loaded (our own menu glue)\n");
            return false;
        }
        crumb("reading the file");
        n = FAFread(buf, 1, MAX_FILE, f);
        FAFclose(f);
    }
    const u32 id = n > 0x4C ? *(u32*)buf : 0, version = n > 0x4C ? *(u32*)(buf + 0x1C) : 0;
    if (n <= 0x4C || (u32)n >= MAX_FILE || id != REL_ID || version < 3) {
        HEAP_FREE(buf);
        sprintf(o, "PPS1 PPOnline loader: PPOnlineMain.rel is not PPOnline (%d bytes, REL id %u, version %u; "
                      "expected id %u, version 3, under 512 KB): not loaded\n", n, id, version, REL_ID);
        return false;
    }
    // gfModule::create asks fixSize (+0x48) + .bss (+0x20) + 0xCC in one block (plugin_asks.py).
    const u32 asks = *(u32*)(buf + 0x48) + *(u32*)(buf + 0x20) + 0xCC;
    void* sound = HEAP_GET(HEAP_SOUND);
    void* net = HEAP_GET(HEAP_NETWORK);
    const u32 soundFree = sound ? MAX_FREE(sound) : 0, netFree = net ? MAX_FREE(net) : 0;
    void* pool = 0;
    o += sprintf(o, "PPS1 PPOnline loader: PPOnlineMain.rel %d bytes, asks %u (0x%x)\n"
                    "  Sound heap largest free %u (0x%x), Network heap largest free %u (0x%x)\n",
                 n, asks, asks, soundFree, soundFree, netFree, netFree);
    if (soundFree >= asks + POOL_SLACK + SOUND_KEEP) {
        pool = sound;
    } else if (netFree >= asks + POOL_SLACK) {
        pool = net;
        o += sprintf(o, "  the Sound heap cannot give it and keep %u free: the Network heap instead\n", SOUND_KEEP);
    } else {
        HEAP_FREE(buf);
        sprintf(o, "  neither the Sound nor the Network heap has room: not loaded\n");
        return false;
    }
    crumb(pool == sound ? "gfModule::create in the Sound heap" : "gfModule::create in the Network heap");
    u32** module = (u32**)MODULE_CREATE(pool, buf, (u32)n);
    HEAP_FREE(buf);
    const u32 after = MAX_FREE(pool);
    const char* where = pool == sound ? "Sound" : "Network";
    if (!module || !*module) {
        sprintf(o, "  gfModule::create failed in the %s heap: not loaded\n", where);
        return false;
    }
    // Never call into a file OSLink refused to link (loadMain's check).
    const u32 header = (u32)*module, prologAt = (*module)[0x34 / 4];
    if (prologAt < header || prologAt >= header + (u32)n) {
        sprintf(o, "  the game did not link it (prolog %08x, module %08x): not loaded\n", prologAt, header);
        return false;
    }
    coreApi = api;
    typedef const char* (*PrologFn)(ThunkApi*);  // returns its PluginMeta, whose name comes first
    {
        char step[80];
        sprintf(step, "linked at %08x; calling PPOnline's _prolog at %08x", header, prologAt);
        crumb(step);
    }
    const char* meta = ((PrologFn)prologAt)(&thunkApi);
    loaded = true;
    o += sprintf(o, "  linked at %08x in the %s heap (its largest free now %u, 0x%x); %d hook thunks%s at %08x; "
                    "plugin \"%.19s\"\n",
                 header, where, after, after, used, outOfThunks ? " (RAN OUT: some hooks are missing)" : "",
                 (u32)thunks, validAddr((u32)meta, 20) ? meta : "?");
    // The network objects' stand-ins (STAND_INS), one block, kept for the whole run.
    u32 standIns = 0;
    for (u32 i = 0; i < sizeof(STAND_INS) / sizeof(STAND_INS[0]); i++)
        standIns += (STAND_INS[i].size + 31) & ~31u;
    u8* block = (u8*)HEAP_ALLOC(HEAP_NETWORK, standIns);
    if (!block)
        block = (u8*)HEAP_ALLOC(HEAP_SOUND, standIns);
    if (block) {
        zero(block, standIns);
        u8* next = block;
        for (u32 i = 0; i < sizeof(STAND_INS) / sizeof(STAND_INS[0]); i++) {
            const StandIn& si = STAND_INS[i];
            if (si.global && !*(u32*)si.global)
                *(u32*)si.global = (u32)next;
            if (!*(u32*)(G_NETWORK + si.field))
                *(u32*)(G_NETWORK + si.field) = (u32)next;
            next += (si.size + 31) & ~31u;
        }
    }
    const u32 netLeft = net ? MAX_FREE(net) : 0;
    if (block)
        sprintf(o, "  network stand-ins: %u bytes at %08x; Network heap largest free now %u\n", standIns,
                (u32)block, netLeft);
    else
        sprintf(o, "  network stand-ins: no room for %u bytes (the Wi-Fi CSS will crash a Wii); Network heap "
                   "largest free %u\n", standIns, netLeft);
    crumb("_prolog returned; PPS1 installs its own hooks next");
    return true;
}
}  // namespace ppo

void s1Install(CoreApi* api)
{
    installApi = api;
    patchScratchAlloc();
    // PPOnline first: with it loaded, its own hooks replace PPS1's copies of them (below).
    const bool ppoOn = ppo::load(api);
    OSReport("[PPS1] %s", ppo::note);
    const u32 addrs[4] = {HOOK_LOOP_TOP, HOOK_PAD_THREAD, HOOK_PACING_1, HOOK_PACING_2};
    bool all = true;
    for (int i = 0; i < 4; i++) {
        hookOk[i] = hookable(addrs[i]);
        all = all && hookOk[i];
    }
    // All or nothing: a partial set would record a meaningless match.
    if (all) {
        api->syInlineHook(HOOK_LOOP_TOP, (void*)onLoopTop);
        api->syInlineHook(HOOK_PAD_THREAD, (void*)onPadThread);
        api->syInlineHook(HOOK_PACING_1, (void*)onPacingElapsed);
        api->syInlineHook(HOOK_PACING_2, (void*)onPacingSteps);
        api->syInlineHookRel(STAGE_CTOR_OFF, (void*)onStageCreate, MODULE_SORA_MELEE);
    }
    // The stage clock on its own: without it only stages that read the clock can differ. PPOnline
    // has its own (stage_clock.cpp) on the same function.
    hookOk[4] = !ppoOn && hookable(HOOK_OS_GET_TIME);
    if (hookOk[4]) {
        api->syReplaceFunc(HOOK_OS_GET_TIME, (void*)hkGetTime, &pps1_origGetTime);
        api->moduleLoadEventSubscribe(onModuleLoaded);
    }
    // The scene hooks always, so the boot file is written and says which hook was refused.
    api->syInlineHookRel(SCENE_START_OFF, (void*)onSceneStart, MODULE_SORA_SCENE);
    api->syInlineHookRel(SCENE_EXIT_OFF, (void*)onSceneExit, MODULE_SORA_SCENE);
    // PPOnline leaves the CSS before its start (Direct, back from the picker's stage select).
    if (ppoOn)
        api->sySimpleHookRel(CSS_LOADER_OFF, (void*)hookCssUnstarted, MODULE_SORA_SCENE);
    // The lobby glue's: each calls the main module only in session mode. With PPOnline loaded they
    // are its own (online_match.cpp: the pad config setter and the snapshot on the same two
    // instructions), or for the offline Versus CSS and sqVsMelee PPOnline's flow does not use.
    if (!ppoOn) {
        api->syReplaceFuncRel(VS_SETUP_OFF, (void*)hkVsSetup, (void**)&origVsSetup, MODULE_SORA_SCENE);
        api->sySimpleHook(HOOK_PAD_CONFIG_SET, (void*)hookPadConfigSet);
        api->sySimpleHook(HOOK_SNAPSHOT, (void*)hookSnapshot);
        api->sySimpleHookRel(0xAB60, (void*)hookCssEntries, 10);  // sora_menu_sel_char
    }
    OSReport("[PPS1] installed: hooks %d %d %d %d, clock %d, PPOnline %d\n", hookOk[0], hookOk[1], hookOk[2], hookOk[3],
             hookOk[4], ppoOn);
}
