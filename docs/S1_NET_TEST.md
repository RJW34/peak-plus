# Testing S1: a datagram every frame without slowing the game

Stage S1 of [MATCH_PLAN.md](MATCH_PLAN.md): the Wii sends and receives UDP every frame during a
match, through asynchronous IOS requests (`ppw_fast_send` / `ppw_fast_recv` in
`online/ppw_net_wii.c`), so a slow reply from IOS never holds a frame. **Gate:** 5 minutes of a
match with a datagram every frame and no slowdown.

Not to be confused with [S1_TEST.md](S1_TEST.md), the older name of the determinism test (now S0).

## What runs

The network test module (PPWNET) with `"echo"` in its config skips matchmaking. Once the network is
up it sends one 12-byte datagram to the PC every frame, menus and matches alike, and reads every
echo that has come back. `tools/s1_echo.py` on the PC sends each datagram straight back.

Every 30 s it adds a line to `/Project+/ppw_net_log.txt`:

```
  frames slow(>20ms) worst-frame-ms worst-cost-us | sent got missing | rtt ms min/avg/max | where (...)
```

- **frames**: frames in those 30 s (about 1800). **slow**: frames that took over 20 ms (a frame is
  16.7 ms). **worst-frame-ms**: the longest one. **worst-cost-us**: the most time the network code
  itself took in one frame.
- **sent / got / missing**: datagrams out, echoes back, and the difference.
- **rtt**: the round trip, Wii to PC and back. It includes up to a frame of waiting, since an echo
  is read on the frame after IOS delivers it.
- **where**: `match` or `menus`. Then the request counters: `busy` (a frame found all 4 send slots
  still in IOS and dropped its datagram), send and receive errors, and the last error code.

The card is written only outside matches, so the SD writes can't slow a match down.

## Steps

Everything is staged on the card in `pplus-wii-online/s1_net/`; the new `PPWNET_main.rel` is already
in `Project+/pf/ppwnet/` (the old one is in `pplus-wii-online/disabled_plugins/`).

1. On the PC: `python tools/s1_echo.py` (port 43200). Allow it through the Windows firewall if asked.
   It must run on the PC whose address is in `s1_net/ppw_net.json`; edit the file if
   that changed.
2. On the SD card (both modules hook the main loop, so only one goes in `plugins`):
   - Move `Project+/pf/plugins/PPS1.rel` to `pplus-wii-online/disabled_plugins/`.
   - Copy `pplus-wii-online/s1_net/PPWNET.rel` to `Project+/pf/plugins/`.
   - Rename `Project+/ppw_net.json` (it holds the test account) to `ppw_net_account.json`, and copy
     `s1_net/ppw_net.json` to `Project+/`.
3. Boot P+ on the Wii with the same launcher setup as the network test. The module starts 20 s
   after boot and brings the network up. `"nwc24": true` is needed on a Wii: without the network
   service started first, DHCP never gives it an address (the log ends with "the network did not
   come up"). Dolphin works either way.
4. Play at least 6 minutes of a match (a time match, or several), then go back to the menus and wait
   10 s for the log to be written. Lines from a match that is still running when the Wii is turned
   off are lost. The PC window should show about 60 datagrams a second.
5. Send `Project+/ppw_net_log.txt` (and `ppwnet_loader.txt` if the log is missing). Undo step 2 to
   go back to PPS1 or to the account.

**Pass:** the `match` lines covering 5 minutes show `slow` 0 (or no more than the same match without
the module), `missing` near 0 and `busy` 0. The first `match` line can show a few slow frames from
the stage loading. A `missing` of -1 is an echo counted in the next 30 s. The round trip says how
much delay IOS adds (MATCH_PLAN's unknown); the LAN round trip measured earlier was 22-25 ms.

## Result in Dolphin (2026-12-20)

P+ Dolphin 3.2.1b, the echo on the same PC. This checks that the code is right, not the Wii's IOS
timing: Dolphin's network emulation is not the Wii's.

- 5 minutes of menus and 2 minutes of match: about 60 datagrams a second, 0 sequence gaps at the
  echo, every echo back, `busy` 0, no send or receive errors.
- In the match: 0 slow frames, apart from the line covering the stage load (4 slow, worst 78 ms).
  The network code costs at most 0.15 ms a frame.
- Round trip 16.5 / 32.1 / 33.6 ms (min / avg / max): two frames. An echo sent in one frame is
  read two frames later.
- Logs: `D:\pplus-sd-20261219\s1_net_dolphin\`.

## Result on a Wii (2026-12-20): passed

Wii over Ethernet, IOS36 r1042, `"nwc24": true`, the echo on the PC on the same LAN. One
8-minute time match. Logs: `D:\pplus-sd-20261219\s1_net_wii\try2\`.

- 15 lines entirely in the match (7.5 minutes): **0 slow frames**, worst frame 17.3 ms. The slow
  frames are all in the lines that cover the stage loading (9, worst 98.5 ms) and the results screen
  (7, worst 110.7 ms), as in Dolphin.
- About 60 datagrams a second the whole time; the PC saw 1 sequence gap, the first datagram. Every
  echo came back (`missing` ±1 between lines), `busy` 0, no send or receive errors.
- The network code costs at most 0.40 ms a frame (2.4 % of a frame; 0.15 ms in Dolphin).
- Round trip 16 / 26 / 34 ms (min / avg / max). An echo is read once a frame, so this counts in
  frames: the echo comes back one or two frames after it was sent, about half the time each. The
  real Wii-to-PC-and-back time is under one frame (Dolphin's was always two).
- The first try had no `"nwc24"`: SO start returned, but no address came in 30 s.
- Starting the network service at boot holds the game for about 4 s (the NWC24 start runs on the
  main thread). It happens once, 20 s after boot.

