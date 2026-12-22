# Testing S4 on a Wii: a real match against P+ Dolphin

Stage S4 of [MATCH_PLAN.md](MATCH_PLAN.md), the design in [S4_DESIGN.md](S4_DESIGN.md). S3 showed
the Wii and a P+ Dolphin start a match identically. This test sends the controllers over the LAN
every frame and checks that both machines play the same match to the game set.

The Dolphin on the PC runs our module too, so this is the Wii's lockstep against Dolphin's
lockstep. The Wii against Brawl Online's rollback Dolphin was tested on the PC only (S4_DESIGN.md),
and the real thing comes with the menus half of S4.

**Passed so far (2026-12-20):** two P+ Dolphins on one PC, test input, 1-minute match: both
recordings were identical until the match ended at game frame 3820, with no desync and no drop
(`D:\pplus-sd-20261219\pps1_runs\s4_two_dolphin_lockstep\`).

## Result (2026-12-20): rounds 1 and 2 passed, the Wii as joiner

| Round | Input | Checksums compared (Wii / PC) | Desyncs | Wii waits for the PC | PC waits for the Wii | Recordings |
|---|---|---|---|---|---|---|
| 1 | generated on both | 3711 / 3712 | 0 | 128 (1020 ms, longest 34 ms) | 1 (20 ms) | identical through 3820 (the session end), differ after as designed |
| 2 | played by hand: Falco on the Wii, Fox on the PC's keyboard | 3711 / 3712 | 0 | 590 (892 ms, longest 27 ms) | 1 (8 ms) | IDENTICAL, all 3855 frames |

Both rounds: 3713 GekkoNet frames, game set at frame 3694, the session ended at game frame 3820,
ping 50 ms, no send or receive errors, longest gap between polls 17 ms on the Wii (no slow frames).
In round 2 the Wii's player won by KOs, so the Wii's real controller drove the match on both
machines (`localPad` reads the hardware). Archived in `D:\pplus-sd-20261219\pps1_runs\`
`s4_wii_joiner_round1\` and `s4_wii_joiner_round2_human\`.

What the waits mean: the PC here runs our lockstep module too, which does not pace itself to the
Wii, so the two machines' clocks drift and the Wii waits a few ms now and then. A Brawl Online
Dolphin runs GekkoNet's time sync and should hold the Wii k frames behind instead (S4_DESIGN.md);
that is tested on the PC only.

Lessons from the setup:
- Both machines must pick **Time** (a Stock match gives "match setup differs").
- P2 on the Wii must be a **GameCube controller**, not a Wii Remote: the setup key hashes a Wii
  Remote's control layout, which a GameCube pad on the PC never matches.
- After "match setup differs", reset the Wii and restart the Dolphin: the session ends in an error.

Round 3 (the Wii as host) was not run: the menus half came first.

## What is needed

- **A second controller for the Wii.** It is used only at the character select to add a human P2:
  P+ lets an empty slot cycle only between NONE and CPU, so a human P2 needs a controller in
  port 2. A GameCube controller in port 2 or a Wii Remote both work. Once the match starts, the
  game ignores it: P2's input comes over the network (or from the Wii's own port-1 controller when
  the Wii is P2).
- The card with the files below.

## What is on the card

| File | What |
|---|---|
| `/Project+/pf/plugins/PPS1.rel` | PPS1 0.3.4: the recorder, the module loader, and now `localPad` (the controller as the hardware read it) |
| `/Project+/pf/ppwnet/PPWNET_main.rel` | the network module, now with the running match (lockstep GekkoNet peer) |
| `/Project+/ppw_net.json` | the session config for the round (below), with this PC's address in place of `HOST_LAN_IP` |

Configs are in `online/wii/s4_configs/`. All use input delay 2 (33 ms), which is plenty on a LAN.
`"testInput": true` makes a machine play PPS1's generated input for its own player instead of the
controller.

## The match (both machines the same)

As in S3, both sides must pick the same match or the barrier stops with "match setup differs":

- Rules: **Time, 1 minute**
- **P1: Fox**, human. **P2: Falco**, human (on the Wii, join P2 with the second controller)
- Stage: **Battlefield**

The host is always P1, the joiner P2. Each machine plays its own player with its port-1
controller; the other player comes over the network.

## Round 1: Wii joiner, test input

- Wii: `joiner_wii_test.json`. Dolphin host: `host_dolphin_lan_test.json`.
- Nobody plays: both sides generate input for their own player and send it.
- Set up the match, press A on Battlefield, put the controllers down, and let the timer run out.
- What it checks: the exchange and the lockstep on real hardware, without the question of where
  the input comes from.

## Round 2: Wii joiner, played by hand

- Wii: `joiner_wii.json`. Dolphin host: `host_dolphin_lan.json`.
- You play Falco (P2) on the Wii with the controller in **port 1**. Dolphin's Fox is driven from
  the PC's keyboard, or stands still.
- What it checks: that `localPad` gives the Wii's real controller (Falco must move the same way on
  both screens), and that the match stays smooth while someone plays.

## Round 3: Wii host, played by hand

- Wii: `host_wii.json`. Dolphin joiner: `joiner_dolphin_lan.json` with the Wii's address.
- You play Fox (P1) on the Wii.

## What is checked afterwards

- `python -I tools/s1_compare.py` on the two `pps1_m00.bin`: identical up to the session end
  (game set + 19 frames) is the pass. From the next frame on, each machine drives only its own
  player through the results screen, so the recordings differ there by design.
- `pps3_log.txt` on both sides:
  - "the running match": frames, waits (how many, total, longest), checksums compared, desyncs,
    repeats, ping.
  - "session ended ... (game set)".
  - No "desync" line, no "peer timed out".
- On the Wii's screen: the match should run at full speed. A stall shows up as a wait of 100 ms or
  more in the log.

Gate (MATCH_PLAN.md): three games to game set with no desync. Rollbacks on the Dolphin side
can't be measured until the real Brawl Online Dolphin is the opponent.

## Lobby glue: test plan (not run yet)

The glue ([S4_DESIGN.md](S4_DESIGN.md) "The lobby glue") is on by default from this build:
`"lobby": false` gives back the hand set-up above. Install the **PPS1.rel and PPWNET_main.rel of
one build**: the API is now 3, and PPS1 refuses a module of another version ("record mode only" in
`ppwnet_loader.txt`).

With the glue, nobody sets up the other player any more. Each machine has one human on its CSS
(any port, any controller type), picks a character, presses START, picks a stage. P+'s
rules and Code Menu settings no longer have to agree: the glue writes the session's.

### (a) Two P+ Dolphins with our module through the local mm, Direct by code

1. The local mm on the PC (as for the "play the match mm finds" check, port 43113).
2. Both Dolphins: `online/wii/s4_configs/play_direct_template.json` filled in, each with its own
   account (`uid`, `playKey`, `connectCode`) and the other's code as `target`. The second Dolphin
   with its own user folder (`-u`).
3. Wait until both logs say "session started" **before** leaving the CSS (a match set up before
   the session exists is played locally; the log says "set up as the menus left it").
4. Game 1: different characters, START on both, then each picks a different stage. Expected in
   `pps3_log.txt`:
   - "lobby glue on: Direct, 14 stages, anyone picks, alternate stages, rules from mm";
   - "lobby: locked in for game 1 from CSS port N" on leaving the CSS (stage fffe: a pick to come);
   - the host: "bo_session: game 1 setup: stage X (picked by Pn)", the first pick it saw;
   - both: "lobby: game 1 written for the setup: stage X ..." with the same stage, characters and
     costumes, then the barrier passes (same setup hash), and the match plays the host's stage on
     both (also for the machine whose own pick lost).
5. Play to game set, back to the CSS: "the player's rules, Code Menu and runback switches
   restored", then game 2 the same way.
6. Repeat 1-5 with `"mode": "unranked"` (no `target`): no pick is sent ("stage ffff"), the host
   draws; the stage select still runs and its pick is ignored; START does nothing in the match.
7. Mirror match (same character and colour): the joiner's fighter is shaded on both machines.
8. Pass: both recordings identical to the session end (`tools/s1_compare.py`), no "differs", no
   desync, in both modes, two games each.

### (b) The Wii against Brawl Online's real Dolphin

1. The Wii: the same template with a real Brawl Online account and `"server":
   "mm.brawlonline.net"`, `"nwc24": true`. The PC: Brawl Online's own Dolphin, P+ 3.2.1, its
   own account.
2. Direct: each searches the other's code. Wait for "session started" on the Wii, then lock in on
   both. The Brawl Online player sees the Wii ready, goes to its stage select (Direct, anyone
   picks) and picks; the Wii player picks on P+'s stage select.
3. Expected: the Wii log's "lobby: holding sqVsMelee's setup" ends within a second of the host's
   decision; the barrier passes on both (the setup key compares records, rules, Code Menu value
   lines and slot colours); the match runs with Brawl Online's rollback on the PC side.
4. Games 2 and 3 back on the CSS each time; then Unranked (no stage pick, no pause on either).
5. If the barrier says "match setup differs": the Wii's setup key is logged at the barrier;
   compare it field by field with Brawl Online's Dolphin log (bo_setup_hash.h lists the order).
   The likeliest fields: a Code Menu line default the Wii's `data.cmnu` has and the netplay menu
   does not (only "Autosave Replays" differs between P+'s `data.cmnu` and `dnet.cmnu`, and both
   are written 0), the slot colour lines, or the costume.

**Run 2026-12-20 (a), Direct, game 1 only: passed.** Two P+ Dolphins through the local mm (1-minute
rules file `.build/run/rulesets_1min.json`, `MM_RULESETS_FILE`), Link vs Fox. The first picked Sky
Sanctuary, the host Final Destination: both played Final Destination, barrier and start barrier
passed, game set at frame 3192 on both, the same winner. Logs: `D:\pplus-sd-20261219\pps1_runs\
s4_lobby_glue_20261220\`. Found and fixed on the way (acd7261): the stage select calls the setup
with 0 and leaves its pick at GameGlobal+0x14 +0x22. **Open:** game 2, Unranked, the mirror match;
P+'s Versus CSS needs two fighters, so one human per machine cannot press START (this run used a
local P2 as a placeholder; the glue must fill the opponent's slot or the player must); a non-picker
still has to pass the stage select; the setup hold has no timeout.

What this had not been through before that run: any run at all. Built and linked (both modules, no unresolved
symbols, no far branches); mm's option parsing tested on the PC; nothing else.

## PPOnline stage 1: Brawl Online's menus with our loader (not run yet)

Design and status: [PPONLINE_ON_WII.md](PPONLINE_ON_WII.md), "Stage 1 build". Menus only: the
search is answered with an error on purpose. First on the P+ Dolphin (no Brawl Online core), then
the same walk on the Wii.

Build: `sh online/ppo/build.sh`, `sh s1/build.sh`, `sh online/wii/build.sh` (one build of all three).

On the card (Dolphin: the SD sync folder of [S1_TEST.md](S1_TEST.md), then Convert Folder to File):

| File | What |
|---|---|
| `/Project+/pf/plugins/PPS1.rel` | `s1/build/PPS1.rel`: now also PPOnline's loader |
| `/Project+/pf/ppwnet/PPWNET_main.rel` | `.build/wii/PPWNET_main.rel`: now also the PPOM stub backend |
| `/Project+/pf/ppwnet/PPOnlineMain.rel` | `.build/ppo/PPOnlineMain.rel`. Its presence is the switch: take it out to get the Option B menus back. **Not** in `pf/plugins/` (sy_core would link it itself) |
| `/Project+/ppw_net.json` | `online/wii/s4_configs/ppo_stage1.json`: `{"mode": "record", "displayName": ..., "connectCode": ...}`; only the name and code are used. No `role`, `play`, `echo` or `cap` is started while PPOnline is loaded |

Brawl Online's own `PPOnline.rel` must **not** be in `pf/plugins/` (on a Wii its loader would put
the plugin in IOS's memory). Remove it from the Dolphin's card too: two copies would hook
everything twice.

Steps:
1. Boot. After the CSS appears, wait about 25 s (our main module links 20 s after boot), then go
   back to P+'s main menu.
2. ONLINE (the main menu's online button): the ONLINE page opens, and the online modes are not
   locked (the stub said logged in). WITH FRIENDS (Direct): the online CSS opens; its header shows
   the config's name and code.
3. Pick a character, press START: the name-tag keypad opens in code mode. Type a code (any
   `ABCD#123`) and confirm.
4. Expected on screen: the CSS shows the error line "Peak+ on the Wii: online search is not built
   yet (stage 1). Code ... received." with its error sound.
5. Hold B back to the ONLINE page and to the main menu (posts CLEANUP_CONNECTION).
6. Power off (Dolphin: stop emulation, Convert File to Folder Now).

Pass, from the card:
- `/Project+/ppo_loader.txt`: "linked at ... in the Sound heap" (or "the Network heap instead" with
  the reason), a hook thunk count under 160 with no "RAN OUT", plugin "PPOnline", and both heaps'
  largest free blocks before and after.
- `/Project+/ppo_log.txt`: "PPOnline found: PPOM v15", the first "GET_ONLINE_STATUS -> state 1",
  and **"FIND_OPPONENT: mode 2 (Direct), locked char ..., code "ABCD#123""**, then
  "CLEANUP_CONNECTION". Other commands appear once each as "0xFF unsupported".
- Dolphin's log (OSReport): the same lines with `[PPS1]` and `[PPO]`, and `[PPS1] installed: ...
  PPOnline 1`; with the file removed, `PPOnline 0` and the Option B glue as before.
- Note the heap dumps Brawl prints at each scene on the way (Sound and Network largest free): that is
  stage 0's data for the main menu, ONLINE page and online CSS.

If the boot hangs or crashes: take `PPOnlineMain.rel` out (everything else as before) and send
the Dolphin log from `[Syringe] Loading Plugins` on.

## PPOnline stage 2: search and connect, two P+ Dolphins (not run yet)

Design, what each command does and what was verified on the PC: [PPONLINE_ON_WII.md](PPONLINE_ON_WII.md),
"Stage 2 build". This goes as far as "connected" on both online CSSes: no lock-in, no stage pick, no
match (stage 3). Two of our backends against each other only: against Brawl Online's real Dolphin the
Wii side would go to a stage select nobody reads yet.

Build: `sh online/ppo/build.sh`, `sh s1/build.sh`, `sh online/wii/build.sh` (one build of all three).

1. **The local mm** on the PC: `.build/server-target/release/mm.exe` started from `.build/run`
   (its `.env`; Postgres container `ppserver-postgres-1` up). It listens on UDP 43113, status at
   `http://127.0.0.1:43181/status`. Note its PID and stop it by that PID afterwards.
2. **Two cards, two Dolphins.** Each P+ Dolphin with its own user folder (`-u`) and its own SD card
   (sync folder as in [S1_TEST.md](S1_TEST.md), then Convert Folder to File), each holding:
   - `/Project+/pf/plugins/PPS1.rel`, `/Project+/pf/ppwnet/PPWNET_main.rel`,
     `/Project+/pf/ppwnet/PPOnlineMain.rel` (the three files of this build, as in stage 1; no
     Brawl Online `PPOnline.rel` in `pf/plugins/`);
   - `/Project+/ppw_net.json` from `online/wii/s4_configs/ppo_play_template.json`, each with **its
     own test account**: `server` (the PC's address; `127.0.0.1` when both Dolphins run on the PC
     with mm), `port` 43113, `uid`, `playKey` and `connectCode` from that account's `*.user.json` in
     `.build/run` (one Dolphin `pctest`, the other `wiitest`; copy the values, never paste them into
     a doc or log), `displayName`, `nwc24` (as the other Dolphin configs: true). `"mode": "record"`
     keeps Option B from starting anything if `PPOnlineMain.rel` is missing. No `target`: the code
     is typed on the keypad.
3. Boot both. Wait about 25 s after the CSS (our module links 20 s after boot and starts the
   network then), back to P+'s main menu, ONLINE, WITH FRIENDS → DIRECT 1V1 on both. Each header
   shows its own name and code.
4. On each: pick a character, START (locked in for game 1), and type **the other one's code** on the
   keypad, confirm. Do the second one within a few seconds of the first.
5. Expected on each CSS: "Searching for <the other's code>" → "Connecting to <code>" →
   "Waiting on opponent" (about a second once both searched). Not "Playing: <name>": that comes with
   MATCH_READY in stage 3. The opponent's name is in the logs only.
6. Hold B on one (posts CLEANUP_CONNECTION). It returns to its prompt; **the other returns to its
   prompt with the back sound within a frame or two** (the leave). Search again on both: connected
   again (after about 13 s if within 12 s of the last match: mm takes a quick re-search for a failed
   connect and holds the pair back).
7. Optional: Unranked on both (no code), the same lines with "Searching for opponent"; a code
   nobody uses, then B while "Searching for ..." (mm logs "ticket cancelled by client disconnect");
   an invalid code (the CSS shows "Invalid connect code" with the error sound).
8. Stop emulation on both (Convert File to Folder Now) and stop mm by its PID.

Pass, from each card:
- `/Project+/ppo_log.txt`: "PPOM v15: LOCAL 420 bytes, SESSION 1600 bytes. Online as ... starting the
  network"; "network up"; "FIND_OPPONENT: mode 2 (Direct), ... code "<other>""; "search: mm: Direct
  for <other>"; "mm: queued" (the first to search) or straight "mm: matched"; "match mode.direct-...,
  we are the host (P1)" on one and "the joiner (P2)" on the other, the same match id, both players
  with their addresses; "search: releasing the port: connected to ..."; "search: session: port ...
  released after about 500 ms; the session with ..."; the requests' "-> mmState 1/2/3/4" lines; at
  B: "cleanup (CLEANUP_CONNECTION) from session" on one and "the session is over (peer left):
  cleaning up" then "-> mmState 0 IDLE" on the other.
- `/Project+/pps3_log.txt`: "session started: name ..." with **no** "lobby glue on" line after it,
  "bo_session: peer heard: <name>", and at B "session stopped in phase ...: stopped" (the leaver) /
  "bo_session: the peer left the session: peer left" (the other). No match lines.
- `/Project+/ppw_net_log.txt`: the network start steps and P2P lines.
- mm's log: "direct ticket waiting" for both codes, then one "matched match_id=mode.direct-...".

Without `PPOnlineMain.rel` on a card, that Dolphin is Option B as before (record mode: nothing
starts).

## PPOnline stage 3: lock-in, MATCH_READY, games 1-2, two P+ Dolphins (not run yet)

Design, the BO-to-ours mapping and what was verified on the PC: [PPONLINE_ON_WII.md](PPONLINE_ON_WII.md),
"Stage 3 build". Two of our backends against each other; against BO's real Dolphin only after this
passes.

Build: `sh online/ppo/build.sh`, `sh s1/build.sh`, `sh online/wii/build.sh` (one build of all three).

1. **The local mm** on the PC with the one-minute rulesets, so a game ends on time even if nobody
   plays: in PowerShell, `$env:MM_RULESETS_FILE='D:\Code\pplus-wii-online\.build\run\rulesets_1min.json'`,
   then start `.build\server-target\release\mm.exe` with `.build\run` as its working directory
   (its `.env`; `ppserver-postgres-1` up). Note its PID; stop it by that PID at the end. mm's log
   shows the ruleset it read.
2. **Two cards, two Dolphins** exactly as stage 2 step 2: each card with `PPS1.rel`,
   `PPWNET_main.rel`, `PPOnlineMain.rel` of this build and `/Project+/ppw_net.json` from
   `online/wii/s4_configs/ppo_play_template.json` with **its own test account** (one `pctest`, the
   other `wiitest`, values copied from `.build/run/*.user.json`, never pasted into a doc or log),
   `server` the PC's address (`127.0.0.1` with both Dolphins on the PC). Each Dolphin with its own
   user folder. **GameCube controllers on both** (a Wii Remote lock-in does not sync, see the
   stage 3 risks). Both 16:9.
3. Boot both, wait about 25 s after the title (the module links 20 s after boot), ONLINE.

**Direct, game 1 to game 2:**

4. WITH FRIENDS -> DIRECT 1V1 on both. On each: pick a character (different ones, so the logs tell
   them apart), START, type the other's code, confirm, the second within a few seconds.
5. Expected on each CSS: "Searching for <code>" -> "Connecting to <code>" -> both go to the **stage
   select** (Direct: both pick; the first pick the host sees is played). Pick a stage on each.
6. Expected: "Playing: <the other's name>", the CSS leaves, the match loads with both characters
   in the costumes picked, on the stage the host took, and starts after the countdown on both at
   the same moment. Play it out (or let the one-minute timer end it). GAME!, then straight back to
   the online CSS (no results screen), still connected, game 2.
7. Game 2: pick (or keep) a character, START; the loser of game 1 picks the stage (anyone picks:
   both may pick, the host's first seen wins). "Playing: <name>" again, the match loads and runs.

**The mid-match quit check (game 2 or a game 3):**

8. In a running match, on one Dolphin pause and quit (Direct: START, then L+R+A+START on the pause
   screen). Expected **on both within about half a second**: the match ends (no GAME!), both back
   on the CSS, still connected, the next game's number. Neither Dolphin may hang or keep playing.
9. Then the disconnect check: in a running match close one Dolphin (Stop emulation). The other must
   show **DISCONNECTED** in red within about 5 s (the lockstep's silence timeout), end the match
   after the 90-frame banner, go back to the CSS and then to its idle prompt (IDLE). It must not
   hang in the match.

**Unranked:**

10. Both: back out, Unranked (ONLINE -> the Unranked button) on both, pick a character, START.
    Expected: "Searching for opponent" -> "Playing: <name>" with no stage select (random stage, the
    same on both), the match runs with **no pause** (START does nothing; L+R+A+START held is the
    Unranked quit, step 8's check applies). Game 2 the same way after game 1 ends.
11. Stop emulation on both (Convert File to Folder Now), stop mm by its PID.

Pass, from each card:
- `/Project+/ppo_log.txt`: as stage 2 up to "search: session: port ... released", then per game
  "LOCAL lock-in #N: ready for game G, char XX costume C, stage SSSS asl AAAA, controller 0" (Direct:
  a lock-in with stage fffe, then one with the picked stage; Unranked: stage ffff); no "Wii Remote"
  note. After a disconnect: "the session is over (...): cleaning up", then "-> mmState 0 IDLE".
- `/Project+/pps3_log.txt`: "session started" with no "lobby glue on" line; "bo_session: local
  lock-in ready for game 1 (char 0x.., stage 0x..)"; the host "bo_session: game 1 setup: stage 0x..
  (picked by P.)" / the joiner "bo_session: game 1 setup from the host: stage 0x.." (the same stage);
  "bo_session: match 0 RNG seeded (...)" with **the same three seeds on both cards**; "at the barrier",
  "barrier passed, countdown", **no "match setup differs"**; "at the start barrier", "start barrier
  passed after ... ms"; "bo_session: the running match: N frames, ..., checksums compared M" with
  M > 0 and no "desync"; "bo_session: game 1 winner P, stage pickers .." (the same on both);
  "bo_session: session ended at game frame ... (game set)"; then the same for game 2 with "match 1".
  The quit: "(quit)" on both. The disconnect: "the peer left the session" or "peer timed out" on the
  one left, then "session stopped".
- `/Project+/pps1_mNN.bin`: one per session match (Dolphin's log: "[PPS1] match N armed (session
  mode, match index K)"), and **none for PPOnline's own matches without a session** (the Unranked
  waiting room while searching).
- The game itself: the Unranked match never pauses; the Direct pause works; HOME shows the "cannot
  be used" icon during matches.

Fail and what to send back: a hang anywhere (note the screen and the last lines of
`pps3_log.txt`), "match setup differs" (both `pps3_log.txt` files: the key's lines say which part
differs), a "desync" line, a different stage or character on the two screens, a game 2 that never
leaves the CSS (both `ppo_log.txt`: the lock-in lines and whether SESSION reached MATCH_READY).

Without `PPOnlineMain.rel` on a card that Dolphin is Option B as before.
