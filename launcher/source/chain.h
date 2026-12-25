/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chain.h: Play. Starts another Homebrew Channel program (a DOL on the SD card) with the arguments the
 * Homebrew Channel would give it, through the stub in launcher/stub. Returns only when it could not.
 */
#ifndef LAUNCHER_CHAIN_H
#define LAUNCHER_CHAIN_H
/* path: the DOL from the card's root; argv0: the path the program is told it was started from (it
 * finds its own files beside that); arg1: one more argument, or NULL. */
int chain_dol(const char *path, const char *argv0, const char *arg1, char *err, unsigned errcap);
#endif
