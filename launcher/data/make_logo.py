#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
"""Makes launcher/data/logo.plg, the launcher's logo, from art/peak_plus_logo.webp (needs Pillow):

    python launcher/data/make_logo.py

The format (source/gfx.c reads it): "PLG1", width and height (16 bits each, big-endian), the number of
colours (8 bits) and that many RGBA colours, then runs of pixels, a count (1-255) and a colour index
each, left to right and top to bottom. Kept in git so a build needs no image library.
"""
import os
import struct
from PIL import Image

here = os.path.dirname(os.path.abspath(__file__))
src = os.path.join(here, "..", "..", "art", "peak_plus_logo.webp")
im = Image.open(src).convert("RGBA")
w = 320
h = round(im.size[1] * w / im.size[0])
im = im.resize((w, h), Image.LANCZOS)
q = im.quantize(64, method=Image.Quantize.FASTOCTREE)
pal = q.getpalette("RGBA")[:64 * 4]
n = len(pal) // 4
idx = list(q.tobytes())
out = bytearray(b"PLG1" + struct.pack(">HHB", w, h, n) + bytes(pal))
i = 0
while i < len(idx):
    j = i
    while j < len(idx) and idx[j] == idx[i] and j - i < 255:
        j += 1
    out += bytes([j - i, idx[i]])
    i = j
open(os.path.join(here, "logo.plg"), "wb").write(out)
print("logo.plg: %dx%d, %d colours, %d bytes" % (w, h, n, len(out)))
