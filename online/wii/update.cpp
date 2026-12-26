// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// update.cpp: the Wii's auto-updater, its own module PPWUPD.rel.
// It runs at boot, before the player reaches the game's menus: PPS1 links it inside
// its plugin load, before it links PPOnline and long before the main module (s1/source/s1.cpp
// ppo::runUpdater), calls step() in a loop until the check is over, and unlinks it and frees its
// block. A release it installs is then the one PPS1 chooses and links in that same boot: no restart.
//
// It starts the network itself, as the main module does for online play (ppw_net_wii.c: IOS's
// /dev/net/ip/top, the WiiConnect24 start when ppw_net.json says "nwc24", the SO start, then an
// address from DHCP), fetches <updateUrl>/<channel>/manifest.json and its manifest.sig over plain HTTP
// (update_tcp.c), checks the Ed25519 signature against the key compiled in (online/update_key.h), and
// when the manifest names a newer release for this channel streams its four files (PPS1's three and
// the chat module) into the slot that is not running (/Project+/pf/ppwnet/slot1 or slot2), hashing
// them on the way, reads them back from the card and hashes them again, and writes the slot's
// installed.txt last (online/update_slots.c, and its chat line, online/update.c). A slot that an
// updater from before the chat module installed has the three files only: when this boot runs it and
// the manifest is its release, the chat module is added to it the same way (decide).
// The network stays up in IOS afterwards; the main module's own start finds it so.
//
// Then the Peak+ launcher (launcherNext): when the signed manifest pins a card.json, its "launcher"
// files (apps/project+online/) are compared with the card's, and each that differs is streamed to
// <path>.new, checked and read back like a release file, and copied over the old one, which is read back
// again. The first time, the boot.dol it replaces (Project+'s launcher, as the setup guide copied it)
// is kept as pplus_launcher.dol, which the launcher's Play starts, and a boot.elf beside it is moved to
// pplus_launcher.elf (the Homebrew Channel starts boot.elf first). A copy cut short leaves <path>.new:
// the next boot copies it again without the network (Project+'s own Homebrew Channel entry still
// starts the game in between). Nothing in this part changes what the check reports to PPS1.
//
// Every wait is bounded: no updateUrl, "update": false or no account means no network start at all;
// the network must have an address within NET_MS of the first step, a server must accept the
// connection within CONNECT_MS and never go SILENT_MS without sending, and PPS1 cuts the whole check
// at 90 s. Then the boot goes on with what is installed, and the reason is in the log.
//
// Memory: everything it uses is its own .bss (the 8 KB card chunk, the manifest, the HTTP head, its
// log, the IOS buffers), part of the module's one block, so nothing is allocated and nothing stays
// behind when PPS1 frees the block. It installs no hooks and registers nothing with the game. What it
// does goes to /Project+/ppw_update.txt, written after every step that logged something, so a crash on
// a real Wii names the step it died in (and OSReport "[PPWUPD]").

typedef unsigned int u32;
typedef unsigned char u8;

extern "C" {
#include <string.h>
#include "../json.h"
#include "../update.h"
#include "../update_slots.h"
#include "../card.h"
#include "../crypto/sha256.h"
#include "../update_key.h"
#include "update_tcp.h"
void* FAFopen(const char* path, const char* mode);
int FAFread(void* buf, u32 size, u32 count, void* handle);
int FAFwrite(const void* buf, u32 size, u32 count, void* handle);
int FAFclose(void* handle);
int FARemove(const char* path);
int sprintf(char* out, const char* fmt, ...);
void OSReport(const char* fmt, ...);
uint32_t OSGetTick(void);
int IOS_Open(const char* path, uint32_t mode);
int IOS_Close(int fd);
int IOS_Ioctl(int fd, uint32_t cmd, void* in, uint32_t inLen, void* out, uint32_t outLen);
void DCFlushRange(void* p, uint32_t len);
extern char MOD_PATCH_DIR[0x18];  // "/Project+/"
}
#include "ppw_api.h"

