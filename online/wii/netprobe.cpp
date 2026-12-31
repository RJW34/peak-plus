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
#include "rollback_sound.h"
#include "snapshot.h"
// Debug builds: matches that play themselves, and in the rollback test build (PPS3_RBT) the self-test; not
// with the census (PPS3_CENSUS), which leaves no room.
#if defined(PPS3_DEBUG) && !defined(PPS3_CENSUS)
#define PPS3_AUTOPLAY
#ifdef PPS3_RBT
#define PPS3_SELFTEST
#endif
#endif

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
#ifdef PPS3_TESTLINK
    char echo[40];
    char cap[40];
#endif
#if defined(PPS3_TESTLINK) || defined(PPS3_DEBUG)
    bool record;   // "mode": "record"
#endif
    bool session;  // "role": "host" / "joiner", or "play" through mm
    bool play;     // "play": true: play the match mm finds (the session on the P2P port), not a link test
    bool ranked;   // "ranked" (default true): PPOnline may search Ranked
    bool chat;     // "chat" (default true) and no "disableChat": true (Brawl Online's Disable Chat, copied by the
                   // installer): the chat module (PPWCHAT.rel, chat_load.cpp)
    bool lowLatOffline;  // "lowLatencyOffline" (default false): run lowLatency in offline matches too
    char accounts[96];  // "accounts": the accounts server for Ranked's reports (default BO's with BO's mm)
    SessionConfig sc;
#ifdef PPS3_DEBUG
    bool timing;  // "timing" (default false): the timing probe's extra measurements in offline matches
    bool rollbackTest;  // "rollbackTest" (default false): the rollback self-test in offline matches
    u32 autoPlay;       // "autoPlay" (default 0): matches the game plays by itself
    u32 autoSecs;       // "autoPlaySeconds" (default 0, no limit): each of them is quit after this long
    u32 autoSeed;       // "autoPlaySeed": other fighters and other random input
#endif
} cfg;
const PpwHost* plugHost;
#if defined(PPS3_AUTOPLAY) && defined(PPS3_NOPPO)
// A Wii that plays by itself: the module in the chat's place takes it home (selfplay_wii.cpp), which the
// menus' backend loads and calls in a build that has it.
#define PPS3_PLAYER
const PpwChat* player;
#endif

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
    char text[2048] __attribute__((aligned(32)));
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
#ifdef PPS3_TESTLINK
    str(obj, "echo", cfg.echo, sizeof(cfg.echo));
    str(obj, "cap", cfg.cap, sizeof(cfg.cap));
#endif
#if defined(PPS3_TESTLINK) || defined(PPS3_DEBUG)
    cfg.record = strcmp(mode, "record") == 0;
#endif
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
    cfg.sc.testLatencyMs = cfg.sc.testJitterMs = cfg.sc.testLossPct = cfg.sc.testFighter = cfg.sc.testQuitFrame = 0;
    cfg.sc.testStage = cfg.sc.testWalkFrame = cfg.sc.testNoStep = 0;
    cfg.sc.testQuitGames = 0xFFFFFFFF;
    cfg.sc.testRunback = false;
    cfg.sc.testPauseFrame = 0;
    cfg.sc.testPauseFrames = 300;
    cfg.sc.rollback = 0;
    if (json_get(obj, "rollback", &v) == 0 && (json_u32(v, &cfg.sc.rollback) != 0 || cfg.sc.rollback > 7))
        cfg.sc.rollback = 0;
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
#if defined(PPS3_DEBUG) || defined(PPS3_TESTLINK)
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
#endif
#ifdef PPS3_DEBUG
    if (json_get(obj, "testFighter", &v) == 0)
        json_u32(v, &cfg.sc.testFighter);
    {
        int on = 0;
        if (json_get(obj, "timing", &v) == 0)
            json_bool(v, &on);
        cfg.timing = on != 0;
        on = 0;
        if (json_get(obj, "rollbackTest", &v) == 0)
            json_bool(v, &on);
        cfg.rollbackTest = on != 0;
#ifdef PPS3_AUTOPLAY
        cfg.autoPlay = cfg.autoSecs = cfg.autoSeed = 0;
        if (json_get(obj, "autoPlay", &v) == 0)
            json_u32(v, &cfg.autoPlay);
        if (json_get(obj, "autoPlaySeconds", &v) == 0)
            json_u32(v, &cfg.autoSecs);
        if (json_get(obj, "autoPlaySeed", &v) == 0)
            json_u32(v, &cfg.autoSeed);
        cfg.sc.testQuitFrame = cfg.autoPlay ? cfg.autoSecs * 60 : 0;
#endif
    }
#endif
#if defined(PPS3_DEBUG) || defined(PPS3_TESTLINK)
    if (json_get(obj, "testLatencyMs", &v) == 0)
        json_u32(v, &cfg.sc.testLatencyMs);
    if (cfg.sc.testLatencyMs > 500)
        cfg.sc.testLatencyMs = 500;
    if (json_get(obj, "testJitterMs", &v) == 0)
        json_u32(v, &cfg.sc.testJitterMs);
    if (json_get(obj, "testLossPct", &v) == 0)
        json_u32(v, &cfg.sc.testLossPct);
    cfg.sc.testSpikeEveryMs = 2000;
    if (json_get(obj, "testSpikeEveryMs", &v) == 0)
        json_u32(v, &cfg.sc.testSpikeEveryMs);
    cfg.sc.testSpikeMs = 0;
    if (json_get(obj, "testSpikeMs", &v) == 0)
        json_u32(v, &cfg.sc.testSpikeMs);
    cfg.sc.testLinkGames = 0xFFFFFFFF;
    if (json_get(obj, "testLinkGames", &v) == 0)
        json_u32(v, &cfg.sc.testLinkGames);
    cfg.sc.testRollbackGames = 0xFFFFFFFF;
    if (json_get(obj, "testRollbackGames", &v) == 0)
        json_u32(v, &cfg.sc.testRollbackGames);
    if (json_get(obj, "testStage", &v) == 0)
        json_u32(v, &cfg.sc.testStage);
    if (json_get(obj, "testQuitFrame", &v) == 0)
        json_u32(v, &cfg.sc.testQuitFrame);
    cfg.sc.testDesyncFrame = 0;
    if (json_get(obj, "testDesyncFrame", &v) == 0)
        json_u32(v, &cfg.sc.testDesyncFrame);
    if (json_get(obj, "testNoStep", &v) == 0)
        json_u32(v, &cfg.sc.testNoStep);
    if (json_get(obj, "testWalkFrame", &v) == 0)
        json_u32(v, &cfg.sc.testWalkFrame);
    if (json_get(obj, "testQuitGames", &v) == 0)
        json_u32(v, &cfg.sc.testQuitGames);
    int runback = 0;
    if (json_get(obj, "testRunback", &v) == 0)
        json_bool(v, &runback);
    cfg.sc.testRunback = runback != 0;
    if (json_get(obj, "testPauseFrame", &v) == 0)
        json_u32(v, &cfg.sc.testPauseFrame);
    if (json_get(obj, "testPauseFrames", &v) == 0)
        json_u32(v, &cfg.sc.testPauseFrames);
    static bool netPadded;  // "testNetPad": this much of the Network heap is gone, as a Dolphin has 384 KB more of it than a Wii
    u32 pad = 0;
    if (!netPadded && json_get(obj, "testNetPad", &v) == 0 && json_u32(v, &pad) == 0 && pad) {
        netPadded = true;
        ((void* (*)(int, u32))0x800249E4)(6, pad);
    }
    if (json_get(obj, "testLateHeaps", &v) == 0)
        json_u32(v, &cfg.sc.testLateHeaps);
    if (json_get(obj, "testShiftMs", &v) == 0)
        json_u32(v, &cfg.sc.testShiftMs);
    if (json_get(obj, "testNoAlignGames", &v) == 0)
        json_u32(v, &cfg.sc.testNoAlignGames);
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
        char man[1536];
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
#if defined(PPS3_TESTLINK) || defined(PPS3_DEBUG)
    if (cfg.record)
        return false;
#endif
#ifdef PPS3_TESTLINK
    return cfg.session || cfg.echo[0] || cfg.cap[0] || (cfg.server[0] && cfg.uid[0] && cfg.playKey[0]);
#else
    return cfg.session || (cfg.server[0] && cfg.uid[0] && cfg.playKey[0]);
#endif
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
[[gnu::unused]] const u32 TICKS_PER_MS = 60750;  // 243 MHz bus / 4
#ifdef PPS3_TESTLINK
uint32_t echoHost;
uint16_t echoPort;
struct EchoStats {
    u32 frames, slow, worstFrame, worstCost, sent, received, rttMin, rttMax, rttSum, late;
} es;
u32 lastTick, echoSeq;
#endif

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

#ifdef PPS3_TESTLINK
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
#endif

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
#ifndef PPS3_NOPPO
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
#ifdef PPS3_TESTLINK
        strncpy(a.direct_target, cfg.target, sizeof(a.direct_target) - 1);
#endif
        PpoEnv ops = {ppoSessionStart, ppoSessionStop, 0, 0, ppoUpdateLine, 0};
        // Chat: its module only when asked for and with an account.
        if (cfg.chat && cfg.server[0] && cfg.uid[0] && cfg.playKey[0])
            ops.chat = chatLoad(cfg.uid, cfg.slot);
        ppoStart(&a, &ops);
        phase = PPO;
        return;
    }
#endif
#ifdef PPS3_PLAYER
    if (cfg.autoPlay && cfg.chat)
        player = chatLoad(cfg.uid, cfg.slot);
#endif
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
#ifdef PPS3_TESTLINK
    else if (cfg.cap[0])
        sprintf(line, "PPWNET 0.5.4: config read (S3 capacity test with %s), starting the network", cfg.cap);
    else if (cfg.echo[0])
        sprintf(line, "PPWNET 0.5.4: config read (S1 echo test to %s), starting the network", cfg.echo);
#endif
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
#if defined(PPS3_TESTLINK) || defined(PPS3_DEBUG)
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
#endif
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
#ifndef PPS3_NOPPO
    ppoStep();  // PPOnline's mailbox (nothing unless ppoStart ran)
#endif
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
            }
#ifdef PPS3_TESTLINK
            else if (cfg.cap[0])
                startCap();
            else if (cfg.echo[0])
                startEcho();
