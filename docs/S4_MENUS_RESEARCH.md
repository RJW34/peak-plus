# S4 menus half: research for the Wii's matchmaking, CSS and match setup

Research only (2026-12-20). No code was changed. It answers what the menus half of S4 needs before
the Wii can play a real Brawl Online (BO) player on their modded Dolphin with PPOnline. It covers
PPOnline's PPOM mailbox, the lobby exchange before the barrier, the game-memory effects that decide
the simulation and the setup hash, memory on a real Wii, and two options with a recommendation.

Marks: **V** = read in code, logs or files; **I** = inferred. Paths:

| Short | Path |
|---|---|
| U: | `upstream/brawlonline.net/` |
| PPO: | `U:game-code/PPOnline/` |
| ppom.h | `PPO:include/ppom.h` |
| OMA / OME | `PPO:source/online_match.cpp` / `PPO:source/online_menu.cpp` |
| GB | `U:core/src/Online/GameBridge.cpp` |
| GS | `U:core/src/Rollback/GameplaySession.cpp` |
| GC | `U:docs/game-code.md` |

## 0. Findings that change the plan

1. **The Wii has never played BO's real Dolphin.** Every Wii round (S3, S4) paired it with a P+
   Dolphin that ran *our* module, and both sides were set up by hand on the offline Versus menus
   (docs/S3_WII_TEST.md:4-7, docs/S4_WII_TEST.md:7-9, docs/S4_DESIGN.md:101-106) **V**. A BO
   Dolphin builds its match through PPOnline's `setupMatch` (OMA:486-741) **V**. So the setup the
   Wii must reproduce is PPOnline's, not the one we picked by hand.
2. **Without a lobby, a BO Dolphin never starts a match.** Its CSS leaves only when SESSION is
   `SS_MATCH_READY` for the locked game (OME:3013-3019) **V**, and SESSION reads 2 only when
   `setup_ready && connected` (GB:2928) **V**. `setup_ready` means the session holds a setup for
   `NextGame` (GS GetLobby 10430-10510) **V**. The host makes that setup only once every player is
   `LockedFor(game)`: ready, same game, a real character (GS:2805-2808, 3023-3049) **V**. Our
   session always sends the empty lock-in and never reads the peer's `lock` or `match_setup`
   (online/match/bo_session.c send_state 187-270, handle_control 334-436) **V**. Neither role can
   start a match against BO today.
3. **Memory rules out PPOnline on the Wii, and may already hurt us.** PPOnlineMain needs about
   297 KB resident (section 4) **V**. Its loader puts it in IOS's MEM2 on Dolphin only; on a Wii
   it would have to go into the Network heap (PPO loader `PPOnlineLoader/source/loader.cpp:291-301`)
   **V**. The Network heap's largest free block on the Wii is 544,256 bytes at the CSS (our module
   loaded) and 276,224 bytes after a match load
   (`D:\pplus-sd-20261219\pps1_runs\s4_wii_joiner_round2_human\wii\pps3_log.txt`) **V**. Brawl
   copies every compressed costume file into one Network heap block before it decompresses it
   (GC:100) **V**. 238 of the 854 costume files on the Wii card are larger than 544,256 bytes
   (listing of `D:\pplus-sd-20261219\stage\Project+ v3.2.1 (Wii)\Project+\pf\fighter`), Fox
   costume 06 among them at 615,495 **V**. If GC:100 applies to the Wii build, those costumes
   would freeze the Wii's load screen **today, with our module alone** **I**. This is untested on
   hardware.
4. **Code Menu file and codeset may differ between the Wii and BO.** BO's Dolphin boots P+'s
   netplay files, the Code Menu from `pf/menu3/dnet.cmnu` (OME:1149, and OME:1254-1255: "ON in the
   netplay menu dnet.cmnu, OFF in data.cmnu") **V**. BO's build key includes the folder's
   codesets NETPLAY.GCT, NETBOOST.GCT, RSBE01.GCT and BOOST.GCT (`U:core/include/BrawlOnline/Online/GameBuild.h:4-9, 27-28`)
   **V**. The Wii's P+ 3.2.1 card has only `RSBE01.GCT`, `BOOST.GCT` and `data.cmnu` (file search
   of `D:\pplus-sd-20261219`) **V**. PPOnline writes each Code Menu line's default *from the loaded
   file* (OME:1229-1242) **V**, and the setup key hashes every line's live value (bo_setup_hash.h:24-26) **V**.
   If any default in data.cmnu differs from dnet.cmnu, the barrier fails with "match setup
   differs". If the gameplay codes in NETPLAY.GCT differ from RSBE01.GCT, the match desyncs **I**.
   Neither file was found on this PC to diff.

