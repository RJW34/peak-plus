#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds, with Brawl Online's toolchains (kuribo-llvm, elf2rel), as s1/build.sh builds PPS1:
#   PPWNET_main.rel  netprobe.cpp, session.cpp, lowlat.cpp, snapshot.cpp and rollback_sound.cpp (rollback), lobby.cpp,
#                    ppo_backend.cpp, the network and online/match's Brawl Online session (with Ranked's
#                    GameSetup, ranked_setup.c), the online connection to mm (online.c) and Ranked's reports
#                    (ranked_report.c over https.c: the vendored BearSSL in online/third_party/bearssl, and
#                    update_tcp.c's TCP socket, a copy of the updater's); linked at run time into the Network
#                    heap by PPS1.rel (s1/build.sh), and there for the whole session.
#   PPWUPD.rel       the updater (update.cpp, update_tcp.c, the updater's online/update*.c, card.c, online/crypto,
#                    json.c): linked by PPS1 during the plugin load at boot, before PPOnline and the main
#                    module, run until its check is over and unlinked again. It starts the network itself and links against the game's symbols
#                    only: it needs nothing of the main module, which is not linked yet.
#   PPWCHAT.rel      the chat module: chat_wii.cpp (the draw hook and the
#                    drawing), online/chat's member (chat.c, chat_crypto.c, chat_text.c, chat_quick.c, chat_member.c), the
#                    vendored Monocypher, json.c; linked into the Network heap by the main module
#                    (chat_load.cpp) when ppw_net.json says "chat": true, and there for the session. Like the
#                    updater it links against the game's symbols only, with its own copies of json.c and
#                    the string functions (prefixed chat_). Its own module because the main module has no
#                    room for it (PPS1 reads PPWNET_main.rel into 384 KB). Unused code is dropped by a
#                    first, garbage-collected link whose dropped sections the module's link discards.
#   PPWNET.rel       the old standalone loader (loader.cpp), for the network tests without PPS1.
# online/tools/tls_size.py reads the TLS objects' sizes from PPWNET_main.map (and the per-connection
# structures from tls/tls_sizes.o, compiled here and linked nowhere).
set -e
cd "$(dirname "$0")"
ROOT="$(cd ../.. && pwd)"
UP="${PPW_UPSTREAM:-$ROOT/upstream/brawlonline.net}"  # PPW_UPSTREAM: from a git worktree
GC="$UP/game-code"
TC="$UP/toolchains"
LLVM="$(ls -d "$TC"/kuribo-llvm-* | head -1)/bin"
E2R="$(ls "$TC"/elf2rel-*/elf2rel* | head -1)"
OUT="$ROOT/.build/wii"
mkdir -p "$OUT"

FLAGS="-target powerpc-gekko-ibm-kuribo-eabi -nostdlib -nodefaultlibs -ffreestanding -fno-builtin -fno-addrsig \
  -fno-exceptions -fno-unwind-tables -fdeclspec -Oz -msoft-float -Wall -Wno-unused-function \
  -I include -I .. -I ../enet/include -DENET_PPW -c"
