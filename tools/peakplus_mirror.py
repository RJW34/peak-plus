#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
"""Peak+ mirror: shows a Wii's live game on this PC, in Brawl Online's replay Dolphin.

The Wii streams each online game it plays to this PC over the local network. This program writes
the game into a Brawl Online replay file (.brep) as it comes in, and Brawl Online's replay Dolphin
follows that file in its "mirror" mode, a few seconds behind, as it plays a spectated game. Capture
that window in OBS to stream the game.

Needs Brawl Online installed on this PC with a Brawl disc image set (its replays must play), and
Python 3.8 or later. Nothing is sent anywhere: the Wii connects to this PC, and that is all.

    python peakplus_mirror.py                     wait for Wiis (port 51450) and show their games
    python peakplus_mirror.py --port 51450 --out <folder>
    python peakplus_mirror.py --replay <file>     play a saved .brep as if it were live (a test)

On the Wii, ppw_net.json's "mirror" names this PC: "mirror": "192.168.0.20" (this PC's address on
the local network; ":port" after it for another port). Each Wii gets its own replay Dolphin window,
kept open between games, so one capture per Wii in OBS covers a whole set.
"""
import argparse
import json
import os
import socket
import struct
import subprocess
import sys
import threading
import time
import uuid
import zlib

MAGIC = b"\x89BRP\r\n\x1a\n"
HEADER_SIZE = 32
CHUNK_HEADER = 20
FLAG_DEFLATE, FLAG_CRITICAL = 1, 2
PORTS, PAD_SIZE = 4, 0x40
FRAMES_PER_CHUNK = 60
DEFAULT_PORT = 51450


def fourcc(s):
    return struct.unpack("<I", s.encode())[0]


# ---- .brep files (Brawl Online core/include/BrawlOnline/Rollback/ReplayFile.h)

def no_controller():
    pad = bytearray(PAD_SIZE)
    pad[0x38] = 0xFF
    return bytes(pad)


def encode_frames(first, ports, pads, checksums, parts):
    """FRMS: pads[f][port] is 0x40 bytes; parts are (frame, rng0, rng1, rng2, fighters_crc)."""
    out = bytearray(struct.pack("<IHBB", first, len(pads), ports & 0xF, 0))
    for port in range(PORTS):
        if not (ports >> port) & 1:
            continue
        prev = None
        for f in pads:
            b = f[port]
            out += b if prev is None else bytes(x ^ y for x, y in zip(b, prev))
            prev = b
    for c in checksums:
        out += struct.pack("<I", c)
    out += struct.pack("<H", len(parts))
    for p in parts:
        out += struct.pack("<5I", *p)
    return bytes(out)


def decode_frames(raw):
    first, count, ports, _ = struct.unpack_from("<IHBB", raw, 0)
    o = 8
    pads = [[no_controller()] * PORTS for _ in range(count)]
    for port in range(PORTS):
        if not (ports >> port) & 1:
            continue
        prev = None
        for f in range(count):
            b = raw[o:o + PAD_SIZE]
            o += PAD_SIZE
            if prev is not None:
                b = bytes(x ^ y for x, y in zip(b, prev))
            pads[f][port] = bytes(b)
            prev = pads[f][port]
    checksums = list(struct.unpack_from("<%dI" % count, raw, o))
    o += 4 * count
    (n,) = struct.unpack_from("<H", raw, o)
    o += 2
    parts = [struct.unpack_from("<5I", raw, o + 20 * i) for i in range(n)]
    return first, ports, pads, checksums, parts


def read_brep(path):
    """[(type, flags, raw)] and the game uid."""
    d = open(path, "rb").read()
    if d[:8] != MAGIC:
        raise ValueError("not a Brawl Online replay")
    (hs,) = struct.unpack_from("<I", d, 12)
    uid, o, chunks = d[16:32], hs, []
    while o + CHUNK_HEADER <= len(d) and d[o:o + 4] != b"BRPT":
        t, fl, sl, rl, crc = struct.unpack_from("<IIIII", d, o)
        s = d[o + CHUNK_HEADER:o + CHUNK_HEADER + sl]
        if len(s) < sl or zlib.crc32(s) != crc:
            break
        chunks.append((t, fl, zlib.decompress(s) if fl & FLAG_DEFLATE else s))
        o += CHUNK_HEADER + sl
    return uid, chunks


