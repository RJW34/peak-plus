# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
"""What the TLS client (online/https.c + vendored BearSSL + update_tcp.c, with ranked_report.c since R5) takes
in the Wii's main module, read from online/wii/build.sh's PPWNET_main.map (until R5 a measurement build,
PPWTLS_probe, did this):

    python -I online/tools/tls_size.py

1. Code and data by section, summed from ld.lld's map over the TLS objects (.build/wii/tls/*.o).
2. The REL file size and what the game's module loader asks of the heap for it
   (fixSize + bss + 0xCC).
3. The per-connection structures as the Wii's compiler lays them out (online/wii/tls_sizes.c).
4. Stack frames: every TLS function's `stwu r1,-N(r1)`, the largest ones, and the deepest call chain
   by a call graph built from the objects' relocations (direct calls only; BearSSL's vtable calls are
   added by hand below, see VTABLE_EDGES).
"""
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
W = ROOT / ".build" / "wii"
TLS = W / "tls"


def map_sections(path: Path):
    """{(object name, section kind): bytes} for the TLS objects, from an ld.lld map."""
    out = defaultdict(int)
    pat = re.compile(r"^\s*[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)\s+\d+\s+(\S+\.o):\((\.[A-Za-z0-9_.]+)\)")
    for line in path.read_text().splitlines():
        m = pat.match(line)
        if not m or "/tls/" not in m.group(2).replace("\\", "/"):
            continue
        name = Path(m.group(2)).stem
        sec = m.group(3)
        if sec.startswith(".rela"):
            continue  # relocations: in the REL file but past fixSize, given back after linking
        kind = ("text" if sec.startswith(".text") else
                "bss" if sec.startswith((".bss", ".sbss")) else
                "rodata" if sec.startswith((".rodata", ".sdata2", ".data.rel.ro")) else "data")
        out[(name, kind)] += int(m.group(1), 16)
    return out


def rel_asks(path: Path):
    b = path.read_bytes()
    bss = struct.unpack_from(">I", b, 0x20)[0]
    fix = struct.unpack_from(">I", b, 0x48)[0]
    return len(b), bss, fix, fix + bss + 0xCC


