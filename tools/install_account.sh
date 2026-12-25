#!/usr/bin/env bash
# Peak+: copies your Brawl Online account from macOS or Linux onto your Wii's SD card.
#
# Usage:
#   sh install_account.sh                          # auto-finds the SD card
#   sh install_account.sh --sd /Volumes/WII        # explicit SD card mount
#   sh install_account.sh --app-version 0.2.69     # override Brawl Online launcher version
#   sh install_account.sh --server host --port 43113
#
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

PY="$(command -v python3 || command -v python || true)"
if [ -z "$PY" ]; then
  echo "Python 3 is required to run install_account.sh." >&2
  exit 1
fi

exec "$PY" - "$@" <<'PYEOF'
import argparse
import datetime
import json
import os
import platform
import plistlib
import re
import shutil
import sys


def fail(msg):
    sys.stderr.write("\n" + msg + "\n")
    sys.exit(1)


def default_user_json():
    home = os.path.expanduser("~")
    if platform.system() == "Darwin":
        return os.path.join(home, "Library", "Application Support", "Brawl Online", "netplay", "User", "Online", "user.json")
    return os.path.join(os.environ.get("XDG_CONFIG_HOME", os.path.join(home, ".config")),
                        "Brawl Online", "netplay", "User", "Online", "user.json")


def detect_app_version():
    if platform.system() == "Darwin":
        for app in ("/Applications/Brawl Online.app/Contents/Info.plist",
                    os.path.expanduser("~/Applications/Brawl Online.app/Contents/Info.plist")):
            if os.path.isfile(app):
                try:
                    with open(app, "rb") as f:
                        info = plistlib.load(f)
                    v = str(info.get("CFBundleShortVersionString") or info.get("CFBundleVersion") or "")
                    m = re.match(r"^(\d+\.\d+\.\d+)", v)
                    if m:
                        return m.group(1)
                except Exception:
                    pass
    return ""


def find_sd_cards():
    roots = []
    if platform.system() == "Darwin":
        bases = ["/Volumes"]
    else:
        user = os.environ.get("USER", "")
        bases = ["/media", os.path.join("/media", user), "/run/media", os.path.join("/run/media", user), "/mnt"]
    seen = set()
    for base in bases:
        if not os.path.isdir(base):
            continue
        try:
            for name in sorted(os.listdir(base)):
                p = os.path.join(base, name)
                if p not in seen and os.path.isdir(os.path.join(p, "Project+")):
                    seen.add(p)
                    roots.append(p)
        except OSError:
            pass
    return roots