class BrepWriter:
    """Writes a .brep a chunk at a time, flushed, so a reader can follow it while it grows."""

    def __init__(self, path, uid):
        self.f = open(path, "wb")
        self.offset = 0
        self._write(MAGIC + struct.pack("<HHI", 1, 0, HEADER_SIZE) + bytes(uid))

    def _write(self, b):
        self.f.write(b)
        self.f.flush()
        os.fsync(self.f.fileno())
        self.offset += len(b)

    def chunk(self, type_, flags, raw):
        stored = zlib.compress(raw, 6) if flags & FLAG_DEFLATE else raw
        self._write(struct.pack("<IIIII", fourcc(type_), flags, len(stored), len(raw), zlib.crc32(stored)) + stored)

    def json_chunk(self, type_, obj, critical=False):
        raw = json.dumps(obj, separators=(",", ":")).encode()
        self.chunk(type_, FLAG_DEFLATE | (FLAG_CRITICAL if critical else 0), raw)

    def finish(self, endg, last_frame):
        endg_at = self.offset
        self.json_chunk("ENDG", endg)
        t = struct.pack("<III", fourcc("BRPT"), endg_at, last_frame)
        self._write(t + struct.pack("<I", zlib.crc32(t)))
        self.f.close()


# ---- Brawl Online's replay Dolphin (launcher crates/dolphin_base/src/netplay_args.rs)

class Playback:
    """Brawl Online's playback Dolphin, started as the launcher starts it, told what to play
    through a comm file (`-i`) and answering in <comm>.status.json."""

    def __init__(self, work, extra_args=()):
        self.extra_args = list(extra_args)
        appdata = os.environ.get("APPDATA", "")
        self.netplay = os.path.join(appdata, "Brawl Online", "netplay")
        self.user = os.path.join(appdata, "Brawl Online", "playback", "User")
        self.exe = os.path.join(self.netplay, "Dolphin.exe")
        self.card = os.path.join(self.netplay, "User", "Wii", "sd.raw")
        self.dol = os.path.join(self.netplay, "User", "Launcher", "Project+ Netplay Launcher.dol")
        for p in (self.exe, self.user, self.card, self.dol):
            if not os.path.exists(p):
                raise SystemExit("Brawl Online is not installed here as expected (%s is missing). "
                                 "Install it and play a replay once from its launcher." % p)
        self.comm = os.path.join(work, "playback-comm-%s.json" % uuid.uuid4().hex[:12])
        self.command_id = uuid.uuid4().hex[:11]
        self.queue = []
        self.proc = None

    def game_build(self):
        """The Project+ build Brawl Online's Dolphin last booted ("Project+:<hash>"), from its logs:
        mirror mode refuses a game whose INFO names another build."""
        best = None
        for user in (self.user, os.path.join(self.netplay, "User")):
            log = os.path.join(user, "Logs", "dolphin.log")
            try:
                with open(log, encoding="utf-8", errors="replace") as f:
                    for line in f:
                        i = line.find("GameBuild: the game is ")
                        if i >= 0:
                            key = line[i + 23:].split(" ", 1)[0]
                            if ":" in key:
                                best = key
            except OSError:
                pass
        return best

    def _write_comm(self):
        req = {"mode": "mirror", "commandId": self.command_id, "autoPlay": True,
               "queue": [{"path": p} for p in self.queue]}
        tmp = self.comm + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(req, f)
        os.replace(tmp, self.comm)

    def play(self, path):
        self.queue.append(path)
        self._write_comm()
        if self.proc is None or self.proc.poll() is not None:
            args = [self.exe, "-u", self.user,
                    "-C", "Logger.Options.WriteToFile=True", "-C", "Logger.Options.Verbosity=4",
                    "-C", "Logger.Logs.Brawlback=True", "-C", "Logger.Logs.NETPLAY=True",
                    "-C", "SYSCONF.IPL.AR=True",
                    "-C", "Dolphin.General.WiiSDCardPath=" + self.card,
                    "-C", "Dolphin.Core.WiiSDCard=True", "-C", "Dolphin.Core.WiiSDCardEnableFolderSync=False",
                    "-e", self.dol,
                    "-C", "Dolphin.Core.WiiSDCardAllowWrites=False", "-C", "Dolphin.Online.SaveReplays=False",
                    "-i", self.comm] + self.extra_args
            self.proc = subprocess.Popen(args, cwd=self.netplay)

    def status(self):
        try:
            with open(self.comm + ".status.json", encoding="utf-8") as f:
                return json.load(f)
        except (OSError, ValueError):
            return None


