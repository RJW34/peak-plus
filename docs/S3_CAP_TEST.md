# S3 link capacity test (design step 4)

Can a Wii receive and send Brawl Online's barrier message, about 6 KB in 5-11 pieces
([S3_DESIGN.md](S3_DESIGN.md) 7.1 step 4, risk 1)?

**How:** the network module with `{"cap": "<PC>:43201", "nwc24": true}` and `tools/s3_cap.py` on the
PC. Each side sends a 6 KB message 20 times a second in pieces; the PC switches between 548- and
1200-byte pieces every 60 s, and the Wii answers in the size it receives. The Wii receives once a frame
through `ppw_fast_recv` (4 receive slots), and once each 30 s spends 1 s doing nothing but receive, as a
barrier wait would. A line each 30 s in `/Project+/ppw_net_log.txt`.

## Result on a Wii (2026-12-20)

Wii over Ethernet, 6.5 minutes in the menus. Logs: `D:\pplus-sd-20261219\s3_cap_wii\`.

| | 548-byte pieces (12 a message) | 1200-byte pieces (6 a message) |
|---|---|---|
| PC to Wii, once a frame | 99.0-99.4 % of pieces arrive (7131-7157 of 7200 in 30 s) | **100 %** (3602-3603 of 3600, every message whole), assembled in 16.8 ms average, 33.6 ms at most |
| PC to Wii, 1 s wait | every message | every message |
| Wii to PC | **every message** (600 of 600 in 30 s), 2-3 frames to send one, none skipped | not measured (the Wii sends what it receives) |

- The test counts a message whole only if its pieces come before the next message's, so its count of
  partial 548-byte messages overstates the losses: the piece counts above are the measure.
- The network code costs at most 0.45 ms a frame. There were 2-3 frames over 20 ms (worst 26 ms) every
  30 s in the menus, which the S1 test without this traffic did not show; not seen in a match, since this
  test ran only in the menus.

**Decisions:** the Wii does not advertise `sp`, so its peers send it 1200-byte pieces, which all
arrived. It can send 548-byte pieces to peers that ask for them. The longest gap between frames through a
match load was 111 ms in the S1 test, far under Brawl Online's 7191 ms silence limit, so no keep-alive
thread is needed (risk 4).

In P+ Dolphin the same test passed in both directions with both sizes; Dolphin doesn't time IOS as a Wii
does.
