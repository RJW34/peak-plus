#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
"""Writes and signs the auto-updater's manifest.

    python tools/sign_manifest.py --out DIR --version v0.4.1 [--channel stable]
        [--main .build/wii/PPWNET_main.rel] [--upd .build/wii/PPWUPD.rel] [--ppo .build/ppo/PPOnlineMain.rel]
        [--chat .build/wii/PPWCHAT.rel] [--key .build/keys/update_release_ed25519.pem] [--serial N]
        [--brawl-online 0.2.64] [--notes TEXT]
        [--launcher .build/launcher] [--pps1 s1/build/PPS1.rel] [--news TEXT]
        [--pplus-dir DIR --pplus-version 3.2.1]

DIR becomes the folder a Wii's "updateUrl" (ppw_net.json) points at, ready to be served as it is:

    DIR/<channel>/manifest.json   the manifest, the exact bytes that were signed
    DIR/<channel>/manifest.sig    64 raw bytes: the Ed25519 signature of manifest.json
    DIR/f/<sha256>.rel            the four files (the main module, the updater, PPOnline, the chat
                                  module), named by hash (never stale in a cache), shared by the
                                  channels; the manifest names them relative to updateUrl

With --launcher (the folder launcher/build.sh fills) the manifest also pins card.json, the Peak+
launcher's list (launcher/source/PeakPlus/install.c reads it; online/card.h has the rules):

    DIR/f/<sha256>.json           card.json: the launcher's files (apps/project+online/boot.dol,
                                  meta.xml, icon.png, textures.tpl), PPS1.rel with its API version, the news line
                                  the launcher shows, and (with --pplus-dir) the Project+ build Peak+
                                  was tested on, as pplus.json
    DIR/f/<sha256>.<ext>          those files, named by hash like the rest

--pplus-dir is a folder holding Project+/ as it is on an SD card; every file under it goes into
pplus.json except the ones the launcher may never write there (online/card.c card_path_ok). An updater
from before card.json ignores the manifest's "card" key.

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


def compiled_key(header):
    """The Wii's public key and its label, from online/update_key.h."""
    text = open(header, encoding="utf-8").read()
    body = re.search(r"UPDATE_PUBLIC_KEY\[32\]\s*=\s*\{([^}]*)\}", text).group(1)
    key = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", body))
    label = re.search(r'#define\s+UPDATE_KEY_NAME\s+"([^"]*)"', text).group(1)
    if len(key) != 32:
        sys.exit("online/update_key.h: UPDATE_PUBLIC_KEY is not 32 bytes")
    return key, label


def build_manifest(serial, channel, version, files, pps1, api, netcode, ppom, brawl_online="", commit="",
                   notes="", card=None):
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
    if card is not None:
        m["card"] = pinned(card, "json")
    for k, most in LIMITS.items():
        if len(str(m.get(k, ""))) > most:
            sys.exit("%s is longer than the Wii keeps (%d characters)" % (k, most))
    text = json.dumps(m, indent=1, ensure_ascii=True).encode("ascii") + b"\n"
    if len(text) >= MANIFEST_MAX:  # update.cpp keeps one byte for its NUL
        sys.exit("manifest.json is %d bytes; the Wii reads at most %d" % (len(text), MANIFEST_MAX - 1))
    return text


CARD_MAX = 4096  # online/card.h CARD_JSON_MAX
PPLUS_MAX = 2 << 20  # launcher/source/PeakPlus/install.c PPLUS_JSON_MAX
LAUNCHER_DIR = "apps/project+online/"
LAUNCHER_FILES = ("boot.dol", "meta.xml", "icon.png", "textures.tpl")


def path_ok(group, path):
    """online/card.c card_path_ok, the same rule: the launcher refuses a list that breaks it."""
    p = path.lower()
    if len(path) >= 96 or not p or p.startswith("/") or p.endswith(("/", ".", " ")):
        return False
    if any(c not in "abcdefghijklmnopqrstuvwxyz0123456789_-.+ /" for c in p):
        return False
    for seg in p.split("/"):
        if not seg or seg == ".." or seg.startswith("."):
            return False
    if group == "launcher":
        return p.startswith(LAUNCHER_DIR) and "/" not in p[len(LAUNCHER_DIR):]
    if group == "pps1":
        return p == "project+/pf/plugins/pps1.rel"
    if group == "pplus":
        if not p.startswith("project+/") or p == "project+/pf/plugins/pps1.rel":
            return False
        rest = p[len("project+/"):]
        if rest == "pf/ppwnet" or rest.startswith("pf/ppwnet/") or rest.startswith("ppw_net.json") \
                or rest == "chat-identity.key":
            return False
        return True
    return False


def pinned(data, ext):
    """size, sha256 and url of a file served from f/."""
    h = hashlib.sha256(data).hexdigest()
    return {"size": len(data), "sha256": h, "url": "f/%s.%s" % (h, ext)}


def ext_of(name):
    e = os.path.splitext(name)[1].lstrip(".").lower()
    return e if e and e.isalnum() and len(e) <= 8 else "bin"