#endif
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
#if defined(PPS3_TESTLINK) || defined(PPS3_DEBUG)
        } else if (s == P2P_CONNECTED) {
            sprintf(line, "P2P connected to %s after %u ms", p2p_remote_address(0), ppw_time_ms() - phaseSince);
            for (int i = 0; i < p2p_remote_count(); ++i)
                p2p_send(i, "pp-hello", 8);  // what Brawl Online's test client (mmclient --punch) waits for
            enter(CONNECTED, line);
#endif
        } else if (s == P2P_ERROR) {
            sprintf(line, "p2p error: %s", p2p_error());
            enter(FAILED, line);
        }
        break;
    }
#if defined(PPS3_TESTLINK) || defined(PPS3_DEBUG)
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
#endif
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
#ifdef PPS3_TESTLINK
    case ECHOING:
        echoStep();
        break;
    case CAPACITY:
        capStep();
        break;
#endif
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
// PpwHost::hookAt with the hook written out of the data cache, interrupts off until it is: sy_core writes
// the patched word and its stub through the data cache and flushes neither, so code running hot (a hook
// put in mid-match) can jump to a stub whose instructions are not in memory yet. A Wii then runs
// whatever was there before; Dolphin keeps its caches coherent and never shows it.
int hookSafe(u32 at, void (*fn)(unsigned*))
{
    typedef int (*IrqOff)();
    typedef void (*IrqOn)(int);
    typedef void (*Cache)(void*, u32);
    const Cache dcFlush = (Cache)0x801D76E8, icInvalidate = (Cache)0x801D77CC;  // DCFlushRange, ICInvalidateRange
    const int level = ((IrqOff)0x801DCF10)();                                     // OSDisableInterrupts
    const int ok = plugHost->hookAt(at, fn);
    if (ok) {
        const u32 b = *(volatile u32*)at;
        if ((b & 0xFC000003) == 0x48000000) {  // to sy_core's stub: the original instruction and 12 more
            int off = (int)(b & 0x03FFFFFC);
            if (off & 0x02000000)
                off -= 0x04000000;
            dcFlush((void*)(at + (u32)off), 13 * 4);
            icInvalidate((void*)(at + (u32)off), 13 * 4);
        }
        dcFlush((void*)at, 4);
        icInvalidate((void*)at, 4);
    }
    ((IrqOn)0x801DCF38)(level);  // OSRestoreInterrupts
    return ok;
}

const u32 STAGE_FILE_LOAD = 0x80949C20;
const u32 PP_STAGE_FILE_FIRST = 0xA003001A;
void onStageFileLoad(unsigned*)
{
    if (phase == SESSION || phase == PPO)
        sessionStageFileLoad();
}
u32 stageFileTries;
// A costume's temporary memory. P+ unpacks each one through a block of the Network heap, where this module lives;
// PPS1 (pps1_scratchAlloc) takes FighterTechqniq or StageResoruce for one that does not fit. In a match, when Zelda
// and Sheik change, a big assist trophy and a big stage can have filled both, and the game crashed. Then it is the
// heap of fighter 4 or 3, empty in a 1v1. Here and not in PPS1, so that an update brings it.
// Right before the block's alloc in fn_800158D8: r3 the pool, r4 the size.
const u32 COSTUME_ALLOC = 0x80015CB8;
const u32 COSTUME_WAS = 0x38A00020;  // li r5,0x20
bool costumeTried;
void onCostumeAlloc(unsigned* regs)
{
    typedef void* (*GetHeap)(int heap);
    typedef u32 (*MaxFree)(void* pool);
    const GetHeap getHeap = (GetHeap)0x800249CC;
    const MaxFree maxFree = (MaxFree)0x8002606C;  // gfMemoryPool::getMaxFreeBlockSize
    static const int ids[] = {6, 0x1F /* FighterTechqniq */, 0x11 /* StageResoruce */, 0x15, 0x14 /* Fighter4, 3 */};
    if (!regs || (void*)regs[0] != getHeap(ids[0]))
        return;
    for (u32 i = cfg.sc.testLateHeaps ? 3 : 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
        void* pool = getHeap(ids[i]);
        if (!pool || maxFree(pool) < regs[1] + 0x40)
            continue;
        if (i > 2) {  // (the ones before it: PPS1 finds them itself)
            regs[0] = (u32)pool;
            OSReport("[PPWNET] costume memory: %u bytes from an empty fighter's heap\n", regs[1]);
        }
        return;
    }
}
void hookStageFileLoad()
{
    if (!costumeTried && plugHost && plugHost->version >= 7) {
        costumeTried = true;
        const bool ok = *(volatile u32*)COSTUME_ALLOC == COSTUME_WAS && hookSafe(COSTUME_ALLOC, onCostumeAlloc);
        OSReport("[PPWNET] costume memory: %s\n", ok ? "hooked" : "did not hook");
    }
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
                    hookSafe(at, onStageFileLoad);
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
// A fifth hook, where the main loop's two render paths have met again (0x80017470, after the OSGetTick
// call at 0x8001746C that both reach), times the render itself: with the loop top done -> render call,
// it gives a frame's CPU work.
// With "timing": true in ppw_net.json, offline matches also measure what rolling back would cost (never
// in an online match):
//   - one pass in 60 runs hidden: its scene layers, their screen copies and the shadow pass are switched
//     off for that pass only (the way a PC re-runs frames nobody sees) and its work is timed apart;
//   - one pass in 600 hashes every 4 KB page of the game state a rollback restores, before its logic, at
//     its render call and at the next loop top, and counts the pages that changed (the game pauses for
//     the hashing: that pass and the 32 after it are left out of the histograms);
//   - right after each of those, the changed pages are copied into the fighter 3 and 4 heaps and from
//     there into scratch, timed per page, then the blocks are freed. The game's memory is only read.
//   - the CPU's own counters (cycles, instructions completed, cycles in L1 load misses, L1 data cache
//     misses) over each drawn pass's logic, which gives Broadway's real instructions per cycle for Brawl.
// The free room of the heaps a 1v1 leaves unused is noted once per match.
typedef int (*IrqOffFn)();
typedef int (*IrqRestoreFn)(int level);
typedef u32 (*HeapFreeFn)(int heap);
typedef void* (*HeapAllocFn)(int heap, u32 size);
typedef void (*HeapReleaseFn)(void* p);
#ifdef PPS3_AUTOPLAY
const IrqOffFn PR_IRQ_OFF = (IrqOffFn)0x801DCF10;          // OSDisableInterrupts
const IrqRestoreFn PR_IRQ_RESTORE = (IrqRestoreFn)0x801DCF38;  // OSRestoreInterrupts
#endif
const HeapFreeFn PR_HEAP_FREE = (HeapFreeFn)0x80024A34;    // gfHeapManager::getMaxFreeSize
#ifdef PPS3_CENSUS
const HeapAllocFn PR_ALLOC = (HeapAllocFn)0x800249E4;      // gfHeapManager::alloc(HeapType, u32)
const HeapReleaseFn PR_RELEASE = (HeapReleaseFn)0x80024A4C;  // gfHeapManager::free
const int PR_HEAP_NETWORK = 6;
#endif
const int PR_HEAP_SYRINGE = 0x3C;
// Each hook is a sy_core stub in the Syringe heap: none is added below this much free.
const u32 PR_SYRINGE_FLOOR = 1536;

const u32 PB = 35;  // buckets of 1 ms (e2e: 4 ms): 0-1, 1-2, ... 33-34, and 34 ms or more (e2e 136)
struct Hist {
    unsigned short b[PB];
    u32 n, sum, min, max;  // us
};
enum {
    H_AGE, H_PADPH, H_TOPPH, H_HOLD, H_WORK, H_GPU, H_READY, H_LOST, H_E2E, H_COPY, H_IDLE,
    H_REND, H_TAIL, H_HWORK, H_HREND, H_AWORK, H_AREND, H_COUNT
};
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
    "rend   render call -> render return (the render's CPU work, with its start's wait for a slot)",
    "tail   render return -> GPU done (FFE0)",
    "hwork  hidden pass: loop top done -> render call",
    "hrend  hidden pass: render call -> render return",
    "awork  the pass after a hidden one: loop top done -> render call",
    "arend  the pass after a hidden one: render call -> render return",
};
Hist hist[H_COUNT];
const u32 HWIDTH[H_COUNT] = {1, 1, 1, 1, 1, 1, 1, 1, 4, 1, 1, 1, 1, 1, 1, 1, 1};  // ms a bucket

// A pass's CPU work, finer: loop top done -> render call plus render call -> render return, less the
// render start's wait for a slot. Drawn passes and hidden ones apart.
const u32 FB = 81;  // buckets of 0.25 ms: 0-0.25, ... 19.75-20, and 20 ms or more
struct Fine {
    unsigned short b[FB];
    u32 n, sum;  // us
};
Fine fineDrawn, fineHidden;

struct Pass {
    u32 id, pad, top, rend, done, ready;  // ticks
    u32 vi;                               // retraces seen before its loop top
    u32 work, fin, ws;                    // work ticks; render return; the frame buffer's wait count at the render call
    u32 kind;                             // 0 drawn, 1 hidden, 2 the pass after a hidden one
};
Pass ring[8];
u32 renderIds[8];  // the pass of each render, by render count
volatile u32 prArmed, prLastPad, prLastVi;
volatile u32 prRenders, prFfe0, prF000;
volatile u32 prSlotPass[4];  // the pass whose picture each XFB slot holds
u32 prPass, prRun, prMatch, prPadPasses, prVis, prOtherTok, prNoRegs, prShows, prShowMiss, prReplaced, prLateGpu;
u32 prDrawn;  // the last pass that drew a picture
u32 prLastWs, prLastRetrace, prSpan2, prTaken, prOnTime, prLater;
int prDelay = -1, prLead;
u32 prAt[5], prSyrBefore, prSyrAfter;
bool prTried;
u32 prQuietTo;      // passes up to this one are left out of the histograms (a page census paused them)
u32 prAfterHidden;  // the pass after a hidden one
u32 prOnline;       // this match had an online session: no hidden passes, census or copies
u32 prHidden;       // hidden passes this match

