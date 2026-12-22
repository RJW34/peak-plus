# S3 design: the match start on the Wii

Written 2026-12-20 for stage S3 of [MATCH_PLAN.md](MATCH_PLAN.md). **U:** = `upstream/brawlonline.net`
at `9e3d7a6` (`upstream.lock`); every `U:` line number below is in that tree. Repo paths are relative
to this repository. **V** = read in code; **I** = inference, to be tested. Nothing here was run.

The session code this ports is `U:core/src/Rollback/GameplaySession.cpp` (written **GS** below).

## 0. Summary

Brawl Online starts a match in four steps, all at the game's loop top (0x800171B4):

1. **Match start** (the loop top that sees the scene change to scMelee pending): the joiner waits for
   the host's init block, takes its stage variant, both pin the substage and the 16:9 screen byte,
   seed the three RNGs from `MatchSeeds(session seed, match index)`, set the task id counter to
   0x10000 and move live task ids out of its way. The stage constructor seeds again.
2. **Barrier** (the loop top before game frame 2, frame counter 1): both compare the setup hash; the
   host sends its sync block, task order and the countdown buttons; the joiner writes the sync block,
   moves task ids again and relinks its scheduler lists into the host's order.
3. **Countdown** (frames 2-119): every port gets fixed buttons, no rollback; GekkoNet's handshake runs.
4. **Start barrier** (the loop top before frame 120): file and sound loads are waited out, both say
   `at_start`, the host says `go`, and frame 120 is GekkoNet's frame 0.

PPS1 already does, on hardware, everything in step 1 except the joiner's wait and init-block merge,
the real seed function and the screen pin, plus the load waits, the pad-slot writing and the
one-step pacing of steps 3-4. `online/match` already has every message format. New for S3: the
session state machine, `MatchSeeds`, the init-block merge, the sync block read/write, the task order
read/relink, the hold sample, the countdown slots, the start barrier, and a GekkoNet handshake glue.
The task relink is about 60 lines of plain memory writes; what is hard about it on a Wii is
receiving the host's 5-11-datagram barrier message, and whether the task name sets match at all
(section 3).

## 1. Brawl Online's sequence, from "both peers in the session" to frame 120

### 1.1 Where it runs in their Dolphin

- **Net thread** (`NetThread`, GS:4381-4709): receives every datagram, runs `HandleControl` on control
  messages, sends our state every 50 ms (GS:4661-4664), pings every 200 ms (1000 ms once running,
  GS:4692-4702), drops a silent peer (GS:4544-4600).
- **CPU thread, loop top**: an HLE hook on 0x800171B4 runs `Gprb::PadsOnLoopTop` then
  `Session::OnLoopTop` (U:dolphin/Source/Core/Core/HLE/HLE_Misc.cpp:186-194). Returning without
  `ContinueFrame` keeps the game at the loop top; waits there run in host code, so **no guest thread
  runs and emulated time stands still** (GS:8060-8061, `HostWait`).
- **CPU thread, stage constructor**: an HLE hook on `__ct__7stMelee` 0x809435F0
  (U:dolphin/Source/Core/Core/HLE/HLE.cpp:201) runs `Session::OnStageCreate` (GS:13159).
- **Pacing**: during `Countdown`, `StartBarrier` and `Running` (`DrivesLoop`, GS:13970-13974) each loop
  pass runs exactly one logic step (HLE_Misc.cpp:694-698, 730-740).

### 1.2 The state message ("st", `SendState`, GS:3230-3392)

| Key | Sent | Value |
|---|---|---|
| `t`,`v` | always | `"st"`, 1 |
| `gb`,`sp` | always | 1 (takes 'B' bundles; takes 548-byte pieces) (GS:3239-3241) |
| `sg` | if suggestions on | 1 (GS:3243-3244) |
| `host`,`slot`,`name`,`game`,`sel`,`match` | always | decider flag, in-game port, name, game id, selections, match index (GS:3245-3250) |
| `seed` | host, once it has one | session seed (GS:3251-3252) |
| `at_s`,`applied`,`at_start`,`go` | always | barrier steps (GS:3253-3256) |
| `setup` | always | setup hash, 16 hex digits (0 before the barrier) (GS:3257) |
| `hold`,`hold_after`,`cdl` | with `at_s` | held buttons at the barrier, true, 1 (GS:3258-3264) |
| `setup_key`,`setup_start`,`setup_cv` | `at_s` and phase Barrier | key bytes in hex, 120, 2 (GS:3267-3272) |
| `lock`,`winner`,`behind` | always | lobby lock-in, last winner, speed flag (GS:3273-3279) |
| `match_setup` | host with a setup | lobby only (GS:3274-3275) |
| `init`,`init_match` | host once it took its init block | 0x20 bytes hex, match index (GS:3306-3310) |
| `sync`,`ports`,`tasks` | host, `at_s`, sync valid, **not yet past the barrier** | sync block, match ports, task names per list (GS:3316-3330) |
| `holds`,`holds_until`,`cd_ahead` | with `sync`, once holds are fixed | 4 holds; 140 if every peer keeps them; frames ahead if countdown input is on (GS:3332-3342) |

Sending rules: a changed text is sent now and on the next two ticks; unchanged text is resent every
50 ms tick except in Countdown/StartBarrier/Running, where it goes at most every 500 ms
(GS:3345-3355). A text over one datagram goes as 'F' pieces; an unchanged text keeps its piece id and
each copy starts one piece further on, so a receiver completes it from several copies
(GS:3368-3381, `SendControlCopy` GS:2150-2169). Pieces are 548 bytes to a peer whose state has
`sp`, else 1200 (GS:2157-2162). The host's barrier message is about 5.5-6 KB (GS:3197-3202, 3311-3315).

### 1.3 What `HandleControl` takes from a peer (GS:3772-4137)

