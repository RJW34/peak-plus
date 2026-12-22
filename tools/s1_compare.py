#!/usr/bin/env python3
"""Compare two S1 recordings (pps1_mNN.bin from the PPS1 plugin): did both machines play the same match?

    python tools/s1_compare.py wii/pps1_m00.bin dolphin/pps1_m00.bin
    python tools/s1_compare.py --selftest

Each frame is compared twice: by Brawl Online's own desync checksum (FrameChecksum: what ends an
online game when the two players' differ) and by PPS1's hash of the same fields.

Exit code 0: identical over the same frames. 1: they differ. 2: not comparable (setup, seeds or
hooks differ, or a file is missing, bad or from another PPS1 file format). 3: identical over the
frames both recorded, but the runs cover different frames.

SPDX-License-Identifier: GPL-2.0-or-later
"""
from __future__ import annotations

import argparse
import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path

MAGIC = 0x50505331
HEADER_WORDS = 57
VERSION = 5
MODE_MELEE_SIZE = 0x320
SET_RULE_SIZE = 16
IO_WAIT_MAX = 600
START_FRAME = 120  # Brawl Online's DEFAULT_START_FRAME: its session (and desync check) starts there
HEADER_SIZE = HEADER_WORDS * 4 + MODE_MELEE_SIZE  # the words, the set rule (16 bytes), the match setup
ROW_SIZE = 112
FIELDS = ("instance", "damage", "stocks", "pos_x", "pos_y", "action")
NAMES = ("magic", "version", "headerSize", "rowSize", "matchIndex", "inputSeed", "humanPorts", "snapEvery",
         "seed0", "seed1", "seed2", "serialAtArm", "serialAtStart", "firstFrame", "lastFrame", "framesRecorded",
         "framesOutOfRange", "multiStepCount", "firstMultiStep", "padHookOk", "loopHookOk", "pacingHookOk",
         "allocOk", "snapCount", "maxFrames", "screenByte", "padConfigHash", "padQueueClears", "counterWentBack",
         "rngAtStart0", "rngAtStart1", "rngAtStart2", "pacingSkipped", "stageSeeds",
         "startPoint0", "startPoint1", "startPoint2", "startPoint3", "accumWrites", "padsHeld", "padsChanged",
         "firstPadChange", "screenWas", "cameraSet", "tasksMoved", "substageAgreed", "substageAtStart",
         "substageLate", "ioWaits", "ioRetraces", "ioTimeouts", "clockHookOk", "clockReads")
NO_SUBSTAGE = 0xFFFFFFFF
SCREEN_BITS = 0xC0
assert len(NAMES) * 4 + SET_RULE_SIZE == HEADER_WORDS * 4  # the set rule is 4 of the words


@dataclass
class Recording:
    path: str
    h: dict
    set_rule: bytes
    mode_melee: bytes
    hashes: list[int]
    checksums: list[int]
    snaps: list[tuple]


