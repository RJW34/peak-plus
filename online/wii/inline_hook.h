// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// inline_hook.h: a hook that a module in MEM2 writes itself into the game's code (chat_wii.cpp, selfplay_wii.cpp).
// Its includer has u32, OS_DISABLE, OS_RESTORE, HEAP_ALLOC, OPERATOR_NEW, HEAP_THREAD, say() and HOOK_OF (its name, in
// the log lines).

// An inline hook at `at`, whose two words must be `word` and `next` (else another code hooks it, and
// nothing is written): a stub in MEM1 with a frame of 0x90 bytes (back chain, the callee's LR slot,
// r0, LR, CTR, CR, XER, r3-r31) calls fn through CTR, puts everything back, runs the replaced
// instruction and goes on to the next one.
bool installHook(const char* what, u32 at, u32 word, u32 next, void (*fn)())
{
    char line[160];
    volatile u32* code = (volatile u32*)at;
    if (code[0] != word || code[1] != next) {
        sprintf(line, HOOK_OF ": no %s hook: %08x holds %08x %08x, not %08x %08x (another code hooks it)", what, at, code[0],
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
        sprintf(line, HOOK_OF ": no %s hook: no MEM1 block for its stub (got %08x)", what, (u32)stub);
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
    sprintf(line, HOOK_OF ": %s hook at %08x, stub %08x (%u words) calls %08x", what, at, (u32)stub, n, f);
    say(line);
    return true;
}
