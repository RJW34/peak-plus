/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chat_member.h: one chat member (chat.c, a static ChatState) behind the PpwChat table of chat_api.h,
 * the same on the Wii (PPWCHAT.rel, online/wii/chat_wii.cpp, which adds the drawing) and the PC
 * (ppoprobe). frame() runs chat_step while the online connection is up, with no public-key work in a
 * match and at most one a frame on the menus (CHAT_PLAN 3.7).
 */
#ifndef PPW_CHAT_MEMBER_H
#define PPW_CHAT_MEMBER_H

#include "chat_api.h"
#include "chat.h"

/* The table, its host set. frame: the table's frame entry (the Wii's wraps chat_member_frame with its
 * drawing), or 0 for chat_member_frame itself. */
const PpwChat *chat_member_api(const PpwChatHost *host, void (*frame)(int online, int in_match, int shown));
void chat_member_frame(int online, int in_match, int shown);
/* For the drawing: the lines (chat_line), their serial, the counters. */
const ChatState *chat_member_state(void);

#endif