# PPS3_DEBUG=1 sh build.sh: the session's 64 KB log file and write journal (session.cpp). Releases leave them out.
[ "${PPS3_DEBUG:-0}" = 1 ] && FLAGS="$FLAGS -DPPS3_DEBUG"
# PPS3_NOPPO=1 with PPS3_DEBUG=1: without PPOnline's backend and chat, which direct test matches do not use.
[ "${PPS3_DEBUG:-0}" = 1 ] && [ "${PPS3_NOPPO:-0}" = 1 ] && FLAGS="$FLAGS -DPPS3_NOPPO"
# PPS3_CENSUS=1 with PPS3_DEBUG=1: the timing probe's page census. PPS3_RBT=1 (below): the rollback
# self-test ("rollbackTest") in its place; the two together are too big for PPS1 to load.
[ "${PPS3_DEBUG:-0}" = 1 ] && [ "${PPS3_CENSUS:-0}" = 1 ] && FLAGS="$FLAGS -DPPS3_CENSUS"
# PPS3_RBT=1 with PPS3_DEBUG=1: the rollback test build, without the session's log, journal and test latency
# (online-only debugging), which leaves room for the self-test.
[ "${PPS3_DEBUG:-0}" = 1 ] && [ "${PPS3_RBT:-0}" = 1 ] && FLAGS="$FLAGS -DPPS3_RBT"
# PPS3_TESTLINK=1: a release build with the test latency ("testLatencyMs" and the like; session.h)
# and the snapshot engine's fallback for a Dolphin, which raises no write faults.
[ "${PPS3_TESTLINK:-0}" = 1 ] && [ "${PPS3_DEBUG:-0}" != 1 ] && FLAGS="$FLAGS -DPPS3_TESTLINK"
# A release leaves out the session's log lines: they only go to OSReport, which nobody sees on a Wii (15 KB).
[ "${PPS3_DEBUG:-0}" != 1 ] && [ "${PPS3_TESTLINK:-0}" != 1 ] && FLAGS="$FLAGS -DBO_NO_LOG"
# PPW_MEMTEST=1 sh build.sh: the memory test build (session.cpp), padded by PPW_MEMTEST_PAD bytes.
[ "${PPW_MEMTEST:-0}" = 1 ] && FLAGS="$FLAGS -DPPW_MEMTEST -DPPW_MEMTEST_PAD=${PPW_MEMTEST_PAD:-160000}"
# The modules run from the Network heap in MEM2, more than 32 MB from the game's code in MEM1: a call
# to the game must be long (lis/addi/mtctr/bctr). The updater and the chat module make every call long
# (-mlongcall). The main module calls inside itself with a plain `bl` and the game's functions through
# the stubs of dol_calls.c (their targets: dol_calls.lst, below), and puts every function and object in
# its own section, so that its link can leave out what nothing calls (gc_discard). The loader (MEM1,
# Syringe heap) needs none of it.
MAIN="-mlongcall"
GCS="-ffunction-sections -fdata-sections"
OBJS=""
for f in ../enet/callbacks.c ../enet/host.c ../enet/list.c ../enet/packet.c ../enet/peer.c ../enet/protocol.c \
         ../enet/ppw.c ../json.c ../mm.c ../mirror.c ../p2p.c ../ppo_serve.c ../ppw_net_wii.c ../rooms.c libc.c \
         ../match/bo_control.c ../match/bo_frame.c ../match/bo_gekko.c ../match/bo_setup_hash.c \
         ../match/bo_start.c ../match/bo_lockstep.c ../match/bo_session.c ../match/ranked_setup.c ../online.c \
         dol_calls.c; do
  o="$OUT/$(basename "$f" .c).o"
  "$LLVM/clang" -x c -std=c99 $GCS $FLAGS "$f" -o "$o"
  OBJS="$OBJS $o"
done
# The reports' TLS client: https.c, ranked_report.c, the TCP socket and BearSSL, with BearSSL's config.
BS="../third_party/bearssl"
mkdir -p "$OUT/tls"
for f in ../https.c ../ranked_report.c update_tcp.c tls_sizes.c $(cd "$BS" && ls src/*/*.c | sed "s#^#$BS/#"); do
  o="$OUT/tls/$(basename "$f" .c).o"
  "$LLVM/clang" -x c -std=c99 $GCS $FLAGS -include "$BS/ppw_config.h" -I "$BS/inc" -I "$BS/src" \
    "$f" -o "$o"
  [ "$f" = tls_sizes.c ] || OBJS="$OBJS $o"
done
CXX="-x c++ -fno-rtti -fno-c++-static-destructors -fno-use-cxa-atexit"
"$LLVM/clang" $CXX $GCS $FLAGS netprobe.cpp -o "$OUT/netprobe.o"
"$LLVM/clang" $CXX $GCS $FLAGS session.cpp -o "$OUT/session.o"
"$LLVM/clang" $CXX $GCS $FLAGS lowlat.cpp -o "$OUT/lowlat.o"
"$LLVM/clang" $CXX $GCS $FLAGS snapshot.cpp -o "$OUT/snapshot.o"
"$LLVM/clang" $CXX $GCS $FLAGS rollback_sound.cpp -o "$OUT/rollback_sound.o"
"$LLVM/clang" $CXX $GCS $FLAGS preload.cpp -o "$OUT/preload.o"
"$LLVM/clang" $CXX $GCS $FLAGS lobby.cpp -o "$OUT/lobby.o"
"$LLVM/clang" $CXX $GCS $FLAGS ppo_backend.cpp -o "$OUT/ppo_backend.o"
"$LLVM/clang" $CXX $GCS $FLAGS chat_load.cpp -o "$OUT/chat_load.o"
# The updater's own objects (prefixed upd_ so they never mix with the main module's json.o and libc.o).
UOBJS=""
for f in update_tcp.c ../update.c ../update_slots.c ../card.c ../crypto/sha256.c ../crypto/monocypher.c ../json.c libc.c; do
  o="$OUT/upd_$(basename "$f" .c).o"
  "$LLVM/clang" -x c -std=c99 $MAIN $FLAGS -DPPW_UPD "$f" -o "$o"
  UOBJS="$UOBJS $o"
done
"$LLVM/clang" $CXX $MAIN $FLAGS -DPPW_UPD update.cpp -o "$OUT/upd_wii.o"
"$LLVM/clang" $CXX $FLAGS loader.cpp -o "$OUT/loader.o"
PY="${PYTHON:-$(command -v python || command -v python3)}"
LST="$GC/lib/BrawlHeaders/RSBE01.lst"

# What _prolog cannot reach, found by a garbage-collected link of a module's objects and left out of its
# own link (-r keeps every section otherwise): writes $OUT/<name>_discard.ld.
gc_discard()
{
  name="$1"
  shift
  "$LLVM/ld.lld" "$@" --gc-sections -e _prolog -u _epilog -u _unresolved --unresolved-symbols=ignore-all \
    --print-gc-sections -o "$OUT/${name}_gc.elf" > "$OUT/${name}_gc.txt" 2>&1
  { printf 'SECTIONS\n{\n    /DISCARD/ : {\n'
    sed -n 's#^.*removing unused section .*/\([^/:]*\.o\):(\(.*\))$#        *\1(\2)#p' "$OUT/${name}_gc.txt"
    printf '    }\n}\n'; } > "$OUT/${name}_discard.ld"
  echo "$name.rel: $(grep -c 'removing unused section' "$OUT/${name}_gc.txt") unused sections left out"
}

