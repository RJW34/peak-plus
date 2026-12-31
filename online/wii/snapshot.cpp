// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// snapshot.cpp: the snapshot engine (snapshot.h). Its pieces, in the order a match meets them:
//
//   The set. snapRanges walks Brawl Online's rollback set as this match has it. Each 4 KB page of it
//   above the first 4 MB is tracked; a page shared with data outside the set ("part") is only ever
//   written back over the set's own bytes.
//
//   The page table. 256 KB in the borrowed storage, one PTE for every page of MEM1 above 4 MB and of
//   MEM2 (21,504 pages), the segments 8 and 9 on their own VSIDs so every page lands in its primary
//   group (at most 6 to a group of 8). The cached data BATs over that memory are narrowed (MEM1's
//   first BAT to 4 MB, the code's) or switched off for the match; the instruction BATs are left
//   alone, so all code runs as before. The table is only ever read and written uncached (through
//   the uncached MEM2 BAT), its lines flushed from the data cache around each access, and each PTE
//   change is followed by a tlbie of its page: the CPU's own table walks then never see an old copy.
//
//   First writes. Every tracked page starts read-only. The DSI vector's first instruction branches
//   to a small stub in MEM1 (real mode cannot reach MEM2 with a branch): a protection fault in
//   segment 8 or 9 is ours, so the stub turns translation back on and enters snapTrampoline, which
//   saves every register in its own area, runs snapFault on its own stack and returns to the faulting
//   store. snapFault copies the page as it is (its copy), makes it writable and from then on the
//   page is found by its C bit. Any other DSI goes on into the OS's vector as before.
//
//   Captures and restores (move): each written page is loaded into the locked cache by its DMA engine
//   and hashed there in blocks of 256 bytes, while the engine loads the next pages; only blocks whose
//   hash is not their copy's go on to memory. See snapshot.h. No other thread runs meanwhile, and
//   interrupts wait for a few pages at most: the sound hardware needs its next 3 ms of sound in time.
//
// Storage: the page table, the per-page tables and the 4 KB copies come from the fighter 3 and 4
// heaps (20, 21, 24, 25 in MEM2; 29, 30 in MEM1), taken whole at the start and given back at the end.

#include "snapshot.h"

typedef unsigned short u16;
typedef unsigned char u8;

extern "C" {
void* memset(void* d, int c, unsigned long n);
void* memcpy(void* d, const void* s, unsigned long n);
int memcmp(const void* a, const void* b, unsigned long n);
int sprintf(char* out, const char* fmt, ...);
}