## 1. The PPOM contract

### 1.1 Block, version, discovery

| Item | Value | Source |
|---|---|---|
| Home | PPOnline's own .data, module REL id 20560 | ppom.h:34, `U:core/include/BrawlOnline/Online/GameBridge.h` PPOM_MODULE_ID **V** |
| Magic / version | "PPOM" 0x50504F4D, VERSION 15, Dolphin accepts down to 12 | ppom.h:34, 64, 73 **V** |
| Header 0x24 | magic, version, size, then offset+size of mailbox, session, local, debug, build, layout; compat headers v14..v12 after it | ppom.h:1027-1044 **V** |
| Discovery | Dolphin walks OSModuleInfo from 0x800030C8 to the module with id 20560 and checks the magic, retried every 30 frames, then checks it each frame | GB Locate 767-840 **V** |
| Servicing | at frame end (BrawlbackGekkoNetFrameEnd), one response per frame; SESSION is written only outside matches | GB Service 1420-1791, OnFrameEnd 3258-3360, SyncSession 2911-2918 **V** |

### 1.2 Mailbox (ppom.h:397-420)

`reqWrite, reqRead, respCount, respSeen`, four request slots of 0x80 bytes (`seq, cmd, pad, payload
0x78`) and one response of 0x200 bytes (`seq, cmd, status, payload 0x1F8`) **V**. Protocol rules
(GC PPOM section, rules 1-7) **V**: one response per frame; FIND_OPPONENT is answered with a
MatchState; GET_MATCH_STATE is polled one at a time; mmState 0 idle, 4 found; CLEANUP has no
answer; an unsupported command gets status 0xFF.

| Command | Code | Feature | Minimal Unranked + Direct |
|---|---|---|---|
| GET_MATCH_STATE | 0xB3 | search status: MatchState `{mmState, role, sessionPhase, percent, peerName[16], peerCode[9], errorText[120]}` (ppom.h:165) | needed |
| FIND_OPPONENT | 0xB4 | start a search: `{mode, lockedChar, costume, team, code u16[9]}` (ppom.h:156); Dolphin keeps the character as `sel` and calls Client::FindMatch (GB:941-1014) | needed |
| OPEN_LOGIN | 0xB6 | launcher login | stub 0xFF |
| UPDATE | 0xB8 | launcher update | stub 0xFF |
| GET_ONLINE_STATUS | 0xB9 | OnlineStatus `{state, name, code, lastTag}` (ppom.h:272), the ONLINE page | needed (name, code) |
| CLEANUP_CONNECTION | 0xBA | leave the session (B held) | needed, no answer |
| FETCH_CODE_SUGGESTION | 0xBE | Direct code keypad suggestions | stub 0xFF |
| GET_RANK | 0xE3 | Ranked | stub |
| GP_COMPLETE_STEP / GP_FETCH_STEP | 0xC0 / 0xC1 | Ranked steps | stub |
| ROOM, RULESETS | 0xD0 / 0xD1 | rooms | stub |
| SPECIAL_ASSETS, MENU_ARCHIVE | 0xD2 / 0xD3 | Dolphin copies host files (Online/SpecialAssets, the rules archive) into game memory (PPO:source/special_box.cpp:6, 183-184; OME:3382-3386) | stub; Dolphin-only |
| SEARCH_GAMES | 0xD4 | the games of a search | stub |

(ppom.h:77-92 **V**; "minimal" column **I** from the call sites read.)

### 1.3 LOCAL (ppom.h:555, 0x1A4 bytes): game and Dolphin both write it

