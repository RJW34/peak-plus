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
// scene is scSelctCharacter, never in a match. Compiled with hardware floats (the game's GX and MTX
// functions take float arguments in FPRs); the rest of the module is soft-float C with no floats.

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
}

namespace {

const PpwChatHost* host;
bool shown;      // this frame: on an online CSS, not in a match
u32 frames;      // loop tops since the module was linked
bool hookTried;

// ---- the hook

typedef void* (*AllocFn)(int heap, u32 size);
typedef void* (*NewFn)(u32 size);
typedef int (*DisableFn)();
typedef void (*RestoreFn)(int level);
const AllocFn HEAP_ALLOC = (AllocFn)0x800249E4;         // gfHeapManager::alloc(HeapType, u32)
const NewFn OPERATOR_NEW = (NewFn)0x8000C8AC;           // operator new(u32): the default heap
const DisableFn OS_DISABLE = (DisableFn)0x801DCF10;     // OSDisableInterrupts
const RestoreFn OS_RESTORE = (RestoreFn)0x801DCF38;     // OSRestoreInterrupts
const int HEAP_THREAD = 0x3A;                           // MEM1 (PPS1 makes its thunks there too)
const u32 HOOK_AT = 0x80017934;
const u32 HOOK_WORD = 0x881E00ED, NEXT_WORD = 0x5400FFFF;  // lbz r0, 0xED(r30); rlwinm. r0, r0, 31, 31, 31
const u32 HOOK_AFTER = 120;                             // loop tops on the menus before the hook is written

void say(const char* line) { host->log(line); }

extern "C" void ppwchat_draw();

void installHook()
{
    char line[160];
    volatile u32* at = (volatile u32*)HOOK_AT;
    if (at[0] != HOOK_WORD || at[1] != NEXT_WORD) {
        sprintf(line, "chat: not drawn: %08x holds %08x %08x, not the frame's lbz/rlwinm (another code hooks it)", HOOK_AT,
                at[0], at[1]);
        say(line);
        return;
    }
    // The stub: a frame of 0x90 bytes (back chain, the callee's LR slot, r0, LR, CTR, CR, XER, r3-r31),
    // the call through CTR, everything back, the replaced instruction, and on to the next one.
    const u32 fn = (u32)&ppwchat_draw;
    const u32 words[] = {
        0x9421FF70,                          // stwu r1, -0x90(r1)
        0x90010008,                          // stw r0, 0x08(r1)
        0x7C0802A6, 0x9001000C,              // mflr r0; stw r0, 0x0C(r1)
        0x7C0902A6, 0x90010010,              // mfctr r0; stw r0, 0x10(r1)
        0x7C000026, 0x90010014,              // mfcr r0; stw r0, 0x14(r1)
        0x7C0102A6, 0x90010018,              // mfxer r0; stw r0, 0x18(r1)
        0xBC61001C,                          // stmw r3, 0x1C(r1)
        0x3D800000 | (fn >> 16),             // lis r12, fn@h
        0x618C0000 | (fn & 0xFFFF),          // ori r12, r12, fn@l
        0x7D8903A6, 0x4E800421,              // mtctr r12; bctrl
        0xB861001C,                          // lmw r3, 0x1C(r1)
        0x80010018, 0x7C0103A6,              // lwz r0, 0x18(r1); mtxer r0
        0x80010014, 0x7C0FF120,              // lwz r0, 0x14(r1); mtcrf 0xFF, r0
        0x80010010, 0x7C0903A6,              // lwz r0, 0x10(r1); mtctr r0
        0x8001000C, 0x7C0803A6,              // lwz r0, 0x0C(r1); mtlr r0
        0x80010008,                          // lwz r0, 0x08(r1)
        0x38210090,                          // addi r1, r1, 0x90
        HOOK_WORD,                           // the replaced instruction
        0,                                   // b HOOK_AT + 4 (below)
    };
    const u32 n = sizeof(words) / sizeof(words[0]);
    u32* stub = (u32*)HEAP_ALLOC(HEAP_THREAD, n * 4);
    if (!stub)
        stub = (u32*)OPERATOR_NEW(n * 4);  // PPS1's fallback for its thunks too
    if ((u32)stub < 0x80000000 || (u32)stub + n * 4 > 0x81800000) {
        sprintf(line, "chat: not drawn: no MEM1 block for the hook's stub (got %08x)", (u32)stub);
        say(line);
        return;
    }
    for (u32 i = 0; i < n; i++)
        stub[i] = words[i];
    stub[n - 1] = 0x48000000 | ((HOOK_AT + 4 - (u32)&stub[n - 1]) & 0x03FFFFFC);
    DCFlushRange(stub, n * 4);
    ICInvalidateRange(stub, n * 4);
    const int level = OS_DISABLE();
    at[0] = 0x48000000 | (((u32)stub - HOOK_AT) & 0x03FFFFFC);  // b stub
    DCFlushRange((void*)HOOK_AT, 4);
    ICInvalidateRange((void*)HOOK_AT, 4);
    OS_RESTORE(level);
    sprintf(line, "chat: draw hook at %08x, stub %08x (%u words) calls %08x", HOOK_AT, (u32)stub, n, fn);
    say(line);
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
// Where: a dark band across the top of the CSS, the newest lines at its bottom (placement to be
// checked on screen: CHAT_PLAN "C2 as built", what the Dolphin run must check).
const float BOX_X0 = 16.0f, BOX_X1 = 624.0f, BOX_TOP = 8.0f, PAD = 4.0f;
const float SCALE = 0.5f;
const float ROW_H_DEFAULT = 18.0f;
const u32 BOX_RGBA = 0x000000A0;
const u32 TEXT_RGBA = 0xFFFFFFFF, SYSTEM_RGBA = 0xB4B4B4FF;
const u32 NAME_RGBA[4] = {0xFF6A6AFF, 0x6AA8FFFF, 0xFFD24AFF, 0x6AE06AFF};  // by joining order
const u32 MAX_ROWS = 6, ROW_CHARS = 112;

bool isPtr(u32 p) { return (p >= 0x80000000 && p < 0x81800000) || (p >= 0x90000000 && p < 0x94000000); }
void setU32(u32 off, u32 v) { *(u32*)(cw + off) = v; }
void setF32(u32 off, float v) { *(float*)(cw + off) = v; }
float getF32(u32 off) { return *(float*)(cw + off); }

bool inCss()
{
    const u32 mgr = *(u32*)0x805A0060;  // gfSceneManager
    if (!isPtr(mgr) || !isPtr(*(u32*)(mgr + 4)))
        return false;
    const u32 name = **(u32**)(mgr + 4);
    static const char css[] = "scSelctCharacter";
    if (!isPtr(name))
        return false;
    for (u32 i = 0; i < sizeof(css); i++)
        if (((const char*)name)[i] != css[i])
            return false;
    return true;
}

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

void layout(const ChatState* st, float aspect)
{
    const u32 finf = fontInfo();
    u32 cmap = finf ? *(u32*)(finf + 0x18) : 0;
    if (cmap && !mapped(cmap, 'A'))
        cmap = 0;  // not a map this code reads: every code point drawn as it is rather than all '?'
    const s8 linefeed = finf ? *(s8*)(finf + 9) : 0;
    rowH = linefeed > 0 ? (float)linefeed * SCALE : ROW_H_DEFAULT;
    setF32(0x24, SCALE * aspect);
    setF32(0x28, SCALE);
    rowCount = 0;
    for (u32 k = chat_line_count(st); k-- > 0;) {
        const u32 n = wrapLine(chat_line(st, k), cmap, BOX_X1 - BOX_X0 - 2 * PAD);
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

// How long the drawing takes on the CSS (OSGetTick): the worst frame of each visit, logged after it.
u32 drawWorst, drawFrames;

}  // namespace

extern "C" void ppwchat_draw()
{
    if (!shown || !inCss())
        return;
    const ChatState* st = chat_member_state();
    if (!chat_line_count(st))
        return;
    const u32 t0 = OSGetTick();
    begin2D();
    const float aspect = aspectX();
    if (st->lines_serial != layoutSerial || aspect != layoutAspect)
        layout(st, aspect);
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
    const u32 t = OSGetTick() - t0;
    if (t > drawWorst)
        drawWorst = t;
    drawFrames++;
}

namespace {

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
    const bool now = css && !in_match;
    if (shown && !now && drawFrames) {
        const u32 us = drawWorst * 4 / 243;
        sprintf(line, "chat: drawn %u frames on the CSS, the slowest %u.%03u ms", drawFrames, us / 1000, us % 1000);
        say(line);
        drawWorst = drawFrames = 0;
    }
    shown = now;
    if (!hookTried && !in_match && ++frames >= HOOK_AFTER) {
        hookTried = true;
        installHook();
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
    return chat_member_api(h, frame);
}
void _epilog() {}
void _unresolved() {}
}
