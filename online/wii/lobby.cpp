// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// lobby.cpp: P+'s offline Versus menus as Brawl Online's lobby (online/match/bo_session.h) needs them:
// our lock-in read from the character select, and the host's match setup written into the game
// before sqVsMelee's own setup builds the match from it, as PPOnline writes SESSION's before the
// same setup (docs/S4_MENUS_RESEARCH.md section 3, docs/S4_DESIGN.md "The lobby glue"). Part of
// PPWNET_main.rel; session.cpp calls it.
//
// Ported from Brawl Online's PPOnline (upstream game-code/PPOnline, MIT; see NOTICE), cited below
// by file and line at 9e3d7a6: online_match.cpp (OMA) setupMatch 486-741, keepPortValues 169-180,
// slotColours 427-445, sameLook 351-354, setTagCostumes 384-401, setAltCostumes 406-411, noPause
// 1208-1224, clientPause's START strip 1694-1699; online_menu.cpp (OME) lockIn 789-847, the Code
// Menu walk 1188-1252, codeMenuSelect 1261-1270, codeMenuOff 1586-1591, runbackOff 1603-1607,
// readCodeMenuDefaults 1610-1613, saveRules / restoreRules 1636-1668, applyRules 1740-1807;
// build.cpp setStageAlternate 761-766 and P+'s alt words 597-599. What is left out, and why, is in
// docs/S4_DESIGN.md.

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef signed char s8;

extern "C" {
#include <string.h>
int sprintf(char* out, const char* fmt, ...);
}
#include "lobby.h"

