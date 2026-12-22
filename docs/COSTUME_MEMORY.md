# Costume decompression and the Network heap

Research only (2026-12-20). No code was changed. It answers why a big costume freezes the load when
our module is resident, where Brawl picks the heap it decompresses costumes through, which heap can
take that job instead, and the smallest fix.

Marks: **V** = read in code, disassembly, logs or files; **I** = inferred. Paths:

| Short | Path |
|---|---|
| U: | `upstream/brawlonline.net/` |
| CPAC | `E:\Project+\Source\Project+\CompressPAC.asm` (the Wii SD card) |
| DOL | `D:\Code\BrawlDecomp\orig\RSBE01_02\sys\main.dol` |
| SM | `D:\Code\BrawlDecomp\orig\RSBE01_02\files\module\sora_melee.rel` |
| LOG | `D:\pplus-sd-20261219\pps1_runs\s4_costume_memory_20261220\two_dolphin_lobby_build_joiner.log` (Brawl's own `MEM-1/MEM-2 LAYOUT` dumps at every scene change) |

How the disassembly was read: capstone over the DOL, and over SM after applying its own relocation
table with the module placed at **0x8070A940** (sora_melee's `.text` then starts at 0x8070AA14).
That base comes from the module's strings: `.pcs` at file offset 0x3FFD10, `.pac` at 0x3FFD08 and
`Motion` at 0x3FFD34 land exactly on CPAC's `$80B0A650`, `$80B0A648` and `$80B0A674` **V**. Names
come from BrawlDecomp `config/RSBE01_02/symbols.txt`, its `rels/sora_melee/symbols.txt`, and U:'s
`game-code/lib/BrawlHeaders/RSBE01.lst`. Heap ids: BrawlDecomp
`include/lib/BrawlHeaders/Brawl/Include/sr/sr_common.h:5-63` **V**.

## 1. Findings

1. **The Network heap is P+'s choice, not Brawl's.** Vanilla Brawl decompresses fighter costumes
   through **heap 0x1F, FighterTechqniq** (the Final Smash heap). P+ changes it to Network with one
   Gecko write, `op li r9, 6 @ $8084FE2C`, in the code "Character Costumes are decompressed in the
   Network Heap [Kapedani, DukeItOut]" (CPAC:155-162), whose comment gives the reason: "final
   smashes and compressed costumes attempted to use the same memory allocation, causing crashes" **V**.
   The vanilla instruction at 0x8084FE2C is `3920001F li r9, 0x1F` (SM) **V**, and the compiled
   codeset carries the write: `0484FE2C 39200006` at offset 0x58A0 of `E:\Project+\RSBE01.GCT` **V**.
2. **The heap id goes into the archive as a pool pointer at request time.** Chain, all **V**:
   - `fn_27_141954` (0x8084C368, the fighter file list: every `Fit<Char>*.pac`, the Kirby hats) calls
     `fn_27_145338` (0x8084FD4C) 16 times (0x8084C588 ... 0x8084E4F0). P+'s other CompressPAC writes
     (0x8084CB10 `li r26,1`, 0x8084DF9C `li r0,1`, 0x8084D068) are inside `fn_27_141954`.
   - `fn_27_145338` sets `r9` at 0x8084FE2C (the decompression heap) and calls `fn_27_6FEB8`
     (0x8077A8CC), which passes r3-r10 on unchanged to `fn_800453AC` (utArchiveManager's load).
   - `fn_800453AC` keeps r9 in r26 (0x800453E0) and calls `fn_800151FC` with `r8 = r26`
     (0x800454E8).
   - `fn_800151FC` (the gfArchive's async load): `getHeap(r5)` is the destination pool, stored at
     `+0x14`; if the compressed flag (r7) is 1, `getHeap(r8)` is stored at **`+0x18`**
     (0x80015228-0x80015278); otherwise `+0x18` is 0. It then reads the file **into the destination
     pool** (`gfFileIOHandle::read(handle, path, pool +0x14, 0)` at 0x800152AC).
   So the field CPAC's dead code reads (`lwz r4, 0x18(r19)`, compared with `getHeap(6)`) is that
   `+0x18`: a `gfMemoryPool*`, fixed when the load is requested.
3. **Where the copy happens: DOL `fn_800158D8`, run on the main thread.** `fn_800166F0` walks the
   archive manager's two lists and calls it for each archive (0x80016728, 0x80016754); its only
   caller is `fn_8001750C` (0x800175F8) **V**, which BO's notes put on the main thread (gp-v5 note in
   `U:dolphin/Data/Sys/Rollback/gp-v29.json`) **I**. The compressed path, **V**:

   ```
   80015ca8  bl   CXGetUncompressedSize        ; r22 = uncompressed size
   80015cac  mr   r22,r3                       ; <- P+ HOOK (CPAC:18): an "ARC" file skips to 80015d24
   80015cb0  lwz  r3,0x18(r19)                 ; scratch pool (Network under P+)
   80015cb4  mr   r4,r21                       ; size = COMPRESSED size
   80015cb8  li   r5,0x20
   80015cbc  bl   gfMemoryPool::alloc          ; no null check
   80015cc0  mr   r23,r3
   80015cc4  ...  memcpy(r23, r24, r21)        ; compressed file -> scratch
   80015cd0  ...  gfHeapManager::free(r24)     ; free the read buffer in the fighter heap
   80015cd8  ...  r24 = alloc(r18, r22, 0x20)  ; uncompressed block, fighter heap (r18 = +0x14)
   80015cec  ...  CXUncompressLZ(r23, r24)
   80015cf8  ...  DCFlushRange(r24, r22)
   80015d04  ...  gfHeapManager::free(r23)     ; scratch freed at once
   ```

   The scratch block is exactly the compressed size, lives for one synchronous call, and nothing
   else allocates in the scratch pool in between. Its only purpose is to let the read buffer be
   freed before the uncompressed block is allocated in the same fighter heap. `alloc` failing
   returns 0, the `memcpy` writes to address 0 and the load hangs; that is BO's bug #75
   (`U:docs/game-code.md:100`: memcpy PC 0x80004354, then CXUncompressLZ at 0x80206018) **V**.
   `gfHeapManager::free` (0x80024A4C -> `free__FPv` 0x8002632C) finds the block by its own header,
   so a scratch block from any pool is freed correctly **V**.
4. **CPAC's "Extremely Aggressive Decompression" (HOOK @ $8001C100) is not in the codeset.** Its
   title starts with `!` (disabled) and `C201C100` is absent from RSBE01.GCT **V**. No P+ code
   touches 0x80015C00-0x80015E00 except the HOOK at 0x80015CAC (scan of RSBE01.GCT and BOOST.GCT for
   04/C2/06-type codes in that range; grep of every `@ $` in the card's sources) **V**.
5. **P+'s other CPAC hook (0x8084FDB8)** frees `*(0x805A0090)` through `fn_80037BE4` (a file
   handle's buffer: the HOME Menu's, CPAC calls it "the pause/endgame buffer") at every fighter file
   request, to make room in the Network heap **V** (code), **I** (that it is HOME's). s1 already
   bans the HOME Menu while the main module is resident (`onLoopTopBody` in `s1/source/s1.cpp`).
6. **Fighters load during the stage select**, not in scMelee: in LOG the `FitFox*.pac` /
   `FitFalco*.pac` reads come after `scSelctCharacter -> scSelStage` and before
   `scSelStage -> scMemoryChange` (lines 482-580) **V**. NOTES.txt of the same run: our module
   resident, default Sheik froze "at the stage select" **V**. Mid-match loads also use this path:
   Zelda/Sheik transformations read the other form's files, All-Star reloads fighters and Kirby hats
   (BO's gp-v15, gp-v25, gp-v26 notes in gp-v29.json) **I** (BO's observations, not re-checked here).
7. **Sizes on the Wii card** (`E:\Project+\pf\fighter`, every `Fit*.pac` that does not start with
   `ARC`, i.e. LZ-compressed): 801 files; largest `FitSamus27.pac` 1,096,170, `FitLinkAltR.pac`
   1,061,129, `FitLucario08.pac` 994,089, `FitSheik00.pac` 975,092. 250 are larger than 533,792 (the
   Network heap's largest free block at connect), 49 larger than ~812,000 (record mode), **none**
   larger than 1,153,632 **V**. (NOTES.txt's 211 of 750 counts costume files only.)

## 2. Which heap can take the scratch

Heap tables from LOG (Brawl's own dumps; the 2-player Fox vs Falco match on Dolphin with our module)
**V**:

| Heap (id) | Stage select (fighters load here) | In the match | In BO's rollback set (gp-v29) |
|---|---|---|---|
| Network (6) | 0x143800, our module + buffers: largest free 533,792 at connect | largest free 265,760 | no |
| FighterTechqniq (0x1F) | 0x92CABB00, 0x119B00, **0% used** | same heap; Entry files load into it at match start (`FitFoxEntry.pac` 268,960 at 0x92D83980, `FitFalcoEntry.pac` at 0x92D41D60); Final Smash data later | yes |
| StageResoruce (0x11) | does not exist | 0x92F2BE00, 0x666700 (6.4 MB), stage 2.07 MB | yes |
| Fighter1-4Resoruce (0x12-0x15) | 0x553400 each; slots 1-2 ~94% / 83% after load, 3-4 empty in a 1v1 | same | yes |
| MenuResource (0x2B) | 0x73EA00, 86% used at the dump | does not exist | no |
| InfoExtraResource (0x29) | MEM1 0x1CCE00 | does not exist | no |
| PokemonResource (0x26) | does not exist | 0x100100 (smaller than the biggest costume) | yes |

Notes:
- Heaps that do not exist in a scene have a null pool in `g_HeapInfos` (0x80494958):
  `gfHeapManager::dumpAll` skips null pools (`cmpwi r29,0; beq` at 0x80024AA4) and the dumps list
  different heap sets per scene **V**/**I**. Any chooser must check `getHeap(id) != 0`.
- An empty FighterTechqniq has a largest free block of about 0x119B00 - 0xA0 = **1,153,632**:
  `gfMemoryPool` init puts its sentinel at `ALIGN32(pool + 0x6F)` and the first free block 0x20
  after it (0x80025A1C-0x80025A70), and `getMaxFreeBlockSize` (0x8002606C) subtracts each block's
  0x20 header **V** (code) / **I** (the exact figure; measure it). The biggest costume rounded to
  0x20 is 1,096,192: 57 KB to spare.
- **Stage select:** FighterTechqniq is empty and nothing loads into it there, so it fits every
  compressed file on the card. MenuResource has only ~1 MB free; InfoExtraResource is 1.8 MB of
  MEM1 and may be used by the stage select's menus **I**.
- **Match:** FighterTechqniq is empty unless Entry files are still loaded (whether they are freed
  after the entry animation is **not known**) or a Final Smash is loaded. With both Entry files in
  it, ~614 KB below them is free **V** (addresses) / **I** (that nothing else is there). StageResoruce
  had ~4.4 MB free on Sky Sanctuary and receives no loads mid-match **I**.
- Fighter resource heaps are where the file IO thread reads fighter files, and the destination of
  this very decompression (r18). Using them as scratch risks a concurrent read or the uncompressed
  block not fitting; they are left out of the recommendation. (BO itself uses Fighter3/4Resoruce as
  scratch on the stage select for its portrait cards, "the two fighter heaps a 1v1 never uses":
  `U:game-code/PPOnline/source/sss_portraits.cpp:34-37` **V**.)
- **Decompressing in place in the fighter heap does not work in general:** before the costume is
  read, Fox's heap had ~1.6 MB free (5.33 MB heap, 5.02 MB used after load with a 1.33 MB costume),
  less than compressed + uncompressed together **I** (arithmetic from LOG). CPAC's disabled
  "aggressive" code decompresses from a block it has just freed, under the free list's header.

## 3. How Brawl Online deals with it

- **On Dolphin it moves its plugin out of the Network heap.** PPOnlineLoader links PPOnlineMain
  into a pool it makes in the MEM2 that real IOS keeps for itself (from `*(0x80003120)` + 0x20000,
  1 MiB, capped at 0x93800000), "Only under Dolphin / EmissaryRecomp: on a Wii, IOS lives there";
  the Network heap is then left entirely free for costumes (`U:game-code/PPOnlineLoader/source/loader.cpp:291-345`) **V**.
  Not available to us on a Wii.
- **Before that, it kept the Network heap's largest block big enough**: every menu copy from one
  registry at the bottom of the heap, all freed as soon as the scene is neither `muMenuMain` nor
  `scSelctCharacter` (`Labels::copyBlock`, `U:docs/game-code.md:100`) **V**.
- **Nothing in BO or P+ redirects the decompression heap** other than P+'s own `li r9,6`: grep of U:
  game-code for 0x8084FE2C / 0x80015CB0 / 0x80015CBC finds nothing, and the card's sources patch
  only 0x80015CAC and 0x8084FE2C **V**.
- The BO peer therefore always decompresses through an (empty) Network heap. Our change must not
  depend on the peer doing anything different, and it does not.

## Status (2026-12-20)

Implemented in `s1/source/s1.cpp` (`pps1_scratchAlloc`, `patchScratchAlloc`). Dolphin, record mode,
module 203,152 bytes: default Sheik loaded where it froze before; the log said
`costume scratch 975092 bytes: Network heap has 860128, taken from FighterTechqniq`.
Not yet checked: test 3 (coalescing), mid-match transformations (test 4), a session match, the Wii.

## 4. Recommended fix

**Replace the call at 0x80015CBC (DOL, `fn_800158D8`) with a call to our own chooser.** It keeps
the Network heap when the block fits, so nothing changes in the cases that work today, and
otherwise takes the scratch from FighterTechqniq (Brawl's own original choice), then StageResoruce.

- **Site:** `0x80015CBC`, original word `0x4800FF9D` (`bl 0x80025C58`, `gfMemoryPool::alloc`) **V**.
  Arguments at that point: r3 = the archive's `+0x18` pool, r4 = compressed size, r5 = 0x20.
- **Patch:** a direct `bl ppsScratchAlloc` written once at install, then `ICInvalidateRange`. The
  function must be in s1's module (PPS1.rel, Syringe heap ~0x817BA5A0, about 24.7 MB from the site,
  inside `bl`'s ±32 MB); the main module in MEM2 is out of range (or go through a MEM1 thunk as
  PPOnlineLoader does). A Syriinge `sySimpleHook` would make it a plain `b`, so the replacement
  would also need its own return; the 4-byte `bl` is simpler. Do not hook 0x8084FE2C: P+'s code
  handler rewrites that word every frame (`04` code), so a hook branch there would be overwritten.
- **Behaviour** (C, same signature as `gfMemoryPool::alloc`):

  ```c
  extern "C" void* ppsScratchAlloc(void* pool, u32 size, int align)
  {
      // only the costume path P+ set up (CompressPAC.asm: li r9,6 @ $8084FE2C)
      if (pool == getHeap(6 /*Network*/) && getMaxFreeBlockSize(pool) < size + 0x40) {
          static const u8 ids[] = { 0x1F /*FighterTechqniq*/, 0x11 /*StageResoruce*/ };
          for (u32 i = 0; i < sizeof(ids); ++i) {
              void* p = getHeap(ids[i]);                 // 0x800249CC; 0 when not in this scene
              if (p && getMaxFreeBlockSize(p) >= size + 0x40) { pool = p; break; }  // 0x8002606C
          }
          // log once per load: size, chosen heap, the Network heap's largest block
      }
      return alloc(pool, size, align);                   // 0x80025C58
  }
  ```

  If neither fits, it behaves as today (hang), with a log line saying so.
- **Install** next to s1's other hooks (the `api->syInlineHook` / `sySimpleHook` calls in `s1/source/s1.cpp`), regardless of mode: while
  the main module is not loaded the Network heap is free and the chooser never changes anything.
- **Rollback:** restore the word `0x4800FF9D` at 0x80015CBC (and invalidate), or take PPS1.rel back
  to the previous build.

### Risks

- **Simulation and the BO peer.** The BO Dolphin is unchanged. On the Wii the scratch block exists
  only inside one main-thread call, and freeing it returns the pool's free list to what it was
  (**I**: `gfMemoryPool` coalesces on free; check it, below), so later allocations in
  FighterTechqniq / StageResoruce land where they would have. Those heaps are in BO's rollback set,
  but the Wii runs lockstep with no rollback, and what crosses the wire is `bo_frame_checksum`: the
  game frame, three RNG words and fighter fields, no heap bytes (`online/match/bo_start.c:813-840`)
  **V**. Left over: freed memory there now holds compressed-costume bytes; only code that reads
  uninitialised memory could see that, and such code would already differ between a Wii and
  Dolphin.
- **Concurrent reads (far-fetched).** The file IO thread allocates read buffers in the destination
  pool it was given (**I**: the request carries a pool, `read(handle, path, pool, 0)`, and the size
  is known only once the file is open). A file read into FighterTechqniq (a Final Smash, an Entry
  file) at the same moment as a mid-match costume decompression could find the heap short by the
  scratch block, on the Wii only. It needs items on and a Smash Ball taken in the same frames as a
  transformation's or All-Star fighter's costume load. Handling it (waiting for the IO queue or
  trying StageResoruce first in a match) adds code; not recommended unless seen.
- **Mid-match fit is not proven.** If Entry files stay in FighterTechqniq for the whole match and
  the stage leaves under ~1.1 MB in StageResoruce, a mid-match transformation to a big costume
  (default Sheik) would still hang. Measure both heaps in a match (below).
- **Mutex.** `gfMemoryPool::alloc` takes the pool's mutex only if its flag at +0x24 is set
  (0x80025C6C-0x80025CA0) **V**; the main-thread call is the same as Brawl's original use of
  FighterTechqniq here.

### Confidence

- That the scratch pool is chosen at 0x8084FE2C, cached at `+0x18`, used once at 0x80015CBC for
  exactly the compressed size and freed at 0x80015D08: high (read end to end in disassembly).
- That the chooser fixes every stage-select load on the card: high (empty FighterTechqniq vs the
  largest file), pending the measured free size.
- That it fixes mid-match loads: medium (depends on FighterTechqniq / StageResoruce in a match).
- That it cannot desync against the BO peer: high for the checksum as implemented; medium overall
  (the far-fetched IO case, uninitialised reads).

## 5. What needs a Dolphin test

1. Record mode, module resident: P1 default Sheik (`FitSheik00.pac`) vs Falco on a fixed stage
   (froze before). Expect the load to pass and the chooser's log line to name FighterTechqniq.
2. `FitSamus27.pac` (Samus costume 9, the biggest) the same way.
3. Around one decompression, log `getMaxFreeBlockSize` and the block count of the chosen heap
   before and after: equal means the free coalesces (closes the **I** above). Also log
   FighterTechqniq's empty largest free block (expected ~1,153,632).
4. In a match: FighterTechqniq's and StageResoruce's largest free block every few seconds after GO
   (are Entry files freed?), then a Zelda -> Sheik transformation with the module resident (the
   mid-match path; the Network heap has ~265 KB then).
5. Two Dolphins in a session (ours vs ours), Zelda/Sheik transforming, then the same against a BO
   Dolphin: no checksum mismatch, no "setup differs".
6. Then a real Wii run with default Sheik, as test 1.
