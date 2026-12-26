// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// PPWCHAT.rel: Brawl Online's chat on the Wii. Its own
// module, linked into the Network heap by the main module (chat_load.cpp) when ppw_net.json says
// "chat": true: the chat member (online/chat: chat.c, chat_crypto.c, chat_text.c, the vendored
// Monocypher, behind chat_member.c's table, chat_api.h) and the drawing of its lines on the online CSS.
// Nothing here is in PPWNET_main.rel, which has no room for it (its 384 KB read buffer).
//
// The drawing is PPOnline's recipe (upstream game-code/PPOnline/source/match_hud.cpp): ms::CharWriter
// and the resident system font (kind 4), a 640x480 orthographic space, text 3/4 as wide in 16:9, a
// code point missing from the font's character map drawn as '?'. From this module's own inline hook in
// gfApplication's frame (fn_8001789C) at 0x80017934 (`lbz r0, 0xED(r30)`): after the frame is rendered
// (gfTaskScheduler::render, 0x80017928, P+'s Code Menu's hook) and its post-render callbacks
// (0x8001792C/30, PPOnline's hook), before the keep-buffer copy and gfKeepFrameBuffer::render. The
// hook is written by this module, not sy_core (only plugins get its CoreApi, at boot): a stub in MEM1
// (the Thread heap, within a branch's reach of the DOL) saves the registers, calls draw() in MEM2 and
// runs the instruction it replaced. It is installed from a loop top on the menus 2 s after the module
// links, never at link time (a hook made right after a module load met a stale
// instruction cache line).
//
// Shown only when the main module says the player is on an online CSS (LOCAL.screen 2 or 4) and the
// scene is scSelctCharacter. In an online match only the ping is drawn (the host's ping_ms). Compiled with hardware floats (the game's GX and MTX
// functions take float arguments in FPRs); the rest of the module is soft-float C with no floats.
//
// Quick chat (upstream core/src/Online/QuickChat.cpp, core/ui/src/QuickChatUI.cpp): the 16 messages
// from /Project+/quick-chat.json (the installer copies Brawl Online's, else the defaults), on the
// GameCube controllers' D-pad while quick chat can be used. A second hook, at the end of
// gfPadSystem::updateSystem (0x8002A4D8), sees each frame's buttons before PPOnline's tick and the
// scene do: it notes the presses and takes the D-pad (and B while a group is open) out of every pad
// status the game reads, as PPOnline takes START out on the online CSS; the press that sends goes to
// chat_send at once. The menu is drawn by the draw hook over the CSS, as Brawl Online draws it. The
// ignore list is /Project+/chat-hidden.json (the installer copies Brawl Online's): an ignored player's
// lines are not drawn, and with everyone else ignored nothing is.

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef signed char s8;

extern "C" {
#include "../chat/chat_member.h"
int sprintf(char* out, const char* fmt, ...);
u32 OSGetTick(void);
void DCFlushRange(void* p, u32 n);
void ICInvalidateRange(void* p, u32 n);
void* memset(void* p, int c, unsigned long n);
void* memcpy(void* d, const void* s, unsigned long n);
int strcmp(const char* a, const char* b);
void* FAFopen(const char* path, const char* mode);
int FAFread(void* buf, u32 size, u32 count, void* handle);
int FAFclose(void* handle);
extern char MOD_PATCH_DIR[0x18];  // "/Project+/"
}