namespace {

typedef u32 (*HeapFreeFn)(int heap);
typedef void* (*HeapAllocFn)(int heap, u32 size);
typedef void (*HeapReleaseFn)(void* p);
typedef void (*CacheFn)(void* at, u32 n);
const HeapFreeFn HEAP_FREE = (HeapFreeFn)0x80024A34;        // gfHeapManager::getMaxFreeSize
const HeapAllocFn HEAP_ALLOC = (HeapAllocFn)0x800249E4;     // gfHeapManager::alloc(HeapType, u32)
const HeapReleaseFn HEAP_RELEASE = (HeapReleaseFn)0x80024A4C;  // gfHeapManager::free
const CacheFn DC_FLUSH = (CacheFn)0x801D76E8;               // DCFlushRange
const CacheFn IC_INVALIDATE = (CacheFn)0x801D77CC;          // ICInvalidateRange
struct HeapInfo {
    const char* name;
    u32 pool, size, arena;
};
const HeapInfo* const HEAP_INFOS = (const HeapInfo*)0x80494958;  // g_HeapInfos

// ---- the set ----
const char* const HEAPS[SNAP_HEAPS] = {
    "System", "Effect", "Fighter1Instance", "Fighter2Instance", "Fighter3Instance", "Fighter4Instance",
    "FighterTechqniq", "StageInstance", "ItemInstance", "WeaponInstance", "EnemyInstance", "Physics",
    "InfoInstance", "GameGlobal", "GlobalMode", "FighterEffect", "Fighter1Resoruce", "Fighter2Resoruce",
    "Fighter3Resoruce", "Fighter4Resoruce", "Fighter1Resoruce2", "Fighter2Resoruce2", "Fighter3Resoruce2",
    "Fighter4Resoruce2", "StageResoruce", "IteamResource", "PokemonResource", "AssistFigureResource",
    "ItemExtraResource", "WiiPad", "Replay", "Tmp", "MenuInstance", "OverlayFighter1", "OverlayFighter2",
    "OverlayFighter3", "OverlayFighter4", "FighterKirbyResource1", "FighterKirbyResource2",
    "FighterKirbyResource3", "CommonResource"};
struct Range {
    u32 a, n;
};
// Brawl Online's fixed ranges (gp-v29): the RNGs, the game's globals the rollback restores, the main
// thread's stack top, P+'s own variables. Without what it takes out again: 0x804A3E90-0x804A4408 are the
// effects' seven ways to draw, each made on its first use with a flag that is not in the set; put back to
// before that they stay empty, and the next draw jumps to address 0.
// Without P+'s count of how long START is held either (0x80584080): this console's own buttons are read once a
// frame, not again when it runs again, and each step back took the frames off that a pause needs 50 of.
const Range ADDS[] = {
    {0x805A00B8, 0x8},   {0x805A0420, 0x8},   {0x8059FF58, 0x4},   {0x804977B4, 0xC},   {0x807824D4, 0x4},
    {0x80494F20, 0x40},  {0x80494FA0, 0x20},  {0x8049E020, 0x40},  {0x8049EDE0, 0x60},  {0x804A3DE0, 0x60},
    {0x804A3E60, 0x20},  {0x804A4580, 0x40},  {0x804A4680, 0x20},  {0x804A56C0, 0x20},  {0x804A5700, 0x20},  {0x804A5740, 0x20},
    {0x804A7F40, 0x40},  {0x804A9A80, 0xB20}, {0x804AA640, 0x40},  {0x804AA6E0, 0x40},  {0x804AA740, 0x2E0},
    {0x804ADB20, 0x140}, {0x804ADC80, 0x100}, {0x804AFA80, 0x20},  {0x805BAF04, 0x700}, {0x805BB608, 0x238},
    {0x805BBFC0, 0x100}, {0x805A0000, 0x40},  {0x805A0100, 0x80},  {0x805A0280, 0x80},  {0x805A0340, 0x40},
    {0x805A03C0, 0x40},  {0x8059C480, 0x40},  {0x8059E900, 0x40},  {0x805B8A00, 0x140}, {0x805B6200, 0x200},
    {0x805B4E80, 0x2E0}, {0x935F0000, 0x2000}, {0x805A7400, 0x2000}, {0x805B6D20, 0x740}, {0x804953B0, 0x20},
    {0x805A0080, 0x8},   {0x8059C690, 0x8},   {0x8049E570, 0x30},  {0x8049EE40, 0x20},  {0x805B69E0, 0x280},
    {0x8049DEDC, 0xC},   {0x805BF860, 0x5760}, {0x805CA1C0, 0xA0}, {0x805BB860, 0x20},  {0x80494E00, 0x3C0},
    {0x805B7480, 0x1E0}, {0x8049EDD8, 0x5068}, {0x804A3E70, 0x20}, {0x80588000, 0x4C0},
    {0x800030C8, 0x8},   {0x805BC0C0, 0x3C8}};
const u32 NADDS = sizeof(ADDS) / sizeof(ADDS[0]);
const int HEAP_NETWORK = 6;
const u32 STACK_TOP_RANGE = 0x805B4E80;  // the main thread's stack top, restored as part of the set

bool okAddr(u32 a) { return (a >= 0x80000000 && a < 0x817FFFF8) || (a >= 0x90000000 && a < 0x935FFFF8); }
bool memRange(u32 a, u32 e) { return e > a && ((a >= 0x80000000 && e <= 0x81800000) || (a >= 0x90000000 && e <= 0x93600000)); }
bool sameName(const char* a, const char* b)
{
    for (u32 i = 0; i < 40; ++i) {
        if (a[i] != b[i])
            return false;
        if (!a[i])
            return true;
    }
    return false;
}

// ---- the CPU ----
inline u32 tick()
{
    u32 t;
    asm volatile("mftb %0" : "=r"(t));
    return t;
}
inline u32 irqOff()
{
    u32 m;
    asm volatile("mfmsr %0" : "=r"(m));
    asm volatile("mtmsr %0" ::"r"(m & ~0x8000u) : "memory");
    return m;
}
typedef int (*SchedFn)();
const SchedFn SCHED_OFF = (SchedFn)0x801E0760;  // OSDisableScheduler
const SchedFn SCHED_ON = (SchedFn)0x801E079C;   // OSEnableScheduler
inline void irqRestore(u32 m) { asm volatile("mtmsr %0" ::"r"(m) : "memory"); }
inline void tlbie(u32 ea) { asm volatile("tlbie %0" ::"r"(ea) : "memory"); }
inline void syncAll() { asm volatile("sync; isync" ::: "memory"); }
inline void dcbf(u32 a) { asm volatile("dcbf 0,%0" ::"r"(a) : "memory"); }

// DBAT0U-DBAT7L into d[16] (DBAT4-7 only with HID4's SBE: else 0).
void readBats(u32* d)
{
    asm volatile("mfspr %0,536; mfspr %1,537; mfspr %2,538; mfspr %3,539" : "=r"(d[0]), "=r"(d[1]), "=r"(d[2]), "=r"(d[3]));
    asm volatile("mfspr %0,540; mfspr %1,541; mfspr %2,542; mfspr %3,543" : "=r"(d[4]), "=r"(d[5]), "=r"(d[6]), "=r"(d[7]));
    u32 hid4;
    asm volatile("mfspr %0,1011" : "=r"(hid4));
    if (hid4 & 0x02000000) {
        asm volatile("mfspr %0,568; mfspr %1,569; mfspr %2,570; mfspr %3,571"
                     : "=r"(d[8]), "=r"(d[9]), "=r"(d[10]), "=r"(d[11]));
        asm volatile("mfspr %0,572; mfspr %1,573; mfspr %2,574; mfspr %3,575"
                     : "=r"(d[12]), "=r"(d[13]), "=r"(d[14]), "=r"(d[15]));
    } else {
        for (u32 i = 8; i < 16; ++i)
            d[i] = 0;
    }
}
#define SET_DBAT(u, l, a, b) asm volatile("sync; mtspr " #u ",%0; mtspr " #l ",%1; isync" ::"r"(a), "r"(b) : "memory")
void writeBat(u32 i, u32 up, u32 lo)
{
    switch (i) {
    case 0: SET_DBAT(536, 537, up, lo); break;
    case 1: SET_DBAT(538, 539, up, lo); break;
    case 2: SET_DBAT(540, 541, up, lo); break;
    case 3: SET_DBAT(542, 543, up, lo); break;
    case 4: SET_DBAT(568, 569, up, lo); break;
    case 5: SET_DBAT(570, 571, up, lo); break;
    case 6: SET_DBAT(572, 573, up, lo); break;
    default: SET_DBAT(574, 575, up, lo); break;
    }
}
u32 batSize(u32 up) { return ((up >> 2 & 0x7FF) + 1) << 17; }

// ---- the page table ----
const u32 MEM1_LO = 0x80400000, MEM1_HI = 0x81800000, MEM2_LO = 0x90000000, MEM2_HI = 0x94000000;
const u32 N1 = (MEM1_HI - MEM1_LO) >> 12, NPAGES = N1 + ((MEM2_HI - MEM2_LO) >> 12);  // 5120 + 16384
const u32 HTAB_SIZE = 0x40000, HTAB_GROUPS = HTAB_SIZE / 64;
const u32 VSID8 = 0xA000, VSID9 = 0xB000;  // low 12 bits clear: a page's group is its page number's low 12
const u32 PTE_R = 0x100, PTE_C = 0x80, PP_RW = 2, PP_RO = 3;
const u16 NONE = 0xFFFF;
const u32 MAXCOPY = 2560;                  // pages with a copy at most (a 1v1 writes about 700)
// (half of them are free at each capture; Zelda's or Sheik's change writes 1,100 pages in one frame, but the copies
// start anew right before it)
const u32 COSTUME_ROOM = 0x130000;  // the biggest packed costume there is has 1,096,170 bytes
const u32 BLOCK = 256, BLOCKS = 0x1000 / BLOCK;  // what is compared and copied of a page
enum { F_TRACKED = 1, F_PART = 2, F_PROT = 4 };  // a page
// A copy: no hashes yet; behind its page (which only draws have written since, snapLogicOnly); its page
// written by this frame's logic.
enum { C_NOHASH = 1, C_STALE = 2, C_LOGIC = 4 };

inline u32 pageEa(u32 i) { return i < N1 ? MEM1_LO + (i << 12) : MEM2_LO + ((i - N1) << 12); }
inline u32 pageOf(u32 ea)
{
    if (ea >= MEM1_LO && ea < MEM1_HI)
        return (ea - MEM1_LO) >> 12;
    if (ea >= MEM2_LO && ea < MEM2_HI)
        return N1 + ((ea - MEM2_LO) >> 12);
    return NONE;
}

struct Part {
    u16 page, off, len;
};
struct Hash {
    u32 a, b;
};
struct Run {
    u32 a, e, g;
};
const u32 MAXRAW = 320, MAXPART = 640, MAXBLOCKS = 6;

// The engine's state, in one place (one base address for the code to load).
struct Engine {
    SnapStats st;
    bool on, broken;
    u32 htabC, htabUc;  // the table: cached and uncached addresses
    u32 wimg1, wimg2;   // MEM1's and MEM2's WIMG, from their BATs
    u32 sr8Was, sr9Was, sdr1Was, vectorWas;
    void* blocks[MAXBLOCKS];
    u32 nBlocks;
    u32* stub;  // the DSI stub, in MEM1
    u32 stubs;  // ... and room for the caller's
    // Per page (NPAGES): its copy, flags, PTE index.
    u16* slotOf;
    u8* flags;
    u16* pteOf;
    u16* tracked;  // tracked pages, in page order
    u32 nTracked;
    // Per copy, in the order the pages got one: its page, C_ flags, address, blocks' hashes.
    u32 nCopies, nSlots, nOwn;  // the first nOwn are the engine's own pages
    u16* pageAt;
    u8* cflags;
    u32* slotAddr;
    Hash* hashes;
    u16* work;  // a capture's or restore's copies, and their PTEs' second words
    u32* workPte;
    u32 nWork, tag;
    bool logicOnly;
    Part* parts;
    u32 nParts;
    Run* raw;
    u32 nRaw;
    u32 stackFrom;  // the main loop's frame: where the set's stack range starts for us
    u8* arena[2];   // the MEM1 blocks while the tables are taken from them
    u32 arenaLeft[2];
    void* spare;    // the caller's part of it (snapSpare)
    u32 lcSave, fence, sent;  // the locked cache's contents while the engine uses it; a DMA fence; transfers queued
} e;

// ---- small helpers ----
void* take(u32 n)
{
    n = (n + 31) & ~31u;
    for (u32 i = 0; i < 2; ++i)
        if (e.arenaLeft[i] >= n) {
            void* p = e.arena[i];
            e.arena[i] += n;
            e.arenaLeft[i] -= n;
            return p;
        }
    return 0;
}

// A block's hash: two independent lanes (even and odd pairs) so Broadway overlaps the loads and
// arithmetic, folded into 64 bits with an invertible mix per lane so a change in either lane alone
// is always seen. Every word changes both values of its lane: where it changed one only, the same bit
// in a few words (a vector's signs, +1 on some counters) cancelled out and the copy stayed the old one.
Hash hashBlock(const u32* p)
{
    u32 a = 0x811C9DC5u, b = 0x9E3779B1u, c = 0x85EBCA6Bu, d = 0xC2B2AE35u;
    for (const u32* end = p + BLOCK / 4; p != end; p += 4) {
        const u32 t = ((a << 11) | (a >> 21)) + p[0];
        const u32 u = ((c << 11) | (c >> 21)) + p[2];
        a = (b ^ p[1]) + t;
        c = (d ^ p[3]) + u;
        b = ((t << 19) | (t >> 13)) + p[1];
        d = ((u << 19) | (u >> 13)) + p[3];
    }
    c ^= d * 0x9E3779B1u;
    d += (c << 13) | (c >> 19);
    a += c;
    b ^= d;
    a ^= b * 0x85EBCA6Bu;
    b += (a << 11) | (a >> 21);
    a ^= b >> 16;
    const Hash h = {a, b};
    return h;
}

// 4 KB, each destination line zeroed in the cache first (no read of what it held).
void copyPage(u32 d, u32 s)
{
    u32* dp = (u32*)d;
    const u32* sp = (const u32*)s;
    for (u32 i = 0; i < 1024; i += 8) {
        asm volatile("dcbz 0,%0" ::"r"(dp + i) : "memory");
        dp[i] = sp[i];
        dp[i + 1] = sp[i + 1];
        dp[i + 2] = sp[i + 2];
        dp[i + 3] = sp[i + 3];
        dp[i + 4] = sp[i + 4];
        dp[i + 5] = sp[i + 5];
        dp[i + 6] = sp[i + 6];
        dp[i + 7] = sp[i + 7];
    }
}

// ---- the locked cache's DMA ----
// Brawl keeps Broadway's locked cache on (HID2 LCE, 16 KB mapped at 0xE0000000 by DBAT3). Its DMA engine
// moves up to 4 KB at a time between it and memory while the CPU works on, in the order queued. A
// transfer is done once the engine has taken the one after it. Brawl's contents of the locked cache are
// kept aside while the engine uses it and put back after.
const u32 LC = 0xE0000000;
inline u32 phys(u32 ea) { return ea & 0x1FFFFFFF; }
inline u32 lcQueue()
{
    u32 v;
    asm volatile("mfspr %0,920" : "=r"(v));
    return v >> 24 & 0xF;
}
// Queues `lines` 32-byte lines (1-128) from physical mem into the locked cache at lc (LOAD) or out of it.
// Returns the transfer's number, for dmaWait.
enum { STORE = 0, LOAD = 0x10 };
u32 dma(u32 lc, u32 mem, u32 lines, u32 load)
{
    while (lcQueue() > 12) {
    }
    asm volatile("mtspr 922,%0; mtspr 923,%1" ::"r"(mem | (lines >> 2 & 0x1F)), "r"(lc | (lines & 3) << 2 | load | 2)
                 : "memory");
    return e.sent++;
}
// Until transfer n is done: a line to nowhere behind it if it is the last one.
void dmaWait(u32 n)
{
    if (e.sent == n + 1)
        dma(LC, phys(e.fence), 1, STORE);
    while (e.sent - lcQueue() < n + 2) {
    }
    asm volatile("" ::: "memory");
}
// The locked cache's 16 KB to lcSave (STORE) or back (LOAD).
void lcSwap(u32 load)
{
    u32 n = 0;
    for (u32 i = 0; i < 4; ++i)
        n = dma(LC + i * 0x1000, phys(e.lcSave + i * 0x1000), 128, load);
    dmaWait(n);
}

// The first of page p's part entries (parts are sorted by page), or nParts.
u32 firstPart(u32 p)
{
    u32 lo = 0, hi = e.nParts;
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (e.parts[mid].page < p)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

// PTE word 1 of page p, from memory (its line out of the data cache first).
inline u32 pteRead(u32 p)
{
    const u32 off = e.pteOf[p] * 8 + 4;
    dcbf(e.htabC + off);
    asm volatile("sync" ::: "memory");
    return *(volatile u32*)(e.htabUc + off);
}
// PTE word 1 of page p, to memory, any cached copy of its line dropped and its TLB entry gone.
inline void pteWrite(u32 p, u32 w1)
{
    const u32 off = e.pteOf[p] * 8 + 4;
    *(volatile u32*)(e.htabUc + off) = w1;
    asm volatile("sync" ::: "memory");
    dcbf(e.htabC + off);
    asm volatile("sync" ::: "memory");
    tlbie(pageEa(p));
}

// A copy for page p, from what the page holds now (its own lines out of the cache: from here on the
// copy is only reached by DMA). false: no room.
bool giveCopy(u32 p)
{
    if (e.nCopies == e.nSlots)
        return false;
    const u32 s = e.nCopies++, d = e.slotAddr[s];
    copyPage(d, pageEa(p));
    for (u32 a = d; a < d + 0x1000; a += 32)
        dcbf(a);
    asm volatile("sync" ::: "memory");
    e.pageAt[s] = (u16)p;
    e.cflags[s] = C_NOHASH;
    e.slotOf[p] = (u16)s;
    return true;
}

// ---- first writes ----
void firstWrite(u32 p)
{
    if (p == NONE)
        return;
    if (!(e.flags[p] & F_PROT)) {
        ++e.st.spurious;  // not ours to protect (an old TLB entry): writable again anyway
    } else if (e.slotOf[p] == NONE && !e.broken && !giveCopy(p)) {  // (broken: nothing goes back before the next capture)
        ++e.st.lost;
        e.broken = true;
    }
    e.flags[p] &= ~F_PROT;
    pteWrite(p, (pteRead(p) & ~3u) | PP_RW);
    asm volatile("sync; isync" ::: "memory");
}

}  // namespace

// A protection fault in segment 8 or 9 (the stub below; interrupts off, translation on, on the
// trampoline's own stack): the page's first write since the engine started.
extern "C" void snapFault(u32 dar)
{
    const u32 t = tick();
    firstWrite(pageOf(dar));
    if ((dar & 0xFFF) > 0xF80)  // an access that may run into the next page
        firstWrite(pageOf(dar + 0x80));
    const u32 d = tick() - t;
    ++e.st.faults;
    e.st.faultTicks += d;
    if (d > e.st.faultMax)
        e.st.faultMax = d;
}

// Entered from the stub with translation on: r4 the faulting MSR, SPRG0 r4, SPRG1 r3, SPRG2 CR,
// SPRG3 the faulting instruction. Everything is saved in snapSave (0x98 bytes), its top is the stack.
extern "C" u32 snapSave[0x200] __attribute__((aligned(32)));
u32 snapSave[0x200] __attribute__((aligned(32)));
extern "C" __attribute__((naked)) void snapTrampoline()
{
    asm volatile(
        "lis 3, snapSave@ha\n\t"
        "addi 3, 3, snapSave@l\n\t"
        "stw 4, 0x00(3)\n\t"
        "mfsprg 4, 3\n\t"
        "stw 4, 0x04(3)\n\t"
        "mfsprg 4, 2\n\t"
        "stw 4, 0x08(3)\n\t"
        "mfsprg 4, 1\n\t"
        "stw 4, 0x0C(3)\n\t"
        "mfsprg 4, 0\n\t"
        "stw 4, 0x10(3)\n\t"
        "mflr 4\n\t"
        "stw 4, 0x14(3)\n\t"
        "mfctr 4\n\t"
        "stw 4, 0x18(3)\n\t"
        "mfxer 4\n\t"
        "stw 4, 0x1C(3)\n\t"
        "stw 0, 0x20(3)\n\t"
        "stw 1, 0x24(3)\n\t"
        "stw 2, 0x28(3)\n\t"
        "stmw 5, 0x2C(3)\n\t"
        "mr 31, 3\n\t"
        "addi 1, 3, 0x7F0\n\t"
        "li 0, 0\n\t"
        "stw 0, 0(1)\n\t"
        "mfdar 3\n\t"
        "bl snapFault\n\t"
        "mr 3, 31\n\t"
        "lwz 4, 0x00(3)\n\t"
        "mtsrr1 4\n\t"
        "lwz 4, 0x04(3)\n\t"
        "mtsrr0 4\n\t"
        "lwz 4, 0x14(3)\n\t"
        "mtlr 4\n\t"
        "lwz 4, 0x18(3)\n\t"
        "mtctr 4\n\t"
        "lwz 4, 0x1C(3)\n\t"
        "mtxer 4\n\t"
        "lwz 4, 0x08(3)\n\t"
        "mtcr 4\n\t"
        "lwz 0, 0x20(3)\n\t"
        "lwz 1, 0x24(3)\n\t"
        "lwz 2, 0x28(3)\n\t"
        "lmw 5, 0x2C(3)\n\t"
        "lwz 4, 0x10(3)\n\t"
        "lwz 3, 0x0C(3)\n\t"
        "rfi\n\t");
}

namespace {

// The DSI vector's stub (real mode, so in MEM1 and reached with `ba`): a protection fault whose
// address is in segment 8 or 9 goes to snapTrampoline (words 16-17 get its address); anything else
// goes on into the OS's vector after its first instruction (mtsprg 0, r4), everything as it was.
const u32 STUB[27] = {
    0x7C9043A6,  // mtsprg 0, r4
    0x7C7143A6,  // mtsprg 1, r3
    0x7C600026,  // mfcr r3
    0x7C7243A6,  // mtsprg 2, r3
    0x7C7202A6,  // mfdsisr r3
    0x74630800,  // andis. r3, r3, 0x0800 (protection)
    0x41820044,  // beq other
    0x7C7302A6,  // mfdar r3
    0x5463273E,  // rlwinm r3, r3, 4, 28, 31
    0x28030008,  // cmplwi r3, 8
    0x4182000C,  // beq ours
    0x28030009,  // cmplwi r3, 9
    0x4082002C,  // bne other
    0x7C7A02A6,  // ours: mfsrr0 r3
    0x7C7343A6,  // mtsprg 3, r3
    0x7C9B02A6,  // mfsrr1 r4
    0x3C600000,  // lis r3, trampoline@h
    0x60630000,  // ori r3, r3, trampoline@l
    0x7C7A03A6,  // mtsrr0 r3
    0x7C6000A6,  // mfmsr r3
    0x60630030,  // ori r3, r3, 0x30 (IR, DR)
    0x7C7B03A6,  // mtsrr1 r3
    0x4C000064,  // rfi
    0x7C7242A6,  // other: mfsprg r3, 2
    0x7C6FF120,  // mtcr r3
    0x7C7142A6,  // mfsprg r3, 1
    0x48000306,  // ba 0x304
};
// gfFrameBuffer, in main()'s frame, so in that range: which picture the TV shows and which wait for it is the
// hardware's business, not the game's state, and is never put back.
const u32 FRAME_BUFFER_SIZE = 0x78;
const u32 VECTOR_DSI = 0x80000300, VECTOR_DSI_FIRST = 0x7C9043A6;

void addRaw(u32 a, u32 end, u32 g)
{
    if (g == SNAP_G_DOL && a == STACK_TOP_RANGE) {
        if (e.stackFrom > a)
            a = e.stackFrom;
        u32 r13;
        asm volatile("mr %0,13" : "=r"(r13));
        const u32 fb = *(const u32*)(r13 - 0x4424);
        if (fb > a && fb + FRAME_BUFFER_SIZE < end) {
            addRaw(a, fb, SNAP_G_REL);
            a = fb + FRAME_BUFFER_SIZE;
        }
    }
    if (e.nRaw < MAXRAW && memRange(a, end)) {
        e.raw[e.nRaw].a = a;
        e.raw[e.nRaw].e = end;
        e.raw[e.nRaw].g = g;
        ++e.nRaw;
    }
}

void freeAll()
{
    for (u32 i = 0; i < e.nBlocks; ++i)
        HEAP_RELEASE(e.blocks[i]);
    e.nBlocks = 0;
}

void* alloc(int heap, u32 size)
{
    if (e.nBlocks >= MAXBLOCKS)
        return 0;
    void* p = HEAP_ALLOC(heap, size);
    if (p)
        e.blocks[e.nBlocks++] = p;
    return p;
}

bool fail(char* why, const char* text)
{
    sprintf(why, "%s", text);
    freeAll();
    return false;
}

}  // namespace

u32 snapHole[2];

void snapRanges(void (*add)(u32 a, u32 e, u32 g), char* mods, u32 modsCap)
{
    u32 netLo = 0, netHi = 0;
    for (u32 i = 1; i < 0x47; ++i) {
        const HeapInfo& h = HEAP_INFOS[i];
        if (!h.pool || !h.size || !memRange(h.pool, h.pool + h.size) || !okAddr((u32)h.name))
            continue;
        if ((int)i == HEAP_NETWORK) {
            netLo = h.pool;
            netHi = h.pool + h.size;
        }
        for (u32 g = 0; g < SNAP_HEAPS; ++g)
            if (sameName(h.name, HEAPS[g]))
                add(h.pool, h.pool + h.size, g);
    }
    for (u32 i = 0; i < NADDS; ++i)
        add(ADDS[i].a, ADDS[i].a + ADDS[i].n, SNAP_G_DOL);
    // The OS's module list (0x800030C8): {id, next, prev, section count, section table, ...}, each
    // section {offset | executable, size}.
    char* o = mods;
    if (o)
        o += sprintf(o, "modules (id: data and bss bytes):");
    u32 m = *(volatile u32*)0x800030C8, seen = 0;
    while (okAddr(m) && seen++ < 64) {
        const u32* h = (const u32*)m;
        const u32 id = h[0], next = h[1], ns = h[3], si = h[4];
        // PPOnline (20560) keeps the pause and the quit in its data, wherever it was loaded: that goes back too.
        const bool ppo = id == 20560, own = (id >= 21297 && id <= 21302) || (m >= netLo && m < netHi && !ppo);
        u32 bytes = 0;
        if (ns <= 64 && okAddr(si))
            for (u32 s = 0; s < ns; ++s) {
                const u32 off = ((const u32*)si)[2 * s], size = ((const u32*)si)[2 * s + 1];
                if (!off || !size || (off & 1))
                    continue;
                bytes += size;
                if (ppo && snapHole[0] >= off && snapHole[1] <= off + size) {
                    add(off, snapHole[0], SNAP_G_REL);
                    add(snapHole[1], off + size, SNAP_G_REL);
                } else if (!own) {
                    add(off, off + size, SNAP_G_REL);
                }
            }
        if (o && o < mods + modsCap - 48)
            o += sprintf(o, " %u%s:%u", id, own ? " (ours, left out)" : "", bytes);
        m = next;
    }
}

const char* snapGroupName(u32 g) { return g < SNAP_HEAPS ? HEAPS[g] : g == SNAP_G_DOL ? "DOL ranges" : "module data and bss"; }

const char* snapGroup(u32 addr)
{
    for (u32 i = 0; i < e.nRaw; ++i)
        if (addr >= e.raw[i].a && addr < e.raw[i].e)
            return snapGroupName(e.raw[i].g);
    return "?";
}

bool snapOn() { return e.on; }
const SnapStats& snapStats()
{
    if (e.on)
        e.st.copies = e.nCopies;
    return e.st;
}
u32 snapTag() { return e.tag; }

static void fallBack();

// The tracked pages over [a, a + n) given their copy now.
static void keepWritable(u32 a, u32 n)
{
    for (u32 x = a & ~0xFFFu; x < a + n; x += 0x1000) {
        const u32 p = pageOf(x);
        if (p != NONE && (e.flags[p] & F_TRACKED) && e.slotOf[p] == NONE)
            giveCopy(p);
    }
}

#if defined(PPS3_DEBUG) || defined(PPS3_TESTLINK)
// Tests in Dolphin: a page first written after a capture has no copy to go back to, so the parts of the
// set that matches write all over have theirs from the start.
static void copyAhead()
{
    for (u32 r = 0; r < e.nRaw; ++r) {
        const char* n = e.raw[r].g < SNAP_HEAPS ? HEAPS[e.raw[r].g] : "";
        while (*n && !(n[0] == 'R' && n[1] == 'e' && n[2] == 's'))
            ++n;
        if (!*n && e.nCopies + 400 + ((e.raw[r].e - e.raw[r].a) >> 12) < e.nSlots)
            keepWritable(e.raw[r].a, e.raw[r].e - e.raw[r].a);
    }
}
#endif

bool snapStart(char* why, u32 spare)
{
    if (e.on)
        return true;
    memset(&e.st, 0, sizeof(e.st));
    e.broken = false;
    e.nBlocks = 0;
    // The borrowed heaps, empty: a 1v1 never puts anything in them.
    static const int BORROW[6] = {29, 30, 20, 21, 24, 25};
    for (u32 i = 0; i < 6; ++i) {
        const HeapInfo& h = HEAP_INFOS[BORROW[i]];
        const u32 free = HEAP_FREE(BORROW[i]);
        if (!h.size || free + 0x400 < h.size) {
            sprintf(why, "heap %d (%s) is in use: %u of %u bytes free", BORROW[i], okAddr((u32)h.name) ? h.name : "?",
                    free, h.size);
            return false;
        }
    }
    // The BATs: the cached ones over MEM1 above 4 MB and over MEM2 go to the page table.
    readBats(e.st.bats);
    u32 m1 = 16, m2 = 16;
    for (u32 i = 0; i < 8; ++i) {
        const u32 up = e.st.bats[2 * i], lo = e.st.bats[2 * i + 1], b = up & 0xFFFE0000, end = b + batSize(up);
        e.st.batsSet[2 * i] = up;
        e.st.batsSet[2 * i + 1] = lo;
        if (!(up & 3))
            continue;
        if (lo & 0x20)  // caching inhibited: left as it is
            continue;
        const bool mem1 = b < MEM1_HI && end > MEM1_LO, mem2 = b < MEM2_HI && end > MEM2_LO;
        if (!mem1 && !mem2)
            continue;
        if (mem1 && b == 0x80000000 && (lo & 0xFFFE0000) == 0) {
            m1 = i;
            e.wimg1 = lo & 0x78;
            e.st.batsSet[2 * i] = 0x80000000 | (0x1F << 2) | (up & 3);  // 4 MB: the code and the OS's low memory
        } else {
            if (mem2 && m2 == 16) {
                m2 = i;
                e.wimg2 = lo & 0x78;
            }
            e.st.batsSet[2 * i] = 0;
        }
    }
    if (m1 == 16 || m2 == 16)
        return fail(why, "the memory layout is not the one expected (data BATs)");
    // The set's stack range holds the main loop's frame; the frames below it (the loop top's hook,
    // its callers and us) must never be written back: the range starts at the first frame of the
    // back chain at or above it.
    u32 r1;
    asm volatile("mr %0,1" : "=r"(r1));
    e.st.r1 = r1;
    e.stackFrom = 0;
    for (u32 p = r1, k = 0; k < 64 && okAddr(p); ++k) {
        const u32 next = *(const u32*)p;
        if (next >= STACK_TOP_RANGE && next < STACK_TOP_RANGE + 0x2E0) {
            e.stackFrom = next;
            break;
        }
        if (next <= p)
            break;
        p = next;
    }
    e.st.stackFrom = e.stackFrom;
    if (!e.stackFrom)
        return fail(why, "the main thread's stack is not where expected");
    if (*(volatile u32*)VECTOR_DSI != VECTOR_DSI_FIRST)
        return fail(why, "the DSI vector is not the OS's");

    // Storage. MEM1 heaps: the stub and the tables, then copies; MEM2 heaps: the page table, copies.
    u32 segA[MAXBLOCKS + 2], segN[MAXBLOCKS + 2], nSeg = 0, htab = 0;
    for (u32 i = 0; i < 6; ++i) {
        // (what fighter 4's keeps is for a costume loaded in the match, pps1_scratchAlloc)
        const u32 size = HEAP_FREE(BORROW[i]) - 0x100 - (BORROW[i] == 21 ? COSTUME_ROOM : 0);
        const u32 base = (u32)alloc(BORROW[i], size);
        if (!base)
            return fail(why, "could not take the borrowed heaps");
        // Whole pages only: a page shared with the heap next to it may be in the set.
        u32 a = (base + 0xFFF) & ~0xFFFu;
        u32 end = (base + size) & ~0xFFFu;
        if (BORROW[i] == 20) {
            end -= spare;
            e.spare = spare ? (void*)end : 0;
        }
        if (i < 2) {
            e.arena[i] = (u8*)a;
            e.arenaLeft[i] = end > a ? end - a : 0;
            continue;
        }
        if (!htab && end - a >= HTAB_SIZE * 2) {  // the page table, aligned to its size, and the space beside it
            htab = (a + HTAB_SIZE - 1) & ~(HTAB_SIZE - 1);
            if (htab > a) {
                segA[nSeg] = a;
                segN[nSeg++] = (htab - a) >> 12;
            }
            a = htab + HTAB_SIZE;
        }
        segA[nSeg] = a;
        segN[nSeg++] = (end - a) >> 12;
    }
    if (!htab)
        return fail(why, "no room for the page table");
    // The page table is read and written through MEM2's uncached BAT.
    e.htabUc = 0;
    for (u32 i = 0; i < 8; ++i) {
        const u32 up = e.st.bats[2 * i], lo = e.st.bats[2 * i + 1], b = up & 0xFFFE0000, uc = 0xC0000000 | (htab & 0x1FFFFFFF);
        if ((up & 3) && (lo & 0x20) && uc >= b && uc + HTAB_SIZE <= b + batSize(up) &&
            (lo & 0xFFFE0000) + (uc - b) == (htab & 0x1FFFFFFF))
            e.htabUc = uc;
    }
    if (!e.htabUc)
        return fail(why, "the memory layout is not the one expected (no uncached BAT over MEM2)");
    e.hashes = (Hash*)take(MAXCOPY * BLOCKS * sizeof(Hash));
    e.slotOf = (u16*)take(NPAGES * 2);
    e.flags = (u8*)take(NPAGES);
    e.pteOf = (u16*)take(NPAGES * 2);
    e.tracked = (u16*)take(NPAGES * 2);
    e.work = (u16*)take(MAXCOPY * 2);
    e.workPte = (u32*)take(MAXCOPY * 4);
    e.raw = (Run*)take(MAXRAW * sizeof(Run));
    e.parts = (Part*)take(MAXPART * sizeof(Part));
    e.stub = (u32*)take(sizeof(STUB));
    e.stubs = (u32)take(224);
    e.pageAt = (u16*)take(MAXCOPY * 2);
    e.cflags = (u8*)take(MAXCOPY);
    e.slotAddr = (u32*)take(MAXCOPY * 4);
    e.lcSave = (u32)take(0x4000);
    e.fence = (u32)take(32);
    if (!e.hashes || !e.lcSave || !e.fence || !e.slotOf || !e.flags || !e.pteOf || !e.tracked || !e.work || !e.workPte ||
        !e.raw || !e.parts || !e.stub || !e.stubs || !e.pageAt || !e.cflags || !e.slotAddr)
        return fail(why, "no room for the engine's tables");
    e.nSlots = 0;
    for (u32 i = 0; i < nSeg; ++i)
        for (u32 k = 0; k < segN[i] && e.nSlots < MAXCOPY; ++k)
            e.slotAddr[e.nSlots++] = segA[i] + (k << 12);
    e.st.slots = e.nSlots;
    // Only the DMA engine touches these: nothing of them may be left in the data cache.
    DC_FLUSH((void*)e.lcSave, 0x4000);
    DC_FLUSH((void*)e.fence, 32);

    // The set, less the borrowed heaps (only the engine's storage is in them).
    e.nRaw = 0;
    snapRanges(addRaw, 0, 0);
    memset(e.slotOf, 0xFF, NPAGES * 2);
    memset(e.flags, 0, NPAGES);
    e.nParts = 0;
    u32 bLo[6], bHi[6];
    for (u32 i = 0; i < 6; ++i) {
        bLo[i] = HEAP_INFOS[BORROW[i]].pool;
        bHi[i] = bLo[i] + HEAP_INFOS[BORROW[i]].size;
    }
    for (u32 r = 0; r < e.nRaw; ++r) {
        u32 a = e.raw[r].a;
        const u32 last = e.raw[r].e;
        bool skip = false;
        for (u32 i = 0; i < 6; ++i)
            skip |= a >= bLo[i] && last <= bHi[i];
        if (skip) {
            e.st.borrowed += (last - a + 0xFFF) >> 12;
            continue;
        }
        while (a < last) {
            const u32 pe = (a & ~0xFFFu) + 0x1000, end = last < pe ? last : pe, p = pageOf(a);
            if (p == NONE) {
                e.st.low += (end - a + 0xFFF) >> 12;  // on the 4 MB BAT: not tracked
            } else if (a == (a & ~0xFFFu) && end == pe) {
                e.flags[p] |= F_TRACKED;
                e.flags[p] &= ~F_PART;
            } else if (!(e.flags[p] & F_TRACKED) || (e.flags[p] & F_PART)) {
                if (e.nParts == MAXPART)
                    return fail(why, "too many shared pages in the set");
                e.flags[p] |= F_TRACKED | F_PART;
                e.parts[e.nParts].page = (u16)p;
                e.parts[e.nParts].off = (u16)(a & 0xFFF);
                e.parts[e.nParts].len = (u16)(end - a);
                ++e.nParts;
            }
            a = end;
        }
    }
    e.st.runs = e.nRaw;
    // The part entries in page order (whole pages drop theirs).
    u32 kept = 0;
    for (u32 k = 0; k < e.nParts; ++k)
        if (e.flags[e.parts[k].page] & F_PART)
            e.parts[kept++] = e.parts[k];
    e.nParts = kept;
    for (u32 i = 1; i < e.nParts; ++i) {
        const Part x = e.parts[i];
        u32 j = i;
        while (j && e.parts[j - 1].page > x.page) {
            e.parts[j] = e.parts[j - 1];
            --j;
        }
        e.parts[j] = x;
    }
    e.nTracked = 0;
    for (u32 p = 0; p < NPAGES; ++p)
        if (e.flags[p] & F_TRACKED) {
            e.tracked[e.nTracked++] = (u16)p;
            e.st.part += (e.flags[p] & F_PART) != 0;
        }
    e.st.pages = e.nTracked;

    // What the engine itself writes (its state, the fault handler's save area and stack, our stack
    // frames) never takes a first write: those of its pages in the set are copied now and left writable.
    e.nCopies = e.nWork = e.sent = 0;
    e.tag = ~0u;
    e.logicOnly = false;
    keepWritable((u32)&e, sizeof(e));
    keepWritable((u32)snapSave, sizeof(snapSave));
    keepWritable(r1 - 0x2000, e.stackFrom - r1 + 0x2000);
    // The threads' records: when another thread uses the FPU, the OS saves the last one's registers into its record
    // with SRR1 already set for the way back (OSFPUExceptionHandler, 0x801D8534). A fault there would lose it, the
    // thread would go on with interrupts off and the next exception would halt the console.
    for (u32 t = *(volatile u32*)0x800000DC, k = 0; okAddr(t) && k < 40; t = *(volatile u32*)(t + 0x2FC), ++k)
        keepWritable(t, 0x318);
    e.nOwn = e.nCopies;
    // The page table: every page in its primary group, the tracked ones read-only and unwritten.
    e.htabC = htab;
    e.st.htab = htab;
    memset((void*)htab, 0, HTAB_SIZE);
    DC_FLUSH((void*)htab, HTAB_SIZE);
    u8* fill = (u8*)e.work;  // per group, entries used (work is free until the first capture; HTAB_GROUPS bytes)
    memset(fill, 0, HTAB_GROUPS);
    for (u32 p = 0; p < NPAGES; ++p) {
        const u32 ea = pageEa(p), vsid = p < N1 ? VSID8 : VSID9, g = ((ea >> 12) & 0xFFF) ^ (vsid & 0xFFF);
        if (fill[g] == 8)
            return fail(why, "the page table overflowed");
        const u32 i = g * 8 + fill[g]++;
        e.pteOf[p] = (u16)i;
        u32 w1 = (ea & 0x1FFFF000) | PTE_R | (p < N1 ? e.wimg1 : e.wimg2);
        if ((e.flags[p] & F_TRACKED) && e.slotOf[p] == NONE) {
            w1 |= PP_RO;
            e.flags[p] |= F_PROT;
        } else if (e.flags[p] & F_TRACKED) {
            w1 |= PP_RW;
        } else {
            w1 |= PTE_C | PP_RW;
        }
        volatile u32* pte = (volatile u32*)(e.htabUc + i * 8);
        pte[1] = w1;
        pte[0] = 0x80000000 | (vsid << 7) | ((ea >> 22) & 0x3F);
    }
    asm volatile("sync" ::: "memory");

    // Copies go through the locked cache: Brawl has it on and mapped, or there is no engine.
    asm volatile("mfspr %0,920" : "=r"(e.st.hid2));
    if (!(e.st.hid2 & 0x10000000) || (e.st.bats[6] & 0xFFFE0002) != (LC | 2))
        return fail(why, "the locked cache is not on and mapped");

    // The stub, then the vector, then the table and the BATs, with interrupts off from the vector on.
    const u32 tramp = (u32)snapTrampoline;
    memcpy(e.stub, STUB, sizeof(STUB));
    e.stub[16] |= tramp >> 16;
    e.stub[17] |= tramp & 0xFFFF;
    DC_FLUSH(e.stub, sizeof(STUB));
    IC_INVALIDATE(e.stub, sizeof(STUB));
    const u32 msr = irqOff();
    e.vectorWas = *(volatile u32*)VECTOR_DSI;
    *(volatile u32*)VECTOR_DSI = 0x48000002 | ((u32)e.stub & 0x03FFFFFC);
    DC_FLUSH((void*)VECTOR_DSI, 4);
    IC_INVALIDATE((void*)VECTOR_DSI, 4);
    asm volatile("mfspr %0,25" : "=r"(e.sdr1Was));
    asm volatile("mfsrin %0,%1" : "=r"(e.sr8Was) : "r"(0x80000000u));
    asm volatile("mfsrin %0,%1" : "=r"(e.sr9Was) : "r"(0x90000000u));
    e.st.sdr1 = (htab & 0x1FFFFFFF) | ((HTAB_SIZE >> 16) - 1);
    e.st.sr8 = VSID8;
    e.st.sr9 = VSID9;
    asm volatile("sync; mtspr 25,%0; isync" ::"r"(e.st.sdr1) : "memory");
    asm volatile("sync; mtsrin %0,%1; mtsrin %2,%3; isync" ::"r"(VSID8), "r"(0x80000000u), "r"(VSID9), "r"(0x90000000u)
                 : "memory");
    for (u32 p = 0; p < NPAGES; ++p)
        tlbie(pageEa(p));
    syncAll();
    for (u32 i = 0; i < 8; ++i)
        if (e.st.batsSet[2 * i] != e.st.bats[2 * i])
            writeBat(i, e.st.batsSet[2 * i], e.st.batsSet[2 * i + 1]);
    for (u32 p = 0; p < NPAGES; ++p)
        tlbie(pageEa(p));
    syncAll();
    e.on = true;
    e.st.mode = SNAP_FAULTS;
    irqRestore(msr);
    // A write to a protected page, to see the first-write faults work (Dolphin raises none).
    for (u32 k = 0; k < e.nTracked; ++k)
        if (e.flags[e.tracked[k]] & F_PROT) {
            volatile u32* w = (volatile u32*)pageEa(e.tracked[k]);
            *w = *w;
            break;
        }
    if (e.st.faults)
        return true;
#if defined(PPS3_DEBUG) || defined(PPS3_TESTLINK)
    fallBack();
    // (a Dolphin's IOS leaves its memory unused: room for as many copies as without a spare part)
    for (u32 a = 0x93620000; e.nSlots < MAXCOPY; a += 0x1000)
        e.slotAddr[e.nSlots++] = a;
    e.st.slots = e.nSlots;
    copyAhead();
    return true;
#else
    snapStop();
    sprintf(why, "a write to a protected page did not fault (a Dolphin?)");
    return false;
#endif
}

void snapStop()
{
    if (!e.on)
        return;
    const u32 msr = irqOff();
    for (u32 i = 0; i < 8; ++i)
        if (e.st.batsSet[2 * i] != e.st.bats[2 * i])
            writeBat(i, e.st.bats[2 * i], e.st.bats[2 * i + 1]);
    asm volatile("sync; mtsrin %0,%1; mtsrin %2,%3; isync" ::"r"(e.sr8Was), "r"(0x80000000u), "r"(e.sr9Was), "r"(0x90000000u)
                 : "memory");
    asm volatile("sync; mtspr 25,%0; isync" ::"r"(e.sdr1Was) : "memory");
    for (u32 p = 0; p < NPAGES; ++p)
        tlbie(pageEa(p));
    syncAll();
    *(volatile u32*)VECTOR_DSI = e.vectorWas;
    DC_FLUSH((void*)VECTOR_DSI, 4);
    IC_INVALIDATE((void*)VECTOR_DSI, 4);
    e.on = false;
    irqRestore(msr);
    e.st.copies = e.nCopies;
    freeAll();
}

// No first-write faults came: the tracked pages all writable, and from now on the C bits of those with
// no copy are read too (SNAP_CBITS).
static void fallBack()
{
    e.st.mode = SNAP_CBITS;
    for (u32 k = 0; k < e.nTracked; ++k) {
        const u32 p = e.tracked[k];
        if (e.flags[p] & F_PROT) {
            e.flags[p] &= ~F_PROT;
            pteWrite(p, (pteRead(p) & ~3u) | PP_RW);
        }
    }
    syncAll();
}

void snapOpen()
{
    if (e.on)
        e.broken = true;
}

void snapAnew()
{
    if (!e.on)
        return;
    const u32 msr = irqOff(), t0 = tick();
#ifdef PPS3_TESTLINK
    const u32 last = pageOf(*(volatile u32*)0x800000D8);  // the FPU's last user, one of the records kept writable?
    e.st.fpu += last != NONE && e.slotOf[last] < e.nOwn;
#endif
    for (u32 k = 0; k < e.nTracked; ++k) {  // (a page may be writable with no copy: there was no room for one)
        const u32 p = e.tracked[k], s = e.slotOf[p];
        if (s < e.nOwn) {
            e.cflags[s] &= ~C_LOGIC;
            continue;
        }
        if (e.flags[p] & F_PROT)
            continue;
        e.slotOf[p] = NONE;
        const u32 w = pteRead(p) & ~PTE_C;
        if (e.st.mode == SNAP_FAULTS)
            e.flags[p] |= F_PROT;
        pteWrite(p, e.st.mode == SNAP_FAULTS ? (w & ~3u) | PP_RO : w);
    }
    syncAll();
    e.nCopies = e.nOwn;
    e.nWork = 0;
    e.tag = ~0u;
    e.broken = false;
#if defined(PPS3_DEBUG) || defined(PPS3_TESTLINK)
    if (e.st.mode == SNAP_CBITS)
        copyAhead();
#endif
    ++e.st.anew;
    if (tick() - t0 > e.st.irqMax)
        e.st.irqMax = tick() - t0;
    irqRestore(msr);
}

inline u32 pteAt(u32 copy) { return e.pteOf[e.pageAt[copy]] * 8 + 4; }

// The copies whose page was written since its C bit was last cleared, into work[], with the PTEs.
// With `stale`, those behind their page too. Nothing changes.
static u32 written(bool stale)
{
    for (u32 s = 0; s < e.nCopies; ++s)
        dcbf(e.htabC + pteAt(s));
    asm volatile("sync" ::: "memory");
    u32 n = 0;
    for (u32 s = 0; s < e.nCopies; ++s) {
        const u32 w = *(volatile u32*)(e.htabUc + pteAt(s));
        if ((w & PTE_C) || (stale && (e.cflags[s] & C_STALE))) {
            e.work[n] = (u16)s;
            e.workPte[n++] = w;
        }
    }
    return n;
}

// The first n of work[]: their pages unwritten again. The table's lines leave the cache before and after
// (a table walk may have cached one: written back, it only makes a page look written once more), then
// the whole TLB goes (64 sets).
static void clearC(u32 n)
{
    for (u32 pass = 0; pass < 2; ++pass) {
        for (u32 k = 0; k < n; ++k)
            dcbf(e.htabC + pteAt(e.work[k]));
        asm volatile("sync" ::: "memory");
        for (u32 k = 0; !pass && k < n; ++k)
            *(volatile u32*)(e.htabUc + pteAt(e.work[k])) = e.workPte[k] & ~PTE_C;
        asm volatile("sync" ::: "memory");
    }
    for (u32 i = 0; i < 64; ++i)
        tlbie(i << 12);
    syncAll();
}

// The set's bytes of shared page p from `from` (its copy in the locked cache), flushed for the GPU.
static void putParts(u32 p, u32 from)
{
    for (u32 k = firstPart(p); k < e.nParts && e.parts[k].page == p; ++k) {
        const u32 a = e.parts[k].off, n = e.parts[k].len, dst = pageEa(p) + a;
        memcpy((void*)dst, (const void*)(from + a), n);
        for (u32 x = dst & ~31u; x < dst + n; x += 32)
            asm volatile("dcbst 0,%0" ::"r"(x) : "memory");
    }
}

// Interrupts let in between two pages, as they were (msr) before the engine shut them out at irqAt.
static u32 irqAt;
static void irqGap(u32 msr)
{
    const u32 t = tick() - irqAt;
    if (t > e.st.irqMax)
        e.st.irqMax = t;
    irqRestore(msr);
    irqOff();
    irqAt = tick();
}

static void waitDma(u32 n, SnapOp& op)
{
    const u32 t = tick();
    dmaWait(n);
    op.wait += tick() - t;
}

// work[]'s pages into their copies (a capture) or back from them (a restore). Pages are processed in
// chunks of 16 (matching irqGap) with one batched cache pass + sync per chunk. Both load a page as it is now into
// one of the locked cache's four 4 KB buffers and hash it in 256-byte blocks; only the runs that differ from the
// copy move, to the copy or back from it. (Of the pages a frame writes, about a seventh of the bytes differ.)
// Restores take a whole page from its copy where that has no hashes yet, and where only parts of the page are in
// the set (F_PART: putParts).
static void move(bool restore, SnapOp& op, u32 msr)
{
    if (!e.nWork)
        return;
    irqGap(msr);
    lcSwap(STORE);
    u32 kb = 0;
    for (u32 base = 0; base < e.nWork; base += 16) {
        if (base) {
            waitDma(e.sent - 1, op);  // no page half in memory
            irqGap(msr);
        }
        const u32 cnt = e.nWork - base < 16 ? e.nWork - base : 16;
        u32 t = tick();
        for (u32 j = 0; j < cnt; ++j) {
            const u32 s = e.work[base + j], p = e.pageAt[s], ea = pageEa(p);
            if (!restore || !((e.cflags[s] & C_NOHASH) || (e.flags[p] & F_PART))) {
                for (u32 a = ea; a < ea + 0x1000; a += 32)  // its lines out to memory (they stay cached)
                    asm volatile("dcbst 0,%0" ::"r"(a) : "memory");
            } else if (!(e.flags[p] & F_PART)) {
                for (u32 a = ea; a < ea + 0x1000; a += 32)
                    asm volatile("dcbi 0,%0" ::"r"(a) : "memory");
            }
        }
        asm volatile("sync" ::: "memory");
        op.clean += tick() - t;

        u32 last[4];
        for (u32 j = 0; j < cnt + 2; ++j) {
            if (j < cnt) {
                const u32 b = j & 3, s = e.work[base + j], p = e.pageAt[s];
                if (j >= 4)
                    waitDma(last[b], op);
                const bool whole = restore && ((e.cflags[s] & C_NOHASH) || (e.flags[p] & F_PART));
                last[b] = dma(LC + b * 0x1000, phys(whole ? e.slotAddr[s] : pageEa(p)), 128, LOAD);
            }
            if (j < 2)
                continue;
            const u32 b = (j - 2) & 3, lc = LC + b * 0x1000, s = e.work[base + j - 2], p = e.pageAt[s];
            const u32 live = pageEa(p), copy = e.slotAddr[s];
            waitDma(last[b], op);
            if (restore && (e.flags[p] & F_PART)) {
                putParts(p, lc);
                kb += BLOCKS;
                continue;
            }
            if (restore && (e.cflags[s] & C_NOHASH)) {
                last[b] = dma(lc, phys(live), 128, STORE);
                kb += BLOCKS;
                continue;
            }
            t = tick();
            u32 differ = 0;
            for (u32 i = 0; i < BLOCKS; ++i) {
                const Hash h = hashBlock((const u32*)(lc + i * BLOCK));
                Hash& was = e.hashes[s * BLOCKS + i];
                if (h.a != was.a || h.b != was.b || (e.cflags[s] & C_NOHASH)) {
                    differ |= 1u << i;
                    if (!restore)
                        was = h;
                }
            }
            if (!restore)
                e.cflags[s] &= ~C_NOHASH;
            op.hash += tick() - t;
            if (restore && differ) {
                for (u32 a = 0; a < 0x1000; a += 32)
                    if (differ >> a / BLOCK & 1)
                        asm volatile("dcbi 0,%0" ::"r"(live + a) : "memory");
                asm volatile("sync" ::: "memory");
            }
            for (u32 i = 0; i < BLOCKS;) {
                if (!(differ >> i & 1)) {
                    ++i;
                    continue;
                }
                u32 k = i + 1;
                while (k < BLOCKS && (differ >> k & 1))
                    ++k;
                const u32 off = i * BLOCK, n = (k - i) * BLOCK;
                kb += n / BLOCK;
                if (restore)
                    dma(lc + off, phys(copy) + off, n / 32, LOAD);  // (the queue works in order)
                last[b] = dma(lc + off, phys(restore ? live : copy) + off, n / 32, STORE);
                i = k;
            }
        }
    }
    if (restore)
        asm volatile("sync" ::: "memory");
    waitDma(e.sent - 1, op);
    lcSwap(LOAD);
    irqGap(msr);
    op.blocks += kb;
}

static void timed(SnapOp& op, u32 t0, u32 t1)
{
    for (u32 k = 0; k < e.nWork; ++k)
        e.cflags[e.work[k]] &= ~(C_STALE | C_LOGIC);
    const u32 t = tick() - t0;
    ++op.n;
    op.ticks += t;
    if (t > op.ticksMax)
        op.ticksMax = t;
    op.pages += e.nWork;
    if (e.nWork > op.pagesMax)
        op.pagesMax = e.nWork;
    op.scan += t1 - t0;
}

bool snapCapture(u32 tag)
{
    if (!e.on)
        return false;
    // room for what the frames until the next capture may write for the first time
    if (e.nCopies > e.st.most)
        e.st.most = e.nCopies;
    if (e.broken || (e.st.mode == SNAP_FAULTS && e.nCopies * 2 > e.nSlots))
        snapAnew();
    SCHED_OFF();
    const u32 msr = irqOff(), t0 = irqAt = tick();
    if (e.st.mode == SNAP_CBITS) {
        for (u32 k = 0; k < e.nTracked; ++k)
            if (e.slotOf[e.tracked[k]] == NONE && (pteRead(e.tracked[k]) & PTE_C)) {
                ++e.st.late;
                e.broken |= !giveCopy(e.tracked[k]);
            }
        if (e.broken)
            snapAnew();
    }
    e.nWork = written(!e.logicOnly);
    clearC(e.nWork);  // (first: an interrupt let in below may write to one of them)
    const u32 t1 = tick();
    SnapOp& op = e.st.op[0][e.logicOnly];
    move(false, op, msr);
    timed(op, t0, t1);
    ++e.st.captures;
    e.tag = tag;
    irqRestore(msr);
    SCHED_ON();
    return !e.broken;
}

int snapRestore()
{
    if (!e.on || e.broken || e.tag == ~0u)
        return !e.on || e.broken ? -1 : -3;
    SCHED_OFF();
    const u32 msr = irqOff(), t0 = irqAt = tick();
    if (e.st.mode == SNAP_CBITS)
        for (u32 k = 0; k < e.nTracked; ++k)  // a page written with no copy from before it cannot go back
            if (e.slotOf[e.tracked[k]] == NONE && (pteRead(e.tracked[k]) & PTE_C)) {
                irqRestore(msr);
                SCHED_ON();
                return -2;
            }
    e.nWork = written(!e.logicOnly);
    clearC(e.nWork);
    const u32 t1 = tick();
    SnapOp& op = e.st.op[1][e.logicOnly];
    move(true, op, msr);
    timed(op, t0, t1);
    irqRestore(msr);
    SCHED_ON();
    return (int)e.nWork;
}

bool snapCopy(void* dst, const void* src, u32 len)
{
    u32 d = (u32)dst, s = (u32)src;
    len &= ~31u;
    if (!e.on || !len || ((d | s) & 31) || !memRange(d, d + len) || !memRange(s, s + len))
        return false;
    for (u32 a = 0; a < len; a += 32) {
        dcbf(s + a);
        asm volatile("dcbi 0,%0" ::"r"(d + a) : "memory");
    }
    asm volatile("sync" ::: "memory");
    u32 msr = 0;
    for (u32 off = 0; off < len;) {
        if ((off & 0x3FFFF) == 0) {
            SCHED_OFF();
            msr = irqOff();
            lcSwap(STORE);
        } else {
            irqRestore(msr);
            irqOff();
        }
        for (u32 b = 0; b < 4 && off < len; ++b) {
            const u32 n = len - off < 0x1000 ? len - off : 0x1000, lc = LC + b * 0x1000;
            dma(lc, phys(s), n >> 5, LOAD);
            dma(lc, phys(d), n >> 5, STORE);
            s += n;
            d += n;
            off += n;
        }
        dmaWait(e.sent - 1);
        if ((off & 0x3FFFF) == 0 || off == len) {
            lcSwap(LOAD);
            irqRestore(msr);
            SCHED_ON();
        }
    }
    return true;
}

u32 snapStubs() { return e.stubs; }
void* snapSpare() { return e.spare; }

void snapLogicOnly(bool on) { e.logicOnly = on; }

extern "C" void snapDraw(bool end)
{
    if (!e.on || !e.logicOnly)
        return;
    const u32 msr = irqOff(), t0 = tick();
    const u32 n = written(false);
    u16* const work = e.work;
    u32* const workPte = e.workPte;
    u8* const cflags = e.cflags;
    u32 m = 0;
    for (u32 k = 0; k < n; ++k) {
        const u16 s = work[k];
        u8& f = cflags[s];
        if (!end) {
            f |= C_LOGIC;
        } else if (!(f & C_LOGIC)) {  // only the draw wrote it: left behind its page
            f |= C_STALE;
            work[m] = s;
            workPte[m++] = workPte[k];
        }
    }
    if (m)
        clearC(m);
    e.nWork = 0;
    ++e.st.draws;
    e.st.drawPages += m;
    e.st.drawTicks += tick() - t0;
    irqRestore(msr);
}

u32 snapVerify()
{
    u32 bad = 0;
    for (u32 k = 0; k < e.nWork; ++k) {
        const u32 s = e.work[k], p = e.pageAt[s], live = pageEa(p), copy = e.slotAddr[s];
        for (u32 a = copy; a < copy + 0x1000; a += 32)
            dcbf(a);
        asm volatile("sync" ::: "memory");
        bool same = true;
        u32 at = live;
        if (e.flags[p] & F_PART) {
            for (u32 i = firstPart(p); i < e.nParts && e.parts[i].page == p; ++i)
                same &= !memcmp((const void*)(live + e.parts[i].off), (const void*)(copy + e.parts[i].off), e.parts[i].len);
        } else {
            for (u32 a = 0; a < 0x1000 && same; a += 4) {
                same = *(const u32*)(live + a) == *(const u32*)(copy + a);
                at = live + a;
            }
        }
        for (u32 a = copy; a < copy + 0x1000; a += 32)
            dcbf(a);
        if (!same && !(e.st.mode == SNAP_CBITS && (pteRead(p) & PTE_C))) {  // (written again since: by an interrupt)
            ++bad;
            e.st.badAt = at;
            e.st.badLive = *(const u32*)at;
            e.st.badCopy = *(const u32*)(copy + (at - live));
            dcbf(copy + (at - live));
        }
    }
    asm volatile("sync" ::: "memory");
    e.st.verified += e.nWork;
    return bad;
}
