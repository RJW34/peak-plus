# Plan: playing a match from a real Wii against Brawl Online

Written 2026-12-20, after the Wii first matched and held a P2P link (see
[WII_CLIENT_PROTOCOL.md](WII_CLIENT_PROTOCOL.md)). Upstream paths are relative to
`upstream/brawlonline.net`. **V** = read in their code or docs; **I** = our inference, to be tested.

## How a Brawl Online match works

- **Transport (V).** After the ENet ConnectToken handshake, Brawl Online leaves ENet and sends raw
  UDP on the same port. The first byte says what a datagram is: `C` JSON control, `F` a fragment
  of one, `G`/`B` GekkoNet (`B` = one bundle per frame), `P`/`Q` ping, `S` input suggestion
  (`core/src/Rollback/GameplaySession.cpp`, around the receive loop). Our `online/p2p.c` still
  talks ENet after connecting, so that has to change.
- **Lobby and setup (V).** A `C {"t":"st"}` state message carries each player's lock-in; the host
  decides the setup. The PPOnline plugin builds the match through `sqVsMelee`'s own setup
  (`game-code/PPOnline/source/online_match.cpp`, `docs/game-code.md` §11).
- **Start (V, `docs/gameplay-rollback-status.md` Phase 4).** At the first pass of `scMelee` both
  seed the game's three RNGs from the match seed, set the task id counter and move live task ids
  out of the way. At the first simulation frame there's a barrier: the setup hash (XXH3) must
  match, the joiner copies the host's sync block (frame counters, RNGs, serial counter, start
  positions) and relinks its task lists into the host's order. The countdown runs without
  rollback; at frame 120 GekkoNet starts.
- **Inputs (V).** Each frame carries the raw 0x40-byte `gfPadStatus` per player, through GekkoNet
  messages (inputs, acks with frame advantage, sync, session health with a checksum, network
  health), serialized with zpp_bits. Prediction window: 7 frames (`BrawlbackConstants.h` in their
  Dolphin). Input delay is per player, 0-9 frames (`MAX_INPUT_DELAY`).
- **Desync check (V).** Every frame both sides checksum the game frame, the RNGs and the fighters;
  one mismatch ends the game. Dolphin computes it on little-endian values; PPS1's CRC on the Wii
  gives the same result without a byte swap (checked against zlib, `tools/s1_compare.py`).
- **End (V).** The session ends a few frames after game set and returns to the CSS. 7.2 s of
  silence drops the peer.

## Why the Wii can't roll back, and what it does instead

Brawl Online's rollback is done by **their Dolphin**, not by the game (V): GekkoNet's saved state
is a single `u32` (`cfg.state_size = sizeof(u32)`), and the real saves are Dolphin's
`RollbackManager` snapshotting 64-byte granules over a 45 MB set of game memory, about 0.55 MB
changing per frame, for up to 7 frames. A re-run frame must also render, or the effect heap drifts.

A real Wii can't do that (I): it can only track writes per 4 KB page (as SlippWii does), which
would be several MB per frame; the only spare memory we have is Brawl's 1.3 MB Network heap; and
re-running frames with rendering on a 729 MHz CPU already near its 16.7 ms budget doesn't fit.

**The plan is delay on the Wii, rollback on the Dolphin side (I).** Since 2026-10-22, each player's
input delay only affects their own screen: each screen rolls back about (one-way latency − its own
delay) (V, `docs/gameplay-rollback-status.md`, "A player's own delay smooths their own screen").
So a Wii that picks a delay at least as long as the one-way latency plus jitter, and waits instead
of guessing when an input is late, never needs to roll back. The Dolphin player's game is
unchanged. Nothing has to change on Brawl Online's side.

