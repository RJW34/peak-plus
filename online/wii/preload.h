// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// preload.h: Zelda's and Sheik's files, read ahead of a change in a match with rollback.
#ifndef PPW_PRELOAD_H
#define PPW_PRELOAD_H

const unsigned PRE_STUBS = 96;        // bytes
const unsigned PRE_ROOM = 0x4B0000;   // bytes, 32-byte aligned: Zelda's motion file, a costume and the thread
// Is one of the two in this match (its records are set up)?
bool preWanted();
// Puts the calls into the card library, by way of `stubs` (PRE_STUBS bytes in MEM1), and starts reading into
// `room`. The memory is ours until preStop has returned.
void preStart(unsigned stubs, void* room);
void preStop();
// Every loop top at which the game reads nothing itself: the thread goes on, if there is more to read.
void preStep();
// Is there more to read? (Then our thread sleeps where it would only wait.)
bool preBusy();
// The files the game asked for since the last call, for the log.
void preNote(char* text, unsigned cap);

#endif
