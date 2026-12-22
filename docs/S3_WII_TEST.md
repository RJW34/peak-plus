# Testing S3 on a Wii: one session against P+ Dolphin

Stage S3 of [MATCH_PLAN.md](MATCH_PLAN.md), the gate in [S3_DESIGN.md](S3_DESIGN.md) section 6. The
design planned a replay tool (`s3peer`) for this; it was never built. This test is the design's
step 8 instead: the Wii and a live P+ Dolphin 3.2.1b with the same module, in one Direct session
over the LAN. It checks more than the replay would have (both sides are live), and the recordings
compare with `tools/s1_compare.py` as the two-Dolphin run did.

**Passed so far (2026-12-20):** two P+ Dolphins on one PC, host and joiner, 1-minute match:
recordings identical over all 3855 frames (`D:\pplus-sd-20261219\pps1_runs\s3_two_dolphin_session\`).

## Result (2026-12-20): passed, both roles

| Round | Wii | Dolphin | Barrier | Start barrier | Recordings |
|---|---|---|---|---|---|
| 1 | joiner | host | passed (Wii applied the host's sync block) | 109 ms on the Wii | IDENTICAL, 3855 frames |
| 2 | host | joiner (`-u C:\t\pplus-dolphin2\user`) | passed (Dolphin applied the Wii's sync block) | 82 ms on the Wii | IDENTICAL, 3855 frames |

Both rounds: setup key 103fd1415539571f on both sides, screen byte pinned to 0xC0, match end at
game frame 3856, no send or receive errors, longest gap between polls 17 ms, the Network heap's
largest free block 313,248 bytes after the match load. Archived in
`D:\pplus-sd-20261219\pps1_runs\s3_wii_joiner_round1\` and `s3_wii_host_round2\`.

Not covered:
- ~~The relink moved 0 task lists.~~ Round 3 (same day) ran it: the Wii as joiner took a detour
  (picked and dropped other characters, backed out to the main menu, visited another menu, lingered
  on the stage select) while the Dolphin host went straight to the match. The Wii relinked 3 task
  lists into the host's order (20 guest writes changed, 153 unchanged, none refused), passed both
  barriers, and the recordings were IDENTICAL over all 3855 frames
  (`D:\pplus-sd-20261219\pps1_runs\s3_wii_joiner_relink\`). Whether the match would have stayed
  identical without the relink was not tested: Brawl Online found the order harmless in one case
  (gameplay-rollback-status.md:87) and relinks anyway, as we do. P+'s character select gives P1 its
  character before a CPU can be added, so the "other order" step of upstream's recipe cannot be
  done by hand.
- Inputs from frame 120 are generated on each machine, not exchanged (S4).
- Datagram counts are per session, not per match: round 2's Dolphin joiner sent 13,160 over 642 s,
  540 s of them calling the Wii before it was on. The Wii host fell back to a synchronous send 308
  times (fast send busy), with no errors. Per-phase counts would say more.

## What is on the card

| File | What |
|---|---|
| `/Project+/pf/plugins/PPS1.rel` | PPS1 0.3: the recorder plus the loader for the module (replaces the old `PPWNET.rel` plugin) |
| `/Project+/pf/ppwnet/PPWNET_main.rel` | the network module with the Brawl Online session |
| `/Project+/ppw_net.json` | the session config: `s3_configs/joiner_wii.json` or `host_wii.json`, with this PC's address |

`"waitSeconds"` (new): how long a side waits for a peer it has never heard. Upstream's 20 s suits
matchmaking, where both sides are already up; here the two machines boot by hand, so the configs
wait 600 s (Wii) and 3600 s (Dolphin).

## The match (both machines the same)

The joiner takes the host's match setup, but both sides must still pick the same match, or the
barrier stops with "match setup differs":

- Rules: **Time, 1 minute**, items as they are on both (default)
- **P1: Fox**, human, on the GameCube controller in port 1, as in the S0/S1 runs
- **P2: CPU Falco, level 9**
- Stage: **Battlefield**

From frame 120 PPS1 plays Fox with its generated input on both machines, so the controller can be
put down once the match starts. The inputs are made on each machine, not sent: S3 checks the match
start, not input exchange (that is S4).

## Round 1: the Wii as joiner

1. Card in the Wii, boot P+ as usual (HOME is blocked while the module is loaded: exit by reset).
2. About 20 s after the boot the module loads and connects to the Dolphin host on the PC. Nothing
   shows on the Wii's screen; the PC side sees it.
3. Pick the match above. On the stage select, press A on Battlefield. The Wii waits up to 60 s at the
   start for the PC (a frozen first frame is expected), and the PC starts its side when it sees the
   Wii arrive.
4. Let the timer run out. After the results screen, back to the character select is fine. Power off
   or reset, card to the PC.

## Round 2: the Wii as host

The card's `ppw_net.json` becomes `host_wii.json`; the Dolphin on the PC becomes the joiner with
`joiner_dolphin_lan.json` and the Wii's address. Same match, same steps.

## What is checked afterwards

- `pps3_log.txt` on both sides: connected, barrier (setup keys equal byte for byte), countdown,
  start barrier, running, the match end; the Network heap's largest free block through the match
  load (Dolphin: 581,504 at the barrier, 313,472 from the countdown, upstream bug #75), the longest
  gaps between polls, send and receive errors.
- `python -I tools/s1_compare.py` on the two `pps1_m00.bin`: IDENTICAL over every frame is the pass.
  The first differing frame otherwise says what the start did not cover.