# PPWNET_main.rel: the network code, linked into the Network heap by the loader (Project+/pf/ppwnet/).
MOBJS="$OBJS $OUT/netprobe.o $OUT/session.o $OUT/lowlat.o $OUT/snapshot.o $OUT/rollback_sound.o $OUT/preload.o $OUT/lobby.o $OUT/ppo_backend.o $OUT/chat_load.o"
gc_discard PPWNET_main $MOBJS
"$LLVM/ld.lld" $MOBJS -T "$OUT/PPWNET_main_discard.ld" -T "$GC/test.ld" --unresolved-symbols=ignore-all -e _prolog -r \
  -Map "$OUT/PPWNET_main.map" -o "$OUT/PPWNET_main.elf"
# dol_calls.c's targets: each stub's map entry again, as __dol_<name>.
for n in $(sed -n 's/^DOL(\(.*\))\r*$/\1/p' dol_calls.c); do
  sed -n "s/:$n\r*\$/:__dol_$n/p" "$LST"
done > "$OUT/dol_calls.lst"
"$E2R" "$OUT/PPWNET_main.elf" -s "$LST" "$OUT/dol_calls.lst" --rel-id 21299
[ ! -f "$OUT/PPWNET_main.elf.rel" ] || mv "$OUT/PPWNET_main.elf.rel" "$OUT/PPWNET_main.rel"
"$PY" -I "$UP/tools/gamecode/reltool.py" check "$OUT/PPWNET_main.rel" --elf "$OUT/PPWNET_main.elf"

# PPWUPD.rel: the updater, in the Network heap during PPS1's plugin load only (Project+/pf/ppwnet/).
"$LLVM/ld.lld" $UOBJS "$OUT/upd_wii.o" -T "$GC/test.ld" --unresolved-symbols=ignore-all -e _prolog -r \
  -Map "$OUT/PPWUPD.map" -o "$OUT/PPWUPD.elf"
"$E2R" "$OUT/PPWUPD.elf" -s "$LST" --rel-id 21300
[ ! -f "$OUT/PPWUPD.elf.rel" ] || mv "$OUT/PPWUPD.elf.rel" "$OUT/PPWUPD.rel"
"$PY" -I "$UP/tools/gamecode/reltool.py" check "$OUT/PPWUPD.rel" --elf "$OUT/PPWUPD.elf"

