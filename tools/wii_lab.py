# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
"""Tests on a real Wii from this PC, over the local network, without touching the Wii (tests only, never a release).

The Wii waits in the Homebrew Channel, which takes a program over the network (TCP 4299). This sends it the launcher's
test build (LAB=1 sh launcher/build.sh, lab.h), which asks this PC what to do: compare, write and read files in
Project+/ and apps/project+online/ on the card, then start the game. In the game PPWPLAY.rel (PPS3_SELFPLAY=1 sh
online/wii/build.sh, selfplay_wii.cpp) plays online by itself and goes back to the Homebrew Channel.

  wii_lab.py find                 the Wii's address, when it is in the Homebrew Channel
  wii_lab.py get <path> <file>    one file from the card
  wii_lab.py list <folder>
As a module: with Wii(...) as w: w.put(...), w.get(...), w.boot()."""
import hashlib, os, socket, struct, sys, zlib
from concurrent.futures import ThreadPoolExecutor

HBC, LAB = 4299, 4298
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOL = os.path.join(ROOT, '.build', 'launcher_lab', 'boot.dol')
REMEMBERED = os.path.join(ROOT, '.build', 'run', 'wii_address.txt')
ARGS = ['sd:/apps/project+online/boot.dol', 'codespath=sd:/project+']


def own_address():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.connect(('192.0.2.1', 9))  # sends nothing
    return s.getsockname()[0]


def waits(ip, seconds=1.0):
    """True when the Homebrew Channel at ip takes programs. (It drops a connection that sends nothing.)"""
    try:
        socket.create_connection((ip, HBC), seconds).close()
        return True
    except OSError:
        return False


def find():
    if os.path.exists(REMEMBERED):
        ip = open(REMEMBERED).read().strip()
        if waits(ip):
            return ip
    net = own_address().rsplit('.', 1)[0]
    with ThreadPoolExecutor(64) as p:
        ips = [f'{net}.{i}' for i in range(1, 255)]
        for ip, yes in zip(ips, p.map(waits, ips)):
            if yes:
                open(REMEMBERED, 'w').write(ip)
                return ip
    return None


def send(ip, dol, args):
    """A program to the Homebrew Channel (wiiload's protocol, version 0.5)."""
    raw = open(dol, 'rb').read()
    packed = zlib.compress(raw, 6)
    tail = b''.join(a.encode() + b'\0' for a in args)
    with socket.create_connection((ip, HBC), 10) as s:
        s.settimeout(60)
        s.sendall(b'HAXX' + struct.pack('>BBHII', 0, 5, len(tail), len(packed), len(raw)))
        s.sendall(packed + tail)


class Wii:
    """The launcher's test build at the other end. ip: the Wii in the Homebrew Channel (None: it comes by itself, a Dolphin)."""

    def __init__(self, ip=None, dol=DOL, wait=120):
        self.listen = socket.socket()
        if os.name != 'nt':  # (Windows would let a second one share the port)
            self.listen.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listen.bind(('0.0.0.0', LAB))
        self.listen.listen(1)
        self.listen.settimeout(wait)
        try:
            if ip:
                send(ip, dol, ARGS + [f'lab={own_address()}:{LAB}'])
            self.s, self.peer = self.listen.accept()
        except BaseException:
            self.listen.close()
            raise
        self.s.settimeout(120)
        self.f = self.s.makefile('rb')
        hello = self.f.readline()
        if hello != b'PEAKLAB 1\n':
            raise IOError(f'not the launcher: {hello!r}')

    def __enter__(self): return self
    def __exit__(self, *e): self.close()

    def close(self):
        for x in (self.f, self.s, self.listen):
            x.close()

    def ask(self, line, data=b'', may_fail=False):
        self.s.sendall(line.encode() + b'\n' + data)
        a = self.f.readline().decode().rstrip('\n')
        if a.startswith('OK'):
            return a[3:]
        if may_fail and a.startswith('NO such f'):  # (file or folder; a refusal is an error)
            return None
        raise IOError(f'{line[:80]}: {a or "the connection ended"}')

    def put(self, path, data): self.ask(f'PUT {len(data)} {hashlib.sha256(data).hexdigest()} {path}', data)
    def delete(self, path): self.ask('DEL ' + path)
    def move(self, a, b): self.ask(f'MOVE {a}|{b}')
    def boot(self): self.ask('BOOT')
    def home(self): self.ask('HOME')

    def hash(self, path):
        a = self.ask('HASH ' + path, may_fail=True)
        return a and a.split()[1]

    def get(self, path):
        """The file, compared with the Wii's own hash: now and then a word arrives as 00000000 instead of FFFFFFFF
        (seen with the USB LAN adapter), which TCP's checksum cannot see."""
        for _ in range(5):
            a = self.ask('GET ' + path, may_fail=True)
            if a is None:
                return None
            data = self.f.read(int(a))
            if len(data) != int(a):
                raise IOError(f'{path}: cut short')
            if hashlib.sha256(data).hexdigest() == self.hash(path):
                return data
        raise IOError(f'{path}: arrives different every time')

    def list(self, folder):
        """[(name, size)], size None for a folder."""
        if self.ask('LIST ' + folder, may_fail=True) is None:
            return []
        out = []
        while (l := self.f.readline().decode('utf-8', 'replace').rstrip('\n')) != '.':
            if not l:
                raise IOError(folder + ': cut short')
            kind, rest = l.split(' ', 1)
            out.append((rest, None) if kind == 'D' else (rest.split(' ', 1)[1], int(rest.split(' ', 1)[0])))
        return out


if __name__ == '__main__':
    what = sys.argv[1] if len(sys.argv) > 1 else ''
    if what not in ('find', 'get', 'list'):
        sys.exit(__doc__)
    ip = find()
    if what == 'find' or not ip:
        sys.exit(print(ip) if ip else 'no Wii in the Homebrew Channel on this network')
    with Wii(ip) as w:
        if what == 'get':
            data = w.get(sys.argv[2])
            if data is not None:
                open(sys.argv[3], 'wb').write(data)
            print('no such file' if data is None else f'{len(data)} bytes')
        else:
            print(*w.list(sys.argv[2]), sep='\n')
        w.home()
