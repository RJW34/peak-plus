#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The PC side of the S3 link capacity test (docs/S3_DESIGN.md, build step 4).

Waits for the Wii's first piece, then sends it a 6 KB message 20 times a second in pieces, switching
between 548- and 1200-byte pieces every 60 s, and counts the Wii's messages that arrive whole. The
Wii's config: {"cap": "<this PC's LAN address>:43201", "nwc24": true}.
A piece: 'K' 'C', its index, the message's piece count, the message number (u32 big-endian), data.
"""
import argparse, socket, struct, time

DATA, HDR = 6144, 8


def pieces(msg_id: int, size: int) -> list[bytes]:
    per = size - HDR
    count = (DATA + per - 1) // per
    out = []
    for i in range(count):
        body = bytes((msg_id + i + j) & 0xFF for j in range(min(per, DATA - i * per)))
        out.append(b"KC" + bytes((i, count)) + struct.pack(">I", msg_id) + body)
    return out


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=43201)
    args = ap.parse_args()
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
    s.bind(("0.0.0.0", args.port))
    s.setblocking(False)
    print(f"capacity test on UDP {args.port}; waiting for the Wii", flush=True)
    wii = None
    start = next_send = last_report = time.monotonic()
    msg_id = 0
    sent = got_pieces = whole = partial = 0
    cur_id, cur_mask, cur_count = None, 0, 0
    while True:
        now = time.monotonic()
        while True:
            try:
                data, addr = s.recvfrom(2048)
            except BlockingIOError:
                break
            except ConnectionResetError:
                continue
            if len(data) < HDR or data[:2] != b"KC" or not data[3] or data[2] >= data[3]:
                continue
            if addr != wii:  # the first piece, or the Wii rebooted (a new port)
                wii, start = addr, now
                print(f"the Wii is {addr[0]}:{addr[1]}", flush=True)
            got_pieces += 1
            mid = struct.unpack(">I", data[4:8])[0]
            if mid != cur_id:
                if cur_id is not None and bin(cur_mask).count("1") < cur_count:
                    partial += 1
                cur_id, cur_mask, cur_count = mid, 0, data[3]
            cur_mask |= 1 << data[2]
            if bin(cur_mask).count("1") == cur_count:
                whole += 1
                cur_id = None
        if wii is not None and now >= next_send:
            size = 548 if int((now - start) // 60) % 2 == 0 else 1200
            for p in pieces(msg_id, size):
                s.sendto(p, wii)
            msg_id += 1
            sent += 1
            next_send += 0.05
            if next_send < now:
                next_send = now + 0.05
        if now - last_report >= 10:
            size = 548 if wii and int((now - start) // 60) % 2 == 0 else 1200
            print(f"{time.strftime('%H:%M:%S')}  sent {sent} messages ({size}-byte pieces) | from the Wii: "
                  f"{got_pieces} pieces, {whole} whole, {partial} partial", flush=True)
            sent = got_pieces = whole = partial = 0
            last_report = now
        time.sleep(0.002)


if __name__ == "__main__":
    main()
