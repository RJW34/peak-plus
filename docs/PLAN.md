# What we know, and the spike that decides whether this can work

Written 2026-12-18 from reading both upstreams at these commits:
- brawlonline.net `57f562612c` (2026-12-17), github.com/sarahkittyy/brawlonline.net
- SlippWii `ebf09c601f` (2026-12-11), github.com/2gifts/SlippWii

Paths below are in those repositories. Nothing here has been run yet.

## 1. What each upstream actually is

**SlippWii** is a fork of Slippi Nintendont: Melee in GameCube mode on a Wii.
- Networking runs in the Nintendont kernel on the Wii's ARM (Starlet), through IOS sockets:
  `Nintendont/kernel/slippi_online/` (`so_socket.c`, ENet 1.3.13 with an IOS layer in `enet/ios.c`,
  matchmaking in `so_mm*.c`, peer netplay in `so_netplay.c`). It speaks Slippi's own wire protocols
  to `mm.slippi.gg:43113`.
- Rollback: Slippi's Melee-side rollback code runs unchanged; the savestates it asks for (EXI
  `0xB1`/`0xB2`) are made on the PowerPC by a Gecko-code engine (`tools/rollback/`, documented in
  `docs/ROLLBACK.md`). It maps MEM1 above 2 MB through a page table so the MMU's C bit marks written
  pages, saves only those (~0.8 MB a frame of the 7.9 MB Slippi saves), and keeps 8 captures in a
  16 MB MEM2 scratch.
- Wired LAN only: an IOS `sendto` took 8-11 ms on the USB adapter, and Wi-Fi was too slow for 60 Hz.

**Brawl Online** is PC only: a Dolphin fork, a game plugin, a Tauri launcher forked from Slippi
Launcher, and a Rust server.
- Game plugin: `game-code/PPOnline/` and `game-code/Brawlback-Online/`, Syriinge `.rel` plugins built
  with kuribo-llvm + elf2rel, not devkitPPC (`docs/game-code.md` §1;
  `tools/gamecode/setup_toolchain.py` fetches the pinned toolchain). This code runs on the PowerPC,
  inside P+, so in principle it can run on a real Wii.
- Rollback: "gameplay-only rollback". Players use menus alone, meet at the CSS, then only gameplay
  memory is saved and restored. The restore set is ~45 MB of address space, of which ~0.5 MB changes
  in a 600-frame window (`docs/gameplay-rollback-feasibility.md`). Restores are done by Dolphin
  on the host, and the rollback library is GekkoNet in Dolphin (`core/include/BrawlOnline/Rollback/`).
- Determinism between two Dolphins took them weeks. The feasibility spike (2026-10-06) found a late
  divergence (~141 s) and dual-core divergence. Both were later fixed
  (`docs/gameplay-rollback-status.md`: Phase 2 found the late one was input read at different
  points in the frame, and pinning input to the game frame fixed it; Phase 6 fixed dual core). Its
  "Open issues" still list rare state outside the restore set, found one case at a time. None of that
  work covered a real Wii.
- Server: Rust, `server/crates/{accounts,mm,...}`, Postgres migrations. Its matchmaking is
  **Slippi-shaped**: ENet UDP on 43113, JSON `create-ticket` / `get-ticket-resp`, a user's `uid` and
  `playKey` (`docs/rooms-protocol.md`, `server/README.md`). The `hello` message already carries an
  `engine` field (`dolphin`, `emissary`), so a Wii engine fits the model.

## 2. Why SlippWii's code can't simply be pointed at Brawl Online

1. **Brawl is a Wii game, not a GameCube game.** It does not run under Nintendont, so SlippWii's
   ARM-kernel networking and its EXI device don't exist there. A P+ client has to do its networking
   from the PowerPC, inside the game, through IOS's `/dev/net/ip/top` (as Brawl's own Wi-Fi code
   does). SlippWii's ENet IOS layer and its lessons (async sends, a receive thread, boot-time quiet)
   are a guide, not a drop-in.
2. **Rollback state is much bigger and lives in Brawl's own memory.** Melee's set is 7.9 MB in MEM1.
   Brawl's is ~45 MB across MEM1 and MEM2, and P+ uses most of the Wii's 88 MB. SlippWii's engine
   copies a full base of the set at match start. That can't fit here. A Wii engine would have to keep
   only an undo log of written pages (copy a page the first time it is written after a capture),
   and we don't yet know how much free memory P+ leaves during a match.
3. **The peers have to agree bit for bit.** A Wii and a Dolphin running the same inputs must stay
   identical. Brawl Online got there between two Dolphins only after long work. A real Wii
   (real GPU timing, real disc/SD load times) is untested.
4. **Wire compatibility.** A Wii peer would have to speak GekkoNet's protocol and Brawl Online's
   game setup exactly. That means C++ written for the host running on a 729 MHz PowerPC beside the
   game.

## 3. The spike: three questions, answered on real hardware

Each one can stop the project. Do them in this order. Time box: about a week of work in total.

**S1. Does a real Wii stay in sync with Dolphin running P+?** (the gate)
- Build a small Syriinge plugin with Brawl Online's toolchain (`s1/`, PPS1). It seeds the RNGs,
  drives the human port with input generated from the frame number, and each frame records a hash
  of the fighters' instance, damage, stocks, position and action and the RNGs (the observables of
  Brawl Online's `gameplay-rollback-feasibility.md`), written to SD at the match's end.
- Run the same plugin, the same inputs and the same P+ build on a standard Dolphin (single core,
  then dual). Brawl Online's own Dolphin can't host it: its built-in hook at 0x800171B4 replaces
  the instruction PPS1 hooks there.
- Pass: the hashes match for 3 full matches of 8 minutes each, on 3 stage/character pairs.
- Fail at a given frame: look for what diverges. A divergence that two Dolphin runs also show is
  the plugin's fault; one only between Wii and Dolphin is the answer S1 is after. Worth sharing with
  Brawl Online either way.

**S2. Is there room for rollback?**
- From the same plugin: free MEM1/MEM2 during a match (the game's heaps and the unused ranges), and
  the number of distinct pages written per frame over the ~45 MB set (Brawl Online's region list,
  `gp-v21`).
- Pass: room for 8 frames of undo log at the measured worst case, plus about 1 MB for networking.

**S3. Can the PowerPC send and receive 60 Hz UDP from inside P+ without dropping frames?**
- Open an IOS socket from the plugin during a match, and exchange 60 small packets a second with a
  PC on the LAN. Measure frame time with and without the traffic.
- Pass: no missed frames over 5 minutes, round trip under 5 ms on the LAN.

## 4. After the spike

If all three pass, the build order is: lockstep first (delay-based, like SlippWii up to 1.3.1),
against a Brawl Online server and two Dolphins on our own LAN, then rollback. If S1 fails without a
fix, the honest outcome is to stop and report what diverged.

## 5. What's needed to start

- Toolchain: Brawl Online's pinned kuribo-llvm `377c67c` + elf2rel `b44c714` (about 230 MB,
  portable, from the `dol-rvl-toolchains` mirror via `setup_toolchain.py`), GNU make, Git Bash.
- A local clone of brawlonline.net (game-code, BrawlHeaders symbol maps, the harness's region list)
  for reading and building the plugin.
- A Wii: Homebrew Channel, USB LAN adapter, P+ v3.2 on SD, Brawl NTSC-U.
- Dolphin: a standard build (S1 says why not Brawl Online's).
