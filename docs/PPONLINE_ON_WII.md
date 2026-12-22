# PPOnline on the Wii: Brawl Online's own menus on a real Wii

Research and design (2026-12-20); stage 1 has since been built and passed in Dolphin, and stage 2
(search and connect) is built and tested on the PC against the local mm, not yet run in Dolphin or
on a Wii: see "Stage 1 build", "Stage 1 result" and "Stage 2 build" near the end. Two crashes only
a real Wii shows (the online CSS entry, and the boot at PPOnline's OSGetTime hook) and their fixes:
"Real-Wii crashes"; the third (the character select run without its start, right after the stage
pick, as the match begins to load): "Real-Wii crash 3", the last section. The owner's goal: "SlippWii is
basically identical to Slippi when launched on PC, and I want this app to be the same." So the Wii
player should get Brawl Online's (BO's) own online UI and flow (the ONLINE page, Direct with the
connect code typed on the name-tag keypad, Unranked, the online CSS, its lock-in, the stage pick, the
end of a game straight back to the CSS) instead of our glue that drives P+'s offline Versus CSS
(Option B, docs/S4_MENUS_RESEARCH.md section 5).

This file answers four questions: what PPOnline really weighs and which parts the Wii needs (1),
whether our module can be the Dolphin side of its PPOM contract (2), where the memory could come
from on a real Wii (3), and a staged plan from where we are (4).

Marks: **V** = read in code, logs, files or measured here; **I** = inferred. Paths:

| Short | Path |
|---|---|
| U: | `upstream/brawlonline.net/` (at 9e3d7a6, `upstream.lock`; it said 76cd2fd until 2026-12-21, but the checkout and every build were 9e3d7a6) |
| PPO: | `U:game-code/PPOnline/` |
| OME / OMA | `PPO:source/online_menu.cpp` / `PPO:source/online_match.cpp` |
| GB | `U:core/src/Online/GameBridge.cpp` |
| GC | `U:docs/game-code.md` |
| S4M | `docs/S4_MENUS_RESEARCH.md` |
| LOGS | `D:\pplus-sd-20261219\pps1_runs\` |

## 0. Findings that change the plan

1. **The model is right, and it is SlippWii's.** SlippWii runs Slippi's own game-side code
   unchanged and re-implements the Dolphin half (Slippi's EXI device) in Nintendont's kernel
   (`D:\Code\SlippWii\docs\HOW_IT_WORKS.md:5-31`) **V**. The equivalent here: PPOnline unchanged,
   our module as the PPOM backend. The difference that makes it hard: SlippWii's backend runs on
   the Wii's ARM chip with MEM2 to spare, because Melee is a GameCube game that uses only MEM1
   (its rollback engine keeps a 16 MB MEM2 scratch, `SlippWii\docs\ROLLBACK.md:47-49`) **V**.
   Brawl is a Wii game that lays its heaps over almost all of MEM1 and MEM2, and our backend shares
   the PowerPC with it **V** (heap dumps below). So the backend is cheap, and memory is the whole
   problem.
2. **PPOnline is heavier than S4M said.** S4M section 4.1 measured 297,480 bytes from the
   checked-in `PPO:PPOnlineMain.rel`. That file (built 2026-12-18 22:00) is older than the source
   next to it: it has none of `room_bar.cpp` (`grep -c RoomBar PPO:PPOnlineMain.map` = 0) **V**.
   Built from the current source with upstream's own toolchain and `build.sh`, the plugin asks
   **371,337 bytes**, and **338,741** with its build switches set to Project+ only (no code change)
   **V** (section 1.1).
3. **"It does not fit" (S4M 4.2) is no longer settled.** That verdict assumed the Network heap had
   to stay free for costume decompression. Our PPS1 now reroutes that scratch to FighterTechqniq or
   StageResoruce when the Network heap is short (eb616e0;
   `LOGS\s4_costume_memory_20261220\NOTES.txt` item 4) **V**. With that, a Project+-only PPOnline
   plus our module plus our session would leave roughly 170 KB of the Network heap (section 3.2),
   before any trimming. Tight, not impossible. Two new blockers matter more (items 4 and 5).
4. **The HOME Menu archive needs the Network heap too.** BO measured that Brawl loads the HOME Menu
   archive (`home_eng`, a `0xD0280` block, about 852 KB) and a `0x1D020` buffer into the Network
   heap on a pause or a match's end, on a Wii Remote's HOME on a menu, and that "P+'s main menu
   preloads it (sora_menu_main)" (GC:105-106) **V** (their text). PPOnline bans HOME in online
   matches (OMA banHomeMenu, S4M section 3) **V**, but PPOnline's flow goes through P+'s main menu
   to reach the ONLINE page. The Network heap already has only 790,080 bytes in its largest free
   block before our session starts (and 517,152 after; section 3.2), so the preload cannot fit
   today, with or without PPOnline **V**. What Brawl does when it fails is not
   known (GC:106) **V**. Our tests have never been through P+'s main menu: P+ boots straight to the
   Versus CSS **I**.
5. **BO's PPOnline.rel must never run on a Wii as it ships.** Its loader puts the plugin in "the
   MEM2 that real IOS keeps for itself" (`U:game-code/PPOnlineLoader/source/loader.cpp:283-345`),
   and its only guard (`iosRoom`, loader.cpp:313) checks OS globals that a real Wii also passes:
   our Wii logged the same words as Dolphin, `OS globals 3118: 04000000 04000000 93600000 90000800
   935e0000 ...` (`LOGS\s3_wii_joiner_round1\wii\ppw_net_log.txt`) **V**. It would link itself into
   IOS memory at about 0x93620000 **I**. Our loader must link `PPOnlineMain.rel` itself (section 2.4).
6. **One fixed piece of memory appears unused in every scene we logged:** the top of MEM2,
   `0x935C6200-0x935E0000` (105,984 bytes). The highest MEM2 heap ends at `0x935C6200` (CSS, stage
   select, memory change) or `0x935C5900` (match) in all three Dolphin logs **V**. Not checked on the
   ONLINE page, the Wi-Fi CSS, the waiting room or the main menu, nor on a Wii.
7. **Going through PPOnline closes a desync risk S4M listed.** S4M section 6 worried that a BO
   Dolphin reaches scMelee through `sqNetAnyOkiraku` (keeping muWifiInterfaceTask) while the Wii
   comes through `sqVsMelee`, so the task lists differ. With PPOnline on the Wii both machines take
   the same scene path and the same `setupMatch` (OMA:486-741) **I**.

## 1. PPOnline's real footprint

### 1.1 Build

Copied `U:game-code`, `U:toolchains` and `U:tools/gamecode` to `C:\t\ppo_build` (outside the repo,
deleted afterwards) and ran `sh ./build.sh` with ezwinports make. Both builds passed upstream's own
checks (`reltool.py check`, "no unresolved calls or symbols") **V**.

| Build | .text | .rodata | .data | .bss | Asks (fixSize + .bss + 0xCC) | PPOnline.rel |
|---|---|---|---|---|---|---|
| In the repo (2026-12-18, stale) | 254,208 | 17,220 | 8,844 | 16,532 | 297,480 (S4M) | 352,776 |
| Current source, every build (`variant.h` switches on) | 288,924 (0x4689C) | 28,488 (0x6F48) | 9,016 (0x2338) | 44,261 (0xACE5) | **371,337** | 406,128 |
| Current source, Project+ only (all nine `PPON_*` = 0) | 259,896 (0x3F738) | 27,856 (0x6CD0) | 8,960 (0x2300) | 41,385 (0xA1A9) | **338,741** | 370,184 |

The switches are upstream's own (`PPO:include/variant.h:1-48`: "a build of the plugin without one
can still be made for a test (-DPPON_<NAME>=0)") **V**. The maps were kept at
`PPOnlineMain_full_20261220.map`
and `...\PPOnlineMain_pplus_only_20261220.map` (session scratch; rebuild with the steps above).

### 1.2 Per file

The plugin is one LTO unit, so the map has no per-object sections. Each symbol of the Project+-only
map was attributed to the source file that opens its namespace (or defines it). About 10.5 KB of
.rodata (string literals) has no symbol and is not in the table. Inlining moves some code into its
callers' files. Numbers are bytes **V** (attribution method **I**, accurate to a few KB per file).

| File | text | rodata | data | bss | total | What it is | Wii flow |
|---|---|---|---|---|---|---|---|
| online_menu.cpp | 55,072 | 11 | 2,536 | 2,447 | 60,066 | ONLINE page modes, the online CSS, lock-in, status lines, mailbox polling, rooms, Ranked, 2v2, launcher joins | **core**, about 35% of its function lines are rooms, Ranked, 2v2 or launcher (counted by name) |
| room_bar.cpp | 24,444 | 210 | 152 | 26,845 | 51,651 | room CSS bar and tags (27 KB of textures in .bss) | no (rooms) |
| online_match.cpp | 17,876 | 92 | 10 | 611 | 18,589 | `setupMatch`, `tickMatch`, stage select hand-off, end of game, pause quit | **core** |
| labels.cpp | 15,332 | 546 | 56 | 284 | 16,218 | labels drawn with the game's font (netmenu, online_button, rooms) | core (netmenu uses it) **I** |
| room_css.cpp | 14,376 | 94 | 252 | 552 | 15,274 | the room CSS's other players' panels | no (rooms) |
| rules_pages.cpp | 11,548 | 29 | 144 | 1,252 | 12,973 | room rules menu pages | no |
| OnlineButtonArt (header data) | 0 | 10,148 | 0 | 0 | 10,148 | main menu ONLINE button emblem | optional (cosmetic) |
| stage_switch.cpp | 8,904 | 0 | 0 | 980 | 9,884 | room stage switch | no |
| stage_legal.cpp | 8,384 | 15 | 4 | 426 | 8,829 | legal-stage greying, "behind a debug flag, for Ranked" (its line 2-3) | no |
| build.cpp | 8,576 | 43 | 12 | 56 | 8,687 | the build's roster, slots, stage tables | **core** |
| match_hud.cpp | 7,152 | 1,008 | 104 | 223 | 8,487 | DISCONNECTED / DESYNC banners, names under damage | wanted |
| sss_portraits.cpp | 7,464 | 0 | 272 | 327 | 8,063 | Ranked / room set stage select cards | no |
| netmenu.cpp | 7,564 | 0 | 76 | 93 | 7,733 | WFC bypass, ONLINE / WITH FRIENDS / WITH ANYONE pages | **core** |
| code_entry.cpp | 6,780 | 8 | 48 | 640 | 7,476 | **Direct's connect code on Brawl's name keypad** (MuSelctChrNameEntry) | **core** |
| special_box.cpp | 6,468 | 0 | 180 | 276 | 6,924 | Special Versus box (assets from Dolphin) | no (Dolphin-only data) |
| training_room.cpp | 6,160 | 57 | 0 | 647 | 6,864 | Unranked's waiting room (training match on stage 0x37) | optional |
| ppom.cpp | 2,864 | 0 | 3,988 | 8 | 6,860 | the PPOM block (`g_block`, 0xF94 bytes) and helpers | **core** |
| room_play.cpp | 5,636 | 0 | 68 | 656 | 6,360 | room ruleset and set | no |
| page_hints.cpp | 3,808 | 36 | 40 | 1,644 | 5,528 | rules menu L/R hints | no |
| online.cpp | 4,464 | 50 | 2 | 301 | 4,817 | hooks, the per-frame tick (gfPadSystem update replaced) | **core** |
| StrikeHintArt + sss_strike_hint.cpp | 3,220 | 9,549 | 96 | 16 | 8,036 | "(X) STRIKE" for builds without P+'s legend | no (vBrawl) |
| online_button.cpp | 4,688 | 0 | 0 | 0 | 4,688 | main menu ONLINE button | optional |
| room_rules.cpp, rules_button.cpp | 6,244 | 0 | 120 | 148 | 6,512 | room rules, RULES / SIT OUT buttons | no |
| sss_cursors.cpp | 3,292 | 12 | 8 | 73 | 3,385 | the other player's stage select cursor (Direct "anyone picks") | wanted |
| local_aspect.cpp, potato.cpp | 4,320 | 0 | 356 | 197 | 4,873 | Dolphin's screen shape, potato mode (LOCAL fields only Dolphin sets) | no |
| rel.cpp | 1,184 | 20 | 44 | 844 | 2,092 | plugin entry | **core** |
| sound_groups.cpp, stage_clock.cpp | 2,096 | 0 | 0 | 276 | 2,372 | P+ soundbank tables, fixed stage clock (simulation) | **core** |
| boot_menu.cpp, anyone_menu.cpp | 2,184 | 0 | 4 | 10 | 2,198 | boot to the ONLINE page, WITH ANYONE page | core |
| red_flash, screen_shake, final_smash, costume_swapper, bgm_start_delay, all_star, rpc | 4,412 | 72 | 0 | 128 | 4,612 | launcher Gecko options, mod fixes (Combo Mode, Cobalt, EmissaryRecomp), test RPC | no |
| anonymous-namespace helpers (rules_button.cpp's buttons) | 5,072 | 0 | 312 | 1,264 | 6,648 | room buttons | no |

The Dolphin-only and room/Ranked parts are not optional code paths that cost nothing: they are
linked, their hooks installed, and their .bss resident.

### 1.3 PPOnline-lite

Keeping only the rows marked core, wanted and optional (and 60% of online_menu.cpp):

| Set | Bytes (I) |
|---|---|
| Core: online_menu (60%), online_match, netmenu, code_entry, ppom, online, build, labels, rel, anyone_menu, boot_menu, stage_clock, sound_groups, layout, string share | about 117,000 |
| + wanted and optional UI (match_hud, sss_cursors, online_button and its art) | about 145,000 |
| What it drops (rooms, Ranked, 2v2, Special, strike hints, Dolphin's screen/potato options, mod fixes, 40% of online_menu) | about 187,000 |

So a stripped plugin would weigh **about 120-155 KB** against 339 KB **I**. It is not free: it means
`#if` guards in about 15 files and through online_menu.cpp's room/Ranked paths, a fork that has to be
carried across BO's frequent PPOnline changes (PPOM is at VERSION 15, `PPO:include/ppom.h:64`,
having grown 15 times) **V**. Use it only if the measurements in section 4's stage 0 say the full
Project+-only build cannot fit.

## 2. The PPOM contract, and our module as its backend

S4M section 1 lists the block, mailbox, LOCAL and SESSION. This section maps each item to what
the Dolphin side does (GB) and to existing Wii code.

### 2.1 Who does what on Dolphin

- **Discovery:** GB walks the OS module list for REL id 20560 and checks the magic, then each frame
  (S4M 1.1; GB Locate 767-840) **V**.
- **Servicing:** at frame end, `OnFrameEnd` (GB:3258) calls `Service` (GB:1420, called at GB:3359):
  one mailbox response per frame **V**.
- **SyncSession** (GB:2597-3076) **V**: reads the game's lock-in from LOCAL and gives it to the
  session (`Gprb::Session::SetLocalLock`, GB:2624-2669); reads the session's lobby
  (`Gprb::Session::GetLobby`, GB:2705); writes LOCAL every frame (GB:2834-2911: state, localPort,
  remoteReady, disconnected, peerName, desynced, quitLeft, the other players' stage-select cursors,
  launcher join fields, aspect, potato, codes, layout, banned kinds); writes SESSION only outside a
  match (GB:2916-2920 returns in a match; GB:2925-2962: state, mode, game, lastWinner, stage, asl,
  numPlayers, players with names, codes, picksStage and port values, then rooms, 2v2, Special).
- **The match itself** is not driven through PPOM: Dolphin's GameplaySession hooks the game's loop,
  pads, stage creation and frame end directly. That half is what our bo_session/bo_start/PPS1
  already do as a lockstep peer (docs/S4_DESIGN.md) **V**.

So most of GameBridge's 3,505 lines are rooms, 2v2, replays, spectating, Ranked, launcher joins,
chat and OSD. For a 1v1 Direct/Unranked backend, SyncSession reduces to "BoLobby in, LOCAL and
SESSION out" **I**.

### 2.2 Item by item

