#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
#
# Builds the Peak+ launcher, Project+'s launcher (iGlitch's Brawl Mod Launcher) with Peak+ built in:
# .build/launcher/boot.dol and its Homebrew Channel files beside it (textures.tpl, meta.xml with the
# version, icon.png). With devkitPPC installed (DEVKITPPC set, as in CI's devkitpro/devkitppc
# container) it runs make directly; otherwise in devkitPro's Docker image, the release the
# Brawl Mod Launcher is built with.
#   sh launcher/build.sh [version]
# KEYINC=<folder with an update_key.h> builds against another update key, TESTSCRIPT=1 reads
# sd:/peakplus_test.txt for button presses (tests only), LAB=1 asks the PC what to do first (lab.h, tests only).
set -e
cd "$(dirname "$0")/.."
ROOT="$(pwd)"
VERSION="${1:-dev}"
OUT="${LAUNCHER_OUT:-.build/launcher}"
mkdir -p "$OUT"
# make works in a copy: the build folder and boot.elf stay out of the source tree
BUILD='rm -rf /tmp/peak && mkdir -p /tmp/peak/key && cp -r launcher online /tmp/peak/ &&
  if [ -n "$KEYINC" ]; then cp "$KEYINC/update_key.h" /tmp/peak/key/ && KEY=/tmp/peak/key; fi &&
  make -C /tmp/peak/launcher VERSION="$VERSION" KEYINC="$KEY" TESTSCRIPT="$TESTSCRIPT" LAB="$LAB" >/tmp/peak/make.log 2>&1 ||
  { tail -40 /tmp/peak/make.log; exit 1; }; cp /tmp/peak/launcher/boot.dol "$OUT/boot.dol"'
if [ -n "$DEVKITPPC" ]; then
  VERSION="$VERSION" KEYINC="$KEYINC" TESTSCRIPT="$TESTSCRIPT" LAB="$LAB" OUT="$ROOT/$OUT" sh -c "$BUILD"
else
  case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) SRC="$(cygpath -m "$ROOT")";; *) SRC="$ROOT";; esac
  MSYS_NO_PATHCONV=1 docker run --rm -v "$SRC:/src" -w /src \
    -e VERSION="$VERSION" -e KEYINC="$KEYINC" -e TESTSCRIPT="$TESTSCRIPT" -e LAB="$LAB" -e OUT="/src/$OUT" \
    devkitpro/devkitppc:20260117 sh -c "$BUILD"
fi
cp launcher/textures/textures.tpl "$OUT/textures.tpl"
sed "s/@VERSION@/$VERSION/" launcher/meta.xml > "$OUT/meta.xml"
cp art/icon.png "$OUT/icon.png"
ls -l "$OUT/boot.dol" "$OUT/textures.tpl" "$OUT/meta.xml" "$OUT/icon.png"
