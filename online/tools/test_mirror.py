#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
"""The live mirror end to end on a PC: a recorded game goes through the Wii's code (mirror.c,
bo_write_setp; mirrorprobe), over TCP, into the receiver (tools/peakplus_mirror.py), and the file it
writes must hold the recording's SETP byte for byte (less "cd", which a Wii's games never have) and
every frame's pads and checksum.

    python -I test_mirror.py <mirrorprobe.exe> <replay.brep> [more.brep ...]
"""
import json
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import peakplus_mirror as pm  # noqa: E402


def chunks_of(path):
    uid, chunks = pm.read_brep(path)
    out = {}
    for t, fl, raw in chunks:
        out.setdefault(struct.pack("<I", t).decode("latin-1"), []).append(raw)
    return out


def frames_of(c):
    pads, sums, parts = [], [], []
    for raw in c.get("FRMS", []):
        first, ports, p, s, pr = pm.decode_frames(raw)
        pads += p
        sums += s
        parts += pr
    return ports, pads, sums, parts


def without_cd(setp_text):
    """The recording's SETP less its "cd" (the first key when present: picojson sorts them)."""
    t = setp_text.decode()
    if t.startswith('{"cd":'):
        depth, i = 0, 6
        while True:
            depth += t[i] == "{"
            depth -= t[i] == "}"
            i += 1
            if depth == 0:
                break
        t = "{" + t[i + 1:]
    return t.encode()


def one(probe, path, work, flip=False):
    c = chunks_of(path)
    setp_text = c["SETP"][0]
    setp = json.loads(setp_text)
    if setp.get("sim") != 4:
        return "skipped (sim %s: live countdown buttons, which a Wii never sends)" % setp.get("sim")
    ports, pads, sums, parts = frames_of(c)
    # flip: as the other player saw it (the recording's SETP with its local_slot)
    local = setp["local_slot"] ^ 1 if flip else setp["local_slot"]
    host = local == setp["host_slot"]
    expect = without_cd(setp_text)
    if flip:
        expect = expect.replace(b'"local_slot":%d' % setp["local_slot"], b'"local_slot":%d' % local)
    state = {"t": "st", "v": 1, "seed": setp["seed"], "ports": setp["ports"], "init": setp["init"],
             "init_match": setp["match_index"], "sync": setp["sync"], "tasks": setp["tasks"],
             "holds": setp["holds"], "setup": setp["setup_hash"], "setup_key": setp["setup_key"]}
    if "match_setup" in setp:
        state["match_setup"] = setp["match_setup"]
    with open(os.path.join(work, "state.json"), "w") as f:
        json.dump(state, f, separators=(",", ":"))
    with open(os.path.join(work, "session.bin"), "wb") as f:
        f.write(bytes.fromhex(setp["session"]))
    with open(os.path.join(work, "frames.bin"), "wb") as f:
        for i, (p, s) in enumerate(zip(pads, sums)):
            f.write(struct.pack("<II", i, s) + b"".join(p))
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)
    srv.settimeout(60)
    port = srv.getsockname()[1]
    got = {}

    def receive():
        sock, addr = srv.accept()
        got["files"] = pm.serve_wii(sock, addr, work, None, play=False)

    t = threading.Thread(target=receive)
    t.start()
    r = subprocess.run([probe, os.path.join(work, "state.json"), os.path.join(work, "session.bin"),
                        os.path.join(work, "frames.bin"), "1" if host else "0", str(setp["match_index"]),
                        str(local), str(setp["host_slot"]), "127.0.0.1:%d" % port, "1"],
                       capture_output=True, text=True, timeout=120)
    t.join(30)
    srv.close()
    if r.returncode != 0 or not got.get("files"):
        return "FAILED: mirrorprobe %d\n%s%s" % (r.returncode, r.stdout, r.stderr)
    out = chunks_of(got["files"][0])
    bad = []
    if out["SETP"][0] != expect:
        a, b = out["SETP"][0], expect
        i = next((k for k in range(min(len(a), len(b))) if a[k] != b[k]), min(len(a), len(b)))
        bad.append("SETP differs at byte %d: ours ...%r... recorded ...%r..." % (i, a[i - 40:i + 40], b[i - 40:i + 40]))
    oports, opads, osums, oparts = frames_of(out)
    if oports != ports:
        bad.append("ports %x, recorded %x" % (oports, ports))
    if opads != pads:
        k = next((k for k in range(min(len(opads), len(pads))) if opads[k] != pads[k]), None)
        bad.append("pads differ (%d frames, recorded %d; first difference at %s)" % (len(opads), len(pads), k))
    # the last frame's checksum never comes (no loop top after it), as the recorder's last may be 0
    if osums[:-1] != sums[:len(osums) - 1]:
        bad.append("checksums differ")
    if [p[0] for p in oparts] != [p[0] for p in parts if p[0] < len(opads) - 1]:
        bad.append("parts are at frames %s, recorded %s" % ([p[0] for p in oparts][:5], [p[0] for p in parts][:5]))
    info = json.loads(out["INFO"][0])
    if not bad:
        return ("as the host: " if host else "as the joiner: ") + "ok: SETP %d bytes identical, %d frames' pads and checksums identical; INFO %s on stage %s" % (
            len(out["SETP"][0]), len(opads), "/".join(p["character"] for p in info["players"]), info["stageId"])
    return "FAILED: " + "; ".join(bad)


def main():
    probe, paths = os.path.abspath(sys.argv[1]), sys.argv[2:]
    failed = 0
    for p in paths:
        for flip in (False, True):
            with tempfile.TemporaryDirectory(prefix="mirror", dir=os.environ.get("MIRROR_WORK")) as work:
                res = one(probe, p, work, flip)
            print("%s: %s" % (os.path.basename(p), res))
            failed += res.startswith("FAILED")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
