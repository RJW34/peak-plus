/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chat_quick.h: Brawl Online's quick chat as data (upstream docs/design/quick-chat.md;
 * core/src/Online/QuickChat.cpp's file and presses, launcher/src-tauri/crates/common/src/
 * quick_chat.rs's defaults). 16 messages, message 4 * group + direction, directions clockwise from
 * up. On the CSS the first D-pad press opens that direction's group of four, the second sends the
 * message in its direction as an ordinary chat line (chat_send); B closes an open group, and so does
 * 3 s without a press. Reading the pad and drawing the menu are phase C3's.
 *
 * Plain C99, no allocation, no libc.
 */
#ifndef PPW_CHAT_QUICK_H
#define PPW_CHAT_QUICK_H

#include <stdint.h>
#include "chat_text.h"

#define CHAT_QC_MESSAGES 16
#define CHAT_QC_OPEN_MS 3000
enum { CHAT_QC_UP = 0, CHAT_QC_RIGHT = 1, CHAT_QC_DOWN = 2, CHAT_QC_LEFT = 3, CHAT_QC_CANCEL = -1 };
#define chat_qc_index(group, direction) (4 * (group) + (direction))

/* Each cleaned as a chat line; "" is no message (the menu's dash). */
typedef struct {
	char text[CHAT_QC_MESSAGES][CHAT_MAX_MESSAGE_BYTES + 1];
} ChatQcMessages;

/* What every BO player starts with (Slippi's, with Right/Down "nerf jigglypuff"). */
extern const char *const chat_qc_defaults[CHAT_QC_MESSAGES];
void chat_qc_set_defaults(ChatQcMessages *m);
/* quick-chat.json ({"version": 1, "messages": [16 strings]}, at most 64 KiB): 0 and *out filled,
 * each message cleaned (one with nothing left is ""); -1, out untouched, when it is not that. */
int chat_qc_parse(const char *json, uint32_t len, ChatQcMessages *out);
/* Any message set (else the D-pad stays the hand's). */
int chat_qc_any(const ChatQcMessages *m);

typedef struct {
	uint8_t open;
	uint8_t group;           /* the open group: CHAT_QC_UP .. CHAT_QC_LEFT */
	uint32_t since_ms;       /* when it opened */
	uint32_t last_press_ms;
} ChatQuick;

/* Each frame before the presses: closes an open group 3 s after its last press, or when quick chat
 * cannot be used now (usable: on the set's CSS, chat shown, a message set). Returns q->open. */
int chat_qc_tick(ChatQuick *q, uint32_t now_ms, int usable);
/* A D-pad press (CHAT_QC_UP..LEFT) or B (CHAT_QC_CANCEL): the message index to send now (pass it to
 * chat_send, then chat_qc_result), or -1. */
int chat_qc_press(ChatQuick *q, const ChatQcMessages *m, int press, uint32_t now_ms);
/* The send's outcome: sent closes the group; refused keeps it open (with why under it). */
void chat_qc_result(ChatQuick *q, int sent);

#endif
