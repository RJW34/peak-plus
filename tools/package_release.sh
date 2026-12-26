#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
#
# Builds the five files a Wii needs and the Peak+ launcher, and packs them as a release, laid out like
# the SD card:
#   sh tools/package_release.sh [name]   ->   .build/release/peak-plus-<name>.zip
#                                             .build/release/peak-plus-<name>-source.zip
# <name> defaults to the short commit (with -dirty when the tree has uncommitted changes). Nothing is
# uploaded or tagged: publishing is a person's decision. Needs what the builds need (README.md,
# "Building from source"): sh tools/fetch_upstream.sh first, and Python 3.
#
# With UPDATE_CHANNEL=stable or beta it also signs the release for the Wii's auto-updater
#: tools/sign_manifest.py writes .build/release/update/ (<channel>/
# manifest.json and manifest.sig, f/<sha256>.rel), the folder a mirror serves as the Wii's
# "updateUrl". <name> is then the release's version (v plus three numbers, like v0.4.1). The key is
# UPDATE_KEY (a PEM file; default .build/keys/update_release_ed25519.pem, the release key) or the
# UPDATE_SIGNING_KEY environment variable; it must match online/update_key.h. BRAWL_ONLINE_VERSION
# (like 0.2.64) goes into the manifest when set, LAUNCHER_NEWS the line the launcher's home screen shows.
#
# The zip holds SD/Project+/pf/plugins/PPS1.rel, SD/Project+/pf/ppwnet/PPWNET_main.rel,
# SD/Project+/pf/ppwnet/PPWUPD.rel (the updater, in memory at boot only),
# SD/Project+/pf/ppwnet/PPOnlineMain.rel and SD/Project+/pf/ppwnet/PPWCHAT.rel (the chat module),
# SD/apps/project+online/ (the launcher: boot.dol, meta.xml, icon.png, textures.tpl; launcher/build.sh, which needs
# devkitPPC or Docker), the
# player's part of README.md, an example ppw_net.json,
# the licences (ours, Brawl Online's game code, Syriinge, ENet, xxHash, Monocypher, BearSSL, liblzma's
# SHA-256), BUILD_INFO.txt and SHA256SUMS.txt. No Nintendo file is in it (of Project+ only its launcher, NOTICE), and no account:
# ppw_net.json is the player's own. The -source zip is `git archive` of the commit (GPL-2.0: the source goes with it).
set -e
cd "$(dirname "$0")/.."
ROOT="$(pwd)"
UP="$ROOT/upstream/brawlonline.net"
PY="${PYTHON:-$(command -v python3 || command -v python)}"

[ -d "$UP/.git" ] || { echo "no upstream checkout: run sh tools/fetch_upstream.sh first" >&2; exit 1; }
LOCK="$(tr -d '\r\n' < upstream.lock)"
UPHEAD="$(git -C "$UP" rev-parse HEAD)"
if [ "$UPHEAD" != "$LOCK" ] && [ -z "$ALLOW_OTHER_UPSTREAM" ]; then
  echo "upstream is at $UPHEAD but upstream.lock says $LOCK." >&2
  echo "Run sh tools/fetch_upstream.sh, or set ALLOW_OTHER_UPSTREAM=1 for a test build." >&2
  exit 1
fi
COMMIT="$(git rev-parse HEAD)"
DIRTY=""
[ -z "$(git status --porcelain --untracked-files=no)" ] || DIRTY="-dirty"
NAME="${1:-$(git rev-parse --short=7 HEAD)$DIRTY}"

echo "== building (ours $COMMIT$DIRTY, Brawl Online $UPHEAD)"
sh s1/build.sh
sh online/wii/build.sh
sh online/ppo/build.sh
sh launcher/build.sh "$NAME"

REL="$ROOT/.build/release"
STAGE="$REL/peak-plus-$NAME"
rm -rf "$STAGE" "$STAGE.zip" "$STAGE-source.zip"
mkdir -p "$STAGE/SD/Project+/pf/plugins" "$STAGE/SD/Project+/pf/ppwnet" "$STAGE/SD/apps/project+online" "$STAGE/licenses"
cp s1/build/PPS1.rel "$STAGE/SD/Project+/pf/plugins/"
cp .build/wii/PPWNET_main.rel .build/wii/PPWUPD.rel .build/ppo/PPOnlineMain.rel .build/wii/PPWCHAT.rel \
  "$STAGE/SD/Project+/pf/ppwnet/"
cp .build/launcher/boot.dol .build/launcher/meta.xml .build/launcher/icon.png .build/launcher/textures.tpl \
  "$STAGE/SD/apps/project+online/"

