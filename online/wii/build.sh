#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds, with Brawl Online's toolchains (kuribo-llvm, elf2rel), as s1/build.sh builds PPS1:
#   PPWNET_main.rel  netprobe.cpp, session.cpp, lobby.cpp, ppo_backend.cpp, the network and online/match's
#                    Brawl Online session; linked at run time into the Network heap by PPS1.rel
#                    (s1/build.sh), and there for the whole session.
#   PPWUPD.rel       the updater (update.cpp, update_tcp.c, the updater's online/update*.c, online/crypto,
#                    json.c): linked by PPS1 during the plugin load at boot, before PPOnline and the main
#                    module, run until its check is over and unlinked again (docs/AUTO_UPDATE_PLAN.md
#                    "As built"). It starts the network itself and links against the game's symbols
#                    only: it needs nothing of the main module, which is not linked yet.
#   PPWNET.rel       the old standalone loader (loader.cpp), for the network tests without PPS1.
set -e
cd "$(dirname "$0")"
ROOT="$(cd ../.. && pwd)"
UP="$ROOT/upstream/brawlonline.net"
GC="$UP/game-code"
TC="$UP/toolchains"
LLVM="$(ls -d "$TC"/kuribo-llvm-* | head -1)/bin"
E2R="$(ls "$TC"/elf2rel-*/elf2rel* | head -1)"
OUT="$ROOT/.build/wii"
mkdir -p "$OUT"

FLAGS="-target powerpc-gekko-ibm-kuribo-eabi -nostdlib -nodefaultlibs -ffreestanding -fno-builtin -fno-addrsig \
  -fno-exceptions -fno-unwind-tables -fdeclspec -Oz -msoft-float -Wall -Wno-unused-function \
  -I include -I .. -I ../enet/include -DENET_PPW -c"
# The main module runs from the Network heap in MEM2, more than 32 MB from the game's code in MEM1:
# every call must be long (lis/addi/mtctr/bctrl). The loader (MEM1, Syringe heap) needs none.
MAIN="-mlongcall"
OBJS=""
for f in ../enet/callbacks.c ../enet/host.c ../enet/list.c ../enet/packet.c ../enet/peer.c ../enet/protocol.c \
         ../enet/ppw.c ../json.c ../mm.c ../p2p.c ../ppo_serve.c ../ppw_net_wii.c libc.c \
         ../match/bo_control.c ../match/bo_frame.c ../match/bo_gekko.c ../match/bo_setup_hash.c \
         ../match/bo_start.c ../match/bo_lockstep.c ../match/bo_session.c; do
  o="$OUT/$(basename "$f" .c).o"
  "$LLVM/clang" -x c -std=c99 $MAIN $FLAGS "$f" -o "$o"
  OBJS="$OBJS $o"
done
CXX="-x c++ -fno-rtti -fno-c++-static-destructors -fno-use-cxa-atexit"
"$LLVM/clang" $CXX $MAIN $FLAGS netprobe.cpp -o "$OUT/netprobe.o"
"$LLVM/clang" $CXX $MAIN $FLAGS session.cpp -o "$OUT/session.o"
"$LLVM/clang" $CXX $MAIN $FLAGS lobby.cpp -o "$OUT/lobby.o"
"$LLVM/clang" $CXX $MAIN $FLAGS ppo_backend.cpp -o "$OUT/ppo_backend.o"
# The updater's own objects (prefixed upd_ so they never mix with the main module's json.o and libc.o).
UOBJS=""
for f in update_tcp.c ../update.c ../update_slots.c ../crypto/sha256.c ../crypto/monocypher.c ../json.c libc.c; do
  o="$OUT/upd_$(basename "$f" .c).o"
  "$LLVM/clang" -x c -std=c99 $MAIN $FLAGS -DPPW_UPD "$f" -o "$o"
  UOBJS="$UOBJS $o"
