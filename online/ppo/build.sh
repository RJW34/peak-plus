#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds PPOnlineMain.rel, Brawl Online's PPOnline game code (upstream/brawlonline.net/game-code/
# PPOnline, MIT, unchanged), Project+ only: its nine build switches (PPOnline/include/variant.h,
# "a build of the plugin without one can still be made for a test (-DPPON_<NAME>=0)") set to 0.
# Built with upstream's own Makefile and toolchain (kuribo-llvm, elf2rel), the way upstream's
# game-code/build.sh builds it, but in a fresh copy under .build/ppo/ so nothing is written into
# upstream/. Our loader (PPS1, s1/source/s1.cpp loadPPOnline) links it at boot from
# /Project+/pf/ppwnet/PPOnlineMain.rel; BO's own PPOnline.rel (with its loader) is not built: its
# loader must never run on a Wii.
#   sh online/ppo/build.sh   ->   .build/ppo/PPOnlineMain.rel (+ .elf, .map)
set -e
cd "$(dirname "$0")"
ROOT="$(cd ../.. && pwd)"
UP="$ROOT/upstream/brawlonline.net"
TC="$UP/toolchains"
OUT="$ROOT/.build/ppo"
SRC="$OUT/game-code"
LLVMDIR="$(ls -d "$TC"/kuribo-llvm-* | head -1)"
E2R="$(ls "$TC"/elf2rel-*/elf2rel* | head -1)"
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) LLVMDIR="$(cygpath -m "$LLVMDIR")"; E2R="$(cygpath -m "$E2R")"; SRCM="$(cygpath -m "$SRC")";; *) SRCM="$SRC";; esac
EXE=""; [ "$OS" = "Windows_NT" ] && EXE=".exe"
PY="${PYTHON:-$(command -v python || command -v python3)}"

# A clean copy of what the Makefile reads: PPOnline's sources, the libraries next to it (its
# SOURCES has ../lib/BrawlHeaders/.../Runtime/Src) and test.ld. Never the checked-in .rel/.elf.
rm -rf "$SRC"
mkdir -p "$SRC/PPOnline"
cp -r "$UP/game-code/lib" "$SRC/lib"
cp "$UP/game-code/test.ld" "$SRC/test.ld"
cp -r "$UP/game-code/PPOnline/source" "$UP/game-code/PPOnline/include" "$SRC/PPOnline/"
cp "$UP/game-code/PPOnline/Makefile" "$UP/game-code/PPOnline/EXTRA.lst" "$SRC/PPOnline/"
# Newer upstreams (76cd2fd on) include rank_badge_art.h, the Ranked rank badges, which is not in git:
# upstream's game-code/build.sh fetches the badge images from brawlonline.net, then writes the header
# with tools/gamecode/rank_badge_art.py. We never contact brawlonline.net: the script run from a copy
# beside the sources finds no images and writes transparent placeholders, which draw nothing. At its
# own --size 4 they take 1 KB of the Network heap instead of 175 KB at the default 48.
if [ -f "$UP/tools/gamecode/rank_badge_art.py" ]; then
  mkdir -p "$OUT/tools/gamecode"
  cp "$UP/tools/gamecode/rank_badge_art.py" "$OUT/tools/gamecode/"
  "$PY" -I "$OUT/tools/gamecode/rank_badge_art.py" --size 4 >/dev/null
  rm -rf "$OUT/tools"
fi

# The one change from upstream's source: the account names under the damage panels sit a little higher
# and smaller. Dolphin shows the whole picture; a TV crops the bottom edge, where upstream's names end
# (line 449 down to about 465 of 480). Drawing only: nothing the match computes changes.
H="$SRC/PPOnline/source/match_hud.cpp"
grep -q 'NAME_TOP = 449.0f;' "$H" && grep -q 'NAME_SCALE = 0.45f;' "$H" || { echo "match_hud.cpp: the name placement changed upstream; check it on a TV"; exit 1; }
sed -i 's/NAME_TOP = 449\.0f;/NAME_TOP = 444.0f;/; s/NAME_SCALE = 0\.45f;/NAME_SCALE = 0.42f;/' "$H"

# Project+ only. The switches go in through the compiler command (make's command-line CC/CXX win
# over the Makefile's own).
P="-DPPON_BRAWLEX=0 -DPPON_OLD_STAGE_SELECT=0 -DPPON_MOVED_ROSTER=0 -DPPON_MODELS_BY_NAME=0 -DPPON_OWN_BOOT=0"
P="$P -DPPON_WORD_BUTTONS=0 -DPPON_RESTORE_ONLINE=0 -DPPON_REBUILD_RULES=0 -DPPON_OTHER_FONTS=0"
export TOPDIR="$SRCM" LIB="$SRCM/lib" SYRIINGE="$SRCM/lib/Syriinge" TOOLS="$SRCM/tools"
make -s -C "$SRC/PPOnline" CC="$LLVMDIR/bin/clang$EXE $P" CXX="$LLVMDIR/bin/clang$EXE $P" \
  LD="$LLVMDIR/bin/ld.lld$EXE" ELF2REL="$E2R"
REL="$SRC/PPOnline/PPOnlineMain.rel"
[ -f "$REL" ] || { [ -f "$SRC/PPOnline/PPOnlineMain.elf.rel" ] && mv "$SRC/PPOnline/PPOnlineMain.elf.rel" "$REL"; }
cp "$REL" "$SRC/PPOnline/PPOnlineMain.elf" "$SRC/PPOnline/PPOnlineMain.map" "$OUT/"

# upstream's checks: no symbol that is neither defined nor in the symbol maps (elf2rel leaves it 0),
# and no relative branch out of the plugin (it runs from MEM2, out of their range).
"$PY" -I "$UP/tools/gamecode/reltool.py" check "$OUT/PPOnlineMain.rel" --elf "$OUT/PPOnlineMain.elf"
"$PY" -I -c "import sys; sys.path.insert(0, sys.argv[1]); import reltool as t
far = t.far_branches(t.Rel(sys.argv[2], 'loader'))  # (an unpacked REL is reltool's 'loader' part)
for x in far[:20]: print('far branch:', x)
print('far relative branches: %d' % len(far)); sys.exit(1 if far else 0)" "$UP/tools/gamecode" "$OUT/PPOnlineMain.rel"
# What gfModule::create asks of the pool (REL header: fixSize + .bss + 0xCC), and the REL's id,
# which the PPOM backend looks for (20560) and our loader checks.
"$PY" -I -c "import struct, sys
b = open(sys.argv[1], 'rb').read()
mid, = struct.unpack('>I', b[0:4]); bss, = struct.unpack('>I', b[0x20:0x24]); fix, = struct.unpack('>I', b[0x48:0x4C])
a, ba = struct.unpack('>II', b[0x40:0x48])
print('PPOnlineMain.rel: id %d, %d bytes, fix %d + bss %d -> asks %d, align %d, bss align %d' % (mid, len(b), fix, bss, fix + bss + 0xCC, a, ba))
if mid != 20560: sys.exit('the REL id must be 20560 (PPOM)')
if a > 32 or ba > 32: sys.exit('the game links only RELs aligned to 32 bytes or less')" "$OUT/PPOnlineMain.rel"
rm -rf "$SRC"
ls -l "$OUT/PPOnlineMain.rel"