#ifdef PPS3_CENSUS
// The CPU's performance counters, with the SDK's event codes (PPCArch.h): PMC1 processor cycles, PMC2
// instructions completed (MMCR0), PMC3 cycles spent in L1 load misses, PMC4 L1 data cache misses (MMCR1).
const u32 PM_MMCR0 = 0x40 | 0x02, PM_MMCR1 = 0x78000000 | 0x07C00000;
u32 pmAt[4], pmSum[4], pmTicks, pmPasses, pmOld0, pmOld1;  // sums in 64ths
bool pmOn;
inline void pmRead(u32* v)
{
    asm volatile("mfspr %0,953; mfspr %1,954; mfspr %2,957; mfspr %3,958"
                 : "=r"(v[0]), "=r"(v[1]), "=r"(v[2]), "=r"(v[3]));
}
// Counting from zero for the match; what the registers held is put back after it.
void pmStart()
{
    asm volatile("mfspr %0,952; mfspr %1,956" : "=r"(pmOld0), "=r"(pmOld1));
    asm volatile("mtspr 952,%0; mtspr 956,%0; mtspr 953,%0; mtspr 954,%0; mtspr 957,%0; mtspr 958,%0" ::"r"(0));
    asm volatile("mtspr 956,%0; mtspr 952,%1" ::"r"(PM_MMCR1), "r"(PM_MMCR0));
    memset(pmSum, 0, sizeof(pmSum));
    pmTicks = pmPasses = 0;
    pmOn = true;
}
void pmStop()
{
    if (pmOn)
        asm volatile("mtspr 952,%0; mtspr 956,%1" ::"r"(pmOld0), "r"(pmOld1));
    pmOn = false;
}
#else
inline void pmStart() {}
inline void pmStop() {}
#endif

