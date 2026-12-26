/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chat_api.h: the narrow interface between the online code (ppo_serve.c, which owns the online
 * connection) and the chat member (online/chat). On the Wii the chat
 * member is its own module, PPWCHAT.rel (online/wii/chat_wii.cpp: chat.c, Monocypher, the drawing),
 * linked by the main module (online/wii/chat_load.cpp) when ppw_net.json says "chat": true; its
 * _prolog(const PpwChatHost*) returns this table. On the PC the same table comes from
 * chat_member_api() (chat_member.c, no drawing). Both modules are built with the same compiler, so
 * the structs are shared as they are. Every function is called on the game's main thread.
 */
#ifndef PPW_CHAT_API_H
#define PPW_CHAT_API_H

#include <stdint.h>

#define PPW_CHAT_MAGIC 0x50574348u /* "PWCH" */
#define PPW_CHAT_VERSION 1u
/* A host of this version or later has ping_ms. The module takes any host from version 1 on, and the
 * host any module of PPW_CHAT_VERSION (a hand-installed module may be older than the slot's main). */
#define PPW_CHAT_HOST_PING 2u

/* What the chat member needs from its owner. */
typedef struct {
	uint32_t magic, version;
	/* JSON on the online connection (reliable, channel 0): online_send. -1 when it is not up. */
	int (*send)(const char *json, uint32_t len);
	/* Our own wording only (ids and counts, never another player's text). */
	void (*log)(const char *line);
	/* Milliseconds of a monotonic clock (ppw_time_ms). */
	uint32_t (*time_ms)(void);
	/* From version PPW_CHAT_HOST_PING: the round trip to the other player in milliseconds while an
	 * online match is being played, -1 otherwise (drawn over the match, as Dolphin shows its ping). */
	int32_t (*ping_ms)(void);
} PpwChatHost;

typedef struct {
	uint32_t magic, version;
	/* identity: chat-identity.key's contents (64 hex digits, CHAT_PLAN 3.5); uid: this account's;
	 * entropy: whatever varies at this moment (time base, ticks), mixed with the identity into the
	 * generator of group keys and nonces. 0 when ready, -1 when the identity is not 64 hex digits
	 * or the uid is not one (then nothing else may be called). */
	int (*init)(const char *identity, uint32_t identity_len, const char *uid, const void *entropy,
		    uint32_t entropy_len);
	/* hello's "chatKey": 64 hex digits. */
	const char *(*key_hex)(void);
	/* Every message mm sends on the online connection (online_set_handler): 1 when it was chat's. */
	int (*on_message)(const char *json, uint32_t len);
	/* Every loop top. online: the online connection is up (the deferred work runs only then);
	 * in_match: a match is being played (no public-key work, lines wait in the queue); shown: the
	 * player is on an online CSS where chat is drawn (LOCAL.screen 2 or 4: GameBridge 3096-3114). */
	void (*frame)(int online, int in_match, int shown);
	/* The game left the online CSS (CLEANUP_CONNECTION): chat-leave for a match group. */
	void (*leave_match)(void);
	/* The online connection dropped: a match group is asked back when it is up again. */
	void (*connection_lost)(void);
} PpwChat;

#endif
