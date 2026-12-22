# What a Wii client must speak to Brawl Online

Read from brawlonline.net at `9e3d7a6` (2026-12-19). Paths are relative to that repo. **V** = read in
code, **I** = inferred. The owners approved contact with their servers on 2026-12-19.

## Connections

| Step | Transport | TLS | Who does it today |
|---|---|---|---|
| Account login | HTTPS JSON, `POST /v1/auth/login` (`server/crates/accounts/src/lib.rs:233`) | yes | launcher |
| Game credentials | `GET /v1/me/user-json` → `user.json {uid, playKey, connectCode, displayName}` | yes | launcher |
| Matchmaking, rooms | ENet over UDP, `mm.brawlonline.net:43113`, JSON on channel 0 (`server/crates/common/src/proto.rs`) | no | online core in Dolphin |
| Match | raw UDP peer-to-peer, full mesh, no relay (`core/src/Rollback/GameplaySession.cpp`) | no | online core in Dolphin |

`playKey` is an HMAC that only changes on a password change (`server/crates/common/src/playkey.rs`).
A Wii can use a `uid` + `playKey` file on its SD card, written once from a PC: the Wii never needs
HTTPS (I).

## Matchmaking (V)

- `create-ticket` (`proto.rs:92-128`): `user{uid, playKey}`, `search{mode, connectCode, games}`,
  `appVersion`, `platform`, `engine`, `engineVersion`, `netcode` (now **2**,
  `server/crates/common/src/client_engine.rs:20`), `game` (empty = P+), `ipAddressLan`, `ipv6Token`.
- mm refuses: an `appVersion` older than the platform's update feed (`engine.rs:2404`), an unknown
  `game`, no IPv4. It pairs only equal `netcode`. `engine` is free text, only logged.
- Reply `get-ticket-resp`: `matchId`, `isHost`, `players[]` with mm-observed addresses, stages, rules.
- Then: ENet connect to the peer from both sides (8 s, FNV `ConnectToken`), release ENet, raw UDP on
  the same port (`docs/backend-design.md:71-105`). Hole punching, UPnP, NAT-PMP; no relay.
- Rooms: same ENet link, `hello` / `room-*`, then a mode-3 ticket per member (`docs/rooms-protocol.md`).

## Match traffic (V)

First byte of each datagram: `C` JSON control, `F` control piece, `G`/`B` GekkoNet message(s),
`P`/`Q` ping, `K` path note, `S` input suggestion (`GameplaySession.cpp:4444-4540`).

- `C {"t":"st"}` every 50 ms: slot, selections, lock-in, seed, setup hash, barrier; the host's adds
  the sync block (frame, app counter, 3 RNG seeds, serial, start positions) and the scheduler task
  order (~5.5 KB).
- GekkoNet (`dolphin/Source/Core/Core/Brawlback/include/gekkonet`): inputs 0x40 bytes per player
  (raw `gfPadStatus`), InputAck, Sync request/response, SessionHealth `{frame, checksum}`, zpp_bits
  serialized (little-endian, I), optional delta+RLE input compression.
- Desync check per frame: CRC32 of game frame, 3 RNG words and a CRC of the fighters' fields.
- Setup hash (XXH3 of the match-setup block, controller layouts, start frame 120, countdown input
  version 2) must match at the barrier.
- Rollback only. Dolphin never needs the remote's savestates, only its packets (V). A peer that never
  rolls back and waits for remote input (delay + stall) should look like a slow peer to Dolphin (I).

## Pieces for the Wii, easiest first

1. `uid` + `playKey` from SD.
2. ENet client over IOS UDP: mm hello, tickets, rooms.
3. Peer connect (ConnectToken), punching, raw UDP on the same port.
4. `C`/`F` control channel: state messages, lock-in, setup, barrier.
5. GekkoNet wire compatibility, byte for byte (big-endian Wii vs little-endian wire).
6. The session's memory effects on hardware (sync block, task order, seeds, start positions,
   countdown holds) and PPOnline's game changes.
7. Delay-based play on the Wii (no rollback), Dolphin doing the rollback. Needs S1 to pass first:
   identical simulation on Wii and Dolphin is still unproven.

## Blockers

- S1 (Wii vs Dolphin determinism) is unproven, and everything from piece 4 on depends on it.
- No relay: a Wii behind CGNAT or symmetric NAT can't connect.
- Any netcode bump upstream breaks the Wii client until it follows.
- Testing must not pair a half-working Wii with real players in public queues: use a private room
  or a self-hosted mm until the match path works.
- Ask the owners for an `engine` id (e.g. `wii`) rather than pretending to be their Windows build.

## Measured on a real Wii (2026-12-20)

The test plugin (`online/wii/`: `PPWNET.rel` loader plus `PPWNET_main.rel`) matched through a
self-hosted Brawl Online mm and held a direct ENet link to the PC test tool (`online/tools/mmprobe.c`)
for 60 s: every packet arrived, round trip 22-25 ms over LAN. Setup: P+ 3.2.1 from its own launcher,
Brawl disc, wired USB LAN adapter. What it took:

- **The game must run on IOS56.** The P+ launcher starts on IOS58 and switches the game to the IOS
  named by `cios` in `SD:/Project+/launcher/loader.cfg` (249 by default). Where 249 is only a stub,
  as on most Wiis without a cIOS, the game stays on IOS58, and there the reply to the network start
  (`SO_STARTUP`) crashes the game (SRR0 0xCCCCCCCC). This is also the crash of Brawl's own
  "Play Online" under P+. With `cios = 56` the start finishes in about 4 s. Brawl's original IOS
  (36/38) does not work either: P+ itself crashes at boot. USB Loader GX forces IOS 56 for
  Brawl mods for the same reason. 0x80003140 does not show the real IOS under this launcher; set
  `<debugToFile>true` in `SD:/Project+/launcher/config.xml` and read `SD:/debug.txt`.
- **WiiConnect24 start first.** Without the `/dev/net/kd/request` start (ioctl 6), `SO_STARTUP`
  succeeds but the Wii never gets an address. libogc does the same.
- **`SENDTO` with flags 0.** Real IOS rejects `SO_MSG_NONBLOCK` (0x04) on `SENDTO` with -63
  (EOPNOTSUPP); Dolphin accepts it. It works on `RECVFROM` (-6 EAGAIN when nothing waits).
- The plugin heap Syriinge gives P+ plugins is 64 KB in total, so the network code is linked at run
  time into Brawl's Network heap (MEM2), as Brawl Online's PPOnlineLoader does. Code there is out
  of `bl` range of the game: `-mlongcall`, and `build.sh` fails on any far relative branch.