| Field (offset) | Writer | Feature |
|---|---|---|
| seq +0, state +4 (LS_NONE/CONNECTING/CONNECTED/IN_MATCH, ppom.h:545) | Dolphin | session phase on the CSS |
| localPort +5, remoteReady +6, disconnected +7, peerName[16] | Dolphin | CSS status, the SSS opening for Direct pickers (OME:3046-3048), DISCONNECTED screen |
| lockIn 0x0C (ppom.h:508: seq, ready, cssChar, charKind, costume, stagePick u16, asl, game), lockTeam, lockPad, own PortValues 0x3C (ppom.h:421), ownExtra +0x80, ownMore +0xF8, lockAslHigh +0x1A0 | game | the lock-in; Dolphin turns it into `Gprb::Session::SetLocalLock` (GB:2655-2669) |
| screen | game | the CSS/SSS screen (Dolphin pins the screen byte) |
| directJoin, directPrefix[4], directNumber, roomJoin, room, roomCreate | game / Dolphin | Direct invites, rooms |
| hudDisconnected, desynced, quitLeft | Dolphin | end screens (OMA tickMatch 1260-1330) |
| ownCursor +0xC8, cursors[4] +0xD0 | both | SSS cursors (`sc`) |
| potato +0xF0, readySeconds, readyPorts, codes, aspect f32 +0xF4, cssPicks[8] +0x180 | Dolphin | cosmetic and settings (aspect is the local projection only) |

### 1.4 SESSION (ppom.h:858, 0x640 bytes): Dolphin writes it, only outside a match (GB:2911-2918)

