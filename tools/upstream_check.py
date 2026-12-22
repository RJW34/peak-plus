#!/usr/bin/env python3
"""What a new Brawl Online commit changes for PPS1.

    python tools/upstream_check.py OLD_SHA NEW_SHA [--report report.md]

Reads the clone in upstream/brawlonline.net. Exit 0: nothing PPS1 follows changed. 1: something
did (the report says what): a person should read those changes. 2: a new conflict, one of PPS1's
hook addresses newly taken by Brawl Online's Dolphin.

SPDX-License-Identifier: GPL-2.0-or-later
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
UP = ROOT / "upstream" / "brawlonline.net"
# The upstream files PPS1's addresses, method and checks come from (NOTICE, s1/source/s1.cpp).
FOLLOWED = [
    "game-code/lib/BrawlHeaders",          # the symbol map PPS1 links against (a submodule)
    "game-code/test.ld",
    "game-code/lib/Syriinge/include/sy_core.h",
    "game-code/PPOnlineLoader/source/loader.cpp",
    "game-code/PPOnline/source/stage_clock.cpp",   # the stage clock PPS1 copies
    "game-code/PPOnline/source/online_match.cpp",  # setupMatch: the camera's 16:9 setter
    "core/src/Rollback/GameplaySession.cpp",
    "core/src/Rollback/GameplayRollback.cpp",
    "core/include/BrawlOnline/Rollback/GameplayRollback.h",
    "core/include/BrawlOnline/Rollback/PeerData.h",
    "dolphin/Source/Core/Core/HLE/HLE.cpp",
    "dolphin/Source/Core/Core/HLE/HLE_Misc.cpp",
]
HLE = "dolphin/Source/Core/Core/HLE/HLE.cpp"
# Conflicts already known and documented (docs/S1_TEST.md): PPS1 can't run in Brawl Online's Dolphin.
KNOWN = {0x800171B4}


def git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(UP), *args], check=True, capture_output=True, text=True).stdout


def pps1_addresses() -> dict[int, str]:
    src = (ROOT / "s1" / "source" / "s1.cpp").read_text(encoding="utf-8")
    out = {int(v, 16): n for n, v in re.findall(r"const u32 (HOOK_\w+) = (0x[0-9A-Fa-f]{8});", src)}
    out[0x809435F0] = "stage constructor (sora_melee text+0x238BDC)"
    return out


def hle_patches(sha: str) -> dict[int, tuple[str, str]]:
    """address -> (hook name, HookType: Start runs beside the game's code, Replace skips it)."""
    text = git("show", f"{sha}:{HLE}")
    kinds = dict(re.findall(r'\{"(\w+)",[^}]*HookType::(\w+)', text))
    return {int(a, 16): (n, kinds.get(n, "?"))
            for a, n in re.findall(r'Patch\(system,\s*(0x[0-9a-fA-F]+),\s*"(\w+)"', text)}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("old")
    ap.add_argument("new")
    ap.add_argument("--report")
    a = ap.parse_args()
    lines = [f"Brawl Online `{a.old[:10]}` -> `{a.new[:10]}`", ""]
    changed = [p for p in FOLLOWED if git("diff", "--stat", a.old, a.new, "--", p).strip()]
    ours = pps1_addresses()
    patches, before = hle_patches(a.new), hle_patches(a.old)
    conflicts = {addr: (ours[addr], *patches[addr]) for addr in ours if addr in patches}
    # New: a hook at one of our addresses that the old commit didn't have, or that now replaces the code.
    new_conflicts = {k for k, v in conflicts.items()
                     if k not in KNOWN and (k not in before or (v[2] == "Replace" and before[k][1] != "Replace"))}
    if changed:
        lines.append("Files PPS1 follows that changed (read them before trusting the new build):")
        lines += [f"- `{p}`: https://github.com/sarahkittyy/brawlonline.net/compare/{a.old}...{a.new}" for p in changed]
    else:
        lines.append("None of the files PPS1 follows changed.")
    lines.append("")
    if conflicts:
        lines.append("Brawl Online's Dolphin hooks at PPS1's addresses (Start: runs beside the game's code, "
                     "PPS1 still runs; Replace: PPS1's hook there never runs in that Dolphin):")
    for addr, (mine, theirs, kind) in sorted(conflicts.items()):
        tag = "**NEW**" if addr in new_conflicts else "known" if addr in KNOWN else "unchanged"
        lines.append(f"- {tag} {addr:#010x}: PPS1's {mine} / their {theirs} ({kind})")
    report = "\n".join(lines) + "\n"
    print(report)
    if a.report:
        Path(a.report).write_text(report, encoding="utf-8")
    return 2 if new_conflicts else 1 if changed else 0


if __name__ == "__main__":
    sys.exit(main())
