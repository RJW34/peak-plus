# Auto-update for Wii players: plan (2026-12-21), phases 1a-1e and 2a built, update before play

The owner's question: Brawl Online (BO) will keep changing; can Wii players stay on the current
build without copying files to the SD card by hand each time? Short answer: yes, but auto-update is
only half of the job. Today BO's matchmaking refuses every client that is older than BO's newest
launcher release, and BO releases about twice a day. So without a change on BO's side, a Wii would
be locked out several times a day no matter how fast it updates. The other half is a version rule on
BO's matchmaking (mm) that holds a Wii to *our* newest release, as BO already does for
EmissaryRecomp.

This document started as a design only. Phases 1a-1e and 2a are now built and tested on the PC and
in P+ Dolphin (2026-12-21). The updater has since moved into its own module that is in memory only at
boot (watch item W1), and then (owner's decision, 2026-12-21) to **before the game**: PPS1 holds the
boot while it checks and installs, and the same boot runs what it installed. Section 5 gives the
status of each phase and what only a Wii can show, and "As built" below lists where the code differs
from the design. No BO server was contacted: the
history below comes from BO's public GitHub repository and the owner's own launcher log. Marks:
**V** = read in code, logs or git history here; **I** = inferred, not measured.

Paths: `U:` = `upstream/brawlonline.net/` (pinned at 9e3d7a6, `upstream.lock`). `BO:` = the
full-history clone `C:\t\bo-latest` at 76cd2fd (2026-12-20, made unshallow for this document).

## Recommendation in brief

1. **Gate.** Ask BO's owners to hold `engine: "wii"` to Peak+'s latest GitHub release, read from its
   `manifest.json` `brawlOnline` field. This is their EmissaryRecomp mechanism
   (`BO:server/crates/mm/src/versions.rs` `EMISSARY_RELEASE_URL`) pointed at our repository. Then
   a BO launcher release no longer locks the Wii out. Only a real incompatibility does: a
   `NETCODE_VERSION` bump, which mm already enforces by pairing only equal netcodes.
2. **Wii client.** As built, the updater is its own module, `PPWUPD.rel`, run by PPS1 at boot
   before PPOnline and the main module are linked: it starts the network, fetches a manifest over
   plain HTTP, checks its Ed25519 signature against a public key compiled into the module, and
   streams the files to an inactive slot folder on the SD card, checking SHA-256 as it goes. It
   writes the slot's `installed.txt` last. PPS1 then unlinks it, frees its memory and loads the
   newest valid slot, so a release installed at boot runs in that same boot ("As built"). A slot that never confirms a good boot is rolled back to the
   other slot, and to the hand-installed files as the last resort.
3. **PPS1 itself** is not auto-updated in the first version. Syriinge loads it from
   `pf/plugins/*.rel` before anything of ours runs, so nothing could roll it back. A release that
   needs a newer PPS1 says so on the Wii. A later phase can split PPS1 into a small frozen
   bootstrap plus an updatable body.
4. **Hosting, $0.** GitHub Releases is the record. A plain-HTTP mirror is needed because the Wii
   has no usable TLS: GitHub Pages on a custom subdomain with "Enforce HTTPS" off, or a Cloudflare
   Worker as the fallback.
5. **Pipeline.** Turn `track-upstream.yml` back on, extended: on each new BO commit, build all three
   files, run the PC suite and `upstream_check.py`, then either publish a signed **beta** release
   (only PPOnline changed, everything green) or open an issue (a file we port changed, or a test
   failed). **Stable** releases need the owner's approval in a GitHub Environment, after a Dolphin
   check against BO's real client on MIRAIDON.
6. **Cost.** About 1,000 lines of ours plus a vendored Ed25519 verifier for the Wii side, and about
   300 lines of YAML, Python and JS for the pipeline. One last manual SD install of PPS1 and the
   main module, then automatic updates from there.

## As built (2026-12-21): where the code differs from this design

The design below is kept as written; these are the places where building it changed it. Each is
also noted where it applies.

- **Update before play** (owner's decision, 2026-12-21: "it should scan for an update and then
  perform the update if it's available before the player gets into the game"). The updater is its
  own module, `PPWUPD.rel` (`online/wii/update.cpp`, `update_tcp.c`, the portable `update.c`,
  `update_slots.c`, `crypto/`, `json.c`; rel id 21300), in `pf/ppwnet/` and in every update slot, so
  the signed manifest, the hashes and the rollback cover it as they cover the other two files.
  - *Where the boot holds.* Inside PPS1's own plugin load (`ppo::load`, `runUpdater`), after the slot
    choice has been written to `boot.txt` and before `PPOnlineMain.rel` is linked. Syriinge's
    `sy_core` loads plugins from a `gfTask` process function (`fn_80017C38`, hooked at 0x80018074 by
    P+'s `Syringe.asm`) in the game's first main-loop passes: PPS1 logs **2** for the persistent
    frame counter there (`ppo_loader.txt` "game frames before this plugin's load 2"), after
    `common2.pac` is read (frame 1) and before the boot scene reads Brawl's saves, so the screen is
    **black** while it holds (a capture of Dolphin's window 20 s into a held boot shows a black
    frame; after the hold the game went on to its menus). It is the only point that works:
    PPOnline's `Rel` hooks are applied only to modules linked after it (`sy_core`'s `applyRelHooks`
    for already-loaded modules is commented out), so PPOnline must be linked during this plugin load,
    and a release that changes PPOnline must therefore be on the card before it.
  - *Memory.* PPS1 takes one 192 KB block of the Network heap (which exists at plugin load: its
    largest free block is 1,324,896 then, as before), reads the file into its start and makes a
    `gfMemoryPool` (`gfMemoryPool::create` 0x800259A4) of the rest for the module's one
    `gfModule::create` block. It calls `step()` in a loop, 1 ms apart (`OSSleepTicks`, so the game's
    other threads run), until the check is over or 90 s have passed, then `stop()`, `result()`,
    `OSUnlink` (0x801DDEAC; nothing imports from the updater), invalidates the block's instruction
    cache and frees it. The heap is then exactly as it was before (`ppwupd_loader.txt` logs its free
    list: 1,324,896 in one block in every run) and PPOnline and the main module are linked where they
    would be without the updater. Nothing of the updater is in memory after the plugin load.
  - *The network.* The updater starts it itself, on its own `/dev/net/ip/top` descriptor: the
    WiiConnect24 start when `ppw_net.json` says `"nwc24"`, the SO start, then the address, asked for
    every 16 ms (the code is `ppw_net_wii.c`'s, ported). Nothing stays resident for it: the main
    module, linked 20 s later as before, starts the network again in its own way (in Dolphin its
    starts then return 0 again; on a Wii, IOS has the network up already and the main module's start
    may answer differently: it does not check the SO start's result and goes on to the address, but
    that has not run on a Wii). This was chosen over keeping a network module or PPS1 code resident:
    nothing is added to the Syringe heap (4,256 bytes left with this PPS1) or to the match-time
    Network heap.
  - *After an install* PPS1 chooses the slot again (the same boot's record, no second try counted),
    links the new release's `PPWUPD.rel` once without running it (a slot boot confirms only when its
    updater linked), and links PPOnline and later the main module from the new slot. Dolphin: the
    plugin named in `ppo_loader.txt` is the new release's (`"PPOnlinA"`, a test build) in that boot.
  - *Limits* (`update.cpp`, `s1.cpp` `UPD_HOLD_MS`): no `updateUrl`, `"update": false` or no account
    (`server`, `uid`, `playKey`) means no network start and no wait; the network must have an address
    within 15 s of the first step (`NET_MS`; four real-Wii starts took 4.4-10.5 s, `ppw_net_log.txt`),
    a server must accept within 5 s (`CONNECT_MS`) and never go 8 s without sending (`SILENT_MS`), and
    PPS1 cuts the whole check at 90 s (a 657 KB release at 7.3 KB/s). Each ends the check as failed,
    with the reason in `ppw_update.txt`, and the boot goes on with what is installed. They are
    constants, not settings: no one has needed to change them, and `"update": false` turns the wait
    off. Not bounded: the WiiConnect24 start, the SO start and a DNS lookup are synchronous IOS calls
    (the WiiConnect24 start took 4.1 s on the Wii); if IOS never answered one, the boot would hang
    there (section 6, decision 11).
  - *What it costs an offline player* with an account and an `updateUrl`: up to about 15 s of black
    screen per boot (the network start's own time counts inside the 15 s). Without an `updateUrl` or
    an account: reading and linking the 64 KB file, about 3-6 ms in Dolphin (the plugin load took
    25 ms without `PPWUPD.rel` and 28-31 ms with it).
  - *Without a `PPWUPD.rel`*, or with one cut short or not the updater (PPS1 checks the REL's tables
    lie inside the file before `OSLink` reads them, and the table's magic and version after), the
    game boots and plays as before and checks nothing.
- **TCP is synchronous non-blocking, not async** (1a). `ppw_tcp_*`, now in the updater's
  `online/wii/update_tcp.c` on the updater's own `/dev/net/ip/top` descriptor, set the
  socket non-blocking (`FCNTL`) and call the ioctls synchronously at each step (1 ms apart): `CONNECT` again
  until 0 or `EISCONN`, `SENDTO` without flags (real IOS refuses `SO_MSG_NONBLOCK` on send), and
  `RECVFROM` with `SO_MSG_NONBLOCK`. No async ioctl, no thread. DNS (`ppw_resolve`, as mm uses it)
  blocks for its lookup; every test so far used an address.
- **Paths.** The Wii reads `<updateUrl>/<channel>/manifest.json` and `manifest.sig`. A file's `url`
  is either an absolute `http://` URL or relative to `updateUrl`, so one signed manifest works on any
  mirror; `tools/sign_manifest.py` writes them as `f/<sha256>.rel`, shared by the channels. `https://`
  and other schemes are refused (no TLS on the Wii).
- **`pps1` and `api`** (2.3, 2.7). `PPW_API_VERSION` is 6 (4: PPS1 loads slots and keeps `boot.txt`;
  5: the updater is its own module and PPS1 confirms the boot; 6: the updater runs before the game,
  and the table magic is "PPW6", so a development PPS1 of 4 or 5 refuses a main module of 6). PPS1 accepts a main module whose
  table is its own version **or newer**, so later releases can add calls at the end of the table and
  still run on this PPS1. The manifest's `pps1` is the oldest PPS1 a release runs with
  (`PPW_PPS1_NEEDED`, 6 today: an older PPS1 would run the updater on the menus, after the game
started); PPS1
  skips a slot that needs more, and the updater does not download it. A release is exactly three
  files (`PPWNET_main.rel`, `PPWUPD.rel`, `PPOnlineMain.rel`); a manifest with any other set is
  refused.
- **One serial for every channel** (2.10). A Wii takes a manifest only when its channel is the
  configured one and its serial is above every release on its card and is not the one marked bad.
  The design's "switching from beta back to stable allows one install of a lower serial" would need
  PPS1 to know the channel; instead a player who switches back keeps the beta release until a stable
  one with a higher serial comes out.
- **The hand-installed files are serial 0.** A slot always wins over them. So a player who installs a
  newer release by hand while slots exist keeps running the slots: delete `pf/ppwnet/slot1` and
  `slot2` when installing by hand (README). The first boot after a manual install downloads the
  same release into a slot again, which is harmless.
- **Confirming a boot** (2.6 step 5). PPS1 writes `confirmed 1` (`confirmStep`; the updater is gone
  before the game starts, so it is not the updater's job) after 1,800 loop passes (30 s)
  outside matches since the main module linked, once the main module's network is up or known not to come up
  (no account, or its start failed); while it is still starting, after 7,200 passes (120 s). Without
  that rule a player without a network would roll back every release. Only the PPOnline mode
  confirms, and a slot boot only when its updater linked: a release whose PPOnline, main module or
  updater does not link is never confirmed, and is rolled back, which is the point.
- **The CSS lines** (2.8). `GET_ONLINE_STATUS` state 2 is not used: it locks the modes with no text
  at all. The lines come on mm's refusal instead (`ppo_serve.c` `fail_refused`). With the update
  installed before the game there is no "downloaded, restart" case any more; what is left:
  "Peak+ vX must be installed by hand: see github.com/RJW34/peak-plus." (this boot's check found a
  release that needs a newer PPS1), "Peak+ could not check for updates at boot. Restart Project+ to
  try again." (this boot's check failed: no network, server down, a cut download, a bad signature),
  else "Brawl Online changed and Peak+ is not updated yet. Try again later.", and BO's netcode line
  with " Peak+ is not updated for this yet." added. The first two come from what the boot's check
  found, which PPS1 keeps and the main module asks for (`PpwHost::update`, `netprobe.cpp`
  `ppoUpdateLine`).
- **Configuration** (2.10). `"update"` is on by default in every build. There is **no compiled-in
  address**: until a mirror is chosen (section 6, decision 2) a Wii checks nothing unless its
  `ppw_net.json` has `"updateUrl"`.
- **Code size** (1e). PPS1 grew by 16.2 KB over the pre-updater build, not 3-4 KB: the slot files'
  parser, SHA-256 and the slot choice (9.3 KB), then the updater's link, run, unlink, heap log and
  the boot confirmation. Its 44,832-byte ask leaves 4,256 bytes free in P+'s 64 KB Syringe heap
  (PPS1 logs it): PPS1 cannot grow much more without the bootstrap split (2.7 B). Section 5 has the
  figures.

## 1. What must match Brawl Online, and how often it changes

### 1.1 How BO releases (V)

- Every push that touches `dolphin/**`, `launcher/**`, `game-code/**` or `tools/gamecode/**` runs
  `client.yml`, which publishes a new launcher `0.2.<run - 142>` (`U:docs/ci.md:13`, `:52`). BO has
  no git tags. The version exists only in CI.
- The launcher updates itself at start ("restart to update", `U:docs/ci.md:48`). The owner's
  `%APPDATA%\Brawl Online\logs\main.log` shows Dolphin 0.2.8 installed on 2026-11-25, and 0.2.49,
  0.2.58, 0.2.59, 0.2.63 and 0.2.64 installed by 2026-12-20. That is **56 releases in 25 days, about
  2.2 a day**.
- **mm locks out every older client at once.** "A game older than its platform's newest build may
  not play online" (`versions.rs:1-6`). The feed folder is re-read every 10 s (`engine.rs:158`
  `FEED_REFRESH`), and an outdated client is refused at `hello`, at tickets and at a room's ready
  (`engine.rs:2134`, `:2296`, `:2405`) with "Close Dolphin and update to 0.2.N" (`U:docs/ci.md:52`).
  A set already being played is not interrupted: the check runs only at those three points.
- **The exception is EmissaryRecomp.** A client with `engine: "emissary"` is held to the newest
  recomp release, read from that release's GitHub `manifest.json`, `brawlOnline` field
  (`versions.rs:8-19`, `:56-91`). "So a launcher release does not make an unchanged recomp out of
  date: a recomp is held to the newest recomp release, which needs building again only when its
  core changes." That is exactly the rule a Wii needs (section 4).
- For an engine or platform without a feed, `FeedVersions::required` (`versions.rs:160-182`) holds
  the client to the oldest feed at or above its own `appVersion`. Our `platform`/`engine` are
  `"wii"` (`online/mm.c:126-129`) and our default `appVersion` is 0.1.0
  (`online/ppo_serve.c:263`), so production mm refuses us today. Any fixed number is refused after
  the next BO release.

### 1.2 What has to match for a game to work

| Piece | Where it is on the Wii | If it does not match | Can CI rebuild it alone? |
|---|---|---|---|
| `NETCODE_VERSION` (2 since 2026-12-01, `BO:core/include/BrawlOnline/Engine.h:61`) | constant sent in our ticket (`mm.c`, `ppo_serve.c:265`) | mm pairs only equal netcodes. Direct ends both tickets with "<code> plays a newer/older version" (commit 5991ddbc) | no: a bump means the session changed, and a person ports it |
| Session protocol and semantics (`core/src/Rollback/GameplaySession.cpp`, GekkoNet, `PeerData`) | our re-implementation: `online/match/bo_*.c` | negotiated features degrade (BO sends a new message only to peers whose state says they take it). A one-sided semantic change shows up as "setup differs" at the barrier or a desync | no. But the PC suite builds BO's own GekkoNet, `PeerData.cpp` and functions copied out of `GameplaySession.cpp` against ours (`online/match/test/build_tests.cmd`, `extract_upstream.py`), so many breaks show up as red tests |
| PPOnline game code (menus, `setupMatch`, rules, stage select) | `PPOnlineMain.rel`, built **unchanged** from `U:game-code/PPOnline` (`online/ppo/build.sh`) | a different match setup gives "setup differs" at the barrier (the setup key hashes the setup block). Our P+-only 9e3d7a6 build played BO's full 76cd2fd build in sync (`docs/PPONLINE_ON_WII.md`, last section) | **yes**: same source, upstream's own toolchain |
| PPOM mailbox contract (`ppom.h`, `GameBridge.cpp`) | `online/ppo_serve.c`, `online/wii/ppo_backend.cpp` (versions 12..15) | PPOnline locks its modes or misreads answers. The block keeps compat headers down to `OLDEST_CORE_VERSION` (12, unchanged since 2026-11-26), so a newer PPOnline still offers a v15 view | partly: CI can fail the build when `OLDEST_CORE_VERSION` rises above our `MAX_VERSION` (15) |
| mm protocol (`server/crates/common/src/proto.rs`) | `online/mm.c` | new fields are `#[serde(default)]` so far | no, but changes are rare (4 commits in December) |
| P+ build and codeset (P+ 3.2.1; BO's `game` key `Project+:<hash>`) | the player's SD card | barrier refusal. BO moved everyone from 3.2.0 to 3.2.1 once (`U:docs/design/pplus-versions.md`) | no, and out of scope: a P+ update is about 2 GB of card files |
| Our backend: `PPWNET_main.rel` and PPS1 hooks | `pf/ppwnet/`, `pf/plugins/PPS1.rel` | — | yes, whenever ours changes |

### 1.3 BO's history (V, `git log` in `BO:`)

Commits touching each path:

| Path | Oct 2026 | Nov 2026 | Dec 1-20 |
|---|---|---|---|
| `game-code/PPOnline` | 171 | 46 | 117 (on 17 of 20 days) |
| `game-code/PPOnline/include/ppom.h` | 56 | 21 | 21 |
| `core/src/Rollback` (the session; created 2026-11-14) | — | 32 | 31 (on 15 of 20 days) |
| `core/src/Online/GameBridge.cpp` (PPOM's Dolphin side) | — | 18 | 33 |
| `server/crates/common/src/proto.rs` | 19 | 4 | 4 |
| GekkoNet (`dolphin/.../Brawlback/include/gekkonet`) | 15 | 2 | 1 |
| `game-code/lib/BrawlHeaders` (the symbol map) | 0 | 0 | 0 |
| `launcher` | 309 | 256 | 996 |

Version constants:
- **`NETCODE_VERSION`**: introduced at 2 on 2026-12-01 (5991ddbc). There has been one hard break,
  launcher 0.2.17 on 2026-11-30 (frame-end present, countdown input v2): old and new builds failed
  at the barrier. The field exists so mm can keep such builds apart.
- **`SIM_VERSION` / `COUNTDOWN_INPUT_VERSION`**: changed 2026-11-30 (87aafe392) and 2026-12-14
  (56b9affe). The second was deliberately negotiated: "Only when every player's build says cdl ...
  so the setup hash and NETCODE_VERSION do not change."
- **PPOM `VERSION`**: 1 to 15 between 2026-10-07 and 2026-12-11. Weekly in October, then v14 on
  11-28 and v15 on 12-11.

What this says: BO changes the code a Wii runs almost every day, but rarely in a way that stops old
and new builds playing each other. Their practice is negotiated features, compat headers and a
netcode bump only for real breaks. The changes that matter to a Wii are, roughly:
- a netcode break, about once in three months so far;
- PPOnline match-setup changes that would make a stale Wii hit "setup differs":
  `online_match.cpp` (`setupMatch`) changed in 21 December commits, and the 2026-12-11 alternate
  stage change is one example **I**;
- session fixes that both sides need (2026-12-07 "a session's magic is random", 2026-12-11 the
  task-id freeze) **I**.

### 1.4 What BO changes that does not matter to the Wii

The launcher (most of the churn: 996 commits in December), the website, Ranked, rooms and 2v2 UI
beyond the mm protocol, replays, spectating, chat, Discord activity, Dolphin video and input,
EmissaryRecomp, and the other games (vBrawl, Cobalt, REX). None of these is in what a Wii runs or
sends. They do still move mm's version gate today, and that is the problem section 4 fixes.

### 1.5 Two separate problems

1. **The gate.** mm refuses on version number, about twice a day. Auto-update cannot fix this
   unless we re-release on every BO release and claim BO's version. That claim needs BO's consent
   either way (`docs/PPONLINE_ON_WII.md`, "Our client on BO's production servers"). The fix is a
   `wii` rule on mm (section 4).
2. **Real compatibility.** It comes from netcode, session semantics and PPOnline's setup. It needs a
   new Peak+ release now and then. Some are automatic (PPOnline rebuilds), some need a person or
   agent (session ports). Auto-update makes sure every Wii has that release within one boot.

## 2. The Wii side

### 2.1 Where the check runs

**In the main module, after the network is up, on the menus only. The update takes effect at the
next boot.**

*As built this was reversed* (owner's decision, 2026-12-21; "As built", first item): the check runs
in PPS1's plugin load, before the game, and the update takes effect in the same boot. The bullets
below are the original reasoning. The cost they name (5-10 s of black screen on every boot with a
network) is the price of updating before play; the crash risk of starting the network that early on
a real Wii is still untested (section 5).

- PPS1 runs inside Syriinge's plugin load at boot (`s1Install`). It links `PPOnlineMain.rel` there
  (`ppo::load`). It links `PPWNET_main.rel` at the first loop top after 1,200 passes, about 20 s,
  outside a match (`onLoopTopBody` -> `loadMain`, `s1/source/s1.cpp:1128`) **V**. The network starts
  only in the main module: an NWC24 start, an SO start that takes about 4 s on IOS56, then DHCP
  (`online/ppw_net_wii.c`, `docs/WII_CLIENT_PROTOCOL.md` "Measured on a real Wii") **V**.
- A check in PPS1 before the modules load would have to bring the network up inside the plugin
  loop. That means 5-10 s of blocking on every boot, on the code path that has crashed on real
  hardware before. Rejected.
- PPOnline installs its hooks at boot and cannot be swapped in a running game. So a downloaded
  update applies at the next boot, as BO's launcher does ("restart to update").
- Timing: the main module is up about 20 s after boot plus about 4-6 s of network start. The
  manifest is about 1 KB and the files about 600 KB. The update should be on the card before most
  players reach a search **I**, depending on IOS TCP throughput, which has not been measured.
- The check never runs in a match, and it pauses while a session exists (searching, connected, in a
  set). It runs once per boot, again every 30 minutes on the menus, and at once when mm refuses us
  as outdated.

### 2.2 Transport: plain HTTP plus a signed manifest

- **No TCP or HTTP client exists yet.** `ppw_net_wii.c` speaks only UDP to `/dev/net/ip/top`
  (SOCKET, BIND, SENDTO, RECVFROM, GETHOSTBYNAME) **V**. IOS has TCP on the same device:
  `SOCK_STREAM`, `IOCTL_SO_CONNECT` 0x04, `IOCTL_SO_FCNTL` 0x05 for non-blocking, and `POLL` 0x0B,
  numbered as in libogc's `network_wii.c`. Our existing defines match that table **I**. Async
  ioctls are already in use (`IOS_IoctlAsync` 0x80212C08), so the client can be a state machine run
  once per frame, in the style of `ppw_net_ready`, with no thread.
- **HTTPS is not practical.** IOS's own `/dev/net/ssl` is believed to offer only TLS 1.0 with old
  RSA ciphers **I**. GitHub and Cloudflare's defaults refuse that, and it would also need root-CA
  handling and possibly SNI. An embedded TLS 1.2 stack (BearSSL class) would cost roughly 40-70 KB
  of code and 25-35 KB of RAM **I**, in a Network heap that has about 113 KB left in a session
  (`docs/PPONLINE_ON_WII.md`, "The Network heap on the Wii").
- **Integrity comes from the signature, not the transport.** The manifest carries each file's
  SHA-256 and is signed with Ed25519. The 32-byte public key is compiled into
  `PPWNET_main.rel`. A tampered file, a man in the middle or a compromised mirror can only make the
  Wii skip the update. The files are public, so privacy is not a concern. Verify cost: one Ed25519
  check per manifest, believed to take well under a second on Broadway **I**; measure it in Dolphin
  and on the Wii.
- **Downgrade guard.** The manifest has a `serial` that only grows. The Wii refuses a serial lower
  than or equal to the one installed, so an old signed manifest cannot be replayed. Pulling a bad
  release means publishing a higher serial with the older files.

### 2.3 The manifest

`manifest.json` (parsed with our `online/json.c`) and `manifest.sig` (64 raw bytes: the Ed25519
signature over `manifest.json`'s exact bytes), one pair per channel:

```json
{
  "format": 1,
  "serial": 38,
  "channel": "stable",
  "version": "v0.4.1",
  "brawlOnline": "0.2.64",
  "brawlOnlineCommit": "76cd2fdaa0bb39114a8dab342e7c281874c5ae35",
  "netcode": 2,
  "ppom": 15,
  "api": 3,
  "pps1": 6,
  "notes": "Follows Brawl Online 0.2.64: alternate stages online",
  "files": [
    {"name": "PPWNET_main.rel",  "size": 229808, "sha256": "…", "url": "http://<host>/f/<sha256>.rel"},
    {"name": "PPOnlineMain.rel", "size": 365368, "sha256": "…", "url": "http://<host>/f/<sha256>.rel"}
  ]
}
```

- `version` and `brawlOnline` use the names and format of EmissaryRecomp's manifest (`v` plus three
  numbers, and a BO release number), so mm's existing `emissary_release_tag` and
  `emissary_manifest_version` can read ours unchanged (section 4).
- `pps1` is the PPS1 file version the slot needs (its `PPS1_PATCH`/API). If the installed PPS1 is
  older, the Wii does not install the slot. It shows "this update needs a manual install"
  (section 2.8).
- Files are named by hash, so they never go stale in a cache. Only the manifest has a short cache
  time.
- `notes` is shown on the Wii, at most about 100 characters (PPOnline's error line holds 120 UTF-16
  characters, `ppom.h` `ERROR_LEN`).

### 2.4 SD layout: slots, because the game has no rename

Brawl's file API, as BO's symbol map names it, has `FAFopen`, `FAFread`, `FAFwrite`, `FAFseek`,
`FAFclose`, `FAFstat`, `FARemove`, `FAOpendir`, `FAFsfirst`/`FAFsnext` and
`gfFileIO::gfFACreateDir`, but **no rename** (`U:game-code/lib/BrawlHeaders/RSBE01.lst`, lines
1460, 1735-1745) **V**. So "write `.new`, then rename" is not available. Instead, nothing that is in
use is ever overwritten:

```
/Project+/pf/ppwnet/
  PPWNET_main.rel, PPOnlineMain.rel   the hand-installed files ("factory"): never touched by the updater
  slot1/  slot2/                      PPWNET_main.rel, PPOnlineMain.rel, manifest.json, manifest.sig,
                                      installed.txt (written last: the slot's "valid" mark)
  boot.txt                            PPS1's choice this boot, plus the try and confirm marks
```

`installed.txt` is plain lines, so PPS1 needs no JSON parser:

```
serial 38
version v0.4.1
PPWNET_main.rel 229808 <sha256>
PPOnlineMain.rel 365368 <sha256>
```

The updater writes the new release into the slot that is **not** running:

1. `FARemove(slotN/installed.txt)`. The slot is now invalid, and PPS1 ignores it from here until
   step 4.
2. For each file: open `slotN/<name>` with "w", stream the body in, hash it on the way, close.
3. Read each file back from the card and hash it again. This catches a card that takes the write
   but stores something else. It costs one more read of about 600 KB per update.
4. Write `manifest.json`, `manifest.sig`, then `installed.txt` last.

An interruption anywhere (power, a full card, a pulled card) leaves that slot without
`installed.txt`. PPS1 then skips it and nothing in use has changed. No single write is a "switch"
that could be torn halfway.

### 2.5 Memory during a download

Nothing is downloaded whole into memory. Each TCP receive of up to 8 KB goes to the SHA-256 update
and straight to `FAFwrite`. Transient use is the 8 KB buffer, about 0.2 KB of hash state, one HTTP
header buffer of 1 KB, and the manifest itself, under 4 KB. That is about **16 KB, taken from the
Network heap when the check starts and freed when it ends** **I**. Checking the card copies afterwards
reads in the same 8 KB chunks. The ENet arena (48 KB, static in `ppw_net_wii.c`) is not touched. The
check runs before any session block exists (272,880 bytes, created at a search). So the tight point
is not the download but the updater's **code**, which stays in the main module (section 5, item
W1).

### 2.6 Boot: which slot PPS1 loads, and the rollback

PPS1 (`ppo::load` at plugin load, `loadMain` at about 20 s) picks one folder per boot:

1. Read `boot.txt`. If the last boot tried serial S and never confirmed it, mark the try. One
   unconfirmed try means fall back this boot. Two unconfirmed tries of the same serial mark it
   `bad` until a higher serial arrives.
2. From `slot1` and `slot2`, take the slot with the highest serial whose `installed.txt` is present,
   that is not marked bad, whose `pps1` need is met, and whose files have the listed sizes. Write
   `boot.txt` ("try 38 slot2") **before** linking anything.
3. Link `PPOnlineMain.rel` from that folder. Hash the read buffer PPS1 already holds (it reads the
   whole file before `gfModule::create`), so there is no extra card I/O. About 60 ms for 600 KB on
   Broadway **I**. On a mismatch, use the other slot or the factory files.
4. `loadMain` reads `PPWNET_main.rel` from the same folder, hashing it the same way.
5. The main module writes "ok 38" to `boot.txt` once the network is up and it has run 30 s on the
   menus without a fault. That confirms the boot.

So a release that crashes at boot (BO's PPOnline at boot, or our main module at 20 s) costs the
player one crash. The next boot is back on the previous slot, or on the factory files when no slot
is valid. The updater may try the same serial once more, and after two failures it waits for a
higher one. A crash later, in the CSS or a match, is not rolled back on its own: the fix is a revert
release. A "running/clean" mark around sessions could extend the rollback to those crashes, but it
also needs a rule for players who never play online. Left for later.

PPS1 writes to the card at boot already (`ppo::crumb`, `ppo_loader.txt`), on the Wii too **V**, so
`boot.txt` writes at that point are known to work.

Last resort, with no Wii-side code: deleting `pf/ppwnet/slot1` and `slot2` on a PC returns the Wii to
the hand-installed files.

### 2.7 PPS1 itself

Syriinge loads every `pf/plugins/*.rel` (`U:game-code/lib/Syriinge/source/sy_core.cpp:233`) **V**,
before any of our code runs. A bad PPS1 on the card therefore means P+ boots without online play,
or does not boot, until someone fixes the card on a PC. No updater of ours can roll it back.
Options:

- **(A) Recommended for now: PPS1 is not auto-updated.** It is our own code and stable once the Wii
  path settles. BO's changes land in `PPOnlineMain.rel` and `PPWNET_main.rel`. The PPS1-to-main
  table (`online/wii/ppw_api.h`, `PPW_API_VERSION` 3) has to stay compatible, so new calls are
  added in a backward-compatible way. A release that truly needs a new PPS1 sets `pps1` higher, and
  older Wiis keep their current slot and show the manual-install line.
- (B) Later: split PPS1 into a frozen bootstrap of about 4-6 KB in `pf/plugins`, which only does
  section 2.6, and an updatable PPS1 body linked from the slot into MEM2. PPS1's existing `ThunkApi`,
  which already gives PPOnline long-branch hook thunks, would move into the bootstrap. This is a
  real refactor (about 400-600 lines touched) on the code that produced all three real-Wii crashes,
  so it is only worth doing if PPS1 keeps changing.
- (C) Rejected: overwrite `pf/plugins/PPS1.rel` in place. Without a rename, a power cut during that
  write leaves a truncated plugin that Syriinge still tries to load.

**One PPS1 change is needed anyway, in the first manual install:** `MAX_MAIN` is 256 KB
(`s1/source/s1.cpp:1394`), and `loadMain` refuses a main module of that size or larger.
`PPWNET_main.rel` is 229,808 bytes now **V**, and the updater adds about 15-30 KB (section 5), so
raise it to 384 KB. The buffer is transient in the Network heap, which has about 950 KB largest free
at that point on the Wii (`docs/PPONLINE_ON_WII.md`, "The heaps in this run").

### 2.8 What the player sees

Nothing in PPOnline is changed. Our backend already answers PPOnline's mailbox, and PPOnline
already has two places for our text:

- **The CSS's red error line.** This is `MatchState.errorText`, 120 characters, shown when a search
  answers `MM_ERROR` (`U:game-code/PPOnline/source/online_menu.cpp:2934-2943`) **V**. Our backend
  sets the text in `ppo_serve.c`.
- **`GET_ONLINE_STATUS` state 2, "update required".** PPOnline then locks Ranked, Unranked, Direct
  and Teams and plays the buzzer (`online_menu.cpp:2858`, `netmenu.cpp:838-865`) **V**, but shows no
  text. Use it only when the installed release can certainly not play (section 4).

| Situation | What the Wii does |
|---|---|
| An update was available at boot | it is installed before the game and runs in that boot (as built; the design applied it at the next boot) |
| The boot's check failed, and mm refuses the running release as outdated | "Peak+ could not check for updates at boot. Restart Project+ to try again." (as built; the design's "is downloaded. Restart" line is gone) |
| mm refuses, and no newer Peak+ exists yet (BO ahead of us) | "Brawl Online changed and Peak+ is not updated yet. Try again later." Plus the BO text when it is a netcode refusal ("plays a newer version"). |
| The release needs a newer PPS1 | "This Peak+ update must be installed by hand: see github.com/RJW34/peak-plus." |
| Update off, or no network | nothing. Play with what is installed. |

Restarting P+ means going back through the Homebrew Channel or the P+ launcher. An automatic
"return to the Wii Menu" (`OSReturnToMenu`) is possible but not recommended: it ends the session
without asking, and a plain reboot (`OSRestart`) would start Brawl without P+. That choice is the
owner's (section 6).

### 2.9 Failure modes

| Failure | Result |
|---|---|
| No network, DNS failure, server down, HTTP error | skip, log it, try again at the next boot (as built: one check per boot, before the game). Play with the installed files. |
| Bad or missing signature, a serial not higher than ours, the wrong channel | skip, log it. Never retried for that serial in this boot. |
| A file's size or hash does not match (partial or tampered download) | the slot stays invalid (no `installed.txt`). Retry at the next check. |
| Card write fails: full, locked or removed | the same. If the card is write-locked, log it once and stop checking this boot. |
| Readback hash differs (a bad card) | the slot stays invalid. Log "the SD card did not keep the file". |
| Power off mid-download | the slot stays invalid. Nothing in use changed. |
| The new release crashes at boot | one crash, then the previous slot or the factory files (section 2.6). |
| The new release is broken later (CSS, match) | no automatic rollback. A revert release (a higher serial, older files) fixes every Wii at its next boot. |
| A slot needs a newer PPS1 | not installed. Manual-install line on a refusal. |

### 2.10 Configuration (`/Project+/ppw_net.json`)

`"update": true` (default true in a release, false in development builds), `"updateUrl"` (default
compiled in), `"channel": "stable"` or `"beta"`. Switching from beta back to stable allows exactly one
install of a lower serial, the newest stable one.

## 3. Server and pipeline

### 3.1 Hosting ($0)

- **The record: GitHub Releases** on `RJW34/peak-plus`, which is public, so Actions are free. Each
  release has the three RELs, `manifest.json`, `manifest.sig` and the zip that
  `tools/package_release.sh` already makes. That gives mm a GitHub release with a `manifest.json`,
  in the shape it already reads for EmissaryRecomp.
- **What the Wii fetches: a plain-HTTP mirror.** GitHub itself redirects every HTTP request to
  HTTPS: `github.io`, `raw.githubusercontent.com` and release downloads alike **I**. Two $0 ways
  around it:
  1. **Recommended: GitHub Pages on a custom subdomain with "Enforce HTTPS" off** (for example
     `peakplus.<owner's domain>`, a DNS-only CNAME to `rjw34.github.io`). CI pushes
     `stable/manifest.json`, `stable/manifest.sig`, `beta/...` and `f/<sha256>.rel` to a `gh-pages`
     branch. Everything stays inside GitHub, with no server of ours.
  2. Fallback: a Cloudflare Worker on a hostname in the owner's Cloudflare zone, with "Always Use
     HTTPS" off for that hostname. It proxies and caches the GitHub release assets (about 40 lines;
     the free tier allows 100k requests a day).
  - In both cases, the first check is that `curl -I http://<host>/stable/manifest.json` gives a 200,
    not a 301 **I**. The owner's existing `walterfam.xyz` is the family website; whether to use a
    subdomain of it or a separate domain is the owner's call.
- **Not ubunztu.** It would work through the existing tunnel, but it adds a home machine to the
  update path for no gain.

### 3.2 The pipeline: extending what exists

What exists: `.github/workflows/track-upstream.yml`, manual only since 2026-12-21 (b4b363b, no
automatic releases: "PPS1 is now one of three files that must come from one build"), plus
`tools/upstream_check.py`, `tools/fetch_upstream.sh` and `tools/package_release.sh` (untracked
today; it builds all three files and the zip) **V**. The plan reuses all four.

Workflow `track-upstream.yml`, schedule back on, every 30 minutes:
1. **Detect** (ubuntu): the newest `sarahkittyy/brawlonline.net` commit through the GitHub API
   (never BO's servers), compared with `upstream.lock`.
2. **Build** (ubuntu): `fetch_upstream.sh <new>`. Then the offline `tools/gamecode/rank_badge_art.py`
   step that `online/ppo/build.sh` lacks today (`docs/PPONLINE_ON_WII.md` risk 6). Then
   `package_release.sh` (all three files). Then `upstream_check.py old new` (exit 0/1/2). Fail if
   `ppom.h` `OLDEST_CORE_VERSION` > our `MAX_VERSION`, and print `NETCODE_VERSION`.
3. **Test** (windows-latest; free on a public repository): `online/match/test/build_tests.cmd`
   (MSVC, BO's GekkoNet and session functions against ours, about 2 million checks today).
4. **Decide**:
   - Nothing we build changed (the same `PPOnlineMain.rel` bytes, `upstream_check` 0, tests green):
     move `upstream.lock`. No release.
   - Only `PPOnlineMain.rel` changed, `upstream_check` 0, tests green, netcode unchanged: **publish
     a beta release** with a signed beta manifest.
   - `upstream_check` 1 or 2, red tests, a netcode change, or a PPOM floor above 15: **open or
     comment on the issue** "Brawl Online changes to review", attaching the report. No release.
     A person or agent ports the change, and then a normal release follows.
5. **Promote to stable**: a separate `release.yml` (`workflow_dispatch`, a release tag as input) in
   a GitHub Environment `stable` with the owner as **required reviewer**. It re-signs the same files
   as a stable manifest with the next serial and pushes it to the mirror. Before approving: the
   Dolphin check on MIRAIDON against BO's real client (`tools/bo_real_dolphin.ps1`, the steps in
   `docs/PPONLINE_ON_WII.md` section 3). Automating that check needs Brawl and P+ on a self-hosted
   runner. A public repository with a self-hosted runner is a known risk (fork PRs), so it stays
   manual unless the owner decides otherwise.

Ours-only changes (our fixes) go through the same `release.yml`: build, then tests, then beta, then
stable.

### 3.3 The signing key

- Generate an Ed25519 key pair once on MIRAIDON (`openssl genpkey -algorithm ed25519`, or Python
  `cryptography`). Keep the private key offline in the owner's password manager, and put a copy as
  the secret `UPDATE_SIGNING_KEY` in **Environments** `beta` and `stable`, not as a repository
  secret. Stable needs the owner's approval for every run.
- The public key is a 32-byte constant in `PPWNET_main.rel`. Rotation is a release signed with the
  old key whose main module carries the new one. If the key leaks, an attacker can push code to
  every Wii that runs Peak+, so 2FA on the owner's GitHub account and the reviewer gate are the
  protection.
- Signing is about 40 lines of Python (`tools/sign_manifest.py`): it reads the files, writes
  `manifest.json` with hashes and sizes, and signs it.
- Changing a credential or adding a secret is the owner's to do.

### 3.4 How soon after a BO release

- **With the `wii` gate (section 4):** most BO releases need nothing at all. The Wii stays playable
  through them.
- **A PPOnline-only change:** beta 30-60 minutes after BO's push (cron, plus about 10 minutes of
  build and tests **I**). Stable after the owner's Dolphin check.
- **A session or netcode change:** detection within 30 minutes. The port takes as long as the port
  takes (hours to days). Until then, Wii players can still play each other and older BO builds of
  the same netcode, and mm keeps them away from incompatible ones.
- **On the Wii:** within one boot of the stable publish, plus a restart if mm already refuses the
  running release.

## 4. Version gating with BO's mm

What we send (`online/mm.c`): `platform` "wii", `engine` "wii", `netcode` (compiled in),
`appVersion`. Proposal: `appVersion` = the manifest's `brawlOnline`, the BO release whose session and
PPOnline our build follows. EmissaryRecomp reports the same thing.

**Ask BO's owners** (it is their code and their decision; the owner asks, not an agent):
- hold `engine: "wii"` to Peak+'s latest GitHub release, read from
  `https://api.github.com/repos/RJW34/peak-plus/releases/latest`, asset `manifest.json`, field
  `brawlOnline`. This copies their `EMISSARY_RELEASE_URL` path, about 40-80 lines of Rust on their
  side **I**. Their `emissary_release_platforms` matches download names per platform
  (`-Windows.zip`, ...); a `wii` entry would match our release zip;
- optionally, their `emissary-update` message for running Wiis older than our release
  (`engine.rs:6492-6520`). Our backend would turn it into "Peak+ update available";
- and the items already listed in `docs/MATCH_PLAN.md` S5: the second account, `StreamGames`, and no
  Unranked from the Wii until they agree.

What the Wii shows once that rule exists:
- **BO ships a launcher release with no break:** nothing. The Wii plays on.
- **BO bumps `NETCODE_VERSION`:** Direct against a new Dolphin ends with BO's own "plays a newer
  version". Unranked pairs the Wii only with equal netcodes. The red line adds "Peak+ is not
  updated for this yet".
- **We publish:** a Wii older than our release is refused with BO's update text. Our backend
  replaces that text with section 2.8's restart line, or the auto-updater has usually installed
  the release already.

Without the rule there is no workable production path: each BO release, about twice a day, refuses
the Wii until we re-release with BO's number. Until BO agrees, the Wii plays only on our local or
self-hosted mm (as in every test so far), which needs no gate.

## 5. Phased plan

| Phase | What | Size (I) | Tested where |
|---|---|---|---|
| 0 | Owner: ask BO's owners for the `wii` rule. Pick the host and channel policy. Generate the key. | — | — |
| 1a | `ppw_net_wii.c`: a TCP socket (socket, connect, non-blocking send and recv, close; async like `ppw_fast_*`) | 150-200 LOC | Dolphin (its IOS sockets are host sockets), then the Wii |
| 1b | `online/wii/update.cpp`: HTTP/1.0 GET (`Connection: close`; `Content-Length`, or read to the end, verified by hash anyway), a state machine stepped from `step()`, manifest parse (`json.c`), slot writes, readback check, `installed.txt`, `boot.txt` confirm | 350-450 LOC | PC test harness for parsing, Dolphin against `python -m http.server` |
| 1c | SHA-256 (public domain, about 120 lines) and an Ed25519 verifier (TweetNaCl's `crypto_sign_open` subset, public domain, about 300 lines; or Monocypher's `crypto_eddsa_check`, BSD-2/CC0) | about 450 LOC vendored; +15-30 KB code in `PPWNET_main.rel` | PC known-answer tests in `build_tests.cmd`; time the verify in Dolphin and on the Wii |
| 1d | `ppo_serve.c`: section 2.8's lines, and the outdated refusal mapped to update status | 40-60 LOC | PC against local mm with `MM_MIN_APP_VERSION` set; Dolphin |
| 1e | PPS1: slot choice, `boot.txt` tries, hashing the read buffers, `MAX_MAIN` raised to 384 KB, `installed.txt` reader | 150-200 LOC, about +3-4 KB in the 64 KB plugin heap (PPS1 is 26,888 bytes today) | Dolphin (plant a bad REL, a missing `installed.txt`, a torn slot); the Wii for real boots and card writes |
| 1f | The last manual install: release v0.x through `package_release.sh` with update support, factory files equal to slot 1 | — | the Wii: boot, network, check, download, restart, confirm |
| 2a | `tools/sign_manifest.py`, `release.yml` (beta and stable, Environments), mirror push | about 150 lines | a dry run to a test channel on the mirror |
| 2b | `track-upstream.yml` extended (section 3.2), schedule back on | about 100 lines | `workflow_dispatch` against a recent BO commit |
| 2c | The mirror (Pages custom domain, or the Worker) | DNS plus about 40 lines | `curl -I http://...` gives 200, then a Wii fetch |
| 3 | Optional: PPS1 bootstrap split (section 2.7 B) | 400-600 lines touched | Dolphin, then several Wii boots |
| 4 | Production: the `wii` rule live on BO's mm, a Wii on production with BO's consent | — | the Wii |

### Status (2026-12-22)

| Phase | Status | Evidence |
|---|---|---|
| 0 | key and host done (2026-12-22); BO's `wii` rule open (owner) | The **release** key pair was made on the development PC: public half in `online/update_key.h` ("release key"), private half in the owner's keeping and as `UPDATE_SIGNING_KEY` in the GitHub Environments `beta` and `stable` (stable has the owner as required reviewer). The development key is retired from the code. Host: GitHub Pages from the `gh-pages` branch at `peakplus.walterfam.xyz`, HTTPS not enforced; the Wii's default `updateUrl` is `http://peakplus.walterfam.xyz`. Checked: GitHub answers plain HTTP for that name with 200 and no redirect (before DNS, by its address). |
| 1a | built, Dolphin-tested, run on a real Wii (2026-12-22) | `ppw_tcp_*`, since the split in the updater's `online/wii/update_tcp.c` (synchronous non-blocking ioctls, see "As built"); since update-before-play on the updater's own network start. Dolphin: fetches from `python -m http.server` on 127.0.0.1, a refused/absent server ends as "no answer in 10 s" (Dolphin did not report `ECONNREFUSED`), and a server that closes mid-body is seen. Not run on a Wii: IOS TCP may differ (as `SENDTO` flags did). |
| 1b | built, Dolphin-tested, run on a real Wii (2026-12-22) | `online/wii/update.cpp` (state machine, card writes, readback, `installed.txt` last), since the split its own module `PPWUPD.rel` (the boot's confirmation moved to PPS1), and `online/update.c` (manifest, URLs, HTTP). Dolphin runs below. |
| 1c | built, PC-tested, timed in Dolphin | `online/crypto/`: Monocypher 4.0.2's Ed25519 check (subset) and liblzma's SHA-256 (rounds as loops). PC suite: FIPS 180-2 vectors incl. one million 'a' fed in uneven pieces, RFC 8032 tests 1-3 plus tampered signature, message, key and S. Verify in Dolphin: 8.5-9.0 ms for a valid 683-710 byte manifest (five runs: 8.961, 8.628, 8.538, 8.950, 8.618 ms; OSGetTick, so Dolphin's emulated clock, not a Wii's), 0.9 ms to refuse a bad signature. Whole PC suite with the updater's 110 checks: 1,966,366 checks, 0 failed (a later run: 1 failed, the known `test_lockstep.cpp:493` flake, which passed twice when rerun alone). |
| 1d | built, not run | `ppo_serve.c` `fail_refused` (the lines in "As built"; the "downloaded, restart" line is gone with update-before-play). Showing them needs a search refused by mm as outdated, through PPOnline's CSS: menu navigation, left for the owner (Dolphin with the local mm and a raised minimum version, then the Wii). |
| 1e | built, Dolphin-tested, run on a real Wii (2026-12-22) | `s1/source/s1.cpp` `ppo::chooseSlot` and `loadMain`; the main module's read buffer 256 KB, 384 KB when the file fills it; main tables of API 5 or newer accepted; since update-before-play `countLastBoot`, `runUpdater` (the hold in the plugin load), `confirmStep` and a Network heap free-list log (`ppwupd_loader.txt`). `s1/build.sh`: "no unresolved calls or symbols"; PPS1's only outside symbols are the game's (FAF*, OSReport, sprintf, memcpy, MOD_PATCH_DIR), the same set as before. `online/wii/build.sh` runs the same check on `PPWNET_main.rel` and `PPWUPD.rel` (ids 21299, 21300) and finds no relative branch leaving either. |
| 1f | open | the DNS record is in (2026-12-22: `peakplus` CNAME to `rjw34.github.io`, DNS only; `http://peakplus.walterfam.xyz/` answers 200 over plain HTTP, `stable/manifest.json` 404 until a release). First release published 2026-12-22: v0.3.0 on **beta**, serial 10, by `release.yml` (run 51022051340); checked from the mirror: signature good with the release key, all three files' sizes and hashes match. Stable has none yet, so a Wii on the default channel gets a 404 and boots on. Was: needs the first release through `release.yml`, with a serial above 7 (the owner's card holds test serial 7). Cards with a development-key build move to the release key by a manual install. |
| 2a | built, run locally; publishes to gh-pages since 2026-12-22 | `tools/sign_manifest.py` (refuses a key that does not match `update_key.h` and a serial not above every earlier one); `package_release.sh` signs when `UPDATE_CHANNEL` is set and ships the Monocypher and SHA-256 licences; `.github/workflows/release.yml` is `workflow_dispatch` only, publishes nothing (artifacts only), and has no secret set. Not run on GitHub. |
| 2b, 2c, 3, 4 | open | |

Dolphin runs (P+ Dolphin `D:\pplus-dolphin-321b\app`, its SD folder backed up first and restored
after, a local server on 127.0.0.1:8765, an account-shaped `ppw_net.json` pointing mm at 127.0.0.1;
no input was sent, the game sat on its title and menus):

| Run | What it showed |
|---|---|
| download | hand-installed files (serial 0); serial 1 taken; 288,512 + 365,368 bytes written, read back and matching in 2.1 s; `installed.txt` last; `gfFACreateDir` made the folder (it shows as `SLOT1` on the PC: FAT short names) |
| restart | PPS1 chose `pf/ppwnet/slot1/`, both files hashed, main module linked from the slot; the same manifest is "not newer"; "confirmed after 30 s on the menus" |
| bad signature | serial 2 with one signature bit flipped: "bad signature ... no more checks this boot"; nothing written |
| server down | "could not connect (no answer in 10 s)"; the boot still confirmed |
| cut download | serial 3, the server sent half of each file: "cut short (144256 of 288512 bytes)"; slot 2 left without `installed.txt` |
| torn slot | slot 2 with an `installed.txt` whose PPOnline hash does not match the file: "does not match its installed.txt: skipped", slot 1 ran |
| bad release | slot 2 serial 4 = random bytes for PPOnline and an API-3 main module: boot 1 tried it (PPOnline "not PPOnline", main "not the version", no confirm); boot 2 "left out this boot", ran slot 1 and confirmed; boot 3 tried it again; boot 4 marked it `bad 4` and ran slot 1 |
| after bad | serial 5 downloaded into slot 2 over the bad release; the next boot ran slot 2 (a different build) and confirmed |
| no account | no network: confirmed after 30 s, no check |

The same cases again after the split (2026-12-21; (c)'s files, the development key, a release of
three files; each boot ran to its confirmation, about 30 s after the main module linked). `PPWUPD.rel`
was linked into the main module's read buffer at every PPOnline boot that had one, and unlinked with
`OSUnlink` returning 1 when its check ended:

| Run | What it showed |
|---|---|
| download | hand-installed files; serial 11 taken; 231,888 + 60,664 + 365,368 bytes written, read back and matching; updater unlinked after 151 loop passes (about 2.5 s) |
| restart | PPS1 chose `slot1/`, all three files hashed; `slot1/PPWUPD.rel` (60,664 bytes: the release's updater, 32 bytes longer than the hand-installed one, so the delivered file is the one that ran) linked; "not newer"; unlinked after 14 passes; confirmed |
| bad signature | serial 12, signature's first byte changed: "bad signature ... not signed with our key: ignored"; nothing written |
| server down | "could not connect to 127.0.0.1:8765 (no answer in 10 s)"; unlinked after 579 passes; confirmed |
| cut download | serial 13, half of each file: "cut short (115944 of 231888 bytes)"; slot 2 left without `installed.txt`; slot 1 still ran next boot |
| torn slot | slot 2 serial 14 whose `PPOnlineMain.rel` has one byte changed: "does not match its installed.txt: skipped", slot 1 ran |
| bad release | serial 15 (PPOnline = 4,096 random bytes) downloaded into slot 2; boot 1 tried it ("not PPOnline", so no updater, no confirmation); boot 2 "left out this boot", slot 1 confirmed; boot 3 tried it again; boot 4 marked it `bad 15`, slot 1 |
| after bad | serial 16 downloaded into slot 2 over the bad one; next boot ran `slot2/` (main module and updater from it) and confirmed |
| no account | "no network ...: nothing checked" after 2 passes; confirmed with the network "not coming up" |
| no `PPWUPD.rel` | "is not there: no update check this boot"; main module and PPOnline as always; confirmed |
| `PPWUPD.rel` cut short (last 4,096 bytes gone) | "is not a whole PPWUPD.rel" (its relocations run past the file); not linked; confirmed |
| `PPWUPD.rel` junk after its header | "is not a whole PPWUPD.rel"; not linked; confirmed |

A first pass of these runs stopped Dolphin as soon as the updater was unlinked, before the boot
confirmed; two such slot-1 boots in a row then marked serial 11 bad and the next boot ran the
hand-installed files. That is the rollback doing its job on what it saw (the harness, not the
release), so the runs above wait for each confirmation.

Not run, because they need menu input (no keyboard or mouse input was sent): the CSS lines of 1d.
The steps are below W1. (The updater cancelled by a search, which these runs could not test either,
no longer exists: the check is over before the game starts.)

**Update before play** (2026-12-21; PPS1 6, a 192 KB block, the same Dolphin, SD folder and server;
the hold is PPS1's `OSGetTick` count of the step loop, `ppwupd_loader.txt`, so Dolphin's emulated
clock; Dolphin's network calls answer at once, so these holds have no real network start in them).
Test releases A and B are the build with one string changed in each file, so the log can name which
release's code ran (`PPWUPDa`/`PPWUPDb`, PPOnline's plugin name `PPOnlinA`/`PPOnlinB`):

| Run | Hold | What it showed |
|---|---|---|
| no `updateUrl` | 0 ms | "nothing to check"; no network start |
| no account | 0 ms | "no account ... no network start, nothing checked" |
| `PPWUPD.rel` missing | none | "is not there: no update check this boot"; PPOnline and main module as always; confirmed |
| `PPWUPD.rel` cut short (4,096 bytes gone) | none | "is not a whole PPWUPD.rel"; not linked; confirmed |
| `PPWUPD.rel` junk after its first 256 bytes | none | "is not a whole PPWUPD.rel"; not linked; confirmed |
| server down | 5,015 ms | "could not connect to 127.0.0.1:8765 (no answer in 5 s)" (Dolphin does not report the refusal); boot went on |
| update available | 640 ms | hand-installed files; serial 7 (release A) taken, 231,360 + 64,480 + 365,368 bytes written, read back, matching; "PPS1 runs it in this boot": PPS1 chose `slot1/`, linked its `PPWUPD.rel`, PPOnline `"PPOnlinA"` and `slot1/PPWNET_main.rel` **in the same boot**; confirmed serial 7 |
| nothing newer | 74 ms | slot 1's updater (`PPWUPDa`) ran: "not newer than what is installed" |
| the updater updating itself | 639 ms, then 97 ms | serial 8 (release B) installed into slot 2 and run in that boot (`"PPOnlinB"`); next boot the check was run by B's updater (`PPWUPDb`) |
| bad signature | 111 ms | "bad signature ... not signed with our key: ignored"; nothing written |
| cut download | 201 ms | the server sent half of each file: "cut short (115680 of 231360 bytes)"; slot 1 left without `installed.txt`; slot 2 ran |
| after the cut | 634 ms | slot 1 (torn) refilled with serial 9 and run in that boot |
| torn slot | 56 ms | slot 1 serial 9 with one byte of its PPOnline changed: "does not match its installed.txt: skipped", slot 2 ran (see the note below) |
| bad release | 449, 97, 103, 97 ms | serial 10 (PPOnline = 4,096 random bytes) installed into slot 2 and tried in that boot ("not PPOnline", no confirmation); boot 2 "left out this boot", slot 1 confirmed; boot 3 tried it again; boot 4 `bad 10`, slot 1 |
| 90 s cap | 90,001 ms | serial 11 served at 1 KB/s: "stopped before the check ended (PPS1 cut the check at 90 s)"; slot 2 without `installed.txt`; the boot went on to the menus and confirmed |
| after bad | 634 ms | serial 11 installed into slot 2 over the bad release and run in that boot; confirmed |
| needs a newer PPS1 | 105 ms | serial 12 with `"pps1": 7`: "needs a newer PPS1.rel (manual install)"; nothing written; the result kept for the CSS line |

In every run the Network heap after the updater's block was freed was 1,324,896 bytes in one block,
the figure of a boot without the updater, `OSUnlink` returned 1, and Syriinge reported 4 plugins.
`[Syringe] Done` came 28-31 ms after `Loading Plugins` with no check, 25 ms without `PPWUPD.rel`
(Dolphin's host clock). The "nothing newer" boot was stopped 2 s after the main module linked, before
it confirmed, so the next boot left serial 7 out once ("not confirmed: left out this boot"), ran the
hand-installed files' updater, and that one installed B; the boot after it shows B's updater running
the check, which is the self-update. Every later boot waited for its confirmation.

One Dolphin-only difference: while PPS1 holds, the game's other threads keep loading, and after a
hold of more than about 100 ms the Sound heap's largest block was 776,320 instead of 1,762,848 when
PPOnline was linked, so PPOnline went into the Network heap, as it always does on a Wii (PPS1 keeps
1 MB of the Sound heap free). After such a boot Dolphin's Network heap looks like a Wii's.

The torn-slot run shows a gap that predates this change: a slot whose files no longer match its
`installed.txt` is skipped, but its serial still counts as installed, so the updater does not
download it again until a higher serial comes out. The other slot (or the hand-installed files)
runs meanwhile.

A release that **crashes** the game could not be tested in Dolphin: the SD folder is written back
only when Dolphin stops cleanly, so a crashed run loses the `boot.txt` PPS1 wrote. On a Wii the card
is written at once; the code path is the same as the bad-release runs (the boot is recorded before
anything is linked, and only a confirmed boot clears it).

**On a real Wii** (2026-12-22; the disc, IOS 56, the owner's Wii on Wi-Fi; `PPS1.rel` 4600c605 and
the (d) files hand-installed as serial 0; the account the card plays on, production mm unchanged;
`updateUrl` a `python -m http.server` on this PC's LAN address; release 7 signed with the development
key, the same three files as the hand install, so slots show in the logs, not on screen):

| Boot | Hold | What it showed |
|---|---|---|
| 1, update available | not kept | the server log: manifest, signature and the three files (661,208 bytes) asked for within 1 s; `slot1/` written with an `installed.txt` whose three hashes match the release; this boot then ran slot 1. Its card logs were overwritten by boot 2 (see below) |
| 2, nothing newer | not kept | the server log: manifest and signature only. Turned off within 30 s of the menus, so not confirmed |
| 3, server stopped | 9,579 ms | "last boot serial 7 not confirmed: left out this boot"; the hand-installed files ran. WiiConnect24 start 4,115 ms, an address after 4,543 ms, then "could not connect (no answer in 5 s)"; confirmed after 1,800 passes, network up |
| 4, nothing newer | 6,292 ms | slot 1 (serial 7) chosen, its three files hashed, `slot1/PPWUPD.rel` linked; WiiConnect24 start 4,091 ms, an address after 6,184 ms, manifest and signature checked (Ed25519 6.75 ms on the Wii) and "not newer" 99 ms later; confirmed after 1,800 passes, network up |

So the real Wii's network start runs this early in the boot, IOS TCP fetches from a LAN server, and
the slot choice, the in-boot switch and the rollback's "left out this boot" behave as in Dolphin.
The black screen is almost all the network start (4.1 s of WiiConnect24, then 0.4-2 s for the
address); the check itself took 0.1 s. A server that is down adds the 5 s connect limit. After every
check the updater's block was freed back to one 1,324,896-byte Network heap block, as in Dolphin. At
PPS1's load the Syringe heap's largest free block was 4,256 bytes: it fits, with little room.

Found on the Wii:

- **Turning the Wii off within 30 s of the menus counts as a failed boot** (boot 2). Two such boots
  in a row would mark a good release bad, and the Wii would stay on the older files until a newer
  release comes out. **Fixed (2026-12-22, PC-tested):** PPS1 writes `reached 1` to
  `boot.txt` once the release's main module has linked and run 60 loop passes (about 21 s after the
  black screen), and `upd_boot_count` counts a failure only for a slot boot that never reached that
  point; a boot turned off later counts nothing either way. The cost: a release that crashes after
  that second (on the menus, in a match) is no longer rolled back by itself.
- **Each boot overwrites the last boot's logs** (`ppw_update.txt`, `ppwupd_loader.txt`,
  `ppo_loader.txt`), so boot 1's hold and download times were lost when boot 2 ran. **Fixed
  (2026-12-22):** at the start of `ppo::load`, before anything is written, PPS1
  copies each log (`ppo_loader`, `ppwupd_loader`, `ppw_update`, `ppwnet_loader`, `ppo_log`,
  `ppw_net_log`, `pps3_log`) to `last_<name>` and empties it, so each name is this boot only and
  `last_` the boot before. `PPS1.rel` 45,088 bytes (+944), so about 3.3 KB of the Syringe heap is
  left on the Wii.
- Not covered: DNS for the update host (a LAN address was used), a download over the Internet, a
  cut download or a bad signature on the Wii (both Dolphin-tested), power loss during a write, and
  the CSS lines of 1d.

**From the live mirror on a real Wii** (2026-12-22; the owner's Wii and card, the release-key build
hand-installed as serial 0, `"channel": "beta"`, no `updateUrl`, so the default
`http://peakplus.walterfam.xyz`; release v0.3.0 serial 10 as `release.yml` published it): the Wii
looked the name up through IOS's DNS, took the manifest (893 bytes, Ed25519 check 6.8 ms), wrote the
three files to slot 1 over the Internet (661,568 bytes, each read back and hash-checked, 2.1 s from
"taken" to the last file), and PPS1 chose again and ran slot 1 in the same boot. Hold 8,784 ms: the
WiiConnect24 start 4,112 ms, an address after 6,445 ms, the check 0.2 s, the download 2.1 s. The boot
confirmed after 1,800 passes with the network up; `boot.txt` shows `reached 1` and `confirmed 1`, and
the `last_` logs held the boot before, so both fixes of the earlier Wii runs work on the Wii. The
updater's block came back as one 1,324,896-byte Network heap block. Syringe heap largest free at
PPS1's load: 3,648 bytes.

Sizes (bytes; asks = fixSize + bss + 0xCC, what `gfModule::create` takes). (a) is the build before
the updater (eedf435 rebuilds `PPWNET_main.rel` 325627ac, the file of the 0b4b518 release), (b) the
updater inside the main module (b49aac8), (c) the split (4cb85da), (d) update before play:

| File | (a) before the updater | (b) in the main module | (c) split | (d) before play |
|---|---|---|---|---|
| `PPWNET_main.rel` | 229,808 (asks 233,345) | 288,952 (asks 287,300) | 231,888 (asks 234,945) | 231,360 (asks 234,569) |
| `PPWUPD.rel` | none | none | 60,632 (asks 70,004), at boot only | 64,480 (asks 75,096), during the plugin load only |
| `PPS1.rel` | 27,920 (asks 27,880) | 37,480 (asks 37,188) | 42,888 (asks 42,216) | 44,144 (asks 44,832) |

(d)'s main module lost the updater's interface (`PpwUpdNet`, the IOS descriptor it shared, the
search guard): 376 bytes less to ask than (c). `PPWUPD.rel` gained the network start it now does
itself; PPS1 the hold, the second slot choice and the heap and frame log.

(c)'s main module asks 1,600 bytes more than (a)'s. The linker maps (against eedf435's) put the change
in three objects, 2,232 bytes of their sections in all: `netprobe.cpp` +1,172, `ppo_serve.c` +936,
`ppw_net_wii.c` +124. That is the CSS lines of phase 1d
(`fail_refused`, the two versions they need and the line builder), `PpwMain::online` and the
`PpwUpdNet` table; no updater code is left in it. `PPWUPD.rel` by object (map, code + data + bss):
`update.cpp` 36,404 (20,632 of it .bss: the 8 KB card chunk, the 4 KB manifest, the 2 KB log, the
HTTP head), Monocypher 23,156, `update_tcp.c` 6,340, `update.c` 5,936, `update_slots.c` 5,184,
`json.c` 4,324, SHA-256 2,044, the string functions 464.

Dolphin can show: the HTTP fetch, signature and hash refusals, server down, a download cut halfway
(stop the HTTP server), slot choice and rollback (a planted crashing REL), the error lines in
PPOnline's CSS, and the memory figures. Only a real Wii shows: IOS TCP quirks (real IOS already
differs from Dolphin on `SENDTO` flags, `docs/WII_CLIENT_PROTOCOL.md`), DNS through IOS (every Wii
test so far used a LAN address), throughput, card write timing and integrity, power loss during a
write, and whether the update finishes before a player reaches the ONLINE page.

**Watch item W1: Network heap.** The updater's code, 15-30 KB, stays in the main module for the
whole run. The Wii's estimate is about 113 KB left in a session before fragmentation. If the
measured figure after phase 1 is under about 64 KB, move the updater into its own small REL
(`PPWUPD.rel`). PPS1 would link it next to the main module and unlink it when the check ends.

*After phase 1 (2026-12-21):* the main module asked 287,300 bytes, 56,883 more than the 230,417 that
estimate used (`docs/PPONLINE_ON_WII.md`, "The Network heap on the Wii"), which left **about 56 KB in a
session on the Wii (I), under the 64 KB line**.

*Resolved (2026-12-21): the split is the design.* The owner decided the updater is in memory only at
boot ("As built", first item). Measured in P+ Dolphin (`D:\pplus-dolphin-321b\app`, no input sent):

- **Session mode** (PPOnline not installed, `ppw_net.json` a Direct host; the figure is the session
  log's "memory:" line, `pps3_log.txt`, the Network heap's largest free block just before and just
  after the session's 272,968-byte block):

  | Build | before the session block | after it |
  |---|---|---|
  | (a) before the updater | 759,616 | 486,592 |
  | (b) the updater in the main module | 574,592 | 393,216 |
  | (c) split | 758,016 | 484,992 |
  | (d) update before play | 758,400 | 485,376 |

  (c) is (a) less 1,600 bytes, which is exactly what its main module asks more (above). (b)
  lost 185,024 before the session: its main module's 53,955 more, and its 384 KB read buffer, whose
  hole is now where the session block goes.
- **PPOnline mode**, (c) (`ppw_net.json` an account, PPS1's free-list log, `ppwupd_loader.txt`): the free
  list when the boot confirms, 30 s after the main module linked, is **identical with and without
  the updater**: 893,760 bytes free in 6 blocks, the largest 630,848 at 0x90E8D240, the main module's
  262,144-byte read-buffer hole at 0x90F72960, the same four 192-byte holes at the same addresses.
  Three boots gave it: no `PPWUPD.rel` (the buffer freed at the link), an updater with nothing to
  check (unlinked after 1 loop pass), and an updater that checked a server and found nothing newer
  (14 passes). One that downloaded a 657 KB release (151 passes, about 2.5 s) left the same free list
  when it was unlinked as the other two: 986,496 in 2 blocks, 724,352 at 0x90E77580 and the hole.
  While it is linked the updater takes nothing of the heap's own: the main module's read buffer is
  allocated a little longer (until the unlink) and it lives inside it (asks 70,004 of its 262,144).
- **In a match**: the updater is never in memory. Since update-before-play it is gone before PPOnline
  is linked.

*Update before play (2026-12-21)*, the same session-mode measurement: **758,400 before the session
block, 485,376 after it**. That is 384 bytes more than (c) (its main module asks 376 less) and 1,216
less than (a), the build before the updater; what is left of the difference is the main module's
CSS-line code of phase 1d (`fail_refused`, the line builder) and `PpwMain::netState`. In PPOnline mode
the free list when the boot confirms is again identical with and without a `PPWUPD.rel`, as long as
PPOnline lands in the same heap (894,144 in 6 blocks, largest 631,232, in the boots without a
`PPWUPD.rel` and with a cut or junk one, which link nothing; (c) had 893,760, its main module 384
bytes larger; Dolphin with PPOnline in the Network heap after a
networked check: 555,360 in 6 blocks, largest 292,448, the Wii's layout). Not measured on a Wii.

To check by hand (Dolphin or the Wii, PPOnline installed, an account in `ppw_net.json`):

1. *The could-not-check line.* Boot with the update server stopped (the check fails), then search
   with mm refusing the build as outdated (the local mm with a minimum version above ours): the CSS
   says "Peak+ could not check for updates at boot. Restart Project+ to try again."
2. *The manual-install line.* Serve a release whose manifest says `"pps1": 7` (the test signer can
   set it; `tools/sign_manifest.py` takes it from `ppw_api.h`), boot, then search refused as
   outdated: "Peak+ vX must be installed by hand: see github.com/RJW34/peak-plus."
3. *On a Wii*: time the black screen at boot with an update server and nothing newer, with a release
   to download, and with the router off (expected: the network start, 5-10 s; plus the download; at
   most about 15 s). Look for a crash during the early network start, and check that the main
   module's own network start 20 s later still comes up (`ppw_net_log.txt`).

## 6. Owner decisions

1. **Ask BO's owners for the `wii` rule (section 4)?** Recommended: yes, before any production play.
   Without it, auto-update cannot keep a Wii playable on production.
2. **Mirror host:** decided 2026-12-22: GitHub Pages at `peakplus.walterfam.xyz`, HTTPS not enforced. (Was: (a, recommended) GitHub Pages on a custom subdomain, HTTPS not enforced;
   (b) a Cloudflare Worker; (c) ubunztu nginx. And which domain: a subdomain of `walterfam.xyz` or a
   separate one.)
3. **Stable releases:** (a, recommended) beta is automatic, stable needs your approval after a
   Dolphin check; (b) fully automatic stable when the tests are green; (c) everything manual.
4. **PPS1:** (a, recommended) not auto-updated, kept API-compatible; (b) do the bootstrap split
   (phase 3) now.
5. **After an update while mm refuses the old release:** (a, recommended) the red line asks for a
   restart; (b) return to the Wii Menu automatically. *Superseded (2026-12-21): the owner chose to
   update before play, so there is no "downloaded, restart" case.*
6. **Signing key:** (a, recommended) an Environment secret with you as required reviewer for stable,
   plus an offline copy; (b) sign only on MIRAIDON by hand, with the key never in GitHub.
7. **Default for players:** (a, recommended) updates on, stable channel; (b) off until the player
   turns them on. *Built as (a); there is no compiled-in address until decision 2.*
8. **W1 (added 2026-12-21):** the estimate after phase 1 is about 56 KB left in a Wii session.
   (a) measure it on the next Wii run first, and split the updater into `PPWUPD.rel` only if the
   measurement is under 64 KB; (b) split now; (c) accept it. *Decided: (b), the updater only at
   boot. Built (section 5, W1).*
9. **The release key (added 2026-12-21):** generate it, keep the private half offline, and replace
   the development key in `online/update_key.h` before the first release that has the updater.
   Every Wii trusts whatever key its main module carries, so a release with the development key
   would trust a key that has sat on MIRAIDON's disk.
10. **A manual install while slots exist (added 2026-12-21):** as built, the downloaded slots win
    over the hand-installed files, so the README tells players to delete `slot1` and `slot2` when
    installing by hand. (a, as built) keep it; (b) have the release carry its serial next to the
    hand-installed files (an `installed.txt` in `pf/ppwnet/`), so a newer manual install wins.

11. **Unbounded IOS calls at boot (added 2026-12-21, update before play):** the WiiConnect24 start
    (4.1 s on the Wii), the SO start and a DNS lookup are synchronous IOS calls; the limits only run
    between them. If IOS never answered one (not seen so far), the boot would stay black.
    (a, as built) accept it: every measured start answered, and `"update": false` is the way out for
    a player it happens to; (b) make them asynchronous (`IOS_IoctlAsync` with a callback flag), which
    needs about 40 lines and about 1.2 KB of buffers that must not move while IOS holds them, so they
    would live in PPS1 (4,256 bytes left in the Syringe heap), and an abandoned call would still
    complete into them later.
12. **The limits (added 2026-12-21):** network 15 s, connect 5 s, silence 8 s, the whole check 90 s,
    as constants. (a, as built) keep them; (b) other values; (c) make them `ppw_net.json` keys
    (a few lines each).
13. **A slot whose files no longer match (added 2026-12-21):** it is skipped at boot but its serial
    still counts as installed, so it is not downloaded again until a higher serial. (a, as built)
    leave it; the other slot runs; (b) have PPS1 tell the updater which slot it skipped, so the
    updater rewrites it (PPS1 and updater a few lines each, and one more `PpwHost` field).

## Evidence (commands run for this document)

- History: `git fetch --filter=blob:none --unshallow` in `C:\t\bo-latest` (GitHub only). It gave
  5,732 commits, 990 in October, 569 in November and 1,381 in December 1-20. Path counts:
  `git log --oneline --since=... -- <path> | wc -l`. Constants: `git log -G 'NETCODE_VERSION'`,
  `-G 'constexpr u32 SIM_VERSION|COUNTDOWN_INPUT_VERSION = '`, `-G 'const u16 VERSION = '` on the
  files named above.
- Release cadence: `%APPDATA%\Brawl Online\logs\main.log` (Dolphin 0.2.8 installed 2026-11-25; the
  updater's `Brawl-Online-Setup-0.2.49/58/59/63/64.exe` runs between 2026-12-15 and 2026-12-20), and
  `U:docs/ci.md:13,52` (version = CI run number).
- mm's gate: `git show HEAD:server/crates/mm/src/versions.rs` and `engine.rs` (lines 158, 1299-1353,
  2134, 2296, 2405, 6492-6520) at 76cd2fd.
- The Wii's file API: `grep FA RSBE01.lst`. Plugin loading: `sy_core.cpp:226-245`. Our loader:
  `s1/source/s1.cpp:1394-1453` (`MAX_MAIN`, `loadMain`), `:1960-2080` (`ppo::load`). File sizes:
  `ls -l .build/wii/PPWNET_main.rel .build/ppo/PPOnlineMain.rel s1/build/PPS1.rel` (229,808 /
  365,368 / 26,888).
