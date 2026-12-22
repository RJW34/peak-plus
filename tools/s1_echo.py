# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
"""The PC side of the S1 test (docs/MATCH_PLAN.md): sends every datagram straight back.

The Wii's PPWNET module, with "echo": "<this PC's address>:<port>" in ppw_net.json, sends one small
datagram each frame (menus and matches) and times the echoes; its numbers go to
/Project+/ppw_net_log.txt. This prints what arrives here every 10 s: datagrams, their rate, and
gaps in the Wii's sequence numbers (lost on the way here, or sent late).

    python tools/s1_echo.py [--port 43200]
"""
import argparse
import socket
import struct
import time


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--port", type=int, default=43200)
    args = ap.parse_args()
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("0.0.0.0", args.port))
    s.settimeout(1.0)
    print("echoing UDP on port %d; Ctrl+C stops" % args.port, flush=True)
    got = gaps = 0
    last_seq = None
    since = time.monotonic()
    while True:
        try:
            data, addr = s.recvfrom(2048)
        except socket.timeout:
            data = None
        if data:
            s.sendto(data, addr)
            got += 1
            if len(data) >= 8 and data[:2] == b"S1":
                seq = struct.unpack(">I", data[4:8])[0]  # the Wii is big-endian
                if last_seq is not None and seq != last_seq + 1:
                    gaps += 1
                last_seq = seq
        now = time.monotonic()
        if now - since >= 10:
            print("%s  %d datagrams (%.1f/s), %d sequence gaps%s" % (
                time.strftime("%H:%M:%S"), got, got / (now - since), gaps,
                ", from %s:%d" % addr if data else ""), flush=True)
            got = gaps = 0
            since = now


if __name__ == "__main__":
    main()
