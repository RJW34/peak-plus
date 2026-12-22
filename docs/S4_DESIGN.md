# S4 design: the running match

Stage S4 of [MATCH_PLAN.md](MATCH_PLAN.md). S3 brought the Wii and a P+ Dolphin to the same frame
120 with the same game state. S4 plays the match from there: each machine sends its controller
every frame, and both run the same inputs.

## The Wii plays lockstep, Dolphin rolls back

A Wii can't save and reload the game state quickly enough to roll back (MATCH_PLAN.md, "Why the Wii
can't roll back"). It plays as a GekkoNet peer with no prediction: before each frame it waits for the
remote input for that frame. The Dolphin side is unchanged Brawl Online: GekkoNet with prediction,
rolling back when our input arrives late.

Nothing on the wire says "lockstep". The Wii sends the same messages a GekkoNet peer sends, in the
same layout, so the Dolphin can't tell the difference.

GekkoNet's time sync settles the Wii k = dW − dD frames behind the Dolphin, where dW and dD are the
two input delays. The Wii never waits if dW covers the one-way latency plus jitter. On a LAN, 2
frames (33 ms) is plenty. Over the internet the delay has to grow with the ping (the 45 ms test
below needed 4).

## What is mirrored from GekkoNet (online/match/bo_lockstep.c)

| Message | What we do |
|---|---|
| Inputs | Every unacked local input, up to 16 frames per message, delta+RLE packed as GekkoNet packs them. With nothing new, resend after 40 ms. |
| InputAck | ack = the newest contiguous remote frame; advantage = frame − remote_have + delay, which drives the Dolphin's time sync. |
| SessionHealth | Our checksum for each frame after it has run. Dolphin compares once its own confirmed frame reaches it (it keeps 100 frames). We compare theirs against ours as either arrives. |
| NetworkHealth | Echo the peer's pings; our own ping every 500 ms. |
| Disconnect (type 8) | Sent at the end; received as the peer leaving. |

The local delay fills frames 0..d−1 with zero input. Each later loop top adds our input for frame +
delay. GekkoNet frame f is game frame 120 + f. The checksum of frame f − 1 is taken at frame f's
loop top (`bo_frame_checksum`, a port of upstream FrameChecksum: CRC32 over the frame counter, the
three RNG words and 4 ports × 6 fighter fields).

## The match end (online/match/bo_session.c)

- The game set is detected as upstream does it (GameplaySession.cpp:9702-9779, sudden death
  included). The session ends at game set + 19 frames.
- Past the game set, a missing remote input means "repeat the last one" rather than waiting.
- After the end, every port's pad is zeroed except our own live controller in our port
  (upstream PadsKeepLocalAfterEnd). The recordings differ from there on by design: each machine
  drives only its own controller through the results screen.

## Desync and drops

- On a checksum mismatch: log it, send `{"t":"desync","v":1,"m":match,"f":frame}` 3 times, keep
  playing. Upstream does the same; ending a match over a desync is a later choice.
- No datagram from the peer for the timeout (S3's silence rule), or a Disconnect: the session ends,
  and the game goes on with local input only.
- A stall on our own side longer than 1 s (a slow file load) resets the silence clock, so we don't
  drop a peer for our own pause.

## The Wii glue

- `PPW_API_VERSION` 2: PPS1 gives the module `localPad(pad, slot, out)`. PPS1's pad thread copies
  PAD_STATUS for the 8 ports under a seqlock *before* it writes the game's pads. The copy is what
  the hardware read, not our own writes. `pad < 0` gives PPS1's generated test input for that
  slot instead.
- Session config: `"delay"` (default 2, at most 9) and `"testInput"` (play the generated input
  instead of the controller, so a round can run without anyone holding one).
- While running, the wait loop drains the network in 0.5 ms windows and logs only waits of
  100 ms or more.

## Lobby (online/match/bo_session.c)

The pre-match lobby of Brawl Online's session for a 1v1 (GameplaySession.cpp: LockJson /
LockFromJson 2480-2588, SetupJson / SetupFromJson 2597-2788, DrawRandomStage / NoteGameStage
2838-2870, StagePickers 3006-3016, MaybeDecideSetup 3023-3182, the winner 5704-5722). Ported, not
redesigned: the decision is checked against upstream's own functions.