void prAdd(int h, u32 ticks)
{
    if (prPass <= prQuietTo)
        return;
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

void fineAdd(Fine& x, u32 ticks)
{
    const u32 k = ticks >= 20 * TICKS_PER_MS ? FB - 1 : ticks * 4 / TICKS_PER_MS;
    if (x.b[k] != 0xFFFF)
        ++x.b[k];
    ++x.n;
    x.sum += ticks / 243 * 4;
}

// The first quarter-ms bucket edge at or above `permille` of the samples, in hundredths of a ms.
u32 finePct(const Fine& x, u32 permille)
{
    u32 seen = 0;
    for (u32 k = 0; k < FB; ++k) {
        seen += x.b[k];
        if (seen * 1000 >= x.n * permille)
            return (k + 1) * 25;
    }
    return FB * 25;
}

Pass* prFind(u32 id)
{
    Pass* r = &ring[id & 7];
    return id && r->id == id ? r : 0;
}

#ifdef PPS3_AUTOPLAY
namespace autoplay {
void onPad();
void top();
}
#endif
#ifdef PPS3_SELFTEST
namespace rbt {
void onPad();
bool onRender();  // true: a pass without a draw, which the probe leaves out
bool onDone();
}
#endif
void prOnPad(unsigned*)
{
#ifdef PPS3_AUTOPLAY
    autoplay::onPad();
#endif
#ifdef PPS3_SELFTEST
    rbt::onPad();
#endif
    const u32 t = OSGetTick();
    if (prArmed) {
        ++prPadPasses;
        if (prLastVi)
            prAdd(H_PADPH, t - prLastVi);
    }
    prLastPad = t;
}

#ifdef PPS3_CENSUS
void cenRender();
#endif

void prOnRender(unsigned* regs)
{
    if (!prArmed)
        return;
    u32 t = OSGetTick();
#ifdef PPS3_SELFTEST
    if (rbt::onRender())
        return;
    prRun += OSGetTick() - t;  // the test's own time here is not the frame's
    t = OSGetTick();
#else
    if (snapOn())
        snapDraw(false);
#endif
    Pass* r = prFind(prPass);
    if (r) {
        r->rend = t;
        if (prRun) {
            r->work = t - prRun;
            prAdd(r->kind == 1 ? H_HWORK : r->kind == 2 ? H_AWORK : H_WORK, r->work);
#ifdef PPS3_CENSUS
            if (pmOn && !prOnline && r->kind == 0 && prPass > prQuietTo) {
                u32 v[4];
                pmRead(v);
                for (u32 i = 0; i < 4; ++i)
                    pmSum[i] += (v[i] - pmAt[i] + 32) >> 6;
                pmTicks += (r->work + 32) >> 6;
                ++pmPasses;
            }
#endif
        }
        const unsigned char* fb = llFrameBuffer();
        r->ws = fb ? *(const u32*)(fb + 0x5C) : 0;
    }
#ifdef PPS3_CENSUS
    cenRender();
#endif
    if (prRenders && prFfe0 < prRenders)
        ++prLateGpu;  // the previous frame's draws not done yet: the render start waits for them
    renderIds[prRenders & 7] = prDrawn = prPass;
    ++prRenders;
}

// Where the two render paths meet again: the render is done on the CPU's side.
void prOnRenderDone(unsigned*)
{
    if (!prArmed)
        return;
    const u32 t = OSGetTick();
#ifdef PPS3_SELFTEST
    if (rbt::onDone())
        return;
#else
    if (snapOn())
        snapDraw(true);
#endif
    Pass* r = prFind(prPass);
    if (!r || !r->rend || r->fin)
        return;
    r->fin = t;
    const u32 rend = t - r->rend;
    prAdd(r->kind == 1 ? H_HREND : r->kind == 2 ? H_AREND : H_REND, rend);
    if (!r->work || r->kind == 2 || prPass <= prQuietTo)
        return;
    const unsigned char* fb = llFrameBuffer();
    const u32 wait = fb && *(const u32*)(fb + 0x5C) != r->ws ? *(const u32*)(fb + 0x6C) : 0;
    fineAdd(r->kind == 1 ? fineHidden : fineDrawn, r->work + (rend > wait ? rend - wait : 0));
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
            if (r->fin && r->kind != 1)
                prAdd(H_TAIL, t - r->fin);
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
        prF000 = prRenders;  // (a paced match's renders have no copy of their own)
        prSlotPass[slot] = prDrawn;  // the loop top's copy, or one in the session's wait after it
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
        const int ok = hookSafe(at[i], fn);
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
    // (the render call's own words are lowlat.cpp's, for the passes without a draw)
    static const u32 PAD[2] = {0x8002BA88, 0x8002BA8C}, REND[2] = {0x800173FC, 0x800173F4},
                     SYNC[1] = {0x80023DD4}, VI[1] = {0x80023CA8}, DONE[1] = {0x80017470};
    llCopyHook = prOnCopy;
    prSyrBefore = PR_HEAP_FREE(PR_HEAP_SYRINGE);
    prAt[0] = prHook(PAD, 2, prOnPad);
    prAt[1] = prHook(REND, 2, prOnRender);
    prAt[2] = prHook(SYNC, 1, prOnSync);
    prAt[3] = prHook(VI, 1, prOnRetrace);
    prAt[4] = prHook(DONE, 1, prOnRenderDone);
    prSyrAfter = PR_HEAP_FREE(PR_HEAP_SYRINGE);
    OSReport("[PROBE] hooks pad %08x render %08x sync %08x retrace %08x render done %08x; Syringe heap largest free "
             "%u -> %u\n",
             prAt[0], prAt[1], prAt[2], prAt[3], prAt[4], prSyrBefore, prSyrAfter);
}

void prLine(void* f, const char* text)
{
    OSReport("[PROBE] %s\n", text);
    if (f) {
        FAFwrite(text, 1, (u32)strlen(text), f);
        FAFwrite("\n", 1, 1, f);
    }
}

// The heaps a 1v1 leaves unused (fighters 3 and 4): their size and largest free block, once a match.
const int ROOM_HEAPS[6] = {20, 21, 24, 25, 29, 30};
u32 roomSize[6], roomFree[6];
const char* roomName[6];
struct HeapInfo {
    const char* name;
    u32 pool, size, arena;
};
const HeapInfo* const HEAP_INFOS = (const HeapInfo*)0x80494958;  // g_HeapInfos

void noteRoom()
{
    for (u32 i = 0; i < 6; ++i) {
        const HeapInfo& h = HEAP_INFOS[ROOM_HEAPS[i]];
        roomName[i] = okAddr((u32)h.name) ? h.name : "?";
        roomSize[i] = h.size;
        roomFree[i] = PR_HEAP_FREE(ROOM_HEAPS[i]);
    }
}

#ifdef PPS3_CENSUS
// A hidden pass: each scene layer's draw bit, its screen copy slot and the shadow pass's bit cleared for
// one pass (g_gfSceneRoot), put back at the next loop top unless the game wrote the byte meanwhile.
struct Cleared {
    u32 addr;
    unsigned char before, written;
};
Cleared hidBytes[19];
u32 hidCount, hidRoot;

void hideClear(u32 addr, unsigned char written)
{
    volatile unsigned char* b = (volatile unsigned char*)addr;
    hidBytes[hidCount].addr = addr;
    hidBytes[hidCount].before = *b;
    hidBytes[hidCount].written = written;
    *b = written;
    ++hidCount;
}

bool hide()
{
    const u32 root = *(volatile u32*)0x8059FF80;
    hidCount = 0;
    if (!okAddr(root) || !okAddr(root + 0x50A))
        return false;
    hidRoot = root;
    const volatile unsigned char* r = (const volatile unsigned char*)root;
    for (u32 k = 0; k < 9; ++k) {
        const u32 f = 0x399 + 0x18 * k, c = 0x4F8 + 2 * k;
        if (r[f] & 0x80)
            hideClear(root + f, r[f] & ~0x80);
        if (r[c] && (signed char)r[c + 1] >= 0)
            hideClear(root + c + 1, 0xFF);
    }
    if (r[0x464] & 0x40)
        hideClear(root + 0x464, r[0x464] & ~0x40);
    return true;
}

void unhide()
{
    if (hidCount && *(volatile u32*)0x8059FF80 == hidRoot)
        for (u32 n = 0; n < hidCount; ++n) {
            volatile unsigned char* b = (volatile unsigned char*)hidBytes[n].addr;
            if (*b == hidBytes[n].written)
                *b = hidBytes[n].before;
        }
    hidCount = 0;
}
#else
inline void unhide() {}
#endif

#ifdef PPS3_CENSUS
// The page census (PPS3_CENSUS=1 builds, in place of the rollback self-test): the state a rollback
// restores is Brawl Online's region set (its heaps by name, its DOL ranges, the data and bss of every
// loaded module but ours), in 4 KB pages.
namespace cen {
const u32 EVERY = 600, QUIET = 32;
const u32 NHEAPS = SNAP_HEAPS;
enum { G_DOL = SNAP_G_DOL, G_REL, G_COUNT };
struct Run {
    u32 p0, n, g;  // pages p0 .. p0 + n - 1 (page = address >> 12), group g
};
const u32 MAXRUNS = 320, MAXCHANGED = 512;
Run runs[MAXRUNS], raw[MAXRUNS];
u32 nRuns, nRaw, nPages, state, built, failed, samples, hashTicks, hashes;
void* block;  // the hashes and flags, in the Network heap for the match
u32* hcur;
u32* hbase;
unsigned char* fl;  // 1 changed in the logic, 2 in the render (this sample); 4 differs from the first; 8 any sample
u32 gStart[G_COUNT], gSize[G_COUNT], gPages[G_COUNT], gU[G_COUNT], gMax[G_COUNT];
u32 totL, totR, totU, maxU, minU;
u32 changed[MAXCHANGED], nChanged;
char modText[300];
// The copies: [save plain, save with dcbz, restore plain, restore with dcbz][to or from MEM1, MEM2]
u32 cTicks[4][2], cPages[4][2], copies, copyMiss;

bool memRange(u32 a, u32 e) { return e > a && ((a >= 0x80000000 && e <= 0x81800000) || (a >= 0x90000000 && e <= 0x93600000)); }
void addRaw(u32 a, u32 e, u32 g)
{
    if (nRaw < MAXRUNS && memRange(a, e)) {
        raw[nRaw].p0 = a >> 12;
        raw[nRaw].n = ((e + 0xFFF) >> 12) - (a >> 12);
        raw[nRaw].g = g;
        ++nRaw;
    }
}
void addSet(u32 a, u32 e, u32 g)
{
    if (g < NHEAPS && !gSize[g]) {
        gStart[g] = a;
        gSize[g] = e - a;
    }
    addRaw(a, e, g);
}

inline u32 mixWord(u32 h, u32 w)
{
    h = (h ^ w) * 0x01000193u;
    return h << 15 | h >> 17;  // (without it two flipped signs cancel out)
}
inline u32 hashPage(const u32* p)
{
    u32 a = 0x811C9DC5u, b = 0x01000193u;
    for (u32 i = 0; i < 1024; i += 2) {
        a = mixWord(a, p[i]);
        b = mixWord(b, p[i + 1]);
    }
    return a ^ (b * 0x9E3779B1u);
}

// Every page of the set: its hash into hcur; with `bit`, the pages whose hash changed get it in fl.
void hashAll(unsigned char bit)
{
    const u32 t = OSGetTick();
    u32 k = 0;
    for (u32 r = 0; r < nRuns; ++r)
        for (u32 j = 0; j < runs[r].n; ++j, ++k) {
            const u32 h = hashPage((const u32*)((runs[r].p0 + j) << 12));
            if (bit && h != hcur[k])
                fl[k] |= bit;
            hcur[k] = h;
        }
    hashTicks += OSGetTick() - t;
    ++hashes;
}

// The set as this match has it.
bool build()
{
    nRaw = 0;
    snapRanges(addSet, modText, sizeof(modText));
    // Page runs without overlaps: sorted by first page, a page goes to the first range that has it.
    for (u32 i = 1; i < nRaw; ++i) {
        const Run x = raw[i];
        u32 j = i;
        while (j && (raw[j - 1].p0 > x.p0 || (raw[j - 1].p0 == x.p0 && raw[j - 1].g > x.g))) {
            raw[j] = raw[j - 1];
            --j;
        }
        raw[j] = x;
    }
    nRuns = nPages = 0;
    u32 covered = 0;
    for (u32 i = 0; i < nRaw && nRuns < MAXRUNS; ++i) {
        const u32 e = raw[i].p0 + raw[i].n, s = raw[i].p0 > covered ? raw[i].p0 : covered;
        if (s < e) {
            if (nRuns && runs[nRuns - 1].g == raw[i].g && runs[nRuns - 1].p0 + runs[nRuns - 1].n == s) {
                runs[nRuns - 1].n += e - s;
            } else {
                runs[nRuns].p0 = s;
                runs[nRuns].n = e - s;
                runs[nRuns].g = raw[i].g;
                ++nRuns;
            }
            gPages[raw[i].g] += e - s;
            nPages += e - s;
        }
        if (e > covered)
            covered = e;
    }
    const u32 need = nPages * 9 + 64;
    if (PR_HEAP_FREE(PR_HEAP_NETWORK) < need + 256 || !(block = PR_ALLOC(PR_HEAP_NETWORK, need)))
        return false;
    unsigned char* p = (unsigned char*)(((u32)block + 31) & ~31u);
    hcur = (u32*)p;
    hbase = hcur + nPages;
    fl = (unsigned char*)(hbase + nPages);
    memset(fl, 0, nPages);
    return true;
}

void reset()
{
    state = built = failed = samples = hashTicks = hashes = 0;
    totL = totR = totU = maxU = copies = copyMiss = 0;
    minU = 0xFFFFFFFFu;
    for (u32 g = 0; g < G_COUNT; ++g)
        gStart[g] = gSize[g] = gPages[g] = gU[g] = gMax[g] = 0;
    memset(cTicks, 0, sizeof(cTicks));
    memset(cPages, 0, sizeof(cPages));
}

void copyZero(u32* d, const u32* s)
{
    for (u32 i = 0; i < 1024; i += 8) {
        __asm__ volatile("dcbz 0,%0" : : "r"(d + i) : "memory");
        d[i] = s[i];
        d[i + 1] = s[i + 1];
        d[i + 2] = s[i + 2];
        d[i + 3] = s[i + 3];
        d[i + 4] = s[i + 4];
        d[i + 5] = s[i + 5];
        d[i + 6] = s[i + 6];
        d[i + 7] = s[i + 7];
    }
}

// One page copy, plain (the game's memcpy) or with dcbz on each destination line.
void copyPage(void* d, const void* s, bool zero)
{
    if (zero)
        copyZero((u32*)d, (const u32*)s);
    else
        memcpy(d, s, 4096);
}

u32 freeAbove(int heap, u32 floor)
{
    const u32 f = PR_HEAP_FREE(heap);
    return f > floor ? f - floor : 0;
}

// The pages the last census pass changed: copied into a block of the fighter 3 resource heap (a
// rollback's save), then from there into scratch of the same memory as the page (its restore, which
// leaves the game's memory alone), each way plain and with dcbz. The blocks are freed at once.
void timeCopies()
{
    u32 n1 = 0;
    for (u32 i = 0; i < nChanged; ++i)
        n1 += changed[i] < 0x90000;
    const u32 n2 = nChanged - n1;
    if (!nChanged || freeAbove(20, 256) < nChanged * 4096 + 32) {
        ++copyMiss;
        return;
    }
    void* rawStore = PR_ALLOC(20, nChanged * 4096 + 32);
    if (!rawStore) {
        ++copyMiss;
        return;
    }
    u32 cap1 = freeAbove(29, 256) / 4096, cap2 = freeAbove(21, 256) / 4096;
    cap1 = cap1 > 1 ? (cap1 - 1 < n1 ? cap1 - 1 : n1) : 0;
    cap2 = cap2 > 1 ? (cap2 - 1 < n2 ? cap2 - 1 : n2) : 0;
    void* raw1 = cap1 ? PR_ALLOC(29, cap1 * 4096 + 32) : 0;
    void* raw2 = cap2 ? PR_ALLOC(21, cap2 * 4096 + 32) : 0;
    if (!raw1)
        cap1 = 0;
    if (!raw2)
        cap2 = 0;
    unsigned char* store = (unsigned char*)(((u32)rawStore + 31) & ~31u);
    unsigned char* s1 = (unsigned char*)(((u32)raw1 + 31) & ~31u);
    unsigned char* s2 = (unsigned char*)(((u32)raw2 + 31) & ~31u);
    for (u32 round = 0; round < 2; ++round) {
        const bool zero = (round ^ copies) & 1;  // which way goes first alternates between samples
        for (u32 mem = 0; mem < 2; ++mem) {
            u32 t = OSGetTick(), n = 0;
            for (u32 i = 0; i < nChanged; ++i)
                if ((changed[i] >= 0x90000) == (mem == 1)) {
                    copyPage(store + i * 4096, (const void*)(changed[i] << 12), zero);
                    ++n;
                }
            cTicks[zero][mem] += OSGetTick() - t;
            cPages[zero][mem] += n;
            unsigned char* scratch = mem ? s2 : s1;
            const u32 cap = mem ? cap2 : cap1;
            t = OSGetTick();
            n = 0;
            for (u32 i = 0; i < nChanged && n < cap; ++i)
                if ((changed[i] >= 0x90000) == (mem == 1))
                    copyPage(scratch + 4096 * n++, store + i * 4096, zero);
            cTicks[2 + zero][mem] += OSGetTick() - t;
            cPages[2 + zero][mem] += n;
        }
    }
    if (raw2)
        PR_RELEASE(raw2);
    if (raw1)
        PR_RELEASE(raw1);
    PR_RELEASE(rawStore);
    ++copies;
}

// Loop top done, a census pass: its first hash (the set built and its base taken at the first).
void topDone()
{
    if (state || failed || prPass < EVERY || prPass % EVERY)
        return;
    prQuietTo = prPass + QUIET;
    if (!built) {
        if (!build()) {
            failed = 1;
            return;
        }
        hashAll(0);
        memcpy(hbase, hcur, nPages * 4);
        built = 1;
    } else {
        hashAll(0);
    }
    state = 1;
}

// The render call: the logic's pages.
void render()
{
    if (state == 1) {
        hashAll(1);
        state = 2;
    }
}

// The next loop top, before anything else: the render's pages (and the rest of the pass's), the tally
// and the copies.
void top()
{
    if (state != 2)
        return;
    hashAll(2);
    state = 0;
    u32 L = 0, R = 0, U = 0, k = 0, ug[G_COUNT];
    for (u32 g = 0; g < G_COUNT; ++g)
        ug[g] = 0;
    nChanged = 0;
    for (u32 r = 0; r < nRuns; ++r)
        for (u32 j = 0; j < runs[r].n; ++j, ++k) {
            unsigned char f = fl[k];
            if (hcur[k] != hbase[k])
                f |= 4;
            if (f & 3) {
                f |= 8;
                ++U;
                ++ug[runs[r].g];
                if (nChanged < MAXCHANGED)
                    changed[nChanged++] = runs[r].p0 + j;
            }
            L += f & 1;
            R += (f >> 1) & 1;
            fl[k] = f & ~3;
        }
    for (u32 g = 0; g < G_COUNT; ++g) {
        gU[g] += ug[g];
        if (ug[g] > gMax[g])
            gMax[g] = ug[g];
    }
    totL += L;
    totR += R;
    totU += U;
    if (U > maxU)
        maxU = U;
    if (U < minU)
        minU = U;
    ++samples;
    timeCopies();
}

const char* groupName(u32 g) { return snapGroupName(g); }
u32 tenth(u32 sum, u32 n) { return n ? (sum * 10 + n / 2) / n : 0; }
// tenths of a us per page
u32 perPage(u32 ticks, u32 pages) { return pages ? (ticks / 243 * 40 + (ticks % 243) * 40 / 243) / pages : 0; }

void report(void* f, char* line)
{
    if (!built) {
        prLine(f, failed ? "page census: could not start (no room in the Network heap for its hashes)"
                         : "page census: no sample (the match ended before its 600th pass)");
        return;
    }
    u32 ever = 0, any = 0;
    for (u32 k = 0; k < nPages; ++k) {
        ever += (fl[k] & 4) != 0;
        any += (fl[k] & 8) != 0;
    }
    const u32 hashUs = hashes ? hashTicks / hashes / 243 * 4 : 0;
    sprintf(line, "page census: %u samples (one pass in %u from pass %u); set %u pages (%u KB) in %u runs; one hash of "
                  "the set took %u.%u ms",
            samples, EVERY, EVERY, nPages, nPages * 4, nRuns, hashUs / 1000, hashUs % 1000 / 100);
    prLine(f, line);
    prLine(f, modText);
    const u32 tl = tenth(totL, samples), tr = tenth(totR, samples), tu = tenth(totU, samples);
    sprintf(line, "4 KB pages changed in one pass: logic avg %u.%u, render avg %u.%u, the whole pass avg %u.%u min %u max "
                  "%u; changed in at least one sample %u, differ from the first sample %u",
            tl / 10, tl % 10, tr / 10, tr % 10, tu / 10, tu % 10, samples ? minU : 0, maxU, any, ever);
    prLine(f, line);
    prLine(f, "census by group: name, start, size, pages | pass avg | pass max | changed in a sample | differ from the "
              "first sample (from the second sample on, this counts the timed copies' blocks in heaps 20, 21 and 29)");
    for (u32 g = 0; g < G_COUNT; ++g) {
        if (!gPages[g])
            continue;
        u32 ga = 0, ge = 0, k = 0;
        for (u32 r = 0; r < nRuns; ++r)
            for (u32 j = 0; j < runs[r].n; ++j, ++k)
                if (runs[r].g == g) {
                    ga += (fl[k] & 8) != 0;
                    ge += (fl[k] & 4) != 0;
                }
        const u32 a = tenth(gU[g], samples);
        sprintf(line, "  %-22.22s %08x %8x %5u | %u.%u | %u | %u | %u", groupName(g), gStart[g], gSize[g], gPages[g],
                a / 10, a % 10, gMax[g], ga, ge);
        prLine(f, line);
    }
    if (!copies) {
        sprintf(line, "copies: none (%u samples found too little room in the fighter 3 resource heap)", copyMiss);
        prLine(f, line);
        return;
    }
    u32 v[8];
    for (u32 i = 0; i < 4; ++i)
        for (u32 mem = 0; mem < 2; ++mem)
            v[2 * i + mem] = perPage(cTicks[i][mem], cPages[i][mem]);
    sprintf(line, "copies: %u samples (%u without room); us per 4 KB page, plain / with dcbz: save from MEM1 %u.%u / %u.%u, "
                  "from MEM2 %u.%u / %u.%u; restore into MEM1 %u.%u / %u.%u, into MEM2 %u.%u / %u.%u",
            copies, copyMiss, v[0] / 10, v[0] % 10, v[2] / 10, v[2] % 10, v[1] / 10, v[1] % 10, v[3] / 10, v[3] % 10,
            v[4] / 10, v[4] % 10, v[6] / 10, v[6] % 10, v[5] / 10, v[5] % 10, v[7] / 10, v[7] % 10);
    prLine(f, line);
    const u32 plain = (cTicks[0][0] + cTicks[0][1]) / copies * 100 / TICKS_PER_MS,
              zero = (cTicks[1][0] + cTicks[1][1]) / copies * 100 / TICKS_PER_MS;
    sprintf(line, "pages copied each way: saves %u from MEM1 and %u from MEM2, restores %u into MEM1 and %u into MEM2 (as "
                  "many as the scratch held); one save of a sample's changed pages took %u.%02u ms plain, %u.%02u ms "
                  "with dcbz",
            cPages[0][0], cPages[0][1], cPages[2][0], cPages[2][1], plain / 100, plain % 100, zero / 100, zero % 100);
    prLine(f, line);
}
}  // namespace cen

void cenRender() { cen::render(); }
#elif defined(PPS3_AUTOPLAY)

// ---- The rollback self-test (debug builds). With "rollbackTest": true in ppw_net.json, offline matches
// only (with "timing": true as well, every second match: the first, third, ... are the timing probe's),
// the snapshot engine (snapshot.h) runs the whole match from game frame 150: a capture at every loop
// top, as playing each frame on a guess would. From frame 300, every 30 frames a window checks a rollback:
//   - run 1: K frames played as usual (K = 1, 2, 3, 4 in turn) from a capture, each pass making one logic
//     step, the pads each frame plays held and kept;
//   - at the loop top after them, Brawl Online's frame checksum, then a restore to the window's start;
//   - run 2: the same K frames again with the same pads, one step a pass, without a draw (Brawl's own
//     pass without one: gfApplication+0xED bit 0x10, as read at 0x80017404) and without the draw's start
//     and end, so with no wait for a frame buffer: the passes follow each other at once. Then the
//     checksum again. A rollback is right when both are the same.
// Rounds of 1-4 frame windows take two kinds in turn:
//   0: every page written is saved and put back;
//   1: only pages the logic wrote (snapLogicOnly).
// The windows of 4 frames also compare every page captured and put back with its copy (their times are
// not a rollback's then). Everything is timed and goes to /Project+/ppw_rollback_<n>.txt after the match
// (n as the timing probe's).
const uint8_t* prRead(void*, uint32_t a, uint32_t n);

// ---- Matches that play themselves. With "autoPlay": n in ppw_net.json, the game's
// first two GameCube pads are ours from the first menu on, no controller needed: the menus' presses below,
// by scene and by loop passes since the scene began, then random input in the match, until n matches were
// played. "autoPlaySeconds" quits each match after that long (pause, then L+R+A+START); "autoPlaySeed" picks other
// input and fighters: every match has the next two of FIGHTERS, 21 of them the whole roster; and another stage. A session's match takes
// its input from the session ("testInput"), only the menus from here.
namespace autoplay {
const u32 SLOTS = 0x805BAD00, SLOT = 0x40;  // the pad thread's pads
enum { A = 0x100, B = 0x200, START = 0x1000, Z = 0x10, R = 0x20, L = 0x40 };
enum { MENU, CSS, SSS, MATCH, OTHER };
const char* const SCENES[OTHER] = {"muMenuMain", "scSelctCharacter", "scSelStage", "scMelee"};
struct Act {
    unsigned char scene, port;
    unsigned short at, len, buttons;
    signed char x, y;
};
const Act ACTS[] = {
    {MENU, 0, 240, 9, B, 0, 0},      // off the Online menu P+ starts on
    {MENU, 0, 420, 12, 0, 0, 100},   // up to Group, and in
    {MENU, 0, 456, 9, A, 0, 0},
    {MENU, 0, 640, 9, A, 0, 0},      // Brawl
    {CSS, 0, 210, 42, 0, 0, 100},    // both hands to the top row, then down onto a fighter
    {CSS, 0, 264, 11, 0, 15, -100},
    {CSS, 1, 288, 42, 0, 30, 100},
    {CSS, 1, 342, 15, 0, 55, -100},
    {CSS, 0, 372, 9, A, 0, 0},
    {CSS, 1, 402, 9, A, 0, 0},
    {SSS, 0, 210, 13, 0, 0, 100},
    {SSS, 0, 246, 9, A, 0, 0},
};
const u32 PERIOD[OTHER + 1] = {1500, 1500, 500, 0, 0};
// the game's numbers of P+'s fighters (Sheik, the Ice Climbers and the three Pokemon each their own)
const unsigned char FIGHTERS[42] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x11, 0x13, 0x14, 0x15, 0x16,
    0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1E, 0x20, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x32, 0x33, 0x35};
unsigned char pads[2][SLOT] __attribute__((aligned(32)));
u32 scene = OTHER + 1, t, played, prev[2], rng[2], hold[2], held[2];
signed char stick[2][2];
bool on, done;

void onPad()  // the pad thread, right after it filled the slots
{
    if (on)
        memcpy((void*)SLOTS, pads, sizeof(pads));
}

u32 random(u32& x)
{
    x ^= x << 13;
    x ^= x >> 17;
    return x ^= x << 5;
}

// The match's two fighters into the character select's records (lobbyApply's), on the stage select.
void fighters()
{
    const u32 gg = *(volatile u32*)0x805A00E0, sel = okAddr(gg) ? *(volatile u32*)(gg + 0x10) : 0;
    if (!okAddr(sel))
        return;
    for (u32 p = 0; p < 2; ++p) {
        volatile unsigned char* r = (volatile unsigned char*)(sel + 0xB8 + p * 0x5C);
        // (from 1000 on: the same fighter twice)
        r[0] = FIGHTERS[(cfg.autoSeed < 1000 ? (cfg.autoSeed + played) * 2 + p : cfg.autoSeed - 1000 + played) % sizeof(FIGHTERS)];
        r[5] = 0;  // the first costume, no alternative one
        *(volatile u32*)(0x901C4618 + p * 0x5C) = 0;
    }
}

// Every loop top.
void top()
{
#ifdef PPS3_PLAYER
    if (player)
        player->frame(0, inMatch(), 0);
#endif
    on = cfg.autoPlay && !done && prAt[0];
    if (!on)
        return;
    const u32 mgr = *(volatile u32*)0x805A0060, o = okAddr(mgr) ? *(volatile u32*)(mgr + 4) : 0;
    const char* name = okAddr(o) ? *(const char* const*)o : 0;
    u32 now = 0;
    while (now < OTHER && !(okAddr((u32)name) && !strcmp(name, SCENES[now])))
        ++now;
    if (now != scene) {
        if (scene == MATCH)
            ++played;
        if (now == CSS && played >= cfg.autoPlay) {
            done = true;
            on = false;
            cfg.sc.testInput = false;  // from here on the player's own controller
            cfg.sc.testQuitFrame = 0;
            logLine("autoplay: done");
            return;
        }
        scene = now;
        t = 0;
        for (u32 p = 0; p < 2; ++p) {
            rng[p] = 0x9E3779B9 * (cfg.autoSeed * 64 + played * 2 + p + 1);
            hold[p] = 0;
        }
    }
    if (scene == MATCH && sessionMode()) {
        on = false;
        return;
    }
    if (scene == SSS)
        fighters();
    const u32 at = PERIOD[scene] ? t % PERIOD[scene] : t;
    ++t;
    const u32 end = cfg.autoSecs * 60;
    const int level = PR_IRQ_OFF();
    memset(pads, 0, sizeof(pads));
    for (u32 p = 0; p < 2; ++p) {
        u32 b = 0;
        signed char x = 0, y = 0;
        if (scene == MATCH && end && at >= end) {  // pause, then quit
            if (!p)
                b = (at - end) % 240 < 9 ? START : (at - end) % 240 >= 90 && (at - end) % 240 < 126 ? L | R | A | START : 0;
        } else if (scene == MATCH && at >= 60) {
            if (!hold[p]) {
                const u32 r = random(rng[p]), q = random(rng[p]);
                hold[p] = 2 + r % 22;
                stick[p][0] = (signed char)((r >> 8 & 3) ? (int)(r >> 16 & 0xFF) * 200 / 255 - 100 : 0);
                stick[p][1] = (signed char)((r >> 10 & 3) ? 0 : (int)(r >> 24) * 200 / 255 - 100);
                static const unsigned short PRESS[16] = {A, A, A, B, B, 0x400, 0x400, 0x800, Z, L, R, 0, 0, 0, 0, 0};
                held[p] = PRESS[q >> 8 & 15];
            }
            --hold[p];
            b = held[p];
            x = stick[p][0];
            y = stick[p][1];
        } else if (scene == OTHER) {  // titles, results
            b = at > 120 && at % 60 < 9 ? A : 0;  // (each player's results panel waits for its own)
        } else {
            if (scene == CSS && !p && at > 460 && at % 60 < 9)
                b = START;
            for (u32 i = 0; i < sizeof(ACTS) / sizeof(ACTS[0]); ++i) {
                const Act& a = ACTS[i];
                // the fighters stay chosen after a match: only START then, and all of it if that does nothing
                if (a.scene == scene && a.port == p && at >= a.at && at < a.at + a.len && !(scene == CSS && played && t < 1500)) {
                    b |= a.buttons;
                    x = a.x;
                    y = a.y;
                    if (scene == CSS && a.len == 42)  // along the top row, by the seed
                        x += (signed char)((cfg.autoSeed * (p ? 37 : 23)) % 60 * (p ? -1 : 1));
                    if (scene == SSS && a.len == 13) {  // another way each match, and each try: another stage
                        const u32 v = (cfg.autoSeed + played) * 7 + t / PERIOD[SSS];
                        x = (signed char)((int)(v * 61 % 201) - 100);
                        y = (signed char)((int)(v * 97 % 201) - 100);
                    }
                }
            }
        }
        const u32 w[6] = {b, b, b, b & ~prev[p], prev[p] & ~b, b & ~prev[p]};  // held x3, pressed, let go, pressed
        memcpy(pads[p], w, sizeof(w));
        prev[p] = b;
        pads[p][0x30] = (unsigned char)x;
        pads[p][0x31] = (unsigned char)y;
        pads[p][0x34] = b & L ? 0x96 : 0;
        pads[p][0x35] = b & R ? 0x96 : 0;
    }
    memcpy((void*)SLOTS, pads, sizeof(pads));
    PR_IRQ_RESTORE(level);
    const u32 sys = *(volatile u32*)0x805A0040;  // gfPadSystem: the pads from the slots, not the thread's queue
    if (okAddr(sys))
        *(volatile unsigned char*)(sys + 0x34) &= ~0x08;
}
}  // namespace autoplay

