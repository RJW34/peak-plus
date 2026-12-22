/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chat_member.c: see chat_member.h. One chat member (chat.c) behind the PpwChat table (chat_api.h).
 */
#include "chat_member.h"
#include "chat_crypto.h"

static ChatState st;
static const PpwChatHost *host;

static void send_fn(void *ctx, const char *json, uint32_t len)
{
	(void)ctx;
	host->send(json, len);
}

static void log_fn(void *ctx, const char *line)
{
	(void)ctx;
	host->log(line);
}

const ChatState *chat_member_state(void) { return &st; }

static int member_init(const char *identity, uint32_t identity_len, const char *uid, const void *entropy,
		       uint32_t entropy_len)
{
	static const char label[] = "ppw-chat-rng-v1";
	uint8_t seed[32];
	uint32_t n = 0;
	while (uid[n] && n <= CHAT_UID_LEN)
		++n;
	if (chat_identity_parse(identity, identity_len, seed) != 0 || !chat_is_uid(uid, n))
		return -1;
	/* The generator starts from the identity seed (a secret only this card holds) and the moment's
	 * entropy: its state is BLAKE2b of both before the first byte comes out (chat_crypto.h ChatRng). */
	chat_init(&st, seed, seed, uid, send_fn, log_fn, 0);
	chat_mix_entropy(&st, label, sizeof(label) - 1);
	chat_mix_entropy(&st, entropy, entropy_len);
	chat_wipe(seed, sizeof(seed));
	return 0;
}

static const char *member_key_hex(void) { return chat_key_hex(&st); }

static int member_on_message(const char *json, uint32_t len)
{
	const uint32_t now = host->time_ms();
	if (!chat_on_server_message(&st, json, len, now))
		return 0;
	chat_mix_entropy(&st, &now, sizeof(now)); /* when it arrived: a little more that varies */
	return 1;
}

void chat_member_frame(int online, int in_match, int shown)
{
	(void)shown;
	if (online)
		chat_step(&st, host->time_ms(), in_match ? 0 : 1);
}

static void member_leave_match(void) { chat_leave_match(&st); }
static void member_connection_lost(void) { chat_connection_lost(&st); }

const PpwChat *chat_member_api(const PpwChatHost *h, void (*frame)(int, int, int))
{
	static PpwChat api = {PPW_CHAT_MAGIC, PPW_CHAT_VERSION, member_init, member_key_hex, member_on_message, 0,
			      member_leave_match, member_connection_lost};
	host = h;
	api.frame = frame ? frame : chat_member_frame;
	return &api;
}
