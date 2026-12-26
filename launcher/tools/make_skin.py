#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
#
# The launcher's Peak+ textures (launcher/textures/*.png), from Project+'s launcher skin and the Peak+
# art: the Peak+ logo where the Project+ logo was, the Peak mark as the large emblem, and Project+'s
# background tile in the Peak beige. The menu labels and addon icons stay Project+'s.
#   python3 make_skin.py PROJECTPLUS_TEXTURES.tpl ../../art/peak_mark.png
# Run once when the art changes; the PNGs it writes are what the build uses. Needs Pillow.
import os
import sys

from PIL import Image, ImageOps

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tpl  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "textures")
ART = os.path.join(HERE, "..", "..", "art")
NAMES = ["logo", "backgroundtile", "stylishm", "en_menu_play", "en_menu_update", "en_menu_addons",
         "en_menu_settings", "en_menu_exit", "addon_installed", "addon_conflict", "addon_not_installed"]
BEIGE = (196, 195, 175)


def fit(img, w, h):
    img = img.convert("RGBA")
    img.thumbnail((w, h), Image.LANCZOS)
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    out.alpha_composite(img, ((w - img.width) // 2, (h - img.height) // 2))
    return out


def main(pp_tpl, mark):
    pp = [tpl.decode(raw, w, h, fmt) for w, h, fmt, raw in tpl.read(pp_tpl)]
    for name, img in zip(NAMES, pp):
        img.save(os.path.join(OUT, name + ".png"))

    fit(Image.open(os.path.join(ART, "peak_plus_logo.webp")), 180, 60).save(os.path.join(OUT, "logo.png"))

    # the emblem: drawn white at 65% over the background, so only its alpha shows. The mark's white
    # (letters, mountains) stays solid and its beige oval goes faint, so the lettering still reads.
    m = fit(Image.open(mark), 316, 341)
    shape = Image.new("L", m.size)
    shape.putdata([a if min(r, g, b) > 230 else a * 3 // 10 for r, g, b, a in m.getdata()])
    white = Image.new("RGBA", m.size, (255, 255, 255, 0))
    white.putalpha(shape)
    white.save(os.path.join(OUT, "stylishm.png"))

    tile = ImageOps.grayscale(pp[1].convert("RGB"))
    lo = tuple(c * 6 // 100 for c in BEIGE)
    hi = tuple(c * 30 // 100 for c in BEIGE)
    ImageOps.colorize(tile, lo, hi).convert("RGBA").save(os.path.join(OUT, "backgroundtile.png"))
    print("wrote", OUT)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
