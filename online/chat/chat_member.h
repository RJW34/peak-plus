/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chat_member.h: one chat member (chat.c, a static ChatState) behind the PpwChat table of chat_api.h,
 * the same on the Wii (PPWCHAT.rel, online/wii/chat_wii.cpp, which adds the drawing and the pads) and
 * the PC (ppoprobe). frame() runs chat_step while the online connection is up, with no public-key
 * work in a match and at most one a frame on the menus. It also keeps the player's
 * quick chat messages and ignore list, as the card has them.
 */
#ifndef PPW_CHAT_MEMBER_H
#define PPW_CHAT_MEMBER_H

#include "chat_api.h"
#include "chat.h"
#include "chat_quick.h"

/* The table, its host set. frame: the table's frame entry (the Wii's wraps chat_member_frame with its
 * drawing), or 0 for chat_member_frame itself. */
const PpwChat *chat_member_api(const PpwChatHost *host, void (*frame)(int online, int in_match, int shown));
void chat_member_frame(int online, int in_match, int shown);
/* For the drawing: the lines (chat_line), their serial, the counters. */
const ChatState *chat_member_state(void);

/* The quick chat messages: quick-chat.json's contents (chat_quick.h), or 0 / not that format for
 * the defaults. 0 when the file's were taken, -1 the defaults. */
int chat_member_set_quick(const char *json, uint32_t len);
/* The ignore list: chat-hidden.json's contents, kept by the caller for the session (applied to every
 * group's members as they change). 0 taken, -1 not that format (nobody is ignored). */
int chat_member_set_hidden(const char *json, uint32_t len);
/* Each game frame, with the four GameCube controllers' buttons as the game read them: quick chat
 * (chat_qc_pads), usable when the last frame() said the player is on the set's CSS, not in a match,
 * css_scene says the character select is up, the player is in a chat group and a message is set.
 * mask[i]: the bits to take out of port i's buttons. */
void chat_member_pads(const uint32_t buttons[4], int css_scene, uint32_t mask[4]);
const ChatQcPads *chat_member_quick(void);
const ChatQcMessages *chat_member_quick_messages(void);

#endif