- **Glue API.** `bo_session_set_lock(s, &lock)` is SetLocalLock: call it whenever the CSS's
  lock-in changes (character locked, stage picked, unlocked). Its port values are cut the way
  upstream cuts them. `bo_session_lobby(s, &view)` gives GetLobby's part the CSS needs:
  - `game`, the next game;
  - `remote_ready`, whether the peer is locked in for it (Direct goes to the stage select then);
  - `pickers`, the stage pickers;
  - `last_winner`;
  - `setup`, set once the host has decided it. The CSS leaves for the match only then and plays
    that setup.
- **Match options** (`BoSessionConfig`): `stages`/`num_stages` (0 means P+'s DefaultStages),
  `anyone_picks`, `alternate_stages`, `pick_from_stages`. mm gives Direct the first two and
  Unranked none (engine.rs 3690-3714). The stage list must already hold only versus stages, as
  Matchmaking.cpp checks them.
- **Host.** Once both players are locked in for the next game and the peer has been heard, the
  host decides:
  - Direct: the first pick the host sees is played; picks present together go to the lower port.
  - Otherwise the last game's loser picks (both after a draw). PPOnline never sends a pick in
    Unranked, so there the stage is drawn: `mt19937(seed ^ game * 0x9E3779B9)` over a pool that
    never repeats the last stage while another is left.
  - The draw ports MSVC's `uniform_int_distribution` (Lemire). Only the host draws, so the
    joiner's standard library does not matter.
- **Joiner.** It takes the host's `match_setup` for the next game and drops the stage from its own
  pool, so its pool stays the host's.
- **Winner.** At game set both sides compute it as ReadGameResult does for two players:
  - score place on the clock, then stocks, then damage; equal is a draw;
  - the result is `last_winner` and `last_pickers`, both sent in every state message.
- **Not carried.**
  - A lock-in's `px` (PortExtra) is ignored, and a setup carrying `px` or `rs` is refused: special
    modes and desync restarts are room and Ranked features.
  - Upstream writes neither in Direct or Unranked, so our JSON equals LockJson and SetupJson there.
  - Rooms' initial pickers, teams, the Ranked stage decider, and the pause-quit and runback results
    are not ported either: the quit and runback results need PPOnline's SESSION block.
- **Tested** (`test_lobby.h`, `test_lobby_peer.h`):
  - 3000 random sessions (13,453 games) against upstream's verbatim MaybeDecideSetup: the same
    setups, pools and last stage, and our lock and match_setup JSON byte-identical to upstream's.
  - 20,000 memory images: `bo_game_winner` equals ReadGameResult on all of them.
  - Our session against upstream's lobby over real GekkoNet, both roles, Direct and Unranked, two
    games each: identical setups, the same barrier setup hash, and the same winners and pickers.

## The lobby glue (online/wii/lobby.cpp, session.cpp, s1.cpp)

P+'s own offline Versus menus stand in for PPOnline's online CSS (research option B,
[S4_MENUS_RESEARCH.md](S4_MENUS_RESEARCH.md)). The player picks a character and a stage as
offline; the glue turns that into the session's lock-in, holds the game until the host has decided
the game's setup, and writes that setup into the game right before sqVsMelee builds the match.
`"lobby": false` in `ppw_net.json` turns all of it off (the hand set-up of S3/S4 rounds).

**The flow, per game:**

1. **CSS left for the stage select** (`lobbyStep`, every loop top: the scene goes from
   `scSelctCharacter` to `scSelStage` inside `sqVsMelee`). The glue locks in for the lobby's next
   game (`lockIn`, after OME lockIn 789-847) from `gmSelCharData`'s records:
   - the player: the human record (state 0) whose controller (+0x07) is the config's `pad`, else
     the human on the lowest port. Their CSS port does not matter: the match puts the host on P1
     and the joiner on P2, and the session from then on reads our input from that record's
     controller (`localPad`, also the barrier hold's `local_pad`);
   - `kind` (+0x00, must be a kind Brawl Online accepts: `bo_valid_char_kind`), `costume` (+0x05
     colour, plus P+'s AltZ/AltR from its alt word for that slot), `css` (+0x0A + port*4),
     `team` none, `pv` all zero (no tag: the default controls; GameCube controller; the port's
     own slot colour);
   - `stage`: `BO_STAGE_PENDING` for a picker (Direct only: PPOnline's picksStage is Direct's and
     Teams', OME:1005-1045), else `BO_NO_STAGE`.
   The peer sees us ready, so a PPOnline picker goes on to its stage select.
2. **Back on the CSS** before the setup is decided: unlock (ready 0, kind 0xFF), as OME unlock.
3. **sqVsMelee's setup** (PPS1 replaces sora_scene text+0x21940 = 0x806DCE94, `fn(seq,
   stageKind)`; see below). The main module (`sessionVsSetup`):
   - locks in again from the records, now with the stage select's pick and its asl word (P+'s ASL
     Helper word at 0x800B9EA2, A taken out; a secret-list entry as ASL_SECRET) when we pick;
     otherwise `BO_NO_STAGE` and P+'s pick is ignored;
   - holds the game inside the setup call (drain 2 ms, `bo_session_poll`, retrace) until
     `bo_session_lobby().setup` is set for the game, or the session is over. The host decides as
     soon as both are locked in (`decide_setup` runs from `set_lock` and from every peer message);
   - writes the setup (`lobbyApply`, below) and returns its stage, which the original setup then
     builds the match on. Without a lock-in (no human, a RANDOM still unresolved) or with the
     session over, the match is built as the menus left it and the log says so.
4. **Right after the setup** (`lobbyAfterSetup`): match player +0x07 = pad + 1 and the colour-clash
   shades (+0x0A, SHADES {0,3,1,2}, free-for-all), OMA:657-662 and 717-725.
5. **The match** runs as before (match start, barrier, countdown, lockstep). Unranked: every loop
   top the session's pads lose START and P+'s pause word / hold timers are written (OMA noPause
   1208-1224, clientPause's strip 1694-1699).
6. **Back on the CSS (or out of sqVsMelee)**: the player's set rule, item settings, hazard switch,
   Code Menu values and runback switches come back (OME restoreRules 1653-1668).

The least invasive choice was to let P+'s stage select always run (both modes) rather than skip
it: Unranked's pick is simply not sent (the host draws), and a Direct picker sends it whether or
not the peer is ready yet. PPOnline gates its stage select on `remote_ready` only for its own UI;
`decide_setup` waits for both lock-ins either way, so sending the pick early changes nothing.

**What `lobbyApply` writes** (OMA setupMatch 486-741; research section 3 rows):

| Row | Done | How |
|---|---|---|
| Player records from the setup | yes | all four from upstream's template, each player's kind/human/colour/pad (i, or i+4 for PV_WII)/team 0; empty ports 0x28, state 3 (OMA:525-567) |
| Set rule | yes | PPLUS_RULE, then mm's rules (style, stocks, damage, time, team attack, pause, auto L-cancel, input assist; stock control 0, Special rows 0), OME applyRules 1740-1807 |
| Item frequency and switch | yes | mm's, else 0 / {00 06 00 ...} |
| Hazards | yes | gg+0x14 +0x25 = hazardsOn(rules, stage) ? 0 : 1; without rules 1 (off) |
| Code Menu lines to the file's defaults, Activation 2, Autosave 0, Autoskip 0 | yes | upstream's walk (OME 1188-1270); defaults read once at session start, before any match; restored after |
| Runback off (0x804E0008/0x804E000C) | yes | restored after |
| Pad layouts | yes | keepPortValues per port from its `pv` (tag flag), sanitised as upstream; PPS1 hooks 0x80110550 and hands `fn_8004A2C8` the layout (OMA 1902-1934), without the vBrawl C-stick conversion (P+ has the hook it stands in for) |
| 16:9 camera setter | yes | 0x8001A108(0x80019FA4(), 0) |
| Alt costume words | yes | all four slots, zero unless AltZ/AltR |
| Tag costumes | partly | all four set to "no tag" (0x78, reload 0). Upstream gives other players' slots a record of their tag's name: cosmetic, only with a tag costume file on the card |
| Team battle byte | yes | sel+0x33 = 0 |
| Alternate stage | yes | aslButtons(setup asl) into 0x800B9EA2 when P+'s ASL Helper hook is there |
| Unlock bits | no | not needed on P+ (research) |
| Names, slot colours, shades | slot colours and shades yes, names no | slot colours as OMA slotColours 427-445 (value lines, in the setup key); names are cosmetic |
| Unranked no pause | yes | above |
| Ranked hold timers | no | no Ranked |
| HOME banned; no snapshot | yes | HOME was already banned (PPS1); PPS1 now hooks 0x800F16DC as OMA hookSnapshot, refusing in a session match |
| Stage clock | already | PPS1 |
| Sound groups | no | 132 lines of P+-asm hooks. Risk: after Clock Town / Onett R / Venom R / Hyrule Temple Z (alternates, Direct only), Smashville can hang the Wii where PPOnline's Dolphin does not (upstream bug reports #24 etc.) |
| Costume swapper, BGM delay, Final Smash guard, waiting room, cosmetic locals | no | not P+ / not needed |

**mm's options** (`online/mm.c`): `get-ticket-resp`'s `stages` (1-0xFFFF, at most 256),
`anyonePicks`, `pickFromStages`, `alternateStages` and `rules` go into `MmResult`. `rules` is
parsed as MatchRules.cpp ParseRules: same keys, ranges and defaults; an unknown key or a bad value
refuses the match with an error. The Wii also refuses the keys it knows but does not carry
(`special`, `staminaType`, `stockControl`, `scoreDisplay`, `damageGauge`, `mkStageClause`): the
server sends them only off their defaults, and P+'s Direct and Unranked send none
(server/config/rulesets.json). `items` is not read (P+'s is 0; the rules' item fields are what
PPOnline applies). netprobe's RELEASING cuts `stages` to versus stages with
`bo_valid_stage_kind` (Matchmaking.cpp:1402-1413) and fills `BoSessionConfig`. A session set up
by hand (`role`) plays its mode's own options: Direct anyone picks with alternates, Unranked
neither, P+'s legal list, no rules (P+'s competitive set, pause only in Direct).

**PPS1 hooks added** (API 3; PPS1 refuses a main module of another version):
`syReplaceFuncRel(0x21940, hkVsSetup, sora_scene)`, `sySimpleHook(0x80110550, hookPadConfigSet)`,
`sySimpleHook(0x800F16DC, hookSnapshot)`. Each calls the main module only in session mode. The
setup address: PPOnline's VS_SETUP 0x806DCE94 (online_match.cpp:183; its comment's
"text+0x218E40" is a slip, the text base from its own state hooks is 0x806BB554, and
docs/nplayer/setup.md has text+0x21940). No P+ Gecko code hooks 0x806DCE94, 0x80110550 or
0x800F16DC (RSBE01.GCT, BOOST.GCT, NETPLAY.GCT scanned; BOOST hooks 0x800F1680, before the
snapshot, as upstream notes). The function's first instruction (which Syriinge relocates into its
trampoline) was not read: no RAM dump of sora_scene was at hand.

**Size.** PPWNET_main.rel 184,896 -> 203,152 bytes (lobby.cpp 5.6 KB of code, mm's rules
parser 3.2 KB, the rest session/netprobe glue and relocations) and about 2.4 KB more bss; no new
Network heap allocation. PPS1.rel 15,912 -> 16,776 bytes.

**Not handled:** a player who leaves the CSS before the session exists (play mode before mm found
the match) gets a local match; no lock-in timeout (upstream has none either); a Wii Remote player
on a Brawl Online Dolphin (`PV_WII`) gets pad i+4 as upstream, but the session writes only the
four GameCube slots, so that input is never read on the Wii (desync).

## Tested on the PC (2026-12-20)

- `test_lockstep.cpp`: real GekkoNet (prediction 7, delay 2, desync detection) against our
  lockstep peer, 540 frames on a fake network:

  | Network | Our waits | Checksums compared | Dolphin rollback frames |
  |---|---|---|---|
  | 12 ± 6 ms, 3 % loss, delay 2 | 4 (38 ms) | 519, no desync | 9 |
  | 45 ± 15 ms, 5 % loss, delay 4 | 10 (332 ms, longest 221 ms) | 512, no desync | 811 |

  A deliberate desync at frame 200 is reported by both sides at frame 200. A Dolphin that goes
  silent at frame 150 is dropped 1517 ms later (timeout 1500).
- The S3 session tests now run the match frames against upstream GekkoNet: no desync.
- The S4 helpers in `bo_start.c` checked against upstream's own code, extracted verbatim
  (`test_running.h`): pad sanitizing (70,252 pads, NaN/Inf/denormal floats included), port types
  (433,216 cases), the hold after the countdown (40,000), and FrameChecksum, game set, sudden death
  and quit on 20,000 randomized memory images. This test found two mismatches, both now fixed:
  - our scene check skipped upstream's waiting-room exception;
  - our fighter read needed 0x208 mapped bytes where upstream needs the whole 0x320-byte struct.
  Neither would show in a normal match, but the test now guards both.
- Full PC suite: 1,828,380 checks, 0 failed (1,946,088 with the lobby tests).
- Two P+ Dolphins 3.2.1b, both with our module (so lockstep against lockstep, not against
  GekkoNet), test input, 1-minute Time match, Fox vs Falco on Final Destination:
  - 3713 GekkoNet frames, game set at frame 3694, the session ended at game frame 3820.
  - Recordings identical through frame 3820, different from 3821 on as designed (above).
  - No desync, no drop.
  - The joiner waited 8 times (105 ms in all). The host waited on almost every frame (about 9 ms
    each), because two lockstep peers each wait for the other and the joiner's clock ran slightly
    behind.
  - The run found a bug: the joiner dropped the host's checksum for the frame it had just run, so
    it compared 2927 frames against the host's 3707. Fixed in `bo_lockstep.c` the same day.
  - Archived in `D:\pplus-sd-20261219\pps1_runs\s4_two_dolphin_lockstep\`.

## Not done

- The Dolphin side of a real Brawl Online match (GekkoNet with rollback) was tested on the PC
  only, against upstream's GekkoNet source. The Wii tests below pair the Wii with a Dolphin running
  our module.
- FixLightPresses (upstream's correction of light shield presses in the input) is not ported.
- The menus half of S4: the lobby glue (above) is built and compiles, and mm's options parse on the
  PC (a scratch test, 43 checks). None of it has run in Dolphin or on a Wii yet: the CSS record
  fields it reads, the hold inside the setup call, the Code Menu walk on P+'s menu and the setup
  key against PPOnline's are all unverified ([S4_WII_TEST.md](S4_WII_TEST.md) "Lobby glue").
- Whether `localPad` reads the hardware rather than our own pad writes is shown only by a human
  round on the Wii.
