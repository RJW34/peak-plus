// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// chat_load.h: the main module's side of the chat module (PPWCHAT.rel; chat_load.cpp).

#ifndef PPW_CHAT_LOAD_H
#define PPW_CHAT_LOAD_H

extern "C" {
#include "../chat/chat_api.h"
}

// Links the chat module of the release this boot runs (update slot `slot`, 1 or 2, from boot.txt; 0: the
// hand-installed files) and starts its chat member with /Project+/chat-identity.key and this account's
// uid: its table, or 0 (logged why: no key file, no module, not linked, another build).
const PpwChat* chatLoad(const char* uid, unsigned slot);

#endif