| Field | Feature | Minimal |
|---|---|---|
| seq, state (SS_NONE/LOBBY/MATCH_READY, ppom.h:682) | the CSS leaves on MATCH_READY for game `game` | needed |
| mode (ppom.h:130), game, lastWinner, stageKind u16, asl, numPlayers (highest present port + 1, GB:2937-2945) | match identity | needed |
| players[4] x 0x80 at +0x0C (ppom.h:650): present, charKind, costume, team, name, code, picksStage, out, room fields, restore fields, pv (PortValues) | the match build (OMA:544-567) | present, charKind, costume, pv, picksStage needed; names cosmetic; room/restore stub 0 |
| gone[4] +0x20C, teams, setupError, outCount, quitPorts 0x21B, quitStays, quitBy 0x21D, quitRunback, restore 0x21F | 3-4 players, quits, desync restore | quitBy/quitRunback for a 1v1 pause quit; rest 0 |
| Rules 0x220 (ppom.h:688): valid, style, stocks, timeMinutes, damageRatio, teamAttack, pause, itemFrequency, itemSwitch[8], hazards, autoLCancel, inputAssist, stockControl, restoreFrames, hazardStages[8] | applyRules (OME:1740-1807) | needed (from the ticket's rules) |
| RoomPlay 0x240 (anyonePicks +0x36), RoomStages 0x280 | Direct's "anyone picks", rooms | anyonePicks needed for Direct |
| Special 0x2C0 (rows, staminaType, aslHigh +0x25, scoreDisplay, hideDamage, mkClause), extra[4] 0x300, more[4] 0x420 | Special Versus, alternates | 0 |

### 1.5 Debug, Build, Layout

Debug (ppom.h:926) holds test flags and scratch words. Build 0x6C (ppom.h:976: charKinds, slots,
stageKinds, profile, bannedKinds) and Layout 0x144 (ppom.h:1009) are the mod's tables and the UI
layout, written by Dolphin from games.json (U:server/config/games.json) **V**. For P+ these hold the
defaults **I**.

## 2. The lobby exchange before the barrier

### 2.1 Who decides what

| Decision | Who | Source |
|---|---|---|
| Host | mm ticket index 0 (`is_host: i == 0`) | U:server/crates/mm/src/engine.rs:3690-3714 **V** |
| Match options | get-ticket-resp: `stages`, `starters` (Ranked), `items`, `rules`, `alternateStages` (Direct, Teams), `anyonePicks` (Direct), `pickFromStages`, `splits` | engine.rs:3690-3714; U:core/src/Online/Matchmaking.cpp:1380-1475 **V** |
| Rules for P+ | server/config/rulesets.json: Direct and Unranked both stock, 4 stocks, 8 minutes, items 0, hazards off except stage 31 (`hazardStages [31]`); pause `normal` in Direct, `hold` in Unranked; stage list [1, 2, 4, 5, 6, 9, 12, 13, 28, 31, 33, 35, 45, 46] | U:server/config/rulesets.json:1-12 **V** |
| Each game's setup | the host alone, in MaybeDecideSetup, once every player is LockedFor(NextGame) and every peer has been heard | GS:3023-3049 **V** |
| Stage, Direct | everyone picks every game (StagePickers = all ports where `anyone_picks`). A lock-in with STAGE_PENDING, or NO_STAGE under anyone picks, is waited for. The first pick the host sees is played; of picks that arrive together, the lowest port's. | GS:3006-3014, 3086-3110 **V** |
| Stage, Unranked | random draw by the host (DrawRandomStage: mt19937(session_seed ^ game * 0x9E3779B9) over the pool, never the last game's stage while another remains). Later games: the last game's loser picks (`s.last_pickers`) | GS:2838-2856, 3006-3008, 3086-3091 **V** |
| Joiner | adopts the host's `match_setup` when its game == NextGame | GS HandleControl 3860-4136 **V** |
| Game numbering | NextGame = match_index + 1; match_index increments when a match ends, on both sides | GS:2793, 5818 **V**; ours: online/match/bo_session.c:202, 603 **V** |

PPOnline's CSS side (OME tickConnected 2998-3060) **V**:
- START locks in with `picksStage() ? STAGE_PENDING : 0xFFFF` for `game`.
- Direct game 1: the search's lock-in is re-sent with STAGE_PENDING.
- Once `remoteReady` is set (every peer LockedFor NextGame), a picker's CSS leaves for P+'s stage
  select (OMA onSelStage 821-838). Its pick returns as `lockInPick(game, pick, asl)`.
- The CSS leaves for the match only on SESSION MATCH_READY for that game. Then state 3 runs
  `setupMatch` (OMA:851-852).

Timeouts (U:core/include/BrawlOnline/Online/Timeouts.h:14-45) **V**: P2P connect 8 s, a peer
never heard 20 s, a silent peer is dropped after (delay + 429) frames, 7.19 s at delay 2. No
timeout was found on lock-in or stage pick: a player can sit on the CSS for as long as they like **I**.

### 2.2 What the 'C' state message carries before the barrier

From GS SendState 3230-3300 and HandleControl 3860-4136 **V**; ours from online/match/bo_control.c
bo_write_state 197-295 and bo_session.c 187-270, 334-436 **V**.

| Key | BO Dolphin sends | Ours sends | Ours reads |
|---|---|---|---|
| `lock` {ready, css, kind, costume, stage, asl, aslh, game, team, pv, px} (LockJson 2480-2501) | its live lock-in | always the default: not ready, css = kind = 0xFF, stage NO_STAGE (bo_session.c send_state) | **no** |
| `match_setup` {game, stage, asl, aslh, players [[kind, costume, pvhex], ...], teams, px, rs} (SetupJson 2597-2672) | host, once decided | only if `setup->game != 0`, which never happens (bo_control.c:136-178 writes it without px/rs) | **no** (the reader exists: bo_control.c read_setup 594, refuses `rs`) |
| `winner` | last game's winner | 0xFF | no |
| `sel` {character, costume, team} | the mm search's choices (SetSelections 10276) | `{}` | no (Dolphin stores it unused) |
| `x` (GameSetup extra), `sc` (SSS cursor), `dsr`, `slow` | yes | no | no |
| `match`, `seed`, `ports`, `host`, `name`, `v`, `t` | yes | yes | yes |
| `cdl` | live countdown input | 0, so BO's host turns it off (S3_DESIGN.md:226) | n/a |

### 2.3 What must match for the setup hash

The key (bo_setup_hash.h:9-34, ported from GS SetupKey 1404 onward) **V**:

1. The init block mm+0x08..+0x28: stage kind, rules, time limit (GS:1404). The joiner already
   takes the host's init block in the sync block (S3).
2. Per port: character, state, stocks, costume (+0x0B team only in team battles).
3. g_PadConfig 0x805B7480 per pad (12 bytes, or a hash of the Wii Remote layout when the player
   plays pad 4-7), then the player-to-pad bytes +0xB5..+0xB8.
4. The set rule `*(gg+0x1C)`, 16 bytes with +0xC zeroed.
5. Hazards (mm+0x29 & 0x20).
6. mm+0x30..+0x40: the item switch and the stage's item lists.
7. Every Code Menu value line's live value. Exceptions: the "Character Select" lines are left out,
   "Volume Ratio" is a constant, and "Autoskip Results Screen" uses its default.
8. Restore (desync recovery only) and Special rows (0 here).

### 2.4 What our side does not yet send or handle

| Missing | Needed for | Upstream |
|---|---|---|
| A real local lock-in: ready, kind, costume, pv (0x3C hex), game = NextGame, team, stage (pick, or STAGE_PENDING), asl | both roles | GS LockJson 2480-2501; PPO lockIn OME:789-847 |
| Validity the peer applies: ValidCharKind, ValidCostume, ValidStageKind, else refused | both | GS:2569-2588 |
| Reading the peer's `lock` | Wii host | GS HandleControl lobby part |
| Host decision (MaybeDecideSetup for a 1v1: locks, anyone picks, random draw, asl) and sending `match_setup` | Wii host | GS:2838-2856, 3006-3200 |
| Reading and adopting the host's `match_setup` (game == NextGame) | Wii joiner | GS SetupFromJson 2713-2788 |
| Applying the setup to game memory before the Versus setup runs (section 3) | both | OMA setupMatch 486-741 |
| `winner` after each game | Dolphin's loser-pick in Unranked game 2+ | GS:5704-5710 |
| Holding the Wii at the CSS/SSS exit until the setup exists | both | (ours: the BO_WAIT hold already used for the joiner's waits, online/wii/session.cpp:11-16) |
| The pause-screen quit as a session end (quitBy/quitRunback, held pause until the session ends) | Direct's pause quit | OMA pponline_pauseResult 1469-1540; GS:5664-5700 |

## 3. Game-memory effects PPOnline applies

"Sim" means it changes what the match computes; "key" means it is in the setup key (a mismatch
stops the barrier rather than desyncing later).

| Effect | Where | Sim / cosmetic | Key | Minimal flow |
|---|---|---|---|---|
| Player records from SESSION: template record (0x3E, 0x03, ..., +0x18 0x78, +0x1F 0x08, +0x25 0x96), character, human, costume, pad (i, or i+4 for PV_WII), team; empty ports 0x28/state 3 | OMA:544-567 | sim | yes | **replicate** |
| Set rule: P+'s 16 bytes {00 00 01 00 04 00 0A 00 08 01 01 00 00 00 00 00} then the ticket's rules (style, stocks, damage, time, team attack, pause, auto L-cancel / input assist, stock control) | OME applyRules 1740-1780 | sim | yes | **replicate** |
| Item frequency 0 and item switch {00 06 00 00 00 00 00 00} in the menu record (gg+0x24 +0x810) | OME:1123-1147, 1781-1782, 1794-1795 | sim | yes (mm+0x30) | **replicate** |
| Hazards: stage-select byte gg+0x14 +0x25 = `hazardsOn(rules, stage) ? 0 : 1` (stage 31 flips) | OME:1136-1144, 1784; ppom.h:714-721 | sim | yes (mm+0x29) | **replicate** |
| Every Code Menu line to the file's default, then Activation = 2, Autosave Replays = 0, Autoskip Results = 0 | OME codeMenuLines 1229-1242, codeMenuOff 1586-1591 | sim (gameplay modifiers) | yes | **replicate**, with restore after the match |
| Runback / results skip off: 0x804E0008 = 1, 0x804E000C = 1 | OME runbackOff 1603-1607 | flow: a held L+R+Y otherwise restarts the match on one machine | no | **replicate** |
| Pad layouts: each port's layout from its pv (tag) or the default 0x80406938, sanitised, applied through the 0x80110550 ipPadConfig call | OMA keepPortValues 162-180, pponline_setPadConfig 1902-1916, hook 1920-1934 | sim (controls) | yes | **replicate** |
| Camera framed for 16:9: setter 0x8001A108 on 0x80019FA4(), 0 | OMA:628-635 | **sim**: screen KOs desynced with a 4:3 camera (MATT#695 in the comment) | no (we pin only the screen byte) | **replicate**; the Wii's Options > Screen otherwise leaks in |
| Alt costume words (Build::setAltCostumes) for all four slots | OMA:570-574 | cosmetic (model) **I**; file size matters for memory | no | replicate (zeros unless alt) |
| Tag costumes (records 0x804E0774 / 0x804E025C) | OMA:575-601 | cosmetic **I** | no | set "no tag" |
| Team battle kind sel+0x33 | OMA:610 | sim in teams | no | write 0 |
| Alternate stage buttons (Build::setStageAlternate(asl)) | OMA:619 | sim (which layout loads) | yes (via the init block, **I**) | **replicate** |
| Unlock bits gg+0x24 +0x26C \|= 0x3F around the setup | OMA:184-198, 650 | sim on vBrawl only; P+ makes the check always true | yes (item lists) | not needed on P+ |
| Names (hkMatchPlayers), slot colours, colour-clash shades +0x0A | OMA putNames 451-482, 669; SHADES 717-725 | cosmetic | no | optional |
| Unranked: no pause (P+ pause word 0x80584084 = 0, hold timers = 50 every frame) and the client pause that takes START out of every pad | OMA noPause 1208-1224, clientPause 1627 onward | **sim**: START would pause one machine only | no | **replicate for Unranked** |
| Ranked: hold timers zeroed every frame | OMA:1211-1212 | sim | no | not needed |
| HOME Menu banned in a match; no snapshot on Z | OMA banHomeMenu 1245-1250, noSnapshot 1574-1580 | stability; a snapshot changes the pause flow **I** | no | replicate (small) |
| Stage clock: OSGetTime fixed for stage modules | PPO:source/stage_clock.cpp:1-52 | sim (clock-reading stages) | no | **done** in PPS1 (s1/source/s1.cpp:144, 1161-1190) |
| Sound groups: restores P+'s patched .sawnd tables | PPO:source/sound_groups.cpp:1-12 | sim/hang (Smashville after its alts) | no | replicate if alternate stages are allowed |
| Costume swapper, BGM start delay, Final Smash guard | costume_swapper.cpp:1-12, bgm_start_delay.cpp:1-12, final_smash.cpp:1-12 | mod-specific (Cobalt, P+Ex, Combo Mode) | no | not needed for P+ |
| Waiting room (training match on stage 0x37) | PPO:source/training_room.cpp | none (excluded from the match start) | no | not needed |
| Potato, red flash, screen shake, local aspect, match HUD | headers of each file | cosmetic, local only | no | not needed |
| RNG seeds on the CSS outside sessions | GB FreshSeedsOutsideSessions 3117-3155 | outside sessions only | no | not needed (the session seeds each match, bo_match_seeds) |

## 4. Memory

### 4.1 PPOnlineMain sizes

From the REL header of `PPO:PPOnlineMain.rel` (parsed here) and `PPO:PPOnlineMain.map` lines 4,
903, 906, 911, 957, 1036 **V**:

| Section | Bytes |
|---|---|
| .text | 254,208 (0x3E100) |
| .ctors + .dtors | 24 |
| .rodata | 17,220 (0x4344) |
| .data (PPOM lives here) | 8,844 (0x228C) |
| .bss | 16,532 (0x4094) |
| Sections total | 296,828 |
| REL file / fixSize | 347,960 / 280,744 |
| Resident (`gfModule::create` asks fixSize + .bss + 0xCC, GC:100) | **about 297,480** |

PPOnline.rel (loader with the plugin appended) is 352,776 bytes. The loader reads it whole into
the MenuInstance heap at boot (loader.cpp:347-351) **V**. GC:100's "184,288" and "about 217,000"
are older builds **V**.

### 4.2 Against the Wii's Network heap

| Quantity | Bytes | Source |
|---|---|---|
| Network heap | 1,325,056 (0x143800) | loader.cpp:302 **V** |
| Our main module REL | 177,528 | `.build/wii/PPWNET_main.rel` **V** |
| Our session's allocations | 272,400 (session 120,720, scratch 65,536, log 65,536, journal 20,480) | Wii pps3_log.txt, "memory:" line **V** |
| Largest free block before / after our allocations | 816,704 / 544,256 | same **V** |
| Largest free after the match load (Fox vs Falco) | 276,224 | same, "countdown -> start barrier" **V** |
| Biggest costume copies | FitSamus27.pac 1,096,170; FitLinkAltR.pac 1,061,129 | GC:100; card listing **V** |

- **PPOnline plus ours:** 544,256 - 297,480 leaves at most 246,776 bytes at the CSS. That is less
  than the 268,032 the Fox/Falco load took out of the largest block (544,256 - 276,224) **I**. A
  costume needs its whole compressed file in one block (GC:100) **V**. PPOnline also keeps its
  own menu copies (about 88 KB) in that heap on its menus (GC:100) **V**. **It does not fit.**
- **Ours alone** already leaves 544 KB, below 238 costume files (section 0 item 3) **I**. What took
  the 268 KB during the match load is not known.

### 4.3 Dolphin-only dependencies in PPOnline

| Dependency | Source | On a Wii |
|---|---|---|
| Plugin pool in MEM2 from mem2End + 0x20000 (about 0x93620000): "Only under Dolphin / EmissaryRecomp: on a Wii, IOS lives there" | loader.cpp:291-301, 304-341 | **Its `iosRoom` test does not exclude a real Wii** (it checks only the OS globals), so unmodified it would link the plugin into IOS memory **I** |
| SESSION and LOCAL written by Dolphin every frame, mailbox answered at frame end | GB SyncSession 2597-3076, Service 1420-1791 | our module would have to do it |
| SPECIAL_ASSETS and MENU_ARCHIVE: Dolphin copies host files into game memory | special_box.cpp:6, 92-116, 183-184; OME:3382-3386 | not available (stub, lose Special Versus box and room rules UI) |
| Build/Layout tables from games.json | GB, ppom.h:976-1009 | defaults |
| EXI | none found: the only "EXI" text in PPO:source is comments citing Slippi's EXI_DeviceSlippi.cpp (OMA:712, OME:1108) | n/a |
| Rollback assumptions: in-match state kept in the plugin's .bss "rolled back with" the match | OMA:136-147 | harmless under lockstep **I** |
| Hook overlaps with PPS1: OSGetTime (stage_clock vs s1.cpp:144); PPOnline also replaces gfPadSystem update 0x8002A210 and rumble paths | PPO:source/online.cpp:308-317; S3_DESIGN.md:229 ("only one may hook OSGetTime") | must be reconciled |

## 5. Options

### Option A: PPOnline.rel on the Wii, our module in Dolphin's role on the PPOM mailbox

Work:
- Loader: link PPOnlineMain into the Network heap on a real Wii (or find another MEM2 region),
  and reconcile hooks with PPS1. About 50-100 LOC.
- Mailbox servant: locate PPOM and answer B3/B4/B9/BA (0xFF for the rest). Write LOCAL (state,
  localPort, remoteReady, peerName, disconnected, desynced, quitLeft) and SESSION (state, mode,
  game, stage, asl, players with pv, rules, anyonePicks) each frame outside matches. Read LOCAL's
  lock-in. GameBridge does this in about 1,400 lines of C++ (GB:1420-1791, 2597-3076). A C
  subset for one 1v1 is about 700-1,000 LOC **I**.
- The lobby (section 2.4), as in B. About 300-400 LOC.
- mm wiring from FIND_OPPONENT to our mm.c ticket. About 100-150 LOC.

Total about 1,200-1,700 LOC **I**.

Benefit: BO's own menus (ONLINE page, Direct code keypad, online CSS and SSS). The match is built by
the same code as on Dolphin, which gives the same setup and likely the same task set.

Risk: **high**.
- Memory does not fit (4.2) without first moving our module or PPOnline out of the Network heap,
  and no free MEM2 region on a Wii has been measured (docs/PLAN.md:81 lists it as unmeasured).
- PPOnline's flow (WFC bypass, muWifiInterfaceTask in the Network heap, boot into the ONLINE page,
  netmenu.cpp:590-616) was only ever run under Dolphin.
- Every hang on hardware is opaque.
- A 20k-line plugin must be kept in step with upstream's PPOM version (VERSION 15, cores >= 12).

### Option B: no PPOnline; our module drives matchmaking and Direct from SD config and P+'s own Versus CSS

Work, in order:
1. **Lobby in bo_session.c** (portable, PC-testable against upstream's own GameplaySession code as
   S2-S4 were): local lock-in, read the peer's `lock`/`winner`, 1v1 MaybeDecideSetup (anyone picks,
   DrawRandomStage, asl), send/adopt `match_setup` for NextGame, track last_winner. About
   300-400 LOC, risk low-medium.
2. **Wii glue for the picks**:
   - On the CSS exit, read the local player's character and costume from gmSelCharData
     (gg+0x10, players at +0xB8, 0x5C each: OMA:73) and the controller kind (PV_WII when
     a Wii Remote). Build pv with "no tag", which gives the default layout.
   - On the SSS exit, read the pick (gg+0x14 +0x22, OMA afterSelStage 862-886).
   - Hold (BO_WAIT) until the setup exists.
   About 150-250 LOC, risk medium.
3. **Match build** in a hook before sqVsMelee's setup (0x806DCE94, sora_scene; PPOnline calls the
   same function, OMA:183). Write every "replicate" row of section 3: player records and pads,
   set rule, item switch, hazard byte, stage and asl, Code Menu defaults with codeMenuOff and
   runbackOff (and restore after the match), camera setter, alt and tag costumes, pad layouts
   through the 0x80110550 hook, Unranked's no-pause. About 400-500 LOC ported verbatim from
   OMA/OME (MIT, docs/MATCH_PLAN.md:125), risk medium.
4. **mm wiring**: ticket fields (isHost, stages, rules, anyonePicks, alternateStages) into the
   session config in place of the hand-written SD JSON. About 100-150 LOC, risk low.
5. **After the match**: P+ Versus returns to its CSS for game 2 on its own **I**. Restore the Code
   Menu and set rule. Handle the pause quit. About 100 LOC.

Total about 1,050-1,400 LOC **I**. No new memory beyond a few KB.

Minimal PPOnline behaviours to replicate, with their sources:

| Behaviour | Upstream |
|---|---|
| Lock-in content (character, costume, pv, game, stage pick) | OME lockIn 789-847, tickConnected 2998-3060 |
| Port values and layouts | OMA keepPortValues 162-180, setPadConfig 1874-1934 |
| Player records, pads, teams | OMA setupMatch 525-567 |
| Alt and tag costumes | OMA:570-601 |
| Stage alternate | OMA:619 |
| Rules, items, hazards | OME applyRules 1740-1807 (setRule 1115, menuRecord 1123, stageSelData 1136) |
| Code Menu defaults, codeMenuOff, runbackOff, and their restore | OME 1149-1242, 1586-1607, saveRules 1636 onward |
| Camera aspect | OMA:628-635 |
| Unranked no-pause and client pause | OMA:1208-1224, 1627 onward |
| Pause-screen quit | OMA pponline_pauseResult 1469-1540 |
| HOME ban, no snapshot | OMA:1245-1250, 1574-1580 |
| Stage clock | done (PPS1) |
| Sound groups (only with alternate stages) | PPO:source/sound_groups.cpp |

What B loses: BO's UI. There is no code keypad (the Direct code comes from SD config), no "anyone
picks" cursor overlay, no DISCONNECTED/DESYNC banners (the log and an LRAS end instead), and no
waiting room.

### Recommendation: B

Reasons, strongest first:
1. A does not fit in memory on a Wii (4.2). B adds almost nothing.
2. B ports the same PPOnline functions that decide the simulation, so the setup can be made
   identical. It drops the 20k lines of UI and Dolphin servicing that only exist to feed them.
3. B keeps every piece PC-testable the way S2-S4 were. A's servant can only be proven on hardware.

Confidence: high that A is not viable as it stands (sizes are measured). Medium on B's LOC. Medium
that B can reach a key-equal setup with BO's Dolphin, because of item 4 of section 0 and the open
risks below.

## 6. Open risks and what settles them

| Risk | Settle by |
|---|---|
| Big costumes freeze the Wii already (0.3) | One Wii run with Fox costume 06 (615,495 bytes) against our P+ Dolphin. If it freezes, shrink the Network heap use first: the log and journal (85 KB) are debug, and the scratch may be freeable before the load |
| data.cmnu vs dnet.cmnu defaults, RSBE01 vs NETPLAY codesets (0.4) | Get BO's P+ netplay files from a BO install's SD image. Diff the Code Menu value lines' +0x10 defaults and the codesets. Or log the setup key on both sides at the first real barrier: bo_setup_hash.c already builds it |
| Task name sets: BO's Dolphin reaches scMelee through sqNetAnyOkiraku and keeps muWifiInterfaceTask (netmenu.cpp:599-616). The Wii comes through sqVsMelee. A differing list is skipped by the relink, not refused (GS:1655-1680, 13046-13050), so the risk is a desync, not a stop | Log both sets at the first real barrier (S3_DESIGN.md:507). If muWifiInterfaceTask is the only difference, the Wii can create it (0x800C7410, 4,224 bytes) **I** |
| The Wii's own Options > Screen at 4:3 | Port the camera setter call (section 3) |
| mm's build key (`game`) for a Wii ticket | GameBuild.h:4-9 says mm pairs only the same build; check what docs/WII_CLIENT_PROTOCOL.md sends as `game`, and engine.rs's check |

## 7. Next concrete step

1. Run the cheap Wii check for the costume memory risk (Fox costume 06 in the existing S4 setup).
2. Get BO's netplay `dnet.cmnu` and `NETPLAY.GCT` and diff them against the Wii card's files.
3. Start B step 1, the lobby in bo_session.c, tested on the PC against upstream's session (the
   real Dolphin host and joiner).
