#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
"""Writes and signs the auto-updater's manifest.

    python tools/sign_manifest.py --out DIR --version v0.4.1 [--channel stable]
        [--main .build/wii/PPWNET_main.rel] [--upd .build/wii/PPWUPD.rel] [--ppo .build/ppo/PPOnlineMain.rel]
        [--chat .build/wii/PPWCHAT.rel] [--key .build/keys/update_release_ed25519.pem] [--serial N]
        [--brawl-online 0.2.64] [--notes TEXT]

DIR becomes the folder a Wii's "updateUrl" (ppw_net.json) points at, ready to be served as it is:

    DIR/<channel>/manifest.json   the manifest, the exact bytes that were signed
    DIR/<channel>/manifest.sig    64 raw bytes: the Ed25519 signature of manifest.json
    DIR/f/<sha256>.rel            the four files (the main module, the updater, PPOnline, the chat
                                  module), named by hash (never stale in a cache), shared by the
                                  channels; the manifest names them relative to updateUrl

The manifest lists PPS1's three files under "files" and the chat module under "extraFiles": an updater
from before the chat module reads "files" alone and refuses a manifest with a name it does not know
there, so it still installs the release (without the chat module, which the next boot's updater adds).

The serial only goes up, across every channel: a Wii takes a manifest only when its serial is above
every release on its card, so an old signed manifest replayed later is refused. The next serial is one
above the highest of: the state file next to the key (<key>.serial), every manifest already in DIR, and
--serial when given (which must itself be higher). The state file is written after a successful run;
with the key from the environment there is none, and DIR must hold the mirror's current manifests.

The key must be the one whose public half is compiled into the Wii (online/update_key.h): any other
is refused, since a Wii would refuse what it signs. The private key never leaves the file it is read
from (or the UPDATE_SIGNING_KEY environment variable, PEM text, for a CI job) and is never printed.
Nothing is uploaded: publishing DIR is a person's decision.
"""
import argparse
import hashlib
import json
import os
import re
import sys

try:
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
except ImportError:
    sys.exit("sign_manifest.py needs Python's cryptography package (pip install cryptography); this is "
             + sys.executable)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAMES = ("PPWNET_main.rel", "PPWUPD.rel", "PPOnlineMain.rel")  # online/update_slots.h UPD_FILE_NAMES, in order
EXTRA_NAMES = ("PPWCHAT.rel",)                                # online/update.h UPD_CHAT
MANIFEST_MAX = 4096                               # online/update.h UPD_MANIFEST_MAX
LIMITS = {"channel": 15, "version": 23, "brawlOnline": 23, "notes": 100}  # UpdManifest's fields


def header_value(path, name):
    m = re.search(r"#define\s+%s\s+(\d+)u?" % name, open(path, encoding="utf-8").read())
    if not m:
        sys.exit("%s: no %s" % (path, name))
    return int(m.group(1))


def compiled_key():
    """The Wii's public key and its label, from online/update_key.h."""
    text = open(os.path.join(ROOT, "online", "update_key.h"), encoding="utf-8").read()
    body = re.search(r"UPDATE_PUBLIC_KEY\[32\]\s*=\s*\{([^}]*)\}", text).group(1)
    key = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", body))
    label = re.search(r'#define\s+UPDATE_KEY_NAME\s+"([^"]*)"', text).group(1)
    if len(key) != 32:
        sys.exit("online/update_key.h: UPDATE_PUBLIC_KEY is not 32 bytes")
    return key, label


def build_manifest(serial, channel, version, files, pps1, api, netcode, ppom, brawl_online="", commit="",
                   notes=""):
    """manifest.json's bytes. files: [(name, data)] in NAMES order, then EXTRA_NAMES."""
    m = {"format": 1, "serial": serial, "channel": channel, "version": version}
    if brawl_online:
        m["brawlOnline"] = brawl_online
    if commit:
        m["brawlOnlineCommit"] = commit
    m.update({"netcode": netcode, "ppom": ppom, "api": api, "pps1": pps1})
    if notes:
        m["notes"] = notes
    entries = [{"name": n, "size": len(d), "sha256": hashlib.sha256(d).hexdigest(),
                "url": "f/%s.rel" % hashlib.sha256(d).hexdigest()} for n, d in files]
    m["files"] = entries[:len(NAMES)]
    m["extraFiles"] = entries[len(NAMES):]
    for k, most in LIMITS.items():
        if len(str(m.get(k, ""))) > most:
            sys.exit("%s is longer than the Wii keeps (%d characters)" % (k, most))
    text = json.dumps(m, indent=1, ensure_ascii=True).encode("ascii") + b"\n"
    if len(text) >= MANIFEST_MAX:  # update.cpp keeps one byte for its NUL
        sys.exit("manifest.json is %d bytes; the Wii reads at most %d" % (len(text), MANIFEST_MAX - 1))
    return text


