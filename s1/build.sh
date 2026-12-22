#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Build PPS1.rel, the S1 sync-test plugin, with Brawl Online's pinned toolchain
# (upstream/brawlonline.net/tools/gamecode/setup_toolchain.py installs it).
#   ./build.sh   ->   s1/build/PPS1.rel
set -e
cd "$(dirname "$0")"
UP="$(cd ../upstream/brawlonline.net && pwd)"  # sh tools/fetch_upstream.sh puts it there
GC="$UP/game-code"
TC="$UP/toolchains"
LLVM="$(ls -d "$TC"/kuribo-llvm-* | head -1)/bin"
E2R="$(ls "$TC"/elf2rel-*/elf2rel* | head -1)"
PY="${PYTHON:-$(command -v python || command -v python3)}"
mkdir -p build

CFLAGS="-target powerpc-gekko-ibm-kuribo-eabi -nostdlib -nodefaultlibs -fno-addrsig -fno-exceptions \
  -fno-rtti -fno-c++-static-destructors -fno-use-cxa-atexit -fno-unwind-tables -fdeclspec \
  -Oz -msoft-float -Wall -Wno-unused-function -DPPS1_PATCH=${PPS1_PATCH:-0} \
  -isystem ../online/wii/include -c"  # the main module's stdint.h/stddef.h (types only; no libc is linked)

for f in rel s1; do
  "$LLVM/clang" $CFLAGS "source/$f.cpp" -o "build/$f.o"
done
# The updater's slot files and SHA-256 (docs/AUTO_UPDATE_PLAN.md 2.6): plain C with no libc, shared with
# the main module and the PC tests.
"$LLVM/clang" $CFLAGS -x c -std=c99 ../online/update_slots.c -o build/update_slots.o
"$LLVM/clang" $CFLAGS -x c -std=c99 ../online/crypto/sha256.c -o build/sha256.o
"$LLVM/ld.lld" build/rel.o build/s1.o build/update_slots.o build/sha256.o -T "$GC/test.ld" --unresolved-symbols=ignore-all -e _prolog -r \
  -Map build/PPS1.map -o build/PPS1.elf
"$E2R" build/PPS1.elf -s "$GC/lib/BrawlHeaders/RSBE01.lst" --rel-id 21297
[ -f build/PPS1.elf.rel ] && mv build/PPS1.elf.rel build/PPS1.rel
ls build/*.rel
# Fails on any symbol that is neither ours nor in the symbol map (elf2rel leaves those 0: a call to
# address 0). Same check Brawl Online's build runs.
"$PY" -I "$UP/tools/gamecode/reltool.py" check build/PPS1.rel --elf build/PPS1.elf