# PPWCHAT.rel: the chat module (above). chat_wii.cpp with hardware floats (the game's GX and MTX calls
# take floats in FPRs); the rest soft-float as everywhere else (it has no floats).
COBJS=""
for f in ../chat/chat.c ../chat/chat_crypto.c ../chat/chat_text.c ../chat/chat_quick.c ../chat/chat_member.c \
         ../chat/monocypher/monocypher.c ../chat/monocypher/monocypher-ed25519.c ../json.c libc.c; do
  o="$OUT/chat_$(basename "$f" .c).o"
  "$LLVM/clang" -x c -std=c99 $MAIN $FLAGS -DPPW_UPD -ffunction-sections -fdata-sections "$f" -o "$o"
  COBJS="$COBJS $o"
done
"$LLVM/clang" $CXX $MAIN $(echo "$FLAGS" | sed 's/-msoft-float//') -ffunction-sections -fdata-sections chat_wii.cpp \
  -o "$OUT/chat_wii.o"
COBJS="$COBJS $OUT/chat_wii.o"
gc_discard PPWCHAT $COBJS
"$LLVM/ld.lld" $COBJS -T "$OUT/PPWCHAT_discard.ld" -T "$GC/test.ld" --unresolved-symbols=ignore-all -e _prolog -r \
  -Map "$OUT/PPWCHAT.map" -o "$OUT/PPWCHAT.elf"
"$E2R" "$OUT/PPWCHAT.elf" -s "$LST" --rel-id 21302
[ ! -f "$OUT/PPWCHAT.elf.rel" ] || mv "$OUT/PPWCHAT.elf.rel" "$OUT/PPWCHAT.rel"
"$PY" -I "$UP/tools/gamecode/reltool.py" check "$OUT/PPWCHAT.rel" --elf "$OUT/PPWCHAT.elf"

# PPS3_SELFPLAY=1: PPWPLAY.rel, the module of a Wii that plays by itself (selfplay_wii.cpp; tests only), with
# the chat module's id, whose place it takes.
if [ "${PPS3_SELFPLAY:-0}" = 1 ]; then
  "$LLVM/clang" $CXX $MAIN $FLAGS -DPPW_UPD selfplay_wii.cpp -o "$OUT/selfplay_wii.o"
  POBJS="$OUT/selfplay_wii.o $OUT/chat_libc.o"
  "$LLVM/ld.lld" $POBJS -T "$GC/test.ld" --unresolved-symbols=ignore-all -e _prolog -r -Map "$OUT/PPWPLAY.map" \
    -o "$OUT/PPWPLAY.elf"
  "$E2R" "$OUT/PPWPLAY.elf" -s "$LST" --rel-id 21302
  [ ! -f "$OUT/PPWPLAY.elf.rel" ] || mv "$OUT/PPWPLAY.elf.rel" "$OUT/PPWPLAY.rel"
  "$PY" -I "$UP/tools/gamecode/reltool.py" check "$OUT/PPWPLAY.rel" --elf "$OUT/PPWPLAY.elf"
fi

# No relative branch may leave any module (both run from MEM2): reltool's far_branches.
"$PY" -I -c "import sys; sys.path.insert(0, sys.argv[1]); import reltool as t
bad = 0
for p in sys.argv[2:]:
    far = t.far_branches(t.Rel(p, 'loader'))
    for x in far[:20]: print('far branch:', p, x)
    print('%s: far relative branches: %d' % (p, len(far))); bad += len(far)
sys.exit(1 if bad else 0)" "$UP/tools/gamecode" "$OUT/PPWNET_main.rel" "$OUT/PPWUPD.rel" "$OUT/PPWCHAT.rel"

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
    if a > 32 or b > 32: sys.exit('the game links only RELs aligned to 32 bytes or less')" "$OUT/PPWNET_main.rel" "$OUT/PPWUPD.rel" "$OUT/PPWCHAT.rel" "$OUT/PPWNET.rel"
# PPS1 reads PPWNET_main.rel into 384 KB (s1.cpp MAIN_READ_MAX): a file that fills it is refused.
"$PY" -I -c "import os, sys
n = os.path.getsize(sys.argv[1])
print('PPWNET_main.rel: %d bytes, %d under the 393,215 PPS1 can read' % (n, 393215 - n))
sys.exit(0 if n <= 393215 else 'PPWNET_main.rel is too big for PPS1')" "$OUT/PPWNET_main.rel"
ls -l "$OUT/PPWNET.rel" "$OUT/PPWNET_main.rel" "$OUT/PPWUPD.rel" "$OUT/PPWCHAT.rel"