done
"$LLVM/clang" $CXX $MAIN $FLAGS -DPPW_UPD update.cpp -o "$OUT/upd_wii.o"
"$LLVM/clang" $CXX $FLAGS loader.cpp -o "$OUT/loader.o"
PY="${PYTHON:-$(command -v python || command -v python3)}"
LST="$GC/lib/BrawlHeaders/RSBE01.lst"

# PPWNET_main.rel: the network code, linked into the Network heap by the loader (Project+/pf/ppwnet/).
"$LLVM/ld.lld" $OBJS "$OUT/netprobe.o" "$OUT/session.o" "$OUT/lobby.o" "$OUT/ppo_backend.o" -T "$GC/test.ld" --unresolved-symbols=ignore-all -e _prolog -r \
  -Map "$OUT/PPWNET_main.map" -o "$OUT/PPWNET_main.elf"
"$E2R" "$OUT/PPWNET_main.elf" -s "$LST" --rel-id 21299
[ ! -f "$OUT/PPWNET_main.elf.rel" ] || mv "$OUT/PPWNET_main.elf.rel" "$OUT/PPWNET_main.rel"
"$PY" -I "$UP/tools/gamecode/reltool.py" check "$OUT/PPWNET_main.rel" --elf "$OUT/PPWNET_main.elf"

# PPWUPD.rel: the updater, in the Network heap during PPS1's plugin load only (Project+/pf/ppwnet/).
"$LLVM/ld.lld" $UOBJS "$OUT/upd_wii.o" -T "$GC/test.ld" --unresolved-symbols=ignore-all -e _prolog -r \
  -Map "$OUT/PPWUPD.map" -o "$OUT/PPWUPD.elf"
"$E2R" "$OUT/PPWUPD.elf" -s "$LST" --rel-id 21300
[ ! -f "$OUT/PPWUPD.elf.rel" ] || mv "$OUT/PPWUPD.elf.rel" "$OUT/PPWUPD.rel"
"$PY" -I "$UP/tools/gamecode/reltool.py" check "$OUT/PPWUPD.rel" --elf "$OUT/PPWUPD.elf"

# No relative branch may leave either module (both run from MEM2): reltool's far_branches.
"$PY" -I -c "import sys; sys.path.insert(0, sys.argv[1]); import reltool as t
bad = 0
for p in sys.argv[2:]:
    far = t.far_branches(t.Rel(p, 'loader'))
    for x in far[:20]: print('far branch:', p, x)
    print('%s: far relative branches: %d' % (p, len(far))); bad += len(far)
sys.exit(1 if bad else 0)" "$UP/tools/gamecode" "$OUT/PPWNET_main.rel" "$OUT/PPWUPD.rel"

# PPWNET.rel: the plugin itself, kept tiny (P+'s plugin heap is 64 KB for all plugins).
"$LLVM/ld.lld" "$OUT/loader.o" -T "$GC/test.ld" --unresolved-symbols=ignore-all -e _prolog -r \
  -Map "$OUT/PPWNET.map" -o "$OUT/PPWNET.elf"
"$E2R" "$OUT/PPWNET.elf" -s "$LST" --rel-id 21298
[ ! -f "$OUT/PPWNET.elf.rel" ] || mv "$OUT/PPWNET.elf.rel" "$OUT/PPWNET.rel"
"$PY" -I "$UP/tools/gamecode/reltool.py" check "$OUT/PPWNET.rel" --elf "$OUT/PPWNET.elf"
# The game's REL linker (OSLink) leaves a module unlinked when its image or bss is less aligned than
# the REL header asks, and the heaps give 32 bytes: then the loader would jump into an unlinked file.
"$PY" -I -c "import struct, sys
for p in sys.argv[1:]:
    a, b = struct.unpack('>II', open(p, 'rb').read()[0x40:0x48])
    print('%s: align %d, bss align %d' % (p, a, b))
    if a > 32 or b > 32: sys.exit('the game links only RELs aligned to 32 bytes or less')" "$OUT/PPWNET_main.rel" "$OUT/PPWUPD.rel" "$OUT/PPWNET.rel"
ls -l "$OUT/PPWNET.rel" "$OUT/PPWNET_main.rel" "$OUT/PPWUPD.rel"