def load(path: str) -> Recording:
    data = Path(path).read_bytes()
    if len(data) < HEADER_SIZE:
        raise ValueError(f"{path}: too short for a header")
    h = dict(zip(NAMES, struct.unpack_from(f">{len(NAMES)}I", data, 0)))
    if h["magic"] != MAGIC or h["version"] != VERSION or h["headerSize"] != HEADER_SIZE or h["rowSize"] != ROW_SIZE:
        raise ValueError(f"{path}: not a PPS1 v{VERSION} file (magic {h['magic']:08x}, version {h['version']}, "
                         f"header {h['headerSize']}): record both runs with the same PPS1 release")
    rule_at = len(NAMES) * 4
    set_rule = data[rule_at:rule_at + SET_RULE_SIZE]
    mode = data[rule_at + SET_RULE_SIZE:HEADER_SIZE]
    if not h["allocOk"]:
        if len(data) != HEADER_SIZE:
            raise ValueError(f"{path}: {len(data)} bytes, expected the header alone ({HEADER_SIZE})")
        return Recording(path, h, set_rule, mode, [0] * h["maxFrames"], [0] * h["maxFrames"],
                         [tuple([0] * 28)] * (h["maxFrames"] // h["snapEvery"]))
    n, ns = h["maxFrames"], h["maxFrames"] // h["snapEvery"]
    need = HEADER_SIZE + 8 * n + ROW_SIZE * ns
    if len(data) != need:
        raise ValueError(f"{path}: {len(data)} bytes, expected {need}")
    hashes = list(struct.unpack_from(f">{n}I", data, HEADER_SIZE))
    checksums = list(struct.unpack_from(f">{n}I", data, HEADER_SIZE + 4 * n))
    off = HEADER_SIZE + 8 * n
    snaps = [struct.unpack_from(">28I", data, off + i * ROW_SIZE) for i in range(ns)]
    return Recording(path, h, set_rule, mode, hashes, checksums, snaps)


def bo_checksum(row: tuple) -> int:
    """Brawl Online's FrameChecksum (core/src/Rollback/GameplaySession.cpp) of a snapshot row: CRC-32 of
    the game frame, the three RNG words and FightersCrc (CRC-32 of the 4 x 6 fighter fields), every
    value as the 4 little-endian bytes Dolphin's host holds it in."""
    fighters = zlib.crc32(struct.pack("<24I", *row[4:28]))
    return zlib.crc32(struct.pack("<5I", row[0], row[1], row[2], row[3], fighters))


def checksum_self_check(r: Recording) -> int | None:
    """The first snapshot frame whose recorded checksum is not Brawl Online's checksum of the
    snapshot's own values (the plugin computed it wrong), or None."""
    for row in r.snaps:
        f = row[0]
        if f and f < len(r.hashes) and r.hashes[f] and r.checksums[f] != bo_checksum(row):
            return f
    return None


def setup_key(mode: bytes) -> bytes:
    """What Brawl Online compares of gmGlobalModeMelee (core/src/Rollback/GameplaySession.cpp): the init
    block (+0x08, 0x20 bytes: stage, rules, time) and each player's character, state, stocks and costume
    (+0x98 + port * 0x5C: +0, +1, +4, +5), and the team only in team battles. The rest may hold what the
    character select last left there."""
    key = bytearray(mode[0x08:0x28])
    teams = mode[0x08 + 0x0B] != 0
    for port in range(4):
        pl = 0x98 + port * 0x5C
        key += bytes((mode[pl], mode[pl + 1], mode[pl + 4], mode[pl + 5]))
        if teams:
            key.append(mode[pl + 0x0B])
    return bytes(key)


def describe_setup_diff(a: bytes, b: bytes) -> str:
    if a[0x08 + 0x14] != b[0x08 + 0x14] and a[0x08:0x28][:0x14] == b[0x08:0x28][:0x14]:
        return ("the stage variant differs (init block +0x14; Smashville's lighting comes from the console "
                "clock): play on Battlefield, or set both clocks to the same hour")
    ka, kb = setup_key(a), setup_key(b)
    first = next(i for i in range(min(len(ka), len(kb))) if ka[i] != kb[i]) if ka[:len(kb)] != kb[:len(ka)] else min(len(ka), len(kb))
    per = 5 if a[0x08 + 0x0B] else 4
    where = f"init block +0x{first:x}" if first < 0x20 else f"P{(first - 0x20) // per + 1} character/state/stocks/costume"
    return f"match setup differs ({where}): pick the same characters, stage and rules"


def fmt_field(name: str, v: int) -> str:
    if name.startswith("pos_"):
        return f"{struct.unpack('>f', struct.pack('>I', v))[0]:.4f}"
    return str(v) if name != "action" else f"0x{v:x}"


def row_diff(a: tuple, b: tuple) -> list[str]:
    out = []
    if a[0] != b[0]:
        out.append(f"frame {a[0]} vs {b[0]}")
    for i, name in enumerate(("g_mtRand", "g_mtRandOther", "libc rand")):
        if a[1 + i] != b[1 + i]:
            out.append(f"{name}: {a[1 + i]:08x} vs {b[1 + i]:08x}")
    for port in range(4):
        for j, name in enumerate(FIELDS):
            va, vb = a[4 + port * 6 + j], b[4 + port * 6 + j]
            if va != vb:
                out.append(f"P{port + 1} {name}: {fmt_field(name, va)} vs {fmt_field(name, vb)}")
    return out


def driven_actions(r: Recording) -> int | None:
    """How many different action ids the first driven port's fighter showed in the snapshots."""
    ports = [p for p in range(4) if r.h["humanPorts"] & (1 << p)]
    rows = [row for row in r.snaps if row[0]]
    if not ports or len(rows) < 5:
        return None
    return len({row[4 + ports[0] * 6 + 5] for row in rows})


def compare(a: Recording, b: Recording, out=print) -> int:
    ha, hb = a.h, b.h
    problems = []
    for k in ("matchIndex", "inputSeed", "seed0", "seed1", "seed2", "humanPorts", "snapEvery", "maxFrames",
              "padConfigHash"):
        if ha[k] != hb[k]:
            problems.append(f"{k}: {ha[k]:#x} vs {hb[k]:#x}" + {
                "padConfigHash": " (controller layouts or name tags differ)"}.get(k, ""))
    # The screen setting's aspect bits change the camera, so they must agree (the plugin records them;
    # it doesn't pin 16:9 as Brawl Online does).
    if 0xFFFFFFFF in (ha["screenByte"], hb["screenByte"]):
        problems.append("the screen setting could not be read (no game record)")
    elif (ha["screenByte"] ^ hb["screenByte"]) & SCREEN_BITS:
        problems.append(f"the screen settings differ ({ha['screenByte']:#x} vs {hb['screenByte']:#x}): set both to "
                        "the same widescreen setting (Wii Settings > Screen, Dolphin's Config > Wii) and record again")
    if ha["substageAtStart"] != hb["substageAtStart"]:
        problems.append(f"the stage's substage differed at frame 1 ({ha['substageAtStart']:#x} vs "
                        f"{hb['substageAtStart']:#x}): P+ picked its random layout differently")
    if a.set_rule != b.set_rule:
        problems.append("set rule (time/stock, items...) differs")
    if not ha["humanPorts"]:
        problems.append("no human port: nothing was driven")
    if setup_key(a.mode_melee) != setup_key(b.mode_melee):
        problems.append(describe_setup_diff(a.mode_melee, b.mode_melee))
    for r in (a, b):
        if not (r.h["loopHookOk"] and r.h["padHookOk"] and r.h["pacingHookOk"] and r.h["allocOk"]):
            problems.append(f"{r.path}: hooks/alloc not ok (loop {r.h['loopHookOk']}, pad {r.h['padHookOk']}, "
                            f"pacing {r.h['pacingHookOk']}, alloc {r.h['allocOk']})")
        if r.h["multiStepCount"]:
            problems.append(f"{r.path}: {r.h['multiStepCount']} loop passes ran more than one frame "
                            f"(first at {r.h['firstMultiStep']}): input was not one per frame")
        if r.h["framesOutOfRange"]:
            problems.append(f"{r.path}: {r.h['framesOutOfRange']} frames past the recording's end: play a shorter match")
        if r.h["pacingSkipped"]:
            problems.append(f"{r.path}: the pacing hook met an unexpected stub {r.h['pacingSkipped']} times")
        if not r.h["padQueueClears"]:
            out(f"NOTE: {r.path}: the pad queue bit was never set, so never cleared")
        if r.h["allocOk"] and not r.h["accumWrites"]:
            out(f"NOTE: {r.path}: the second pacing hook never set the accumulator")
        if r.h["padsChanged"]:
            out(f"NOTE: {r.path}: at {r.h['padsChanged']} of {r.h['padsHeld'] + r.h['padsChanged']} loop tops the "
                f"driven ports' pad slots no longer held the plugin's bytes (first at frame {r.h['firstPadChange']}): "
                "something else wrote them, maybe the real controller")
        if r.h["allocOk"]:
            bad_sum = checksum_self_check(r)
            if bad_sum is not None:
                problems.append(f"{r.path}: the recorded Brawl Online checksum at frame {bad_sum} is not the checksum "
                                "of the snapshot's own values: the plugin computes it wrong on this machine")
        if r.h["ioTimeouts"]:
            out(f"NOTE: {r.path}: a load was still running after {IO_WAIT_MAX} retraces, so the plugin stopped waiting "
                "for loads for the rest of the match")
        if r.h["substageLate"]:
            out(f"NOTE: {r.path}: P+ had picked the stage's substage before the plugin could pin it")
        if r.h["allocOk"]:
            moves = driven_actions(r)
            if moves is not None and moves < 3:
                problems.append(f"{r.path}: the driven fighter took only {moves} different actions in the snapshots: "
                                "the plugin's input never reached the game")
    for r in (a, b):
        out(f"{r.path}: frames {r.h['firstFrame']}-{r.h['lastFrame']}, {r.h['framesRecorded']} recorded, "
            f"{r.h['multiStepCount']} multi-step (first {r.h['firstMultiStep'] if r.h['multiStepCount'] else '-'}), "
            f"human ports {r.h['humanPorts']:#x}, serial {r.h['serialAtArm']:#x}/{r.h['serialAtStart']:#x}, "
            f"{r.h['tasksMoved']} task ids moved, {r.h['ioWaits']} load waits ({r.h['ioRetraces']} retraces), "
            f"{r.h['clockReads']} stage clock reads, counter went back {r.h['counterWentBack']}x")
    # Setup differences that change the match by themselves, so a divergence would say nothing about
    # the hardware.
    if ha["clockHookOk"] != hb["clockHookOk"]:
        problems.append("the stage clock hook ran in only one run: a stage that reads the clock would differ")
    if bool(ha["ioTimeouts"]) != bool(hb["ioTimeouts"]):
        problems.append("only one run gave up waiting for loads: the two matches no longer start loads alike")
    if problems:
        out("NOT COMPARABLE:")
        for p in problems:
            out(f"  {p}")
        return 2

    if (ha["firstFrame"], ha["lastFrame"]) != (hb["firstFrame"], hb["lastFrame"]):
        out(f"WARNING: the runs cover different frames ({ha['firstFrame']}-{ha['lastFrame']} vs "
            f"{hb['firstFrame']}-{hb['lastFrame']}): only the common ones are compared")
    pts_a = tuple(ha[f"startPoint{i}"] for i in range(4))
    pts_b = tuple(hb[f"startPoint{i}"] for i in range(4))
    if pts_a != pts_b:
        out(f"NOTE: the fighters' start points differ ({pts_a} vs {pts_b}): the stage shuffled them differently "
            "while loading. A divergence from the first frames comes from that, not from the hardware.")
    rng_a = (ha["rngAtStart0"], ha["rngAtStart1"], ha["rngAtStart2"])
    rng_b = (hb["rngAtStart0"], hb["rngAtStart1"], hb["rngAtStart2"])
    if rng_a != rng_b:
        out(f"NOTE: the RNGs differed after the load and frame 1, before the second seeding "
            f"({' '.join(f'{x:08x}' for x in rng_a)} vs {' '.join(f'{x:08x}' for x in rng_b)}): "
            "the two machines used them differently while loading")
    if ha["serialAtStart"] != hb["serialAtStart"]:
        out("NOTE: the object serial counters differed at frame 1, though both started from the same value: the "
            "two loads made a different number of objects. A divergence could come from that rather than the hardware.")
    both = [f for f in range(ha["maxFrames"]) if a.hashes[f] and b.hashes[f]]
    if not both:
        out("NOT COMPARABLE: no frame recorded by both")
        return 2
    first_hash = next((f for f in both if a.hashes[f] != b.hashes[f]), None)
    first_sum = next((f for f in both if a.checksums[f] != b.checksums[f]), None)
    first_bad = min((f for f in (first_hash, first_sum) if f is not None), default=None)
    if first_bad is None:
        partial = (ha["firstFrame"], ha["lastFrame"]) != (hb["firstFrame"], hb["lastFrame"])
        mismatched_snaps = [i for i, (x, y) in enumerate(zip(a.snaps, b.snaps)) if x != y and x[0] and y[0]]
        if mismatched_snaps:
            out(f"DIVERGED: the frame hashes match but {len(mismatched_snaps)} snapshot rows differ (hash collision?): "
                f"first at frame {mismatched_snaps[0] * ha['snapEvery']}")
            return 1
        out(f"IDENTICAL: {len(both)} frames ({both[0]}-{both[-1]}) match: Brawl Online's desync checksum and the "
            "fighters' position, damage, stocks, action and the RNGs agreed on every one"
            + (" (partial coverage: the runs cover different frames)" if partial else ""))
        return 3 if partial else 0

    bad = sum(1 for f in both if a.hashes[f] != b.hashes[f] or a.checksums[f] != b.checksums[f])
    out(f"DIVERGED at game frame {first_bad} ({first_bad / 60:.2f} s); {bad} of {len(both)} common frames differ")
    where = ("- (never)" if first_sum is None else
             f"{first_sum} (an online game would end there)" if first_sum >= START_FRAME else
             f"{first_sum} (in the countdown, before frame {START_FRAME}, where Brawl Online starts checking)")
    out(f"  Brawl Online's checksum first differs at frame {where}, "
        f"PPS1's hash at frame {first_hash if first_hash is not None else '- (never)'}")
    every = ha["snapEvery"]
    before = (first_bad - 1) // every
    after = (first_bad + every - 1) // every
    if 0 < before < len(a.snaps) and a.snaps[before][0] and b.snaps[before][0]:
        same = a.snaps[before] == b.snaps[before]
        out(f"  snapshot at frame {before * every}: {'equal' if same else 'differs'}")
    if first_bad <= 2 * every:
        out("  A divergence this early usually means the two runs did not start the same (setup, start points, "
            "load), not that the hardware computes differently.")
    if after < len(a.snaps):
        d = row_diff(a.snaps[after], b.snaps[after])
        out(f"  snapshot at frame {after * every}: " + ("equal" if not d else ""))
        for line in d:
            out(f"    {line}")
    out("  To see the exact fields at the divergence, record again with SNAP_EVERY = 1 around it.")
    return 1


def selftest() -> int:
    import random
    import tempfile

    # The plugin's CRC (s1.cpp crcWord: each u32 XOR-ed into the register whole, then 32 steps) must
    # be zlib's CRC-32 of the little-endian bytes, which bo_checksum uses.
    def crc_word(crc: int, v: int) -> int:
        crc ^= v
        for _ in range(32):
            crc = (crc >> 1) ^ (0xEDB88320 if crc & 1 else 0)
        return crc

    def plugin_checksum(row: tuple) -> int:
        fighters = 0xFFFFFFFF
        for v in row[4:28]:
            fighters = crc_word(fighters, v)
        crc = 0xFFFFFFFF
        for v in row[0:4]:
            crc = crc_word(crc, v)
        return crc_word(crc, fighters ^ 0xFFFFFFFF) ^ 0xFFFFFFFF

    rnd = random.Random(3)
    for _ in range(200):
        row = tuple(rnd.getrandbits(32) for _ in range(28))
        assert plugin_checksum(row) == bo_checksum(row), row
    # Endianness matters: the same values hashed big-endian (as they sit in the Wii's memory) differ.
    row = (120, 0x1234, 0x5678, 0x9ABC) + tuple(range(24))
    assert bo_checksum(row) != zlib.crc32(struct.pack(">5I", 120, 0x1234, 0x5678, 0x9ABC,
                                                      zlib.crc32(struct.pack(">24I", *range(24)))))

    def make(path: Path, change_at: int | None, last: int = 999, stage: int = 1, static: bool = False,
             junk: int = 0, sum_at: int | None = None, bad_snap_sum: bool = False, version: int = VERSION,
             substage: int = 0, screen_was: int = 0xC0) -> None:
        n, every = 30000, 120
        h = dict.fromkeys(NAMES, 0)
        h.update(magic=MAGIC, version=version, headerSize=HEADER_SIZE, rowSize=ROW_SIZE, inputSeed=0x5EED0001,
                 humanPorts=1, snapEvery=every, seed0=1, seed1=2, seed2=3, serialAtArm=0x20, serialAtStart=0x10030,
                 firstFrame=1, lastFrame=last, framesRecorded=last, firstMultiStep=0xFFFFFFFF, padHookOk=1,
                 loopHookOk=1, pacingHookOk=1, allocOk=1, snapCount=9, maxFrames=n, screenByte=screen_was,
                 padConfigHash=0x1234, padQueueClears=999, rngAtStart0=7, rngAtStart1=8, rngAtStart2=9,
                 stageSeeds=1, startPoint1=1, startPoint2=2, startPoint3=3, accumWrites=last, padsHeld=last,
                 firstPadChange=0xFFFFFFFF, screenWas=screen_was, cameraSet=1, substageAgreed=NO_SUBSTAGE,
                 substageAtStart=substage, clockHookOk=1)
        rnd = random.Random(7)
        hashes, sums = [0] * n, [0] * n
        snaps = [tuple([0] * 28)] * (n // every)
        for f in range(1, last + 1):
            hashes[f] = rnd.getrandbits(32) | 1
            sums[f] = rnd.getrandbits(32)
            if change_at is not None and f >= change_at:
                hashes[f] ^= 2
                sums[f] ^= 2
            if sum_at is not None and f >= sum_at:
                sums[f] ^= 4
            if f % every == 0:
                row = [f, 1, 2, 3] + [0] * 24
                row[4 + 5] = 0 if static else f // every % 7  # P1 action
                if change_at is not None and f >= change_at:
                    row[5] = 0x42C80000  # P1 damage 100.0 as bits
                snaps[f // every] = tuple(row)
                sums[f] = bo_checksum(row) ^ (1 if bad_snap_sum and f == 600 else 0)
        mode = bytearray(MODE_MELEE_SIZE)
        mode[0x08 + 0x01] = stage
        mode[0x300] = junk  # outside the setup key: ignored
        data = struct.pack(f">{len(NAMES)}I", *(h[k] for k in NAMES)) + bytes(SET_RULE_SIZE) + bytes(mode)
        data += struct.pack(f">{n}I", *hashes) + struct.pack(f">{n}I", *sums)
        data += b"".join(struct.pack(">28I", *r) for r in snaps)
        path.write_bytes(data)

    with tempfile.TemporaryDirectory() as td:
        p = {k: Path(td) / f"{k}.bin" for k in "abcdefghijklm"}
        make(p["a"], None)
        make(p["b"], None, junk=0x5A)  # differs outside the setup key
        make(p["c"], 500)
        make(p["d"], None, last=800)
        make(p["e"], None, stage=2)
        make(p["f"], None, static=True)
        make(p["h"], None, sum_at=700)        # only Brawl Online's checksum differs (between snapshots)
        make(p["i"], None, bad_snap_sum=True)  # the plugin's checksum is wrong at a snapshot
        make(p["j"], None, version=4)          # an older file format
        make(p["k"], None, substage=1)         # another random substage
        make(p["l"], None, screen_was=0x00)    # a 4:3 console

        def run(x: str, y: str) -> tuple[int, list[str]]:
            lines: list[str] = []
            return compare(load(str(p[x])), load(str(p[y])), lines.append), lines

        code, lines = run("a", "b")
        assert code == 0 and any("IDENTICAL" in l for l in lines), lines
        code, lines = run("a", "l")
        assert code == 2 and any("screen settings differ" in l for l in lines), lines
        code, lines = run("a", "c")
        assert code == 1 and any("DIVERGED at game frame 500" in l for l in lines), lines
        assert any("P1 damage" in l for l in lines), lines
        code, lines = run("a", "d")
        assert code == 3 and any("partial coverage" in l for l in lines), lines
        code, lines = run("a", "e")
        assert code == 2 and any("match setup differs" in l for l in lines), lines
        code, lines = run("a", "f")
        assert code == 2 and any("never reached the game" in l for l in lines), lines
        code, lines = run("a", "h")
        assert code == 1 and any("DIVERGED at game frame 700" in l for l in lines), lines
        assert any("checksum first differs at frame 700" in l and "hash at frame - (never)" in l for l in lines), lines
        code, lines = run("a", "i")
        assert code == 2 and any("checksum at frame 600 is not the checksum" in l for l in lines), lines
        code, lines = run("a", "k")
        assert code == 2 and any("substage differed" in l for l in lines), lines
        out: list[str] = []
        assert main_with([str(p["a"]), str(p["j"])], out=out.append) == 2  # older format
        assert any("NOT COMPARABLE" in l and "not a PPS1 v5 file" in l for l in out), out
        assert main_with([str(p["a"]), str(p["g"])], out=lambda *_: None) == 2  # missing file
    print("selftest ok")
    return 0


def main() -> int:
    return main_with(sys.argv[1:])


def main_with(argv: list[str], out=print) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a", nargs="?")
    ap.add_argument("b", nargs="?")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args(argv)
    if args.selftest:
        return selftest()
    if not (args.a and args.b):
        ap.error("give two recordings, or --selftest")
    try:
        return compare(load(args.a), load(args.b), out)
    except (OSError, ValueError, struct.error, ZeroDivisionError) as e:
        out(f"NOT COMPARABLE: {e}")
        return 2


if __name__ == "__main__":
    sys.exit(main())
