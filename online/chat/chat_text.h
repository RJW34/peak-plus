/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chat_text.h: Brawl Online's chat text cleaner (upstream docs/chat-protocol.md section 5;
 * core/src/Online/ChatText.cpp, which test/test_chat.cpp compiles next to this file and compares
 * on every case of upstream's ChatTextTest.cpp and on random input). Every line another player sends
 * reaches the screen only through chat_clean, and every line we send is cleaned before it is signed.
 *
 * Plain C99, no allocation, no libc.
 */
#ifndef PPW_CHAT_TEXT_H
#define PPW_CHAT_TEXT_H

#include <stdint.h>

#define CHAT_MAX_MESSAGE_CODE_POINTS 100
#define CHAT_MAX_MESSAGE_BYTES 300
#define CHAT_MAX_NAME_CODE_POINTS 32
#define CHAT_MAX_COMBINING_RUN 2

/* `text` (len bytes) cleaned into out (cap bytes, NUL-terminated; cap > max_bytes is enough).
 * Returns the cleaned length, or -1 when it is not valid UTF-8 or nothing is left (Clean's
 * nullopt). Steps, in order: invalid UTF-8 drops the whole text; controls, bidi, zero-width, tag,
 * variation-selector, private-use and noncharacter code points removed; whitespace runs become
 * one space, none leading or trailing; at most CHAT_MAX_COMBINING_RUN combining marks in a row;
 * at most max_code_points code points and max_bytes bytes. */
int chat_clean(const char *text, uint32_t len, uint32_t max_code_points, uint32_t max_bytes,
	       char *out, uint32_t cap);

/* One code point of valid UTF-8 at text[*pos] (len bytes in all); advances *pos. Returns -1 (and
 * leaves *pos) on an invalid or truncated sequence, an overlong form, a surrogate or a value above
 * U+10FFFF. */
int32_t chat_utf8_decode(const char *text, uint32_t len, uint32_t *pos);

/* The length of the longest prefix of valid UTF-8 `text` with at most max_code_points code points
 * and max_bytes bytes (ChatText::Truncate). */
uint32_t chat_utf8_truncate(const char *text, uint32_t len, uint32_t max_code_points, uint32_t max_bytes);

#endif