namespace {

// MEM1, and MEM2 below IOS's part (as session.cpp's validAddr)
bool isPtr(u32 a) { return (a >= 0x80000000 && a < 0x817FFF00) || (a >= 0x90000000 && a < 0x935FFF00); }
u32 rd32(u32 a) { return isPtr(a) && !(a & 3) ? *(volatile u32*)a : 0; }

u8* gg(u32 off)
{
    const u32 p = rd32(rd32(0x805A00E0) + off);  // g_GameGlobal
    return isPtr(p) ? (u8*)p : 0;
}
u8* setRule() { return gg(0x1C); }
u8* menuRecord()
{
    u8* rec = gg(0x24);
    return rec ? rec + 0x810 : 0;
}
u8* stageSelData() { return gg(0x14); }  // +0x22 the pick, +0x25 P+'s hazard switch

const u32 SEL_PLAYERS = 0xB8, PLAYER_SIZE = 0x5C, MM_PLAYERS = 0x98, SEL_TEAMS = 0x33, SEL_CSS = 0x0A;
const u32 PPLUS_ALT_WORDS = 0x901C4618, PPLUS_ALT_STEP = 0x5C;  // build.cpp:597-599
const u32 TAG_COSTUME_TAG = 0x804E0774, TAG_COSTUME_RELOAD = 0x804E025C;
const u8 TAG_NONE = 0x78;
const u32 ASL_HOOK = 0x800B99FC, ASL_BUTTONS = 0x800B9EA2;  // P+'s ASL Helper (build.cpp:696)
const u32 CAMERA_MANAGER = 0x80019FA4, CAMERA_ASPECT = 0x8001A108;
const u32 PPLUS_PAUSE_OFF = 0x80584084, PPLUS_PAUSE_HOLD = 0x80584080, PPLUS_PAUSE_HOLD_FRAMES = 50;
const u32 CODE_MENU = 0x804E0000, CODE_MENU_MAX = 0x10000;
const u32 CODE_MENU_MAIN_PAGE = CODE_MENU + 4, CODE_MENU_PAGE_HEADER = 0x14;
const int CODE_MENU_LINES = 96;  // P+'s 85 and a few more (OME:1170)
const u32 CM_RUNBACK_OFF = 0x804E0008, CM_SKIP_RESULTS_OFF = 0x804E000C;
const u32 SLOT_COLOUR_LINES = 0x804E02F4;
const int SLOT_COLOURS = 13;
// PortValues (ppom.h:421-440): flags, rumble, the tag's name, its layout, stocks, slot colour, controller
const int LAYOUT_SIZE = 0x2D;
const u32 PV_LAYOUT = 0x0C, PV_SLOT_COLOUR = 0x3A, PV_CONTROLLER = 0x3B;
const u8 PV_TAG = 1, PV_WII = 1;
const u8 COSTUME_ALT_Z = 0x40, COSTUME_ALT_R = 0x80, COSTUME_COLOUR = 0x1F;
const int HAZARD = 0x25, ITEM_SWITCH = 8, RULE_SAVED = 0x20;
const u8 PPLUS_ITEM_SWITCH[8] = {0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

u32 cmDefault[CODE_MENU_LINES];
int cmDefaults;
u32 cmSaved[CODE_MENU_LINES];
int cmSavedCount = -1;
bool haveSaved;
u8 savedRule[RULE_SAVED], savedItemFrequency, savedItemSwitch[8], savedHazard, savedRunback[2];
// the match lobbyApply set up: each port's pad and controls (OMA:149-158)
bool layoutsOn;
u8 portPad[4] = {0, 1, 2, 3};
u8 portLayout[4][LAYOUT_SIZE];
u8 portHasLayout[4];

// ---- the Code Menu (OME:1150-1252)

u32 codeMenuText(u32 p) { return ((u32)((u8*)p)[5] << 8) | ((u8*)p)[6]; }

bool codeMenuLine(u32 p)
{
    u8* l = (u8*)p;
    u32 size = *(u16*)l, type = l[2], text = codeMenuText(p);
    if ((size & 3) || size < 0x20 || size > 0x1000 || p + size > CODE_MENU + CODE_MENU_MAX) return false;
    if (type > 2 || text < 0x1C || text >= size) return false;
    u32 options = *(u32*)(l + 0x18);
    if (type == 0 ? (options < CODE_MENU || options >= CODE_MENU + CODE_MENU_MAX) : text != 0x20) return false;
    const char* t = (const char*)l + text;
    if (!((t[0] >= 'A' && t[0] <= 'Z') || (t[0] >= 'a' && t[0] <= 'z'))) return false;
    for (u32 i = 0; text + i < size && t[i]; i++) {
        if (t[i] == '%') return true;
        if ((u8)t[i] < 0x20 || (u8)t[i] >= 0x7F) return false;
    }
    return false;
}

u32 codeMenuNext(u32 p)
{
    const u32 end = CODE_MENU + CODE_MENU_MAX - 0x20;
    u32 q;
    if (p) {
        q = p + *(u16*)p;
    } else {
        q = *(u32*)CODE_MENU_MAIN_PAGE;
        if (q < CODE_MENU + 0x40 || q >= end || (q & 3) || *(u16*)q != 0) return 0;
    }
    while (q < end) {
        bool page = *(u16*)q == 0;
        if (page) q += CODE_MENU_PAGE_HEADER;
        u32 size = *(u16*)q, type = ((u8*)q)[2];
        if (size < 8 || (size & 3) || type > 8 || q >= end) return 0;
        if (type <= 2 && codeMenuLine(q)) return q;
        q += size;
    }
    return 0;
}

// mode 0: save the values, 1: put the defaults in, 2: put the saved values back, 3: read the defaults
int codeMenuLines(int mode)
{
    int n = 0;
    for (u32 p = codeMenuNext(0); p && n < CODE_MENU_LINES; p = codeMenuNext(p)) {
        u32* value = (u32*)(p + 8);
        if (mode == 0) cmSaved[n] = *value;
        else if (mode == 1) *value = n < cmDefaults ? cmDefault[n] : *(u32*)(p + 0x10);
        else if (mode == 2) { if (n < cmSavedCount) *value = cmSaved[n]; }
        else cmDefault[n] = *(u32*)(p + 0x10);
        n++;
    }
    return n;
}

void codeMenuSelect(const char* name, u32 value)
{
    const u32 len = (u32)strlen(name);
    for (u32 p = codeMenuNext(0); p; p = codeMenuNext(p)) {
        if (((u8*)p)[2] != 0) continue;
        if (memcmp((const char*)p + codeMenuText(p), name, len) != 0) continue;
        *(u32*)(p + 8) = value;
        return;
    }
}

// ---- the match's rules: OME applyRules (1740-1807) for P+ (Build::lCancelRules, no special rows,
// no stock control), from mm's rules or, without them, P+'s competitive set

bool hazardsOn(const MmRules* ru, int kind)  // ppom.h:714-721
{
    bool listed = false;
    for (int i = 0; i < MM_HAZARD_STAGES && ru->hazard_stages[i]; i++) {
        if (ru->hazard_stages[i] == kind) listed = true;
    }
    return (ru->hazards != 0) != listed;
}

int applyRules(int stageKind, const MmRules* ru, bool direct)
{
    static const u8 PPLUS_RULE[16] = {0x00, 0x00, 0x01, 0x00, 0x04, 0x00, 0x0A, 0x00,
                                      0x08, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
    u8* r = setRule();
    u8* m = menuRecord();
    u8* st = stageSelData();
    if (!r || !m) return -1;
    memcpy(r, PPLUS_RULE, sizeof(PPLUS_RULE));
    for (int i = 0; i < 8; i++) r[0x18 + i] = 0;  // the Special Versus rows
    if (ru) {
        r[2] = (u8)((r[2] & ~7) | (ru->style & 7));
        r[4] = ru->stocks;
        r[6] = ru->damage_ratio;
        r[8] = ru->time_minutes;
        r[9] = ru->team_attack ? 1 : 0;
        r[0xA] = ru->pause_normal ? 1 : 0;
        r[0xB] = ru->auto_l_cancel ? 1 : 0;
        r[0xC] = ru->input_assist ? 1 : 0;
        r[5] = 0;
        m[0] = ru->item_frequency;
        memcpy(m + ITEM_SWITCH, ru->item_switch, 8);
        if (st) st[HAZARD] = hazardsOn(ru, stageKind) ? 0 : 1;
    } else {
        r[0xA] = direct ? 1 : 0;  // pause only in Direct
        m[0] = 0;
        memcpy(m + ITEM_SWITCH, PPLUS_ITEM_SWITCH, sizeof(PPLUS_ITEM_SWITCH));
        if (st) st[HAZARD] = 1;
    }
    const int lines = codeMenuLines(1);  // every Code Menu line at its default
    codeMenuSelect("Code Menu Activation", 2);  // codeMenuOff
    codeMenuSelect("Autosave Replays", 0);
    // ON, unlike PPOnline (which skips the results with its own state-10 hook, afterMatch ->
    // backToCss): P+'s End Match code (CodeMenu.asm, hook 0x806D4850) then takes sqVsMelee from
    // state 10 to 13, straight back to the CSS, as Brawl Online does. The results screen would wait
    // for the opponent's panel, whose controller is not on this machine, and shows no stats.
    // Brawl Online's setup key holds this line's default, so the value cannot fail the barrier.
    codeMenuSelect("Autoskip Results Screen", 1);
    *(volatile u8*)CM_RUNBACK_OFF = 1;  // runbackOff
    *(volatile u8*)CM_SKIP_RESULTS_OFF = 1;
    return lines;
}

void saveRules()
{
    u8* r = setRule();
    u8* m = menuRecord();
    u8* st = stageSelData();
    if (!r || !m || !st || haveSaved) return;
    memcpy(savedRule, r, sizeof(savedRule));
    savedItemFrequency = m[0];
    memcpy(savedItemSwitch, m + ITEM_SWITCH, sizeof(savedItemSwitch));
    savedHazard = st[HAZARD];
    cmSavedCount = codeMenuLines(0);
    savedRunback[0] = *(u8*)CM_RUNBACK_OFF;
    savedRunback[1] = *(u8*)CM_SKIP_RESULTS_OFF;
    haveSaved = true;
}

u32* slotColourLine(int port)
{
    u32 l = *(u32*)(SLOT_COLOUR_LINES + 4 * port);
    if (l < CODE_MENU || l + 0x14 > CODE_MENU + CODE_MENU_MAX || (l & 3)) return 0;
    return (u32*)l;
}

// OMA slotColours: each player's pick, else their port's colour, or the first nobody has
void slotColours(const BoMatchSetup* st, int n)
{
    s8 colour[4] = {-1, -1, -1, -1};
    bool used[SLOT_COLOURS] = {};
    for (int i = 0; i < n; i++) {
        u8 c = st->players[i].pv[PV_SLOT_COLOUR];
        if (!st->players[i].present || c == 0 || c > SLOT_COLOURS) continue;
        colour[i] = (s8)(c - 1);
        used[c - 1] = true;
    }
    for (int i = 0; i < n; i++) {
        if (!st->players[i].present || colour[i] >= 0) continue;
        int c = i;
        for (int d = 0; d < 4 && used[c]; d++) c = d;
        colour[i] = (s8)c;
        used[c] = true;
    }
    for (int i = 0; i < 4; i++) {  // OME setSlotColour (1304-1308)
        u32* l = slotColourLine(i);
        if (l) l[2] = colour[i] >= 0 && colour[i] < SLOT_COLOURS ? (u32)colour[i] : l[4];
    }
}

// Orca's LayoutByte (OMA:160-165)
u8 layoutByte(int i, u8 v, u8 def)
{
    if (i == 0x0B || i == 0x2C) return v & 0xF0;
    if (i == 0x1F) return v & 0xC3;
    return v <= 0x0E ? v : def;
}

int players(const BoMatchSetup* st) { return st->num_players < 4 ? st->num_players : 4; }

typedef void* (*GetCameraManagerFn)();
typedef void (*SetCameraAspectFn)(void* mgr, int standard);

}  // namespace

int lobbyScene()
{
    const u32 mgr = rd32(0x805A0060);  // gfSceneManager: +4 the scene, +0x10 the sequence, each's +0 its name
    const u32 scene = rd32(rd32(mgr + 4)), seq = rd32(rd32(mgr + 0x10));
    if (!isPtr(seq) || strcmp((const char*)seq, "sqVsMelee") != 0)
        return LOBBY_AWAY;
    if (!isPtr(scene))
        return LOBBY_OTHER;
    if (strcmp((const char*)scene, "scSelctCharacter") == 0)  // (the game's spelling)
        return LOBBY_CSS;
    return strcmp((const char*)scene, "scSelStage") == 0 ? LOBBY_SSS : LOBBY_OTHER;
}

const char* lobbyCssLock(unsigned pad, unsigned game, unsigned short stage, BoLock* out, unsigned* port, unsigned* padOut)
{
    u8* sel = gg(0x10);  // gmSelCharData
    if (!sel) return "no character select data";
    int me = -1;
    for (int i = 3; i >= 0; i--) {  // a human (state 0), the one on `pad` first, else the lowest port
        const u8* p = sel + SEL_PLAYERS + i * PLAYER_SIZE;
        if (p[1] == 0 && (me < 0 || p[7] == pad || sel[SEL_PLAYERS + me * PLAYER_SIZE + 7] != pad))
            me = i;
    }
    if (me < 0) return "no human player on the character select";
    const u8* p = sel + SEL_PLAYERS + me * PLAYER_SIZE;
    if (!bo_valid_char_kind(p[0])) return "the character is not one Brawl Online plays (pick one, not RANDOM)";
    const u32 alt = rd32(PPLUS_ALT_WORDS + (u32)me * PPLUS_ALT_STEP);  // P+ wrote them as its CSS was left
    memset(out, 0, sizeof(*out));
    out->ready = 1;
    out->css = sel[SEL_CSS + me * 4];
    out->kind = p[0];
    out->costume = (u8)((p[5] & COSTUME_COLOUR) | (alt == 1 ? COSTUME_ALT_Z : alt == 2 ? COSTUME_ALT_R : 0));
    out->stage = stage;
    out->asl_high = 1;  // lobbyApply writes the asl word's buttons above its byte too (aslButtons)
    out->game = game;
    out->team = BO_NO_TEAM;
    // pv: no tag (flags 0: the default layout, no name), the port's own slot colour, and a GameCube
    // controller: the session writes our input into the GameCube pad of our port
    *port = (unsigned)me;
    *padOut = p[7];
    return 0;
}

unsigned char* lobbyStageSel() { return stageSelData(); }

unsigned short lobbyPickAsl()
{
    if ((*(volatile u32*)ASL_HOOK >> 26) != 18) return 0;  // no ASL Helper (build.cpp:697)
    const u16 b = *(volatile u16*)ASL_BUTTONS;
    // PPOM::aslButtons the other way: a secret list's entry (0x8000 L, 0x4000 R, + its index) is
    // ASL_SECRET; else the buttons held on the pick, without A (OME aslHeld)
    if (b & 0xC000) return (u16)(0x80 | ((b & 0x8000) ? 0x40 : 0) | (b & 0x3F));
    return (u16)(b & 0x1E7F);
}

int lobbyReadDefaults()
{
    if (cmDefaults <= 0) cmDefaults = codeMenuLines(3);
    return cmDefaults;
}

void lobbyApply(const BoMatchSetup* st, const MmRules* rules, bool direct)
{
    u8* sel = gg(0x10);
    if (!sel) {
        lobbyLog("lobby: no character select data: the setup is not written");
        return;
    }
    saveRules();
    const int n = players(st);
    // OMA:525-567: every record from one template, then each player's character, human, costume,
    // pad (the port's GameCube pad, or its Wii Remote pad for PV_WII), no team; the rest "none"
    static const u8 TEMPLATE[PLAYER_SIZE] = {
        0x3E, 0x03, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0x78, 0, 0, 0, 0, 0, 0, 0x08, 0, 0, 0, 0, 0, 0x96};
    u8 alt[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; i++) {
        const bool here = i < n && st->players[i].present;
        portPad[i] = (u8)(here && (st->players[i].pv[PV_CONTROLLER] & PV_WII) ? i + 4 : i);
        u8* p = sel + SEL_PLAYERS + i * PLAYER_SIZE;
        memcpy(p, TEMPLATE, PLAYER_SIZE);
        if (here) {
            const BoSetupPlayer& pl = st->players[i];
            alt[i] = pl.costume & (COSTUME_ALT_Z | COSTUME_ALT_R);
            p[0x00] = pl.kind;
            p[0x01] = 0;
            p[0x05] = pl.costume & COSTUME_COLOUR;
            p[0x07] = portPad[i];
            p[0x0B] = 0;
        } else {
            p[0x00] = 0x28;
            p[0x01] = 3;
        }
    }
    // P+'s alt words and tag costumes for all four slots (OMA:569-601): no tags, nothing kept loaded
    for (int i = 0; i < 4; i++) {
        *(volatile u32*)(PPLUS_ALT_WORDS + i * PPLUS_ALT_STEP) = alt[i] == COSTUME_ALT_Z ? 1 : alt[i] == COSTUME_ALT_R ? 2 : 0;
        *(volatile u8*)(TAG_COSTUME_TAG + i) = TAG_NONE;
        *(volatile u8*)(TAG_COSTUME_RELOAD + i) = 0;
    }
    sel[SEL_TEAMS] = 0;
    // the alternate stage (OMA:619): PPOM::aslButtons
    const u16 asl = (st->asl & 0x80) ? (u16)(((st->asl & 0x40) ? 0x8000 : 0x4000) + (st->asl & 0x3F)) : (u16)(st->asl & 0x1F7F);
    if ((*(volatile u32*)ASL_HOOK >> 26) == 18) *(volatile u16*)ASL_BUTTONS = asl;
    // keepPortValues (OMA:169-180): a tag's layout, sanitised, for each port whose player has one
    const u8* def = (const u8*)0x80406938;
    for (int i = 0; i < 4; i++) {
        portHasLayout[i] = i < n && st->players[i].present && (st->players[i].pv[0] & PV_TAG) ? 1 : 0;
        for (int k = 0; k < LAYOUT_SIZE; k++)
            portLayout[i][k] = portHasLayout[i] ? layoutByte(k, st->players[i].pv[PV_LAYOUT + k], def[k]) : def[k];
    }
    layoutsOn = true;
    const int lines = applyRules(st->stage, rules, direct);
    slotColours(st, n);
    // every machine's camera framed for 16:9 (OMA:620-635)
    ((SetCameraAspectFn)CAMERA_ASPECT)(((GetCameraManagerFn)CAMERA_MANAGER)(), 0);
    char line[200];
    sprintf(line, "lobby: game %u written for the setup: stage %x asl %x, P1 %x/%x, P2 %x/%x, rules %s, %d Code Menu lines at "
                  "their defaults, tag layouts %u%u",
            st->game, st->stage, asl, st->players[0].kind, st->players[0].costume, st->players[1].kind, st->players[1].costume,
            rules ? "from mm" : "P+'s competitive set", lines, portHasLayout[0], portHasLayout[1]);
    lobbyLog(line);
}

void lobbyAfterSetup(const BoMatchSetup* st)
{
    u8* mm = gg(0x08);  // gmGlobalModeMelee
    if (!mm) return;
    const int n = players(st);
    // the controller numbers follow the in-game ports: pad + 1 (OMA:657-662)
    for (int i = 0; i < n; i++) {
        if (st->players[i].present) mm[MM_PLAYERS + i * PLAYER_SIZE + 0x07] = (u8)(portPad[i] + 1);
    }
    // colour clash: a later player with the same look is shaded (OMA:717-725, sameLook 351-354)
    static const u8 SHADES[4] = {0, 3, 1, 2};
    for (int i = 0; i < n; i++) {
        if (!st->players[i].present) continue;
        const u8 ci = st->players[i].costume;
        int same = 0;
        for (int j = 0; j < i; j++) {
            const u8 cj = st->players[j].costume;
            const u8 ai = ci & (COSTUME_ALT_Z | COSTUME_ALT_R), aj = cj & (COSTUME_ALT_Z | COSTUME_ALT_R);
            if (st->players[j].present && st->players[j].kind == st->players[i].kind && ai == aj &&
                (ai != 0 || (ci & COSTUME_COLOUR) == (cj & COSTUME_COLOUR)))
                same++;
        }
        mm[MM_PLAYERS + i * PLAYER_SIZE + 0x0A] = SHADES[same];
    }
}

bool lobbyRestore()
{
    layoutsOn = false;
    u8* r = setRule();
    u8* m = menuRecord();
    u8* st = stageSelData();
    if (!r || !m || !st || !haveSaved) return false;
    memcpy(r, savedRule, sizeof(savedRule));
    m[0] = savedItemFrequency;
    memcpy(m + ITEM_SWITCH, savedItemSwitch, sizeof(savedItemSwitch));
    st[HAZARD] = savedHazard;
    codeMenuLines(2);
    *(u8*)CM_RUNBACK_OFF = savedRunback[0];
    *(u8*)CM_SKIP_RESULTS_OFF = savedRunback[1];
    haveSaved = false;
    return true;
}

const unsigned char* lobbyPadLayout(int player)
{
    return layoutsOn && player >= 0 && player < 4 && portHasLayout[player] ? portLayout[player] : 0;
}

void lobbyNoPause(unsigned char* pads)
{
    *(volatile u32*)PPLUS_PAUSE_OFF = 0;
    for (u32 pad = 0; pad < 4; pad++)
        *(volatile u32*)(PPLUS_PAUSE_HOLD + 8 * pad) = PPLUS_PAUSE_HOLD_FRAMES;
    for (u32 port = 0; port < 4; port++) {
        u32* f = (u32*)(pads + port * BO_PAD_SIZE);  // current, current2, held, pressed, released, pressed2
        for (int i = 0; i < 6; i++)
            f[i] &= ~0x1000u;  // START
    }
}