| Contract item | Dolphin side | Our module today | New work |
|---|---|---|---|
| Locate block (id 20560, magic, version >= 12) | GB:767-840 | our loader already walks modules to link ours | about 30 LOC |
| FIND_OPPONENT 0xB4 `{mode, lockedChar, costume, team, code}` | Client::FindMatch (GB:941-1014) | `mm_start(cfg, user, mode, target_code)` (`online/mm.h:100`) **V**; the session's `sel` is sent empty today (S4M 2.2) | mapping, about 40 LOC |
| GET_MATCH_STATE 0xB3 → MatchState `{mmState, role, sessionPhase, percent, peerName, peerCode, errorText}` (`ppom.h:165`) | mm + P2P state | `mm_state()`, `mm_result()`, `mm_error()`, p2p and `bo_session` phases (`online/mm.h:18-26`, `online/match/bo_session.h:53-62`) **V** | mapping to Slippi's MmState 0-5, about 80 LOC |
| GET_ONLINE_STATUS 0xB9 → `{state, name, code, lastTag}` | launcher login | the SD config already holds uid, play key, display name, connect code (`MmUser`, mm.h:31-36) **V** | about 30 LOC; state 1 unlocks the modes (`OnlineMenu::modesLocked`) |
| CLEANUP_CONNECTION 0xBA (no answer) | leave the session | `mm_stop()`, bo_session's leave, p2p close **V** | about 30 LOC |
| FETCH_CODE_SUGGESTION 0xBE | the launcher's code history | none | 0xFF first; an SD history later (about 80 LOC) |
| OPEN_LOGIN, UPDATE, GET_RANK, GP_*, ROOM, RULESETS, SPECIAL_ASSETS, MENU_ARCHIVE, SEARCH_GAMES | launcher, Ranked, rooms, Dolphin file copies | none | status 0xFF (GC rule 7: unsupported command); check each caller copes (stage 1) |
| LOCAL lock-in → session (ready, css, kind, costume, stage, asl, game, team, pad, port values) | GB:2622-2669 | `bo_session_set_lock(s, &BoLock)` (bo_session.h:262-268), the lobby port d4da54f **V** | field copy, about 40 LOC |
| LOCAL out: state, localPort, remoteReady, disconnected, peerName | GB:2834-2842 | `bo_session_lobby()` gives game, remote_ready, pickers, last_winner, setup (bo_session.h:123-131); phase, peer_left **V** | about 50 LOC |
| LOCAL out: desynced, hudDisconnected (read), quitLeft | GB:2859-2860, 2815-2829 | bo_session has `desync_told`, `peer_left` **V** | about 20 LOC |
| LOCAL out: cursors (the other player's stage-select cursor) and in: ownCursor | GB:2871-2900, the `sc` key | bo_session neither sends nor reads `sc` (S4M 2.2) **V** | optional, about 60 LOC (port of SetLocalSssCursor and the `sc` JSON) |
| LOCAL out: aspect, potato, codes, readySeconds/Ports, room fields, directJoin, cssPicks | GB:2845-2858, 2901-2909 | none | write 0: aspect 0 means "no Dolphin value, draw as the game does" (`PPO:source/local_aspect.cpp:167-169`) **V**; cssPicks may stay 0 **I** |
| SESSION: state LOBBY / MATCH_READY, mode, game, lastWinner, stage, asl, numPlayers | GB:2925-2945 | BoLobby (`setup` non-null = MATCH_READY), BoMatchSetup **V** | about 60 LOC |
| SESSION players: present, charKind, costume, team, name, code, picksStage, pv | GB:2949-2964 | BoMatchSetup players (kind, costume, pv hex), mm_result players (names, codes), BoLobby.pickers **V** | about 50 LOC |
| SESSION Rules (valid, style, stocks, time, damage, team attack, pause, items, hazards and hazard stages, auto L-cancel, input assist) | from the ticket | `MmRules` already parsed from get-ticket-resp (mm.h:57-72) **V** | copy, about 25 LOC |
| SESSION RoomPlay.anyonePicks (Direct) | ticket | `MmResult.anyone_picks` **V** | trivial |
| SESSION quitBy / quitRunback (Direct pause quit) | GB from the session | not in bo_session ("the pause-screen quit's result" is out of scope, bo_session.h:31-33) **V** | about 80 LOC, port of GS:5664-5700 |
| SESSION Special, extra, more, restore, rooms, 2v2 | rooms, Special, desync restore | n/a | zeros |
| BUILD | game-written (`ppom.h` Build comment) **V** | n/a | none |
| LAYOUT | plugin writes P+'s defaults; Dolphin overwrites only for other builds **V** | n/a | none |
| Debug cfg | test flags | n/a | zeros |

Total new backend code: **about 600-900 LOC** of C/C++ in our module, most of it field copies **I**.
That is smaller than S4M's 700-1,000 for the servant because bo_session already carries the lobby
(d4da54f) and mm.c already parses the ticket's rules and flags.

### 2.3 What goes away on our side

PPOnline does on the Wii what lobby.cpp and parts of PPS1 imitate today:

- `lobbyApply`, `lobbyAfterSetup`, `lobbyNoPause`, the Code Menu and rules save/restore
  (`online/wii/lobby.h:33-47`) are ports of `setupMatch`, `applyRules`, `noPause`, `clientPause`
  **V**. PPOnline's originals run instead.
- PPS1's copies of PPOnline hooks would collide with the originals: ipPadConfig's setter
  `0x80110550` (s1.cpp:147, OMA hookPadConfigSet), the snapshot `0x800F16DC` (s1.cpp:148, OMA
  hookSnapshot), and `OSGetTime` (s1.cpp:152, `PPO:source/stage_clock.cpp`) **V**. PPS1 must leave
  them to PPOnline when it is loaded.
- The CSS hook `sySimpleHookRel(0xAB60, hookCssEntries, 10)` and the sqVsMelee setup replacement
  (s1.cpp:1540-1543) are for the offline Versus CSS **V**; the online CSS is sqNetAnyOkiraku's.
- bo_session's lobby, bo_start's match start (seeds, init block, barrier, relink) and the lockstep
  stay. `BoGuest.session` already takes PPOnline's SESSION address for the setup key's restore
  fields (`online/match/bo_setup_hash.h:55`, bo_setup_hash.c:245-255) and session.cpp sets it to 0
  "no PPOnline" (session.cpp:567) **V**.

### 2.4 Loading PPOnlineMain ourselves

PPOnlineLoader does three things (loader.cpp): reads the packed file, picks a pool, and links the
plugin with a CoreApi whose hooks go through MEM1 thunks (the plugin lives out of branch range of
the game's code) **V**. Our loader already reads and links PPWNET_main.rel with
`gfModule::create` (`online/wii/loader.cpp:73-115`) **V**. To load PPOnlineMain it needs the
ThunkApi (loader.cpp, MIT, about 150 LOC to port) and a pool we choose. If PPOnline ever sits in
MEM1 (section 3.4), the thunks are still harmless.

### 2.5 Rollback vs lockstep

- PPOnline keeps in-match state in its .bss "rolled back with" the match (OMA:136-147); under our
  lockstep nothing is rolled back and each frame runs once, so this is harmless **I**.
- PPOnline's `clientPause` takes START out of every pad in Unranked (S4M section 3) and runs on both
  machines; it must see the same pads at the same point of the frame on the Wii as on BO's
  Dolphin. BO's Dolphin injects pads in its session before the game's pad update; PPS1 injects at
  the pad thread (`0x8002BA84`, s1.cpp:135) and PPOnline ticks in `gfPadSystem::updateSystem`
  (`0x8002A210`, `PPO:source/online.cpp`) **V**. Their order on the Wii has to be checked (stage 3)
  **I**.
- Desync recovery (SESSION restore) stays out, as it is today.

## 3. Where the memory could come from on a real Wii

### 3.1 What has to be resident

| Item | Bytes | Source |
|---|---|---|
| PPOnline, Project+ only | 338,741 | section 1.1 **V** |
| PPOnline, full (if BO's shipped build is used) | 371,337 | section 1.1 **V** |
| PPOnline-lite | about 120,000-155,000 | section 1.3 **I** |
| PPOnline's menu copies (the ONLINE page's pill and labels, from the bottom of the Network heap) and muWifiInterfaceTask | about 88,000 + 4,224 | GC:100 **V** |
| Our module (PPWNET_main.rel at HEAD: fixSize 160,344 + .bss 41,774 + 0xCC) | about 202,300 | REL header of `.build/wii/PPWNET_main.rel` **V** |
| Our session's buffers | 272,872 (session 121,192, scratch 65,536, log 65,536, journal 20,480) | `[PPS3] memory:` line, `LOGS\s4_lobby_glue_20261220\first_dolphin.log` **V** |
| Network heap used before our session, not itemised | about 333,000 (0.51 MB used after our module linked, minus its 202 KB) | same log, heap dumps after 33:14 **V** / split **I** |

### 3.2 The Network heap (1,325,056 bytes, persistent, MEM2)

From the Dolphin dumps (they print at each scene's start, plus one after the match ends): Network
used 0.51 MB from the first scene after our module links, 0.77 MB once the session exists, unchanged through the match and the
results **V**. The costume scratch for 443,577 bytes still fitted there in that run ("fits the
Network heap (517152)") and is rerouted when it does not **V**.

| Budget | Bytes (I) |
|---|---|
| Heap | 1,325,056 |
| − used before the session today | ~535,000 |
| − session without the debug log and journal | ~186,000 |
| − PPOnline Project+ only | 338,741 |
| − PPOnline's menu copies, muWifiInterfaceTask | ~92,000 |
| **Left** | **~173,000** before fragmentation |

Problems with leaving everything here:
- The HOME Menu archive (about 971 KB with its buffer) cannot fit in any version of this (section 0
  item 4). This is a problem today on the main menu with a Wii Remote, independent of PPOnline **I**.
- Brawl's own Wi-Fi scenes may use the Network heap (DWC is faked; GC:99 measured the heap free on
  the ONLINE page, WITH FRIENDS and the online CSS with BO's plugin elsewhere) **V**; the waiting
  room was not in that list.
- The 333 KB nobody has itemised might be reclaimable (a heap walk tells). The `largest free` fell
  to exactly 262,144 during the match in the same log, the size of our loader's read buffer
  (`MAX_MAIN`, loader.cpp:49), which suggests fragmentation around it **I**.

### 3.3 Persistent heaps with slack in every logged scene

Free KB per scene from Brawl's own heap reports, identical in all three logs
(`s4_lobby_glue_20261220\first_dolphin.log`, `second_dolphin.log`,
`s4_costume_memory_20261220\two_dolphin_lobby_build_joiner.log`) **V**. Boot, CSS, stage select,
after the match, results:

| Heap | Size | Free in every dump | Notes |
|---|---|---|---|
| Sound (5, MEM2 0x90199800) | 13,087 KB | **727 KB** (758 KB before the first scene) | unchanged by the match load; BO keeps it out of their rollback set on purpose (`U:docs/gameplay-rollback-status.md:430`) |
| Effect (3, MEM1) | 635 KB | 287 KB | a dump is not a peak: effects during a match (Final Smash, items) were never measured |
| Tmp (12) | 92 KB | 92 KB | transient by design |
| GlobalMode (46) | 235 KB | 92 KB | |
| StockResource (61) | 464 KB | 126 KB | |
| OverlayMenu (52) | 287 KB | 235-287 KB | menu modules come and go |

**The Sound heap is the best candidate found.** Its 727 KB of slack would hold PPOnline and our
session's buffers (339 + 186 = 525 KB) and leave the Network heap to Brawl (the HOME archive) and
our module. How to take it:
- Not by shrinking it in `g_HeapInfos`: the persistent heaps exist before sy_core loads plugins
  (the boot dump at scStrap already lists them, and `common2.pac` was read into MEM2 before
  `[Syringe] Initializing`, first_dolphin.log lines 33-35) **V**. Only a code applied before the
  game's heap setup (the launcher's GCT) could change their sizes **I**, and moving Sound's end
  moves every MEM2 heap after it.
- By one allocation from the Sound heap when PPS1 loads. `gfMemoryPool::alloc` (0x80025C58) takes a
  block from the end of the first free block that fits (GC:100) **V**, so ours would sit at the top
  of Sound's free space and Brawl's later sound allocations would land below it, shifted by our
  size **I**. Nothing simulated is known to read sound memory addresses; BO keeps "the Sound heap
  and the AX state ... outside the set on purpose" (gameplay-rollback-status.md:430) **V**, which
  says its contents are not treated as game state. Risk low, not zero **I**.
- Open: whether the sound slack holds for every fighter and stage (P+'s per-stage `.sawnd` groups,
  `PPO:source/sound_groups.cpp`), on the Wii as on Dolphin.

### 3.4 Memory that is free only from the CSS to the results (1v1)

In the CSS, stage select, match and results layouts, these heaps exist at fixed addresses and were
100% free in every dump of a 1v1 **V**:

| Heap | Where | Size |
|---|---|---|
| OverlayFighter3, OverlayFighter4 | **MEM1** 0x811AA160-0x8123AB60 | 289 KB each |
| Fighter3Resoruce, Fighter4Resoruce | MEM2 0x920E1600-0x92C19C80 | 5,453 KB each |
| Fighter3Resoruce2, Fighter4Resoruce2 | MEM2 | 583 KB each |
| Fighter3Instance, Fighter4Instance (match only) | MEM1 | 328 KB each |

BO already uses Fighter3Resoruce and Fighter4Resoruce as scratch on the stage select, "the two
fighter heaps a 1v1 never uses" (GC:798) **V**. An online set never leaves these layouts (CSS,
stage select, waiting room, match, back to the CSS); they are rebuilt when the player goes back to
the ONLINE page, which is also when the session ends (CLEANUP_CONNECTION) **I**.

Uses, in order of risk:
- **Session buffers** (our 272 KB, PPOnline's in-CSS copies): allocate the same block after each
  layout change. Data that does not survive a layout change must be rebuilt then **I**.
- **Code split by scene**: PPOnline's CSS, keypad and match code in OverlayFighter4 (MEM1, inside
  branch range of the game's code at 0x8000xxxx), its menu code resident. This means splitting one
  LTO module into two RELs with shared state, a deep fork of PPOnline. Not recommended.
- Pokémon Trainer, Kirby's hats, Ice Climbers and transformations have not been checked against
  OverlayFighter3/4 and Fighter3/4: a 1v1 with each must be logged first.

### 3.5 Fixed regions outside any heap

| Region | Size | Status |
|---|---|---|
| MEM2 0x935C6200-0x935E0000 | 105,984 | above the highest heap end in every logged scene (section 0 item 6) **V**; Wi-Fi scenes and main menu not logged |
| MEM1 0x817AE860-0x817BA5A0 (below the Syringe heap) | 48,448 | the waiting room's MenuInstance reaches 0x817AE860 (GC:98, and the Melee dump) **V**; 126 KB on the CSS |
| MEM1 0x817CA5A0-0x817DA5A0 (above the Syringe heap, inside the OS arena) | 65,536 | no heap in any dump **V**; whether the OS or the launcher uses it is not known |
| MEM1 0x817DA5A0-0x81800000 (above the arena) | 154,208 | the launcher's file patching, Gecko handler **I**; never touch without a fill test on the Wii |

Together about 170-370 KB in four pieces, none verified on hardware. Useful for small things (the
ThunkApi block, PPOnline's PPOM block cannot move out of its .data), not for a 339 KB plugin.

### 3.6 Heap addresses and the simulation

Our Wii plays lockstep, so nothing about BO's rollback region set applies to the Wii's own memory.
What could matter is a simulated value that depends on an address (pointer comparisons, sorting by
address). Nobody has shown one, and no one has shown there is none: BO's Dolphins all share one
layout, and our Wii and P+ Dolphin have differed only inside the Network heap so far, with
matches identical (docs/S4_WII_TEST.md) **V**. So: prefer placements that move no simulated heap and
change no simulated heap's internal layout (Network, Sound, the unused 1v1 fighter heaps, the free
regions). Avoid `g_HeapInfos` changes to scene heaps: shrinking Fighter4Resoruce moves FighterTechqniq,
Font, MenuResource and StageResoruce after it **V** (the layout tables above).

## 4. Staged plan: from Option B game 1 to "the Wii shows BO's UI"

### Stage 0: measure before building (Dolphin and Wii, about 100 LOC of logging)

1. On the P+ Dolphin with PPS1: walk the Network heap's blocks (who holds the 333 KB), and log every
   heap's free bytes per scene through P+'s main menu, the ONLINE page, WITH FRIENDS / WITH ANYONE
   and back, with and without a Wii Remote's HOME. This settles section 0 item 4 for today's build.
2. On the Wii, the same walk, plus: Sound's lowest free across 5-6 fighters (Pokémon Trainer, Ice
   Climbers, Kirby, Zelda/Sheik, Samus) and 6-8 stages including ones with P+ `.sawnd` groups; a
   fill-and-check of 0x935C6200-0x935E0000 and 0x817CA5A0-0x81800000 across those scenes;
   OverlayFighter3/4 and Fighter3/4 free in each 1v1.
3. Decision from the numbers: PPOnline Project+-only in the Sound heap's tail (preferred), or in the
   Network heap, or PPOnline-lite.

### Stage 1, the first concrete step: PPOnline's menus on P+ with our loader and a stub backend

- **What:** our loader links `PPOnlineMain.rel` (Project+-only build, unchanged source) into a pool
  we choose (Network heap on Dolphin for now, never the IOS area), with a port of PPOnlineLoader's
  ThunkApi. Our module locates the PPOM block and answers GET_ONLINE_STATUS from the SD config
  (state 1, name, code) and 0xFF to every other command. PPS1 drops its three duplicate hooks while
  PPOnline is loaded.
- **Size:** about 300-400 LOC (loader and thunks 150-200, locate and mailbox servant 150-200).
- **Test in Dolphin (P+ Dolphin, no BO core):** boot reaches the ONLINE page; WITH FRIENDS opens
  the online CSS in Direct; START opens the name keypad in code mode; typing a code and confirming
  posts FIND_OPPONENT, which our log shows with the mode, character and code. Hold B goes back and
  posts CLEANUP. Log the Network heap's largest free on each screen.
- **Then on the Wii, menus only (no search):** the same walk. This is the first proof that
  PPOnline's menus run on hardware (S4M listed "only ever run under Dolphin" as Option A's main
  risk), and it exercises Brawl's Wi-Fi task next to our IOS sockets (section 5).

### Stage 2: search and connect (about 150-250 LOC)

FIND_OPPONENT starts `mm_start`; GET_MATCH_STATE reports mm, P2P and session phases; CLEANUP stops
them. Test: Dolphin and Wii find each other through our copy of BO's server and the online CSS
shows the peer connected. Dolphin-testable, then Wii. **Built 2026-12-20: "Stage 2 build" below.**

### Stage 3: the lobby and game 1 through PPOnline (about 250-400 LOC, minus lobby.cpp's apply code)

LOCAL's lock-in into `bo_session_set_lock`; BoLobby into LOCAL.remoteReady and SESSION (players,
stage, rules from MmRules, anyonePicks, MATCH_READY). PPOnline's own `setupMatch` builds the match
in sqNetAnyOkiraku; our match start moves from the sqVsMelee setup hook to that path. Check the pad
order of section 2.5. Tests, in order: two P+ Dolphins each with PPOnline and our backend, Direct
games 1-3; then one of them against BO's real Dolphin (setup key equal at the barrier, task lists
equal: section 0 item 7); then the Wii against BO's real Dolphin. **Built 2026-12-20: "Stage 3 build" below.**

### Stage 4: the rest of a set (about 200-300 LOC)

DISCONNECTED / DESYNC banners from LOCAL; the end of a game back to the CSS (PPOnline's
`afterMatch`, the owner's chosen "Skip to CSS"); the Direct pause quit (quitBy/quitRunback,
needs the bo_session part); optional: the other player's stage-select cursor (`sc`), a code history
for FETCH_CODE_SUGGESTION, the waiting room for Unranked.

### Stage 5: memory placement on the Wii

Put PPOnline and the session buffers where stage 0 decided; keep the HOME archive's room or keep
HOME out of the flow; long runs on the Wii (10+ games, every legal stage, the heaviest costumes).

### Dolphin vs Wii

| Can be proven in Dolphin | Needs the Wii |
|---|---|
| PPOnline loading via our loader, menus, keypad, mailbox, LOCAL/SESSION mapping, mm and P2P against our server copy, lobby, setup key and task list against BO's real Dolphin, game flow | heap margins (Dolphin's IOS leaves its MEM2 free, so a Dolphin run must not use it to stay representative), Sound and fighter-heap slack on hardware, HOME with a Wii Remote, Brawl's Wi-Fi task next to our IOS sockets, timing of the per-frame servicing |

## 5. Recommendation, confidence, open risks

**Recommended path:** do it the SlippWii way: PPOnline unchanged (Project+-only build switches),
loaded by our loader, with our module as its PPOM backend built on the existing mm, P2P, lobby and
lockstep code. Start with stage 0's measurements and stage 1 (about 300-400 LOC, testable in
Dolphin the same day and on the Wii right after). Keep Option B (lobby.cpp) working until stage 3
passes against BO's real Dolphin; then retire its apply code.