`leave` → `OnPeerLeft` (GS:3787-3810); `desync` (GS:3811-3841); `cd` → `HandleCountdownInput`
(GS:3842-3847). For `st`: `host` makes the first claimant the host (GS:3889-3895); `at_s`, `applied`,
`at_start`, `go`, `match` copied (GS:3900-3916); `hold` (+`hold_after`, `cdl`) only with `at_s` and the
same match index (GS:3918-3927); `init` only if exactly 0x20 bytes with `init_match` (GS:3928-3938);
`setup` hash (GS:3939-3948); `setup_key` (GS:3950-3961); `seed` only from the host, which sets
`have_seed` (GS:4066-4071); `ports` (GS:4072-4073); `sync` via `SyncBlockFromJson` (GS:4074-4078,
2410-2462); `tasks` via `TaskListsFromJson` (GS:4081-4088, 3535-3555); `holds` only with `at_s` and the
same match (GS:4091-4112). Phase Connecting becomes Connected once every peer has been heard
(GS:4122-4135).

### 1.4 Timeline (1v1 outside rooms: host on P1, joiner on P2)

**T0. Session.** `Connect` (GS:10044-10273). Unported 1v1: host `local_slot` 0, joiner 1; the joiner's
peer is the host, confirmed by address (GS:10056-10088); a matchmade host also knows the joiner's
address and sends from the start (U:dolphin/Source/Core/Core/Rollback/GameplayOnlineBackend.cpp:73-80).
Host: `session_seed = std::random_device()` (GS:10261-10265); `have_seed = host` (GS:10151);
`match_index = 0` (GS:10159). Phase Connecting; net thread on.

**T1. Menus.** Both send `st` every 50 ms and ping. The joiner learns the host and `seed`. Connected
once the other is heard.