**The risk to watch:** a peer that keeps falling behind makes the other side run ahead and roll
back deeper. Their logs show exactly this with a slow laptop (V, same doc, the "missed its schedule
on every frame" report). A Wii that waits often will look like that. It works best on good
connections, and the Wii has to keep pace.

## Stages

Each stage has a test on hardware and a gate. If a gate fails without a fix, we stop and rethink.

### S0: does a Wii compute P+ exactly like Dolphin?

Everything else depends on this. PPS1 (`s1/`) already records a match frame by frame. Add what
Brawl Online does that PPS1 doesn't yet: the task id counter reset and move, the 16:9 and substage
pins, and a checksum computed exactly like theirs. **Gate:** three full 8-minute matches identical
between a Wii and Dolphin. **Biggest unknown:** floating-point rounding (their Dolphin carries an
FMADDS fix, bug #189).

**Status (2026-12-20):** PPS1 v5 has all of those except the 16:9 pin: it records the screen
setting instead, and the compare tool refuses runs whose settings differ. The Dolphin side of the comparison is done:
two runs of each pair on P+ Dolphin 3.2.1b came out identical frame for frame (Fox vs Falco on
Battlefield for 1 minute; Mario vs Pikachu on Final Destination and Luigi vs Ness on Pokémon Stadium
2 for 8 minutes, 29,055 frames each). Runs are in `D:\pplus-sd-20261219\pps1_runs\`. Still needed:
the same matches on the Wii ([S1_TEST.md](S1_TEST.md)). First result: the 1-minute Fox vs Falco
match on a Wii (IOS56, 16:9) is identical to both Dolphin runs on all 3,855 frames (`wii_run3`).
The owner closed S0 on that result (2026-12-20); the 8-minute Wii matches were not run. A
difference in code that match never reached would show up later as a desync from Brawl
Online's checksum, and PPS1 can be brought back to find the frame.

### S1: sending and receiving every frame during a match

Raw UDP at 60 Hz from the game's frame hook, using asynchronous IOS requests so a slow reply never
holds a frame (`online/ppw_net_wii.c`). **Gate:** 5 minutes of a match with packets each frame and
no slowdown. **Unknown:** how much delay IOS adds; our 22-25 ms LAN round trip suggests around one
frame.

**Status (2026-12-20):** written (`ppw_fast_send` / `ppw_fast_recv`) with an echo test in the
network module ([S1_NET_TEST.md](S1_NET_TEST.md)). Correct in Dolphin: 60 datagrams a second in
menus and in a match, none lost, no slow frames from it. **Gate met on a Wii:** an 8-minute
match with a datagram each frame, 0 slow frames, every echo back, at most 0.4 ms of network code
a frame. Round trip: the echo is back one or two frames after it was sent, so IOS adds well
under a frame. Needs `"nwc24": true` on a Wii.

### S2: speaking their match protocol, checked on the PC first

Portable C for the control messages, the GekkoNet subset (zpp_bits layout) and the setup hash,
tested on the PC against the real GekkoNet library and their parser (`core/src/Rollback/PeerData.cpp`).
**Gate:** byte-exact round trips and a handshake that reaches "session started".
**Unknown:** zpp_bits' exact encoding of variants and vectors.

**Status (2026-12-20):** gate met on the PC (`online/match/`, tests in `online/match/test/`). The
framing, GekkoNet messages and input compression, control JSON and setup hash match Brawl Online's
own code byte for byte both ways, and a real GekkoNet session reaches "session started" and plays
360 frames against a peer built from our C. zpp_bits writes little-endian fields, a u32 length before
vectors and a one-byte variant index. Not run on a Wii yet (compiled for it only), and no setup hash
from a real Dolphin session to compare with.

### S3: the match start on the Wii

In our main module: the RNG and serial seeding, task id move, the sync block (as host and as
joiner), task list relink, file-load waits, countdown handling, and the frame-120 start.
**Gate:** the Wii and a PC replaying recorded messages agree on the setup hash and task order.
**Unknown:** relinking the task lists on the Wii when it is the joiner.

**Status (2026-12-20):** passed on a real Wii, both roles, against a live P+ Dolphin 3.2.1b running
the same module over the LAN (the replay tool was not built; [S3_WII_TEST.md](S3_WII_TEST.md)). A
1-minute match each way: setup keys equal byte for byte, both barriers passed, and the two
recordings identical over all 3855 frames (desync checksum, fighters, RNGs). The Wii's largest free
Network heap block after the match load was 313,248 bytes, as in Dolphin; no slow frames (longest
gap 17 ms). A third round gave the relink real work: the Wii joiner took a menu detour and relinked
3 task lists into the host's order, and the recordings were again identical. Still open: the
inputs from frame 120 were generated on each machine, not exchanged, which is S4's job.

### S4: first real match on the LAN

PPOnline.rel (MIT, same toolchain as ours) on the Wii for the menus and match setup, with our
module answering it in place of their Dolphin's bridge. Fallback: a fixed setup from the SD card
and Direct mode only. Played against Brawl Online's Dolphin through the local server, Wii delay
3-4. **Gate:** three games to game set with no desync, Dolphin-side rollbacks under 10 % of frames.
**Unknown:** whether the Network heap has room for all of it next to P+'s costume loading. (Their
alternative memory pool at 0x93620000 is in memory IOS uses on a real Wii, so we keep our own
loader.)

**Status (2026-12-20):** the running match is built and passes on the PC
([S4_DESIGN.md](S4_DESIGN.md)): the Wii is a lockstep GekkoNet peer (online/match/bo_lockstep.c)
that holds up against real GekkoNet with rollback, latency and loss in the tests, and two P+
Dolphins running it played a 1-minute match identically to the end. The Wii test
([S4_WII_TEST.md](S4_WII_TEST.md)) is next; the menus half (PPOnline.rel, matchmaking lock-in) is
not started, so matches are still set up by hand on both machines.

**Carried from S3 (2026-12-20):** the Wii says `hold_after`, so a Dolphin host sets `holds_until` 140
and every machine keeps feeding the barrier hold buttons through game frame 139 (GameplaySession.cpp
8254, 13023); without it the game diverges from frame 120. And a Dolphin drops a peer whose control
messages stop for 7.2 s before GekkoNet starts, so the Wii must keep sending in every wait. An
independent review found S3's PC test against upstream faithful on the success path, but it never
runs a timeout or leave against upstream logic: only a live Dolphin run settles those.

### S5: Unranked

On the real Brawl Online server, against real players. **Gate:** ten games across stages with the
Wii keeping pace and no desyncs.

## Worth raising with the Brawl Online owners

Not blockers for building, but they decide how smoothly it fits:

- An `engine` id for the Wii (`wii`), and how app versions should work for it: their mm refuses
  builds older than their update feed (V).
- Making the Wii the host when it plays a Dolphin player (mm makes ticket order 0 the host,
  `server/crates/mm/src/engine.rs`); that would spare the Wii the joiner's task relink.
- A heads-up before netcode changes, since every bump breaks the Wii client until it follows.