#ifdef PPS3_SELFTEST
namespace rbt {
const u32 GAME_FRAME = 0x901812A4;  // g_GameFrame.frameCounter
const u32 PAD_SLOTS = 0x805BAD00, PAD_SLOTS_SIZE = 0x200;
const u32 PAD_SYSTEM = 0x805A0040, PAD_FROM_QUEUE = 0x08;  // gfPadSystem*; +0x34 bit 0x08: pads from the queue
const u32 START = 150, FIRST = 300, EVERY = 30, DEPTHS = 4, KINDS = 2, DIFFS = 6;
enum { IDLE, RUN1, RUN2 };
bool on, tried, padsHeld, reset;
char why[112];
char what[48];  // the match's stage and fighters
u32 startFrame, phase, S, K, kind, done, nextAt, depth, sum1, aborted;
bool noDraw;       // this pass is a run 2's
u32 drawn;         // run 2 passes that drew all the same (llDraw refused)
u32 passAt, pathAt, restoreAt, restored;  // ticks: a run 2 pass's start, its path without a draw; the restore's ends
unsigned char pads[DEPTHS][PAD_SLOTS_SIZE] __attribute__((aligned(32)));
unsigned char held[PAD_SLOTS_SIZE] __attribute__((aligned(32))), fresh[PAD_SLOTS_SIZE] __attribute__((aligned(32)));
volatile u32 holding;
struct Timed {
    u32 n, sum, max;  // ticks
};
struct Depth {
    u32 tried, differ, skipped;
    Timed restore, whole;  // whole: the restore and run 2, to the loop top after it
};
Depth by[KINDS][DEPTHS];  // [kind][K - 1]
Timed logic[KINDS], path[KINDS];  // a run 2 pass: loop top to render call; its path without a draw
u32 badCaptures, badRestores;
char diffs[DIFFS][100];
u32 nDiffs;

void timed(Timed& x, u32 t)
{
    ++x.n;
    x.sum += t;
    if (t > x.max)
        x.max = t;
}

u32 checksum()
{
    BoMem m;
    memset(&m, 0, sizeof(m));
    m.r.ptr = prRead;
    return bo_frame_checksum(&m, 0);
}

// The pad thread, right after it filled the slots: while a window holds them, what it read is kept
// and the slots get the held pads back.
void onPad()
{
    if (holding) {
        memcpy(fresh, (const void*)PAD_SLOTS, PAD_SLOTS_SIZE);
        memcpy((void*)PAD_SLOTS, held, PAD_SLOTS_SIZE);
    }
}

// Right before the render call. true: a pass without a draw.
bool onRender()
{
    if (noDraw)
        timed(logic[kind], OSGetTick() - passAt);
    if (snapOn())
        snapDraw(false);
    pathAt = OSGetTick();
    return noDraw;
}

// Where the main loop's two render paths meet (0x80017470).
bool onDone()
{
    if (noDraw)
        timed(path[kind], OSGetTick() - pathAt);
    if (snapOn())
        snapDraw(true);
    return noDraw;
}

void begin()
{
    on = cfg.rollbackTest && !sessionMode() && (!cfg.timing || !(prMatch & 1));
    tried = reset = noDraw = false;
    phase = IDLE;
    holding = 0;
    nextAt = FIRST;
    depth = aborted = drawn = nDiffs = startFrame = badCaptures = badRestores = kind = 0;
    K = 1;
    why[0] = 0;
    padsHeld = !cfg.record && prAt[0];  // record mode: PPS1 drives the pads from the frame number
    memset(by, 0, sizeof(by));
    memset(logic, 0, sizeof(logic));
    memset(path, 0, sizeof(path));
    const bool ok = plugHost && plugHost->version >= 7 && prAt[1] && prAt[4];
    if (on && !ok) {
        on = false;
        logLine("rollback self-test: off (the main loop is not the one expected, or no hooks)");
    }
    const u32 gg = *(volatile u32*)0x805A00E0, mm = okAddr(gg) ? *(volatile u32*)(gg + 8) : 0;  // the match's setup
    if (okAddr(mm))
        sprintf(what, "stage %02x, fighters %02x %02x", *(volatile unsigned short*)(mm + 0x1A), *(volatile unsigned char*)(mm + 0x98),
                *(volatile unsigned char*)(mm + 0x98 + 0x5C));
}

// The window is over: the next one's kind from here on, so that its captures have settled by then.
void idle(u32 f)
{
    phase = IDLE;
    holding = 0;
    nextAt = f + EVERY;
    kind = depth / DEPTHS % KINDS;
    snapLogicOnly(kind != 0);
}

void stop()
{
    noDraw = false;
    if (phase != IDLE)
        ++aborted;
    idle(0);
    sndStop();
    snapStop();
}

// Every loop top of a test match (after the probe's, before step()).
void top()
{
    if (!on)
        return;
    const u32 now = OSGetTick();
    noDraw = false;
    BoMem m;
    memset(&m, 0, sizeof(m));
    m.r.ptr = prRead;
    u32 f = *(volatile u32*)GAME_FRAME;
    const bool ending = bo_game_set(&m) || bo_quit_requested(&m);
    if (!snapOn()) {
        reset |= f < START;  // the match's frame count starts again from 1 once it is under way
        if (!tried && reset && f >= START && !ending) {
            tried = true;
            if (snapStart(why, 0)) {
                startFrame = f;
                sndStart(snapStubs());
            }
        }
        return;
    }
    if (ending) {  // the storage goes back to the game before the scene ends
        stop();
        return;
    }
    Depth& d = by[kind][K - 1];
    if (phase == RUN1 && f == S + K) {  // run 1 done: back to the start
        sum1 = checksum();
        // (interrupts let in between pages as in a match, except where the result is compared)
        const int level = K == DEPTHS ? PR_IRQ_OFF() : 0;
        ((void (*)())0x801F0A30)();  // GXDrawDone: what the last picture is drawn from changes now
        restoreAt = OSGetTick();
        const int r = snapRestore();
        restored = OSGetTick() - restoreAt;
        if (K == DEPTHS) {
            if (r >= 0)
                badRestores += snapVerify();
            PR_IRQ_RESTORE(level);
        }
        if (r < 0) {
            ++d.skipped;
            idle(f);
        } else {
            timed(d.restore, restored);
            phase = RUN2;
            done = 0;
            f = *(volatile u32*)GAME_FRAME;
            restoreAt = OSGetTick();
        }
    } else if (phase == RUN2 && f == S + K) {  // run 2 done: the same again?
        timed(d.whole, restored + now - restoreAt);
        const u32 sum2 = checksum();
        if (sum2 != sum1) {
            ++d.differ;
            if (nDiffs < DIFFS)
                sprintf(diffs[nDiffs++], "frame %u, %u back, kind %u: checksum %08x then %08x", S, K, kind, sum1, sum2);
        }
        idle(f);
    }
    if (phase != IDLE && f != S + done) {  // paused or a second logic step: the window is dropped
        ++aborted;
        idle(f);
    }
    if (phase == IDLE) {
        const bool check = f >= nextAt && depth % DEPTHS + 1 == DEPTHS;
        if (f >= nextAt && depth % 3 == 2 && snapStats().mode == SNAP_FAULTS)
            snapAnew();  // as after a load in a match
        const int level = check ? PR_IRQ_OFF() : 0;
        const bool ok = snapCapture(f);
        if (check) {
            if (ok)
                badCaptures += snapVerify();
            PR_IRQ_RESTORE(level);
        }
        if (!ok || f < nextAt) {
            sndFrame(f, false);
            return;
        }
        phase = RUN1;
        S = f;
        K = depth++ % DEPTHS + 1;
        done = 0;
        ++by[kind][K - 1].tried;
    }
    // A window's pass: one logic step with its frame's pads, in run 1 kept.
    sndFrame(f, phase == RUN2);
    if (phase == RUN2) {
        noDraw = llDraw(false);
        drawn += !noDraw;
    }
    if (padsHeld) {
        const int level = PR_IRQ_OFF();
        if (phase == RUN2)
            memcpy(held, pads[done], PAD_SLOTS_SIZE);
        else {
            memcpy(held, done ? fresh : (const void*)PAD_SLOTS, PAD_SLOTS_SIZE);
            memcpy(pads[done], held, PAD_SLOTS_SIZE);
        }
        memcpy((void*)PAD_SLOTS, held, PAD_SLOTS_SIZE);
        holding = 1;
        PR_IRQ_RESTORE(level);
        const u32 sys = *(volatile u32*)PAD_SYSTEM;
        if (okAddr(sys))
            *(volatile unsigned char*)(sys + 0x34) &= ~PAD_FROM_QUEUE;
    }
    if (plugHost->paceOnce)
        plugHost->paceOnce();
    ++done;
    passAt = OSGetTick();
}

// Ticks as "12.34" ms, over n
struct Ms {
    char t[12];
};
Ms ms(u32 ticks, u32 n)
{
    const u32 us = n ? ticks / n / 243 * 4 + ticks / n % 243 * 4 / 243 : 0;
    Ms x;
    sprintf(x.t, "%u.%02u", us / 1000, us % 1000 / 10);
    return x;
}

void report()
{
    if (!on)
        return;
    if (snapOn())
        stop();
    char path_[64], line[400];
    sprintf(path_, "%sppw_rollback_%u.txt", MOD_PATCH_DIR, prMatch);
    void* f = FAFopen(path_, "w");
    sprintf(line, "Peak+ rollback self-test 2, match %u since boot. Times in ms, avg / max.", prMatch);
    prLine(f, line);
    prLine(f, what);
    const SnapStats& s = snapStats();
    if (!startFrame) {
        sprintf(line, "engine: not started: %s", why[0] ? why : "the match ended before game frame 150");
        prLine(f, line);
    } else {
        sprintf(line, "engine: from game frame %u; mode %u (1 first-write faults, 2 C bits only); pads %s; HID2 %08x",
                startFrame, s.mode, padsHeld ? "held" : "not held", s.hid2);
        prLine(f, line);
        sprintf(line, "memory: page table %08x; stack %08x, main loop frame %08x; DBAT0 %08x, during %08x", s.htab, s.r1,
                s.stackFrom, s.bats[0], s.batsSet[0]);
        prLine(f, line);
        sprintf(line, "set: %u pages, %u shared with other data, %u ranges; copies: %u of %u", s.pages, s.part, s.runs,
                s.copies, s.slots);
        prLine(f, line);
        sprintf(line, "first writes: %u, %s / %s; spurious %u, lost %u, late %u", s.faults, ms(s.faultTicks, s.faults).t,
                ms(s.faultMax, 1).t, s.spurious, s.lost, s.late);
        prLine(f, line);
        for (u32 i = 0; i < 4; ++i) {
            const SnapOp& o = s.op[i >> 1][i & 1];
            const u32 n = o.n ? o.n : 1;
            sprintf(line, "%s, %s: %u, %s / %s; pages %u / %u, KB moved %u; of it finding %s, cache %s, waiting %s, hashing %s",
                    i >> 1 ? "restores" : "captures", i & 1 ? "logic's pages" : "all pages", o.n, ms(o.ticks, n).t,
                    ms(o.ticksMax, 1).t, o.pages / n, o.pagesMax, o.blocks / n / 4, ms(o.scan, n).t, ms(o.clean, n).t,
                    ms(o.wait, n).t, ms(o.hash, n).t);
            prLine(f, line);
        }
        sprintf(line, "telling draws' pages apart: %u, %s each; pages only a draw wrote, two of these: %u", s.draws,
                ms(s.drawTicks, s.draws).t, s.draws ? s.drawPages * 2 / s.draws : 0);
        prLine(f, line);
        sprintf(line, "compared with their copies: %u pages; wrong after a capture %u, after a restore %u (%08x: %08x, its copy %08x)", s.verified,
                badCaptures, badRestores, s.badAt, s.badLive, s.badCopy);
        prLine(f, line);
        for (u32 k = 0; k < KINDS; ++k) {
            static const char* const KIND[KINDS] = {"all pages", "logic's pages"};
            sprintf(line, "kind %u (%s): a re-run pass's logic %s / %s, its path without a draw %s / %s", k, KIND[k],
                    ms(logic[k].sum, logic[k].n).t, ms(logic[k].max, 1).t, ms(path[k].sum, path[k].n).t, ms(path[k].max, 1).t);
            prLine(f, line);
            for (u32 i = 0; i < DEPTHS; ++i) {
                const Depth& d = by[k][i];
                sprintf(line, "  %u back: %u windows, checksum different %u, skipped %u; restore %s / %s; restore and re-run %s / %s",
                        i + 1, d.tried, d.differ, d.skipped, ms(d.restore.sum, d.restore.n).t, ms(d.restore.max, 1).t,
                        ms(d.whole.sum, d.whole.n).t, ms(d.whole.max, 1).t);
                prLine(f, line);
            }
        }
        sprintf(line, "windows dropped (paused, or not one logic step in a pass): %u; re-run passes that drew: %u", aborted,
                drawn);
        prLine(f, line);
        sprintf(line, "copies started anew: %u; interrupts held up to %s; sounds started %u, kept through a re-run %u, over by "
                      "then %u, faded out %u, stops left out %u, not noted %u",
                s.anew, ms(s.irqMax, 1).t, sndCounts.starts, sndCounts.kept, sndCounts.ended, sndCounts.faded,
                sndCounts.stopsLeft, sndCounts.lost);
        prLine(f, line);
        for (u32 i = 0; i < nDiffs; ++i)
            prLine(f, diffs[i]);
    }
    if (f)
        FAFclose(f);
    sprintf(line, "rollback self-test: match %u written to %sppw_rollback_%u.txt", prMatch, MOD_PATCH_DIR, prMatch);
    logLine(line);
}
}  // namespace rbt
#endif
#endif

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
    sprintf(line, "hooks: pad %08x render %08x sync %08x retrace %08x render done %08x; Syringe heap largest free %u -> "
                  "%u; \"timing\" %s%s",
            prAt[0], prAt[1], prAt[2], prAt[3], prAt[4], prSyrBefore, prSyrAfter, cfg.timing ? "on" : "off",
            cfg.timing && prOnline ? " (not used: an online match)" : "");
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
    prLine(f, "CPU work of a pass (work plus rend, less the render start's wait for a slot): samples, average, the "
              "50th / 95th / 99th percentile (each a quarter-ms bucket's upper edge), then count per quarter-ms bucket "
              "by its first ms (\"6.25:12\"; the last, \"20+\", everything above)");
    for (u32 w = 0; w < 2; ++w) {
        const Fine& x = w ? fineHidden : fineDrawn;
        const u32 avg = x.n ? x.sum / x.n : 0, p50 = finePct(x, 500), p95 = finePct(x, 950), p99 = finePct(x, 990);
        char* o = line + sprintf(line, "%s: n %u, avg %u.%02u ms, p50 %u.%02u, p95 %u.%02u, p99 %u.%02u |",
                                 w ? "hidden pass" : "drawn pass", x.n, avg / 1000, avg % 1000 / 10, p50 / 100, p50 % 100,
                                 p95 / 100, p95 % 100, p99 / 100, p99 % 100);
        for (u32 k = 0; k < FB && o < line + sizeof(line) - 16; ++k)
            if (x.b[k])
                o += sprintf(o, k == FB - 1 ? " 20+:%u" : " %u.%02u:%u", k / 4, k % 4 * 25, x.b[k]);
        prLine(f, line);
    }
    {
        char* o = line + sprintf(line, "heaps a 1v1 leaves unused, at pass 240 (type, name, size, largest free, bytes):");
        for (u32 i = 0; i < 6; ++i)
            o += sprintf(o, " %d %s %u %u;", ROOM_HEAPS[i], roomName[i] ? roomName[i] : "-", roomSize[i], roomFree[i]);
        prLine(f, line);
    }