**Confidence:**
- High that the backend side is modest: the contract is small for 1v1 Direct/Unranked and almost
  every input already exists in our code (section 2.2).
- High on PPOnline's sizes (built here from current source).
- Medium that it fits on a real Wii: the Sound heap's slack is consistent in three logs but was
  measured only on Dolphin and only at scene boundaries; the HOME archive question is open.
- Low on PPOnline-lite's exact size (attribution through LTO).

**Open risks and what settles each:**

| Risk | Settle by |
|---|---|
| P+'s main menu preloads the HOME archive into a Network heap we have filled (section 0 item 4) | stage 0.1: main menu walk with heap logs, Wii Remote HOME |
| Sound slack not constant across fighters/stages, or on the Wii | stage 0.2 |
| Brawl's Wi-Fi task (muWifiInterfaceTask, DWC/SO) on a real Wii initialises the network library next to our IOS socket use; on Dolphin these calls are emulated | stage 1 on the Wii: the ONLINE page and the online CSS with our network up |
| PPOnline callers that do not cope with 0xFF (launcher login and update prompts, Ranked rank, search games) | stage 1 walk of every page and button |
| Pad order: PPOnline's clientPause vs our pad injection, Unranked only | stage 3, setup key and a long Unranked match against BO's Dolphin |
| Tracking upstream: PPOM VERSION 15 and a plugin that changes often; our backend and loader must follow BO's releases, and the Wii needs the exact plugin build BO's Dolphins run if anything in it affects the simulation (setupMatch, rules, pads) | pin a PPOnline commit per release; compare our build's map with BO's shipped one |
| The waiting room's training match on stage 0x37 and its MEM1 reach (GC:98) | stage 4, or leave Unranked's waiting room off |
| Address-dependent simulation if any placement moves a simulated heap (section 3.6) | only place in Network, Sound, unused 1v1 fighter heaps or free regions |

**Next concrete step:** stage 0.1 on the P+ Dolphin (Network heap walk and a pass through P+'s main
menu with heap logs), then stage 1.


## Stage 1 build (2026-12-20): built, not run

Status: everything builds with no unresolved symbols and no far branches; nothing has run yet, in
Dolphin or on a Wii. The test recipe is in [S4_WII_TEST.md](S4_WII_TEST.md), "PPOnline stage 1".

### What was built

| Part | Where | Size |
|---|---|---|
| PPOnline, Project+ only, unchanged source | `online/ppo/build.sh` → `.build/ppo/PPOnlineMain.rel` (+ `.elf`, `.map`) | 365,368-byte file; asks **338,741** (fix 297,152 + .bss 41,385 + 0xCC), equal to section 1.1's measurement **V** |
| Our loader for it, with a port of PPOnlineLoader's ThunkApi | PPS1, `s1/source/s1.cpp` namespace `ppo` | PPS1.rel 23,856 bytes, asks 22,368 (was 17,220 at HEAD): about 5 KB more in P+'s 64 KB Syringe heap (51% used in the last log) **V** |
| The PPOM stub backend | main module, `online/wii/ppo_backend.cpp` (+ `.h`), called from `netprobe.cpp` | PPWNET_main.rel 208,904 bytes, asks 210,468 (was about 202,300): +8 KB, 3 KB of it the log buffer **V** |