# ---- a Wii's stream (online/mirror.h)

CHARACTERS = {
    0x00: "Mario", 0x01: "Donkey Kong", 0x02: "Link", 0x03: "Samus", 0x04: "Zero Suit Samus", 0x05: "Yoshi",
    0x06: "Kirby", 0x07: "Fox", 0x08: "Pikachu", 0x09: "Luigi", 0x0A: "Captain Falcon", 0x0B: "Ness",
    0x0C: "Bowser", 0x0D: "Peach", 0x0E: "Zelda", 0x0F: "Sheik", 0x11: "Ice Climbers", 0x13: "Marth",
    0x14: "Mr. Game & Watch", 0x15: "Falco", 0x16: "Ganondorf", 0x17: "Wario", 0x18: "Meta Knight", 0x19: "Pit",
    0x1A: "Olimar", 0x1B: "Lucas", 0x1C: "Diddy Kong", 0x21: "Pokemon Trainer", 0x1E: "Charizard",
    0x20: "Squirtle", 0x22: "Ivysaur", 0x23: "King Dedede", 0x24: "Lucario", 0x25: "Ike", 0x26: "R.O.B.",
    0x27: "Jigglypuff", 0x28: "Toon Link", 0x29: "Wolf", 0x2A: "Snake", 0x2B: "Sonic", 0x32: "Roy",
    0x33: "Mewtwo", 0x35: "Knuckles",
}


def end_method(reason):
    """Gprb ReplayEndMethod."""
    if reason == "game set":
        return "game"
    if reason in ("quit", "desync"):
        return reason
    if reason in ("stopped", "left the match scene"):
        return "stopped"
    return "disconnect" if "peer" in reason else "error"


def iso_now():
    t = time.time()
    off = int(round((time.mktime(time.localtime(t)) - time.mktime(time.gmtime(t))) / 60))
    return time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(t)) + ".%03dZ" % (int(t * 1000) % 1000), off