#ifdef PPS3_SELFTEST
    if (rbt::on)
        prLine(f, "this match ran the rollback self-test (its report: the ppw_rollback file of the same number): the "
                  "loop top times include its captures and restores, and its re-run passes make 1 to 4 logic steps");
#endif
#ifdef PPS3_CENSUS
    if (cfg.timing && !prOnline) {
        sprintf(line, "hidden passes: %u (one in 60 from pass 240; their picture shows for one refresh with the scene "
                      "left out). The histograms leave out each census pass and the %u after it; the counts above "
                      "include them.",
                prHidden, cen::QUIET);
        prLine(f, line);
        if (pmPasses) {
            const u32 n = pmPasses, cyc = pmSum[0] / n * 64 + pmSum[0] % n * 64 / n,
                      ins = pmSum[1] / n * 64 + pmSum[1] % n * 64 / n, miss = pmSum[2] / n * 64 + pmSum[2] % n * 64 / n,
                      dcm = pmSum[3] / n * 64 + pmSum[3] % n * 64 / n, ticks = pmTicks / n * 64 + pmTicks % n * 64 / n;
            const u32 perTick = ticks >= 100 ? cyc / (ticks / 100) : 0, ipc = cyc >= 100 ? ins / (cyc / 100) : 0,
                      share = cyc >= 1000 ? miss / (cyc / 1000) : 0;  // hundredths, hundredths, tenths of a percent
            sprintf(line, "CPU counters over a drawn pass's logic (loop top done -> render call), the average of %u passes: "
                          "cycles %u (%u.%02u per timebase tick; a Wii's CPU runs 12 to its timebase's 1), instructions "
                          "completed %u (%u.%02u a cycle), cycles in L1 load misses %u (%u.%u%% of the cycles), L1 data "
                          "cache misses %u",
                    n, cyc, perTick / 100, perTick % 100, ins, ipc / 100, ipc % 100, miss, share / 10, share % 10, dcm);
        } else {
            sprintf(line, "CPU counters: no drawn pass counted");
        }
        prLine(f, line);
        cen::report(f, line);
    }
    if (cen::block) {
        PR_RELEASE(cen::block);
        cen::block = 0;
    }