namespace {

typedef void* (*GetHeapFn)(int heap);
typedef u32 (*MaxFreeFn)(void* pool);
typedef int (*CreateDirFn)(const char* path);
const GetHeapFn HEAP_GET = (GetHeapFn)0x800249CC;        // gfHeapManager::getHeap(HeapType)
const MaxFreeFn MAX_FREE = (MaxFreeFn)0x8002606C;        // gfMemoryPool::getMaxFreeBlockSize
const CreateDirFn CREATE_DIR = (CreateDirFn)0x8001BE00;  // gfFileIO::gfFACreateDir(const char*)
const int HEAP_NETWORK = 6;
const u32 TICKS_PER_MS = 60750;

// The limits. On the real Wii the network's start took 4.4 to
// 10.5 s in four boots (ppw_net_log.txt: the WiiConnect24 start 4.1 s, the SO start 15 ms, then 0.2 to
// 6.3 s for an address), so 15 s from the first step; a server that does not accept within 5 s or
// sends nothing for 8 s is taken as down.
const u32 NET_MS = 15 * 1000;
const u32 CONNECT_MS = 5 * 1000, SILENT_MS = 8 * 1000;
const u32 ADDR_POLL_MS = 16;  // how often to ask IOS for the address (the main module: once a frame)
const u32 CHUNK = 8192;

enum Step { S_START, S_NET_OPEN, S_NET_NWC24, S_NET_SO, S_NET_ADDR, S_MANIFEST, S_SIG, S_FILE, S_READBACK, S_FINISH,
            S_CARD, S_DONE };

u32 hostVersion;  // PPS1's PPW_API_VERSION: the newest "pps1" a release may need
struct Config {
    bool on;            // ppw_net.json "update" (default true)
    char url[128];      // "updateUrl": the folder holding <channel>/manifest.json (none: no check)
    char channel[16];   // "channel" (default "stable")
    bool account;       // "server", "uid" and "playKey" all there: a player who plays online
    bool nwc24;         // "nwc24": the WiiConnect24 start before the SO start (a real Wii needs it)
} cfg;
UpdBoot boot;
UpdInstalled slots[2];
int valid[2];
int chat[2];    // the slot's installed.txt has its chat module's line
u32 installed;  // the highest serial on the card
bool adding;    // adding the chat module to the slot this boot runs (decide), not a whole release
Step st = S_START;
u32 netSince, lastPoll;
int kind = PPW_UPD_NONE;  // what the check came to (PpwUpd::result)
char kindVersion[24];

// The check's buffers: the module's .bss, gone with it.
u8 chunk[CHUNK] __attribute__((aligned(32)));  // a file's next bytes for the card (and the card check's reads)
char manifest[UPD_MANIFEST_MAX];                // manifest.json, exactly as signed
u8 sig[72];                                     // 64, and room to see a longer file
char head[1024];                                // the HTTP response head
char text[512];                                 // the request, installed.txt
u32 manifestLen, sigLen;
UpdManifest man;
int target, fileIdx;
void* fh;
PpwSha256 sha;
u32 chunkLen, fileBytes;
u32 wantSize;            // the file streaming in: its size and hash (the manifest's, or card.json's)
u8 wantSha[32];
char filePath[CARD_PATH_MAX + 16];  // and where it goes

// The launcher's part: card.json, and the entry being looked at.
bool lphase;
CardRef cardRef;
char cardText[CARD_JSON_MAX];
u32 cardIdx;
CardFile cf;

// The clock: ms since the first call, from OSGetTick (60.75 MHz, wraps every 70 s: summed in steps).
u32 lastTick, msNow, tickRem;
bool clockOn;
u32 nowMs()
{
    const u32 t = OSGetTick();
    if (!clockOn) {
        lastTick = t;
        clockOn = true;
    }
    tickRem += t - lastTick;
    lastTick = t;
    msNow += tickRem / TICKS_PER_MS;
    tickRem %= TICKS_PER_MS;
    return msNow;
}

// One HTTP GET: the body to memory (mem, cap) or, with toFile, through chunk[] to the card.
struct Get {
    UpdUrl url;
    int phase;  // 0 connect, 1 connecting, 2 request, 3 head, 4 body
    u32 since, lastData, sent, reqLen, headUsed, body;
    int status;
    int32_t length;
    u8* mem;
    u32 cap;
    bool toFile;
} get;

// ---- the log: /Project+/ppw_update.txt, 2 KB, started over when full

char logText[3072];
u32 logLen;
bool logDirty;

void say(const char* line)
{
    OSReport("[PPWUPD] %s\n", line);
    u32 n = strlen(line);
    if (n > 240)
        n = 240;
    if (logLen + n + 16 > sizeof(logText))
        logLen = sprintf(logText, "(log full: started over)\n");
    logLen += sprintf(logText + logLen, "%5u ms  ", nowMs());
    memcpy(logText + logLen, line, n);
    logLen += n;
    logText[logLen++] = '\n';
    logText[logLen] = 0;
    logDirty = true;
}

void writeLog()
{
    char path[64];
    sprintf(path, "%sppw_update.txt", MOD_PATCH_DIR);
    void* f = FAFopen(path, "w");
    if (!f)
        return;
    FAFwrite(logText, 1, logLen, f);
    FAFclose(f);
    logDirty = false;
}

// ---- the card

void slotPath(char* out, int slot, const char* name)
{
    if (slot)
        sprintf(out, "%spf/ppwnet/slot%d/%s", MOD_PATCH_DIR, slot, name);
    else
        sprintf(out, "%spf/ppwnet/%s", MOD_PATCH_DIR, name);
}

// A whole small file into out (NUL-terminated): its length, or -1.
int readSmall(const char* path, char* out, u32 cap)
{
    void* f = FAFopen(path, "r");
    if (!f)
        return -1;
    int n = FAFread(out, 1, cap - 1, f);
    FAFclose(f);
    if (n < 0)
        return -1;
    out[n] = 0;
    return n;
}

bool writeWhole(const char* path, const void* data, u32 len)
{
    void* f = FAFopen(path, "w");
    if (!f)
        return false;
    const int w = FAFwrite(data, 1, len, f);
    const int c = FAFclose(f);
    return (u32)w == len && c == 0;
}

void readSlots()
{
    char path[96];
    installed = 0;
    for (int s = 0; s < 2; s++) {
        slotPath(path, s + 1, "installed.txt");
        const int n = readSmall(path, text, sizeof(text));
        valid[s] = n > 0 && upd_installed_parse(text, (uint32_t)n, &slots[s]) == 0;
        uint32_t size;
        u8 digest[32];
        chat[s] = valid[s] && upd_installed_chat(text, (uint32_t)n, &size, digest) == 0;
        if (valid[s] && slots[s].serial > installed)
            installed = slots[s].serial;
    }
}

// The update mirror (GitHub Pages on this subdomain, plain HTTP).
const char* const UPDATE_DEFAULT_URL = "http://peakplus.walterfam.xyz";

// /Project+/ppw_net.json's "update" (on unless false), "updateUrl" (default UPDATE_DEFAULT_URL; an
// empty or unreadable one means no check), "channel" (default "stable"), whether it holds an
// account (the main module's rule: "server", "uid" and "playKey") and "nwc24", read through chunk[]
// (the check has not started).
void readConfig()
{
    char path[64], value[96];
    JsonSpan v;
    cfg.on = true;
    sprintf(cfg.url, "%s", UPDATE_DEFAULT_URL);
    sprintf(cfg.channel, "stable");
    cfg.account = cfg.nwc24 = false;
    sprintf(path, "%sppw_net.json", MOD_PATCH_DIR);
    const int n = readSmall(path, (char*)chunk, sizeof(chunk));
    if (n <= 0)
        return;
    JsonSpan obj = {(const char*)chunk, (uint32_t)n};
    int on = 1, nwc24 = 0;
    if (json_get(obj, "update", &v) == 0)
        json_bool(v, &on);
    cfg.on = on != 0;
    if (json_get(obj, "updateUrl", &v) == 0 && json_string(v, cfg.url, sizeof(cfg.url)) != 0)
        cfg.url[0] = 0;
    char channel[16];
    if (json_get(obj, "channel", &v) == 0 && json_string(v, channel, sizeof(channel)) == 0 && channel[0])
        memcpy(cfg.channel, channel, sizeof(channel));
    cfg.account = true;
    static const char* const keys[] = {"server", "uid", "playKey"};
    for (int i = 0; i < 3; i++) {
        if (json_get(obj, keys[i], &v) != 0 || json_string(v, value, sizeof(value)) != 0 || !value[0])
            cfg.account = false;
    }
    if (json_get(obj, "nwc24", &v) == 0)
        json_bool(v, &nwc24);
    cfg.nwc24 = nwc24 != 0;
}

// ---- the network: ppw_net_wii.c's start (the same requests, in the same order; its async SO start
// and write watch were for the crash on IOS58 and are left out), its DNS, and the descriptor TCP uses.

const char topPath[32] __attribute__((aligned(32))) = "/dev/net/ip/top";
const char kdPath[32] __attribute__((aligned(32))) = "/dev/net/kd/request";
const u32 IOCTL_SO_GETHOSTBYNAME = 0x11, IOCTL_SO_GETHOSTID = 0x10, IOCTL_SO_STARTUP = 0x1F;
const u32 IOCTL_NWC24_STARTUP = 0x06;
int topFd = -1;

void cacheDrop(void* p, u32 len)
{
    for (u8* a = (u8*)((u32)p & ~31u); a < (u8*)p + len; a += 32)
        asm volatile("dcbi 0, %0" ::"r"(a) : "memory");
    asm volatile("sync" ::: "memory");
}

// IOS's gethostbyname (ppw_net_wii.c so_gethostbyname): a 0x460-byte hostent, the first IPv4 address
// at +0x110. Blocks until IOS answers.
int gethostbyname(const char* name, unsigned* ip)
{
    static char in[256] __attribute__((aligned(32)));
    static u8 out[0x460] __attribute__((aligned(32)));
    const u32 n = strlen(name) + 1;
    if (n > sizeof(in) || topFd < 0)
        return -1;
    memcpy(in, name, n);
    memset(out, 0, sizeof(out));
    DCFlushRange(in, sizeof(in));
    DCFlushRange(out, sizeof(out));
    const int r = IOS_Ioctl(topFd, IOCTL_SO_GETHOSTBYNAME, in, n, out, sizeof(out));
    cacheDrop(out, sizeof(out));
    if (r < 0 || out[8] != 0 || out[9] != 2 || out[10] != 0 || out[11] != 4)
        return -1;
    *ip = (u32)out[0x110] << 24 | (u32)out[0x111] << 16 | (u32)out[0x112] << 8 | out[0x113];
    return *ip ? 0 : -1;
}

// A dotted address, else a name for IOS's DNS (ppw_net_wii.c ppw_resolve).
int resolve(const char* name, unsigned* ip)
{
    u32 parts[4] = {0, 0, 0, 0};
    int i = 0;
    for (const char* c = name; *c; ++c) {
        if (*c == '.') {
            if (++i > 3)
                return gethostbyname(name, ip);
        } else if (*c >= '0' && *c <= '9') {
            parts[i] = parts[i] * 10 + (u32)(*c - '0');
            if (parts[i] > 255)
                return gethostbyname(name, ip);
        } else {
            return gethostbyname(name, ip);
        }
    }
    if (i != 3)
        return gethostbyname(name, ip);
    *ip = parts[0] << 24 | parts[1] << 16 | parts[2] << 8 | parts[3];
    return 0;
}

// ---- the check

// The check ends (why is logged): the socket and any file are closed, and step() says it is done.
void end(const char* why)
{
    ppw_tcp_close();
    if (fh) {
        FAFclose(fh);
        fh = 0;
    }
    say(why);
    st = S_DONE;
}

// It ends without a usable answer (no network, no server, a bad answer, the card refused): a restart
// checks again (the main module's line for the CSS says so when mm refuses this build).
void fail(const char* why)
{
    if (!lphase)
        kind = PPW_UPD_FAILED;
    end(why);
}

bool startGet(const char* ref, u8* mem, u32 cap, bool toFile)
{
    char line[300];
    memset(&get, 0, sizeof(get));
    if (upd_url(cfg.url, ref, &get.url) != 0) {
        sprintf(line, "not a plain-HTTP URL: %s (base %s)", ref, cfg.url);
        fail(line);
        return false;
    }
    get.mem = mem;
    get.cap = cap;
    get.toFile = toFile;
    get.length = -1;
    get.since = get.lastData = nowMs();
    return true;
}

// Body bytes in: to memory, or hashed into the chunk and out to the card when it is full.
// False on a card or size failure (already ended).
bool bodyIn(const u8* data, u32 n)
{
    if (get.length >= 0 && get.body + n > (u32)get.length) {
        fail("the server sent more than its Content-Length");
        return false;
    }
    if (!get.toFile) {
        if (get.body + n > get.cap) {
            fail("the manifest or signature is larger than allowed");
            return false;
        }
        if (data != get.mem + get.body)
            memcpy(get.mem + get.body, data, n);
        get.body += n;
        return true;
    }
    get.body += n;
    if (get.body > wantSize) {
        fail("the file is larger than the manifest says");
        return false;
    }
    ppw_sha256_update(&sha, data, n);
    while (n) {
        u32 take = CHUNK - chunkLen < n ? CHUNK - chunkLen : n;
        if (data != chunk + chunkLen)
            memcpy(chunk + chunkLen, data, take);
        chunkLen += take;
        data += take;
        n -= take;
        if (chunkLen == CHUNK) {
            if (FAFwrite(chunk, 1, CHUNK, fh) != (int)CHUNK) {
                fail("the SD card refused a write (full, locked or removed)");
                return false;
            }
            chunkLen = 0;
        }
    }
    return true;
}

// One step of the GET: 1 done, 0 going on, -1 failed (already ended).
int getStep()
{
    char line[300];
    if (get.phase == 0) {  // the address (a DNS lookup blocks until IOS answers), then the socket
        unsigned ip;
        const u32 t0 = nowMs();
        if (resolve(get.url.host, &ip) != 0) {
            sprintf(line, "could not find %s (DNS, %u ms)", get.url.host, nowMs() - t0);
            fail(line);
            return -1;
        }
        if (ppw_tcp_open(topFd, ip, get.url.port) != 0) {
            sprintf(line, "could not open a TCP socket (IOS %d)", ppw_tcp_rc);
            fail(line);
            return -1;
        }
        get.reqLen = upd_http_request(&get.url, text, sizeof(text));
        get.phase = 1;
        get.since = nowMs();
        return 0;
    }
    const u32 now = nowMs();
    switch (get.phase) {
    case 1: {
        const int c = ppw_tcp_connected();
        if (c < 0 || (c == 0 && now - get.since > CONNECT_MS)) {
            sprintf(line, "could not connect to %s:%u (%s)", get.url.host, get.url.port,
                    c < 0 ? "refused" : "no answer in 5 s");
            fail(line);
            return -1;
        }
        if (c > 0) {
            get.phase = 2;
            get.lastData = now;
        }
        return 0;
    }
    case 2: {
        const int n = ppw_tcp_send(text + get.sent, get.reqLen - get.sent);
        if (n < 0) {
            fail("the request could not be sent");
            return -1;
        }
        get.sent += (u32)n;
        if (get.sent == get.reqLen) {
            get.phase = 3;
            get.lastData = now;
        }
        return 0;
    }
    default:
        break;
    }
    // The head, then the body: up to 8 reads a frame (each up to 2 KB, update_tcp.c's buffer).
    // The body goes straight where it is kept: the memory it is for, or the card chunk.
    for (int reads = 0; reads < 8; reads++) {
        int n;
        u8* to = 0;
        if (get.phase == 3) {
            n = ppw_tcp_recv(head + get.headUsed, sizeof(head) - 1 - get.headUsed);
        } else {
            u32 room = get.toFile ? CHUNK - chunkLen : get.cap - get.body;
            to = get.toFile ? chunk + chunkLen : get.mem + get.body;
            if (room == 0) {
                fail("the manifest or signature is larger than allowed");
                return -1;
            }
            n = ppw_tcp_recv(to, room);
        }
        if (n == -2) {  // the server closed: the end of an HTTP/1.0 body
            if (get.phase == 3 || (get.length >= 0 && get.body != (u32)get.length)) {
                sprintf(line, "the download was cut short (%u of %d bytes)", get.body, (int)get.length);
                fail(line);
                return -1;
            }
            ppw_tcp_close();
            return 1;
        }
        if (n < 0) {
            sprintf(line, "the connection failed (IOS %d)", ppw_tcp_rc);
            fail(line);
            return -1;
        }
        if (n == 0) {
            if (now - get.lastData > SILENT_MS) {
                sprintf(line, "the server sent nothing for 8 s (%u bytes in)", get.body);
                fail(line);
                return -1;
            }
            return 0;
        }
        get.lastData = now;
        if (get.phase == 3) {
            u32 headLen;
            get.headUsed += (u32)n;
            const int h = upd_http_head(head, get.headUsed, &get.status, &get.length, &headLen);
            if (h < 0 || (h == 0 && get.headUsed >= sizeof(head) - 1)) {
                fail("not an HTTP answer");
                return -1;
            }
            if (h == 0)
                continue;
            if (get.status != 200) {
                sprintf(line, "HTTP %d for %s%s", get.status, get.url.path,
                        get.status / 100 == 3 ? " (a redirect: the mirror must serve plain HTTP)" : "");
                fail(line);
                return -1;
            }
            get.phase = 4;
            if (!bodyIn((const u8*)head + headLen, get.headUsed - headLen))
                return -1;
        } else if (!bodyIn(to, (u32)n)) {
            return -1;
        }
        if (get.length >= 0 && get.body == (u32)get.length) {
            ppw_tcp_close();
            return 1;
        }
    }
    return 0;
}

// The first step: the config, the card, and what this check will do. Without an updateUrl, with
// "update": false or without an account it ends here, before any network start: no wait at all.
void start()
{
    static char line[448];  // the URL alone may be 127 characters
    char path[64];
    readConfig();
    sprintf(path, "%spf/ppwnet/boot.txt", MOD_PATCH_DIR);
    const int n = readSmall(path, text, sizeof(text));
    upd_boot_parse(text, n > 0 ? (uint32_t)n : 0, &boot);
    readSlots();
    void* heap = HEAP_GET(HEAP_NETWORK);
    sprintf(line, "PPWUPD: this boot runs %s (serial %u)%s; slot 1 %s %u%s, slot 2 %s %u%s; bad serial %u. Updates %s%s, "
                  "channel %s, %s. Network heap largest free %u",
            boot.slot ? (boot.slot == 1 ? "slot 1" : "slot 2") : "the hand-installed files", boot.serial,
            boot.present ? "" : " (no boot.txt)", valid[0] ? slots[0].version : "-", valid[0] ? slots[0].serial : 0,
            chat[0] ? " with chat" : "", valid[1] ? slots[1].version : "-", valid[1] ? slots[1].serial : 0,
            chat[1] ? " with chat" : "", boot.bad,
            cfg.on && cfg.url[0] ? "from " : cfg.on ? "on, but no updateUrl in ppw_net.json" : "off",
            cfg.on && cfg.url[0] ? cfg.url : "", cfg.channel, UPDATE_KEY_NAME, heap ? MAX_FREE(heap) : 0);
    say(line);
    if (!cfg.on || !cfg.url[0]) {
        end(cfg.on ? "nothing to check" : "updates are off (\"update\": false)");
        return;
    }
    if (!cfg.account) {
        end("no account in ppw_net.json (server, uid, playKey): no network start, nothing checked");
        return;
    }
    netSince = nowMs();
    say("network: next IOS_Open /dev/net/ip/top");
    st = S_NET_OPEN;
}

void startCheck(u32 ip)
{
    char line[200], ref[48];
    const u32 urlLen = strlen(cfg.url);
    sprintf(line, "network up after %u ms (address %u.%u.%u.%u); checking %s%s%s (installed serial %u)",
            nowMs() - netSince, ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255, cfg.url,
            urlLen && cfg.url[urlLen - 1] == '/' ? "" : "/", cfg.channel, installed);
    say(line);
    sprintf(ref, "%s/manifest.json", cfg.channel);
    if (startGet(ref, (u8*)manifest, sizeof(manifest) - 1, false))
        st = S_MANIFEST;
}

// One step of the network's start; each logs what runs next, so the log on the card names the step a
// real Wii stopped in. The WiiConnect24 and SO starts block until IOS answers (4.1 s and 15 ms on the
// Wii so far); the address is asked for every 16 ms until NET_MS have passed since the first step.
void netStep()
{
    static u8 nwc[32] __attribute__((aligned(32)));
    char line[160];
    const u32 now = nowMs();
    switch (st) {
    case S_NET_OPEN:
        topFd = IOS_Open(topPath, 0);
        if (topFd < 0) {
            sprintf(line, "network: IOS_Open /dev/net/ip/top failed (%d): nothing checked", topFd);
            fail(line);
            return;
        }
        st = cfg.nwc24 ? S_NET_NWC24 : S_NET_SO;
        say(cfg.nwc24 ? "network: next the WiiConnect24 start (/dev/net/kd/request)"
                      : "network: next the SO start (no \"nwc24\" in ppw_net.json: a real Wii needs it)");
        return;
    case S_NET_NWC24: {
        const int kd = IOS_Open(kdPath, 0);
        int rc = kd;
        if (kd >= 0) {
            DCFlushRange(nwc, sizeof(nwc));
            rc = IOS_Ioctl(kd, IOCTL_NWC24_STARTUP, 0, 0, nwc, sizeof(nwc));
            IOS_Close(kd);
        }
        sprintf(line, "network: WiiConnect24 start %d (%u ms); next the SO start", rc, nowMs() - now);
        say(line);
        st = S_NET_SO;
        return;
    }
    case S_NET_SO: {
        const int rc = IOS_Ioctl(topFd, IOCTL_SO_STARTUP, 0, 0, 0, 0);
        sprintf(line, "network: SO start %d (%u ms); next waiting for an address", rc, nowMs() - now);
        say(line);
        st = S_NET_ADDR;
        lastPoll = now - ADDR_POLL_MS;
        return;
    }
    default: {  // S_NET_ADDR
        if (now - lastPoll < ADDR_POLL_MS)
            return;
        lastPoll = now;
        const u32 ip = (u32)IOS_Ioctl(topFd, IOCTL_SO_GETHOSTID, 0, 0, 0, 0);
        if (ip != 0) {
            startCheck(ip);
        } else if (now - netSince > NET_MS) {
            sprintf(line, "network: no address %u ms after the start (the Wii's internet settings, or no "
                          "connection): nothing checked", now - netSince);
            fail(line);
        }
        return;
    }
    }
}

// Streams url to filePath, checked against wantSize and wantSha (S_FILE, then S_READBACK).
void streamFile(const char* url)
{
    if (!startGet(url, 0, 0, true))
        return;
    fh = FAFopen(filePath, "w");
    if (!fh) {
        fail("could not create a file on the SD card");
        return;
    }
    ppw_sha256_init(&sha);
    chunkLen = 0;
    st = S_FILE;
}

void openFile()
{
    slotPath(filePath, target, upd_file_name(fileIdx));
    wantSize = man.size[fileIdx];
    memcpy(wantSha, man.sha256[fileIdx], 32);
    streamFile(man.url[fileIdx]);
}

// ---- the launcher (card.json's "launcher" files)

// A file's size and SHA-256 (false when it is not there), and whether it holds the launcher's mark.
bool hashFile(const char* path, u32& size, u8 digest[32], bool* marked)
{
    void* f = FAFopen(path, "r");
    if (!f)
        return false;
    const u32 m = sizeof(LAUNCHER_MARK) - 1;
    u8 tail[2 * (sizeof(LAUNCHER_MARK) - 1)];
    u32 tailLen = 0;
    int n;
    ppw_sha256_init(&sha);
    size = 0;
    if (marked)
        *marked = false;
    while ((n = FAFread(chunk, 1, CHUNK, f)) > 0) {
        ppw_sha256_update(&sha, chunk, (u32)n);
        size += (u32)n;
        if (marked && !*marked) {
            for (u32 i = 0; i + m <= (u32)n && !*marked; i++)
                *marked = memcmp(chunk + i, LAUNCHER_MARK, m) == 0;
            // across the chunks' seam: the last m-1 bytes before, the first m-1 after
            const u32 head = (u32)n < m - 1 ? (u32)n : m - 1;
            memcpy(tail + tailLen, chunk, head);
            for (u32 i = 0; i + m <= tailLen + head && !*marked; i++)
                *marked = memcmp(tail + i, LAUNCHER_MARK, m) == 0;
            tailLen = (u32)n < m - 1 ? 0 : m - 1;
            memcpy(tail, chunk + n - tailLen, tailLen);
        }
        if (n < (int)CHUNK)
            break;
    }
    FAFclose(f);
    ppw_sha256_final(&sha, digest);
    return true;
}

// from copied to to, then to read back: its bytes must hash as from's did.
bool copyFile(const char* from, const char* to)
{
    u8 a[32], b[32];
    u32 sizeA = 0, sizeB;
    void* in = FAFopen(from, "r");
    if (!in)
        return false;
    void* out = FAFopen(to, "w");
    bool ok = out != 0;
    int n;
    ppw_sha256_init(&sha);
    while (ok && (n = FAFread(chunk, 1, CHUNK, in)) > 0) {
        ppw_sha256_update(&sha, chunk, (u32)n);
        sizeA += (u32)n;
        ok = FAFwrite(chunk, 1, (u32)n, out) == n;
        if (n < (int)CHUNK)
            break;
    }
    FAFclose(in);
    if (out)
        ok = FAFclose(out) == 0 && ok;
    ppw_sha256_final(&sha, a);
    return ok && hashFile(to, sizeB, b, 0) && sizeB == sizeA && upd_same(a, b, 32);
}

// The folders above a card path ("/apps", "/apps/project+online").
void makeDirs(const char* path)
{
    char dir[CARD_PATH_MAX + 16];
    for (u32 i = 1; path[i] && i < sizeof(dir); i++)
        if (path[i] == '/') {
            memcpy(dir, path, i);
            dir[i] = 0;
            CREATE_DIR(dir);
        }
}

bool endsWith(const char* s, const char* end)
{
    const u32 a = strlen(s), b = strlen(end);
    return a >= b && strcmp(s + a - b, end) == 0;
}

void launcherNext();

// The Homebrew Channel starts boot.elf before boot.dol: one beside the launcher's boot.dol (Project+'s
// launcher, copied with its folder) is moved to pplus_launcher.elf, or the launcher never shows.
void retireElf(const char* dolPath)
{
    char elf[CARD_PATH_MAX + 16], keep[CARD_PATH_MAX + 16], line[240];
    const int dir = (int)(strlen(dolPath) - 8);
    sprintf(elf, "%.*sboot.elf", dir, dolPath);
    void* f = FAFopen(elf, "r");
    if (!f)
        return;
    FAFclose(f);
    sprintf(keep, "%.*spplus_launcher.elf", dir, dolPath);
    if (copyFile(elf, keep) && FARemove(elf) == 0)
        sprintf(line, "launcher: %.*sboot.elf moved to pplus_launcher.elf (it starts before boot.dol)", dir - 1,
                dolPath + 1);
    else
        sprintf(line, "launcher: could not move %.*sboot.elf aside: the Homebrew Channel starts it, not "
                      "the launcher", dir - 1, dolPath + 1);
    say(line);
}

// cf's file is in filePath (<path>.new), whole and checked: over the old one it goes.
void launcherPlace()
{
    char path[CARD_PATH_MAX + 8], line[240];
    sprintf(path, "/%s", cf.path);
    if (endsWith(cf.path, "/boot.dol")) {
        // The boot.dol there before the first launcher (Project+'s launcher): kept, once, for Play.
        char keep[CARD_PATH_MAX + 16];
        u32 size;
        u8 digest[32];
        bool marked = false;
        sprintf(keep, "%.*spplus_launcher.dol", (int)(strlen(path) - 8), path);
        if (hashFile(path, size, digest, &marked) && !marked && !hashFile(keep, size, digest, 0)) {
            if (!copyFile(path, keep)) {
                FARemove(keep);
                fail("launcher: could not keep the old boot.dol as pplus_launcher.dol: launcher not installed");
                return;
            }
            sprintf(line, "launcher: the old %s kept as pplus_launcher.dol", cf.path);
            say(line);
        }
    }
    if (!copyFile(filePath, path)) {
        sprintf(line, "launcher: %s could not be written (it is left as %s.new for the next boot)", cf.path,
                cf.path);
        fail(line);
        return;
    }
    FARemove(filePath);
    sprintf(line, "launcher: %s installed (%u bytes, read back)", cf.path, cf.size);
    say(line);
    launcherNext();
}

// The next "launcher" entry of card.json that differs from the card: placed from a checked .new left
// by an earlier boot, else streamed in. Past the last, the check ends.
void launcherNext()
{
    char path[CARD_PATH_MAX + 8], line[240];
    for (;;) {
        const int r = card_entry(cardText, strlen(cardText), cardIdx++, 0, &cf);
        if (r == 1) {
            end("launcher: up to date");
            return;
        }
        if (r != 0) {
            fail("launcher: card.json names a file it may not write: launcher not installed");
            return;
        }
        if (cf.group != CARD_LAUNCHER)
            continue;  // PPS1.rel is the launcher's to replace (it is running now)
        u32 size;
        u8 digest[32];
        sprintf(path, "/%s", cf.path);
        if (endsWith(cf.path, "/boot.dol"))
            retireElf(path);
        if (hashFile(path, size, digest, 0) && size == cf.size && upd_same(digest, cf.sha256, 32))
            continue;
        sprintf(filePath, "/%s.new", cf.path);
        if (hashFile(filePath, size, digest, 0) && size == cf.size && upd_same(digest, cf.sha256, 32)) {
            sprintf(line, "launcher: %s.new from an earlier boot is whole", cf.path);
            say(line);
            launcherPlace();
            return;
        }
        sprintf(line, "launcher: downloading %s (%u bytes)", cf.path, cf.size);
        say(line);
        makeDirs(path);
        wantSize = cf.size;
        memcpy(wantSha, cf.sha256, 32);
        streamFile(cf.url);
        return;
    }
}

// The release's part is over (why says how): the launcher's part next, when the manifest pins a
// card.json, else the end.
void after(const char* why)
{
    JsonSpan obj = {manifest, manifestLen};
    if (card_ref(obj, "card", &cardRef) != 0 || cardRef.size >= sizeof(cardText)) {
        end(why);
        return;
    }
    say(why);
    lphase = true;
    if (startGet(cardRef.url, (u8*)cardText, sizeof(cardText) - 1, false))
        st = S_CARD;
}

void cardIn()
{
    u8 digest[32];
    CardInfo info;
    cardText[get.body] = 0;
    ppw_sha256_init(&sha);
    ppw_sha256_update(&sha, (const u8*)cardText, get.body);
    ppw_sha256_final(&sha, digest);
    if (get.body != cardRef.size || !upd_same(digest, cardRef.sha256, 32)) {
        fail("launcher: card.json is not the file the manifest names");
        return;
    }
    if (card_info(cardText, get.body, &info) != 0) {
        fail("launcher: card.json is not one this updater reads");
        return;
    }
    cardIdx = 0;
    launcherNext();
}

// The manifest and its signature are in: check them, and either stop or start on the files.
void decide()
{
    char line[300], path[96];
    const u32 t0 = OSGetTick();
    const int r = upd_manifest_check(manifest, manifestLen, sig, UPDATE_PUBLIC_KEY, cfg.channel, installed, boot.bad,
                                     hostVersion, &man);
    const u32 us = (OSGetTick() - t0) / (TICKS_PER_MS / 1000);
    if (r == UPD_BAD_SIGNATURE)
        sprintf(line, "manifest %u bytes, signature checked with the %s in %u.%03u ms: %s", manifestLen,
                UPDATE_KEY_NAME, us / 1000, us % 1000, upd_result_name(r));
    else
        sprintf(line, "manifest %u bytes, signature checked with the %s in %u.%03u ms: serial %u %s (%s): %s",
                manifestLen, UPDATE_KEY_NAME, us / 1000, us % 1000, man.serial, man.version, man.channel,
                upd_result_name(r));
    say(line);
    if (r == UPD_NEEDS_PPS1) {
        kind = PPW_UPD_MANUAL;
        memcpy(kindVersion, man.version, sizeof(kindVersion));
        after("this release needs a newer PPS1.rel: it is not installed");
        return;
    }
    if (r == UPD_BAD_SIGNATURE || r == UPD_BAD_MANIFEST) {
        fail(r == UPD_BAD_SIGNATURE ? "not signed with our key: ignored" : "ignored");
        return;
    }
    // The release this boot runs, installed by an updater that read the manifest's "files" alone: its
    // slot gets the chat module, written and read back as any file, then its installed.txt again with
    // the chat line. Nothing else in the slot changes, and PPS1 keeps the choice it made.
    if (r == UPD_NOT_NEWER && boot.slot && valid[boot.slot - 1] && slots[boot.slot - 1].serial == man.serial &&
        !chat[boot.slot - 1]) {
        target = (int)boot.slot;
        adding = true;
        sprintf(line, "slot %d has Peak+ %s without its chat module: adding PPWCHAT.rel", target, man.version);
        say(line);
        fileIdx = UPD_CHAT;
        openFile();
        return;
    }
    if (r != UPD_TAKE) {
        if (r == UPD_NOT_NEWER || r == UPD_MARKED_BAD)
            after("nothing to do");
        else
            end("nothing to do");
        return;
    }
    // The slot that is not running (the factory files: an empty slot, else the older one).
    if (boot.slot)
        target = boot.slot == 1 ? 2 : 1;
    else
        target = !valid[0] ? 1 : !valid[1] ? 2 : slots[0].serial <= slots[1].serial ? 1 : 2;
    sprintf(line, "Peak+ %s (serial %u, Brawl Online %s): downloading into slot %d%s%s", man.version, man.serial,
            man.brawl_online[0] ? man.brawl_online : "?", target, man.notes[0] ? ". Notes: " : "", man.notes);
    say(line);
    // The slot is invalid from here until installed.txt is written again.
    slotPath(path, target, "installed.txt");
    FARemove(path);
    valid[target - 1] = 0;
    sprintf(path, "%spf/ppwnet/slot%d", MOD_PATCH_DIR, target);
    CREATE_DIR(path);
    fileIdx = 0;
    openFile();
}

// A file is on the card: its size and hash as it streamed in, then read back.
void fileDone()
{
    char line[200];
    u8 digest[32];
    if (chunkLen && FAFwrite(chunk, 1, chunkLen, fh) != (int)chunkLen) {
        fail("the SD card refused a write (full, locked or removed)");
        return;
    }
    const int c = FAFclose(fh);
    fh = 0;
    ppw_sha256_final(&sha, digest);
    if (c != 0) {
        fail("the SD card refused to close the file");
        return;
    }
    if (get.body != wantSize || !upd_same(digest, wantSha, 32)) {
        sprintf(line, "%s: %u bytes, %s: not the file the manifest names", filePath, get.body,
                get.body != wantSize ? "wrong size" : "wrong SHA-256");
        fail(line);
        return;
    }
    fh = FAFopen(filePath, "r");
    if (!fh) {
        fail("could not read back a file just written");
        return;
    }
    ppw_sha256_init(&sha);
    fileBytes = 0;
    st = S_READBACK;
}

void readbackStep()
{
    char line[200];
    const int n = FAFread(chunk, 1, CHUNK, fh);
    if (n > 0) {
        ppw_sha256_update(&sha, chunk, (u32)n);
        fileBytes += (u32)n;
        if (n == (int)CHUNK && fileBytes < wantSize + 1)
            return;  // more at the next step
    }
    u8 digest[32];
    FAFclose(fh);
    fh = 0;
    ppw_sha256_final(&sha, digest);
    if (fileBytes != wantSize || !upd_same(digest, wantSha, 32)) {
        sprintf(line, "the SD card did not keep %s (read back %u bytes, %s)", filePath, fileBytes,
                fileBytes != wantSize ? "wrong size" : "wrong SHA-256");
        fail(line);
        return;
    }
    sprintf(line, "%s: %u bytes written and read back, SHA-256 matches", filePath, fileBytes);
    say(line);
    if (lphase)
        launcherPlace();
    else if (++fileIdx < UPD_ALL)
        openFile();
    else
        st = S_FINISH;
}

void finish()
{
    char path[96], line[200];
    UpdInstalled in;
    memset(&in, 0, sizeof(in));
    in.serial = man.serial;
    in.pps1 = man.pps1;
    memcpy(in.version, man.version, sizeof(in.version));
    for (int f = 0; f < UPD_FILES; f++) {
        in.size[f] = man.size[f];
        memcpy(in.sha256[f], man.sha256[f], 32);
    }
    u32 n = upd_installed_format(&in, text, sizeof(text));
    n = n ? upd_installed_add_chat(text, n, sizeof(text), man.size[UPD_CHAT], man.sha256[UPD_CHAT]) : 0;
    slotPath(path, target, "manifest.json");
    bool ok = writeWhole(path, manifest, manifestLen);
    slotPath(path, target, "manifest.sig");
    ok = ok && writeWhole(path, sig, 64);
    slotPath(path, target, "installed.txt");  // last: the slot's "valid" mark
    ok = ok && n && writeWhole(path, text, n);
    if (!ok) {
        fail("the SD card refused the slot's last files");
        return;
    }
    if (adding) {  // the release PPS1 chose is unchanged: nothing new to choose
        sprintf(line, "slot %d has its chat module now", target);
        after(line);
        return;
    }
    kind = PPW_UPD_INSTALLED;
    memcpy(kindVersion, man.version, sizeof(kindVersion));
    sprintf(line, "Peak+ %s is in slot %d: PPS1 runs it in this boot", man.version, target);
    after(line);
}

int step()
{
    int r;
    switch (st) {
    case S_START:
        start();
        break;
    case S_NET_OPEN:
    case S_NET_NWC24:
    case S_NET_SO:
    case S_NET_ADDR:
        netStep();
        break;
    case S_MANIFEST:
        if ((r = getStep()) > 0) {
            manifestLen = get.body;
            manifest[manifestLen] = 0;
            char ref[48];
            sprintf(ref, "%s/manifest.sig", cfg.channel);
            if (startGet(ref, sig, sizeof(sig), false))
                st = S_SIG;
        }
        break;
    case S_SIG:
        if ((r = getStep()) > 0) {
            sigLen = get.body;
            if (sigLen != 64)
                fail("manifest.sig is not 64 bytes");
            else
                decide();
        }
        break;
    case S_FILE:
        if ((r = getStep()) > 0)
            fileDone();
        break;
    case S_READBACK:
        readbackStep();
        break;
    case S_FINISH:
        finish();
        break;
    case S_CARD:
        if ((r = getStep()) > 0)
            cardIn();
        break;
    default:
        break;
    }
    if (logDirty)
        writeLog();
    return st != S_DONE;
}

void stop(const char* why)
{
    if (st != S_DONE) {
        char line[200];
        sprintf(line, "stopped before the check ended (%s): a slot being written keeps no installed.txt; the next "
                      "boot checks again",
                why ? why : "?");
        fail(line);
    }
    if (topFd >= 0) {  // the network itself stays up in IOS
        IOS_Close(topFd);
        topFd = -1;
    }
    if (logDirty)
        writeLog();
}

int result(char version[24])
{
    memcpy(version, kindVersion, sizeof(kindVersion));
    return kind;
}

const PpwUpd UPD = {PPW_UPD_MAGIC, PPW_UPD_VERSION, step, stop, result};

}  // namespace

extern "C" {
// PPS1 (s1.cpp ppo::runUpdater) calls this once, at boot; nothing is read or written before the first
// step. 0 for a PPS1 older than 6, which would step it on the menus after the main module.
const PpwUpd* _prolog(const PpwHost* host)
{
    if (!host || host->magic != PPW_API_MAGIC || host->version < 6)
        return 0;
    hostVersion = host->version;
    return &UPD;
}
void _epilog() {}
void _unresolved() {}
}