def build_card(launcher_dir, pps1_path, pps1_api, version, news, pplus_dir, pplus_version):
    """card.json's bytes and every file it pins: (card bytes, [(served name, data)])."""
    out = []
    card = {"format": 1, "launcher": version}
    if news:
        card["news"] = news
    files = []
    for name in LAUNCHER_FILES:
        data = open(os.path.join(launcher_dir, name), "rb").read()
        e = {"group": "launcher", "path": LAUNCHER_DIR + name}
        e.update(pinned(data, ext_of(name)))
        files.append(e)
        out.append((e["url"], data))
    if pps1_path:
        data = open(pps1_path, "rb").read()
        e = {"group": "pps1", "path": "Project+/pf/plugins/PPS1.rel", "api": pps1_api}
        e.update(pinned(data, "rel"))
        files.append(e)
        out.append((e["url"], data))
    card["files"] = files
    if pplus_dir:
        root = os.path.join(pplus_dir, "Project+")
        if not os.path.isdir(root):
            sys.exit("%s has no Project+ folder" % pplus_dir)
        entries = []
        for d, dirs, names in os.walk(root):
            dirs.sort()
            for n in sorted(names):
                full = os.path.join(d, n)
                rel = os.path.relpath(full, pplus_dir).replace(os.sep, "/")
                if not path_ok("pplus", rel):
                    continue
                data = open(full, "rb").read()
                e = {"path": rel}
                e.update(pinned(data, ext_of(n)))
                entries.append(e)
                out.append((e["url"], data))
        plist = json.dumps({"format": 1, "version": pplus_version, "files": entries}, indent=0,
                           ensure_ascii=True).encode("ascii") + b"\n"
        if len(plist) > PPLUS_MAX:
            sys.exit("pplus.json is %d bytes; the launcher reads at most %d" % (len(plist), PPLUS_MAX))
        ref = {"version": pplus_version}
        ref.update(pinned(plist, "json"))
        card["pplus"] = ref
        out.append((ref["url"], plist))
    for e in files:
        if not path_ok(e["group"], e["path"]):
            sys.exit("card.json: %s may not write %s" % (e["group"], e["path"]))
    text = json.dumps(card, indent=1, ensure_ascii=True).encode("ascii") + b"\n"
    if len(text) > CARD_MAX - 1:
        sys.exit("card.json is %d bytes; the launcher reads at most %d" % (len(text), CARD_MAX - 1))
    return text, out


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
    ap.add_argument("--launcher", help="the folder launcher/build.sh fills (boot.dol, meta.xml, icon.png, textures.tpl)")
    ap.add_argument("--pps1", help="PPS1.rel, offered by the launcher to cards whose PPS1 is too old")
    ap.add_argument("--news", default="", help="one line the launcher's home screen shows")
    ap.add_argument("--pplus-dir", help="a folder holding Project+/ as on an SD card: the build Peak+ was tested on")
    ap.add_argument("--pplus-version", default="", help="that build's version, as its Project+/info.xml says")
    ap.add_argument("--key-header", default=os.path.join(ROOT, "online", "update_key.h"),
                    help="the public key the Wii build has (a test build's own header for a test key)")
    a = ap.parse_args()
    if (a.pps1 or a.pplus_dir or a.news) and not a.launcher:
        sys.exit("--pps1, --pplus-dir and --news go in card.json, which needs --launcher")
    if a.pplus_dir and not a.pplus_version:
        sys.exit("--pplus-dir needs --pplus-version")

    pem = os.environ.get("UPDATE_SIGNING_KEY")
    pem = pem.encode("ascii") if pem else open(a.key, "rb").read()
    key = serialization.load_pem_private_key(pem, password=None)
    if not isinstance(key, Ed25519PrivateKey):
        sys.exit("the key is not an Ed25519 key")
    pub = key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    wii_key, label = compiled_key(a.key_header)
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
    card, card_files = None, []
    if a.launcher:
        card, card_files = build_card(a.launcher, a.pps1, header_value(api_h, "PPW_API_VERSION"), a.version,
                                      a.news, a.pplus_dir, a.pplus_version)
    text = build_manifest(serial, a.channel, a.version, files, header_value(api_h, "PPW_PPS1_NEEDED"),
                          header_value(api_h, "PPW_API_VERSION"), a.netcode, ppom, a.brawl_online, commit, a.notes,
                          card)
    sig = key.sign(text)
    key.public_key().verify(sig, text)

    os.makedirs(os.path.join(a.out, a.channel), exist_ok=True)
    os.makedirs(os.path.join(a.out, "f"), exist_ok=True)
    for name, data in files:
        open(os.path.join(a.out, "f", hashlib.sha256(data).hexdigest() + ".rel"), "wb").write(data)
    if card is not None:
        open(os.path.join(a.out, pinned(card, "json")["url"]), "wb").write(card)
        for url, data in card_files:
            open(os.path.join(a.out, url), "wb").write(data)
    open(os.path.join(a.out, a.channel, "manifest.json"), "wb").write(text)
    open(os.path.join(a.out, a.channel, "manifest.sig"), "wb").write(sig)
    if state:
        open(state, "w").write("%d\n" % serial)
    print("%s/manifest.json: serial %d, %s, %d bytes, signed with the %s" % (a.channel, serial, a.version,
                                                                               len(text), label))
    for name, data in files:
        print("  %s %d %s" % (name, len(data), hashlib.sha256(data).hexdigest()))
    if card is not None:
        print("  card.json %d %s (%d files)" % (len(card), hashlib.sha256(card).hexdigest(), len(card_files)))


if __name__ == "__main__":
    main()