#endif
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
    unhide();
    const bool match = prInMatch();
#ifdef PPS3_CENSUS
    if (match && prArmed)
        cen::top();
#endif
    const u32 t = OSGetTick();
    if (match && !prArmed) {
        memset(hist, 0, sizeof(hist));
        memset(ring, 0, sizeof(ring));
        memset(&fineDrawn, 0, sizeof(fineDrawn));
        memset(&fineHidden, 0, sizeof(fineHidden));
        memset(roomSize, 0, sizeof(roomSize));
        memset(roomFree, 0, sizeof(roomFree));
        prQuietTo = prAfterHidden = prOnline = prHidden = 0;
#ifdef PPS3_CENSUS
        cen::reset();
#endif
        if (cfg.timing)
            pmStart();
        prPass = prRun = prPadPasses = prVis = prOtherTok = prNoRegs = prShows = prShowMiss = prReplaced = prLateGpu = 0;
        prRenders = prFfe0 = prF000 = 0;
        prLastWs = prLastRetrace = prSpan2 = prOnTime = prLater = 0;
        for (u32 i = 0; i < 4; ++i)
            prSlotPass[i] = 0;
        prDelay = -1;
        prLead = 0;
        ++prMatch;
        prArmed = 1;
#ifdef PPS3_SELFTEST
        rbt::begin();
#endif
    } else if (!match && prArmed) {
        prArmed = 0;
        pmStop();
        prWrite();
#ifdef PPS3_SELFTEST
        rbt::report();
#endif
    }
    if (!prArmed)
        return;
    const u32 id = ++prPass;
    Pass& r = ring[id & 7];
    r.id = 0;
    r.pad = prLastPad;
    r.top = t;
    r.rend = r.done = r.ready = r.work = r.fin = r.ws = 0;
    r.kind = id == prAfterHidden ? 2 : 0;
    r.vi = prVis;
    r.id = id;
    prTaken = 0;
    if (id == 240)
        noteRoom();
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
    if (sessionMode())
        prOnline = 1;  // the session's match (sessionMode: PPS1 leaves the match to the session)
}

