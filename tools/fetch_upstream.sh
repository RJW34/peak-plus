#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Fetch Brawl Online's source at the commit in upstream.lock (or the one given), with only the parts
# this project builds and tests against, and install its pinned toolchain:
#   sh tools/fetch_upstream.sh [commit]   ->   upstream/brawlonline.net
# Uses only the public GitHub repository, never Brawl Online's own servers.
set -e
cd "$(dirname "$0")/.."
SHA="${1:-$(cat upstream.lock)}"
DIR=upstream/brawlonline.net
if [ ! -d "$DIR/.git" ]; then
  git clone --filter=blob:none --no-checkout https://github.com/sarahkittyy/brawlonline.net "$DIR"
fi
cd "$DIR"
# game-code and tools/gamecode build the plugins; core, the Dolphin parts and picojson are what the
# PC tests (online/match/test) compile and copy functions from; docs is what the notes cite.
git sparse-checkout set --cone game-code tools/gamecode core/src/Rollback core/src/Online core/include \
  dolphin/Source/Core/Core/HLE dolphin/Source/Core/Core/Rollback \
  dolphin/Source/Core/Core/Brawlback/include/gekkonet dolphin/Externals/picojson docs
git fetch -q --filter=blob:none origin "$SHA"
git checkout -q --detach "$SHA"
git submodule update --init --depth 1 game-code/lib/BrawlHeaders
git -C game-code/lib/BrawlHeaders submodule update --init --depth 1
PY="${PYTHON:-$(command -v python3 || command -v python)}"
"$PY" -I tools/gamecode/setup_toolchain.py
echo "upstream at $(git rev-parse HEAD)"
