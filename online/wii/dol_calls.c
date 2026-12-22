/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * dol_calls.c (main module): the game's functions PPWNET_main.rel calls by name, each through a stub
 * here, as Brawl Online's PPOnline does (game-code/PPOnline/source/dol_calls.cpp).
 *
 * The main module runs from the Network heap in MEM2, beyond the reach of a relative branch to the
 * game's code in MEM1. Built with -mlongcall, every call was a four-instruction indirect one with two
 * relocations, also the calls inside the module, which a `bl` reaches. Now only these are long: a call
 * to a game function by its name is a `bl` to its stub here, which has the function's name and jumps
 * to `__dol_<name>`, the function's own entry in the game's symbol map again under that name
 * (online/wii/build.sh writes those entries into .build/wii/dol_calls.lst for elf2rel). Calls through
 * a game address (a cast function pointer) are indirect as before. The build fails on a call to the
 * game with no stub here (reltool's far branches: a relative branch out of the module) and on a stub
 * in use whose function is not in the map (an unresolved `__dol_` symbol). An unused stub is left out.
 *
 * A stub changes only r12 and CTR, which any call may change; not the arguments, nor CR bit 6, which
 * a variadic function such as sprintf reads.
 */
#define DOL(name)                                                                                  \
	__asm__(".section .text." #name ",\"ax\",@progbits\n"                                          \
		".globl " #name "\n"                                                                   \
		".type " #name ", @function\n" #name ":\n\t"                                           \
		"lis 12, __dol_" #name "@ha\n\t"                                                       \
		"addi 12, 12, __dol_" #name "@l\n\t"                                                   \
		"mtctr 12\n\t"                                                                         \
		"bctr\n"                                                                               \
		".size " #name ", . - " #name "\n"                                                     \
		".previous\n");

/* One per line as DOL(symbol): build.sh reads the names from here. */
DOL(DCFlushRange)
DOL(FAFclose)
DOL(FAFopen)
DOL(FAFread)
DOL(FAFwrite)
DOL(IOS_Close)
DOL(IOS_Ioctl)
DOL(IOS_Ioctlv)
DOL(IOS_Open)
DOL(OSCreateThread)
DOL(OSGetTick)
DOL(OSInitMutex)
DOL(OSLockMutex)
DOL(OSReport)
DOL(OSResumeThread)
DOL(OSSleepTicks)
DOL(OSUnlockMutex)
DOL(VIWaitForRetrace)
DOL(sprintf)