def main():
    ap = argparse.ArgumentParser(description="Peak+ account installer (macOS / Linux)")
    ap.add_argument("--sd", default="", help="Mount path of the Wii SD card (contains Project+)")
    ap.add_argument("--user-json", default=default_user_json(), help="Path to Brawl Online user.json")
    ap.add_argument("--server", default="", help="Override matchmaking server host")
    ap.add_argument("--port", type=int, default=0, help="Override matchmaking server port")
    ap.add_argument("--app-version", default="", help="Override Brawl Online launcher version (e.g. 0.2.69)")
    args = ap.parse_args()

    print("Peak+ account installer\n")

    if not os.path.isfile(args.user_json):
        fail(f"No Brawl Online account found at:\n  {args.user_json}\n\n"
             "Set up Brawl Online on this computer first (brawlonline.net): sign in and start a game once, "
             "or pass --user-json PATH.")
    with open(args.user_json, "r", encoding="utf-8") as f:
        user = json.load(f)
    for k in ("uid", "playKey", "connectCode", "displayName"):
        if not user.get(k):
            fail(f'{args.user_json} has no "{k}". Sign in to Brawl Online again, then re-run this script.')
    print(f"Account:  {user['connectCode']} ({user['displayName']})")

    app_ver = args.app_version or detect_app_version()
    m = re.match(r"^(\d+\.\d+\.\d+)", app_ver)
    app_ver = m.group(1) if m else ""
    if app_ver:
        print(f"Version:  {app_ver}")
    else:
        print("Note:     Brawl Online launcher version not auto-detected; pass --app-version X.Y.Z if needed.")

    if args.sd:
        root = args.sd.rstrip("/")
        if not os.path.isdir(os.path.join(root, "Project+")):
            fail(f"{root} has no Project+ folder. Is that the Wii's SD card?")
    else:
        cards = find_sd_cards()
        if not cards:
            fail("No SD card with a Project+ folder found. Insert the card or pass --sd /path/to/card.")
        if len(cards) == 1:
            root = cards[0]
        else:
            print("Several cards have a Project+ folder:")
            for i, c in enumerate(cards, 1):
                print(f"  {i}. {c}")
            pick = input("Which one (number): ").strip()
            if not pick.isdigit() or not (1 <= int(pick) <= len(cards)):
                fail("No card picked.")
            root = cards[int(pick) - 1]
    pp = os.path.join(root, "Project+")
    print(f"SD card:  {root}")

    ini_path = os.path.join(os.path.dirname(os.path.dirname(args.user_json)), "Config", "Dolphin.ini")
    ini_server, ini_port, disable_chat = "", 0, False
    if os.path.isfile(ini_path):
        section = ""
        with open(ini_path, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                sm = re.match(r"^\s*\[(.+)\]", line)
                if sm:
                    section = sm.group(1)
                    continue
                if section != "Online":
                    continue
                if m := re.match(r"^\s*MatchmakingHost\s*=\s*(\S+)", line):
                    ini_server = m.group(1)
                elif m := re.match(r"^\s*MatchmakingPort\s*=\s*(\d+)", line):
                    ini_port = int(m.group(1))
                elif m := re.match(r"^\s*DisableChat\s*=\s*(\S+)", line):
                    disable_chat = m.group(1) == "True"

    server = args.server or ini_server or "mm.brawlonline.net"
    port = args.port or (ini_port if not args.server else 0) or 43113
    print(f"Server:   {server} port {port}")

    cfg_path = os.path.join(pp, "ppw_net.json")
    ours = {
        "server": server,
        "port": port,
        "uid": user["uid"],
        "playKey": user["playKey"],
        "connectCode": user["connectCode"],
        "displayName": user["displayName"],
        "nwc24": True,
        "disableChat": disable_chat,
    }
    if app_ver:
        ours["appVersion"] = app_ver

    if os.path.isfile(cfg_path):
        try:
            with open(cfg_path, "r", encoding="utf-8") as f:
                old = json.load(f)
            if isinstance(old, dict):
                for k, v in old.items():
                    if k in ours:
                        continue
                    if k == "mode" and v == "record":
                        print('Dropped the old test setting "mode": "record"')
                        continue
                    ours[k] = v
        except Exception:
            pass
        bak = cfg_path + ".bak-" + datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
        shutil.copy2(cfg_path, bak)
        print(f"Kept the old file as {os.path.basename(bak)}")

    with open(cfg_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(ours, f, indent=2, ensure_ascii=False)
        f.write("\n")
    print(f"Wrote     {cfg_path}")

    key_path = os.path.join(pp, "chat-identity.key")
    if os.path.isfile(key_path):
        print(f"Kept      {key_path}")
    else:
        with open(key_path, "w", encoding="ascii", newline="\n") as f:
            f.write(os.urandom(32).hex() + "\n")
        print(f"Wrote     {key_path} (this card's chat identity)")

    online_dir = os.path.dirname(args.user_json)
    quick_from = os.path.join(online_dir, "quick-chat.json")
    quick_to = os.path.join(pp, "quick-chat.json")
    if os.path.isfile(quick_from):
        shutil.copy2(quick_from, quick_to)
        print(f"Copied    your quick chat messages to {quick_to}")
    else:
        defaults = [
            "ggs", "brb", "good luck", "one more", "sorry", "lol", "nerf jigglypuff", "my b",
            "gotta go", "let's play again later", "bad connection", "one sec", "well played", "thanks", "too good", "that was fun"
        ]
        with open(quick_to, "w", encoding="utf-8", newline="\n") as f:
            json.dump({"version": 1, "messages": defaults}, f, ensure_ascii=False)
            f.write("\n")
        print(f"Wrote     {quick_to} (the default quick chat messages)")

    hidden_from = os.path.join(online_dir, "chat-hidden.json")
    hidden_to = os.path.join(pp, "chat-hidden.json")
    if os.path.isfile(hidden_from):
        shutil.copy2(hidden_from, hidden_to)
        print(f"Copied    the players you ignore in chat to {hidden_to}")
    else:
        with open(hidden_to, "w", encoding="utf-8", newline="\n") as f:
            f.write('{"hidden": []}\n')
        print(f"Wrote     {hidden_to} (you ignore nobody)")

    problems = []
    for rel in ("pf/plugins/PPS1.rel", "pf/ppwnet/PPWNET_main.rel", "pf/ppwnet/PPWUPD.rel",
                "pf/ppwnet/PPOnlineMain.rel", "pf/ppwnet/PPWCHAT.rel"):
        if not os.path.isfile(os.path.join(pp, rel)):
            problems.append(f"Missing {os.path.join(pp, rel)} (copy all five Peak+ files from the release zip).")
    if os.path.isfile(os.path.join(pp, "pf/plugins/PPOnline.rel")):
        problems.append(f"Brawl Online's own {os.path.join(pp, 'pf/plugins/PPOnline.rel')} is on the card: remove it (Dolphin only).")

    print("")
    if problems:
        for p in problems:
            print("WARNING: " + p)
    else:
        print("Done. Peak+'s files are on the card and your account is installed.")
    print("Keep ppw_net.json and chat-identity.key private: they hold your play key and chat identity.")


if __name__ == "__main__":
    main()
PYEOF