cp LICENSE NOTICE "$STAGE/"
cp online/enet/LICENSE "$STAGE/licenses/ENet-MIT.txt"
sed -n '1,/^ \*\/$/p' online/match/xxhash.h > "$STAGE/licenses/xxHash-BSD-2-Clause.txt"
cp "$UP/game-code/LICENSE" "$STAGE/licenses/BrawlOnline-game-code-MIT.txt"
cp "$UP/game-code/NOTICE" "$STAGE/licenses/BrawlOnline-game-code-NOTICE.txt"
cp "$UP/game-code/lib/Syriinge/LICENSE" "$STAGE/licenses/Syriinge-MIT.txt"
cp online/third_party/bearssl/LICENSE.txt "$STAGE/licenses/BearSSL-MIT.txt"
sed -n '1,/^\/\/ <https:\/\/creativecommons.org/p' online/crypto/monocypher.c > "$STAGE/licenses/Monocypher-BSD-2-Clause-or-CC0.txt"
awk '{print} /^\/\/\/\/\/\/\/\/\/\/+$/ && ++n == 2 {exit}' online/crypto/sha256.c > "$STAGE/licenses/liblzma-sha256-public-domain.txt"

# the account installers (Windows + macOS/Linux), the safe diagnostic log collector (Windows) and the
# mirror's receiver
cp "$ROOT/tools/install_account.ps1" "$ROOT/tools/Install account.bat" "$ROOT/tools/install_account.sh" \
   "$ROOT/tools/collect_logs.ps1" "$ROOT/tools/Collect logs.bat" "$ROOT/tools/peakplus_mirror.py" \
   "$ROOT/tools/Peak+ mirror.bat" "$ROOT/SETUP.md" "$STAGE/"

cat > "$STAGE/ppw_net.example.json" <<'EOF'
{
  "server": "SERVER_ADDRESS",
  "port": 43113,
  "uid": "from your user.json",
  "playKey": "from your user.json",
  "connectCode": "from your user.json, like ABCD#123",
  "displayName": "from your user.json",
  "nwc24": true
}
EOF

"$PY" -I - "$ROOT/README.md" "$STAGE/README.md" "$NAME" <<'EOF'
import sys
src, out, name = sys.argv[1:4]
text = open(src, encoding="utf-8").read()
a, b = "<!-- release:start -->", "<!-- release:end -->"
if a not in text or b not in text:
    sys.exit("README.md has no release markers")
part = text[text.index(a) + len(a):text.index(b)].strip()
head = ("# Peak+ " + name + "\n\nThe full README, the source and the issue tracker: "
        "https://github.com/RJW34/peak-plus\n\n")
open(out, "w", encoding="utf-8", newline="\n").write(head + part + "\n")
EOF

{
  echo "Peak+ $NAME"
  echo "built        $(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "peak-plus    $COMMIT$DIRTY"
  echo "brawlonline  $UPHEAD (PPOnlineMain.rel is its game-code/PPOnline, Project+ only, unchanged)"
  echo "toolchain    $(ls -d "$UP"/toolchains/kuribo-llvm-* | xargs -n1 basename), $(ls -d "$UP"/toolchains/elf2rel-* | xargs -n1 basename)"
} > "$STAGE/BUILD_INFO.txt"

"$PY" -I - "$STAGE" "$STAGE.zip" <<'EOF'
import hashlib, os, sys, zipfile
stage, out = sys.argv[1:3]
files = []
for d, dirs, names in os.walk(stage):
    dirs.sort()
    for n in sorted(names):
        files.append(os.path.relpath(os.path.join(d, n), stage).replace(os.sep, "/"))
sums = ["%s  %s" % (hashlib.sha256(open(os.path.join(stage, f), "rb").read()).hexdigest(), f) for f in files]
open(os.path.join(stage, "SHA256SUMS.txt"), "w", newline="\n").write("\n".join(sums) + "\n")
files.append("SHA256SUMS.txt")
top = os.path.basename(stage)
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for f in files:
        info = zipfile.ZipInfo(top + "/" + f, (2026, 1, 1, 0, 0, 0))  # fixed time: same input, same zip
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = 0o644 << 16
        z.writestr(info, open(os.path.join(stage, f), "rb").read())
for f in files:
    print("%9d  %s" % (os.path.getsize(os.path.join(stage, f)), f))
EOF
if [ -n "$UPDATE_CHANNEL" ]; then
  echo "== signing $NAME for the $UPDATE_CHANNEL channel"
  "$PY" -I tools/sign_manifest.py --out "$REL/update" --version "$NAME" --channel "$UPDATE_CHANNEL" \
    --main .build/wii/PPWNET_main.rel --upd .build/wii/PPWUPD.rel --ppo .build/ppo/PPOnlineMain.rel \
    --chat .build/wii/PPWCHAT.rel \
    --launcher .build/launcher --pps1 s1/build/PPS1.rel --news "${LAUNCHER_NEWS:-}" \
    --key "${UPDATE_KEY:-$ROOT/.build/keys/update_release_ed25519.pem}" --brawl-online "${BRAWL_ONLINE_VERSION:-}"
fi
git archive --format=zip --prefix="peak-plus-$NAME-source/" -o "$STAGE-source.zip" HEAD
ls -l "$STAGE.zip" "$STAGE-source.zip"
[ -z "$DIRTY" ] || echo "note: the tree has uncommitted changes; the -source zip is the last commit, not what was built"
