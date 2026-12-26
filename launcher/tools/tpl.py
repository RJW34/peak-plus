#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
#
# GameCube/Wii TPL texture files, the launcher's textures.tpl.
#   python3 tpl.py build textures.scf out.tpl   PNGs listed in a .scf (gxtexconv's list) at their own size
#   python3 tpl.py dump file.tpl outdir         every texture as PNG (to look at one)
# Built from PNGs at their exact size, so the file needs none of gxtexconv's padding fixes. Writes
# RGB5A3 (colour + alpha), IA8 and IA4 (grey + alpha); reads those and CMPR too. Needs Pillow.
import os
import re
import struct
import sys

from PIL import Image

FORMATS = {"I4": 0, "I8": 1, "IA4": 2, "IA8": 3, "RGB565": 4, "RGB5A3": 5, "RGBA8": 6, "CMPR": 14}
BLOCK = {0: (8, 8), 1: (8, 4), 2: (8, 4), 3: (4, 4), 4: (4, 4), 5: (4, 4), 6: (4, 4), 14: (8, 8)}


def blocks(w, h, bw, bh):
    for by in range(0, h, bh):
        for bx in range(0, w, bw):
            yield bx, by


def encode(img, fmt):
    img = img.convert("RGBA")
    w, h = img.size
    px = img.load()
    bw, bh = BLOCK[fmt]
    out = bytearray()

    def at(x, y):
        return px[x, y] if x < w and y < h else (0, 0, 0, 0)

    for bx, by in blocks(w, h, bw, bh):
        for y in range(by, by + bh):
            for x in range(bx, bx + bw):
                r, g, b, a = at(x, y)
                grey = (r * 299 + g * 587 + b * 114) // 1000
                if fmt == 5:
                    if a >= 0xE0:
                        v = 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3)
                    else:
                        v = (a >> 5) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4)
                    out += struct.pack(">H", v)
                elif fmt == 3:
                    out += bytes((a, grey))
                elif fmt == 2:
                    out.append((a >> 4) << 4 | grey >> 4)
                else:
                    raise SystemExit("format %d is not written" % fmt)
    return bytes(out)


def decode(data, w, h, fmt):
    img = Image.new("RGBA", (w, h))
    px = img.load()
    bw, bh = BLOCK[fmt]
    i = 0

    def put(x, y, c):
        if x < w and y < h:
            px[x, y] = c

    if fmt == 14:
        for bx, by in blocks(w, h, 8, 8):
            for sub in range(4):
                sx, sy = bx + (sub & 1) * 4, by + (sub >> 1) * 4
                c0, c1, bits = struct.unpack(">HHI", data[i:i + 8])
                i += 8

                def rgb(c):
                    return ((c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31)
                a, b = rgb(c0), rgb(c1)
                if c0 > c1:
                    pal = [a + (255,), b + (255,), tuple((2 * p + q) // 3 for p, q in zip(a, b)) + (255,),
                           tuple((p + 2 * q) // 3 for p, q in zip(a, b)) + (255,)]
                else:
                    pal = [a + (255,), b + (255,), tuple((p + q) // 2 for p, q in zip(a, b)) + (255,), (0, 0, 0, 0)]
                for k in range(16):
                    put(sx + k % 4, sy + k // 4, pal[bits >> (30 - 2 * k) & 3])
        return img
    for bx, by in blocks(w, h, bw, bh):
        for y in range(by, by + bh):
            for x in range(bx, bx + bw):
                if fmt == 5:
                    v = struct.unpack(">H", data[i:i + 2])[0]
                    i += 2
                    if v & 0x8000:
                        c = ((v >> 10 & 31) * 255 // 31, (v >> 5 & 31) * 255 // 31, (v & 31) * 255 // 31, 255)
                    else:
                        c = ((v >> 8 & 15) * 17, (v >> 4 & 15) * 17, (v & 15) * 17, (v >> 12 & 7) * 255 // 7)
                elif fmt == 3:
                    a, g = data[i], data[i + 1]
                    i += 2
                    c = (g, g, g, a)
                elif fmt == 2:
                    v = data[i]
                    i += 1
                    c = ((v & 15) * 17,) * 3 + ((v >> 4) * 17,)
                else:
                    raise SystemExit("format %d is not read" % fmt)
                put(x, y, c)
    return img


def read(path):
    b = open(path, "rb").read()
    n, off = struct.unpack(">II", b[4:12])
    out = []
    for k in range(n):
        ho = struct.unpack(">I", b[off + 8 * k:off + 8 * k + 4])[0]
        h, w, fmt, doff = struct.unpack(">HHII", b[ho:ho + 12])
        bw, bh = BLOCK[fmt]
        size = ((w + bw - 1) // bw) * ((h + bh - 1) // bh) * {0: 32, 1: 32, 2: 32, 3: 32, 4: 32, 5: 32, 6: 64, 14: 32}[fmt]
        out.append((w, h, fmt, b[doff:doff + size]))
    return out


def write(path, textures):
    n = len(textures)
    table = 12
    headers = table + 8 * n
    data = (headers + 36 * n + 31) & ~31
    out = bytearray(struct.pack(">III", 0x0020AF30, n, table))
    blobs = []
    for k, (w, h, fmt, raw) in enumerate(textures):
        out += struct.pack(">II", headers + 36 * k, 0)
        blobs.append((data, raw))
        data = (data + len(raw) + 31) & ~31
    for (w, h, fmt, raw), (doff, _) in zip(textures, blobs):
        # height, width, format, data; wrap clamp both ways, linear filters, no LOD
        out += struct.pack(">HHIIIIIIfBBBB", h, w, fmt, doff, 0, 0, 1, 1, 0.0, 0, 0, 0, 0)
    for doff, raw in blobs:
        out += b"\0" * (doff - len(out)) + raw
    open(path, "wb").write(out)


def build(scf, out):
    base = os.path.dirname(scf)
    textures = []
    for m in re.finditer(r'<filepath="([^"]+)"\s+id="[^"]+"\s+colfmt=(\d+)', open(scf).read()):
        fmt = int(m.group(2))
        if fmt not in (2, 3, 5):
            fmt = 5  # CMPR and the rest: RGB5A3, a little bigger, no encoder needed
        img = Image.open(os.path.join(base, m.group(1)))
        textures.append((img.width, img.height, fmt, encode(img, fmt)))
    write(out, textures)
    print("%s: %d textures, %d bytes" % (out, len(textures), os.path.getsize(out)))


if __name__ == "__main__":
    if sys.argv[1] == "build":
        build(sys.argv[2], sys.argv[3])
    else:
        os.makedirs(sys.argv[3], exist_ok=True)
        for k, (w, h, fmt, raw) in enumerate(read(sys.argv[2])):
            decode(raw, w, h, fmt).save(os.path.join(sys.argv[3], "%02d.png" % k))
            print(k, w, h, fmt)