def highest_serial(out):
    best = 0
    if os.path.isdir(out):
        for ch in os.listdir(out):
            p = os.path.join(out, ch, "manifest.json")
            if os.path.isfile(p):
                best = max(best, int(json.load(open(p, encoding="ascii"))["serial"]))
    return best


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", required=True)
    ap.add_argument("--version", required=True, help="the release's name, v plus three numbers")
    ap.add_argument("--channel", default="stable", choices=("stable", "beta"))
    ap.add_argument("--main", default=os.path.join(ROOT, ".build", "wii", "PPWNET_main.rel"))
    ap.add_argument("--upd", default=os.path.join(ROOT, ".build", "wii", "PPWUPD.rel"))
    ap.add_argument("--ppo", default=os.path.join(ROOT, ".build", "ppo", "PPOnlineMain.rel"))
    ap.add_argument("--chat", default=os.path.join(ROOT, ".build", "wii", "PPWCHAT.rel"))
    ap.add_argument("--key", default=os.path.join(ROOT, ".build", "keys", "update_release_ed25519.pem"))
    ap.add_argument("--serial", type=int, help="this serial (must be above every earlier one)")
    ap.add_argument("--brawl-online", default="", help="the Brawl Online release it follows, like 0.2.64")
    ap.add_argument("--notes", default="", help="one line the Wii logs (100 characters at most)")
    ap.add_argument("--netcode", type=int, default=2, help="Brawl Online's NETCODE_VERSION it plays (2 today)")
    a = ap.parse_args()

    pem = os.environ.get("UPDATE_SIGNING_KEY")
    pem = pem.encode("ascii") if pem else open(a.key, "rb").read()
    key = serialization.load_pem_private_key(pem, password=None)
    if not isinstance(key, Ed25519PrivateKey):
        sys.exit("the key is not an Ed25519 key")
    pub = key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    wii_key, label = compiled_key()
    if pub != wii_key:
        sys.exit("this key is not the one in online/update_key.h (%s): a Wii would refuse what it signs" % label)

    # From the environment (CI) there is no state file: DIR (the mirror's copy) and --serial decide.
    state = None if os.environ.get("UPDATE_SIGNING_KEY") else a.key + ".serial"
    last = max(highest_serial(a.out), int(open(state).read()) if state and os.path.isfile(state) else 0)
    serial = a.serial if a.serial is not None else last + 1
    if serial <= last:
        sys.exit("serial %d is not above %d, the highest already used: a Wii would refuse it" % (serial, last))

    api_h = os.path.join(ROOT, "online", "wii", "ppw_api.h")
    ppom_h = os.path.join(ROOT, "upstream", "brawlonline.net", "game-code", "PPOnline", "include", "ppom.h")
    ppom = int(re.search(r"const u16 VERSION = (\d+);", open(ppom_h, encoding="utf-8").read()).group(1)) \
        if os.path.isfile(ppom_h) else 0
    lock = os.path.join(ROOT, "upstream.lock")
    commit = open(lock).read().strip() if os.path.isfile(lock) else ""
    files = [(NAMES[0], open(a.main, "rb").read()), (NAMES[1], open(a.upd, "rb").read()),
             (NAMES[2], open(a.ppo, "rb").read()), (EXTRA_NAMES[0], open(a.chat, "rb").read())]
    text = build_manifest(serial, a.channel, a.version, files, header_value(api_h, "PPW_PPS1_NEEDED"),
                          header_value(api_h, "PPW_API_VERSION"), a.netcode, ppom, a.brawl_online, commit, a.notes)
    sig = key.sign(text)
    key.public_key().verify(sig, text)

    os.makedirs(os.path.join(a.out, a.channel), exist_ok=True)
    os.makedirs(os.path.join(a.out, "f"), exist_ok=True)
    for name, data in files:
        open(os.path.join(a.out, "f", hashlib.sha256(data).hexdigest() + ".rel"), "wb").write(data)
    open(os.path.join(a.out, a.channel, "manifest.json"), "wb").write(text)
    open(os.path.join(a.out, a.channel, "manifest.sig"), "wb").write(sig)
    if state:
        open(state, "w").write("%d\n" % serial)
    print("%s/manifest.json: serial %d, %s, %d bytes, signed with the %s" % (a.channel, serial, a.version,
                                                                               len(text), label))
    for name, data in files:
        print("  %s %d %s" % (name, len(data), hashlib.sha256(data).hexdigest()))


if __name__ == "__main__":
    main()