class Elf:
    """Just enough of a 32-bit big-endian relocatable ELF: sections, symbols, relocations."""

    def __init__(self, path: Path):
        b = self.b = path.read_bytes()
        shoff, = struct.unpack_from(">I", b, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from(">HHH", b, 0x2E)
        self.sh = [struct.unpack_from(">IIIIIIIIII", b, shoff + i * shentsize) for i in range(shnum)]
        names = self.sh[shstrndx]
        self.names = [self.cstr(names[4] + s[0]) for s in self.sh]
        self.syms = []
        for i, s in enumerate(self.sh):
            if s[1] == 2:  # SYMTAB
                strtab = self.sh[s[6]]
                for j in range(s[5] // 16):
                    nm, val, size, info, other, shndx = struct.unpack_from(">IIIBBH", b, s[4] + j * 16)
                    self.syms.append((self.cstr(strtab[4] + nm), val, size, info, shndx))

    def cstr(self, off):
        return self.b[off:self.b.index(b"\0", off)].decode()

    def funcs(self):
        for name, val, size, info, shndx in self.syms:
            if info & 0xF == 2 and shndx and size:
                yield name, shndx, val, size

    def relocs(self):
        """(section index patched, offset, target function name) of every RELA entry; a target given
        as section + addend (calls to static functions) is named by the function at that place."""
        funcs = list(self.funcs())
        for s in self.sh:
            if s[1] == 4:  # RELA
                for j in range(s[5] // 12):
                    off, info, add = struct.unpack_from(">IIi", self.b, s[4] + j * 12)
                    name, _, _, sinfo, shndx = self.syms[info >> 8]
                    if sinfo & 0xF == 3:
                        name = next((f for f, fs, v, sz in funcs if fs == shndx and v <= add < v + sz), "")
                    yield s[7], off, name

    def local_calls(self):
        """(section, offset, target function) of plain `bl` within a section (no relocation)."""
        funcs = list(self.funcs())
        for name, shndx, val, size in funcs:
            base = self.sh[shndx][4]
            for i in range(val, val + size, 4):
                w, = struct.unpack_from(">I", self.b, base + i)
                if w >> 26 == 18 and w & 3 == 1:
                    d = w & 0x3FFFFFC
                    if d & 0x2000000:
                        d -= 0x4000000
                    t = i + d
                    tgt = next((f for f, fs, v, sz in funcs if fs == shndx and v <= t < v + sz and t != i), "")
                    if tgt:
                        yield shndx, i, tgt


# BearSSL calls these through vtables or function pointers that https.c installs, on the deepest path:
# the engine's handshake code verifies the server's signature with iecdsa, which calls iec's muladd;
# x509_minimal does the same for each certificate.
VTABLE_EDGES = {
    "br_ssl_engine_recvrec_ack": ["br_ssl_hs_client_run"],
    "br_ssl_hs_client_run": ["br_ecdsa_i31_vrfy_asn1", "br_x509_minimal_run"],
    "br_x509_minimal_run": ["br_ecdsa_i31_vrfy_asn1"],
    "br_ecdsa_i31_vrfy_raw": ["api_muladd"],
}


def main() -> int:
    probe_map = W / "PPWNET_main.map"
    if not probe_map.exists():
        sys.exit(f"{probe_map} missing: run online/wii/build.sh")
    secs = map_sections(probe_map)
    groups = {"https.c": ["https"], "ranked_report.c": ["ranked_report"], "update_tcp.c": ["update_tcp"]}
    named = {n for v in groups.values() for n in v}
    groups["BearSSL"] = sorted({n for n, _ in secs} - named)
    print("1. The TLS client and the reporter, bytes (ld.lld map of PPWNET_main):")
    print(f"   {'':28}{'text':>8}{'rodata':>8}{'data':>8}{'bss':>8}{'total':>8}")
    tot = defaultdict(int)
    for g, names in groups.items():
        row = {k: sum(secs[(n, k)] for n in names) for k in ("text", "rodata", "data", "bss")}
        for k, v in row.items():
            tot[k] += v
        print(f"   {g:28}{row['text']:8}{row['rodata']:8}{row['data']:8}{row['bss']:8}{sum(row.values()):8}")
    print(f"   {'all':28}{tot['text']:8}{tot['rodata']:8}{tot['data']:8}{tot['bss']:8}{sum(tot.values()):8}")
    big = sorted(((sum(secs[(n, k)] for k in ("text", "rodata", "data")), n) for n in groups["BearSSL"]), reverse=True)
    print("   largest BearSSL objects (code + constants):", ", ".join(f"{n} {s}" for s, n in big[:8]))

    print("\n2. The REL files and what the module loader asks (fixSize + bss + 0xCC):")
    a = rel_asks(W / "PPWNET_main.rel")
    print(f"   {'PPWNET_main.rel':18} file {a[0]:7}  bss {a[1]:6}  fixSize {a[2]:7}  asks {a[3]:7}")

    e = Elf(TLS / "tls_sizes.o")
    sym = next(s for s in e.syms if s[0] == "ppw_tls_sizes")
    sec = e.sh[sym[4]]
    vals = struct.unpack_from(">6I", e.b, sec[4] + sym[1])
    print("\n3. Per connection, as the Wii lays it out: PpwHttps %d bytes = br_ssl_client_context %d"
          " + br_x509_minimal_context %d + record buffer %d + request %d + response %d + the rest"
          % vals)

    frames, calls = {}, defaultdict(set)
    for o in sorted(TLS.glob("*.o")):
        e = Elf(o)
        fl = list(e.funcs())
        for name, shndx, val, size in fl:
            code = e.b[e.sh[shndx][4] + val: e.sh[shndx][4] + val + size]
            n = 0
            for i in range(0, len(code) - 3, 4):
                w, = struct.unpack_from(">I", code, i)
                if w >> 16 == 0x9421:  # stwu r1, d(r1)
                    n = max(n, -struct.unpack(">h", code[i + 2:i + 4])[0])
            frames[name] = n
        for shndx, off, target in list(e.relocs()) + list(e.local_calls()):
            for name, fs, val, size in fl:
                if fs == shndx and val <= off < val + size:
                    calls[name].add(target)
    for k, v in VTABLE_EDGES.items():
        calls[k].update(v)
    print("\n4. Largest stack frames (PowerPC, -Oz):",
          ", ".join(f"{n} {s}" for n, s in sorted(frames.items(), key=lambda x: -x[1])[:10]))

    memo = {}

    def deepest(f, seen=()):
        if f in seen or f not in frames:
            return 0, []
        if f in memo:
            return memo[f]
        best = (0, [])
        for g in calls.get(f, ()):
            d = deepest(g, seen + (f,))
            if d[0] > best[0]:
                best = d
        memo[f] = (frames[f] + best[0], [f] + best[1])
        return memo[f]

    d, path = deepest("ppw_https_poll")
    print(f"   deepest chain from ppw_https_poll: {d} bytes: " + " > ".join(f"{p} {frames[p]}" for p in path))
    return 0


if __name__ == "__main__":
    sys.exit(main())