class Game:
    """One game as it comes in: a .brep written a chunk at a time (a FRMS every 60 frames, once
    each frame's checksum is in: the Wii sends a frame's checksum one frame after its pads)."""

    def __init__(self, path, setp_text, wii, build):
        self.setp = json.loads(setp_text)
        self.ports = self.setp["ports"] & 0xF
        self.path = path
        self.w = BrepWriter(path, os.urandom(16))
        self.w.json_chunk("INFO", self.info(wii, build))
        self.w.chunk("SETP", FLAG_DEFLATE | FLAG_CRITICAL, setp_text)
        self.pads, self.sums, self.parts = {}, {}, {}
        self.next = None  # the first frame not yet written
        self.newest = self.last_sum = -1

    def info(self, wii, build):
        st = self.setp.get("match_setup") or {}
        session = bytes.fromhex(self.setp.get("session", ""))
        teams = bool(st.get("teams"))
        who = {}  # port (0-3) -> (kind, costume, team)
        for i, p in enumerate(st.get("players", [])):
            port = p[4] if len(p) > 4 else i
            who[port] = (p[0], p[1], p[3] if len(p) > 3 else None)
        names = {p.get("port"): p for p in wii.get("players", [])}
        players = []
        for port in range(PORTS):
            if not (self.ports >> port) & 1:
                continue
            kind, costume, team = who.get(port, (0xFF, 0, None))
            m = names.get(port + 1, {})
            players.append({"port": port + 1, "uid": m.get("uid", ""), "displayName": m.get("displayName", ""),
                            "connectCode": m.get("connectCode", ""), "characterId": kind,
                            "character": CHARACTERS.get(kind, "a character"), "costume": costume,
                            "teamId": team if teams else None})
        start, offset = iso_now()
        info = {"v": 1, "startTime": start, "utcOffsetMin": offset, "mode": wii.get("mode", "unranked"),
                "matchId": wii.get("matchId", ""),
                "gameIndex": session[6] if len(session) > 6 and session[6] else wii.get("sessionGame", 1),
                "sessionGame": wii.get("sessionGame", 1), "isTeams": teams, "stageId": st.get("stage", 0),
                "asl": st.get("asl", 0), "players": players, "recorder": wii.get("recorder", {}),
                "build": {"dolphin": "Peak+ mirror", "sim": self.setp.get("sim", 4), "game": "RSBE01", "revision": 1},
                "session": {"regionSet": "", "delay": wii.get("delay", 0),
                            "startFrame": self.setp.get("start_frame", 120)}}
        if build:
            info["build"]["gameBuild"] = build
        if isinstance(wii.get("rules"), dict):
            info["rules"] = wii["rules"]
        return info

    def add_pads(self, frame, data):
        pads, at = [], 0
        for port in range(PORTS):
            if (self.ports >> port) & 1:
                pads.append(bytes(data[at:at + PAD_SIZE]))
                at += PAD_SIZE
            else:
                pads.append(no_controller())
        self.pads[frame] = pads
        self.newest = max(self.newest, frame)
        if self.next is None:
            self.next = frame
        self.flush(False)

    def add_sum(self, frame, crc, parts):
        self.sums[frame] = crc
        self.last_sum = max(self.last_sum, frame)
        if parts:
            self.parts[frame] = (frame,) + parts
        self.flush(False)

    def flush(self, final):
        while self.next is not None:
            last = min(self.next + FRAMES_PER_CHUNK, self.newest + 1) if final else self.next + FRAMES_PER_CHUNK
            frames = range(self.next, last)
            if not frames or not all(f in self.pads for f in frames):
                return
            if not final and not all(f in self.sums for f in frames):
                return
            self.w.chunk("FRMS", FLAG_DEFLATE | FLAG_CRITICAL, encode_frames(
                self.next, self.ports, [self.pads.pop(f) for f in frames], [self.sums.pop(f, 0) for f in frames],
                [self.parts.pop(f) for f in frames if f in self.parts]))
            self.next = last

    def end(self, e):
        self.flush(True)
        last = self.newest
        winner = e.get("winner", 0xFF)
        quitter = e.get("quitter", 0xFF)
        endg = {"endMethod": end_method(e.get("reason", "")), "gameSetFrame": e.get("gameSetFrame", -1),
                "firstFrame": 0, "lastFrame": last, "finalFrame": self.last_sum, "complete": bool(e.get("complete", True)),
                "winnerPort": winner + 1 if winner < PORTS else ("draw" if winner == 0xFE else None),
                "players": [], "rollbacks": 0, "maxRollback": 0, "desyncs": 1 if e.get("reason") == "desync" else 0}
        if quitter < PORTS:
            endg["quitterPort"] = quitter + 1
        for port in range(PORTS):
            if (self.ports >> port) & 1:
                dmg = struct.unpack(">f", struct.pack(">I", e.get("damage", [0] * 4)[port]))[0]
                endg["players"].append({"port": port + 1, "stocks": e.get("stocks", [0] * 4)[port],
                                        "damage": round(dmg, 2), "isWinner": winner == port})
        self.w.finish(endg, max(last, 0))


def recv_exact(sock, n):
    b = bytearray()
    while len(b) < n:
        part = sock.recv(n - len(b))
        if not part:
            raise ConnectionError("closed")
        b += part
    return bytes(b)


