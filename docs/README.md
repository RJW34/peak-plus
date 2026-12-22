# Documents

Peak+ was built in stages (S0 to S4 in [MATCH_PLAN.md](MATCH_PLAN.md), then PPOnline on the Wii),
and each stage left a design note or a test record. They're kept because the reasoning and the
measurements are still useful, but many describe a state the project has moved past. This list says
which is which. Dates are 2026.

**V** in a document means something was read in code, a log or a file, or measured; **I** means it
was inferred.

## Current

| Document | What it's for |
|---|---|
| [PPONLINE_ON_WII.md](PPONLINE_ON_WII.md) | The main record: how Brawl Online's PPOnline runs on a Wii with Peak+ as its backend, every stage's build and test, the real-Wii crashes and their fixes, the tests against Brawl Online's real client, and what's open. Its last sections are the newest state. |
| [AUTO_UPDATE_PLAN.md](AUTO_UPDATE_PLAN.md) | How a Wii keeps up with Brawl Online's updates: the design, "As built" (where the code differs), and the status of each phase. The Wii updater (its own module, `PPWUPD.rel`, run by PPS1 at boot before the game: the screen stays black while it checks and installs, and the same boot runs what it installed; the measured hold times and limits are in "As built" and section 5, the Network heap in watch item W1), PPS1's slot choice and rollback, the signing tool and a manual-only release workflow are built and tested on the PC and in Dolphin (2026-12-21); a real Wii (the early network start, its timing, card writes), the mirror, the release key and BO's `wii` rule are open. |
| [MATCH_PLAN.md](MATCH_PLAN.md) | The plan from the first matchmaking test to a real match (stages S0 to S5), why the Wii plays lockstep, and the items to raise with Brawl Online's owners. S0 to S4 are done; S5 (Unranked on their real servers) isn't. |
| [WII_CLIENT_PROTOCOL.md](WII_CLIENT_PROTOCOL.md) | What a Wii client has to say to Brawl Online's servers and to the other player, and what real hardware needed that Dolphin never showed. |
| [S4_WII_TEST.md](S4_WII_TEST.md) | Test procedures: the local servers, two P+ Dolphins with their own SD cards and test accounts, and the PPOnline stage 2 and 3 runs. Its sections before "PPOnline stage 1" (S4 rounds, the Option B glue on P+'s offline character select) are historical. |
| [S4_DESIGN.md](S4_DESIGN.md) | The running match: lockstep, input delay, the countdown, quitting and the game set. The design `online/match/bo_lockstep.c` and `bo_session.c` still follow. |
| [S3_DESIGN.md](S3_DESIGN.md) | The match start (the start barrier, the setup hash, the host's sync block, the joiner's task relink), still what `bo_start.c` and `bo_session.c` do. |

## Historical

Accurate for their date, superseded since. Read them for the measurements and the reasoning, not
for the current state.

| Document | Date | What it was, and what replaced it |
|---|---|---|
| [PLAN.md](PLAN.md) | 12-18 | The first look at both upstreams and the spike that decided whether this could work. Replaced by MATCH_PLAN.md. |
| [S1_TEST.md](S1_TEST.md), [S1_RESULTS.md](S1_RESULTS.md) | 12-19 | The PPS1 sync test: does a Wii compute a match exactly like Dolphin? S0 closed on 12-20 on a 1-minute match identical on a Wii and two Dolphin runs (MATCH_PLAN.md S0). PPS1 still carries the recorder: under PPOnline it is armed only for the session's matches, and a Wii has no memory left for it in a match. |
| [S1_NET_TEST.md](S1_NET_TEST.md) | 12-20 | A datagram every frame without slowing the game: passed on a Wii (8-minute match, 0 slow frames). |
| [S3_CAP_TEST.md](S3_CAP_TEST.md), [S3_WII_TEST.md](S3_WII_TEST.md) | 12-20 | The Wii's link capacity for the start barrier's message, and the first match start on a Wii against a P+ Dolphin. Both passed. |
| [S4_MENUS_RESEARCH.md](S4_MENUS_RESEARCH.md) | 12-20 | The menus half of S4: Option A (PPOnline) against Option B (glue on P+'s offline character select). Option B was built first (`online/wii/lobby.cpp`); Option A, in PPONLINE_ON_WII.md, replaced it. |
| [CSS_ONE_PLAYER.md](CSS_ONE_PLAYER.md) | 12-20 | Why P+'s Versus character select wouldn't start with one fighter (Option B only). |
| [COSTUME_MEMORY.md](COSTUME_MEMORY.md) | 12-20 | Why big costumes froze a load with the network module in memory, and the fix PPS1 still carries (costume scratch moved out of the Network heap). |

## Test configs and tools

- `online/wii/s3_configs/` and `online/wii/s4_configs/`: `ppw_net.json` files for the S3 and S4 test
  runs (a hand-set host and joiner, generated test input, the Option B session). They aren't needed
  to play: a player's `ppw_net.json` holds only the account (README.md, "Your account").
  `ppo_play_template.json` is the one the PPOnline runs used.
- `tools/s1_compare.py` compares two PPS1 recordings; `tools/s1_echo.py` and `tools/s3_cap.py` are the
  PC ends of the S1 and S3 network tests; `tools/gct_wii.py` turns a P+ Dolphin codeset into the
  Wii's; `tools/bo_real_dolphin.ps1` starts Brawl Online's own Dolphin against the local servers;
  `tools/upstream_check.py` is what the GitHub workflow uses to report upstream changes;
  `tools/sign_manifest.py` writes and signs the auto-updater's manifest (AUTO_UPDATE_PLAN.md), and
  `.github/workflows/release.yml` (manual only) builds and signs a release without publishing it.
