"""Turns a P+ Dolphin codeset into the Wii's, as P+'s own Wii release differs from its Dolphin one.

P+ v3.2.1's Wii RSBE01.GCT is the Dolphin RSBE01.GCT without one line (04 6CADE8 48000298, a
Dolphin-only write) and with every relative branch out of the code list moved 8 bytes further,
because the list after the line sits 8 bytes lower in memory (the main list is loaded at
0x80566528). This does the same to any codeset with that line (NETPLAY.GCT for the online games):

    python -I tools/gct_wii.py in.GCT out.GCT [--check expected.GCT]
"""
import sys

DOLPHIN_ONLY = bytes.fromhex("046cade848000298")
LIST = 0x80566528  # where the first line after the 8-byte header sits
END = 0x80597800


def executed_lines(lines):
    """Indexes of the lines that run in place in the list: the payloads of C0 (execute) and C2
    (insert) codes. A forward goto (66) skips data lines. Everything else is written elsewhere (04, 06) or is no instruction."""
    run, i = set(), 0
    while i < len(lines):
        t = lines[i][0] & 0xFE
        n = int.from_bytes(lines[i][4:8], "big")
        if t in (0xC0, 0xC2, 0xF2, 0xF4):
            run.update(range(i + 1, i + 1 + n))
            i += 1 + n
        elif t == 0x06:
            i += 1 + (n + 7) // 8
        elif t == 0x08:
            i += 2
        elif t == 0x66 and lines[i][2] < 0x80:
            i += 1 + int.from_bytes(lines[i][2:4], "big")  # a goto over data (P+'s tables)
        elif t == 0xF0 and lines[i] == bytes.fromhex("f000000000000000"):
            break
        else:
            i += 1
    return run


def convert(data):
    assert data[:8] == bytes.fromhex("00d0c0de00d0c0de"), "not a GCT"
    lines = [data[i:i + 8] for i in range(8, len(data), 8)]
    cut = lines.index(DOLPHIN_ONLY)
    run = executed_lines(lines)
    out = bytearray(data[:8])
    for i, line in enumerate(lines):
        if i == cut:
            continue
        line = bytearray(line)
        if i > cut and i in run:
            for w in (0, 4):
                word = int.from_bytes(line[w:w + 4], "big")
                if word >> 26 != 18 or word & 2:  # only b/bl, relative
                    continue
                at = LIST + 8 * i + w
                off = word & 0x03FFFFFC
                if off & 0x02000000:
                    off -= 0x04000000
                target = (at + off) & 0xFFFFFFFF
                if LIST <= target < END:
                    continue  # within the list: both ends move
                off += 8
                word = (word & 0xFC000003) | (off & 0x03FFFFFC)
                line[w:w + 4] = word.to_bytes(4, "big")
        out += line
    return bytes(out)


if __name__ == "__main__":
    src, dst = sys.argv[1], sys.argv[2]
    result = convert(open(src, "rb").read())
    if "--check" in sys.argv:
        want = open(sys.argv[sys.argv.index("--check") + 1], "rb").read()
        if result != want:
            bad = next(i for i in range(min(len(result), len(want))) if result[i] != want[i]) if len(result) == len(want) else -1
            sys.exit(f"differs from the expected file (first byte {bad}, sizes {len(result)} / {len(want)})")
        print("identical to the expected file")
    open(dst, "wb").write(result)
    print(f"{src} -> {dst}: {len(result)} bytes")
