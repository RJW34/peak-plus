// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// PPWNET main: the online client on a real Wii. Not a plugin itself: the plugin (PPS1.rel,
// s1/source/s1.cpp, which also carries PPS1's hooks; or the old standalone loader.cpp) links this
// into the game's Network heap 2 s after boot, calls _prolog(host) once and from then on uses the
// table it returns (ppw_api.h): step() each pass of the main loop, and the session entry points
// from PPS1's hooks. It:
//   1. reads /Project+/ppw_net.json,
//   2. with "mode": "record" (or no usable config) does nothing more: PPS1 records as v5 does, no
//      network is started and nothing else is taken from the Network heap;
//   3. otherwise brings the network up (the game's IOS sockets, one step per frame) and runs one of:
//      - a Direct Brawl Online session ("role": "host" or "joiner", "peer", "localPort"; session.cpp): the match start, barrier, countdown and start barrier of
//        online/match/bo_session.c, driven from the loop top and the stage constructor;
//      - a search through mm (mm.c) and a P2P link held 60 s (p2p.c) (server, uid, playKey);
//      - with "echo": "a.b.c.d:port", the S1 test (MATCH_PLAN.md): one small datagram to that address
//        every frame through the per-frame calls (ppw_fast_*), counting what comes back
//        (tools/s1_echo.py), the round trip, and any frame that took too long; a line every 30 s;
//      - with "cap": "a.b.c.d:port", the S3 link capacity test (tools/s3_cap.py);
//   4. writes its steps to /Project+/ppw_net_log.txt (and the session's to /Project+/pps3_log.txt),
//      only outside matches, so the SD writes don't slow a match down.
// It runs in the heap P+ also loads costumes into for a match.

typedef unsigned int u32;

extern "C" {
#include <string.h>
#include "../json.h"
#include "../mm.h"
#include "../p2p.h"
#include "../ppw_net.h"
#include "../match/bo_control.h"
#include "../mirror.h"
void* FAFopen(const char* path, const char* mode);
int FAFread(void* buf, u32 size, u32 count, void* handle);
int FAFwrite(const void* buf, u32 size, u32 count, void* handle);
int FAFclose(void* handle);
int sprintf(char* out, const char* fmt, ...);
void OSReport(const char* fmt, ...);
uint32_t OSGetTick(void);
int memcmp(const void* a, const void* b, unsigned long n);
const char* ppw_wii_log(u32* len);
void ppw_wii_net_status(int* initRc, int* startRc, uint32_t* host, int* waitedMs);
int ppw_wii_net_state(void);
extern int ppw_wii_nwc24;
extern char MOD_PATCH_DIR[0x18];  // "/Project+/"
}
#include "ppw_api.h"
#include "session.h"
#include "lobby.h"
#include "ppo_backend.h"
#include "lowlat.h"
#include "chat_load.h"