namespace {

const PpwChatHost* host;
bool shown;      // this frame: on an online CSS, not in a match
bool inMatch;    // this frame: an online match is being played (the ping is drawn over it)
u32 frames;      // loop tops since the module was linked
bool hookTried;

// ---- the hook

typedef void* (*AllocFn)(int heap, u32 size);
typedef void (*FreeFn)(void* p);
typedef void* (*NewFn)(u32 size);
typedef int (*DisableFn)();
typedef void (*RestoreFn)(int level);
const AllocFn HEAP_ALLOC = (AllocFn)0x800249E4;         // gfHeapManager::alloc(HeapType, u32)
const FreeFn HEAP_FREE = (FreeFn)0x80024A4C;            // gfHeapManager::free
const NewFn OPERATOR_NEW = (NewFn)0x8000C8AC;           // operator new(u32): the default heap
const DisableFn OS_DISABLE = (DisableFn)0x801DCF10;     // OSDisableInterrupts
const RestoreFn OS_RESTORE = (RestoreFn)0x801DCF38;     // OSRestoreInterrupts
const int HEAP_THREAD = 0x3A;                           // MEM1 (PPS1 makes its thunks there too)
const int HEAP_NETWORK = 6, HEAP_MENU_INSTANCE = 0x2A;
const u32 DRAW_AT = 0x80017934;
const u32 DRAW_WORD = 0x881E00ED, DRAW_NEXT = 0x5400FFFF;  // lbz r0, 0xED(r30); rlwinm. r0, r0, 31, 31, 31
// gfPadSystem::updateSystem's end, after the pads are merged and the motors updated: `li r0, 0`
// before its epilogue (`addi r11, r1, 0x20`). Its only way out; PPOnline replaces the function's
// first instruction (sy_core's syReplaceFunc) and calls this body before its own tick.
const u32 PADS_AT = 0x8002A4D8;
const u32 PADS_WORD = 0x38000000, PADS_NEXT = 0x39610020;
const u32 HOOK_AFTER = 120;                             // loop tops on the menus before the hooks are written

void say(const char* line) { host->log(line); }

extern "C" void ppwchat_draw();
extern "C" void ppwchat_pads();

// An inline hook at `at`, whose two words must be `word` and `next` (else another code hooks it, and
// nothing is written): a stub in MEM1 with a frame of 0x90 bytes (back chain, the callee's LR slot,
// r0, LR, CTR, CR, XER, r3-r31) calls fn through CTR, puts everything back, runs the replaced
// instruction and goes on to the next one.
bool installHook(const char* what, u32 at, u32 word, u32 next, void (*fn)())
{
    char line[160];
    volatile u32* code = (volatile u32*)at;
    if (code[0] != word || code[1] != next) {
        sprintf(line, "chat: no %s hook: %08x holds %08x %08x, not %08x %08x (another code hooks it)", what, at, code[0],
                code[1], word, next);
        say(line);
        return false;
    }
    const u32 f = (u32)fn;
    const u32 words[] = {
        0x9421FF70,                          // stwu r1, -0x90(r1)
        0x90010008,                          // stw r0, 0x08(r1)
        0x7C0802A6, 0x9001000C,              // mflr r0; stw r0, 0x0C(r1)
        0x7C0902A6, 0x90010010,              // mfctr r0; stw r0, 0x10(r1)
        0x7C000026, 0x90010014,              // mfcr r0; stw r0, 0x14(r1)
        0x7C0102A6, 0x90010018,              // mfxer r0; stw r0, 0x18(r1)
        0xBC61001C,                          // stmw r3, 0x1C(r1)
        0x3D800000 | (f >> 16),              // lis r12, fn@h
        0x618C0000 | (f & 0xFFFF),           // ori r12, r12, fn@l
        0x7D8903A6, 0x4E800421,              // mtctr r12; bctrl
        0xB861001C,                          // lmw r3, 0x1C(r1)
        0x80010018, 0x7C0103A6,              // lwz r0, 0x18(r1); mtxer r0
        0x80010014, 0x7C0FF120,              // lwz r0, 0x14(r1); mtcrf 0xFF, r0
        0x80010010, 0x7C0903A6,              // lwz r0, 0x10(r1); mtctr r0
        0x8001000C, 0x7C0803A6,              // lwz r0, 0x0C(r1); mtlr r0
        0x80010008,                          // lwz r0, 0x08(r1)
        0x38210090,                          // addi r1, r1, 0x90
        word,                                // the replaced instruction
        0,                                   // b at + 4 (below)
    };
    const u32 n = sizeof(words) / sizeof(words[0]);
    u32* stub = (u32*)HEAP_ALLOC(HEAP_THREAD, n * 4);
    if (!stub)
        stub = (u32*)OPERATOR_NEW(n * 4);  // PPS1's fallback for its thunks too
    if ((u32)stub < 0x80000000 || (u32)stub + n * 4 > 0x81800000) {
        sprintf(line, "chat: no %s hook: no MEM1 block for its stub (got %08x)", what, (u32)stub);
        say(line);
        return false;
    }
    for (u32 i = 0; i < n; i++)
        stub[i] = words[i];
    stub[n - 1] = 0x48000000 | ((at + 4 - (u32)&stub[n - 1]) & 0x03FFFFFC);
    DCFlushRange(stub, n * 4);
    ICInvalidateRange(stub, n * 4);
    const int level = OS_DISABLE();
    code[0] = 0x48000000 | (((u32)stub - at) & 0x03FFFFFC);  // b stub
    DCFlushRange((void*)at, 4);
    ICInvalidateRange((void*)at, 4);
    OS_RESTORE(level);
    sprintf(line, "chat: %s hook at %08x, stub %08x (%u words) calls %08x", what, at, (u32)stub, n, f);
    say(line);
    return true;
}

// ---- the player's files (read once, when the module is linked)

const u32 CARD_FILE_MAX = 32 * 1024;  // 500 ignored players or 16 long messages fit with room to spare

// /Project+/<name> into buf (CARD_FILE_MAX bytes): its length, -1 when it is not there, -2 too big.
int readCard(const char* name, char* buf)
{
    char path[64];
    sprintf(path, "%s%s", MOD_PATCH_DIR, name);
    void* f = FAFopen(path, "r");
    if (!f)
        return -1;
    const int n = FAFread(buf, 1, CARD_FILE_MAX, f);
    FAFclose(f);
    return n < 0 ? -1 : (u32)n >= CARD_FILE_MAX ? -2 : n;
}

// quick-chat.json (else the defaults) and chat-hidden.json (kept in the Network heap for the session:
// the ignore flags are set from it whenever someone joins the group).
void readSettings()
{
    char line[160];
    char* buf = (char*)HEAP_ALLOC(HEAP_MENU_INSTANCE, CARD_FILE_MAX);
    if (!buf)
        buf = (char*)HEAP_ALLOC(HEAP_NETWORK, CARD_FILE_MAX);
    if (!buf) {
        say("chat: no room to read quick-chat.json and chat-hidden.json: the default quick chat, nobody ignored");
        return;
    }
    int n = readCard("quick-chat.json", buf);
    const bool own = n >= 0 && chat_member_set_quick(buf, (u32)n) == 0;
    sprintf(line, "chat: quick chat: %s", own ? "the messages of quick-chat.json"
                                     : n == -1 ? "the default messages (no quick-chat.json)"
                                               : "the default messages (quick-chat.json is not 16 messages of version 1)");
    say(line);
    n = readCard("chat-hidden.json", buf);
    char* kept = n > 0 ? (char*)HEAP_ALLOC(HEAP_NETWORK, (u32)n) : 0;
    if (kept)
        memcpy(kept, buf, (u32)n);
    if (kept && chat_member_set_hidden(kept, (u32)n) == 0) {
        sprintf(line, "chat: ignore list: chat-hidden.json (%d bytes)", n);
    } else {
        if (kept)
            HEAP_FREE(kept);
        sprintf(line, "chat: ignore list: %s", n == -1 ? "none (no chat-hidden.json)"
                                             : n == -2 ? "none (chat-hidden.json is too big)"
                                             : n > 0 && !kept ? "none (no room for chat-hidden.json)"
                                                              : "none (chat-hidden.json is not {\"hidden\": [...]})");
    }
    say(line);
    HEAP_FREE(buf);
}

// ---- drawing (match_hud.cpp's begin2D, printCentredXY, textWidth, quadSetup and quad)

u8 cw[0x80] __attribute__((aligned(8)));  // ms::CharWriter, 0x70 bytes
bool constructed;

typedef void (*CwCtorFn)(void* cw);
typedef void (*CwSetFontFn)(void* cw, int kind);
typedef void (*CwSetupGXFn)(void* cw);
typedef void (*CwPrintFn)(void* cw, u16 ch);
typedef void (*GetGlyphFn)(void* font, void* out, u16 ch);
const CwCtorFn CW_CTOR = (CwCtorFn)0x8006EBCC;            // ms::CharWriter::CharWriter
const CwSetFontFn CW_SET_FONT = (CwSetFontFn)0x8006EE5C;  // font by kind (+0x48, +0x68)
const CwSetupGXFn CW_SETUP_GX = (CwSetupGXFn)0x8006EEEC;  // ms::CharWriter::SetupGX
const CwPrintFn CW_PRINT = (CwPrintFn)0x8006FE50;         // ms::CharWriter::Print

typedef void (*ViewportFn)(float, float, float, float, float, float);
typedef void (*ScissorFn)(u32, u32, u32, u32);
typedef void (*OrthoFn)(float (*m)[4], float t, float b, float l, float r, float n, float f);
typedef void (*SetProjectionFn)(float (*m)[4], int type);
typedef void (*LoadPosMtxFn)(float (*m)[4], u32 id);
typedef void (*GxIntFn)(u32);
typedef void (*GxVoidFn)();
typedef void (*GxSetVtxDescFn)(u32 attr, u32 type);
typedef void (*GxSetVtxAttrFmtFn)(u32 fmt, u32 attr, u32 cnt, u32 type, u8 frac);
typedef void (*GxChanCtrlFn)(u32 chan, u8 enable, u32 amb, u32 mat, u32 lights, u32 diff, u32 attn);
typedef void (*GxTevOrderFn)(u32 stage, u32 coord, u32 map, u32 color);
typedef void (*GxTevOpFn)(u32 stage, u32 mode);
typedef void (*GxBlendModeFn)(u32 type, u32 src, u32 dst, u32 op);
typedef void (*GxAlphaCompareFn)(u32 comp0, u8 ref0, u32 op, u32 comp1, u8 ref1);
typedef void (*GxZModeFn)(u8 enable, u32 func, u8 update);
typedef void (*GxBeginFn)(u32 prim, u32 fmt, u16 verts);
const ViewportFn GX_VIEWPORT = (ViewportFn)0x801F5484;
const ScissorFn GX_SCISSOR = (ScissorFn)0x801F5500;
const OrthoFn MTX_ORTHO = (OrthoFn)0x801ECF4C;                // C_MTXOrtho(m, t, b, l, r, n, f)
const SetProjectionFn GX_PROJECTION = (SetProjectionFn)0x801F50EC;
const LoadPosMtxFn GX_LOAD_POS_MTX = (LoadPosMtxFn)0x801F51DC;
const GxIntFn GX_CURRENT_MTX = (GxIntFn)0x801F52E4;
const GxZModeFn GX_Z_MODE = (GxZModeFn)0x801F4774;
const GxIntFn GX_CULL_MODE = (GxIntFn)0x801F136C;
const GxVoidFn GX_CLEAR_VTX_DESC = (GxVoidFn)0x801EFB10;
const GxSetVtxDescFn GX_SET_VTX_DESC = (GxSetVtxDescFn)0x801EF280;
const GxSetVtxAttrFmtFn GX_SET_VTX_ATTR_FMT = (GxSetVtxAttrFmtFn)0x801EFB44;
const GxIntFn GX_SET_NUM_CHANS = (GxIntFn)0x801F2644;
const GxChanCtrlFn GX_SET_CHAN_CTRL = (GxChanCtrlFn)0x801F2668;
const GxIntFn GX_SET_NUM_TEX_GENS = (GxIntFn)0x801F0480;
const GxIntFn GX_SET_NUM_IND_STAGES = (GxIntFn)0x801F3ADC;
const GxIntFn GX_SET_TEV_DIRECT = (GxIntFn)0x801F3AFC;
const GxIntFn GX_SET_NUM_TEV_STAGES = (GxIntFn)0x801F41F8;
const GxTevOrderFn GX_SET_TEV_ORDER = (GxTevOrderFn)0x801F409C;
const GxTevOpFn GX_SET_TEV_OP = (GxTevOpFn)0x801F3B9C;
const GxBlendModeFn GX_SET_BLEND_MODE = (GxBlendModeFn)0x801F46CC;
const GxAlphaCompareFn GX_SET_ALPHA_COMPARE = (GxAlphaCompareFn)0x801F3FD8;
const GxBeginFn GX_BEGIN = (GxBeginFn)0x801F1088;

const int FONT_SYSTEM = 4;  // the resident system font (0x80497E44), P+'s Code Menu's
const float SCREEN_W = 640.0f, SCREEN_H = 480.0f;
// Where: a dark band across the top of the CSS, the newest lines at its bottom, inside the part of
// the picture a TV shows (a TV crops about 5% off each edge; Dolphin shows all of it).
const float BOX_X0 = 32.0f, BOX_X1 = 608.0f, BOX_TOP = 24.0f, PAD = 4.0f;
const float SCALE = 0.5f;
const float ROW_H_DEFAULT = 18.0f;
const u32 BOX_RGBA = 0x000000A0;
const u32 TEXT_RGBA = 0xFFFFFFFF, SYSTEM_RGBA = 0xB4B4B4FF;
const u32 NAME_RGBA[4] = {0xFF6A6AFF, 0x6AA8FFFF, 0xFFD24AFF, 0x6AE06AFF};  // by joining order
const u32 MAX_ROWS = 6, ROW_CHARS = 112;
const float PING_X = 32.0f, PING_Y = 24.0f, PING_SCALE = 0.5f;
const u32 PING_RGBA = 0xE6E6E6FF;

bool isPtr(u32 p) { return (p >= 0x80000000 && p < 0x81800000) || (p >= 0x90000000 && p < 0x94000000); }
void setU32(u32 off, u32 v) { *(u32*)(cw + off) = v; }
void setF32(u32 off, float v) { *(float*)(cw + off) = v; }
float getF32(u32 off) { return *(float*)(cw + off); }

bool inScene(const char* scene)
{
    const u32 mgr = *(u32*)0x805A0060;  // gfSceneManager
    if (!isPtr(mgr) || !isPtr(*(u32*)(mgr + 4)))
        return false;
    const u32 name = **(u32**)(mgr + 4);
    if (!isPtr(name))
        return false;
    for (u32 i = 0;; i++) {
        if (((const char*)name)[i] != scene[i])
            return false;
        if (!scene[i])
            return true;
    }
}
bool inCss() { return inScene("scSelctCharacter"); }

// The screen setting: gmGlobalRecord (GameGlobal 0x805A00E0 +0x24) +0x838, bits 0xC0 (16:9).
float aspectX()
{
    const u32 gg = *(u32*)0x805A00E0;
    if (!isPtr(gg) || !isPtr(*(u32*)(gg + 0x24)))
        return 1.0f;
    return (*(u8*)(*(u32*)(gg + 0x24) + 0x838) & 0xC0) == 0xC0 ? 0.75f : 1.0f;
}

void begin2D()
{
    if (!constructed) {
        CW_CTOR(cw);
        constructed = true;
    }
    CW_SET_FONT(cw, FONT_SYSTEM);
    float proj[4][4];
    float pos[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    GX_VIEWPORT(0, 0, SCREEN_W, SCREEN_H, 0, 1);
    GX_SCISSOR(0, 0, 640, 480);
    MTX_ORTHO(proj, 0, SCREEN_H, 0, SCREEN_W, -1.0f, 1.0f);
    GX_PROJECTION(proj, 1);
    GX_LOAD_POS_MTX(pos, 0);
    GX_CURRENT_MTX(0);
}

// The font's FINF (other_fonts.cpp fontHas): the RFNT at the font +0x10, FINF at its +0x10.
u32 fontInfo()
{
    const u32 font = *(u32*)(cw + 0x48);
    if (!isPtr(font) || !isPtr(*(u32*)(font + 0x10)))
        return 0;
    const u32 finf = *(u32*)(font + 0x10) + 0x10;
    return *(u32*)finf == 0x46494E46 ? finf : 0;  // "FINF"
}

// font_cmap.h FontCmap::index: whether a CMAP chain maps `code`.
bool mapped(u32 p, u16 code)
{
    for (int guard = 0; isPtr(p) && guard < 64; guard++) {
        const u8* b = (const u8*)p;
        const u16 lo = *(const u16*)b, hi = *(const u16*)(b + 2), method = *(const u16*)(b + 4);
        if (code >= lo && code <= hi) {
            if (method == 0)
                return true;
            if (method == 1 && *(const u16*)(b + 0xC + 2 * (code - lo)) != 0xFFFF)
                return true;
            if (method == 2) {
                const u16 n = *(const u16*)(b + 0xC);
                const u16* t = (const u16*)(b + 0xE);
                for (u16 i = 0; i < n; i++)
                    if (t[2 * i] == code)
                        return true;
            }
        }
        p = *(const u32*)(b + 8);
    }
    return false;
}

// ms::CharWriter::Print's advance in proportional mode: m_58 * scaleX * (glyph charWidth * m_68).
float glyphWidth(u16 c)
{
    void* font = *(void**)(cw + 0x48);
    if (!font)
        return 0;
    u8 glyph[0x40];
    memset(glyph, 0, sizeof(glyph));
    ((GetGlyphFn)(*(u32*)(*(u32*)font + 0x50)))(font, glyph, c);
    return getF32(0x58) * getF32(0x24) * ((float)(s8)glyph[6] * getF32(0x68));
}

void quadSetup()
{
    CW_SETUP_GX(cw);
    GX_CLEAR_VTX_DESC();
    GX_SET_VTX_DESC(9 /* GX_VA_POS */, 1 /* GX_DIRECT */);
    GX_SET_VTX_DESC(11 /* GX_VA_CLR0 */, 1);
    GX_SET_VTX_ATTR_FMT(0, 9, 1 /* GX_POS_XYZ */, 4 /* GX_F32 */, 0);
    GX_SET_VTX_ATTR_FMT(0, 11, 1 /* GX_CLR_RGBA */, 5 /* GX_RGBA8 */, 0);
    GX_SET_NUM_CHANS(1);
    GX_SET_CHAN_CTRL(4 /* GX_COLOR0A0 */, 0, 0 /* GX_SRC_REG */, 1 /* GX_SRC_VTX */, 0, 0, 2 /* GX_AF_NONE */);
    GX_SET_NUM_TEX_GENS(0);
    GX_SET_NUM_IND_STAGES(0);
    GX_SET_TEV_DIRECT(0);
    GX_SET_NUM_TEV_STAGES(1);
    GX_SET_TEV_ORDER(0, 0xFF, 0xFF, 4 /* GX_COLOR0A0 */);
    GX_SET_TEV_OP(0, 4 /* GX_PASSCLR */);
    GX_SET_BLEND_MODE(1 /* GX_BM_BLEND */, 4 /* GX_BL_SRCALPHA */, 5 /* GX_BL_INVSRCALPHA */, 0xF);
    GX_SET_ALPHA_COMPARE(7 /* GX_ALWAYS */, 0, 0, 7, 0);
    GX_Z_MODE(0, 7 /* GX_ALWAYS */, 0);
    GX_CULL_MODE(0 /* GX_CULL_NONE */);
}

void quad(float x0, float y0, float x1, float y1, u32 rgba)
{
    const float xs[4] = {x0, x1, x1, x0};
    const float ys[4] = {y0, y0, y1, y1};
    volatile float* fifoF = (volatile float*)0xCC008000;  // the GX write-gather pipe
    volatile u32* fifoU = (volatile u32*)0xCC008000;
    GX_BEGIN(0x80 /* GX_QUADS */, 0, 4);
    for (int i = 0; i < 4; i++) {
        *fifoF = xs[i];
        *fifoF = ys[i];
        *fifoF = 0.0f;
        *fifoU = rgba;
    }
}

void tri(float x0, float y0, float x1, float y1, float x2, float y2, u32 rgba)
{
    const float xs[3] = {x0, x1, x2};
    const float ys[3] = {y0, y1, y2};
    volatile float* fifoF = (volatile float*)0xCC008000;
    volatile u32* fifoU = (volatile u32*)0xCC008000;
    GX_BEGIN(0x90 /* GX_TRIANGLES */, 0, 3);
    for (int i = 0; i < 3; i++) {
        *fifoF = xs[i];
        *fifoF = ys[i];
        *fifoF = 0.0f;
        *fifoU = rgba;
    }
}

// The rows drawn: the newest whole lines that fit in MAX_ROWS, each wrapped to the band's width.
// Laid out again when a line arrives or the screen setting changes, not every frame.
struct Row {
    u16 text[ROW_CHARS];
    u8 len, nameLen;  // nameLen: the first characters, the sender's name and ": ", in its colour
    u32 color;        // the rest's colour
    u32 nameColor;
};
Row rows[MAX_ROWS], lineRows[MAX_ROWS];
u32 rowCount, layoutSerial = 0xFFFFFFFF;
float layoutAspect, rowH = ROW_H_DEFAULT;

u32 nextCodePoint(const char* s, u32* i)
{
    const u8* u = (const u8*)s;
    u32 c = u[(*i)++];
    if (c < 0x80)
        return c;
    const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
    c &= more == 1 ? 0x1F : more == 2 ? 0x0F : 0x07;
    for (int k = 0; k < more && (u[*i] & 0xC0) == 0x80; k++)
        c = c << 6 | (u[(*i)++] & 0x3F);
    return c;  // the cleaner (chat_text.c) let only valid UTF-8 through
}

// One line into lineRows (at most MAX_ROWS rows), wrapped at the band's width, at a space when one
// is in the row. Returns the row count.
u32 wrapLine(const ChatLine* l, u32 cmap, float maxW)
{
    u16 all[CHAT_TEXT_CAP + CHAT_NAME_CAP + 2];
    u32 n = 0, nameLen = 0;
    const char* parts[2] = {l->kind == CHAT_LINE_SYSTEM ? "" : l->name, l->text};
    for (int p = 0; p < 2; p++) {
        for (u32 i = 0; parts[p][i] && n < sizeof(all) / 2 - 2;) {
            u32 c = nextCodePoint(parts[p], &i);
            if (c > 0xFFFF || (cmap && !mapped(cmap, (u16)c)))
                c = '?';
            all[n++] = c < 0x20 ? ' ' : (u16)c;
        }
        if (p == 0 && n) {
            all[n++] = ':';
            all[n++] = ' ';
            nameLen = n;
        }
    }
    u32 count = 0, start = 0;
    while (start < n && count < MAX_ROWS) {
        float w = 0;
        u32 end = start, lastSpace = 0;
        while (end < n && end - start < ROW_CHARS) {
            const float gw = glyphWidth(all[end]);
            if (w + gw > maxW && end > start)
                break;
            if (all[end] == ' ')
                lastSpace = end;
            w += gw;
            end++;
        }
        if (end < n && lastSpace > start)
            end = lastSpace + 1;  // the space ends this row
        Row& r = lineRows[count++];
        r.len = (u8)(end - start);
        r.nameLen = start < nameLen ? (u8)((nameLen < end ? nameLen : end) - start) : 0;
        r.color = l->kind == CHAT_LINE_SYSTEM ? SYSTEM_RGBA : TEXT_RGBA;
        r.nameColor = NAME_RGBA[l->color & 3];
        for (u32 i = 0; i < r.len; i++)
            r.text[i] = all[start + i];
        start = end;
    }
    return count;
}

u32 cmap;  // the font's character map (0: draw every code point as it is), set by fontSetup

void fontSetup()
{
    const u32 finf = fontInfo();
    cmap = finf ? *(u32*)(finf + 0x18) : 0;
    if (cmap && !mapped(cmap, 'A'))
        cmap = 0;  // not a map this code reads: every code point drawn as it is rather than all '?'
    const s8 linefeed = finf ? *(s8*)(finf + 9) : 0;
    rowH = linefeed > 0 ? (float)linefeed * SCALE : ROW_H_DEFAULT;
}

void layout(const ChatState* st, float aspect)
{
    setF32(0x24, SCALE * aspect);
    setF32(0x28, SCALE);
    rowCount = 0;
    for (u32 k = chat_line_count(st); k-- > 0;) {
        const ChatLine* l = chat_line(st, k);
        if (l->hidden)
            continue;  // an ignored player's
        const u32 n = wrapLine(l, cmap, BOX_X1 - BOX_X0 - 2 * PAD);
        if (rowCount + n > MAX_ROWS)
            break;
        for (u32 i = rowCount; i-- > 0;)
            rows[i + n] = rows[i];  // older lines above
        for (u32 i = 0; i < n; i++)
            rows[i] = lineRows[i];
        rowCount += n;
    }
    layoutSerial = st->lines_serial;
    layoutAspect = aspect;
}

void colour(u32 rgba)
{
    setU32(0x08, rgba);
    setU32(0x0C, rgba);
    setU32(0x10, rgba);
    setU32(0x14, rgba);
    setU32(0x18, rgba);
}

// ---- the quick chat menu (upstream core/ui/src/QuickChatUI.cpp Draw, in the 640x480 space)
//
// The group's four messages around a D-pad, each on the side that sends it, in the middle of the
// picture: Up above, Down below, Left to the left (right-aligned), Right to the right; the group's arm
// lit in the player's colour (their joining order), a dash where a slot is empty, why a message was
// not sent under them, and a line along the bottom running out as the group's 3 s pass. Sizes are in
// text heights, the text 35% larger than the lines'. Plain rectangles where Brawl Online rounds them.

const float QC_TEXT = 1.35f;
const float QC_ARM = 1.05f, QC_PAD = 1.0f, QC_GAP = 0.8f, QC_SIDE_MAX = 10.5f, QC_UPDOWN_MIN = 20.0f, QC_MAX_WIDTH = 40.0f;
const float QC_NOTICE = 0.85f;  // the notice's text against the messages'
const u32 QC_APPEAR_MS = 120;
const u32 QC_LINES = 8;  // lines of one message (100 characters take 4 or 5)
const u32 QC_PANEL = 0x111217EE, QC_EDGE = 0xFFFFFF1A, QC_SHADOW = 0x00000028, QC_ARM_RGBA = 0x404450FF;
const u32 QC_NOTCH = 0x969BACFF, QC_NOTCH_LIT = 0x111217DC, QC_HUB = 0x2C2F38FF;
const u32 QC_TEXT_RGBA = 0xECEEF4FF, QC_DASH = 0x565968FF, QC_NOTICE_RGBA = 0xFFB080FF, QC_TIMER = 0xFFFFFF12;

struct QcText {
    u16 text[CHAT_MAX_MESSAGE_CODE_POINTS];
    u32 len, lines;
    u8 start[QC_LINES], end[QC_LINES];
    float lineW[QC_LINES];
    float w, h;
};
QcText qcText[5];  // Up, Right, Down, Left, the notice
u32 qcKey = 0xFFFFFFFF;
float qcLineH, qcNoticeH;

void toGlyphs(const char* s, QcText& t)
{
    t.len = 0;
    for (u32 i = 0; s[i] && t.len < CHAT_MAX_MESSAGE_CODE_POINTS;) {
        u32 c = nextCodePoint(s, &i);
        if (c > 0xFFFF || (cmap && !mapped(cmap, (u16)c)))
            c = '?';
        t.text[t.len++] = c < 0x20 ? ' ' : (u16)c;
    }
}

// Broken into lines at most maxW wide, at spaces where it can, else anywhere; each line's spaces at
// its ends left out. Widths at the CharWriter's current scale.
void wrapQc(QcText& t, float maxW, float lineH)
{
    t.lines = 0;
    t.w = 0;
    u32 s = 0;
    while (s < t.len && t.lines < QC_LINES) {
        float w = 0;
        u32 e = s, space = 0;
        bool haveSpace = false;
        while (e < t.len) {
            const float gw = glyphWidth(t.text[e]);
            if (w + gw > maxW && e > s)
                break;
            if (t.text[e] == ' ' && e > s) {
                space = e;
                haveSpace = true;
            }
            w += gw;
            e++;
        }
        if (e < t.len && t.text[e] != ' ' && haveSpace)
            e = space;
        u32 le = e;
        while (le > s && t.text[le - 1] == ' ')
            le--;
        float lw = 0;
        for (u32 k = s; k < le; k++)
            lw += glyphWidth(t.text[k]);
        t.start[t.lines] = (u8)s;
        t.end[t.lines] = (u8)le;
        t.lineW[t.lines++] = lw;
        if (lw > t.w)
            t.w = lw;
        s = e;
        while (s < t.len && t.text[s] == ' ')
            s++;
    }
    t.h = (float)t.lines * lineH;
}

float fmax(float a, float b) { return a > b ? a : b; }
float fmin(float a, float b) { return a < b ? a : b; }
float fround(float v) { return (float)(int)(v + (v < 0 ? -0.5f : 0.5f)); }

u32 fade(u32 rgba, float alpha)
{
    const float a = (float)(rgba & 0xFF) * alpha;
    return (rgba & 0xFFFFFF00) | (u32)(a + 0.5f);
}

enum Align { LEFT, CENTER, RIGHT };

void printLines(const QcText& t, float x, float top, float lineH, Align align)
{
    for (u32 l = 0; l < t.lines; l++) {
        const float w = t.lineW[l];
        setF32(0x2C, fround(align == LEFT ? x : align == CENTER ? x - w * 0.5f : x - w));
        setF32(0x30, fround(top + lineH * (float)l));
        setF32(0x34, 0);
        for (u32 k = t.start[l]; k < t.end[l]; k++)
            CW_PRINT(cw, t.text[k]);
    }
}

u32 ownColour(const ChatState* st)
{
    for (u32 i = 0;; i++) {
        const ChatMember* m = chat_member(st, i);
        if (!m)
            return NAME_RGBA[0];
        if (strcmp(m->uid, st->uid) == 0)
            return NAME_RGBA[i & 3];
    }
}

void drawMenu(const ChatState* st, const ChatQcPads* qc, float aspect)
{
    const ChatQcMessages* msgs = chat_member_quick_messages();
    const u32 now = host->time_ms();
    const float alpha = fmin(1.0f, (float)(now - qc->menu.since_ms) / (float)QC_APPEAR_MS);
    const float th = rowH * QC_TEXT;  // a text height; across, times the aspect, as the glyphs are
    const float tx = th * aspect, ty = th;
    const float armX = fround(QC_ARM * tx), armY = fround(QC_ARM * ty);
    const float padX = QC_PAD * tx, padY = QC_PAD * ty, gapX = QC_GAP * tx, gapY = QC_GAP * ty;
    const float maxW = fmin(SCREEN_W * 0.78f, QC_MAX_WIDTH * tx);
    const float sideMax = fmax(4.0f * tx, fmin(QC_SIDE_MAX * tx, (maxW - 2 * padX - 3 * armX - 2 * gapX) * 0.5f));
    const float dash = 1.2f * tx;
    const char* notice = chat_qc_notice_text(qc->notice);

    // Wrapped again when the group, the notice or the screen setting changes.
    const u32 key = qc->menu.group | (u32)qc->notice << 4 | (aspect != 1.0f ? 0x100 : 0);
    float sideW, middleW;
    setF32(0x24, SCALE * QC_TEXT * aspect);
    setF32(0x28, SCALE * QC_TEXT);
    qcLineH = rowH * QC_TEXT;
    if (key != qcKey) {
        for (int d = 0; d < 4; d++)
            toGlyphs(msgs->text[chat_qc_index(qc->menu.group, d)], qcText[d]);
        wrapQc(qcText[CHAT_QC_LEFT], sideMax, qcLineH);
        wrapQc(qcText[CHAT_QC_RIGHT], sideMax, qcLineH);
    }
    sideW = fmax(fmax(qcText[CHAT_QC_LEFT].w, qcText[CHAT_QC_RIGHT].w), dash);
    middleW = 2 * sideW + 2 * gapX + 3 * armX;
    const float updownMax = fmax(middleW, fmin(maxW - 2 * padX, QC_UPDOWN_MIN * tx));
    if (key != qcKey) {
        wrapQc(qcText[CHAT_QC_UP], updownMax, qcLineH);
        wrapQc(qcText[CHAT_QC_DOWN], updownMax, qcLineH);
    }
    const float innerW = fmax(middleW, fmax(qcText[CHAT_QC_UP].w, qcText[CHAT_QC_DOWN].w));
    qcNoticeH = qcLineH * QC_NOTICE;
    if (key != qcKey) {
        setF32(0x24, SCALE * QC_TEXT * QC_NOTICE * aspect);
        toGlyphs(notice, qcText[4]);
        wrapQc(qcText[4], innerW, qcNoticeH);
        qcKey = key;
    }
    const QcText* w = qcText;
    const float upH = fmax(w[CHAT_QC_UP].h, qcLineH), downH = fmax(w[CHAT_QC_DOWN].h, qcLineH);
    const float middleH = fmax(3 * armY, fmax(w[CHAT_QC_LEFT].h, w[CHAT_QC_RIGHT].h));
    const float timerH = fmax(2.0f, fround(0.12f * ty));
    float innerH = upH + gapY + middleH + gapY + downH;
    if (notice[0])
        innerH += gapY * 0.8f + w[4].h;
    const float panelW = innerW + 2 * padX, panelH = innerH + 2 * padY;
    const float x0 = fmax(0, fround((SCREEN_W - panelW) * 0.5f)), y0 = fmax(0, fround((SCREEN_H - panelH) * 0.5f));
    const float x1 = x0 + panelW, y1 = y0 + panelH;
    const float gx = fround(x0 + padX + innerW * 0.5f), gy = fround(y0 + padY + upH + gapY + middleH * 0.5f);
    const float hx = armX * 0.5f, hy = armY * 0.5f, bigX = armX * 1.5f, bigY = armY * 1.5f;
    const u32 accent = ownColour(st);

    // The shapes: the panel (a shadow, the body, a hairline edge), the D-pad and its lit arm, a notch
    // pointing out of each arm, the hub, a dash for each empty slot, the timer.
    quadSetup();
    quad(x0 - 2, y0, x1 + 2, y1 + 4, fade(QC_SHADOW, alpha));
    quad(x0, y0, x1, y1, fade(QC_PANEL, alpha));
    quad(x0, y0, x1, y0 + 1, fade(QC_EDGE, alpha));
    quad(x0, y1 - 1, x1, y1, fade(QC_EDGE, alpha));
    quad(x0, y0 + 1, x0 + 1, y1 - 1, fade(QC_EDGE, alpha));
    quad(x1 - 1, y0 + 1, x1, y1 - 1, fade(QC_EDGE, alpha));
    quad(gx - hx, gy - bigY, gx + hx, gy + bigY, fade(QC_ARM_RGBA, alpha));
    quad(gx - bigX, gy - hy, gx + bigX, gy + hy, fade(QC_ARM_RGBA, alpha));
    static const float dirX[4] = {0, 1, 0, -1}, dirY[4] = {-1, 0, 1, 0};
    for (int d = 0; d < 4; d++) {
        // the arm: from the hub's edge out to the D-pad's
        const float ax0 = dirX[d] > 0 ? gx + hx : dirX[d] < 0 ? gx - bigX : gx - hx;
        const float ax1 = dirX[d] > 0 ? gx + bigX : dirX[d] < 0 ? gx - hx : gx + hx;
        const float ay0 = dirY[d] > 0 ? gy + hy : dirY[d] < 0 ? gy - bigY : gy - hy;
        const float ay1 = dirY[d] > 0 ? gy + bigY : dirY[d] < 0 ? gy - hy : gy + hy;
        const bool lit = d == qc->menu.group;
        if (lit)
            quad(ax0, ay0, ax1, ay1, fade(accent, alpha));
        const float cx = (ax0 + ax1) * 0.5f + dirX[d] * 0.08f * armX, cy = (ay0 + ay1) * 0.5f + dirY[d] * 0.08f * armY;
        const float nx = 0.3f * armX, ny = 0.3f * armY;
        const float tipX = cx + dirX[d] * nx * 0.6f, tipY = cy + dirY[d] * ny * 0.6f;
        const float sideX = -dirY[d] * nx * 0.7f, sideY = dirX[d] * ny * 0.7f;
        const float baseX = cx - dirX[d] * nx * 0.4f, baseY = cy - dirY[d] * ny * 0.4f;
        tri(tipX, tipY, baseX + sideX, baseY + sideY, baseX - sideX, baseY - sideY,
            fade(lit ? QC_NOTCH_LIT : QC_NOTCH, alpha));
    }
    quad(gx - 0.2f * armX, gy - 0.2f * armY, gx + 0.2f * armX, gy + 0.2f * armY, fade(QC_HUB, alpha));

    // Where each message goes: (x, top, alignment).
    const float px[4] = {gx, gx + bigX + gapX, gx, gx - bigX - gapX};
    const float pTop[4] = {y0 + padY + upH - fmax(w[CHAT_QC_UP].h, qcLineH), gy - fmax(w[CHAT_QC_RIGHT].h, qcLineH) * 0.5f,
                           y0 + padY + upH + gapY + middleH + gapY, gy - fmax(w[CHAT_QC_LEFT].h, qcLineH) * 0.5f};
    const Align pAlign[4] = {CENTER, LEFT, CENTER, RIGHT};
    const float thick = fmax(2.0f, fround(0.1f * ty));
    for (int d = 0; d < 4; d++) {
        if (w[d].lines)
            continue;
        const float dx = pAlign[d] == LEFT ? px[d] : pAlign[d] == CENTER ? px[d] - dash * 0.5f : px[d] - dash;
        const float dy = fround(pTop[d] + qcLineH * 0.5f);
        quad(dx, dy - thick * 0.5f, dx + dash, dy + thick * 0.5f, fade(QC_DASH, alpha));
    }
    {
        const float left = x0 + 0.55f * tx, right = x1 - 0.55f * tx, y = y1 - fround(padY * 0.42f);
        const u32 since = now - qc->menu.last_press_ms;
        const float fill = (float)(CHAT_QC_OPEN_MS - (since < CHAT_QC_OPEN_MS ? since : CHAT_QC_OPEN_MS)) / (float)CHAT_QC_OPEN_MS;
        const float mid = (left + right) * 0.5f, half = (right - left) * 0.5f * fill;
        quad(left, y - timerH * 0.5f, right, y + timerH * 0.5f, fade(QC_TIMER, alpha));
        quad(mid - half, y - timerH * 0.5f, mid + half, y + timerH * 0.5f, fade(accent, alpha * 0.85f));
    }

    // The text.
    CW_SETUP_GX(cw);
    GX_Z_MODE(0, 7, 0);
    GX_CULL_MODE(0);
    cw[0x42] = (u8)(alpha * 255.0f + 0.5f);
    setF32(0x24, SCALE * QC_TEXT * aspect);
    setF32(0x28, SCALE * QC_TEXT);
    colour(QC_TEXT_RGBA);
    for (int d = 0; d < 4; d++)
        printLines(w[d], px[d], pTop[d], qcLineH, pAlign[d]);
    if (notice[0]) {
        setF32(0x24, SCALE * QC_TEXT * QC_NOTICE * aspect);
        setF32(0x28, SCALE * QC_TEXT * QC_NOTICE);
        colour(QC_NOTICE_RGBA);
        printLines(w[4], gx, y0 + padY + upH + gapY + middleH + gapY + downH + gapY * 0.8f, qcNoticeH, CENTER);
    }
}

// How long the drawing takes on the CSS (OSGetTick): the worst frame of each visit, logged after it.
u32 drawWorst, drawFrames;

}  // namespace

// The ping over an online match, at the top left inside what a TV shows, as Dolphin shows its own.
void drawPing()
{
    const int ms = host->version >= PPW_CHAT_HOST_PING && host->ping_ms ? host->ping_ms() : -1;
    if (ms < 0 || !inScene("scMelee"))
        return;
    char text[16];
    sprintf(text, "%d ms", ms > 999 ? 999 : ms);
    begin2D();
    const float aspect = aspectX();
    cw[0x42] = 0xFF;  // alpha
    cw[0x43] = 0;     // proportional
    setF32(0x24, PING_SCALE * aspect);
    setF32(0x28, PING_SCALE);
    setF32(0x50, 1.0f);
    setF32(0x5C, 1.0f);        // edge width
    setU32(0x60, 0x000000FF);  // edge colour
    colour(PING_RGBA);
    setF32(0x2C, PING_X);
    setF32(0x30, PING_Y);
    setF32(0x34, 0);
    CW_SETUP_GX(cw);
    GX_Z_MODE(0, 7, 0);
    GX_CULL_MODE(0);
    for (const char* c = text; *c; c++)
        CW_PRINT(cw, (u16)(u8)*c);
}

extern "C" void ppwchat_draw()
{
    if (inMatch) {
        drawPing();
        return;
    }
    if (!shown || !inCss())
        return;
    const ChatState* st = chat_member_state();
    const ChatQcPads* qc = chat_member_quick();
    // Every other member ignored: no lines (Brawl Online folds its window).
    const bool lines = chat_line_count(st) && !chat_all_others_hidden(st);
    if (!lines && !qc->menu.open)
        return;
    const u32 t0 = OSGetTick();
    begin2D();
    const float aspect = aspectX();
    if (st->lines_serial != layoutSerial || aspect != layoutAspect) {
        fontSetup();
        layout(st, aspect);
        qcKey = 0xFFFFFFFF;
    }
    if (lines && rowCount) {
        quadSetup();
        quad(BOX_X0, BOX_TOP, BOX_X1, BOX_TOP + 2 * PAD + rowH * (float)rowCount, BOX_RGBA);
        cw[0x42] = 0xFF;  // alpha
        cw[0x43] = 0;     // proportional
        setF32(0x24, SCALE * aspect);
        setF32(0x28, SCALE);
        setF32(0x50, 1.0f);
        setF32(0x5C, 1.0f);        // edge width
        setU32(0x60, 0x000000FF);  // edge colour
        CW_SETUP_GX(cw);
        GX_Z_MODE(0, 7, 0);
        GX_CULL_MODE(0);
        for (u32 r = 0; r < rowCount; r++) {
            setF32(0x2C, BOX_X0 + PAD);
            setF32(0x30, BOX_TOP + PAD + rowH * (float)r);
            setF32(0x34, 0);
            colour(rows[r].nameLen ? rows[r].nameColor : rows[r].color);
            for (u32 i = 0; i < rows[r].len; i++) {
                if (i == rows[r].nameLen && i)
                    colour(rows[r].color);
                CW_PRINT(cw, rows[r].text[i]);
            }
        }
    }
    if (qc->menu.open) {
        cw[0x43] = 0;
        setF32(0x50, 1.0f);
        setF32(0x5C, 1.0f);
        setU32(0x60, 0x000000FF);
        drawMenu(st, qc, aspect);
    }
    const u32 t = OSGetTick() - t0;
    if (t > drawWorst)
        drawWorst = t;
    drawFrames++;
}

// gfPadSystem (0x805A0040): gfPadStatus arrays of 8 at +0x244 (sys, what getSysPadStatus returns),
// +0x444 (game) and +0x644 (menu), GameCube ports in 0-3, then the pads merged from them at +0x844,
// +0x884, +0x8C4, +0x904; six button words each (current, current2, held, pressed, released,
// pressed2), +0x38 0xFF with no controller (PPOnline's online_menu.cpp maskButtons).
extern "C" void ppwchat_pads()
{
    const u32 ps = *(u32*)0x805A0040;
    if (!isPtr(ps))
        return;
    u32 buttons[4], mask[4];
    for (u32 p = 0; p < 4; p++) {
        const u32 pad = ps + 0x244 + 0x40 * p;
        buttons[p] = *(volatile s8*)(pad + 0x38) == -1 ? 0 : *(volatile u32*)pad;  // the fresh read, before any mask
    }
    chat_member_pads(buttons, inCss(), mask);
    const u32 any = mask[0] | mask[1] | mask[2] | mask[3];
    if (!any)
        return;
    for (u32 a = 0x244; a < 0x844; a += 0x200)
        for (u32 p = 0; p < 4; p++) {
            volatile u32* f = (volatile u32*)(ps + a + 0x40 * p);
            for (int i = 0; i < 6; i++)
                f[i] &= ~mask[p];
        }
    for (u32 a = 0x844; a < 0x944; a += 0x40) {
        volatile u32* f = (volatile u32*)(ps + a);
        for (int i = 0; i < 6; i++)
            f[i] &= ~any;
    }
}

namespace {

u32 quickChosen;

void frame(int online, int in_match, int css)
{
    char line[160];
    const ChatState* st = chat_member_state();
    const u32 ops = st->counters.pk_ops, t0 = OSGetTick();
    chat_member_frame(online, in_match, css);
    if (st->counters.pk_ops != ops) {
        // 60,750 ticks a millisecond (243 MHz bus / 4)
        const u32 us = (OSGetTick() - t0) * 4 / 243;
        sprintf(line, "chat: %u public-key operation(s) in %u.%03u ms (%s, %u in all)", st->counters.pk_ops - ops,
                us / 1000, us % 1000, in_match ? "match" : "menus", st->counters.pk_ops);
        say(line);
    }
    const ChatQcPads* qc = chat_member_quick();
    if (qc->chosen != quickChosen) {
        quickChosen = qc->chosen;
        sprintf(line, "chat: quick message %d (group %d): %s", qc->last_index, qc->last_index / 4,
                qc->last_result == CHAT_SENT ? "sent" : qc->last_result == CHAT_TOO_FAST ? "not sent (too fast)"
                : qc->last_result == CHAT_NO_READERS                                    ? "not sent (nobody can read chat yet)"
                                                                                        : "not sent (no group)");
        say(line);
    }
    const bool now = css && !in_match;
    if (shown && !now && drawFrames) {
        const u32 us = drawWorst * 4 / 243;
        sprintf(line, "chat: drawn %u frames on the CSS, the slowest %u.%03u ms", drawFrames, us / 1000, us % 1000);
        say(line);
        drawWorst = drawFrames = 0;
    }
    shown = now;
    inMatch = in_match != 0;
    if (!hookTried && !in_match && ++frames >= HOOK_AFTER) {
        hookTried = true;
        installHook("draw", DRAW_AT, DRAW_WORD, DRAW_NEXT, ppwchat_draw);
        installHook("quick chat pad", PADS_AT, PADS_WORD, PADS_NEXT, ppwchat_pads);
    }
}

}  // namespace

extern "C" {
// host: the main module's services (chat_load.cpp). The table, or 0 for a host this module does not know.
const PpwChat* _prolog(const PpwChatHost* h)
{
    if (!h || h->magic != PPW_CHAT_MAGIC || h->version < PPW_CHAT_VERSION)
        return 0;
    host = h;
    const PpwChat* api = chat_member_api(h, frame);
    readSettings();
    return api;
}
void _epilog() {}
void _unresolved() {}
}