def serve_wii(sock, addr, out_dir, playback, play=True):
    """One Wii's connection: each game it sends becomes a file the playback follows. Returns the
    games' files."""
    name = addr[0]
    files = []
    game, wii = None, {}
    sock.settimeout(120)
    try:
        if recv_exact(sock, 4) != b"PPM1":
            print("%s: not a Peak+ Wii" % name)
            return files
        print("%s: connected" % name)
        while True:
            h = recv_exact(sock, 4)
            n = int.from_bytes(h[1:4], "big")
            body = recv_exact(sock, n)
            t = chr(h[0])
            if t == "S":
                setp_text = body
            elif t == "I":
                wii = json.loads(body)
                build = playback.game_build() if playback else None
                stamp = time.strftime("%Y-%m-%d %H%M%S")
                path = os.path.join(out_dir, "%s %s G%s.brep" % (stamp, wii.get("mode", "online").capitalize(),
                                                                 wii.get("sessionGame", 1)))
                game = Game(path, setp_text, wii, build)
                files.append(path)
                print("%s: game %s started -> %s" % (name, wii.get("sessionGame", "?"), os.path.basename(path)))
                if play and playback:
                    playback.play(path)
            elif t == "P" and game:
                game.add_pads(int.from_bytes(body[:4], "big"), body[4:])
            elif t == "C" and game:
                v = struct.unpack(">%dI" % (n // 4), body)
                game.add_sum(v[0], v[1], tuple(v[2:6]) if len(v) >= 6 else None)
            elif t == "E" and game:
                e = json.loads(body)
                game.end(e)
                print("%s: game ended (%s, %d frames)" % (name, e.get("reason"), game.newest + 1))
                game = None
    except (ConnectionError, OSError, ValueError) as ex:
        print("%s: connection ended (%s)" % (name, ex))
    finally:
        if game:
            game.end({"reason": "peer connection lost", "complete": False})
        sock.close()
    return files


def listen(port, out_dir, extra_args):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("", port))
    srv.listen(4)
    print("Peak+ mirror: waiting for Wiis on port %d (games are saved in %s)" % (port, out_dir))
    playbacks = {}  # a Wii's address -> its replay Dolphin, kept between games and connections
    while True:
        sock, addr = srv.accept()
        pb = playbacks.get(addr[0])
        if pb is None:
            pb = playbacks[addr[0]] = Playback(out_dir, extra_args)
        threading.Thread(target=serve_wii, args=(sock, addr, out_dir, pb), daemon=True).start()


# ---- the test: a saved replay written out again as it would arrive live

def replay_as_live(src, out_dir, speed, extra_args):
    uid, chunks = read_brep(src)
    pb = Playback(out_dir, extra_args)
    build = pb.game_build()
    dst = os.path.join(out_dir, "mirror-test.brep")
    w = BrepWriter(dst, uid)
    frames = []  # (pads, checksum), and the parts, re-chunked as the Wii's stream will be
    parts = []
    endg = None
    for t, fl, raw in chunks:
        name = struct.pack("<I", t).decode("latin-1")
        if name == "INFO":
            info = json.loads(raw)
            if build:
                info.setdefault("build", {})["gameBuild"] = build
            w.json_chunk("INFO", info)
        elif name == "SETP":
            w.chunk("SETP", FLAG_DEFLATE | FLAG_CRITICAL, raw)
        elif name == "FRMS":
            first, ports, pads, sums, prt = decode_frames(raw)
            frames += list(zip(pads, sums))
            parts += prt
        elif name == "ENDG":
            endg = json.loads(raw)
    pb.play(dst)
    print("playing %s as live (%d frames, build %s)" % (os.path.basename(src), len(frames), build))
    start = time.time()
    for at in range(0, len(frames), FRAMES_PER_CHUNK):
        block = frames[at:at + FRAMES_PER_CHUNK]
        while time.time() - start < (at + len(block)) / 60.0 / speed:
            time.sleep(0.05)
        chunk_parts = [p for p in parts if at <= p[0] < at + len(block)]
        w.chunk("FRMS", FLAG_DEFLATE | FLAG_CRITICAL,
                encode_frames(at, ports, [p for p, _ in block], [c for _, c in block], chunk_parts))
        st = pb.status()
        if st and at % 600 == 0:
            print("  sent %d frames; playback: %s" % (at + len(block), json.dumps(st)[:300]))
    if endg is not None:
        w.finish(endg, len(frames) - 1)
    print("all sent; status:", json.dumps(pb.status())[:600])
    return pb


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--out", default=os.path.join(os.path.expanduser("~"), "Documents", "Peak+ mirror"))
    ap.add_argument("--replay", help="play a saved .brep as if it were live (a test)")
    ap.add_argument("--speed", type=float, default=1.0, help=argparse.SUPPRESS)
    ap.add_argument("--dolphin-arg", action="append", default=[], help=argparse.SUPPRESS)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    if a.replay:
        pb = replay_as_live(a.replay, a.out, a.speed, a.dolphin_arg)
        for _ in range(60):
            time.sleep(2)
            print("status:", json.dumps(pb.status())[:400])
        return
    listen(a.port, a.out, a.dolphin_arg)


if __name__ == "__main__":
    main()
