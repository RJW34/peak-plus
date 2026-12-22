/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chat.h: a Brawl Online chat member, as upstream's Dolphin is one (docs/chat-protocol.md;
 * core/src/Online/Chat.cpp, whose group, key, send and receive logic this ports, for the 1v1 match
 * group first but up to BO's 4 members). mm relays end-to-end encrypted boxes over the game's
 * online connection; this file makes and reads the chat-* JSON of that connection and nothing else:
 * no sockets, no files, no drawing (the caller does those).
 *
 * Single-threaded, no allocation, no clock of its own: times are milliseconds of any monotonic clock
 * (uint32_t, wrapping). The caller (the online connection's owner) drives it:
 *
 *   chat_init(st, identity_seed, random_seed, uid, send, log, ctx)   once
 *   chat_key_hex(st)                       hello's "chatKey" (64 hex digits)
 *   chat_on_server_message(st, json, len, now)
 *                                          every message mm sends on the online connection: 1 when
 *                                          it was a chat-* message (consumed), 0 when it is not chat
 *   chat_step(st, now, max_pk)             while the connection is online (upstream's TakeOutbox):
 *                                          the deferred work, at most max_pk public-key operations
 *                                          (Ed25519 sign or verify, X25519), each 3-7 ms on a Wii;
 *                                          0 in a match does only the cheap duties. JSON to send goes
 *                                          out through `send`. Returns 1 while work is left.
 *   chat_send(st, text, len, now)          a line from this player (quick chat)
 *   chat_leave_match(st)                   the match's online session ended (sends chat-leave)
 *   chat_connection_lost(st)               the online connection dropped: a match group is kept and
 *                                          asked back with chat-rejoin at the next chat_step
 *
 * Where upstream does everything as a message arrives, this does the cheap checks then and queues
 * what needs a public-key operation for chat_step (CHAT_PLAN 3.7: no public-key work in a match, at
 * most one per frame on the menus). The outcome is upstream's, message for message, except where a
 * member's group key changes, or the connection drops, while a line from them waits in the queue:
 * such a line is dropped (counted in drop_stale) where upstream would have shown it.
 *
 * Received lines, our own and system lines ("bob joined", errors) go into a ring of CHAT_MAX_LINES,
 * oldest first (chat_line). Every incoming name and line has been through chat_clean.
 */
#ifndef PPW_CHAT_H
#define PPW_CHAT_H

#include <stdint.h>
#include "chat_crypto.h"
#include "chat_text.h"

#define CHAT_MAX_MEMBERS 4
#define CHAT_MAX_PACKET 8192   /* mm's limit for a message on the online connection */
#define CHAT_MAX_PAST_KEYS 8
#define CHAT_RECEIVE_BURST 8   /* per sender, on top of mm's limit: burst 8, then 1.5 a second */
#define CHAT_SEND_BURST 5      /* our own limit, as mm's: 5 in 5 s, 30 a minute */
#define CHAT_SEND_PER_MINUTE 30
#define CHAT_KEY_RESEND_MS 3000
#define CHAT_REJOIN_WAIT_MS 100000
#define CHAT_MAX_HIDDEN 500
#ifndef CHAT_MAX_LINES
#define CHAT_MAX_LINES 6       /* upstream keeps 100; the Wii shows the newest few */
#endif
#ifndef CHAT_MAX_QUEUED
#define CHAT_MAX_QUEUED 8      /* received boxes waiting for chat_step (a match's lines) */
#endif
#ifndef CHAT_MAX_PENDING
#define CHAT_MAX_PENDING 4     /* our lines waiting for chat_step (upstream: 8) */
#endif
#define CHAT_NAME_CAP 65       /* a cleaned displayName (at most 64 bytes arrive) */
#define CHAT_CODE_CAP 33
#define CHAT_TEXT_CAP (CHAT_MAX_MESSAGE_BYTES + 1)
/* chat-send with a box for each of 3 other members of the longest group id */
#define CHAT_JSON_OUT (64 + CHAT_MAX_GROUP_ID + 3 * (CHAT_UID_LEN + 6 + 2 * CHAT_MAX_BOX_BYTES))

enum { CHAT_NONE = 0, CHAT_ROOM = 1, CHAT_MATCH = 2 };
enum { CHAT_LINE_MESSAGE = 0, CHAT_LINE_OWN = 1, CHAT_LINE_SYSTEM = 2 };
typedef enum {
	CHAT_SENT = 0,
	CHAT_EMPTY,      /* nothing left after cleaning */
	CHAT_NO_GROUP,   /* not in a room or match group */
	CHAT_NO_READERS, /* nobody else's group key is known yet */
	CHAT_TOO_FAST    /* over the local limit (mm's: 5 in 5 s, 30 a minute) */
} ChatSendResult;

/* JSON to send on the online connection (reliable, channel 0). */
typedef void (*ChatSendFn)(void *ctx, const char *json, uint32_t len);
/* Our own wording, ids and counts only, never another player's text. May be 0. */
typedef void (*ChatLogFn)(void *ctx, const char *line);

typedef struct {
	uint8_t kx[32];
	uint64_t seq;
} ChatPastKey;

typedef struct {
	uint8_t used;
	char uid[CHAT_UID_LEN + 1];
	char name[CHAT_NAME_CAP];      /* cleaned, "?" if nothing was left */
	char code[CHAT_CODE_CAP];      /* cleaned connect code, may be empty */
	uint8_t id_key[32];            /* Ed25519 identity, from mm */
	uint8_t has_kx, kx[32];        /* the group key, its signature checked against id_key */
	uint8_t has_pair, pair[32];    /* the pair key with this member (other members only) */
	uint64_t last_seq;
	ChatPastKey past[CHAT_MAX_PAST_KEYS]; /* earlier group keys and the last seq under each */
	uint8_t npast;
	uint8_t hidden;                /* ignored (chat_hidden_apply, chat_set_hidden) */
	/* receive rate: tokens in 1/2000ths (burst 8 = 16000, 1.5 a second = 3 a millisecond) */
	uint32_t tokens, refilled_ms;
	/* the last (kx, kxSig) checked against id_key, and the answer */
	uint8_t checked, checked_ok, checked_kx[32], checked_sig[64];
	/* deferred work: a (kx, kxSig) to check; the pair key to derive */
	uint8_t offer_pending, offer_kx[32], offer_sig[64];
	uint8_t pair_pending;
	uint32_t epoch;                /* changes with every change of kx: queued lines are tagged */
} ChatMember;

typedef struct {
	uint8_t kind;                  /* CHAT_LINE_* */
	uint8_t color;                 /* 0-3, the sender's joining order */
	uint8_t hidden;                /* the sender was ignored when it arrived (ChatMember.hidden) */
	char uid[CHAT_UID_LEN + 1];    /* sender (message, own); empty for system lines */
	char name[CHAT_NAME_CAP];      /* sender's name when it arrived */
	char text[CHAT_TEXT_CAP];      /* cleaned */
} ChatLine;

typedef struct {
	uint8_t used;
	uint8_t slot;
	uint32_t epoch;                /* the sender's at arrival, or 0xFFFFFFFF: their key was being checked */
	uint32_t now_ms;
	uint16_t len;
	char from[CHAT_UID_LEN + 1];
	uint8_t box[CHAT_MAX_BOX_BYTES];
} ChatQueued;

typedef struct {
	char uid[CHAT_UID_LEN + 1];
	char name[CHAT_NAME_CAP];
	char code[CHAT_CODE_CAP];
	uint8_t id_key[32];
	uint8_t has_kx, kx[32], sig[64];
} ChatParsedMember;

typedef struct {
	uint32_t received, accepted, sent, groups;
	uint32_t drop_json, drop_member, drop_box, drop_plaintext, drop_replay, drop_signature,
		drop_text, drop_rate, bad_keys, bad_groups;
	uint32_t drop_queue, drop_stale; /* ours: the queue was full; dropped by a key change (above) */
	uint32_t pk_ops;                 /* public-key operations done */
} ChatCounters;

typedef struct {
	ChatSendFn send;
	ChatLogFn log;
	void *ctx;

	ChatIdentity identity;
	char identity_hex[65];
	char uid[CHAT_UID_LEN + 1];
	ChatRng rng;

	/* the group */
	uint8_t kind;                  /* CHAT_NONE, CHAT_ROOM, CHAT_MATCH */
	char group[CHAT_MAX_GROUP_ID + 1];
	ChatMember members[CHAT_MAX_MEMBERS]; /* slots; order[] is mm's (joining) order */
	uint8_t order[CHAT_MAX_MEMBERS], nmembers;
	uint32_t members_serial;       /* changes when someone joins or leaves, or the group changes */
	uint8_t key_secret[32], key_pub[32], key_ready; /* our X25519 group key */
	uint8_t kx_sig[64], kx_sig_ready;               /* its signature (deterministic: kept) */
	uint8_t key_check_due;         /* a chat-group came: send chat-key if mm lacks ours */
	uint32_t key_check_ms;
	uint8_t key_sent;
	uint32_t key_sent_ms;
	uint64_t seq;

	uint8_t rejoin_due, rejoin_sent;
	uint32_t rejoin_sent_ms;

	char pending[CHAT_MAX_PENDING][CHAT_TEXT_CAP];
	uint8_t npending;
	uint32_t sent_times[CHAT_SEND_PER_MINUTE];
	uint8_t nsent;

	ChatQueued queue[CHAT_MAX_QUEUED];
	uint8_t queue_head, queue_count;

	ChatLine lines[CHAT_MAX_LINES];
	uint8_t lines_head, lines_count;
	uint32_t lines_serial;         /* changes with every line added or cleared */

	ChatCounters counters;

	/* scratch */
	ChatParsedMember parsed[CHAT_MAX_MEMBERS];
	uint8_t msg[CHAT_SIGMSG_MAX];
	uint8_t ad[CHAT_AD_MAX];
	uint8_t plain[CHAT_MAX_BOX_BYTES];
	uint8_t box[CHAT_MAX_BOX_BYTES];
	char json[CHAT_JSON_OUT];
} ChatState;

/* identity_seed: the Ed25519 seed (chat-identity.key's, see chat_identity_parse); random_seed: 32
 * random bytes for group keys and nonces (chat_crypto.h ChatRng); uid: this player's account uid
 * (36 characters, lowercase). Both seeds are copied. */
void chat_init(ChatState *st, const uint8_t identity_seed[32], const uint8_t random_seed[32],
	       const char *uid, ChatSendFn send, ChatLogFn log, void *ctx);
/* More entropy for group keys and nonces: the time base at least, whenever it is at hand. */
void chat_mix_entropy(ChatState *st, const void *data, uint32_t len);
const char *chat_key_hex(const ChatState *st);

int chat_on_server_message(ChatState *st, const char *json, uint32_t len, uint32_t now_ms);
int chat_step(ChatState *st, uint32_t now_ms, uint32_t max_pk);
ChatSendResult chat_send(ChatState *st, const char *text, uint32_t len, uint32_t now_ms);
void chat_leave_match(ChatState *st);
void chat_connection_lost(ChatState *st);

/* Whether a line sent now has a reader (upstream's AnyReader; a key still being checked counts). */
int chat_any_reader(const ChatState *st);
/* Members in mm's order (0 .. nmembers-1); 0 past the end. */
const ChatMember *chat_member(const ChatState *st, uint32_t i);
/* Lines, oldest first (0 .. chat_line_count-1). */
uint32_t chat_line_count(const ChatState *st);
const ChatLine *chat_line(const ChatState *st, uint32_t i);

/* The ignore list, chat-hidden.json ({"hidden": ["<uid>", ...]}; at most 64 KiB; uids that are
 * not 36-character lowercase uids are skipped; the first CHAT_MAX_HIDDEN uids count).
 * chat_hidden_contains: 1 listed, 0 not, -1 not that format. chat_hidden_apply sets every current
 * member's flag from it (call it when members_serial changes); -1 leaves the flags as they were.
 * Nothing here writes the file: the installer copies it (CHAT_PLAN 3.5). */
int chat_hidden_contains(const char *json, uint32_t len, const char *uid);
int chat_hidden_apply(ChatState *st, const char *json, uint32_t len);
void chat_set_hidden(ChatState *st, const char *uid, int hidden);
/* Every other member is ignored (upstream folds the window then); 0 when there is nobody else. */
int chat_all_others_hidden(const ChatState *st);

/* A JSON string value (span starting at its quote) decoded as picojson decodes it (escapes,
 * surrogate pairs; raw control characters refused) into out, at most max bytes plus a NUL. Returns
 * its length, -2 when it is not a string, -1 when it is malformed or longer than max. Used for the
 * quick chat file too. */
int chat_json_string(const char *p, uint32_t n, char *out, uint32_t max);

int chat_is_uid(const char *s, uint32_t len);

#endif