**T2. Match start, at a loop top** (GS:12816-12849). Taken at the first loop top where the next scene
(gfSceneManager +8) is scMelee and the current is not ("before the scene change"), or else the first
loop top in scMelee; never in the online waiting room (`IsNextSceneMelee`, `IsSceneMelee`,
`IsWaitingRoom`, U:core/src/Rollback/GameplayRollback.cpp:138-174). Only if `!did_frame0`, phase
Connected, and host or `have_seed`; otherwise skipped (the match then loads unseeded and only the
barrier's sync block can save it). `ApplyMatchStart` (GS:11682-11797):

| # | Who | Action | Guest write |
|---|---|---|---|
| a | joiner | wait until the host's `init` for this `match_index` is in; 60 s, then phase Error "the host's match setup never arrived" (GS:11691-11712) | - |
| b | host | `PinSubstage(file_load=false)` (GS:11725); `init_block = mm+0x08..+0x28` (GS:11726-11727, 1517-1524) | STEX-0x7E and mm+0x08+0x14 (below) |
| c | joiner | `MergeInitBlock`: the host's block may differ only at +0x14 (≤ 0x0F), else ours is kept (U:core/src/Rollback/PeerData.cpp:306-331); written if changed (GS:11729-11750); then `PinSubstage` (GS:11753) | mm+0x08, 0x20 bytes |
| d | both | `PinSubstage`: where P+ picks a random substage for this stage (STEX at 0x8053F000 for this stage, no keep/dual-load flag, operation not 0/0xFF, range ≠ 0), the agreed one `(MatchSeeds(seed, m)[0] >> 8) % range` unless P+ already picked one (GS:11608-11671) | u8 0x8053EF82; u8 mm+0x1C |
| e | both | `PinScreenSetting`: `(byte & ~0xC0) | 0xC0` (GS:1188-1205) | u8 `*(*(0x805A00E0)+0x24)+0x838` |
| f | both | `seeds = MatchSeeds(session_seed, match_index)` (GS:11780, 1869-1877) | u32 0x805A00BC, 0x805A0424, 0x8059FF58 |
| g | both | task id counter (GS:11784) | u32 0x8059C668 = 0x10000 |
| h | both | `MoveTaskIdsOutOf(0x10000)`: every task in the 17 lists at sched+0x14 and the list at sched+0x130 (next at +8) whose id (+0x28) is in [counter, 0x7FFF0000) gets the lowest id ≥ 0x7FFF0000 no live task holds (GS:1721-1773) | u32 task+0x28 |
| i | both | `did_frame0 = true` (GS:11786) | - |

`MatchSeeds` is `std::seed_seq{seed, match_index, 0x50502b31}.generate(3 words)`, words 0 and 1 masked
with 0x7FFFFFFF (GS:1869-1877).

**T3. Stage constructor** (GS:13159-13216), inside the loading pass. Not in the waiting room; only in
phase Connected with a seed. If `!did_frame0`: `ApplyMatchStart` here (it can block, without a
redraw). Else: write the three seeds again and `PinSubstage(false)`; the serial counter is left alone
(GS:13199-13215).

**T4. Barrier entry** (GS:12850-12940), at the loop top where `IsSimStart`: frame counter
(0x901812A4) == 1 and persistent counter (0x901812B4) > 1 (GS:8186-8192). In order: `setup_hash =
SetupHash(g, 120)`, `setup_key`, `setup_start` (GS:12855-12857); `task_order = TaskOrderNames(g)`
(GS:12867); `match_ports` = 0x3 unported, else `HumanPorts` with checks (GS:12871-12902); host:
`sync = ReadSyncBlock` (GS:12921-12922); `hold = SampleHold()` (GS:12923, 8221-8229); `at_s = true`,
`applied = IsHost()` (GS:12927-12928); phase Barrier; `SendState()` at once (GS:12935-12936).

**T5. Barrier loop** (GS:12946-13110), at the same loop top, every 0.5 ms, no guest code:

1. Fail checks, each to `EndRunning`, phase Error, and a `leave` from the net thread: a peer's
   setup hash differs ("match setup differs (local X, peer Y)", GS:12954-12962); the host changed
   ("the host left before the match started", GS:12966-12967); `start_abort` (GS:12969-12970); the
   host's ports differ from ours (GS:12981-12986).
2. Host: once every peer has `at_s` with a hold, fix `holds[p] = hold & 0x3F7F` for match ports,
   `holds_until = 140` if every peer sent `hold_after`, countdown input if every peer sent `cdl`
   (`CountdownInputStart(CountdownAhead(rtt))`), and `SendState` (GS:12999-13031).
3. Joiner: once the host has `at_s`, a valid `sync`, `holds` and (with `sync_task_order`, default true,
   U:core/include/BrawlOnline/Rollback/GameplaySession.h:257) `tasks`: copy holds, `holds_until`,
   countdown input (GS:13035-13040); **`WriteSyncBlock`** (GS:13045); **`ApplyTaskOrder`** (GS:13047-13048);
   `applied = true`; `SendState`; `countdown_at = now + max RTT / 2` (GS:13051-13058).
4. Proceed: host when every peer has `at_s` and `applied`; joiner when it applied, every peer did,
   and `now ≥ countdown_at` (GS:13070-13072). Then: phase Countdown, `CreateGekko` (initial save
   deferred), the pads set to `CountdownSlots()`, and the frame runs (GS:13073-13087).
5. 60 s from barrier entry: "barrier timed out" (GS:13088-13095).

**T6. Countdown** (GS:12585-12697), every loop top with frame counter `fc`: if countdown input is on,
sample, agree and send `cd`, and wait up to 10 s for the host's buttons for `fc+1` ("the countdown's
input never came", GS:12594-12615, 8557-8659); every port's pad = `CountdownSlots(fc+1)`
(GS:12616-12617, 8665-8688): ports outside `match_ports` read error 0xFF (no controller), the others
their hold's buttons (big-endian at +0x2/+0x3 and +0x6/+0x7) and type at +0x3F; `PumpGekkoInCountdown`
(GS:12619-12626, 8158-8184) runs GekkoNet's handshake. While `fc+1 < 120` the frame runs normally
(GS:12627-12628). The live countdown input (`cd`) is only on when every player's build sends `cdl`
(GS:13025, 8296-8309).

**T7. Last countdown loop top** (`fc+1 == 120`): `RunIoWait` (GS:12630-12631, 13537-13601): while file
requests are queued (`gfFileIOManager` 0x8059FFF4 +8/+0xC queues) or sound groups load (sndSystem
0x805A01D0 +0xB98, +0xCC8/+0xCCC) or a music stream is being prepared, alternate guest calls of
`gfFileIOManager::update` 0x80022F84 and `VIWaitForRetrace` 0x801E892C from the loop top, at most 600
retraces per wait. Then (Dolphin only) region set, `CreateGekko` if it failed, replay start, deferred
base snapshot (GS:12660-12689); `at_start = true`, phase StartBarrier, `SendState` (GS:12690-12696).

**T8. Start barrier** (GS:12698-12787), every 0.5 ms: GekkoNet update until its session has started
(the update that sees it may carry frame 0's events, kept for the first frame) (GS:12703-12730); resend
`cd`; host: once every peer has `at_start` and GekkoNet started, `go = true`, `SendState` now,
`start_at = now + max RTT / 2` (GS:12744-12753). Start: host at `start_at`; joiner when the host's `go`
is in and its own GekkoNet started (GS:12754-12765). 60 s: "start barrier timed out" (GS:12768-12775).

**T9. Frame 120.** `StartRunning` (GS:8944-9010), then `RunFrame`; game frame 120 is session frame 0
(GS:8251). From here `RunIoWait` runs at every loop top before the frame (GS:12576-12581).

### 1.5 The control exchange, side by side

| Step | Host (P1) sends | Joiner (P2) sends | Wait condition |
|---|---|---|---|
| T1 | `st` + `seed` every 50 ms | `st` every 50 ms | - |
| T2 | `st` + `init`,`init_match` from its match start on | - | joiner: host's `init` for match m (60 s) |
| T4 | `st` `at_s`, `applied`, `setup`, `setup_key`, `hold`, `sync`, `ports`, `tasks` (5-11 pieces) | `st` `at_s`, `setup`, `setup_key`, `hold` (2-4 pieces) | - |
| T5 | + `holds` (new text: new piece id) | - | joiner: host `at_s` + sync + holds + tasks |
| T5 | - | `st` `applied` | host: joiner `applied`; joiner: `countdown_at` |
| T6 | `st` without `sync` (past barrier); GekkoNet SyncRequest/Response ('G'/'B') | GekkoNet SyncRequest/Response | GekkoNet: 4 responses each way |
| T7 | `st` `at_start` | `st` `at_start` | - |
| T8 | `st` `go` | - | host: joiner `at_start` + own GekkoNet started; joiner: host `go` + own GekkoNet started |

Throughout: 'P'/'Q' pings; a peer with no whole control message for 7191 ms at delay 2
(`PeerSilenceTimeoutMs`, U:core/include/BrawlOnline/Online/Timeouts.h) while no GekkoNet session
exists is dropped, unless its datagrams still come (GS:4544-4600); a peer never heard for 20 s ends the
session (GS:4606-4643); a session in Error sends `leave` with its reason, 3 copies (GS:4672-4678,
2188-2205).

## 2. Each step: done by PPS1, done by `online/match`, or new

PPS1 = `s1/source/s1.cpp` (hooks and addresses verified on hardware in S0). M = `online/match`.

| Step (upstream) | Status | Where / what is new |
|---|---|---|
| UDP socket, per-frame send/recv | done (S1) | `online/ppw_net_wii.c` `ppw_fast_send` / `ppw_fast_recv`; 4 send and 4 receive slots (ppw_net_wii.c:669-670) |
| `st` text, `leave`, `cd`, reading any control message | done (M) | `bo_write_state`, `bo_write_leave`, `bo_write_cd`, `bo_read_control`, `bo_tasks_next` (bo_control.h) |
| 'C'/'F' datagrams, reassembly, pings | done (M) | `bo_control_datagram`, `bo_reasm_add`, `bo_ping`, `bo_pong_time` (bo_frame.h) |
| Setup key and hash (GS:1392, 1574) | done (M), never run on a Wii | `bo_setup_key`, `bo_setup_hash` |
| GekkoNet handshake (T6) | done (M) | `bo_gekko_link_*` (bo_gekko.h); tested against real GekkoNet on the PC |
| Session state machine: phases, `HandleControl` semantics, send rules, timeouts, `EndRunning` resets (GS:5776-5819) | **new** | portable C over the M functions, single-threaded (section 4) |
| Direct session without mm/ENet | **new** (small) | config: peer address, role, local port; matchmade 1v1 (ENet → raw UDP) stays for S4 |
| Loop-top hook 0x800171B4 | done (PPS1) | `onLoopTopBody` s1.cpp:867; the loader also hooks it (online/wii/loader.cpp:46): the two must become one plugin (section 4) |
| Match-start trigger "next scene scMelee" (GS:12823) | **new** | read gfSceneManager (0x805A0060) +8 → scene, name `scMelee` (GameplayRollback.cpp:163-174); PPS1 armed from `scMelee::start` instead (`onSceneStartBody`, s1.cpp:712), which stops being used |
| Joiner's wait for the host's init block (T2a) | **new** | blocking wait in the loop top, polling the network |
| `InitBlock`, `MergeInitBlock` (T2b-c) | **new** | mm+0x08, 0x20 bytes; merge rule from PeerData.cpp:306-331 |
| `PinSubstage` (T2d) | done (PPS1) | `pinSubstage`/`agreedSubstage` s1.cpp:566-593, given the new seed; the stage-file-load pin (sora_melee 0x80949C20, GS:13218) is still not done: P+'s own hook branches from that instruction (s1.cpp:38-40) |
| `PinScreenSetting` (T2e) | **decision** | PPS1 records the byte (s1.cpp:736-748). Recommended for S3: refuse to start the session unless the byte is 0xC0 (a 16:9 Wii); pinning it also needs the camera setter PPOnline calls (0x8001A108 on the manager from 0x80019FA4, U:game-code/PPOnline/source/online_match.cpp:202-208, 628-635), which can reconfigure video and was never tried on hardware | **Changed 2026-12-20:** the refusal stopped the first two-Dolphin match (both read 0x40, 16:9 under P+ 3.2.1), so the session now writes 0xC0 at each match start (pin_screen = 1, no camera call, as GS:1188). The two-Dolphin match then recorded 0xC0 on both sides and matched on all 3855 frames.
| RNG writes (T2f) | done (PPS1) | `writeSeeds` s1.cpp:309; addresses proven |
| `MatchSeeds` (GS:1869) | **new** | C port of `std::seed_seq::generate` (fully specified by the C++ standard), tested against `std::seed_seq` on the PC; replaces PPS1's test-only `matchSeeds` (s1.cpp:302) |
| Serial counter + `MoveTaskIdsOutOf` (T2g-h) | done (PPS1) | s1.cpp:750-751, `moveTaskIds` s1.cpp:541-561 (same walk; equivalent result) |
| Stage constructor (T3) | done (PPS1 hook) | hook sora_melee +0x238BDC (s1.cpp:118, 1109); body changes to GS:13181-13216's rules (phase, seed, `did_frame0`) |
| PPS1's re-seed at frame 1 (s1.cpp:816, in `onMatchRuns`) | **remove** | Brawl Online does not re-seed there; the host reads the RNGs as the load left them |
| `IsSimStart` (T4) | done (PPS1) | s1.cpp:883-888 (`onLoopTopBody`) |
| `TaskOrderNames` (GS:1613-1651) | **new** | section 3 |
| `ReadSyncBlock` (GS:1787-1806) | **new** | RNG, serial, start points read by PPS1 already (s1.cpp:808-817, `onMatchRuns`); add g_GameFrame 0x901812A0 (0x18 bytes) and `*(0x8059FFAC)+0x100` (U:core/include/BrawlOnline/Rollback/GameplayRollback.h:41-52) |
| `SampleHold` (GS:8221-8229) | **new** | the local pad's slot at 0x805BAD00 + pad*0x40: bytes 2-3 & 0x0F7F, 0 if +0x38 ≠ 0, type<<12 for a Wii pad (GameplayRollback.h:61-70, GameplayRollback.cpp:2225-2229) |
| Host's holds; joiner's apply; proceed (T5) | **new** | logic only |
| `WriteSyncBlock` (GS:1808-1866) | **new** | section 3; calls PPS1's `moveTaskIds` with the host's serial |
| `ApplyTaskOrder` (GS:1655-1700) | **new** | section 3 (the S3 unknown) |
| Countdown pads (T6) | done (PPS1 mechanism) | `writePads`/`useSlots` at the loop top and the pad-thread hook 0x8002BA84 (s1.cpp:407-429, 1009-1013); content changes from generated input to `CountdownSlots`, written for all four ports |
| Live countdown input `cd` | **not in S3** | the Wii leaves `cdl` out of its state; Brawl Online's host then turns it off (GS:13025) and every machine runs the countdown on the barrier holds alone. `bo_write_cd` exists for later |
| `RunIoWait` (T7) | done (PPS1) | `loadsPending`/`ioWait` s1.cpp:597-645; change: after 600 retraces keep waiting at later loop tops as upstream does (GS:13542, 13572-13581) instead of stopping for the match. The music-stream part (GS:13500-13519) needs the sound archive player from a sound hook: not done (matters for sudden death, bug #215 in GS:13489-13496) |
| One logic step per pass | done (PPS1) | `pacing` s1.cpp:1058-1080, from frame 1 (upstream: from the countdown; the barrier runs no frame, so the same frames are paced) |
| Stage clock | done (PPS1) | `hkGetTime` s1.cpp:977; PPOnline brings its own in S4 (`stage_clock.cpp`): only one may hook OSGetTime |
| Start barrier, `go`, `start_at` (T8) | **new** | logic, plus a tick-accurate wait for `start_at` |
| Frame 120 onward | S4 | GekkoNet inputs, holds kept to frame 140 (`HoldsAfterCountdown` GS:8252-8265, `KeepPortType` GS:8271-8280), time sync, desync check |

## 3. The sync block and the task relink

### 3.1 Sync block (`SyncBlock` GS:176-187)

| Field | Host reads at T4 (GS:1787-1806) | Wire (GS:2387-2408) | Joiner writes at T5 (GS:1808-1866) |
|---|---|---|---|
| `game_frame` | 0x18 bytes at 0x901812A0 | 48 hex digits, guest byte order | only +0x04 (frame counter), +0x14 (persistent counter), and +0x0C (frame delta) if it is a finite float; +0x00/+0x08/+0x10 kept, logged if different |
| `app_counter` | u32 `*(0x8059FFAC)+0x100` | number | written back |
| `rng[3]` | u32 0x805A00BC, 0x805A0424, 0x8059FF58 | 3 numbers | written |
| `serial` | u32 0x8059C668 | number | written, then `MoveTaskIdsOutOf(serial)` |
| `start_pos[4]` | 4 u32 at `*(0x80B8A428)+0x1B4` if the stage exists | array, only if read | written only if ours is a permutation of the host's and differs; else kept and logged (`IsPermutation`, PeerData.cpp:382-385) |

`SyncBlockFromJson` refuses the whole block on any malformed field; a missing `app`/`serial` reads 0,
a missing `start_pos` means "none" (GS:2410-2462). On a Wii, values in the JSON are host-order
numbers stored natively; `game_frame` hex is raw guest bytes, copied as they are (the Wii is
big-endian like the guest). "Finite" is `((v >> 23) & 0xFF) != 0xFF` on the raw word, so no FPU use.

### 3.2 What the task relink does and why

Brawl's `gfTaskScheduler` (`*(0x805A0068)`) keeps every task in three kinds of linked list
(GS:1604-1611):

| Kind | Heads | Count | prev / next in the task |
|---|---|---|---|
| category | sched+0x14 | 17 | +0x04 / +0x08 |
| group | sched+0x58 | 40 | +0x0C / +0x10 |
| priority (render) | sched+0xF8 | 14 | +0x14 / +0x18 |

A task's name pointer is at +0. The scheduler processes lists in link order, and the order "follows
menu history": two machines that reached the same match by different menu paths have tasks
destroyed and recreated in a different order (U:docs/gameplay-rollback-status.md:85-88, 288).
Brawl Online found such a difference while chasing a desync and judged it harmless there, but copies
the host's order at every barrier anyway (same doc, line 87).

`TaskOrderNames` (GS:1640-1651, `ReadTaskLists` GS:1613-1638): for each of the 71 lists in the order
above, the names in link order. A name is `""` when the task's +0 is not a MEM1/MEM2 pointer, `"?"`
when no NUL comes within 48 bytes (`Guest::Ptr32`, `CStr`, GameplayRollback.cpp:53-103); a walk stops at
a non-pointer or 4096 tasks.

`ApplyTaskOrder(want)` (GS:1655-1700): returns -1 if the host sent other than 71 lists. Then list by
list: if our names already equal `want[i]`, skip it; if the sorted name lists differ, **return -1 at
once, leaving the lists before it relinked**; else pick, for each wanted name in turn, our first unused
task of that name (same-name tasks keep their relative order), write the head to the first, and each
task's prev (0 for the first) and next (0 for the last). It returns the number of lists changed. The
joiner logs the result and goes on whatever it is (GS:13046-13050): a failed relink is not an error.

### 3.3 What makes it hard on a Wii joiner

The writes themselves are easy: plain stores to cached main-memory structures that only the main
thread touches, made at the loop top between frames, where no list is being walked. No cache
maintenance is needed (no DMA reads them). The hard parts:

1. **Receiving the host's barrier message.** About 6 KB: 11 pieces of 548 bytes (because our state
   says `sp`, which `bo_write_state` always writes, bo_control.c:261) or 5 of 1200 without it, resent
   every 50 ms during the barrier (GS:3345-3355). The Wii receives through 4 non-blocking `recvfrom`
   slots (ppw_net_wii.c:669-670) and an IOS socket buffer whose size we do not know; a burst can
   overflow it. Pieces of several copies combine (same id, rotating first piece), so a lossy receiver
   still completes it, but how long that takes on IOS is unmeasured. **(I)**
2. **Keeping the names.** `bo_read_control` leaves `tasks` pointing into the reassembly slot, which the
   next message from the host overwrites. The joiner must copy the `tasks` text (up to 16 KB) when the
   message completes, before the next datagram is processed.
3. **Name sets must match.** The relink only reorders; any list whose name multiset differs stops it.
   Against our own build on both sides (the S3 gate) they will match. Against Brawl Online's Dolphin
   (S4) they match only if the Wii reached scMelee with the same set of live tasks: their game comes
   through PPOnline's online menus (`sqNetAnyOkiraku`, U:docs/game-code.md:174), ours in S3 through the
   offline Versus menus. PPOnline's sources read gfTasks but a search found none created
   (`online_match.cpp:941, 1018`, `potato.cpp:20-27`, `training_room.cpp:173`; not exhaustive).
4. **A bad write hangs the console** with no recovery, unlike a log line in Dolphin.

### 3.4 Approach

- Port `ReadTaskLists`/`TaskOrderNames`/`ApplyTaskOrder` to portable C over a guest-read interface
  (the S2 pattern: on the Wii a direct read with `validAddr`, on the PC a memory image), with the same
  name rules (48-byte limit, `""` and `"?"`), the same 4096 cap and the same list order.
- **Plan, then write.** Walk list by list as upstream does, building each list's new order in a scratch
  array (up to 4096 addresses = 16 KB, static), stopping at the first list whose names differ. Only
  after the plan is complete, write the heads and links of the planned lists. The memory afterwards is
  exactly upstream's (including the partial result), but no write happens on a plan that then fails a
  check. Matching uses a linear scan for the first unused same-name task: O(n²) per list, trivial at
  the tens of tasks a list holds.
- Validate every address written (`validAddr`, 4-byte aligned, below 0x93600000) and refuse the whole
  relink if any is not; log it.
- Order as upstream: `WriteSyncBlock` (which moves task ids) first, then the relink (GS:13045-13048).
- Prove it on the PC first: run upstream's `ApplyTaskOrder` (extracted verbatim, as S2's
  `online/match/test/extract_upstream.py` does) and ours on the same images, synthetic and then dumped
  from P+ Dolphin and from the Wii, and compare every byte (section 6).

## 4. Where each part runs on the Wii

Their Dolphin splits the work over two threads with a mutex. On the Wii everything that touches the
session runs **on the game's main thread, inside the loop-top hook**, so there is no locking:

- **One plugin, one loop-top hook.** PPS1 and the network loader both hook 0x800171B4 (s1.cpp:1105,
  loader.cpp:143) and cannot be installed together (online/wii/netprobe.cpp:17-18). S3 merges them:
  the plugin installs PPS1's hooks (loop top, pad thread, the two pacing hooks, stage constructor,
  OSGetTime and the module-load callback; not PPS1's scene start/exit hooks) and loads the main module
  into the Network heap as the loader does now (loader.cpp:63-102). The main module's prolog returns
  a table (loop top, stage constructor, "drives loop" flag, current pad slots) instead of one step
  function. The pacing hooks stay in the plugin (they read the Syringe stub's frame, s1.cpp:1058-1080);
  the pad-thread hook only copies the prepared slots (it runs on the pad thread: no network, no session
  state).
- **Loop top, every pass, not waiting** (menus, loading, countdown): drain `ppw_fast_recv` (control,
  pieces, pings, GekkoNet), apply `HandleControl` rules, send `st` by the upstream rules, ping, check
  silence, then the guest step for the current phase. S1 measured at most 0.4 ms of network code a
  frame.
- **Loop top, waiting** (joiner's wait for the init block, barrier, start barrier): a loop inside the
  hook that polls the network, checks its condition and timeout, then `VIWaitForRetrace` (as PPS1's
  `ioWait` does, proven on hardware). Pieces of a large message can go with synchronous `sendto` here,
  since no frame is running. The final wait for `start_at` and for `go` should poll with `OSGetTick`
  rather than a retrace (a 16.7 ms granularity would start the joiner up to a frame late).
- **Stage constructor** (inside a loading pass): `ApplyMatchStart` if it did not run yet (it may block
  in the same polling loop), else re-seed and pin.
- **What must happen at the loop top before the scene change** (the pass where gfSceneManager+8 is
  scMelee): the joiner's init-block merge (the stage files and variant are read from it when scMelee
  starts), the substage pin (before P+'s stage-file hook picks), the seeds (before the load's first RNG
  draw: the music pick, the stage constructor's start-point shuffle, GS:13199-13204), the serial counter
  and the task id move (before scMelee creates the match's tasks), and the screen byte. All are memory
  writes; on the Wii the only new read is gfSceneManager+8.
- **Network module thread**: only the network start-up it does now (netprobe.cpp:8). If a match load
  holds the main thread for seconds (risk 4), the 50 ms keep-alive `st` can move to it.

## 5. What the Wii must not copy, and what their code assumes

### 5.1 Dolphin-only, not done on the Wii

| Upstream | Why not |
|---|---|
| Region set, snapshots, `InitialSave` and its deferral, rollback, `LoadForRollback` (GS:12660-12689, 6052-6265) | no rollback on the Wii (MATCH_PLAN "Why the Wii can't roll back") |
| `ShowWait`'s redraw and on-screen text (GS:11540-11584), `StandStill` | the Wii shows its last frame; nothing to redraw |
| Unthrottled load waits, throttle resets, deterministic GPU thread, frame-end present, paced sleep (GS:13528-13535, 8944-8963) | emulator timing controls |
| `BeginReplay` (GS:11802) | no replays |
| Resimulated-sound bookkeeping (GS:13281-13880) | no resimulation |
| `PPR_GPRB_TEST_*` hooks, `WriteTestCodeMenuValues`, `RunForceFinal` | test diagnostics |
| Input suggestions 'S', IPv6 path notes 'K', DSCP marking (GS:2098-2135, 4148-4201, 3216-3227) | not advertised (`sg` left out; no IPv6) |
| PPOnlineLoader's memory pool at 0x93620000 | IOS's memory on a Wii (MATCH_PLAN S4) |
| `HostWait`'s 100 µs precision timer | the Wii polls with retraces and ticks |
| Desync recovery, 3-4 player gone flags, 2v2, rooms | out of scope |

### 5.2 Assumptions that may not hold on a Wii

1. **Waiting freezes the whole game.** In Dolphin a loop-top wait stops every guest thread (GS:8060). On
   a Wii only the main thread waits: the file IO thread, the sound loader, nw4r's stream task, the pad
   thread and alarms run on. A load in flight at the barrier finishes during the Wii's wait but later,
   in the countdown, on Dolphin. If any countdown logic depends on when a load finishes (a fighter waits
   for its sound group before entering, sora_melee 0x8084E728, GS:13470-13476), the two diverge before
   frame 120, where nothing checks. **(I)** S0 matched a Wii and Dolphin from frame 1 with no barrier
   wait, which says nothing about this case. Measure `loadsPending()` at the barrier and each countdown
   frame on both machines (section 6).
2. **The 50 ms state tick never stops.** Their net thread sends while the CPU thread loads. Ours sends
   from the loop top, so a long loading pass is silence; at 7.2 s Dolphin drops the Wii
   (GS:4577-4600). **(I)** S1 showed a datagram every pass in menus and matches but did not report the
   longest pass during a load.
3. **All of MEM2 is readable.** `Guest::Ptr32` accepts up to 0x94000000 (GameplayRollback.cpp:53-60);
   the Wii stops at 0x93600000 (`validAddr`, s1.cpp:232-236). Results differ only for a garbage pointer.
4. **Blocking sends are cheap and receives keep up.** See 3.3.1; the Wii as host also has only 4 async
   send slots for an 11-piece message.
5. **RTT from pings.** The Wii answers 'P' only at its loop tops, so Dolphin's RTT includes up to a frame
   of polling delay; `countdown_at`, `start_at` and `cd_ahead` grow by up to 8 ms. Harmless. **(I)**
6. **The screen byte is pinned and the camera follows** (GS:1176-1205; online_match.cpp:628-635). A 4:3
   Wii desyncs on every screen KO. Hence the 16:9 requirement in section 2.
7. **The match is built from SESSION by PPOnline.** In S3 the setup is picked by hand on the offline
   menus, so it matches a peer's only if the tester picks the same characters, costumes, stage, rules,
   Code Menu values and controller layout (all in the setup key, bo_setup_hash.h). A mismatch fails
   the barrier cleanly ("match setup differs"), and both sides send their key, so the log names the
   differing field.

## 6. The S3 gate test

The gate in MATCH_PLAN: "the Wii and a PC replaying recorded messages agree on the setup hash and task
order". A recording from Brawl Online's own Dolphin does not fit S3: its match is built by PPOnline
from online rules, so its setup key cannot equal a hand-picked offline match on a Wii without
PPOnline (that is S4). The plan below records from **P+ Dolphin running our own S3 module**, and ties
the result to Brawl Online's code by running **their functions, extracted verbatim, on the Wii's own
memory dumps**.

### 6.1 What gets built

- **The Wii module's record** (`/Project+/pps3_mNN.bin` plus a text log, written after the match as
  PPS1 does): every control message sent and received on a change (text and time); at the match
  start: seeds, init block before/after, STEX pick, moved task ids; at the stage constructor: the RNGs
  before/after; at the barrier: setup key and hash, `hold`, `match_ports`; a **task dump** (scheduler
  heads at +0x14..+0x130, and per task its address, the six link words +0x04..+0x18, the id +0x28, the
  name pointer and name) before and after the relink; the sync block read (host) or received and the
  guest values before/after `WriteSyncBlock` (joiner); per countdown frame `loadsPending()` and the
  slots' hash; barrier and start-barrier timings and the longest loop-top gap; then, in test mode,
  PPS1's frame checksums from frame 120 with PPS1's generated input on every human port. About
  30-60 KB, in a block taken at frame 1 as PPS1 takes its block (s1.cpp:794-807).
- **`s3peer`** (PC, C, `online/match` + `ppw_net_pc.c`): a scripted peer that replays a recorded
  session reactively, gated on the other side's fields. As host: menu `st` with `seed` and `init`; on
  the Wii's `at_s`, the recorded barrier `st` with `sync`/`tasks`/`holds` (patching `holds[1]` with the
  Wii's `hold`); on the Wii's `applied`, the post-barrier `st`; GekkoNet handshake (`bo_gekko_link`);
  `go` after the Wii's `at_start`. As joiner: the recorded joiner `st`s; `applied` once the Wii's
  `holds` arrive; `at_start` about 119 frames after its own proceed. It answers pings, logs everything,
  and tells the tester when the Wii is connected and has the seed (the cue to start the match).
- **`s3check`** (PC): Python plus a C++ checker built like S2's `test_upstream.cpp` from
  `extract_upstream.py` additions (`ReadTaskLists`, `TaskOrderNames`, `ApplyTaskOrder`,
  `MoveTaskIdsOutOf`, `ReadSyncBlock`, `WriteSyncBlock`, `MatchSeeds`, `SyncBlockFromJson`,
  `TaskListsFromJson`, `SampleHold`, `CountdownSlots`, `MergeInitBlock`, `IsPermutation`). It builds a
  sparse memory image from a "before" dump, runs their function, and compares the result with the
  Wii's "after" dump.

### 6.2 Making the recordings (P+ Dolphin, before the Wii)

Two P+ Dolphin 3.2.1b instances on the PC, each with the S3 module, Direct over localhost, one host and
one joiner, reaching the same match (S1_TEST.md's match) by **different menu histories** (one backs out
to the main menu and picks in another order, as Brawl Online did, gameplay-rollback-status.md:280) so
the relink has real work. Each module's log is the recording of its side.

### 6.3 The Wii run (one boot)

Config: Direct to the PC, `"roles": ["joiner", "host"]`. On the PC: `s3peer` replays the Dolphin host's
recording, then the Dolphin joiner's. The tester plays S1_TEST.md's match twice, starting each after
`s3peer` says the Wii is connected. Session 1: Wii joiner. Session 2: Wii host. Then the SD card comes
to the PC.

### 6.4 What is compared (`s3check`)

| Check | Pass |
|---|---|
| Setup hash | the Wii's equals the recording's, both sessions; else the key diff by field |
| Seeds | the Wii's equal upstream `MatchSeeds(seed, match)` |
| Joiner relink | the Wii's task order after the relink equals the recorded host's on every list; upstream `ApplyTaskOrder` on the Wii's "before" dump gives the Wii's "after" dump, byte for byte |
| Joiner sync block | upstream `WriteSyncBlock` (and its `MoveTaskIdsOutOf`) on the "before" dump gives the "after" values |
| Host messages | the Wii's barrier `st` parses with upstream `PeerData::ParseControl`, `SyncBlockFromJson`, `TaskListsFromJson`; its sync block equals its own dump at frame 1 |
| Host task set | each of the Wii's 71 lists is a permutation of the recorded host's (so a Dolphin joiner's `ApplyTaskOrder` would succeed) |
| Start | both sessions pass the start barrier; times logged |
| **Frames 120+ (stretch)** | session 1: the Wii's checksums from frame 120 equal the Dolphin joiner's recorded ones for the whole run (same seed, same host sync block and task order, same generated input) |
| Loads | `loadsPending()` at the barrier and through the countdown, on both machines: if any is non-zero, assumption 5.2.1 is live |

The stretch row is the strongest evidence the start is right: whatever the sync block and relink do
not cover shows up as the first differing frame, which PPS1's tools already locate.

## 7. Build order and risks

### 7.1 Steps, each checkable

1. **PC: start functions.** Portable C (`online/match/bo_start.c`): `MatchSeeds`, init-block merge,
   `ReadSyncBlock`/`WriteSyncBlock`, sync JSON, `TaskOrderNames`, plan-then-write `ApplyTaskOrder`,
   `MoveTaskIdsOutOf`, `SampleHold`, `CountdownSlots`, all over a guest interface. **Check:** PC tests
   against the extracted upstream functions on synthetic images, including partial relinks, garbage
   pointers and 4096-long lists.
2. **PC: session machine.** `bo_session.c`: phases, `HandleControl` rules, send rules, timeouts, the
   resets of `EndRunning`; a poll API driven by the loop top. **Check:** a host and a joiner instance over
   a pretend network with fake guests reach Running; one against real GekkoNet (as `test_session.cpp`)
   passes the start barrier; every timeout and mismatch path ends in the right error and `leave`.

   *Status of steps 1-2 (2026-12-20): built and PC-checked; not yet run on a Wii.* `bo_start.c` and
   `bo_session.c` are in `online/match`, with tests `test_start.cpp`, `test_bo_session.cpp` and
   `upstream_peer.h` (our session against a peer made of upstream's own session code plus real GekkoNet,
   both roles). `build_tests.cmd` runs all of them: 1,139,584 checks, 0 failed. Both files compile clean
   with the Wii flags plus `-Wextra -pedantic`, and the match code needs only memcmp, memcpy, memset,
   strcmp and strlen, which `libc.c` provides. Our state leaves out `"sp"`, so peers send us
   1200-byte pieces (step 4's result), and the reassembler keys pieces by message id, so pieces of two
   messages can interleave. Live countdown input (`cdl`) is left out as planned.
3. **Merge PPS1 into the module** (one plugin, table interface), no session yet. **Check:** P+ Dolphin
   repeats S0's 1-minute match identically to the runs in `D:\pplus-sd-20261219\pps1_runs\`.
4. **Wii link capacity, in the menus.** `s3peer` sends a 6 KB control message at 20 Hz as 548- and
   1200-byte pieces; the Wii reports time to the first whole message, in the per-frame mode and in a
   waiting loop; and the Wii sends the same. Also log the longest loop-top gap through a match load.
   **Check:** on the Wii; decides `sp` and whether the keep-alive needs a thread.
5. **Two P+ Dolphins** with the module, as in 6.2, to frame 120 and on in test mode for a minute.
   **Check:** both pass, checksums from 120 equal; the recordings exist; `s3check` passes on the
   Dolphin dumps.
6. **`s3peer` against one P+ Dolphin**, both roles. **Check:** same results as step 5 (the replay tool
   is right before a Wii depends on it).
7. **The gate on the Wii** (6.3-6.4). **Check:** `s3check`.
8. **(Stretch, live)** P+ Dolphin with the module against the Wii, both roles, a minute in test mode.
   **Check:** checksums equal frame for frame.

### 7.2 Risks, most serious first

| # | Risk | Likelihood | Cost | Mitigation |
|---|---|---|---|---|
| 1 | The Wii joiner cannot receive the host's 5-11-piece barrier message in time (IOS buffer, 4 recv slots), or the Wii host cannot send it (4 send slots) | medium **(I)** | barrier times out; joiner path blocked | step 4 measures it first; poll tightly while waiting; synchronous sends while waiting; more recv slots; drop `sp` (5 pieces instead of 11) |
| 2 | Task name sets differ from Brawl Online's Dolphin (menu path, PPOnline, plugins) | unknown for S4, none in the S3 gate | partial relink; a desync at frame 120+ | log both sets in S4's first test; making the Wii host avoids the relink (MATCH_PLAN "Worth raising") |
| 3 | Loads progress during Wii-only waits (5.2.1) | low-medium **(I)** | divergence before 120, seen as a desync later | measured in steps 5 and 7; if real, a load wait at the barrier's end on both sides would need Brawl Online's agreement |
| 4 | A long loading pass silences the Wii for 7.2 s | low **(I)** | Dolphin drops the Wii | step 4 measures the gap; keep-alive from the network thread |
| 5 | A wrong relink write hangs the console | low after PC and Dolphin checks | a lost test, no data loss | plan-then-write, address checks, steps 1, 5, 6 before the Wii |
| 6 | Setup hash differs for a hand-picked setup (Code Menu, layouts, a random substage picked at the stage-file load, s1.cpp:38-40) | medium per attempt | a failed run, cleanly reported | the key diff names the field; S1_TEST.md's fixed match |
| 7 | 4:3 screen | depends on the Wii | screen-KO desyncs | pin to 0xC0 at each match start, as upstream does (2026-12-20: under P+ 3.2.1 a 16:9 Wii and Dolphin both read 0x40, so a refusal never passed) |
| 8 | Network heap room for the module's larger bss | low (PPS1 took 270 KB at frame 1) | allocation failure | static buffers sized in step 3; allocate dumps at frame 1 |
| 9 | `seed_seq` port wrong | low | wrong seeds; caught by `s3check` | PC test against `std::seed_seq` |
| 10 | `bo_*` code misbehaves on PowerPC (never run on a Wii) | low (plain C99, no host-order assumptions) | step 4 or 7 failure | step 4 exercises framing and reassembly first |

## 8. Not pinned down

- Whether `gfTaskScheduler` keeps anything per list besides the head (a tail or count) that a relink
  should update. Upstream writes only heads and prev/next links (GS:1690-1695) and runs that in
  production; I did not read the scheduler's layout.
- Whether PPOnline or Brawl Online's online menus leave tasks alive into scMelee that the offline path
  does not (3.3.3); the search was not exhaustive.
- What reads `gfApplication+0x100` and g_GameFrame +0x00/+0x08/+0x10; upstream copies the first and
  keeps the others without saying what they are (GS:1812-1832).
- Whether Dolphin's emulated SD and disc timing makes countdown load completion the same frame on two
  Dolphins, and so how a Wii compares (5.2.1).
- The IOS socket receive buffer size (3.3.1).
- How a 1v1 behaves if the joiner never got the seed before the match: upstream then skips the match
  start (GS:12835) and relies on the sync block alone; not tested here.