namespace {

struct Config {
    char server[40];
    u32 port;
    char uid[64];
    char playKey[96];
    char connectCode[16];
    char displayName[32];
    char target[16];
    char appVersion[16];
    u32 slot;      // the update slot this boot runs (boot.txt, written by PPS1): 1 or 2, 0 the hand-installed files
    u32 mode;
    u32 netcode;
    char echo[40];
    char cap[40];
    bool record;   // "mode": "record"
    bool session;  // "role": "host" / "joiner", or "play" through mm
    bool play;     // "play": true: play the match mm finds (the session on the P2P port), not a link test
    bool ranked;   // "ranked" (default true): PPOnline may search Ranked
    bool chat;     // "chat" (default true) and no "disableChat": true (Brawl Online's Disable Chat, copied by the
                   // installer): the chat module (PPWCHAT.rel, chat_load.cpp)
    bool lowLatOffline;  // "lowLatencyOffline" (default false): run lowLatency in offline matches too
    char accounts[96];  // "accounts": the accounts server for Ranked's reports (default BO's with BO's mm)
    SessionConfig sc;
} cfg;
const PpwHost* plugHost;

enum Phase { NO_CONFIG, NET_STARTING, SEARCHING, CONNECTING, CONNECTED, RELEASING, ECHOING, CAPACITY, SESSION, PPO, DONE, FAILED };
Phase phase = NO_CONFIG;
u32 phaseSince;
u32 lastLogWrite;

void writeLog()
{
    char path[64];
    u32 len;
    const char* text = ppw_wii_log(&len);
    sprintf(path, "%sppw_net_log.txt", MOD_PATCH_DIR);
    void* f = FAFopen(path, "w");
    if (!f)
        return;
    FAFwrite(text, 1, len, f);
    FAFclose(f);
    lastLogWrite = ppw_time_ms();
}

void logLine(const char* text)
{
    ppw_log(text);
}

void enter(Phase p, const char* text)
{
    phase = p;
    phaseSince = ppw_time_ms();
    logLine(text);
    writeLog();
}

void str(JsonSpan obj, const char* key, char* out, u32 cap)
{
    JsonSpan v;
    out[0] = '\0';
    if (json_get(obj, key, &v) == 0)
        json_string(v, out, cap);
}

bool readConfig()
{
    static char text[2048] __attribute__((aligned(32)));
    char path[64];
    sprintf(path, "%sppw_net.json", MOD_PATCH_DIR);
    void* f = FAFopen(path, "r");
    if (!f)
        return false;
    int n = FAFread(text, 1, sizeof(text) - 1, f);
    FAFclose(f);
    if (n <= 0)
        return false;
    text[n] = '\0';
    JsonSpan obj = {text, (uint32_t)n}, v;
    char mode[16];
    str(obj, "server", cfg.server, sizeof(cfg.server));
    str(obj, "uid", cfg.uid, sizeof(cfg.uid));
    str(obj, "playKey", cfg.playKey, sizeof(cfg.playKey));
    str(obj, "accounts", cfg.accounts, sizeof(cfg.accounts));
    str(obj, "connectCode", cfg.connectCode, sizeof(cfg.connectCode));
    str(obj, "displayName", cfg.displayName, sizeof(cfg.displayName));
    str(obj, "target", cfg.target, sizeof(cfg.target));
    str(obj, "appVersion", cfg.appVersion, sizeof(cfg.appVersion));
    str(obj, "mode", mode, sizeof(mode));
    str(obj, "echo", cfg.echo, sizeof(cfg.echo));
    str(obj, "cap", cfg.cap, sizeof(cfg.cap));
    cfg.record = strcmp(mode, "record") == 0;
    cfg.mode = (mode[0] == 'u') ? MM_MODE_UNRANKED : MM_MODE_DIRECT;
    // The Direct session (session.cpp)
    char role[16];
    str(obj, "role", role, sizeof(role));
    cfg.session = strcmp(role, "host") == 0 || strcmp(role, "joiner") == 0;
    cfg.sc.host = role[0] == 'h';
    // The lobby glue: on unless "lobby": false. A hand-configured session plays its mode's options
    // as mm gives them (engine.rs 3690-3714): Direct both pick, with alternates; Unranked neither.
    int lobby = 1;
    if (json_get(obj, "lobby", &v) == 0)
        json_bool(v, &lobby);
    cfg.sc.lobby = lobby != 0;
    cfg.sc.direct = cfg.mode == MM_MODE_DIRECT;
    cfg.sc.anyonePicks = cfg.sc.alternateStages = cfg.sc.direct;
    str(obj, "peer", cfg.sc.peer, sizeof(cfg.sc.peer));
    cfg.sc.localPort = 0;
    if (json_get(obj, "localPort", &v) == 0)
        json_u32(v, &cfg.sc.localPort);
    cfg.sc.pad = 0;
    if (json_get(obj, "pad", &v) == 0)
        json_u32(v, &cfg.sc.pad);
    cfg.sc.waitSeconds = 0;
    if (json_get(obj, "waitSeconds", &v) == 0)
        json_u32(v, &cfg.sc.waitSeconds);
    cfg.sc.delay = DELAY_AUTO;
    if (json_get(obj, "delay", &v) == 0) {
        json_u32(v, &cfg.sc.delay);
        if (cfg.sc.delay > 9)
            cfg.sc.delay = 9;
    }
    int testInput = 0;
    if (json_get(obj, "testInput", &v) == 0)
        json_bool(v, &testInput);
    cfg.sc.testInput = testInput != 0;
    cfg.sc.testLatencyMs = 0;
    cfg.sc.testStage = 0;
    {
        int lead = 1;
        if (json_get(obj, "lead", &v) == 0)
            json_bool(v, &lead);
        cfg.sc.noLead = lead == 0;
    }
    {
        u32 n = 3;
        llConfig(json_get(obj, "lowLatency", &v) == 0 && json_u32(v, &n) == 0 && n <= 7 ? n : 3);
        int off = 0;
        if (json_get(obj, "lowLatencyOffline", &v) == 0)
            json_bool(v, &off);
        cfg.lowLatOffline = off != 0;
    }
    cfg.sc.testLocalDelay = -1;
    cfg.sc.testLead = -128;
#ifdef PPS3_DEBUG
    {
        u32 n = 0;
        int neg = 0;
        if (json_get(obj, "testLocalDelay", &v) == 0 && json_u32(v, &n) == 0 && n <= 9)
            cfg.sc.testLocalDelay = (int)n;
        if (json_get(obj, "testLeadNeg", &v) == 0)
            json_bool(v, &neg);
        if (json_get(obj, "testLead", &v) == 0 && json_u32(v, &n) == 0 && n <= 20)
            cfg.sc.testLead = neg ? -(int)n : (int)n;
    }
    if (json_get(obj, "testStage", &v) == 0)
        json_u32(v, &cfg.sc.testStage);
    if (json_get(obj, "testLatencyMs", &v) == 0)
        json_u32(v, &cfg.sc.testLatencyMs);
    if (cfg.sc.testLatencyMs > 500)
        cfg.sc.testLatencyMs = 500;
#endif
    str(obj, "name", cfg.sc.name, sizeof(cfg.sc.name));
    if (!cfg.sc.name[0]) {
        memcpy(cfg.sc.name, cfg.displayName, sizeof(cfg.sc.name) - 1);
        cfg.sc.name[sizeof(cfg.sc.name) - 1] = 0;
    }
    if (!cfg.sc.name[0])
        sprintf(cfg.sc.name, "Wii");
    cfg.port = 43113;
    if (json_get(obj, "port", &v) == 0)
        json_u32(v, &cfg.port);
    int nwc24 = 0;
    if (json_get(obj, "nwc24", &v) == 0)
        json_bool(v, &nwc24);
    ppw_wii_nwc24 = nwc24;
    cfg.netcode = 2;
    if (json_get(obj, "netcode", &v) == 0)
        json_u32(v, &cfg.netcode);
    // The Brawl Online release a slot's build was made and tested against (its signed manifest's
    // brawlOnline) is the version this game claims, so a release made for BO's next version moves it
    // with no reinstall. The hand-installed files (boot 0 0) keep ppw_net.json's, the installer's
    // copy of BO's launcher version.
    {
        static char man[1536];
        char boot[64];
        cfg.slot = 0;
        sprintf(path, "%spf/ppwnet/boot.txt", MOD_PATCH_DIR);
        void* bf = FAFopen(path, "r");
        int bn = bf ? FAFread(boot, 1, sizeof(boot) - 1, bf) : 0;
        if (bf)
            FAFclose(bf);
        // "boot <serial> <slot>"
        if (bn > 7 && !memcmp(boot, "boot ", 5)) {
            int i = 5;
            while (i < bn && boot[i] != ' ')
                ++i;
            if (i + 1 < bn && (boot[i + 1] == '1' || boot[i + 1] == '2'))
                cfg.slot = (u32)(boot[i + 1] - '0');
        }
        if (cfg.slot) {
            sprintf(path, "%spf/ppwnet/slot%u/manifest.json", MOD_PATCH_DIR, cfg.slot);
            void* mf = FAFopen(path, "r");
            int mn = mf ? FAFread(man, 1, sizeof(man) - 1, mf) : 0;
            if (mf)
                FAFclose(mf);
            if (mn > 0) {
                char bo[16];
                JsonSpan m = {man, (uint32_t)mn};
                str(m, "brawlOnline", bo, sizeof(bo));
                if (bo[0])
                    memcpy(cfg.appVersion, bo, sizeof(bo));
            }
        }
    }
    if (!cfg.appVersion[0])
        sprintf(cfg.appVersion, "0.1.0");
    int play = 0;
    if (json_get(obj, "play", &v) == 0)
        json_bool(v, &play);
    {
        // "mirror": the PC that shows this Wii's online matches live (mirror.h)
        char mirror[32];
        str(obj, "mirror", mirror, sizeof(mirror));
        mirror_config(mirror);
    }
    int ranked = 1;
    if (json_get(obj, "ranked", &v) == 0)
        json_bool(v, &ranked);
    cfg.ranked = ranked != 0;
    if (!cfg.accounts[0] && strcmp(cfg.server, "mm.brawlonline.net") == 0)
        memcpy(cfg.accounts, "https://brawlonline.net", sizeof("https://brawlonline.net"));
    int chat = 1, disableChat = 0;
    if (json_get(obj, "chat", &v) == 0)
        json_bool(v, &chat);
    if (json_get(obj, "disableChat", &v) == 0)
        json_bool(v, &disableChat);
    cfg.chat = chat && !disableChat;
    cfg.play = play && cfg.server[0] && cfg.uid[0] && cfg.playKey[0];
    // "update", "updateUrl" and "channel" are the updater's (PPWUPD.rel reads them itself, at boot).
    if (cfg.play)
        cfg.session = true;
    if (cfg.record)
        return false;
    return cfg.session || cfg.echo[0] || cfg.cap[0] || (cfg.server[0] && cfg.uid[0] && cfg.playKey[0]);
}

void startSearch()
{
    char line[256];
    MmConfig c;
    MmUser u;
    uint32_t ip = ppw_local_ip();
    sprintf(line, "network up: our address %u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
    logLine(line);
    memset(&c, 0, sizeof(c));
    if (ppw_resolve(cfg.server, &c.server_host) != 0) {
        sprintf(line, "could not find the server %s (DNS)", cfg.server);
        enter(FAILED, line);
        return;
    }
    c.server_port = (uint16_t)cfg.port;
    c.app_version = cfg.appVersion;
    c.engine_version = "0.1.0";
    c.netcode = cfg.netcode;
    u.uid = cfg.uid;
    u.play_key = cfg.playKey;
    u.connect_code = cfg.connectCode;
    u.display_name = cfg.displayName;
    if (mm_start(&c, &u, (uint8_t)cfg.mode, cfg.target) != 0) {
        sprintf(line, "search did not start: %s", mm_error());
        enter(FAILED, line);
        return;
    }
    sprintf(line, "searching %s for %s from port %u", cfg.mode == MM_MODE_DIRECT ? "Direct" : "Unranked",
            cfg.target[0] ? cfg.target : "anyone", mm_result()->local_port);
    enter(SEARCHING, line);
}

// The session with the player mm found, once p2p released the port: mm's isHost decides (P1), the
// peer at the address its connection came from (match.connected), on the same local port, with mm's
// match options (its stages cut to versus stages as Matchmaking.cpp:1402-1413 reads them). lobby:
// the Option B glue on P+'s Versus CSS (off under PPOnline, whose CSS is its own).
bool matchSession(const MmResult* r, uint32_t host, uint16_t port, bool lobby, char* why)
{
    cfg.sc.host = r->is_host;
    cfg.sc.roomSlot = cfg.sc.roomPickers = 0;
    if (r->room_host) {
        // A room's game (GameplayOnlineBackend.cpp:91-142): every player on their slot, the room's
        // host deciding. The session pairs slots 1 and 2 only.
        u32 local = 0, ports = 0;
        for (int i = 0; i < r->player_count; ++i) {
            ports |= 1u << (r->players[i].port & 31);
            if (r->players[i].is_local)
                local = r->players[i].port;
        }
        if (r->player_count != 2 || ports != 0x6 || (r->room_host != 1 && r->room_host != 2)) {
            sprintf(why, "Peak+ plays room games of two players in slots 1 and 2.");
            return false;
        }
        if (r->has_set) {
            sprintf(why, "Peak+ plays room games without sets.");
            return false;
        }
        cfg.sc.host = local == r->room_host;
        cfg.sc.roomSlot = local;
        cfg.sc.roomPickers = r->room_pickers & 0x3;
    }
    sprintf(cfg.sc.peer, "%u.%u.%u.%u:%u", host >> 24, host >> 16 & 255, host >> 8 & 255, host & 255, port);
    cfg.sc.localPort = ppw_sock_port();
    cfg.sc.waitSeconds = 0;
    cfg.sc.lobby = lobby;
    cfg.sc.numStages = 0;
    for (u32 i = 0; i < r->num_stages; ++i) {
        if (bo_valid_stage_kind(r->stages[i]))
            cfg.sc.stages[cfg.sc.numStages++] = r->stages[i];
    }
    cfg.sc.anyonePicks = r->anyone_picks != 0;
    cfg.sc.pickFromStages = r->pick_from_stages != 0;
    cfg.sc.alternateStages = r->alternate_stages != 0;
    cfg.sc.rules = r->rules.present ? &r->rules : 0;
    cfg.sc.ranked = r->mode == MM_MODE_RANKED;
    return sessionStart(&cfg.sc, plugHost, why);
}

// PPOnline's backend (ppo_serve.c): its session ops.
BoSession* ppoSessionStart(void*, const MmResult* r, uint32_t host, uint16_t port, char* why)
{
    cfg.sc.ppoSession = ppoSessionBlock();
    return matchSession(r, host, port, false, why) ? sessionHandle() : 0;
}
void ppoSessionStop(void*, BoSession*) { sessionStop(); }

// The line PPOnline's CSS shows when mm refuses this build as outdated or for its netcode (ppo_serve.c
// fail_refused), from what the update check at boot came to (PPS1 keeps it: PpwHost::update): the
// newest release needs a manual install, or the check could not finish (a restart checks again).
// 0 otherwise: ppo_serve.c's own line (Brawl Online changed and Peak+ is not updated yet).
const char* ppoUpdateLine(void*, int)
{
    static char line[120];
    char version[24];
    const int kind = plugHost ? plugHost->update(version) : PPW_UPD_NONE;
    if (kind == PPW_UPD_MANUAL)
        sprintf(line, "Peak+ %s must be installed by hand: see github.com/RJW34/peak-plus.", version);
    else if (kind == PPW_UPD_FAILED)
        sprintf(line, "Peak+ could not check for updates at boot. Restart Project+ to try again.");
    else
        return 0;
    return line;
}

// S1: the echo test.
const u32 TICKS_PER_MS = 60750;  // 243 MHz bus / 4
uint32_t echoHost;
uint16_t echoPort;
struct EchoStats {
    u32 frames, slow, worstFrame, worstCost, sent, received, rttMin, rttMax, rttSum, late;
} es;
u32 lastTick, echoSeq;

// MEM1, and MEM2 below IOS's part (as PPS1's validAddr): the scenes live in MEM2.
bool okAddr(u32 a) { return (a >= 0x80000000 && a < 0x817FFFF8) || (a >= 0x90000000 && a < 0x935FFFF8); }

bool inMatch()
{
    u32 mgr = *(volatile u32*)0x805A0060;  // gfSceneManager
    if (!okAddr(mgr))
        return false;
    u32 scene = *(volatile u32*)(mgr + 4);
    if (!okAddr(scene))
        return false;
    const char* n = *(const char* const*)scene;
    return okAddr((u32)n) && memcmp(n, "scMelee", 8) == 0;
}

// "a.b.c.d:port" into echoHost/echoPort, and the socket opened.
bool openTo(const char* target)
{
    char host[24];
    u32 i = 0;
    while (target[i] && target[i] != ':' && i < sizeof(host) - 1) {
        host[i] = target[i];
        ++i;
    }
    host[i] = '\0';
    u32 port = 0;
    for (u32 j = i + 1; target[i] == ':' && target[j] >= '0' && target[j] <= '9'; ++j)
        port = port * 10 + (u32)(target[j] - '0');
    if (ppw_resolve(host, &echoHost) != 0 || port == 0 || port > 65535) {
        enter(FAILED, "echo and cap must be a dotted address and a port, like 192.168.1.10:43200");
        return false;
    }
    echoPort = (uint16_t)port;
    if (ppw_sock_open(0) != 0) {
        enter(FAILED, "could not open the socket");
        return false;
    }
    return true;
}

void startEcho()
{
    char line[160];
    if (!openTo(cfg.echo))
        return;
    memset(&es, 0, sizeof(es));
    es.rttMin = 0xFFFFFFFF;
    lastTick = 0;
    sprintf(line, "S1 echo test: a datagram each frame to %s from port %u; a line each 30 s:", cfg.echo, ppw_sock_port());
    logLine(line);
    enter(ECHOING, "  frames slow(>20ms) worst-frame-ms worst-cost-us | sent got missing | rtt ms min/avg/max | where");
}

void echoStep()
{
    static unsigned char pkt[16] __attribute__((aligned(4))), in[64] __attribute__((aligned(4)));
    char line[200];
    u32 now = OSGetTick();
    if (lastTick) {
        u32 d = now - lastTick;
        ++es.frames;
        if (d > 20 * TICKS_PER_MS)
            ++es.slow;
        if (d > es.worstFrame)
            es.worstFrame = d;
    }
    lastTick = now;
    // Out: 'S' '1', the sequence number and the tick it left at.
    pkt[0] = 'S';
    pkt[1] = '1';
    memcpy(pkt + 4, &echoSeq, 4);
    memcpy(pkt + 8, &now, 4);
    if (ppw_fast_send(echoHost, echoPort, pkt, 12) == 0)
        ++es.sent;
    ++echoSeq;
    // In: every echo that is back.
    uint32_t h;
    uint16_t p;
    int n;
    while ((n = ppw_fast_recv(&h, &p, in, sizeof(in))) > 0) {
        if (n < 12 || in[0] != 'S' || in[1] != '1')
            continue;
        u32 sentAt;
        memcpy(&sentAt, in + 8, 4);
        u32 rtt = OSGetTick() - sentAt;
        ++es.received;
        es.rttSum += rtt / 61;  // about 1/1000 ms
        if (rtt < es.rttMin)
            es.rttMin = rtt;
        if (rtt > es.rttMax)
            es.rttMax = rtt;
    }
    u32 cost = OSGetTick() - now;
    if (cost > es.worstCost)
        es.worstCost = cost;
    bool match = inMatch();
    if (es.frames >= 1800) {
        PpwFastStats f;
        ppw_fast_stats(&f);
        u32 avg = es.received ? es.rttSum / es.received : 0;  // 1/1000 ms
        if (!es.received)
            es.rttMin = 0;
        sprintf(line, "  %u %u %u.%u %u | %u %u %d | %u.%u/%u.%u/%u.%u | %s (busy %u, send err %u, recv err %u, last %d)",
                es.frames, es.slow, es.worstFrame / TICKS_PER_MS, es.worstFrame % TICKS_PER_MS * 10 / TICKS_PER_MS,
                es.worstCost * 1000 / TICKS_PER_MS, es.sent, es.received, (int)(es.sent - es.received),
                es.rttMin / TICKS_PER_MS, es.rttMin % TICKS_PER_MS * 10 / TICKS_PER_MS, avg / 1000, avg % 1000 / 100,
                es.rttMax / TICKS_PER_MS, es.rttMax % TICKS_PER_MS * 10 / TICKS_PER_MS, match ? "match" : "menus",
                f.send_busy, f.send_errors, f.recv_errors, f.last_error);
        logLine(line);
        memset(&es, 0, sizeof(es));
        es.rttMin = 0xFFFFFFFF;
    }
    // The card is written outside matches only, at most once every 10 s.
    if (!match && ppw_time_ms() - lastLogWrite > 10000)
        writeLog();
}

// S3 build step 4: the link capacity test. A piece: 'K' 'C', the piece's index and the message's
// piece count, the message number (u32), then data up to the piece's size. A message is 6144 bytes
// of data, about what the host's barrier message is.
const u32 CAP_DATA = 6144, CAP_HDR = 8;
struct CapStats {
    u32 frames, slow, worstFrame, worstCost;
    u32 pieces, pieceSize, whole, partial, latMax, latSum;  // in: through the per-frame calls
    u32 holdPieces, holdWhole;                              // in: during the 1 s wait
    u32 outWhole, outLate, outFramesMax;                    // out
} cs;
u32 capFrame, inId, inMask, inCount, inFirst;
bool inOpen;
u32 outId, outIdx, outCount, outSize = 548, outStart;
bool outBusy;

u32 bits(u32 m) { u32 n = 0; for (; m; m &= m - 1) ++n; return n; }

// One piece in. Returns true when it completed its message.
bool capPiece(const unsigned char* in, int n, u32 now, u32* pieces, u32* whole)
{
    if (n < (int)CAP_HDR || in[0] != 'K' || in[1] != 'C' || in[3] == 0 || in[3] > 32 || in[2] >= in[3])
        return false;
    u32 id = (u32)in[4] << 24 | (u32)in[5] << 16 | (u32)in[6] << 8 | in[7];
    ++*pieces;
    if (in[2] + 1 < in[3])  // a full piece (the last one is shorter)
        cs.pieceSize = (u32)n;
    if (!inOpen || id != inId) {
        if (inOpen && bits(inMask) < inCount)
            ++cs.partial;
        inOpen = true;
        inId = id;
        inMask = 0;
        inCount = in[3];
        inFirst = now;
    }
    inMask |= 1u << in[2];
    if (bits(inMask) == inCount) {
        ++*whole;
        inOpen = false;
        return true;
    }
    return false;
}

void startCap()
{
    char line[200];
    if (!openTo(cfg.cap))
        return;
    memset(&cs, 0, sizeof(cs));
    lastTick = 0;
    sprintf(line, "S3 capacity test with %s from port %u: a 6 KB message 20 times a second each way; a line each 30 s:",
            cfg.cap, ppw_sock_port());
    logLine(line);
    enter(CAPACITY, "  frames slow worst-ms cost-us | in: pieces size whole partial assemble-ms avg/max | in 1 s wait: "
                    "pieces whole | out: whole skipped slowest-frames | where (fast stats)");
}

void capStep()
{
    static unsigned char in[1536] __attribute__((aligned(32))), pkt[1504] __attribute__((aligned(32)));
    char line[256];
    u32 now = OSGetTick();
    if (lastTick) {
        u32 d = now - lastTick;
        ++cs.frames;
        if (d > 20 * TICKS_PER_MS)
            ++cs.slow;
        if (d > cs.worstFrame)
            cs.worstFrame = d;
    }
    lastTick = now;
    ++capFrame;
    bool match = inMatch();
    uint32_t h;
    uint16_t p;
    int n;
    // In, once this frame.
    while ((n = ppw_fast_recv(&h, &p, in, sizeof(in))) > 0)
        if (capPiece(in, n, now, &cs.pieces, &cs.whole)) {
            u32 lat = OSGetTick() - inFirst;
            cs.latSum += lat / 61;
            if (lat > cs.latMax)
                cs.latMax = lat;
        }
    // Out: a new message every 3 frames (20 a second), in pieces of the size seen coming in; as many
    // pieces each frame as there are free send slots. A message still going out when the next is due
    // is finished, and the next one skipped ("late").
    if (capFrame % 3 == 0 && outBusy) {
        ++cs.outLate;
    } else if (capFrame % 3 == 0) {
        outBusy = true;
        outSize = cs.pieceSize >= 100 ? cs.pieceSize : 548;
        outCount = (CAP_DATA + outSize - CAP_HDR - 1) / (outSize - CAP_HDR);
        outIdx = 0;
        ++outId;
        outStart = capFrame;
    }
    while (outBusy && outIdx < outCount) {
        u32 len = outIdx + 1 < outCount ? outSize : CAP_HDR + CAP_DATA - (outCount - 1) * (outSize - CAP_HDR);
        pkt[0] = 'K';
        pkt[1] = 'C';
        pkt[2] = (unsigned char)outIdx;
        pkt[3] = (unsigned char)outCount;
        pkt[4] = (unsigned char)(outId >> 24);
        pkt[5] = (unsigned char)(outId >> 16);
        pkt[6] = (unsigned char)(outId >> 8);
        pkt[7] = (unsigned char)outId;
        if (ppw_fast_send(echoHost, echoPort, pkt, len) != 0)
            break;
        if (++outIdx == outCount) {
            outBusy = false;
            ++cs.outWhole;
            if (capFrame - outStart + 1 > cs.outFramesMax)
                cs.outFramesMax = capFrame - outStart + 1;
        }
    }
    u32 cost = OSGetTick() - now;
    if (cost > cs.worstCost)
        cs.worstCost = cost;
    // Once each 30 s, in the menus: 1 s that only receives, as a barrier wait would hold the game.
    if (!match && cs.frames == 900) {
        u32 t0 = OSGetTick();
        while (OSGetTick() - t0 < 1000 * TICKS_PER_MS)
            while ((n = ppw_fast_recv(&h, &p, in, sizeof(in))) > 0)
                capPiece(in, n, OSGetTick(), &cs.holdPieces, &cs.holdWhole);
        lastTick = OSGetTick();  // the wait is not a slow frame
    }
    if (cs.frames >= 1800) {
        PpwFastStats f;
        ppw_fast_stats(&f);
        u32 avg = cs.whole ? cs.latSum / cs.whole : 0;
        sprintf(line, "  %u %u %u.%u %u | in: %u %u %u %u %u.%u/%u.%u | wait: %u %u | out: %u %u %u | %s (busy %u, send err %u, recv err %u, last %d)",
                cs.frames, cs.slow, cs.worstFrame / TICKS_PER_MS, cs.worstFrame % TICKS_PER_MS * 10 / TICKS_PER_MS,
                cs.worstCost * 1000 / TICKS_PER_MS, cs.pieces, cs.pieceSize, cs.whole, cs.partial, avg / 1000,
                avg % 1000 / 100, cs.latMax / TICKS_PER_MS, cs.latMax % TICKS_PER_MS * 10 / TICKS_PER_MS,
                cs.holdPieces, cs.holdWhole, cs.outWhole, cs.outLate, cs.outFramesMax, match ? "match" : "menus",
                f.send_busy, f.send_errors, f.recv_errors, f.last_error);
        logLine(line);
        memset(&cs, 0, sizeof(cs));
    }
    if (!match && ppw_time_ms() - lastLogWrite > 10000)
        writeLog();
}

MmState lastMm = MM_IDLE;

void begin()
{
    char line[256];
    phaseSince = ppw_time_ms();
    const bool configured = readConfig();
    // PPOnline loaded (PPS1 linked /Project+/pf/ppwnet/PPOnlineMain.rel at boot): its menus replace
    // our session's glue, and PPS1 left it the hooks the glue needs, so no session, test or search
    // starts from the config. Its backend takes the config's
    // account (readConfig fills it in record mode too), starts the network when it is complete, and
    // searches when PPOnline's CSS asks (FIND_OPPONENT); the session on the released port is ours.
    if (ppoFind()) {
        cfg.session = cfg.play = false;
        PpoAccount a;
        memset(&a, 0, sizeof(a));
        memcpy(a.server, cfg.server, sizeof(cfg.server));
        a.port = (uint16_t)cfg.port;
        memcpy(a.uid, cfg.uid, sizeof(cfg.uid));
        memcpy(a.play_key, cfg.playKey, sizeof(cfg.playKey));
        memcpy(a.connect_code, cfg.connectCode, sizeof(cfg.connectCode));
        memcpy(a.display_name, cfg.displayName, sizeof(cfg.displayName));
        memcpy(a.app_version, cfg.appVersion, sizeof(cfg.appVersion));
        a.netcode = cfg.netcode;
        a.ranked = cfg.ranked ? 1 : 0;
        memcpy(a.accounts, cfg.accounts, sizeof(cfg.accounts));
        PpoEnv ops = {ppoSessionStart, ppoSessionStop, 0, 0, ppoUpdateLine, 0};
        // Chat: its module only when asked for and with an account.
        if (cfg.chat && cfg.server[0] && cfg.uid[0] && cfg.playKey[0])
            ops.chat = chatLoad(cfg.uid, cfg.slot);
        ppoStart(&a, &ops);
        phase = PPO;
        return;
    }
    if (!configured) {
        // Record mode: nothing is logged through ppw_log (its first line takes 68 KB of the Network
        // heap), the network is not started, and PPS1 records as v5 does.
        static const char text[] = "PPWNET 0.5.4: record mode (\"mode\": \"record\", or no session, test or account in "
                                   "/Project+/ppw_net.json): the network is not started; PPS1 records as v5 does\n";
        char path[64];
        OSReport("[PPWNET] %s", text);
        sprintf(path, "%sppw_net_log.txt", MOD_PATCH_DIR);
        void* f = FAFopen(path, "w");
        if (f) {
            FAFwrite(text, 1, sizeof(text) - 1, f);
            FAFclose(f);
        }
        phase = DONE;
        return;
    }
    // The Code Menu's defaults before any match: during one its Character Select lines hold the
    // character played in their default word (online_menu.cpp readCodeMenuDefaults 1609-1613)
    if (cfg.session && cfg.sc.lobby)
        lobbyReadDefaults();
    if (cfg.session)
        sprintf(line, "PPWNET 0.5.4: config read (Direct session as %s, peer %s, local port %u, delay %d (-1: auto)%s), starting the network",
                cfg.sc.host ? "host" : "joiner", cfg.sc.peer[0] ? cfg.sc.peer : "-", cfg.sc.localPort,
                cfg.sc.delay == DELAY_AUTO ? -1 : (int)cfg.sc.delay,
                cfg.sc.testInput ? ", generated test input" : "");
    else if (cfg.cap[0])
        sprintf(line, "PPWNET 0.5.4: config read (S3 capacity test with %s), starting the network", cfg.cap);
    else if (cfg.echo[0])
        sprintf(line, "PPWNET 0.5.4: config read (S1 echo test to %s), starting the network", cfg.echo);
    else
        sprintf(line, "PPWNET 0.5.4: config read (server %s:%u, %s), starting the network", cfg.server, cfg.port,
                cfg.connectCode[0] ? cfg.connectCode : cfg.uid);
    logLine(line);
    // The IOS the game runs on (OS globals: 0x80003140 the running IOS, 0x80003188 the one the
    // game asked for; high half the number, low half the revision).
    u32 iosNow = *(volatile u32*)0x80003140, iosWanted = *(volatile u32*)0x80003188;
    sprintf(line, "running on IOS%u r%u (the game asks for IOS%u r%u)", iosNow >> 16, iosNow & 0xFFFF,
            iosWanted >> 16, iosWanted & 0xFFFF);
    logLine(line);
    // Where the OS keeps MEM2's end and the IPC buffer (requests to IOS live there): OS globals
    // 0x80003118-0x80003134 (OpenRVL OSHardware.h). P+ writes 0xCC fill into 0x935F0000.
    volatile u32* g = (volatile u32*)0x80003118;
    sprintf(line, "OS globals 3118: %08x %08x %08x %08x %08x %08x %08x %08x", g[0], g[1], g[2], g[3], g[4], g[5],
            g[6], g[7]);
    logLine(line);
    // Brawl's heaps (g_HeapInfos 0x80494958: {name*, pool*, size, arena} x 0x47): where each is and
    // its largest free block (gfMemoryPool::getMaxFreeBlockSize 0x8002606C), to find memory no
    // heap holds between them and the arena's end above.
    {
        typedef u32 (*MaxFreeFn)(void*);
        struct Heap {
            const char* name;
            void* pool;
            u32 size, arena;
        };
        const Heap* h = (const Heap*)0x80494958;
        for (int i = 0; i < 0x47; ++i) {
            if (!h[i].pool)
                continue;
            u32 p = (u32)h[i].pool;
            u32 maxFree = (p >= 0x80000000 && p < 0x94000000) ? ((MaxFreeFn)0x8002606C)(h[i].pool) : 0;
            sprintf(line, "heap %2d %-20.20s %08x size %7x end %08x arena %u largest free %7x", i,
                    h[i].name ? h[i].name : "?", p, h[i].size, p + h[i].size, h[i].arena, maxFree);
            logLine(line);
        }
    }
    // Is P+'s 0xCC fill (LA variables, Source/Project+/Memory.asm, LA_region 0x935F0000) already in
    // the IPC buffer? Count 0xCCCCCCCC words per 4 KB page of it.
    {
        u32 start = g[6], end = g[7];
        if (start >= 0x90000000 && end <= 0x94000000 && start < end) {
            char* o = line;
            o += sprintf(o, "0xCC words per 4 KB in the IPC buffer:");
            for (u32 a = start; a < end && o < line + 220; a += 0x1000) {
                u32 n = 0;
                for (u32 b = a; b < a + 0x1000; b += 4)
                    if (*(volatile u32*)b == 0xCCCCCCCC)
                        n++;
                o += sprintf(o, " %u", n);
            }
            logLine(line);
        }
        // Where the LA code (lis r12,0x935F; ori r12,r12,0) sits now, if loaded.
        u32 found = 0;
        for (u32 a = 0x80001800; a < 0x81800000; a += 4)
            if (*(volatile u32*)a == 0x3D80935F && *(volatile u32*)(a + 4) == 0x618C0000) {
                found = a;
                break;
            }
        sprintf(line, "P+ LA code (lis r12,0x935F) at %08x", found);
        logLine(line);
    }
    if (ppw_net_init() != 0) {
        enter(FAILED, "could not start the network thread");
        return;
    }
    enter(NET_STARTING, "waiting for the network (DHCP can take a while)");
}

void hookStageFileLoad();

void step()
{
    char line[256];
    hookStageFileLoad();
    ppoStep();  // PPOnline's mailbox (nothing unless ppoStart ran)
    switch (phase) {
    case NO_CONFIG:
        begin();
        break;
    case NET_STARTING: {
        u32 before, after;
        ppw_wii_log(&before);
        int r = ppw_net_ready();
        ppw_wii_log(&after);
        if (after != before)
            writeLog();  // each start step is on the card before the next one runs
        int initRc, startRc, waited;
        uint32_t host;
        if (r > 0) {
            ppw_wii_net_status(&initRc, &startRc, &host, &waited);
            sprintf(line, "network started: NWC24 %d, SO start %d, address after %d ms more", initRc,
                    startRc, waited);
            logLine(line);
            if (cfg.session && !cfg.play) {
                char why[200];
                if (sessionStart(&cfg.sc, plugHost, why))
                    enter(SESSION, "Direct session started");
                else
                    enter(FAILED, why);
            } else if (cfg.cap[0])
                startCap();
            else if (cfg.echo[0])
                startEcho();
            else
                startSearch();
        } else if (r < 0) {
            ppw_wii_net_status(&initRc, &startRc, &host, &waited);
            sprintf(line, "the network did not come up: NWC24 %d, SO start %d, no address after %d ms "
                          "more (check the Wii's internet settings and connection test)", initRc, startRc, waited);
            enter(FAILED, line);
        } else if (ppw_time_ms() - phaseSince > 240000) {
            enter(FAILED, "the network was still starting after 240 s (the SO start never returned)");
        }
        break;
    }
    case SEARCHING: {
        MmState s = mm_poll();
        if (s != lastMm) {
            static const char* names[] = {"idle", "connecting to mm", "ticket sent", "queued",
                                          "matched, leaving mm", "matched", "error"};
            sprintf(line, "mm: %s", names[s]);
            logLine(line);
            writeLog();
            lastMm = s;
        }
        if (s == MM_ERROR) {
            sprintf(line, "mm error: %s", mm_error());
            enter(FAILED, line);
        } else if (s == MM_MATCHED) {
            const MmResult* r = mm_result();
            sprintf(line, "match %s, we are %s", r->match_id, r->is_host ? "host" : "not host");
            logLine(line);
            for (int i = 0; i < r->player_count; ++i) {
                sprintf(line, "  P%u %s %s at %s (LAN %s)%s", r->players[i].port, r->players[i].display_name,
                        r->players[i].connect_code, r->players[i].ip, r->players[i].ip_lan,
                        r->players[i].is_local ? " (us)" : "");
                logLine(line);
            }
            if (p2p_start(r) != 0) {
                sprintf(line, "p2p did not start: %s", p2p_error());
                enter(FAILED, line);
            } else {
                enter(CONNECTING, "connecting to the other player");
            }
        }
        break;
    }
    case CONNECTING: {
        P2pState s = p2p_poll();
        if (s == P2P_CONNECTED && cfg.play) {
            // As GameplayOnlineBackend::Start: free the punched port, then the session binds it again.
            sprintf(line, "P2P connected to %s after %u ms; releasing the port for the match", p2p_remote_address(0),
                    ppw_time_ms() - phaseSince);
            p2p_release();
            enter(RELEASING, line);
        } else if (s == P2P_CONNECTED) {
            sprintf(line, "P2P connected to %s after %u ms", p2p_remote_address(0), ppw_time_ms() - phaseSince);
            for (int i = 0; i < p2p_remote_count(); ++i)
                p2p_send(i, "pp-hello", 8);  // what Brawl Online's test client (mmclient --punch) waits for
            enter(CONNECTED, line);
        } else if (s == P2P_ERROR) {
            sprintf(line, "p2p error: %s", p2p_error());
            enter(FAILED, line);
        }
        break;
    }
    case CONNECTED: {
        // Hold test: keep the link 60 s, send a 4-byte tick each second, log the counts every 10 s.
        static u32 sent, nextTick, nextLog;
        P2pState s = p2p_poll();
        u32 held = ppw_time_ms() - phaseSince;
        if (held >= nextTick && s == P2P_CONNECTED) {
            p2p_send(0, &sent, 4);
            ++sent;
            nextTick += 1000;
        }
        if (held >= nextLog && held > 0) {
            sprintf(line, "holding %u s: sent %u, received %u, round trip %u ms", held / 1000, sent, p2p_received(),
                    p2p_rtt_ms(0));
            logLine(line);
            nextLog += 10000;
        }
        if (held > 60000) {
            sprintf(line, "kept the link 60 s (sent %u, received %u): test passed. Done.", sent, p2p_received());
            p2p_stop(0);
            enter(DONE, line);
        } else if (s != P2P_CONNECTED) {
            sprintf(line, "link closed after %u ms: %s", ppw_time_ms() - phaseSince, p2p_error());
            enter(DONE, line);
        }
        break;
    }
    case RELEASING: {
        P2pState s = p2p_poll();
        if (s != P2P_RELEASED)
            break;
        // The session with the player mm found: mm's isHost decides (P1), the peer at the address
        // its connection came from (match.connected), on the same local port.
        const MmResult* r = mm_result();
        uint32_t host;
        uint16_t port;
        if (p2p_remote_endpoint(0, &host, &port) != 0) {
            enter(FAILED, "the other player's address was lost");
            break;
        }
        char why[200];
        sprintf(line, "port released after %u ms; the match %s as %s, peer %u.%u.%u.%u:%u", ppw_time_ms() - phaseSince,
                r->match_id, r->is_host ? "host" : "joiner", host >> 24, host >> 16 & 255, host >> 8 & 255, host & 255,
                port);
        logLine(line);
        if (matchSession(r, host, port, cfg.sc.lobby, why))
            enter(SESSION, "session started");
        else
            enter(FAILED, why);
        break;
    }
    case ECHOING:
        echoStep();
        break;
    case CAPACITY:
        capStep();
        break;
    case SESSION: {
        sessionLoopTop();
        break;
    }
    case PPO:
        // the session PPOnline's search started (nothing before), and our network log on the card
        // outside matches, at most every 5 s, when it grew
        sessionLoopTop();
        {
            static u32 lastLen;
            u32 len;
            ppw_wii_log(&len);
            if (len != lastLen && !inMatch() && ppw_time_ms() - lastLogWrite > 5000) {
                writeLog();
                lastLen = len;
            }
        }
        break;
    default:
        break;
    }
}

// Session mode: from the config on, unless the network or the session failed to start (then PPS1
// records as v5 does again); under PPOnline while a session PPOnline's search started is live (its
// matches are the session's; PPS1 leaves every other match alone).
int sessionMode()
{
    if (phase == PPO) {
        const BoSession* s = sessionHandle();
        return s && s->phase < BO_PH_ENDED;
    }
    return cfg.session && phase != FAILED;
}
void stageCreate()
{
    if (phase == SESSION || phase == PPO)
        sessionStageCreate();
}
void poll()
{
    if (phase == SESSION || phase == PPO)
        sessionPoll();
}
// Right before P+ picks the stage's substage at the stage file's load (sora_melee 0x80949C20, as
// Brawl Online's OnStageFileLoad): the session's agreed one, where P+ would pick at random. P+'s
// StageFiles.asm branches from that instruction to its code, and the code handler writes that branch
// again every frame, so the hook goes on P+'s code's first instruction instead (`lhz r0,0x1A(r3)`,
// checked). With PPS1's hooks (PpwHost version 7); tried each step until P+'s branch is there.
const u32 STAGE_FILE_LOAD = 0x80949C20;
const u32 PP_STAGE_FILE_FIRST = 0xA003001A;
void onStageFileLoad(unsigned*)
{
    if (phase == SESSION || phase == PPO)
        sessionStageFileLoad();
}
u32 stageFileTries;
void hookStageFileLoad()
{
    if (stageFileTries > 3600 || !plugHost || plugHost->version < 7)
        return;
    ++stageFileTries;
    const u32 b = *(volatile u32*)STAGE_FILE_LOAD;
    if (b >> 26 != 18 || (b & 3))
        return;  // P+'s branch not written yet
    int off = (int)(b & 0x03FFFFFC);
    if (off & 0x02000000)
        off -= 0x04000000;
    const u32 at = STAGE_FILE_LOAD + (u32)off;
    stageFileTries = 3601;  // one look at P+'s code: hooked or left alone for this boot
    const bool ok = at >= 0x80000000 && at < 0x81800000 && *(volatile u32*)at == PP_STAGE_FILE_FIRST &&
                    plugHost->hookAt(at, onStageFileLoad);
    OSReport("[PPWNET] stage file load: %s P+'s code at %08x\n", ok ? "hooked" : "did not hook", at);
}
#ifdef PPS3_DEBUG
// ---- The timing probe (debug builds only). In each frame of a match, when the controller sample the
// frame uses was taken, how long the frame's work took, when the GPU finished drawing it and which
// retrace showed it. Four hooks through PPS1 (PpwHost version 7):
//   - the pad thread, right after PPS1's copy of the pads (its own hook at 0x8002BA84);
//   - the main loop's render call (0x80017404);
//   - the frame buffer's draw-sync callback (0x80023DD4, r3 the token: 0xFFE0 at the end of a frame's
//     draws, 0xF000 once the next frame's render start has copied the picture to the XFB);
//   - the frame buffer's VI callback (0x80023CA8, before the retrace's register flush), which shows a
//     copied picture: the slot after the one shown, when its copy is done (state 2).
// Which pass's picture each slot holds: set at 0xF000 (the render start's copy), or with low latency's
// early copies at the loop top (lowlat.h). The sample's age is taken where the session takes our input.
// The loop top is step() itself. Fixed-size counters only; the results go to the card after the match
// (/Project+/ppw_timing_<n>.txt, n the match's number since boot) and to OSReport.
typedef int (*IrqOffFn)();
typedef int (*IrqRestoreFn)(int level);
typedef void (*CacheFn)(void* at, u32 n);
typedef u32 (*HeapFreeFn)(int heap);
const IrqOffFn PR_IRQ_OFF = (IrqOffFn)0x801DCF10;          // OSDisableInterrupts
const IrqRestoreFn PR_IRQ_RESTORE = (IrqRestoreFn)0x801DCF38;  // OSRestoreInterrupts
const CacheFn PR_DC_FLUSH = (CacheFn)0x801D76E8;           // DCFlushRange
const CacheFn PR_IC_INVALIDATE = (CacheFn)0x801D77CC;      // ICInvalidateRange
const HeapFreeFn PR_HEAP_FREE = (HeapFreeFn)0x80024A34;    // gfHeapManager::getMaxFreeSize
const int PR_HEAP_SYRINGE = 0x3C;
// Each hook is a sy_core stub in the Syringe heap: none is added below this much free.
const u32 PR_SYRINGE_FLOOR = 1536;

const u32 PB = 35;  // buckets of 1 ms (e2e: 4 ms): 0-1, 1-2, ... 33-34, and 34 ms or more (e2e 136)
struct Hist {
    unsigned short b[PB];
    u32 n, sum, min, max;  // us
};
enum { H_AGE, H_PADPH, H_TOPPH, H_HOLD, H_WORK, H_GPU, H_READY, H_LOST, H_E2E, H_COPY, H_IDLE, H_COUNT };
const char* const HNAMES[H_COUNT] = {
    "age    pad copy -> the frame takes our input (the sample the frame plays)",
    "padph  retrace -> pad copy",
    "topph  retrace -> loop top",
    "hold   loop top -> loop top done (the session's wait)",
    "work   loop top done -> render call",
    "gpu    render call -> GPU done with the frame (FFE0; includes the render start's wait for a slot)",
    "ready  GPU done -> next retrace (the GPU's margin)",
    "lost   frame end (the next loop top) -> retrace that shows it",
    "e2e    pad copy -> retrace that shows it",
    "copy   render start's copy issued -> done (F000: the XFB copy and the GPU work queued before it)",
    "idle   render start's wait for a free slot (the frame buffer's own count)",
};
Hist hist[H_COUNT];
const u32 HWIDTH[H_COUNT] = {1, 1, 1, 1, 1, 1, 1, 1, 4, 1, 1};  // ms a bucket

struct Pass {
    u32 id, pad, top, rend, done, ready;  // ticks
    u32 vi;                               // retraces seen before its loop top
};
Pass ring[8];
u32 renderIds[8];  // the pass of each render, by render count
volatile u32 prArmed, prLastPad, prLastVi;
volatile u32 prRenders, prFfe0, prF000;
volatile u32 prSlotPass[4];  // the pass whose picture each XFB slot holds
u32 prPass, prRun, prMatch, prPadPasses, prVis, prOtherTok, prNoRegs, prShows, prShowMiss, prReplaced, prLateGpu;
u32 prLastWs, prLastRetrace, prSpan2, prTaken, prOnTime, prLater;
int prDelay = -1, prLead;
u32 prAt[4], prSyrBefore, prSyrAfter;
bool prTried;

void prAdd(int h, u32 ticks)
{
    Hist& x = hist[h];
    const u32 us = ticks / 243 * 4;
    u32 k = ticks / (TICKS_PER_MS * HWIDTH[h]);
    if (k >= PB)
        k = PB - 1;
    if (x.b[k] != 0xFFFF)
        ++x.b[k];
    if (!x.n || us < x.min)
        x.min = us;
    if (us > x.max)
        x.max = us;
    ++x.n;
    x.sum = x.sum + us < x.sum ? 0xFFFFFFFFu : x.sum + us;
}

Pass* prFind(u32 id)
{
    Pass* r = &ring[id & 7];
    return id && r->id == id ? r : 0;
}

void prOnPad(unsigned*)
{
    const u32 t = OSGetTick();
    if (prArmed) {
        ++prPadPasses;
        if (prLastVi)
            prAdd(H_PADPH, t - prLastVi);
    }
    prLastPad = t;
}

void prOnRender(unsigned*)
{
    if (!prArmed)
        return;
    const u32 t = OSGetTick();
    Pass* r = prFind(prPass);
    if (r) {
        r->rend = t;
        if (prRun)
            prAdd(H_WORK, t - prRun);
    }
    if (prRenders && prFfe0 < prRenders)
        ++prLateGpu;  // the previous frame's draws not done yet: the render start waits for them
    renderIds[prRenders & 7] = prPass;
    ++prRenders;
}

// Interrupt context (the PE token interrupt). Draw-sync tokens come in render order: the n-th 0xFFE0
// ends render n's draws; the n-th 0xF000 is render n's copy of render n-1's picture.
void prOnSync(unsigned* regs)
{
    if (!prArmed)
        return;
    const u32 t = OSGetTick();
    if (!regs) {
        ++prNoRegs;
        return;
    }
    const u32 token = regs[0] & 0xFFFF;
    if (token == 0xFFE0) {
        if (prFfe0 >= prRenders)
            return;  // from a render before the match's first
        Pass* r = prFind(renderIds[prFfe0 & 7]);
        ++prFfe0;
        if (r && !r->done) {
            r->done = t;
            if (r->rend)
                prAdd(H_GPU, t - r->rend);
        }
    } else if (token == 0xF000) {
        if (prF000 >= prRenders)
            return;
        const u32 n = prF000++;
        const unsigned char* fb = llFrameBuffer();
        if (fb)
            prAdd(H_COPY, t - *(const u32*)(fb + 0x44));
        // stock: the copy went to the slot sync just queued (+6); with early copies it was only the clear
        if (n && fb && !(llMode() & 2) && fb[6] < 4) {
            if (prSlotPass[fb[6]])
                ++prReplaced;  // copied over before it was shown
            prSlotPass[fb[6]] = renderIds[(n - 1) & 7];
        }
    } else {
        ++prOtherTok;
    }
}

void prOnCopy(unsigned slot)
{
    if (prArmed && slot < 4) {
        if (prSlotPass[slot])
            ++prReplaced;
        prSlotPass[slot] = prPass;  // the loop top's copy: the pass that just ended
    }
}

// Interrupt context (the VI retrace), before the callback's own work: the slot it is about to show.
void prOnRetrace(unsigned*)
{
    const u32 t = OSGetTick();
    if (prArmed) {
        ++prVis;
        for (u32 i = 0; i < 8; ++i) {
            Pass& r = ring[i];
            if (r.id && r.done && !r.ready) {
                r.ready = t;
                prAdd(H_READY, t - r.done);
            }
        }
        const unsigned char* fb = llFrameBuffer();
        const u32 n = fb ? fb[4] : 0;
        if (n >= 2 && n <= 4) {
            const u32 next = fb[5] == 0xF0 ? 0 : (fb[5] + 1u) % n;
            const u32 state = *(const u32*)(fb + 0xC + 8 * next);
            const u32 id = prSlotPass[next];
            if (state == 2 && id) {
                prSlotPass[next] = 0;
                Pass* r = prFind(id);
                const Pass* end = prFind(id + 1);
                if (r) {
                    ++prShows;
                    if (end) {
                        prAdd(H_LOST, t - end->top);
                        if (prVis == end->vi + 1)
                            ++prOnTime;  // the first retrace after the frame ended
                        else
                            ++prLater;
                    }
                    if (r->pad)
                        prAdd(H_E2E, t - r->pad);
                } else {
                    ++prShowMiss;
                }
            }
        }
    }
    prLastVi = t;
}

// The first candidate PPS1 hooks, with interrupts off until sy_core's stub and the patched word are
// written out of the data cache (sy_core flushes neither; a callback could run a half-made hook).
u32 prHook(const u32* at, u32 n, void (*fn)(unsigned*))
{
    for (u32 i = 0; i < n; ++i) {
        if (PR_HEAP_FREE(PR_HEAP_SYRINGE) < PR_SYRINGE_FLOOR)
            return 0;
        const u32 word = *(volatile u32*)at[i];
        const int level = PR_IRQ_OFF();
        const int ok = plugHost->hookAt(at[i], fn);
        if (ok) {
            const u32 b = *(volatile u32*)at[i];
            if ((b & 0xFC000003) == 0x48000000) {
                int off = (int)(b & 0x03FFFFFC);
                if (off & 0x02000000)
                    off -= 0x04000000;
                const u32 stub = at[i] + (u32)off;
                PR_DC_FLUSH((void*)stub, 13 * 4);
                PR_IC_INVALIDATE((void*)stub, 13 * 4);
            }
            PR_DC_FLUSH((void*)at[i], 4);
            PR_IC_INVALIDATE((void*)at[i], 4);
        }
        PR_IRQ_RESTORE(level);
        OSReport("[PROBE] %08x (was %08x): %s\n", at[i], word, ok ? "hooked" : "refused");
        if (ok)
            return at[i];
    }
    return 0;
}

void prInstall()
{
    prTried = true;
    if (!plugHost || plugHost->version < 7) {
        OSReport("[PROBE] no hooks: PPS1 older than API 7\n");
        return;
    }
    static const u32 PAD[2] = {0x8002BA88, 0x8002BA8C}, REND[2] = {0x80017404, 0x80017400},
                     SYNC[1] = {0x80023DD4}, VI[1] = {0x80023CA8};
    llCopyHook = prOnCopy;
    prSyrBefore = PR_HEAP_FREE(PR_HEAP_SYRINGE);
    prAt[0] = prHook(PAD, 2, prOnPad);
    prAt[1] = prHook(REND, 2, prOnRender);
    prAt[2] = prHook(SYNC, 1, prOnSync);
    prAt[3] = prHook(VI, 1, prOnRetrace);
    prSyrAfter = PR_HEAP_FREE(PR_HEAP_SYRINGE);
    OSReport("[PROBE] hooks pad %08x render %08x sync %08x retrace %08x; Syringe heap largest free %u -> %u\n",
             prAt[0], prAt[1], prAt[2], prAt[3], prSyrBefore, prSyrAfter);
}

void prLine(void* f, const char* text)
{
    OSReport("[PROBE] %s\n", text);
    if (f) {
        FAFwrite(text, 1, (u32)strlen(text), f);
        FAFwrite("\n", 1, 1, f);
    }
}

void prWrite()
{
    char path[64], line[600];
    sprintf(path, "%sppw_timing_%u.txt", MOD_PATCH_DIR, prMatch);
    void* f = FAFopen(path, "w");
    sprintf(line, "Peak+ timing probe, match %u since boot. %s", prMatch,
            prDelay >= 0 ? "" : "No online session (an offline match).");
    if (prDelay >= 0)
        sprintf(line + strlen(line), "Online: input delay %d, lead %d.", prDelay, prLead);
    prLine(f, line);
    sprintf(line, "hooks: pad %08x render %08x sync %08x retrace %08x; Syringe heap largest free %u -> %u", prAt[0],
            prAt[1], prAt[2], prAt[3], prSyrBefore, prSyrAfter);
    prLine(f, line);
    sprintf(line, "counts: loop passes %u, pad thread passes %u, retraces %u, renders %u, GPU done (FFE0) %u, copies "
                  "(F000) %u, other tokens %u, tokens unread %u, pictures shown %u, shown but unmatched %u, copied but "
                  "never shown %u, renders that found the last frame's draws unfinished %u, passes over two retraces %u",
            prPass, prPadPasses, prVis, prRenders, prFfe0, prF000, prOtherTok, prNoRegs, prShows, prShowMiss,
            prReplaced, prLateGpu, prSpan2);
    prLine(f, line);
    sprintf(line, "pictures shown at the first retrace after their frame ended %u, later %u (GPU done, gpu and ready "
                  "pair each FFE0 with a render by count: when FFE0 is under renders they drift)",
            prOnTime, prLater);
    prLine(f, line);
    sprintf(line, "low latency in use at the end: %u (0 off, 1 controller at the loop top, 2 early picture, 3 both)",
            llMode());
    prLine(f, line);
    prLine(f, "histograms: name, samples, average / min / max ms, then count per bucket, by its first ms (\"5:12\" = 12 "
              "samples from 5 to 6 ms; e2e's buckets are 4 ms; the last, \"34+\" or \"136+\", everything above)");
    for (int h = 0; h < H_COUNT; ++h) {
        const Hist& x = hist[h];
        const u32 avg = x.n ? x.sum / x.n : 0;
        char* o = line + sprintf(line, "%s: n %u, %u.%02u / %u.%02u / %u.%02u ms |", HNAMES[h], x.n, avg / 1000,
                                 avg % 1000 / 10, x.min / 1000, x.min % 1000 / 10, x.max / 1000, x.max % 1000 / 10);
        for (u32 i = 0; i < PB; ++i)
            if (x.b[i])
                o += sprintf(o, i == PB - 1 ? " %u+:%u" : " %u:%u", i * HWIDTH[h], x.b[i]);
        prLine(f, line);
    }
    if (f)
        FAFclose(f);
    sprintf(line, "timing probe: match %u written to %sppw_timing_%u.txt%s", prMatch, MOD_PATCH_DIR, prMatch,
            f ? "" : " (could not open it: OSReport only)");
    logLine(line);
}

// A match: scMelee, but not the online waiting room (PPOnline's training room while it searches).
const uint8_t* prRead(void*, uint32_t a, uint32_t n) { return okAddr(a) && okAddr(a + n - 1) ? (const uint8_t*)a : 0; }
bool prInMatch()
{
    if (!inMatch())
        return false;
    BoMem m;
    memset(&m, 0, sizeof(m));
    m.r.ptr = prRead;
    return !bo_waiting_room(&m);
}

// Every loop top, before anything else: the probe's start and end with the match scene, and the pass.
void prTop()
{
    if (!prTried)
        prInstall();
    const u32 t = OSGetTick();
    const bool match = prInMatch();
    if (match && !prArmed) {
        memset(hist, 0, sizeof(hist));
        memset(ring, 0, sizeof(ring));
        prPass = prRun = prPadPasses = prVis = prOtherTok = prNoRegs = prShows = prShowMiss = prReplaced = prLateGpu = 0;
        prRenders = prFfe0 = prF000 = 0;
        prLastWs = prLastRetrace = prSpan2 = prOnTime = prLater = 0;
        for (u32 i = 0; i < 4; ++i)
            prSlotPass[i] = 0;
        prDelay = -1;
        prLead = 0;
        ++prMatch;
        prArmed = 1;
    } else if (!match && prArmed) {
        prArmed = 0;
        prWrite();
    }
    if (!prArmed)
        return;
    const u32 id = ++prPass;
    Pass& r = ring[id & 7];
    r.id = 0;
    r.pad = prLastPad;
    r.top = t;
    r.rend = r.done = r.ready = 0;
    r.vi = prVis;
    r.id = id;
    prTaken = 0;
    if (prLastVi)
        prAdd(H_TOPPH, t - prLastVi);
    const u32 rc = llRetraces();
    if (prLastRetrace && rc - prLastRetrace >= 2)
        ++prSpan2;
    prLastRetrace = rc;
    const unsigned char* fb = llFrameBuffer();
    if (fb) {
        const u32 ws = *(const u32*)(fb + 0x5C);
        if (ws != prLastWs) {
            if (prLastWs)
                prAdd(H_IDLE, *(const u32*)(fb + 0x6C));
            prLastWs = ws;
        }
    }
    const BoSession* s = sessionHandle();
    if (s && s->phase == BO_PH_RUNNING) {
        prDelay = s->run.delay;
        prLead = s->run.adv_bias;
    }
}

// Loop top done (after the session's wait, if any): the frame's work starts.
void prTopDone()
{
    if (!prArmed)
        return;
    prRun = OSGetTick();
    Pass& r = ring[prPass & 7];
    prAdd(H_HOLD, prRun - r.top);
    if (!prTaken && r.pad)
        prAdd(H_AGE, r.top - r.pad);  // no session input this pass (offline): the loop top's sample
}
}  // namespace

// The session takes our input (giveLocalInput): the sample this frame plays.
void probeTake()
{
    if (!prArmed || prTaken)
        return;
    const u32 t = OSGetTick();
    Pass& r = ring[prPass & 7];
    r.pad = prLastPad;
    prTaken = 1;
    if (prLastPad)
        prAdd(H_AGE, t - prLastPad);
}
namespace {

#endif
// Each pass of the main loop: low latency on while the session's match runs (and optionally offline
// matches when "lowLatencyOffline": true), then step().
void mainStep()
{
    const BoSession* s = phase == SESSION || phase == PPO ? sessionHandle() : 0;
    const bool onlineRunning = s && s->phase == BO_PH_RUNNING;
    const bool offlineRunning = !onlineRunning && cfg.lowLatOffline && inMatch();
    llLoopTop(onlineRunning || offlineRunning);
    if (offlineRunning)
        llPadPass();
#ifdef PPS3_DEBUG
    prTop();
    step();
    prTopDone();
#else
    step();
#endif
}
void matchEnded()
{
    if (phase == SESSION || phase == PPO)
        sessionMatchEnded();
}

// The network for online play (PpwMain::netState; PPS1's boot confirmation waits for it).
int netState()
{
    if (!(cfg.server[0] && cfg.uid[0] && cfg.playKey[0]))
        return -1;  // no account: ppo_serve never starts the network
    return ppw_wii_net_state();
}

const PpwMain API = {PPW_API_MAGIC, PPW_API_VERSION, mainStep, sessionMode, stageCreate, sessionPhase, sessionPads,
                     sessionMatchInfo, sessionHolds, poll, matchEnded, sessionVsSetup, sessionVsSetupDone,
                     sessionPadLayout, netState};

}  // namespace

extern "C" {
// host: the plugin's services (0 from the old standalone loader).
const PpwMain* _prolog(const PpwHost* h)
{
    plugHost = h && h->magic == PPW_API_MAGIC ? h : 0;
    return &API;
}
void _epilog() {}
void _unresolved() {}
}