// Loop top done (after the session's wait, if any): the frame's work starts.
void prTopDone()
{
    if (!prArmed)
        return;
    prRun = OSGetTick();
#ifdef PPS3_CENSUS
    if (pmOn)
        pmRead(pmAt);
#endif
    Pass& r = ring[prPass & 7];
    prAdd(H_HOLD, prRun - r.top);
    if (!prTaken && r.pad)
        prAdd(H_AGE, r.top - r.pad);  // no session input this pass (offline): the loop top's sample
#ifdef PPS3_CENSUS
    if (!cfg.timing || prOnline)
        return;
    if (prPass >= 240 && prPass % 60 == 45 && prPass > prQuietTo && hide()) {
        r.kind = 1;
        prAfterHidden = prPass + 1;
        ++prHidden;
    }
    cen::topDone();
#endif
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
bool probeDrawHooked() { return prAt[1] == 0x800173FC && prAt[4] == 0x80017470; }
namespace {

#endif
#if defined(PPS3_TESTLINK) && !defined(PPS3_DEBUG)
// Lightweight pad-copy-to-TV latency probe (test builds only, 0 bytes in release): measures
// age (pad copy -> input taken), frame (input taken -> next loop top), lost (next loop top -> TV
// retrace), and e2e (pad copy -> TV retrace) in both online rollback matches and offline matches
// with "lowLatencyOffline": true, and writes one summary line into ppw_results.txt.
struct LatStat {
    u32 n, sum, max;  // us
};
struct LatPass {
    u32 id, top, pad, take;
};
LatStat latAge, latFrame, latLost, latE2e;
LatPass latRing[16];
u32 latPadByFrame[16];
volatile u32 latArmed, latLastPad, latSlotPass[4];
u32 latPass, latDrawn, latModeEnd;
int latDelay = -1;
bool latTried, latOnline;

void latAdd(LatStat& s, u32 ticks)
{
    const u32 us = ticks / 243 * 4;
    if (us > s.max)
        s.max = us;
    ++s.n;
    s.sum = s.sum + us < s.sum ? 0xFFFFFFFFu : s.sum + us;
}
LatPass* latFind(u32 id)
{
    LatPass* r = &latRing[id & 15];
    return id && r->id == id ? r : 0;
}
void latOnPad(unsigned*) { latLastPad = OSGetTick(); }
void latOnCopy(unsigned slot)
{
    if (latArmed && slot < 4)
        latSlotPass[slot] = latDrawn;
}
void latOnRetrace(unsigned*)
{
    if (!latArmed)
        return;
    const u32 t = OSGetTick();
    const unsigned char* fb = llFrameBuffer();
    const u32 n = fb ? fb[4] : 0;
    if (n < 2 || n > 4)
        return;
    const u32 next = fb[5] == 0xF0 ? 0 : (fb[5] + 1u) % n;
    const u32 id = latSlotPass[next];
    if (*(const u32*)(fb + 0xC + 8 * next) != 2 || !id)
        return;
    latSlotPass[next] = 0;
    const LatPass* r = latFind(id);
    const LatPass* end = latFind(id + 1);
    if (!r)
        return;
    if (end) {
        if (r->take)
            latAdd(latFrame, end->top - r->take);
        latAdd(latLost, t - end->top);
    }
    if (r->pad)
        latAdd(latE2e, t - r->pad);
}
void latInstall()
{
    latTried = true;
    if (!plugHost || plugHost->version < 7)
        return;
    typedef u32 (*HeapFreeFn)(int);
    const HeapFreeFn heapFree = (HeapFreeFn)0x80024A34;
    llCopyHook = latOnCopy;
    if (heapFree(0x3C) >= 1536 && !hookSafe(0x8002BA88, latOnPad))
        hookSafe(0x8002BA8C, latOnPad);
    if (heapFree(0x3C) >= 1536)
        hookSafe(0x80023CA8, latOnRetrace);
}
void latTop(bool active, bool online, int delay)
{
    if (!latTried)
        latInstall();
    const u32 t = OSGetTick();
    if (active && !latArmed) {
        memset(&latAge, 0, sizeof(latAge));
        memset(&latFrame, 0, sizeof(latFrame));
        memset(&latLost, 0, sizeof(latLost));
        memset(&latE2e, 0, sizeof(latE2e));
        memset(latRing, 0, sizeof(latRing));
        memset(latPadByFrame, 0, sizeof(latPadByFrame));
        for (u32 i = 0; i < 4; ++i)
            latSlotPass[i] = 0;
        latPass = latDrawn = latModeEnd = 0;
        latOnline = online;
        latDelay = delay;
        latArmed = 1;
    } else if (!active && latArmed) {
        latArmed = 0;
        const u32 aa = latAge.n ? latAge.sum / latAge.n : 0, fa = latFrame.n ? latFrame.sum / latFrame.n : 0,
                  la = latLost.n ? latLost.sum / latLost.n : 0, ea = latE2e.n ? latE2e.sum / latE2e.n : 0;
        char line[220];
        sprintf(line, "latency: n %u; age %u.%02u (max %u.%02u), frame %u.%02u (max %u.%02u), lost %u.%02u (max %u.%02u), e2e %u.%02u (max %u.%02u) ms (lowlat %u, delay %d)",
                latE2e.n, aa / 1000, aa % 1000 / 10, latAge.max / 1000, latAge.max % 1000 / 10,
                fa / 1000, fa % 1000 / 10, latFrame.max / 1000, latFrame.max % 1000 / 10,
                la / 1000, la % 1000 / 10, latLost.max / 1000, latLost.max % 1000 / 10,
                ea / 1000, ea % 1000 / 10, latE2e.max / 1000, latE2e.max % 1000 / 10, latModeEnd, latDelay);
        sessionKeepResult(line, !latOnline);
    }
    if (!latArmed)
        return;
    const u32 id = ++latPass;
    LatPass& r = latRing[id & 15];
    r.id = 0;
    r.top = t;
    r.pad = online ? 0 : latLastPad;
    r.take = online ? 0 : t;
    r.id = id;
    if (!online && r.pad)
        latAdd(latAge, t - r.pad);
    latModeEnd = llMode();
    if (online)
        latDelay = delay;
}
}  // namespace
void latTake(u32 head, u32 delay)
{
    if (!latArmed)
        return;
    const u32 t = OSGetTick();
    latPadByFrame[head & 15] = latLastPad;
    const u32 used = delay == 0 ? latLastPad : (head >= delay ? latPadByFrame[(head - delay) & 15] : 0);
    LatPass& r = latRing[latPass & 15];
    if (!r.take && used) {
        r.pad = used;
        r.take = t;
        latAdd(latAge, t - used);
    }
}
namespace {
#endif
// Each pass of the main loop: low latency on while the session's match runs (and optionally offline
// matches when "lowLatencyOffline": true), then step().
void mainStep()
{
    const BoSession* s = phase == SESSION || phase == PPO ? sessionHandle() : 0;
    const bool onlineRunning = s && s->phase == BO_PH_RUNNING;
    const bool offlineRunning = !onlineRunning && cfg.lowLatOffline && !sessionMode() && inMatch();
    llPaced(onlineRunning && s->run.guesses);
    llLoopTop(onlineRunning || offlineRunning);
    if (offlineRunning)
        llPadPass();
#ifdef PPS3_DEBUG
    prTop();
#ifdef PPS3_AUTOPLAY
    autoplay::top();
#endif
#ifdef PPS3_SELFTEST
    rbt::top();
#endif
    step();
    prTopDone();
#elif defined(PPS3_TESTLINK)
    latTop(onlineRunning || offlineRunning, onlineRunning, onlineRunning ? s->run.delay : -1);
    step();
    if (latArmed && llWillDraw())
        latDrawn = latPass;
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
