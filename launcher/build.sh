#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
#
# Builds the Peak+ launcher: .build/launcher/boot.dol, and its Homebrew Channel files beside it
# (meta.xml with the version, icon.png). With devkitPPC installed (DEVKITPPC set, as in CI's
# devkitpro/devkitppc container) it runs make directly; otherwise in devkitPro's Docker image.
#   sh launcher/build.sh [version]
set -e
cd "$(dirname "$0")/.."
ROOT="$(pwd)"
VERSION="${1:-dev}"
OUT="${LAUNCHER_OUT:-.build/launcher}"
mkdir -p "$OUT"
if [ -n "$DEVKITPPC" ]; then
  make -C launcher OUT="$ROOT/$OUT" VERSION="$VERSION" KEYINC="$KEYINC" TESTSCRIPT="$TESTSCRIPT"
else
  case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) SRC="$(cygpath -m "$ROOT")";; *) SRC="$ROOT";; esac
  MSYS_NO_PATHCONV=1 docker run --rm -v "$SRC:/src" -w /src/launcher devkitpro/devkitppc:latest \
    sh -c "make OUT=/src/$OUT VERSION=$VERSION KEYINC=$KEYINC TESTSCRIPT=$TESTSCRIPT"
fi
sed "s/@VERSION@/$VERSION/" launcher/meta.xml > "$OUT/meta.xml"
cp art/icon.png "$OUT/icon.png"
ls -l "$OUT/boot.dol" "$OUT/meta.xml" "$OUT/icon.png"