- **Build** (`sh online/ppo/build.sh`): copies `game-code/lib`, `test.ld` and PPOnline's `source/`,
  `include/`, `Makefile`, `EXTRA.lst` from the upstream checkout (9e3d7a6) into `.build/ppo/game-code/`,
  runs upstream's own Makefile there with upstream's toolchain, the nine `PPON_*` switches set to 0
  through the compiler command (`variant.h`'s `#ifndef` guards take them; no file is edited), then
  upstream's `reltool.py check`, reltool's far-branch check and the REL id/alignment check, and
  deletes the copy. Nothing is written under `upstream/`. Two builds gave the same bytes
  (sha256 `862aa8ed...41356b5`) **V**. BO's packed `PPOnline.rel` (with its loader) is not built.
- **Loader placement: PPS1, at boot.** The plugin installs every hook in its `_prolog` through the
  CoreApi it is given (`PPO:source/rel.cpp` `_prolog`), and only a Syriinge plugin gets one, at
  boot, before the hooked modules load, which is when BO's loader runs it (loader.cpp 447-453). Our
  main module is linked 20 s after boot, too late for the boot and menu hooks, and has no CoreApi.
  The thunks must be in MEM1 and below 0x81000000 (the low aliases, loader.cpp 59-73): the block
  comes from the Thread heap as in BO, else the default heap. Ported from loader.cpp: ThunkApi
  (239-283), thunk (216-237), makeThunks (169-198, 160 thunks instead of 128: about 100 hook calls in
  the Project+ build), fixInlineStub (115-143, its 23 words checked in the object), fixStub
  (151-165), pointAtThunk (202-214). Not ported: pluginHeap (the IOS pool) and leaveModuleList (the
  loader's own module). PPOnline stays on the OS module list, where the backend finds it.
- **Memory placement:** the file is read into MenuInstance (where sy_core reads plugins; Network
  if that fails), 512 KB buffer, freed once linked. `gfModule::create` then makes its one block in
  the **Sound heap** when the Sound heap's largest free block is at least asks + 0x40 + 256 KB (the
  256 KB left for later sound loads is a guess until stage 0 measures the lowest free per fighter and
  stage); else in the **Network heap**, and the log says so; else not at all. Never IOS memory. The
  loader writes the largest free block of both heaps before and of the chosen heap after, the link
  address, the thunk count and the plugin's name to `/Project+/ppo_loader.txt` (written at the first
  loop top, not during sy_core's walk of the plugin folder) and to OSReport.
- **Gate:** the presence of `/Project+/pf/ppwnet/PPOnlineMain.rel`. Not in `pf/plugins/`: sy_core
  links every `.rel` there itself. Without the file PPS1 and the main module behave exactly as
  before (Option B).
- **PPS1 with PPOnline loaded** installs neither its OSGetTime replacement and stage-module clock
  callback (PPOnline's `stage_clock.cpp` owns OSGetTime), nor the pad config setter at 0x80110550,
  nor the snapshot at 0x800F16DC (both PPOnline's `online_match.cpp`), nor the offline glue's
  sqVsMelee setup replacement and the uncommitted one-player CSS hook (`hookCssEntries`, sel_char
  +0xAB60). Everything else stays: the loop top, pad thread and pacing hooks, the stage constructor,
  the scene start/exit hooks, the costume scratch reroute, the HOME ban once the main module is in.
  No other hook site of PPS1 is one of PPOnline's (all of PPOnline's `sy*` calls compared).
- **The main module with PPOnline loaded** (`begin()`: the block is found) reads `ppw_net.json`
  only for `displayName` and `connectCode`, starts no session, test, search or network (stage 1),
  answers PPOnline's mailbox every loop top and reports `sessionMode() == 0`, so PPS1 never runs
  its session-mode match path. Without the block: unchanged.

### What the stub answers (ppo_backend.cpp, a port of GB's Locate, Service and WriteResponse)

| Request | Answer |
|---|---|
| GET_ONLINE_STATUS 0xB9 | state 1, `displayName` (default "Wii"), `connectCode` (may be empty: the CSS then shows no code), no last tag. Logged the first time only (the menus ask every second). |
| FIND_OPPONENT 0xB4 | **logged** with mode, locked character, costume, team and the code typed (the pass signal); answered as Dolphin does, with a match state: MM_ERROR and the line "Peak+ on the Wii: online search is not built yet (stage 1). Code ... received." which the CSS shows with its error sound. A bare 0xFF would leave the CSS searching (it routes answers by cmd and ignores 0xB4). |
| GET_MATCH_STATE 0xB3 | the same MM_ERROR (the CSS polls while it thinks it searches) |
| CLEANUP_CONNECTION 0xBA | logged, no answer (the contract) |
| GP_COMPLETE_STEP 0xC0 | no answer (GB sends none; Ranked only) |
| anything else | status 0xFF with the request's cmd (GB's default). FETCH_CODE_SUGGESTION's 0xFF means no suggestions (code_entry.cpp onSuggestion copes); SEARCH_GAMES's means no games list (online_menu.cpp copes). Each command logged once, then counted. |

One response per frame and only after the game took the last one; requests overwritten before
the module was there (it links 20 s after boot, the main menu posts GET_ONLINE_STATUS every
second) are skipped with a log line, as GB does. Log: `/Project+/ppo_log.txt`, rewritten outside
matches, and OSReport `[PPO]`.

### Interactions with the uncommitted edits

- `hookCssEntries` (s1.cpp): not installed while PPOnline is loaded; its gate byte is still set
  each loop top (harmless). Without PPOnline it is installed as before.
- lobby.cpp's "Autoskip Results Screen" = 1: only in the Option B session path (`applyRules`), which
  does not run with PPOnline loaded; PPOnline ends a game with its own `afterMatch`.

### Not verified (stage 1)

- Nothing has run. In particular: that `gfModule::create` links into the Sound heap's pool as it
  does into the Network heap's; that a ThunkApi whose vtable clang constant-initialised works
  without PPS1 running constructors (the object has no `.ctors` entry, as in BO's loader);
  FAFopen/FAFread at boot inside sy_core's plugin walk (sy_core reads plugins there itself); that
  PPOnline runs on the Wii at all (Brawl's Wi-Fi task on real hardware).
- That 256 KB left in the Sound heap is enough for every fighter and stage (stage 0.2).
- PPS1 in record mode (no session config) still drives every human port with generated input in
  any match, PPOnline or not; stage 1 never reaches a match (the search fails on purpose).
- Option B regression: both modules build and the PC suite passes (`build_tests.cmd`, 1,946,054
  checks, 0 failed; it covers online/match and json.c, not the Wii modules), but no Dolphin run without
  PPOnline was made after this change.

## Review notes (2026-12-20)

- Sound heap: every logged dump shows 12.07 of 12.78 MB used (about 727 KB free in total) **V**; the
  largest free *block* is measured only at boot (0xBD880 = 776 KB). Stage 0 must log the largest
  block per scene, not the total.
- `loader.cpp:313` `iosRoom` passes on a Wii **V**: BO's shipped loader must not run there.
- HOME archive: PPS1 already sets gfHomeMenu's ban (s1.cpp, `HOME_MENU_SET_BAN`, 0x80037D44) every
  loop top once the main module is loaded, and with a ban bit the preload returns at once. Open:
  a preload on P+'s main menu before the module loads (it loads after 1200 loop passes).

## Stage 1 result (2026-12-20, P+ Dolphin 3.2.1b on MIRAIDON): passed

One Dolphin, `ppo_stage1.json`, PPS1 23,856 + PPWNET_main 208,904 + PPOnlineMain 365,368 bytes
(commit 8077754). Log: `D:\pplus-sd-20261219\pps1_runs\ppo_stage1_20261220\dolphin.log`.
- PPS1: "PPOnline loader: ... linked at 902f53a0 in the Sound heap (its largest free now 1424064);
  101 hook thunks at 805d13e0"; "installed: hooks 1 1 1 1, clock 0, PPOnline 1". Main module linked
  at 90f476c0 (Network heap) as before.
- The game booted to BO's ONLINE page; WITH FRIENDS -> DIRECT 1V1 -> BO's online CSS with
  "PEAK#001 Select your character", one panel, the others "Seeking..". Fox locked in, "Press START
  to enter code"; START opened the name-tag keypad in code mode; "AA#1" typed (two letters before
  '#', the digits page after it) and confirmed. The CSS showed the stub's line "Peak+ on the Wii:
  online search is not built yet (stage 1). Code AA#1 received."
- `[PPO]` log: GET_ONLINE_STATUS -> state 1 "Wii tester" / "PEAK#001"; FIND_OPPONENT mode 2
  (Direct), char 0x07, costume 0, code "AA#1"; cmd 0xBE answered 0xFF; 0 invalid reads/writes.
- Not checked: the Wii; the run without PPOnlineMain.rel on this build (PPOnline 0); Sound heap use
  across fighters and stages (no match was played).

## Stage 2 build (2026-12-20): built, tested on the PC against the local mm, not run in Dolphin

Status: PPOnline's FIND_OPPONENT now runs a real search through our mm client (Direct by code, and
Unranked), connects P2P, releases the port and starts our session on it, as BO's Dolphin does at
"connected"; GET_MATCH_STATE reports each step; CLEANUP_CONNECTION cancels the search or leaves the
session; LOCAL and SESSION carry what PPOnline reads at "connected". Stops there: **no lock-in, no
setup, no match** (stage 3). All four modules build with no unresolved symbols and no far
branches; the PC suite passes; the backend itself ran on the PC against the local mm in a harness
(below). Nothing ran in Dolphin or on a Wii. Recipe: [S4_WII_TEST.md](S4_WII_TEST.md), "PPOnline
stage 2".

### What was built

| Part | Where |
|---|---|
| The backend, portable C (no Wii calls; the PC harness builds the same file) | `online/ppo_serve.c` (+ `.h`), about 560 lines: a port of GB's Service, FindOpponent, MatchStateResponse and SyncSession, and of OC/MM's search order |
| The Wii shell around it | `online/wii/ppo_backend.cpp` (+ `.h`): GB's Locate walk (now also LOCAL's and SESSION's offsets and sizes), the log file, `ppoStart(account, session ops)`, `ppoStep()` |
| The session ops | `online/wii/netprobe.cpp`: phase `PPO`; `matchSession()` (the Option B RELEASING code moved into a function, used by both paths), `ppoSessionStart` / `ppoSessionStop`; `begin()` hands the config's account to the backend; `step()` runs the session's loop top and writes `ppw_net_log.txt` outside matches |
| Session start and stop | `online/wii/session.cpp` (+ `.h`): `sessionStart` can run again in one boot (one Network-heap block kept for the boot, everything else reset); new `sessionHandle()`, `sessionStop()` |
| Stop in the menus | `online/match/bo_session.c` (+ `.h`): `bo_session_stop()` (GS Stop 10563-10589: a leave, three copies, with the error text if the session is in Error, else empty; ENDED "stopped"); `BoLobby` gains `stages` / `num_stages` (anyone picks' starters, mm's list or P+'s 15). Test `WeStopInMenus` in `test_bo_session.cpp` |
| PC harness | `online/tools/ppoprobe.c`, built by `online/build_pc.cmd` into `.build/pc/ppoprobe.exe` |
| Config template | `online/wii/s4_configs/ppo_play_template.json` (placeholders only) |

Sizes: PPWNET_main.rel 222,336 bytes (was 208,904), fix 174,456 + .bss 52,845; it now carries
ppo_serve.c. PPS1.rel and PPOnlineMain.rel unchanged (23,856 and 365,368 bytes).

Reused, not duplicated: `mm.c` (mm_start / mm_poll / mm_stop), `p2p.c` (p2p_start, p2p_release,
p2p_remote_endpoint, p2p_stop), `ppw_net` (one socket per process, `ppw_net_ready` stepped while the
network comes up), the session start of Option B (`sessionStart` with `cfg.sc` filled from mm's
match exactly as RELEASING did, now in `matchSession`). Option B: when `PPOnlineMain.rel` is absent
`ppoFind()` fails and `begin()` / `step()` take the old path; RELEASING calls the same
`matchSession` with its old `lobby` value.

### What each PPOM command does now

| Request | Now |
|---|---|
| GET_ONLINE_STATUS 0xB9 | state 1 (logged in), `displayName` (default "Wii"), `connectCode`; logged once (with "no account: a search will say so" when the account is incomplete) |
| FIND_OPPONENT 0xB4 | as GB: cleans up whatever ran, logs mode / char / costume / team / code, then refuses or starts. Refusals (answered MM_ERROR with the line, which the CSS shows with its error sound): Ranked, Teams and the room modes ("Peak+ on the Wii plays Direct and Unranked only, for now."); no account ("No account in /Project+/ppw_net.json (server, uid, playKey)."); Direct with no code ("No connect code."); the network failed to start. Otherwise `mm_start` (Direct: the code as target; engine "0.1.0", `appVersion` default "0.1.0", `netcode` default 2), or waits for the network first. Answered with the match state |
| GET_MATCH_STATE 0xB3 | the match state below; when the session has ended (peer left, timed out, error) it cleans up first and answers IDLE (GB 905-914), so the CSS returns to its prompt with the back sound |
| CLEANUP_CONNECTION 0xBA | cleans up, no answer: `mm_stop` while searching, `p2p_stop` while connecting or releasing, `bo_session_stop` (a leave the other side hears at once) in the session |
| GP_COMPLETE_STEP 0xC0 | no answer (Ranked only) |
| anything else | 0xFF with the request's cmd, each command logged once, then counted |

Match state (MatchState payload): `mmState` 1 INITIALIZING (network coming up, ticket being sent), 2
MATCHMAKING (mm queued the ticket), 3 OPPONENT_CONNECTING (mm matched; P2P connecting), 4
CONNECTION_SUCCESS (P2P connected, port released, session started), 5 ERROR with the text, 0 IDLE.
`role` 1 host (P1) / 2 joiner from mm's isHost, `sessionPhase` 1 while the session is in the menus
(3 would be a running match), `peerName` / `peerCode` from mm's other player.

LOCAL (only bytes 4..0x27, the backend's part; its seq bumped on each change): state 1 connecting,
2 connected once the session heard the peer, 0 after cleanup; `localPort` 0 for the host, 1 for the
joiner (0xFF none); `remoteReady` from the session's lobby (the peer's lock-in: never 1 between two
of our backends in stage 2, see below); `disconnected`; `peerName`.

SESSION (never during a match; written whole when it changes): state 1 SS_LOBBY, mode, game 1,
lastWinner 0xFF, stage 0xFFFF (no setup yet), 2 players with the host as P1: kind 0xFF, team 0xFF,
names and codes, `picksStage` (Direct anyone picks: both); rules from mm's MmRules; anyone picks
and its starters bitmask (version 10 and later). After cleanup: the inactive defaults.

### What the CSS shows (PPOnline's own lines, online_menu.cpp 1813-1940)

"Searching for <code>" (Unranked: "Searching for opponent") → "Connecting to <code>" → connected:
the player locked in for game 1 by START before the search, so "Waiting on opponent". **The
opponent's name appears only as "Playing: <name>", once SESSION is MATCH_READY**, which needs both
lock-ins and the setup: stage 3. BO's Dolphin shows the same at this point. The name is already in
LOCAL.peerName, MatchState.peerName and SESSION's players. B back: CLEANUP; the other CSS returns
to its prompt with the back sound within a frame or two (the leave), or after about 7 s if the
machine vanished (the session's timeout).

Against Brawl Online's real Dolphin (not for stage 2): its side sends its lock-in, our session's
lobby turns `remoteReady` on, and our CSS goes to the stage select (Direct, anyone picks), whose
pick nobody reads yet. Test against BO only after stage 3.

### Verified on the PC (2026-12-20)

`ppoprobe.exe` runs `ppo_serve.c` with a pretend game on a PPOM block (it posts what online_menu
posts: GET_ONLINE_STATUS, FIND_OPPONENT with a code, one GET_MATCH_STATE at a time, CLEANUP) and a
real `bo_session` on the released port (no game memory), every 16 ms, against `mm.exe` from
`.build/run` (local Postgres) with the two local test accounts. mm was stopped by its PID after.
- **Direct, each by the other's code:** both 1 → (2) → 3 → 4; the host (P1) and joiner (P2) agree
  with mm; port released about 515 ms after P2P connected; LOCAL 1 at the session start, 2 as soon as it
  heard the peer; SESSION identical on both (P1 the host, both names and codes, picks
  both, rules valid / stocks 4 / time 8, anyone picks, 15 starters). About 0.6-1.7 s from
  FIND_OPPONENT to connected once both searched; the other side heard a CLEANUP's leave 15 ms
  later. CLEANUP on one side: it goes IDLE at once; the other hears the leave
  ("peer left") and answers IDLE at its next poll. A second search by both connected again.
- **Unranked:** the same, mode 1, no picks, no starters.
- **Cancel while searching** (Direct for a code nobody uses, CLEANUP after 2.5 s): IDLE, mm logs
  "ticket cancelled by client disconnect".
- **Errors:** an invalid code ("BAD"): mm's "Invalid connect code" as MM_ERROR with the text;
  Ranked (0) and Teams (3): the refusal line; no code; no account: the account line.
- **Peer killed without a leave:** the other side's session "peer timed out" about 7 s later,
  then IDLE.
- **Found and fixed by the harness:** `MS_ERROR` was both the mmState enum value (5) and, by a later
  `#define`, the payload offset of the error text (0x38): every error answered mmState 0x38 and
  indexed past a name table (crash on the PC; on the Wii an unknown state the CSS would ignore).
  The offset is now `MS_ERROR_TEXT`.
- mm's own rule seen on the way: two players who search for each other again within 12 s of a
  match are taken to have failed to connect, and Direct holds the pair back (8 s P2P window + 5 s
  per failure). BO's Dolphin gets the same; a player who backs out and searches again at once may
  wait about 13 s.
- PC suite (`build_tests.cmd`, `C:\t\s2`): 1,946,103 checks, 0 failed, including WeStopInMenus
  (the joiner stops: 3 leaves, "stopped"; the host ENDED "peer left" 2 ms later; lobby view 15
  stages).

### Not verified (stage 2)

- Anything in Dolphin or on a Wii: the network start at module link (20 s after boot) next to
  PPOnline's menus, `ppw_net_ready` stepped by the backend instead of netprobe, the session's loop
  top in the online CSS (`bo_scene_melee` excludes the waiting room; the CSS is not a match scene),
  the log writes (`ppo_log.txt`, `pps3_log.txt`, `ppw_net_log.txt`) outside matches, a second
  search in one boot on the Wii (`sessionStart` again with the kept block).
- The P2P and session against BO's real Dolphin (its lock-in arrives; see above).
- Option B regression in Dolphin (the RELEASING code moved into `matchSession`; builds only).

### Open for stage 3

- LOCAL's lock-in (0x28 on, game-written) into `bo_session_set_lock`; the session's setup into
  SESSION MATCH_READY (stage, players' characters and costumes) so the CSS says "Playing: <name>"
  and leaves for the match.
- The session started with `lobby` off and no SESSION reader: give it PPOnline's SESSION
  (`env.mem.r.session`) or the equivalent, and FIND_OPPONENT's selections (character, costume).
- The match start through sqNetAnyOkiraku (PPOnline's `setupMatch`) instead of the sqVsMelee
  setup hook; `sessionMode()` is still 0 under PPOnline; sessionPoll during loads.
- Unranked's waiting room vs PPS1's generated input in record mode; special and brawl rule bytes;
  the pad order (section 2.5); FETCH_CODE_SUGGESTION from a code history.

## Stage 3 build (2026-12-20): built, PC-tested against the local mm, not run in Dolphin

Status: the lock-in, the game's setup (SESSION MATCH_READY), the match start through PPOnline's own
`setupMatch`, the match on our lockstep session, the end back to the CSS and the next game are
wired. The three modules build with no unresolved symbols (`sh s1/build.sh`, `sh online/wii/build.sh`,
`sh online/ppo/build.sh`). Nothing has run in Dolphin or on a Wii. The two-Dolphin recipe is in
[S4_WII_TEST.md](S4_WII_TEST.md), "PPOnline stage 3".

### How each step maps (BO's Dolphin -> ours)

| Step | Brawl Online's Dolphin | Ours |
|---|---|---|
| Lock-in | GameBridge SyncSession reads LOCAL's lock-in (0x28 on: ready, char, costume, stage pick, asl and its high byte at 0x1A0, game, team 0x34, pad 0x35, port values 0x40) every frame into `Session::SetLocalLock`; the controller byte of the port values from the pad (PV_WII for 4-7) | `ppo_serve.c` `read_lock`, every step while a session is live, into `bo_session_set_lock`; the pad (0-7) into `cfg.local_pad` (GS `LocalPad`: the barrier's hold and our input) |
| The setup | the host's `MaybeDecideSetup` once both are locked in for the game (anyone picks: the first pick it sees) | `bo_session` `decide_setup` (unchanged, S4) |
| MATCH_READY | SESSION state 2 when `setup_ready && connected`; stage, asl (+0x2E5 high), numPlayers = highest present port + 1, per player present / kind / costume / team / port values, picks; v9 special bytes and brawl rule bytes | `ppo_serve.c` `sync`: the same fields from `bo_session_lobby`'s setup; stamina type 1 at 0x2C8 when mm sent rules (mm.c refuses rules with special rows or non-default brawl rules, so the rest stays 0, as `SpecialBytes`/`BrawlRulesBytes` give) |
| "Playing: <name>", leaving the CSS | PPOnline's `tickConnected` on SESSION MATCH_READY for its locked game | the same code (PPOnline unchanged) |
| The match start | PPOnline `onSelStage` -> `setupMatch` (sqNetAnyOkiraku: chars from SESSION, `applyRules` incl. the Code Menu lines, port values, pad layouts, camera) -> scMelee; GS `ApplyMatchStart` at the loop top when the next scene is scMelee | the same PPOnline code; our session's `match_start` at the loop top (netprobe's PPO phase calls `sessionLoopTop`), its stage constructor hook, the barrier at frame 1 |
| Setup key | `bo_setup_hash` equivalent reads SESSION's restore fields from GameBridge's SESSION | `env.mem.r.session` is PPOnline's SESSION block now (`SessionConfig.ppoSession`, from `ppoSessionBlock()`), so the key is built from the same bytes; restore is never written on either side outside a desync restart |
| The running match | GameplaySession: pads at the loop top and the pad thread, the clock, pacing | PPS1 arms the match in session mode (`sessionMode()` is 1 under PPOnline while a session is live), writes the session's pads at the loop top and pad thread, paces one step per pass, polls the session during loads (`poll`) |
| Game end | `game_set_check` / quit flags -> `EndRunning` 19 frames later; LOCAL state leaves 3; PPOnline `afterMatch` -> `backToCss`; game counter + 1 | the same in `bo_session`; LOCAL from the session's phase; PPOnline's code; the next game's lock-in and SESSION game N+1 |
| Quit (Unranked L+R+A+START, Direct pause quit) | the quit bits in the rolled-back operator flags on both machines, the session ends at +19, LOCAL leaves 3, PPOnline ends the match (or after 600 frames) | the same: `bo_quit_requested` in `game_set_check` |
| Disconnect | lockstep silence 5 s / a leave -> session Ended, LOCAL.disconnected -> DISCONNECTED, 90 frames, CSS; next GET_MATCH_STATE cleans up -> IDLE | the same (`bo_lockstep` DISCONNECT_MS, `end_peer_left`, `ppo_serve.c` GET_MATCH_STATE cleanup) |
| Desync | GS ends the game on its own detection or the peer's `desync` message (`desync_end`), `desynced` stays set; LOCAL 0x7D = 1 -> DESYNC DETECTED, back to the CSS still connected | ported now: `bo_session` `desync_end` / `desynced` (GS:3810-3840, 7155-7161, 12555-12574), LOCAL 0x7D from it |

### The hook decision

PPS1 keeps its loop top, pad thread, pacing, stage constructor and scene hooks, and its HOME ban.
Its pad-config setter, snapshot block and OSGetTime replacement stay **off** under PPOnline: PPOnline
hooks the same three instructions (`pponline_setPadConfig` 0x80110550, `pponline_noSnapshot`
0x800F16DC, `stage_clock.cpp` OSGetTime), and each of PPOnline's is gated on `g_onlineCss &&
g_onlineMatchGame`, which PPOnline's CSS sets from SESSION MATCH_READY. So PPOnline's own hooks
serve every session match, exactly as on BO's Dolphin, and a second hook on the same instruction
would collide. The sqVsMelee setup hook (`hkVsSetup`) and the CSS entry hook stay off too:
`setupMatch` calls VS_SETUP itself and does what lobby.cpp's apply code does (rules, Code Menu,
runback, layouts, slot colours, camera). `lobbyApply`/`lobbyNoPause`/`lobbyRestore` run only with
`lobby` on, which the PPOnline path never sets: nothing is applied twice.

The pad order (section 2.5): PPS1 writes the session's pads into the slots at the loop top and
after the pad thread and clears gfPadSystem+0x34 bit 0x08 so `updateGame` copies the slots;
PPOnline's `hkPadUpdate` runs its `tickMatch` (noPause, `clientPause`) after the original
`updateSystem`. That is the order of BO's `PadsOnLoopTop` / `GprbPadThreadLoopHook` and PPOnline on
Dolphin.

### What changed

- `online/ppo_serve.c/.h`: `read_lock` (LOCAL lock-in -> `bo_session_set_lock`, pad -> local pad,
  logged per lock-in seq); SESSION MATCH_READY fields; v9 stamina type; LOCAL 0x7D desync byte.
- `online/match/bo_session.c/.h`: the desync end (`desync_end`, `desynced`), as GS does; test
  `DesyncEndsGame` in `test_bo_session.cpp`.
- `online/wii/netprobe.cpp`: `sessionMode()` is 1 under PPOnline while its session is live (not
  Ended); `stageCreate`, `poll`, `matchEnded` run for the PPO phase too; the SESSION address goes
  into the session's config.
- `online/wii/session.cpp/.h`: `SessionConfig.ppoSession` into `env.mem.r.session`; our input from
  `cfg.local_pad` (the controller that locked in) instead of the config's pad.
- `online/wii/ppo_backend.cpp/.h`: `ppoSessionBlock()`.
- `s1/source/s1.cpp`: with PPOnline loaded and no live session, PPS1 leaves every match alone (no
  arming, no seeds, no generated input, no recording: PPOnline's waiting room and local matches are
  its own); a session match with no session pads for a pass (before the countdown, after a quit or
  a lost peer) gets the game's own pads instead of generated input (both paths); the stage
  constructor does nothing for PPOnline's own matches.
- Option B (no `PPOnlineMain.rel`): unchanged apart from that pad rule; it still builds and its
  glue is what runs without PPOnline. Nothing of it was deleted: under PPOnline it is simply never
  started (`lobby` off, its hooks not installed).

### Verified on the PC (2026-12-20)

- `ppoprobe.exe` extended (`games`, `charKind` arguments): the pretend game locks in as PPOnline
  does (game 1 at the search start; Direct: STAGE_PENDING once SESSION says it picks, its pick once
  LOCAL.remoteReady; the next game's lock-in when SESSION's game moves on) and waits for
  MATCH_READY. With no game memory on a PC the match itself cannot run: 1.5 s after MATCH_READY the
  probe moves the session's counters as `end_running` does after a game set P1 won.
  Against `mm.exe` from `.build/run` with the two local test accounts (mm stopped by its PID):
  - **Direct, anyone picks, 3 games:** both sides MATCH_READY for games 1, 2 and 3 with identical
    SESSION (stage 0x0001 picked by P1, the first pick the host saw; P1 char 09, P2 char 15;
    numPlayers 2; picks both; rules valid, stocks 4, time 8; stamina type 1; 15 starters); between
    games SESSION game N+1, state 1, nobody present, last winner 00.
  - **Unranked, 2 games:** random stages 0x1F then 0x09, the same on both; game 2's SESSION shows
    P2 (the loser) as picker, which PPOnline ignores outside Direct, and nobody waits on a pick.
  - **Direct with `MM_RULESETS_FILE=.build/run/rulesets_1min.json`, 2 games:** SESSION rules time 1.
- PC suite (`build_tests.cmd`, `C:\t\s2`): 1,946,019 checks, 0 failed on the last run, including the new
  `DesyncEndsGame` (the peer's desync for another match ignored; for this match the game ends
  "desync", connected, match 1, desynced 1, no winner, no pads, no leave). `test_lockstep.cpp:494`
  ("we waited N times in 540 frames", a wall-clock check against a real-time GekkoNet peer, code
  this stage does not touch) failed in 2 of 6 runs (one of them while mm and the probes ran beside
  it); every other check passed in every run.

### Not verified (stage 3)

- Anything in Dolphin or on a Wii: PPOnline's `setupMatch` building the match our session then
  starts, the barrier's setup key between two of our backends and against BO's Dolphin, the
  countdown and running match under PPOnline, PPOnline's quit and DISCONNECTED paths reading our
  LOCAL, game 2 and 3 through PPOnline's `afterMatch`, the logs during and after a match.
- The match, game end and next game in `ppoprobe` (no game memory: the counters are moved by the
  probe). The session's own match path is covered by the S3/S4 suite with a pretend game and
  against upstream's session code, not through `ppo_serve.c`.
- Against BO's real Dolphin: whether its PPOnline build (BO's full build) and ours (Project+-only
  switches) give the same setup key and simulation (`setupMatch`, `applyRules`, Code Menu lines).
  A difference shows as "setup differs" at the barrier.

### Known risks

- **Wii Remote:** a lock-in from pad 4-7 sets PV_WII as GameBridge does; PPOnline then plays that
  port from its Wii Remote pad, which our session never writes (it carries the four GameCube slots).
  The match would not sync. The backend logs it at the lock-in ("Peak+ plays GameCube controllers
  only"). Play with GameCube controllers.
- **Desync stays set:** as upstream (GS sets `desynced` and clears it only at the session start), a
  desync leaves LOCAL 0x7D at 1 for the rest of the session; PPOnline then ends every later match of
  that session as DESYNC DETECTED. BO's Dolphin does the same; leaving and searching again clears it.
- **Port extras (v9 special-mode picks, rosters):** our lock-in and setup carry none (S2 scope); in
  Direct and Unranked 1v1 they are zero on both sides.
- **PPS1's recording block** (about 268 KB from the Network heap at frame 1) is still taken in
  session matches; it fails cleanly if the heap has no room.
- **Pause quit runback** (Direct, L+R+Y): PPOnline's own path; not exercised. (Ported on
  2026-12-21: see "P+'s salty runback" at the end.)

## Stages 2 and 3, first two-Dolphin run (2026-12-20): stage 2 passed, stage 3 blocked at time-up

Two P+ Dolphins on MIRAIDON, both with PPOnlineMain.rel (commit 0e69918), local mm with the
one-minute rules. Logs: `D:\pplus-sd-20261219\pps1_runs\ppo_stage3_20261220\`.
- **Stage 2 passed.** Each typed the other's code on BO's keypad (multi-tap: the same key again
  cycles its letters; moving off a key and back starts a new letter). The first showed "Searching
  for WII#149"; when the second confirmed, both matched, P2P connected in 13-31 ms and the port
  went to the session after about 537 ms. Roles agreed (wiitest host P1, pctest joiner P2).
- **Lock-in and the match start passed.** Both went to BO's stage select ("ANYONE: Everyone picks at
  once"); the first pick (Final Destination, stage 0x2) was played on both. Setup P1 Link 0x2/0,
  P2 Fox 0x7/0; the same RNG seeds; setup key 258c6a7c0a9dd0cf on both; barrier and start barrier
  passed (34-51 ms). Fox's run and jab showed the same on both screens.
- **Blocked: the match never ends on time.** With about 0-3 s left, the game clock jumped back to
  about 0:08, on both sides together, and kept looping (seen three times); no GAME!, no log line
  after "running". Both kept the same picture (no desync). PPOnline posted no unusual command.
  Not run: game 2, the quit and disconnect checks, Unranked.
- Noted, not yet explained: the two sides played different stage music.

### The time-up "loop" and the music: causes (2026-12-20)

**The clock going back is Project+'s own overtime, not ours and not PPOnline's.** P+ v3.2.1's
`BOOST.GCT` (and the netplay `NETBOOST.GCT` Brawl Online's players use) carries
`Source/Project+/Timeout.asm`, two codes by Eon:
- "[Project+] Tiebreaker v2.0 - Enforces Sudden Death Clause" (hooks 0x8095617C, 0x809559D4):
  the time-up ranking is stocks first, then less damage (stock count in the top half of the
  victory word, 1000 - percent in the bottom half).
- "[Project+] RoA Overtime v2.1 - Timer resets to 10 seconds if there is more than 1 assigned
  winner" (hook 0x80953D54, in stOperatorRuleMelee's time-up): in a Versus stock match with items
  off (`gmGlobalModeMelee +0x16` 0, staling on), when the time runs out with more than one player
  ranked first (`resultInfo +0xF > 1`), it writes 600 into `rule +0xE0` (m_remainingFrameTime: 10 s
  back on the clock) and 0x12E into `rule +0xF0` (the announcer's countdown, so "5, 4, 3..." is
  called again), and returns "not the end": no "TIME!", no game set.

The run: 1-minute stock match, 4 stocks each, nobody damaged, so every time-up is a tie on stocks
and damage, and the clock goes back to 0:10 for ever (seen as "about 0:08", then the 5-4-3 call
again). Both games run the same code on the same state, so both did it on the same frame and
stayed identical. Our session never saw a game set (`rule +0x74` stays 0), which is why neither
log has a line after "running". The first player to take any damage (or lose a stock) wins at the
next 0:00 with a normal game set. Option B's 1-minute games (S4_WII_TEST.md, run (a)) ended on
stocks before the time ran out, so they never met it.

Evidence that it is the same on Brawl Online's Dolphin: the code is in both codesets (byte search
for the Gecko line `C2953D54` in `BOOST.GCT` and `NETBOOST.GCT`), nothing in PPOnline or BO's core
writes `rule +0xE0` (it is only read: `RemainingFrames`, for the desync restart), and BO's own
docs/game-code.md, test_sudden_death notes: "in the harness a stock match's time-out with both
players idle (equal stocks, 0%) put 10 s back on the clock again and again instead of a game set;
nothing of ours writes the timer".

**Fix: none needed in the game path; it is the rules everyone plays.** What changed (log and test only):
- `bo_start.c` `bo_remaining_frames`: a port of `RemainingFrames` (GameplayRollback.cpp:431-445),
  checked against the extracted upstream function on 20,000 images (`test_running.h`).
- `bo_session.c` `running`: logs "bo_session: the match timer went up from X to Y frames at frame N
  (Project+'s overtime: a tie when the time ran out)" each time the timer rises (no upstream
  equivalent; log only), and the running match's summary line ends "; overtime N times".
- `test_bo_session.cpp` `OvertimeLogged`: two sessions on the pretend game, the timer runs out,
  goes back to 600, the game set comes later: both play on through it, log it once, and end at the
  game set's frame.

**The music: each machine draws its own song, as on Brawl Online.** PPOnline's `useOwnTracklists`
(online.cpp:156-178) points P+'s netplay tracklist folder back at `/sound/tracklist/` so each
player's own song odds apply ("here each player's song is their own"), and the pick is not tied to
the session's seeds. In the run both machines had the same RNG words at the loop-top seeding and at
the stage constructor (183f7a00 before the second seeding on both), yet pctest streamed `T01`
from the disc (its SD `T01.brstm` missing) and wiitest `SSB64/Vs. Master Hand.brstm` from the SD.
The stream is outside the game state (BO: one-song tracklists against stock ones played without a
checksum mismatch), so it does not matter for sync **except in a sudden death**: Brawl rebuilds the
stage once the restarted song's stream is prepared, and an SD stream against a disc stream takes a
different time (BO bug report #215: the stage rebuilt a frame apart, a desync). BO waits at the
loop top while a stream is being prepared (`StreamPreparePending` in `RunIoWait`); PPS1 did not.
Now ported into PPS1's `loadsPending` (`streamsPending`, with upstream's "no more stream waits
after one ran out" as `strmWaitOff`). Upstream takes the SoundArchivePlayer from a sound hook
(detail_SetupSound's r27); PPS1 reads it at `*g_sndSystem + 0x18C` (BO's own
`SND_ARCHIVE_PLAYER`, used by its `ReadSoundGroupTable`). Built; **not run on any machine.**

**The next Dolphin run must check:**
1. The same 1-minute match idle to 0:00: the clock goes back to 0:10 and each time both logs say
   "the match timer went up from 1 to 600 frames at frame N" with the same N. Then one player
   takes a hit: at the next 0:00, "TIME!", "game set at frame N" on both, the same winner (the
   less damaged), back to the CSS, game 2.
2. A match won on stocks, a quit, and a disconnect as planned (not run yet).
3. No new hold at the match start: "held the game" at frame 119 stays in the tens of ms, and no
   "[PPS1] a music stream was still not prepared" line in a normal match. If that line shows, the
   address of the player or the flags are wrong for P+: report the log and turn nothing else off.
4. If possible a sudden death (both lose their last stock on the same frame): both logs "the game
   set is a tie" then "sudden death", no desync, one winner.

## Stage 3 rerun, two P+ Dolphins (2026-12-20): passed

Commit 87db0d0, local mm with the one-minute rules. Logs:
`D:\pplus-sd-20261219\pps1_runs\ppo_stage3_rerun_20261220\`.
- **Direct game 1** (Link wiitest P1 vs Mario pctest P2, Final Destination): idle to 0:00, both
  logged Project+'s overtime at the same frames (3695, 4295); one hit (Mario 12% on both screens),
  then TIME!, game set at frame 5494 on both, winner P1 on both, stage pickers 0x2 (the loser).
  Both back on BO's online CSS, still connected, "Press START to lock in", characters kept.
- **Direct game 2:** both locked in, the loser picked stage 0x43; the pause showed on both; the host
  quit with L+R+A+START: "the match was quit at frame 2235" on both, both on the CSS, connected
  ("pctest quit" on the quitter's line).
- **Leave:** holding B on one CSS put the other back on "Press START to enter code".
- **Unranked:** the first searcher waited in BO's Unranked waiting room, playable; the match
  started with no stage select on a random stage (0x21, Smashville), the same seeds on both,
  both barriers passed.
- **Disconnect:** the wiitest Dolphin was stopped mid-match; the other logged "peer timed out"
  about 9 s later, cleaned up, and was back on the Unranked CSS (mmState IDLE), not hung.
- The new music-stream wait logged nothing; holds at match start 4-582 ms. No "differs", no desync.
- To look at: before the Unranked match the wiitest side logged "match 2 armed ... seeds 00000000
  ..., human ports 1" (the waiting room armed by PPS1 while the old session was still live?).
  Unranked game 2 was not played (the disconnect ended that session).

## Real-Wii crashes (2026-12-20): the Wi-Fi CSS's null objects and the OSGetTime hook

Two crashes on the Wii that Dolphin never showed. Both fixed in PPS1 (`s1/source/s1.cpp`), built,
**not yet run on a Wii or in Dolphin**. Found statically: RSBE01 Rev 2 `main.dol` from
`D:\Code\BrawlDecomp\orig\RSBE01_02` with BrawlDecomp's `symbols.txt`, disassembled with capstone
(scripts in `C:\t\ppocrash\`), and P+ v3.2.1's own `sy_core.rel`
(`D:\pplus-sd-20261219\card2_backup\Project+\pf\module\sy_core.rel`). r13 = 0x805A4420
(`__init_registers`, 0x8000422C).

### Crash 1: the online CSS entry (DSI at 0x801491E8, DAR 0x3498)

**What faults (V).** `fn_80149140` (0x80149140) reads two counts, works out a percentage
(netReport "WinningPercentage:%d (champ:%d/round:%d)") and stores it:

```
801491E0  lwz  r4, -0x3fec(r13)    ; 0x805A0434, the DWC manager
801491E4  mr   r3, r30
801491E8  stw  r30, 0x3498(r4)     ; r4 = 0: DAR 0x3498
```

The photo's stack is this path: sel_char text+0x7CC (0x80683090) calls `fn_800CE3F4`
(muWifiInterfaceTask's CSS-entry setup; returns to 0x800CE434), whose first call is `fn_800CFA64`
(returns to 0x800CFADC), which calls `fn_80149140`. Every Wi-Fi CSS entry runs it. The same
`fn_800CFA64` ends with `fn_80145B98(*(r13-0x4078), 0xFE)`, whose first access is
`80145BB8 lwz r0, 0x20(r3)` on a null object: BO's second address (GC:169 "Three one-off invalid
accesses at each CSS entry (0x801491E8, 0x80145BB8)"); `fn_800CE3F4` calls it twice more
(0x800CE4D8, 0x800CEDC0) when the local player index is set.

**Why the objects are null (V).** The only stores to 0x805A0434 are the DWC manager's constructor
(0x80149AA0, `stw r3,-0x3fec(r13)` at 0x80149B88) and destructor; the only stores to 0x805A03A8
(r13-0x4078) are the match object's constructor 0x80143ACC and destructor. Both are made by
`Network::create` (0x801462C0) alone, which `muWifiInterfaceTask::connect` (0x800C9B44) calls:
the real Wi-Fi login. It makes four objects in the Network heap and stores them in `g_Network`
(0x8049EBE0) and three r13 globals:

| g_Network field | Global | Size | Constructor | What |
|---|---|---|---|---|
| +0x30 | 0x805A0434 (r13-0x3FEC) | 0x3558 | 0x80149AA0 | DWC manager; also allocates a 128 KB gfMemoryPool from the Network heap |
| +0x34 | 0x805A0390 (r13-0x4090) | 0x45C | 0x8013D8A8 | |
| +0x38 | 0x805A03A8 (r13-0x4078) | 0x486C | 0x80143ACC | match / peer object |
| +0x3C | none | 0x110 | inline in create | |

BO's faked login marks the connect window finished without running it (GC:169, `netmenu.cpp`
`skipConnectWindow`) and makes only `muWifiInterfaceTask` (`ensureWifiTask`), so `connect` and
`Network::create` never run and all four stay 0. Dolphin with the MMU off reads 0 from address
0x3498 and drops the store ("Invalid write", reported only as a panic alert); a Wii's BATs map
nothing below 0x80000000, so it takes a DSI. The photo shows 0x805A0434 was still 0 at the CSS on
the Wii: `Network::create` had not run.

**Fix (V, PPS1 `ppo::load`, after PPOnline links).** One zeroed block of 33,632 bytes (the four
sizes, each rounded to 32) from the Network heap (else the Sound heap), kept for the run; each
object's stand-in goes into its g_Network field and its global when they are 0. Why zeroed blocks
and not the real objects:
- A zeroed stand-in gives exactly what Dolphin gave: every read through the null pointer read 0
  there, every read of the stand-in reads 0 here. Only stores differ: they now land and can be read
  back. The task code's own stores are `stb 1, 0x33F4(dwc)` (30 sites) and bits in `match+0x3E`;
  `fn_80149140`'s is dwc+0x3498. Their readers (`fn_8014A0F4`, `fn_80149204`, `fn_8014B874`, the
  match object's methods) are DWC processing that only runs from Network's frame update
  (`fn_80146950`) past state 0 (r13-0x4048), and only `Network::create` leaves state 0.
- No code compares these pointers with 0 except `Network::create` (which would make real ones and
  overwrite the globals) and Network's shutdown `fn_80146574` (returns at state 0 before its
  checks). Checked in the whole DOL (every load of the three globals and of g_Network +0x30..+0x3C
  followed by a compare, `mr.`, `cntlzw` ...): the only other checks, 0x800C9D50, 0x800CD520,
  0x800CF394 and 0x800D0154, read a field and use 0 when the pointer is 0, the same as reading the
  zeroed stand-in. No method of the objects tests `this`. In the modules (all of the disc's
  plus P+'s `sora_menu_main.rel`), relocations to these addresses are only in sel_char (2: a
  `lwz 0x3408(dwc)` at text+0x12FE4), sora_menu_friend_list (18 plain reads), and sora_melee
  (18 uses of `&g_Network`: g_Network+0x34 handed to that object's methods); none tests them.
- The real objects would run DWC's code on an uninitialised DWC through their vtables, and the
  DWC manager alone wants 128 KB more of the Network heap. A zero vtable keeps every virtual call
  where it was: a jump to 0 on Dolphin and the Wii alike, so none is on a path Dolphin passes.
- BO's way (`ensureWifiTask` calls the game's own create) fits muWifiInterfaceTask, whose create
  only builds the task. `Network::create` also initialises DWC and the sockets layer
  (`fn_80149C70`) and, at state 3, starts DWC's login.

The loader's note on the card (`ppo_loader.txt`) now ends with "network stand-ins: 33632 bytes at
... ; Network heap largest free now ...".

### The other null accesses (sweep)

BO's two lists: GC:169 (three per CSS entry at 0x801491E8 and 0x80145BB8, with BO's hooks, P+
on Dolphin) and GC:912 (REX with the MMU on: "about ten null accesses (0x801491E8, ...)" in its
online CSS, "that P+ and Cobalt make too"; the rest are not listed anywhere in the upstream
repo). Statically:

| Where | Access | Status |
|---|---|---|
| 0x801491E8 (`fn_80149140` from `fn_800CFA64`+0x74) | stw dwc+0x3498 | every Wi-Fi CSS entry; **fixed** (stand-in) |
| 0x80145BB8 (`fn_80145B98` from 0x800CFE00, 0x800CE4D8, 0x800CEDC0 and about 70 other task sites) | lwz match+0x20 | every CSS entry; **fixed** |
| `fn_800CE3F4`'s switch on task+0x6C, modes 0, 1, 2, 5, 7 (0x800CE630, 0x800CE70C, ...) | stb g_Network+0x30 -> +0x33F4 | modes 3, 4, 6 skip it, and BO saw none, so BO's Direct is one of those; **fixed** either way |
| `fn_800CD934` (9), `fn_800CEDDC` (2), `fn_800CC440`, `fn_800CCF30`, `fn_800C760C`, `fn_800D221C` | stb dwc+0x33F4 through g_Network+0x30 | not in BO's lists; **fixed** |
| `fn_800C760C`+0xA84 (0x800C8094), `fn_800D3BA4`+0x18C (0x800D3D34) | lwz (g_Network+0x34)+0xA8 | **fixed** |
| `fn_800D2320`/`2428`/`24CC`/`2520` | reads through g_Network+0x30 | **fixed** |
| sora_melee text+0x254FA0, +0x255014, +0x255174, +0x255274, +0x258AA4, +0x258AD8 | g_Network+0x34 into its methods (0x8013FDD4, 0x8013F0B0, 0x8013E3E8, 0x8013E380), behind Wi-Fi task checks | match scenes; **fixed** |
| sel_char text+0x12FE4 | lwz dwc+0x3408 | **fixed** |
| sora_menu_friend_list (18 reads of dwc) | | Brawl's friend roster, which BO's WITH FRIENDS replaces with its two-button page; **fixed** anyway |
| DOL 0x800229B4 (`fn_80022790`, when ipSwitch's state is 1) | g_Network+0x34 into 0x80142BF0 | **fixed** |
| r13-0x4098 (0x805A0388; made by DWC init `fn_80149C70` -> 0x8013D490) | read in 0x8013D6C0, 0x80144C00, 0x80144E20, 0x801466AC, 0x80146718 | **not fixed**; reached only through Network's state machine (state 3) or the match object's virtual update, neither of which runs without `Network::create`: not reached in 1v1 Direct / Unranked |
| Pointer fields inside the stand-ins (dwc+0x3538/+0x353C, the 128 KB pool) | | used by `ntAlloc`/`ntFree`, DWC's allocator callbacks: never called without DWC; not reached |
| Virtual calls through a stand-in (`fn_80146574` +0x30 slot 2, ...) | | state-gated; a jump to 0 on Dolphin too: not reached in any flow Dolphin passes |

What the sweep can and cannot say: after this fix a Wii behaves as Dolphin with the MMU off,
except that stores into the four objects persist; so any null access still left is exactly one
Dolphin reports as an invalid access in the same flow. The recipe below lists them in one run.
Not analysed: P+'s GCT codes (`RSBE01.GCT`, `NETBOOST.GCT`) and code reached only through vtables
in modules this sweep did not walk (the waiting room's and the results' own code were only covered
through the objects above).

### Crash 2: the boot dies at PPOnline's OSGetTime replacement

**Cause (V).** P+'s `sy_core.rel` never writes a hook's code out of the data cache. Its
`_replaceFunc` (text+0xB34..0xC1C, disassembled with the REL's relocations):

```
li r3,0x18 ; bl __nw__FUl        ; Hook (0x18 bytes)
li r3,8    ; bl __nw__FUl        ; Trampoline
lwz r0,0(address) ; stw r0,0(tramp)            ; the original instruction
stw (b address+4),4(tramp) ; stw tramp,0(original)
stw (b replacement),0x10(hook)
bl OSReport                                    ; "[Syringe] Patching ..."
stw (b hook+0x10),0(address)
mr r3,address ; li r4,4 ; bl ICInvalidateRange ; the only cache call
```

The module calls ICInvalidateRange three times and DCFlushRange / DCStoreRange never. So the
trampoline, the Hook's branch and the patched target all sit in the write-back data cache, while
instruction fetches read memory. On its own that is a slow race the target nearly always wins late:
the target only goes live when its own line is evicted, normally after the trampoline's. Our
ThunkApi then calls `pointAtThunk`, which rewrites the target to branch straight to the thunk and
**flushes it** (DC + IC): the target is live at once while the trampoline is still only in the
cache. `hkGetTime` sends every caller but a stage module to the trampoline
(`ppstageclock_origGetTime`, `bctr`), and OSGetTime (`mftbu; mftb; mftbu; cmpw; bne; blr`) is
called continuously by the game's pad and monitor threads (`gfPadReadThread::run`,
`gfMonitorThread::run`) and by a dozen OS functions. The next call fetched the
trampoline's stale memory: an illegal instruction in thread or interrupt context, no exception
screen. Hooks 1-97 survived because their targets are first called seconds later, after eviction.
PPS1's own copy of the hook worked because it has no `pointAtThunk` (its target went live late).
Ruled out: `*original` set after the branch (sy_core stores it before patching); r12 and ctr in
the thunk (OSGetTime's callers treat r12 and ctr as volatile; BO's Dolphin loader uses the same
thunks).

**Fix (V).** Each DOL hook (`syInlineHook`, `sySimpleHook`, `syReplaceFunc`) now runs with
interrupts off (OSDisableInterrupts 0x801DCF10 / OSRestoreInterrupts 0x801DCF38), and after
sy_core returns flushes (DCFlushRange + ICInvalidateRange) the trampoline (`*original`, 8 bytes),
the block the target branches to (the Hook's branch word, or the InlineHook stub, 52 bytes), then
points the target at the thunk and flushes it last. The bisect skip of 0x801E1B34 and the
per-hook-call breadcrumbs are gone (the load-step breadcrumbs stay).

**Same race, not fixed: module hooks.** `sy*Rel` hooks are patched by sy_core when their module
loads (`doPatchesOnModule`), also unflushed; nothing of ours flushes them, so each goes live when
its target's line is evicted. A module function called within microseconds of its module's load
could run unhooked or hit a stale stub. Not seen: BO's 75 module hooks ran on the Wii through the
ONLINE page and WITH FRIENDS. A fix would record each `Rel` hook and flush its target, stub and
trampoline from a module-load callback registered after sy_core's (about 40 lines).

### The Network heap on the Wii (PPOnline now there: SOUND_KEEP = 1 MB)

Measured on the Wii (`ppo_loader.txt` kept in `E:\Project+\ppw_aside_20261220\logs_netheap\`):
Network heap largest free 1,324,896 at PPOnline's load, 986,112 after it (asks 338,741). Dolphin
with PPOnline in the Sound heap (`LOGS\ppo_stage3_rerun_20261220\wiitest.log`): Network used
0.54 MB on the menus (main module 230,417 + ppw_net's arena 68 KB + PPOnline's menu copies about
88 KB + the task 4,224 + about 175 KB not itemised), 0.80 MB with the session (272,880), largest
free block 485,408; at the match start PPS1's recording block (MAX_FRAMES * 8 + snapshots, about
223 KB) brings it to 262,144.

| On the Wii (I, from the figures above) | Bytes |
|---|---|
| Free after PPOnline (measured) | 986,112 |
| - network stand-ins | 33,632 |
| - main module (fix + bss + 0xCC; its 256 KB read buffer comes and goes while it links) | 230,417 |
| - menu use as on Dolphin (ppw_net, PPOnline's copies, task, the unitemised part) | ~336,000 |
| - session | 272,880 |
| **Left in a session** | **~113,000** before fragmentation |

So on the Wii: the costume scratch (447,402 bytes for the costumes in the Dolphin run) does not
fit and goes to FighterTechqniq or StageResoruce (`pps1_scratchAlloc`, logged "taken from ...");
PPS1's per-match recording block does not fit and the match is "not recorded" (logged); the HOME
Menu archive (about 971 KB) never fitted. Nothing else found allocating there in menus or matches
(the main module's only Network allocations are the session block and ppw_net's arena; PPS1's are
the recording block, the two loaders' read buffers and the stand-ins). The figures to check on the
next Wii run: the stand-ins' line in `ppo_loader.txt` and the session's "memory:" line.

### Dolphin tests for these (for the owner; not run here)

P+ Dolphin `D:\pplus-dolphin-321b\app`. Back up the two game INIs first.
1. **Crash 1 with the MMU on.** In `user\GameSettings\ID-Project+ Offline Launcher.ini` (and
   `ID-Project+ Netplay Launcher.ini` if that launcher is the one booted) change `[Core]`
   `MMU = False` to `MMU = True`. Boot with the new PPS1.rel: ONLINE -> WITH FRIENDS -> DIRECT 1V1
   must reach BO's CSS; then lock in, Unranked's waiting room, a game, the results and back. With
   the previous PPS1.rel (commit 452217d) the same path should stop on the game's exception screen
   at 0x801491E8, as the Wii did (if it does not, Dolphin's MMU mode is not catching it and test 2
   is the one to trust).
2. **The full list with the MMU off.** In `user\Config\Logger.ini` set `[Logs]` `MASTER = True`
   (keep `WriteToFile = True`), MMU back to False. Play the same path; every invalid access is
   logged as "Invalid read from 0x..., PC = 0x..." / "Invalid write to ...". With the new PPS1 the
   expected count is 0; any line left is a remaining Wii crash (send me the PCs).
3. **Crash 2 with the data cache emulated.** In `user\Config\Dolphin.ini` `[Core]` add
   `AccurateCPUCache = True` (Config > Advanced "Enable Write-Back Cache (slow)"; this Dolphin
   has the option). The previous PPS1.rel with the bisect skip removed should die at boot as the
   Wii did; the new one must boot to BO's ONLINE page. Expected, not certain: it depends on
   Dolphin's cache model fetching instructions from memory.
Revert the INIs afterwards.

## Real-Wii crash 3 (2026-12-21): the character select run without its start

The Wii (host, commit 552f5e4) booted, opened BO's Direct CSS, searched, connected to a P+ Dolphin
(local mm), both locked in (Wii P1 char 0x06 costume 1, Dolphin P2 0x0B Ness), the Wii picked stage
0x2E (Pokemon Stadium 2) and sent game 1's setup (`pps3_log.txt` 757187 ms, its last line), then
took an exception as the match began to load; the Dolphin waited for the host's match setup and
timed out. Card logs: copies in `C:\t\ppocrash\wii_matchload_logs\` (the card's own moved to
`E:\Project+\ppw_aside_20261220\logs_matchload\`); nothing in them reports an allocation failure.
Fixed in PPS1 (`s1/source/s1.cpp` `hookCssUnstarted`), built, **not yet run on a Wii or in Dolphin**.

### What faults (V)

The photo: SRR0 0x806BF3B8, DAR 0x1C. 0x806BF3B8 is sora_scene (module 1, resident; text at
0x806BB554 on every boot, the Dolphin log of the same run has its gfModule at 0x806BB480, text
0x806BB554) text+0x3E64, inside `fn_1_3E50` (text+0x3E50), a file loader's isReady:

```
806BF3A4  stwu r1,-0x10(r1)      ; the photo's first frame, 0x805B4E60
806BF3B4  mr   r31, r3
806BF3B8  lbz  r4, 0x1C(r3)      ; r3 = 0: DAR 0x1C
...       bl gfFileIOHandle::isReady, CXGetUncompressedSize, CXUncompressLZ, gfArchive::setFileImage
```

The stack, read as back chain / LR save (each LR is saved in the caller's frame, so a row's LR is a
return address inside the function that owns that row's frame; the first row's slot is stale):

| Frame | LR save | Whose |
|---|---|---|
| 0x805B4E60 | 0x8105DC28 | `fn_1_3E50`'s own frame; a stale word (0x8105xxxx is the Tmp heap, where sy_core keeps its Hook objects: 0x8105DBAC..0x81060B6C on Dolphin) |
| 0x805B4E70 | 0x817C7CC8 | AsyncRSP.rel (P+'s Syringe plugin by Sammi Husky, the CSS portraits; first of the plugins, text 0x817C7C2C) text+0x84: `bl 0x806BF3A4` with the caller's r3 |
| 0x805B4EA0 | 0x817C7D74 | AsyncRSP text+0x144, its stub `bl text+0x84; b 0x806C87BC`, entered from its sySimpleHookRel on sora_scene text+0xD264 (0x806C87B8, the `bl fn_1_3E50`); the frame is `fn_1_D240`'s |
| 0x805B4EB0 | 0x8002D27C | `gfSceneManager::process`, right after its `bctrl` to the current scene's process (vtable +0xC) |
| 0x805B4ED0 | 0x80017778 | `fn_80017618` (the frame) |
| 0x805B4EF0 | 0x8001735C | `fn_80016F8C` (the main loop) |

`fn_1_D240` is **scSelctCharacter::process** (vtable at sora_scene data+0x4378: start `fn_1_D0B4`,
process `fn_1_D240`, exit `fn_1_D56C`, setModule `fn_1_D040`, which names
sora_menu_sel_char/name/rule/sel_char_access.rel; the loaders read /menu2/sc_selcharacter.pac and
sc_selcharacter2.pac):

```
806C87A8  lwz  r4, 0x400(r3)     ; the CSS task (made once the files are in)
806C87AC  cmpwi r4, 0
806C87B0  bne  0x806C8878        ; the task's path
806C87B4  lwz  r3, 0x414(r3)     ; the sc_selcharacter.pac loader
806C87B8  bl   fn_1_3E50         ; (AsyncRSP's hook) isReady(loader)
```

start (`fn_1_D0B4`) makes the loader (`new(0x20, MenuResource)` -> +0x414; +0x418 in
InfoExtraResource; two gfArchives in MenuResource, one in InfoExtraResource); exit (`fn_1_D56C`)
exits the task and **stores 0 to +0x400, +0x414, +0x418** and the archives. The scene is one object
for the whole run, so a process run between two visits finds exactly that: no task, no loader.

### Why the process ran without the start (V)

`gfSceneManager::process` (0x8002D1A0):

```
8002D1DC  lwz r0,0x288(r3); cmpwi r0,0; bne 0x8002D268   ; 0: not started yet
8002D208  bl loadModule ... ; (vtable +8) start ; bl dumpList ; 0x288 = 1
8002D268  bctrl                                         ; process (vtable +0xC), every pass
8002D27C  lwz r0,0x288(r31); cmpwi r0,2; bne end         ; 2: exit requested
8002D298  bctrl                                         ; exit (vtable +0x10), changeNextScene
```

A scene whose +0x288 becomes 2 before its first pass skips loadModule and start, but its process
still runs once before its exit. PPOnline does that to the CSS: `OnlineMenu::tick` runs from its
`gfPadSystem::updateSystem` hook and goes by the scene manager's current scene's name alone
(`Online::currentSceneName`), and `tickConnected` leaves the CSS (`leaveCss(1)`: +0x284 = 1,
+0x288 = 2) as soon as SESSION is MATCH_READY for the locked game. After the picker's stage select
(Direct: `afterSelStage` -> `backToCss` -> scMemoryChange type 0xD -> the CSS) the host decided the
setup at the pick, so SESSION is MATCH_READY the moment the CSS becomes the current scene: the CSS
is left before it starts.

Dolphin shows it in every such game, without a crash. `gfSceneManager::process` dumps the heaps
(`dumpList`, the "MEM-1 LAYOUT" block) right after every start; every CSS entry has that dump after
"scMemoryChange -> scSelctCharacter" except this one, where "scSelctCharacter -> scMemoryChange"
follows at the same time stamp (this run's joiner, `D:\pplus-dolphin-321b\app\user\Logs\dolphin.log`
lines 1035-1036; the stage 3 rerun's host, `pps1_runs\ppo_stage3_rerun_20261220\wiitest.log` lines
1045-1046). The dump just before has MenuResource at 7.24 MB, 0 % used: not an allocation failure,
start never ran. On Dolphin with the MMU off the read of 0x1C gives 0, isReady says "not ready", the
process returns 0, exit finds nothing to free, and the sequence goes on to the match. A Wii's BATs
map nothing below 0x80000000: DSI. So this is another null access Dolphin swallows (as crash 1),
not a Wii heap problem, and it is deterministic: every Direct game whose stage pick leaves SESSION
ready before the CSS's first pass (always for a host that picks).

Ruled out: the heaps (the loader is in MenuResource, which was empty; the Network heap is not
involved), the costume scratch (no costume load had started; for these two fighters the Dolphin
logged 63,758 bytes, which fits the Wii's 262,144), PPS1's recording block (taken only once the
match runs), the stand-ins (sora_scene's CSS code does not use crash 1's objects), stage 0x2E (no
stage file is read before the match's memory change), and AsyncRSP itself (its replacement calls the
original isReady on the caller's r3 first; the stock code faults on the same instruction).

### Fix (V, PPS1, only with PPOnline loaded)

`sySimpleHookRel(0xD260, hookCssUnstarted, 1)`, on the `lwz r3,0x414(r3)` at 0x806C87B4: it does
that load; with a loader it goes on to 0x806C87B8 (AsyncRSP's hook, isReady) as before; with none it
goes to the process's own "not loaded yet" return (0x806C88E0: `lwz r31,0xC(r1); li r3,0;`
epilogue), which is what Dolphin's run did, after `pps1_noteCssUnstarted` counts it and OSReports
"[PPS1] the CSS was left before its start: its process skipped (N)". r12, ctr and cr0 are dead
there, and the skip path may clobber LR because the epilogue reloads it. The exit that follows is
unchanged (it tests every pointer). No P+ code (RSBE01/BOOST.GCT, `Source/`) and no PPOnline hook
(its sora_scene hooks: 0xECA4, 0xECB0, 0x36EA0-0x3B81C) is on 0xD25C-0xD268; AsyncRSP's sora_scene
hooks are 0xD0BC (CSS start) and 0xD264. The absolute addresses assume sora_scene at 0x806BB554, as
AsyncRSP (`bl 0x806BF3A4`) and PPOnline do.

Not done, on purpose: a guard in `gfSceneManager::process` for every scene left before its start
(three hooks to track "started"); only PPOnline's `leaveCss` writes +0x288 early, and only for the
CSS.

### The heaps in this run (measured from the card logs)

`ppo_loader.txt`: Sound heap largest free 776,320 at the plugin's load, Network 1,324,896; PPOnline
in the Network heap at 0x90F681E0 (986,112 left), the stand-ins at 0x90F5FE40 (952,448 left).
`pps3_log.txt`: the session's 272,880 bytes at 0x90E92F00, the largest free block 385,888 before and
262,144 after (exactly 0x40000, probably the main module's freed 256 KB read buffer). In the match
that block is the most the Network heap can give:
- the costume scratch, as large as the two costumes: 63,758 for Ness + Kirby (the Dolphin's log of
  this match) fits; larger pairs (447,402 for Link + Mario) go to FighterTechqniq (logged);
- PPS1's recording block, 30,000 x 8 + 250 x 112 = 268,000 bytes, does not fit by about 6 KB: such a
  match is "not recorded" (OSReport only; no hashes in `pps1_mNN.bin`). The session does not use it.

No budget change made: the Sound heap cannot take more on a Wii (776 KB free at the plugin's load,
then about 1 MB more used by the main menu; see SOUND_KEEP), and nothing that crashed needs room. To
get the Wii's matches recorded, the block could be sized to the free space or the stand-ins (33,632)
moved into the session block; owner's call.

### What the next Wii boot must show

The same path (Wii host, Direct, the Wii picks the stage): no exception screen after the pick; the
Dolphin does not time out; `pps3_log.txt` goes on past "game 1 setup" to the match's phases
(barrier, countdown, running) and the game ends normally on both. The skip itself is only an
OSReport (not on the card). On Dolphin with the new PPS1.rel the log must show "[PPS1] the CSS was
left before its start: its process skipped (1)" between "scMemoryChange -> scSelctCharacter" and
"scSelctCharacter -> scMemoryChange" after the stage pick, once per such game; with the previous
PPS1.rel and `MMU = True` (the "Dolphin tests" above) the same path should stop at 0x806BF3B8.

## P+'s salty runback (2026-12-21): ported, PC-tested, not yet run in Dolphin or on the Wii

**Baseline (V, real Wii host vs P+ Dolphin, the build before this):** L+R+A+Y+START from the
Wii's pause in Direct behaved as a plain quit: "bo_session: the match was quit at frame 658",
"session ended at game frame 426 (quit)", both back on the CSS. On BO's own PC-to-PC connection the
same input plays the same match again. Cause (V, by reading and by the PC test below failing
without the fix): PPOnline wrote the runback, but our backend never read it, so SESSION stayed
LOBBY for the next game and PPOnline's `afterMatch` went to the CSS.

### BO's flow (upstream at upstream.lock; V by reading)

1. **The rule** (`docs/game-code.md` 729-733, buttons 620): Unranked, Direct and a room's game
   without a set: a quit does not count, both back on the CSS; with L+R+Y held (the quit as
   L+R+A+Y+START; a Wii Remote: the quit's buttons and MINUS) the next game is the same match
   (players, stage, alternate stage) on every machine at once, and the game goes from the match
   straight into it without the CSS. P+'s own Code Menu runback stays off online
   (`online_menu.cpp` 1593-1650 `runbackOff`: it acted on the quitter's machine only).
2. **The game writes it** from the session's inputs, the same on both machines: SESSION `quitBy`
   (0x21D, the pauser's port + 1) and `quitRunback` (0x21E) (`ppom.h` 896-902, `GameBridge.h`
   58-70). Pause screen: `online_match.cpp` 1459-1467 `pauserRunback` (the pauser's pad in
   gfPadSystem's first array, `runbackButtons` 1384-1416: L+R+Y = 0x0860), 1504-1512 in the quit's
   frame, 1517-1523 up to 10 frames later while LOCAL says in-match (`RUNBACK_LATE_FRAMES`).
   Unranked's client pause (no pause screen): 1616-1690, the same bytes from the held buttons
   (1687). The game keeps its own copies (`s_matchQuitBy`, `s_matchQuitRunback`, 122-127) because
   the backend rewrites SESSION as soon as the session ends; `setupMatch` clears both (611-616, 733).
3. **Dolphin decides** (`GameplaySession.cpp` `EndRunning`): on the end reason "quit" it reads both
   bytes (`ReadSessionByte` 5278-5282) at 5672-5678; a quitter on a match port with quitRunback and a
   setup (`s.setup.game != 0`) keeps `runback = s.setup` (5691-5694; Ranked's `SetQuitLoses`
   instead makes it a lost game, 5679-5688, not in our scope); no winner, stage pickers unchanged.
   After `++match_index` (5816-5830): `runback->game = NextGame()`, `s.setup = *runback`,
   `NoteGameStage(stage)`, log "the last game again (runback)". **Nothing goes on the wire**: every
   machine sets it up itself ("the host's copy is then the same and is not taken again": the
   joiner's `HandleControl` takes a host setup only when `st->game == NextGame() && s.setup.game !=
   st->game`, 4020). New seeds as for any match (`MatchSeeds(session_seed, match_index)`, 1869).
4. **The game goes straight in** (`online_match.cpp` `afterMatch` 893-925): with its own quitBy and
   quitRunback set, SESSION state `SS_MATCH_READY` and `game == played + 1` (909) it calls
   `setupMatch` again (scratch[10] low byte 0x1B) instead of `backToCss`. Otherwise "<name> quit" on
   the CSS (`noteQuit`).

### What changed (ours)

- `online/match/bo_session.c` `end_running`: on "quit", reads SESSION 0x21D / 0x21E through
  `env.mem.r.session` (`session_byte`, as ReadSessionByte); logs "game N quit by Pn[ with L+R+Y
  (runback)]: the same match again | not counted"; after `++match_index`, a runback sets
  `setup.game = next_game`, `note_stage(stage)` and logs "game N+1 setup: the last game again
  (runback), stage 0x..". No winner, pickers kept, no wire message. `ppo_serve.c` is unchanged: it
  already writes SESSION in full once the session is out of the match phases, `state 2` (MATCH_READY)
  when `bo_session_lobby` has a setup for the next game, which is what `afterMatch` checks.
- The Unranked path is the same code: its client-pause quit sets the operator's quit bits (0x30)
  that `bo_quit_requested` reads, and the same SESSION bytes.
- The plain quit (no Y) is unchanged apart from the new log line.
- `bo_session.h` scope note updated.

### Tests (PC, `build_tests.cmd`, `C:\t\s2`)

`test_bo_session.cpp` `Runbacks()`: two of our sessions over the pretend network, the pretend game
doing what PPOnline does (operator quit bits and quitBy at the quit frame, quitRunback at the quit or
N frames later, afterMatch 17 passes after the session's end deciding from its own copies and the
lobby's next setup). Cases: Direct P1 L+R+A+Y+START then a plain quit by P2 in the runback game;
Unranked, P2's quit with Y 5 frames late; Direct with Y 10 frames late; plain L+R+A+START; L+R+Y
with no setup decided (not counted); quitBy on a port outside the match. Checked on both machines:
runback or CSS as BO decides, game 2's setup equal to game 1's (stage 0x03, alternate 0x40,
characters and costumes), nothing locked in for game 2, the same setup on host and joiner, match 1's
seeds (`bo_match_seeds(seed, 1)`), equal setup hashes, no winner, no leave, the log lines; after the
runback game's plain quit: game 3, nothing set up. Result: 1,966,090 and 1,966,041 checks in two runs (the count moves with the
wall-clock GekkoNet tests), 0 failed. With the
runback line disabled (mutation) the six runback checks per side fail as the owner saw on the Wii
(0 runbacks, back to the CSS). `ppoprobe` was not extended: it has no game memory and cannot end a
match, and the owner's mm and Dolphin were live on this PC during the work, so no probe ran
against them.

Builds: `sh s1/build.sh` (PPS1.rel unchanged by this), `sh online/wii/build.sh`
(`.build/wii/PPWNET_main.rel`, the one with the change), `sh online/ppo/build.sh clean` (PPOnline is
BO's, unchanged). Nothing was copied to an SD card or to the Dolphin's SD folder.

### Not verified

- Anything in Dolphin or on a Wii. Both machines need the new `PPWNET_main.rel`: with one old and
  one new, the new one goes into the runback match while the old one goes to the CSS, and the new
  one then waits at the match start (joiner: the host's init block; host: the barrier) until its 60 s
  timeout.
- That the Wii's PPOnline really writes quitRunback = 1 from the pause screen in our session (the
  pauser's pad in gfPadSystem's first array holding the session's L+R+Y). The new log line shows it:
  "quit by P1 with L+R+Y (runback)" on both machines, or only "quit by P1: not counted".
- PPS1 across a match-to-match change without the CSS (its arm at scMelee::start, the end at the
  first loop top outside scMelee, the recording block freed there) and the HUD's panels at the restart
  (`match_hud.cpp` 172-176 handles that in BO).
- Against BO's real Dolphin (rollback): BO sends nothing for a runback, so the protocol is the same;
  the match itself between our lockstep and BO's rollback is the open stage 4/5 question.

### Dolphin + Wii test steps

1. Put the new `.build/wii/PPWNET_main.rel` on both: the Wii's SD card and the P+ Dolphin's SD folder
   (`C:/t/pplus-dolphin/sdfolder/`), where the current one is; PPS1.rel and PPOnlineMain.rel stay.
2. Direct, Wii host vs Dolphin: lock in, pick a stage with an alternate (hold L or R on the pick),
   start game 1.
3. During game 1, pause on the Wii and hold L+R+A+Y, then START (or L+R+A+START and add Y within
   10 frames). Expect on both: the match ends with no GAME!, and the same match loads again at once
   (same characters, costumes, stage and alternate stage) with no CSS between; both logs show
   "bo_session: game 1 quit by P1 with L+R+Y (runback): the same match again", "game 2 setup: the
   last game again (runback), stage 0x..", then "match 1 RNG seeded (...)" with the same seeds on
   both, the barrier and the running match with no "differs" or desync.
4. In game 2, pause on the Dolphin and quit with L+R+A+START only: both back to the CSS, "game 2 quit
   by P2: not counted", the CSS's "<name> quit" line; then lock in and play game 3 to a game set
   (the game numbering goes on: 3).
5. Repeat step 3 from the Dolphin side (the joiner's pause), and once with a Wii Remote if used
   (B+1+2+PLUS with MINUS; GameCube controllers are the supported path).
6. Unranked (optional): there is no pause; any player holding L+R+A+Y+START during the match runs it
   back the same way, L+R+A+START sends both to the CSS.

## Real Wii vs P+ Dolphin, Direct (2026-12-21): passed (runback not run)

A real Wii (wiitest, WII#149, host) against P+ Dolphin 3.2.1b on MIRAIDON (pctest, PCT#273), local accounts + mm on the LAN, both with PPS1 c1f1571 + PPWNET_main.rel of c1f1571 (the Dolphin's PPS1 was the 552f5e4 build). Logs and the crash photos: `D:\pplus-sd-20261219\pps1_runs\wii_vs_dolphin_20261221\` (`wii/` the card's logs, `dolphin/pctest.log`, `wii_crash3_logs/`).

| Step | Result |
|---|---|
| Boot with PPOnline in the Network heap, its OSGetTime hook on | passed |
| ONLINE → WITH FRIENDS → DIRECT 1V1, code entry, search | passed |
| mm match, P2P (connected after 278 ms) | passed |
| The Wii's (host's) stage pick → match load (crash 3 before c1f1571) | passed |
| Game 1, stage 0x2E: overtime ×37 on a 0 % tie, then a hit → game set at frame 25894 on both, the Wii won | passed, checksums 25910 compared, none differ |
| Game 2, stage 0x01, game set at frame 19894 on both | passed, 19911 compared, none differ |
| Game 3, stage 0x05: pause, L+R+A+START → quit at frame 630, both on the CSS, connected | passed |
| Game 4, stage 0x0C: L+R+A+Y+START → a plain quit (the runback not ported yet then) | baseline for 9667202 |
| B on the Wii's CSS: the Dolphin "peer left", cleanup, back to code entry | passed |

The salty runback (9667202) was installed on both afterwards (PPWNET_main.rel 5e427c16…) but **not run**: the owner chose to assume it works and move on. Its first real test is still the steps in the section above.

Open from this run:
- **The Wii waited on the Dolphin**: game 1 376 waits (1189 ms in all, longest 730 ms), game 2 3188 waits (3745 ms, longest 5 ms); the Dolphin waited 5 and 1 times. Explained in "The Wii's waits" below: game 2's waits were never seen (0 frames lost), game 1's 730 ms was a stall of the Dolphin itself.
- **Peer frame advantage +128** (126..131): the log printed the signed value plus 128; the real values were -2..+2. Fixed in the log (see below).
- **No match recording on the Wii**: PPS1's block needs 268,000 bytes, the Network heap has 262,144 in one piece during a match.
- Ping 34–71 ms on the LAN (the Wii on Wi-Fi).

## The Wii's waits, and the +128 frame advantage (2026-12-21): analysed, logging added

The real-Wii run above (`D:\pplus-sd-20261219\pps1_runs\wii_vs_dolphin_20261221\`) against the two-Dolphin rerun (`...\ppo_stage3_rerun_20261220\`) as the baseline. Each machine logs its own clock: the Wii its timebase, the Dolphin the PC's clock in its log lines but the emulated clock inside the session (its `held`/`waited`/`gap` figures).

**What a player sees.** A wait at the loop top for the peer's input shows nothing as long as it ends before the frame's retrace; the game shows a frame twice only when a loop pass misses a retrace (PPS1's pacing then runs one step, so the game slows instead of skipping). Counting frames against the clock, from the start barrier to the game set (16.6834 ms a frame):

| Game | Wii: time, frames lost | Dolphin: time, frames lost | Waits (Wii / Dolphin) |
|---|---|---|---|
| 1 (25894 frames) | 432715 ms, +716 ms = 43 frames | 432732 ms, +733 ms = 44 frames | 376, longest 730 ms / 5, longest 56 ms |
| 2 (19894 frames) | 331904 ms, +5 ms = **0 frames** | 331940 ms, +41 ms (its start reference is the go message's arrival, not frame 0) | 3188, longest 5 ms / 1, 12 ms |
| 3 (630 frames) | +22 ms = 1 frame | +0 | 1, 18 ms / 0 |
| 4 (658 frames) | +18 ms = 1 frame | +1 ms | 2, longest 18 ms / 0 |

In every overtime window (600 frames: 36 in game 1, 26 in game 2) the Wii took 10009..10011 ms, which is 600 frames at 59.94 Hz with none lost; its longest gap between two polls in any running match was 17.3 ms.

1. **Game 2's 3188 waits were never seen.** 0 frames lost over 19894 frames. The Dolphin's input for a frame reached the Wii 0-5 ms after the Wii's loop top on 16% of frames, inside the frame's idle time. The cause is the lockstep budget, not the Wii being slow. With input delay 2, a frame's input has a 4-frame round trip (66.7 ms) to make. The round trip as the session sees it is 3 frames: the NetworkHealth ping read 50 ms (34 ms on the Dolphin in game 2). It is a whole number of frames because each side reads its socket at its loop top. The ping was the same 49-67 ms between two Dolphins on one PC, so this is the per-frame read and send structure plus the IOS socket path, not the Wi-Fi. That leaves about one frame of slack in all. How it is split depends on the phase of the two machines' retraces when the match starts. Neither side moves it afterwards: neither runs GekkoNet's time sync (both run `bo_lockstep`), and the Wii's and the PC's clocks agree to a few ppm (the log offset moved ≤ 2 ms over game 1's last 21600 frames). In game 2 the Dolphin got all the slack and the Wii none; in games 3 and 4 the Wii had some. The baseline shows the same pattern. In its second match one Dolphin waited 255 times (55 ms, longest 1 ms) and the other once, and the one with 255 waits lost 0 frames (2235 frames in 37287 ms). A whole-frame time sync cannot balance a one-frame total. A Wii side with less slack costs nothing until the Wi-Fi jitters by more than the frame's idle time; then both players see a frame twice.
2. **Game 1's 730 ms stall was the Dolphin stopping, not the Wii or the Wi-Fi.** At the Wii's frame ~450 (game frame 570), 8.2 s into the match, the Wii held 730 ms in its wait loop (1425 polls of 0.5 ms), so the Wii itself was running. In the same window the Dolphin counted no wait: its longest in the whole match was 56 ms in emulated time, and its longest gap between polls was 16.9 ms. Yet the Dolphin's PC clock lost 733 ms over the match, the same as the Wii's (both machines' clocks lost about 717 ms by frame 3695). If the Dolphin had kept emulating, it could have run at most 2 frames past the Wii (the input delay) and then waited for the Wii's next input, which would have counted as about 700 ms of waiting. So for those 730 ms the emulated game did not run at all: the Dolphin process itself stalled. The input counts agree. The Wii's 18 input repeats in game 1 equal 730 ms / 40 ms (GekkoNet's resend interval) and all came from that one hold. The Dolphin received 25930 input messages, the Wii's sends with their repeats included. The Wii received 25912 of the Dolphin's 25914. The Dolphin's log has no line between 17:10.021 and 18:12. A shader compile on the first use of an effect is the usual cause: this Dolphin's `GFX.ini` is empty, so shaders compile synchronously by default, and `Dolphin.ini` has `CPUThread = False`. That cause is likely, not proven. Nothing in our code can prevent it. In Dolphin, Graphics > Shader Compilation can be set to "Hybrid Ubershaders" or "Asynchronous", with "Compile Shaders Before Starting" on. That is the owner's call on the test Dolphin.
3. **The +128 was the log, not lag.** `bo_lockstep` keeps the peer's frame advantage as GekkoNet sends it: a signed byte, `frame - newest peer frame held + delay`. The summary line printed `adv + 128` as unsigned with "(+128)" after it, so 126..130 means -2..+2 frames. Those values are normal for delay 2. Fixed: printed signed, with the mean.
4. **SD logging does not block a match.** Every card write is gated off during a match. `session.cpp` maybeWriteLog skips scMelee, the scene change into it and the waiting room. `netprobe.cpp` and `ppo_backend.cpp` write only when not `scMelee`. PPS1's files are written at the match's end or outside `scMelee`. During a match `logLine` copies into a 64 KB buffer and calls OSReport, and game 2 lost 0 frames with 27 overtime lines in it.

**What changed** (`online/match/bo_session.c`, `bo_session.h`, `bo_lockstep.c/.h`, `online/wii/session.cpp`). This is log only; the session's behaviour is unchanged.
- The running-match summary no longer prints the frame advantage. Two lines follow it:
  `bo_session: frames shown twice or more N (loop passes over 1.5 frames M, longest pass X ms); waits up to 2 ms a, 8 ms b, 1 frame c, 2 frames d, longer e`
  `bo_session: the peer's input when a frame ran: none spare x, 1 frame spare y, 2 or more z; the peer's frame advantage -2..+2, mean +0.41 over n acks`
  A loop pass is timed from the first `running()` call of a frame (its loop top) to the next one, so it includes the wait and the game's own work. On a Wii a pass over 1.5 frames is a missed retrace, a frame shown twice. On a Dolphin the pass is in emulated time, so a stall of the emulator itself (game 1) shows only in the Wii's line. "Spare" counts the peer frames held beyond the one being run: the side with only "none spare" is the side without slack.
- `session.cpp` logs every running-match hold of 2 frames or more (it was 100 ms or more), up to 40 a match, in memory only. That would have shown the Dolphin's 56 ms wait in game 1.
- PC test `TimingLogged` (`online/match/test/test_bo_session.cpp`): a match without a stall loses 0 frames; with a 300 ms stall on the joiner, the host logs one wait longer than 2 frames and both sides log 12-24 frames lost; the advantage prints signed, never "+128". Results: `build_tests.cmd` with output in `C:\t\s2`, about 1,966,200 checks a run. With the final code, 3 of 4 runs had 0 failures. The fourth failed one check, `test_lockstep.cpp:493` "Dolphin saw our Disconnect: 0", which does not involve this change (it also failed in one of the two runs before the test's limits were set). That test runs on real time with 5% loss, and the single Disconnect message can be lost. This is the first record of that flake.
- All three builds are clean: `s1/build.sh`, `online/wii/build.sh` (its one warning, `ppw_net_wii.c` `start_thread`, was there before) and `online/ppo/build.sh`. Only PPWNET_main.rel changed; PPS1.rel is unchanged.

**The next Wii run must show**, on both logs, after each running match's summary:
- the frames-shown-twice line. On the Wii, N is the number of frames the players saw twice. If N > 0 with no hold logged on the Wii, the Wii's own frame work missed the retrace.
- the spare line, which shows which side has no slack in that game.
- any "held the game ... from running to running" line of 34 ms or more, with its time and game frame, on both machines.

With those, a hitch can be placed on the Wii, the Dolphin or the network. If a later run shows frames lost on the Wii from many short waits (not one long hold), the fix to weigh is input delay 3, which adds a frame of slack.

## Against Brawl Online's real client: where to meet, compatibility, first test (2026-12-21): planned

Until now every Peak+ match had our code on both ends: BO's PPOnline plugin is unmodified, but the session under it (`online/match/bo_session.c`, `bo_lockstep.c`) is ours on the Wii and on the P+ Dolphin. The wire format was tested only against BO's source compiled on the PC (`online/match/test`: upstream GekkoNet, `PeerData.cpp`, and functions copied out of `GameplaySession.cpp`). This section is the plan for the first match against BO's own Dolphin. Nothing below was run: no Dolphin was launched, no BO server was contacted.

Versions. The owner's install is launcher 0.2.64 (`%APPDATA%\Brawl Online\logs\main.log`: updated 0.2.63 → 0.2.64 on 2026-12-20; `netplay\Dolphin.exe` contains "0.2.64"; sha256 starts 0FA787A716F2C20E), built from BO commit 76cd2fd (2026-12-20 05:27). Our checkout `upstream/brawlonline.net` is 9e3d7a6. The local mm/accounts in `.build/server-target/release` were built from it. The game-facing code is identical between the two: `git diff 9e3d7a6 76cd2fd` (clone in `C:\t\bo-latest`) is empty for `core/src/Rollback`, `core/include/BrawlOnline/Rollback`, `dolphin/Source/Core/Core/Brawlback` and `GameBuild.*`; `NETCODE_VERSION` is 2 in both (`core/include/BrawlOnline/Engine.h:61`). The rest of the diff is Ranked UI: rank badges, `proto.rs` `Rank.index` (`#[serde(default)]`, optional), Spectate and mods lobbies.

### 1. Where the two clients can meet

**(a) BO's Dolphin on our local servers: recommended.** BO's Dolphin reads every server address from its config. `core/src/Config/OnlineSettings.cpp:28-34` defines `[Online] MatchmakingHost` (default `mm.brawlonline.net`), `MatchmakingPort` (43113), `AccountsUrl` (`https://brawlonline.net`), `UseDevServer`/`DevAccountsUrl`, and `IPv6`. IPv6 is the only place a second host is derived, and only from the default name (`:98-99`, `mm6.brawlonline.net`). Accounts HTTP (`User.cpp:150-171`, `GET <AccountsUrl>/user/<uid>`) and the game reports (`Ranked.cpp:140-146`, `/v1/ranked/report-game` at `:611`, `/v1/ranked/report-leave` at `:357`; Direct games are reported too, "Ranked: reporting the games of mode.direct-…" in the owner's own log) all go to `GetAccountsUrl()`. Each of these can be set for one run on Dolphin's command line, `-C Dolphin.Online.<Key>=<value>`, which is exactly how the launcher passes its own settings (`launcher/src-tauri/crates/dolphin_base/src/netplay_args.rs:33-65`). Nothing else in the core names a BO host (`grep brawlonline.net core/src core/include dolphin/Source/Core` finds only those defaults).

Protocol on this path:
- mm: BO's Dolphin sends `appVersion` 0.2.64, `platform` "win", `engine` "dolphin", `netcode` 2, and `game` = "Project+:<hash>" (`Matchmaking.cpp:960-1010`). Our local mm has no update feed (`.build/run/.env`: no MM feed or minimum version), so it refuses neither side (`server/crates/mm/src/engine.rs:1338-1353`). It pairs equal netcodes (2 = 2), and resolves "Project+:*" and our empty `game` to the same build, P+ (`games.rs:345-394`). The 0.2.64 ticket's new fields are serde-optional, so the 9e3d7a6 mm reads them.
- Auth: a local account. BO's Dolphin takes `User/Online/user.json` (uid, playKey, connectCode, displayName); mm checks uid/playKey against the local database. No TLS: mm is ENet over UDP, and the accounts URL is plain `http://127.0.0.1:8080` (`ACCOUNTS_LISTEN`).
- The launcher is not used. A fresh launcher profile fetches P+ builds, catalogs and badges from brawlonline.net. The launcher's own test mode (`PPO_TEST_MODE=1` with `PPO_USER_DATA_DIR`, `PPO_MM_HOST`, `PPO_ACCOUNTS_URL`, ...; `launcher/src-tauri/crates/common/src/test_mode.rs`, `accounts/src/config.rs`) is the fallback if Dolphin will not run without it.

**(b) Our client on BO's production servers: not yet, and only with BO's owners.**
- **Version policy refuses us today.** For an engine or platform without a feed entry, mm holds a client to the oldest feed at or above its own `appVersion` (`server/crates/mm/src/versions.rs:160-182`). Our default 0.1.0 (`online/ppo_serve.c:263`) would be refused as outdated. Sending the current release number (0.2.64) passes until the next release, and a number above every feed passes forever ("a development build has nothing to meet", same lines). Both amount to a version claim, so it needs BO's owners to agree. Better: a `wii` feed entry, or a minimum version they set for `engine` "wii". `engine` and `platform` "wii" are accepted as names (`common/src/client_engine.rs:40-52`).
- **Accounts.** Each side needs a BO account. The owner has one for his BO Dolphin. The Wii needs a second one, created by the owner on brawlonline.net (agents do not create accounts). Its user.json fields go into the Wii's `/Project+/ppw_net.json`, with `server` set to `mm.brawlonline.net`.
- **Effects on real players and data.** Direct pairs only the two typed codes (`engine.rs:2437`, `decode_search_code`), so no stranger is matched. However, the BO side reports every Direct game to accounts (match history), and with `StreamGames` on it offers each game to spectators through mm. Set `StreamGames=False` on the BO side. Never search Unranked from the Wii on production until BO's owners agree, because Unranked would match real players against a client that is not theirs.
- **Wii specifics on production.** mm sees the Wii's public address. P2P then needs UDP hole punching between the two networks. Untested: every run so far was on one LAN.

**Recommendation: (a) first, (b) after (a) and the Wii step pass.** (a) needs nothing from anyone, is reversible, and never touches production. The owner decides on and arranges the (b) items (the `wii` version policy, the second account, a heads-up to BO's owners before Peak+ shows up in their match data). They are listed in docs/MATCH_PLAN.md S5.

### 2. Compatibility, end to end: the risks

| # | Area | Mismatch or unknown | Severity | Fix or test |
|---|---|---|---|---|
| 1 | Time sync | Our state always sent `"behind": false` (memset in `send_state`). BO follows a slow peer's speed only while that peer says behind (`GameplaySession.cpp:7418-7423` `PeerBehind`, `:7443`). With false, a Wii that cannot keep 60 fps leaves BO running ahead up to its prediction window, rolling back deeply on every frame. (A peer that omits the key is followed on the gap alone, the bug #101 behaviour.) | medium | **Fixed** (below): `behind` is computed as upstream does, from our own late loop passes. |
| 2 | Lockstep vs rollback | We run `bo_lockstep`: no rollback, no time sync, wait for the peer's input. BO runs GekkoNet rollback with speed control (0.995-1.01), catch-up frames and live input-delay changes (`:4800-4835`: "Only this player's own inputs are delayed, so the others need not know"). It was tested only against GekkoNet source in `test_lockstep.cpp`/`test_gekko.cpp`. | high until run | First test: both sides' net-stats lines, no stall, and the Wii's waits. BO's rollback depth and "frames ahead" are in its `gprb net:` lines. |
| 3 | Setup key at the start barrier | The key hashes the P+ Code Menu value lines. BO loads `pf/menu3/dnet.cmnu`; our Wii loads `data.cmnu`. Parsed here: both have the same 81 value lines, and the only difference is Autosave Replays (default 0 vs 1), which PPOnline's `codeMenuOff` forces to 0 before every online match (`online_menu.cpp:1250-1262`). Our hash is checked against upstream `SetupKey` only on test images. | medium | First test. BO logs "setup differs" with both keys at the barrier, and the match does not start. |
| 4 | Sync block and task relink (Wii as host) | Our Wii's sync block has been applied only by our P+ Dolphin's port. BO's real `ApplySyncBlock` has never read one from us. | medium | First test with ours as host and BO as joiner. BO logs "joiner applied the host's sync block (task lists relinked: N)". Then the reverse roles. |
| 5 | Memory layout | BO loads its full PPOnline.rel (590,120 bytes, sha256 d80a74ee…, identical on its card and in `resources/plugins`). We load our P+-only build (365,368 bytes) into the Network heap. If any simulated value depends on an address (section 3.6), the two would desync. | medium | The checksums from frame 120. A desync shows as BO's "desync" line or our checksum mismatch within the first game. |
| 6 | PPOnline build | BO 76cd2fd full (all game variants) vs ours 9e3d7a6 with the nine `PPON_*` switches at 0. Both detect the game at runtime, so the variant code should be inert on P+. 9e3d7a6→76cd2fd changed only Ranked UI. | low | Same checksums. Building ours at 76cd2fd needs `rank_badge_art.h`, which `online/ppo/build.sh` does not generate (upstream's `game-code/build.sh` runs `fetch_badges.sh`, which contacts brawlonline.net, then `tools/gamecode/rank_badge_art.py`, which writes placeholders offline). Done 2026-12-21: `upstream.lock` is back at 9e3d7a6 (the checkout), and `online/ppo/build.sh` runs `rank_badge_art.py` offline when the upstream has it. |
| 7 | Codesets | BO: NETPLAY.GCT + NETBOOST.GCT. Wii: RSBE01.GCT + BOOST.GCT (BO's card says its codes "malfunction on Wii consoles"). NETBOOST vs BOOST differs only in Net-StageFiles (`/sound/netplaylist/`; all 154 files byte-identical to `tracklist/`), Net-Random (random stage default, no SD write) and Netplay.asm vs Console.asm (v-sync call moved, prize screen skipped, 480p pixel fix). None of these touches fighters or the RNG as far as read. The P+ assets are v3.2.1 on all cards: 3704 files in common, and only RSBE01.GCT/.txt differ ("Skip strap screen"). | low | Checksums. |
| 8 | Countdown input | We send `cdl` 0 (no live countdown buttons). BO takes the countdown buttons live from game frame 7. | low | Hold a button through the countdown and check that both sides' first-frame pads agree (no checksum mismatch at 120-130). |
| 9 | FixLightPresses | Not ported (`GameplayRollback.cpp:1430`). On BO it re-maps P+'s light-trigger presses for a controller that plays another port's layout. Applied before sending, so it cannot desync, but on the Wii a P2 on controller port 1 gets P1's light-press layout. | low | Note it. Play the Wii on the controller port that matches its in-game port. |
| 10 | Input suggestions | BO sends `'S'` suggestion datagrams only to peers whose state has `"sg": 1` (`:3243`, `:2100-2106`). We never send it. | none | none |
| 11 | Screen / aspect | BO pins SYSCONF 16:9 (`-C SYSCONF.IPL.AR=True`) and the game's screen byte. The Wii pins the byte (`cfg.pin_screen = 1`, `online/wii/session.cpp:569`); the Wii's own setting must be 16:9; our P+ Dolphin Config > Wii > 16:9. | medium if wrong (screen-KO desync, prod 2026-10-12) | Check before the test. |
| 12 | Engine | The owner's launcher is set to `playProjectPlusWith: emissary` (WiiCompiled v0.7.33, +1 input delay). The Dolphin engine is the first target. | low | After Dolphin passes, one run with Emissary through the launcher's test mode. |
| 13 | Auto-update | The launcher updates itself when idle. A new release can change the netcode (MATCH_PLAN asks BO's owners for a heads-up). | medium over time | Record the Dolphin.exe hash at each test (`PREPARED.txt`). Re-run the PC tests against a new upstream before any Wii run. |
| 14 | Quit, runback, leave | Ported from the same `EndRunning`/leave code and run between our two clients. The salty runback has never run on hardware. | medium | Step 6 below. |

### 3. The first test: our P+ Dolphin against BO's real Dolphin on MIRAIDON

Prepared already: `C:\t\bo-dolphin` (from `tools/bo_real_dolphin.ps1 -Prepare`). It holds copies of BO's `User\Config`, `Launcher` (the netplay launcher DOL, sha256 74a0decf…), `GameSettings` and the Wii NAND, plus `sd.raw` (a 2 GB copy of BO's card) and the LOCAL `pctest` account as `User\Online\user.json`. The owner's real BO profile and account are not used or changed.

1. Build what will run: `sh online/ppo/build.sh`, `sh s1/build.sh`, `sh online/wii/build.sh`. Copy `.build/wii/PPWNET_main.rel` and the other two files to our P+ Dolphin's SD folder (`C:\t\pplus-dolphin\sdfolder\Project+\pf\...` as in stage 2, then Convert Folder to File if the Dolphin uses `sd.raw`).
2. Point our P+ Dolphin at the `wiitest` account and load PPOnline: `powershell -File tools\bo_real_dolphin.ps1 -PplusSd C:\t\pplus-dolphin\sdfolder`. This keeps the old `ppw_net.json` as `ppw_net.json.before-bo-<time>`, writes wiitest's account with server 127.0.0.1, and moves `PPOnlineMain.rel` back from `pf/ppwnet_aside` to `pf/ppwnet`. Set Config > Wii > Aspect Ratio 16:9.
3. Start the local servers from `.build/run`: Postgres `ppserver-postgres-1` up, then `accounts.exe` and `mm.exe` (S4_WII_TEST.md step 1; note both PIDs and stop them by PID at the end). Check `http://127.0.0.1:43181/status`.
4. Start BO's Dolphin: `powershell -File tools\bo_real_dolphin.ps1 -Launch`. Without `-Launch` it prints the command line. Its online settings, on Dolphin's command-line layer and not saved: mm 127.0.0.1:43113, accounts `http://127.0.0.1:8080`, IPv6 off, StreamGames off, SaveReplays off. Start our P+ Dolphin (`D:\pplus-dolphin-321b\app`). With two Dolphins on one PC, give each its own controller (Background Input off).
5. On both: ONLINE → WITH FRIENDS → DIRECT 1V1. On BO's type `WII#149`, on ours type `PCT#273`. Lock in and play game 1 to a game set and game 2 to a game set. mm decides who hosts; play two more games with the roles the other way (back out and search again until mm swaps them, or note that it did not).
6. Then quit (pause, L+R+A+START), the salty runback (L+R+A+Y+START), and B on the CSS (leave), once from each side.

Read on BO's side, `C:\t\bo-dolphin\User\Logs\dolphin.log`:
- `[Matchmaking]` ticket and match lines, `GameBuild key Project+:…`
- `gprb: input delay N (...)`, `gprb: at the barrier …`, any `setup differs` (risk 3: both keys are printed), `match RNG seeded`
- `joiner applied the host's sync block (task lists relinked: N)` when BO is the joiner (risk 4)
- `gprb net: frames … rollbacks … frames ahead … speed …` every window (risk 2): rollbacks should be shallow, frames ahead about 0-2
- `following the peer's speed` (only after a real slowdown; see risk 1), any `desync`, the game set and the leave lines

Read on ours, the P+ Dolphin's `User\Logs\dolphin.log` and the SD's `ppo_log.txt` / `ppw_net_log.txt`:
- `request … mmState 4 CONNECTION_SUCCESS`, the barrier and setup hash lines
- `bo_session: the running match: …` with `checksums compared N`. A mismatch line means a desync (risks 5-7).
- `frames shown twice or more …; passes late on our own N, not behind|saying behind` (risk 1)
- `the peer's input when a frame ran: … the peer's frame advantage a..b, mean m`

Pass: both games reach game set on both machines with the same winner, our checksums compared with none differing, BO with no desync and no "setup differs", and quit, runback and leave behave as between our clients.

### 4. Then the Wii

The same setup, with the real Wii in place of our P+ Dolphin: the Wii is `wiitest` (its card's `ppw_net.json` already holds that account; `server` is the PC's LAN address, so check the PC's address first because DHCP moves it). Only BO's Dolphin runs on the PC, as `pctest`. Steps 3-6 above with `PCT#273` typed on the Wii and `WII#149` on BO's. The Wii's logs: `/Project+/ppw_net_log.txt`, `ppo_log.txt`, `pps3_log.txt` on its card. Extra things to read on the Wii run: whether BO's Dolphin ever logs "following the peer's speed" while the Wii says behind, and the Wii's frames-shown-twice line against BO's "frames ahead".

### What changed (2026-12-21)

- `online/match/bo_session.c`, `bo_session.h`: our state's `behind` is upstream's own test (`UpdatePeerFollow`, GS:7425-7443). Every 30 frames after frame 120, `behind` is true when more than half of the interval's loop passes ran over one frame + 2 ms (LATE_MS, GS:6305) without a wait for the peer of over 2 ms in them. Upstream counts late frames without a rollback before them; a wait is the lockstep equivalent, since it is the link's lateness and not this machine's. It is cleared at the match's start and end (GS:5130, 5611) and sent in every state message (GS:3279). The running-match timing line now ends `; passes late on our own N, not behind` (or `saying behind`). On a Dolphin, passes are timed in emulated time, so a P+ Dolphin never says behind. That matches its real case: it runs at full speed.
- `online/match/test/test_bo_session.cpp` `SaysBehind`, `test_game.h` (a side's pass length, and a count of sent states saying behind): both at 60 fps, no one says behind; a joiner at 40 fps says it (599 late passes, 25 states sent), while the host it holds back never does. Results: `build_tests.cmd` (output `C:\t\s2`), 1,966,230 checks, 0 failed. `sh online/wii/build.sh` (only the old `start_thread` warning), `sh s1/build.sh` and `sh online/ppo/build.sh clean` are clean. PPOnlineMain.rel is unchanged at 365,368 bytes; PPWNET_main.rel is 229,808 bytes.
- `tools/bo_real_dolphin.ps1`: prepares and starts BO's Dolphin on the local servers, and points our P+ Dolphin's SD at wiitest (section 3).

## First match against Brawl Online's real client (2026-12-21): passed

BO's own netplay Dolphin (the installed 0.2.64, `tools/bo_real_dolphin.ps1` copy in `C:\t\bo-dolphin`, launched without the launcher, `-C` overrides to our local mm 127.0.0.1:43113 and accounts :8080, plus `-C Dolphin.Core.SIDevice0=6`: the copied config reads a GameCube adapter on port 1, so keyboard input needs the standard controller) as pctest (PCT#273), against our P+ Dolphin 3.2.1b with PPOnline + PPWNET_main.rel of 5a1ee11 as wiitest (WII#149, host/P1), both 16:9. Logs: `D:\pplus-sd-20261219\pps1_runs\ours_vs_bo_real_20261221\`.

| Step | BO's real client | Ours |
|---|---|---|
| Login, PPOnline (BO's full 590,120-byte build) | logged in as pctest via our accounts | — |
| Direct: code entry, mm, P2P → stage select | yes | yes |
| Setup key at the barrier | accepted (no "setup differs") | setup e8ab17a1… |
| Game 1, Final Destination, Mario vs Fox, a hit → game set | "session ended at game frame 3820 (game set), 0 rollbacks, 0 desyncs"; 60 fps, speed 1.0, ping ~20 ms, input mismatch 0 | game set, 3704 checksums compared, none differ; 0 waits, 0 frames shown late; spare 1 frame on 3545 of 3713 frames |
| Game 2, Wario Land: BO pauses, L+R+A+Y+START | "game 2 quit by P2 with L+R+Y (runback): the same match again", "game 3 setup: the last game again (runback), stage 0x1c" | the same two lines; 3481 checksums, none differ; match 2 seeded, straight into it |
| Game 3 (the runback): we pause, L+R+A+START | "game 3 quit by P1: not counted", 0 desyncs | quit, back to the CSS |
| We leave with B | "P1 left the session (peer left)", cleanup, back to code entry | back to WITH FRIENDS |

So our lockstep side and BO's rollback side play in sync: BO saw no rollbacks at all (our inputs always arrived in time on the LAN), and its speed control stayed at 1.0.

Not covered yet: our side as joiner (we were host every game), a runback started from our side against BO, Unranked, BO's Emissary engine, the real Wii in our Dolphin's place, real internet (non-LAN) latency where BO will roll back.

## The real Wii against Brawl Online's real client (2026-12-21): first game passed

On the LAN, against our copy of BO's servers (`mm.exe`, `accounts.exe`, 1-minute rulesets). The Wii
(wiitest, Fox, P1, Wi-Fi) ran PPS1 f71d2524 (record mode only when asked), PPWNET_main.rel 325627ac
(with the `behind` flag) and PPOnlineMain.rel 862aa8ed. BO's own netplay Dolphin 0.2.64 (pctest,
Fox, P2) was started with `tools/bo_real_dolphin.ps1 -Launch`, which now sets port 1 to the
keyboard (`Dolphin.Core.SIDevice0=6`).

- Direct: the Wii searched for the BO player's code, BO typed the Wii's (BO's keypad shows the last
  code as a grey suggestion only; it has to be typed again), matched at once.
- "Everyone picks at once" stage select, Sky Sanctuary Zone, one 1-minute game to game set.
- BO's log: game set at frame 3820, **0 desyncs**, 59.8 frames a second, 0% late frames, input
  mismatch 0, 254 rollbacks (6.8%, BO predicting the Wii's input over Wi-Fi; max depth 6).
- The Wii's own logs were not read (the card stayed in the Wii). BO's log and mm's are archived
  outside the repo (`wii_vs_bo_real_20261221`).

Not run against BO's real client from the Wii yet: a runback, a pause quit, leaving, the Wii as
joiner, Unranked, the internet, BO's production servers.

## First internet game: the real Wii against a Brawl Online player on Brawl Online's servers (2026-12-21): passed

The owner's Wii, with the owner's real Brawl Online account installed by `tools/install_account.ps1`,
played a Brawl Online player (BO's own Dolphin, launcher 0.2.64) on another home network, through
Brawl Online's production matchmaking (`mm.brawlonline.net`). Same Peak+ build as the LAN game
above. The card's `ppw_net.json` carried `"appVersion": "0.2.64"` (BO's current release, the one the
Wii was tested against on the LAN); the Wii still names itself platform and engine `wii`. The owner
approved that setting for this test. Players' names, codes and addresses are kept out of this file.

From the Wii's logs (`ppo_log.txt`, `pps3_log.txt`; archived outside the repo as
`wii_vs_bo_internet_20261221`):

- **DNS on a real Wii works**: the first test with a host name instead of an address.
- **mm accepted the Wii** and matched the Direct search. A half-typed code was answered "Invalid
  connect code" on the CSS's error line, as on BO's Dolphin.
- **NAT**: P2P connected to the peer's public address after 84 ms (both players behind home routers).
- **The Wii as joiner (P2)**, the first time against BO's client.
- **Game 1**: quit from the Wii with L+R+A+Y+START, logged "game 1 quit by P2 with L+R+Y (runback):
  the same match again"; 1,472 checksums compared, none differ; waited for the peer 85 times,
  52 ms in all (longest 24 ms); ping 50 ms.
- **Game 2 (the runback)**: same stage, game set at frame 3684; 3,684 checksums compared, none
  differ; 6 waits of 1 ms; ping 50 ms; nothing late on our side, not behind.
- **Leaving**: the peer left the session about 30 s later; the Wii cleaned up and went idle.
- No crash, no desync, no socket errors (`recv errors 0`, `fast sends ... errors 0`).

Not run yet: the Wii as host over the internet, Unranked, more than two games, other routers (a
strict NAT pair), BO's next release (the Wii will be refused until it claims that version).
