/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_frame.h: the datagrams of a Brawl Online match after the ENet ConnectToken handshake: raw UDP
 * on the same port, the first byte saying what each one is (upstream core/src/Rollback/
 * GameplaySession.cpp NetThread; layouts from core/src/Rollback/PeerData.cpp and
 * dolphin/Source/Core/Core/Rollback/InputSuggest.cpp):
 *
 *   'C' text            one JSON control message (bo_control.h), at most BO_CONTROL_MAX bytes
 *   'F' id piece count  a piece of a control message too large for one datagram
 *   'G' message         one GekkoNet message (bo_gekko.h)
 *   'B' {len message}*  several GekkoNet messages, len u16 LE (to a peer whose state has "gb")
 *   'P' 8 bytes         ping: answer with the same 9 bytes as 'Q'
 *   'Q' 8 bytes         the answer to our ping (Dolphin's 8 bytes are its clock in us, host order)
 *   'K' bits            IPv6 path note (only between players who both have IPv6)
 *   'S' ...             input suggestion (only to a peer whose state has "sg")
 *
 * Every multi-byte field is little-endian. Plain C99, no allocation, any host byte order.
 */
#ifndef BO_FRAME_H
#define BO_FRAME_H

#include <stdint.h>

#define BO_DG_CONTROL 'C'
#define BO_DG_PIECE 'F'
#define BO_DG_GEKKO 'G'
#define BO_DG_BUNDLE 'B'
#define BO_DG_PING 'P'
#define BO_DG_PONG 'Q'
#define BO_DG_PATH 'K'
#define BO_DG_SUGGEST 'S'
#define BO_DG_PACE 'W'     /* ours, only between two Wiis that roll back (bo_session.c, the pace) */

/* PeerData.h: control messages up to 16 KiB; datagrams of at most 1200 bytes, or 548 (576 less the
 * IP and UDP headers) to a peer whose state has "sp"; pieces carry 'F', id u32, index u8, count u8. */
#define BO_CONTROL_MAX 16384
#define BO_DATAGRAM_MAX 1200
#define BO_DATAGRAM_SMALL 548
#define BO_PIECE_HEADER 7
#define BO_PIECE_MAX (BO_DATAGRAM_MAX - BO_PIECE_HEADER)
#define BO_PIECE_SMALL (BO_DATAGRAM_SMALL - BO_PIECE_HEADER)
#define BO_PIECES_MAX 31 /* (BO_CONTROL_MAX + BO_PIECE_SMALL - 1) / BO_PIECE_SMALL */

/* The number of datagrams control message `len` goes in (0 when it is over BO_CONTROL_MAX and
 * needs pieces: Dolphin sends nothing then). max_datagram: BO_DATAGRAM_MAX or BO_DATAGRAM_SMALL
 * (anything else is taken as BO_DATAGRAM_MAX, as ControlDatagrams does). */
uint32_t bo_control_count(uint32_t len, uint32_t max_datagram);

/* Datagram k (0 .. count-1) of `text`, as ControlDatagrams orders them: one 'C' packet, or the
 * 'F' piece (first + k) % count with message id `id`. out needs max_datagram bytes. Returns the
 * datagram's length. */
uint32_t bo_control_datagram(const char *text, uint32_t len, uint32_t id, uint32_t first, uint32_t k,
			     uint32_t max_datagram, uint8_t *out);

/* Puts 'F' pieces back together, one message in progress per source, as ControlReassembler does
 * (the same checks, the least recently heard source forgotten when all slots are taken). The
 * caller owns the slots (each holds a whole message: about 17.6 KB) and decides how many. */
typedef struct {
	uint64_t source; /* address << 16 | port, as GameplaySession makes it */
	uint32_t id;
	uint32_t have;   /* bit i: piece i is in */
	uint32_t touched;
	uint16_t piece;  /* the size of every piece but the last (0: only the last has come) */
	uint16_t last_len;
	uint8_t count;   /* 0: the slot is free */
	uint8_t text[BO_CONTROL_MAX + BO_PIECE_MAX]; /* piece i at i * piece; the last at the end */
	uint8_t last[BO_PIECE_MAX];
} BoReasmSlot;

typedef struct {
	BoReasmSlot *slots;
	uint32_t nslots;
	uint32_t clock;
} BoReasm;

void bo_reasm_init(BoReasm *r, BoReasmSlot *slots, uint32_t nslots);
/* One 'F' datagram from `source`. Returns the whole message's length once this piece completes it
 * (*text points into the slot, valid until the next call for that source), else 0. */
uint32_t bo_reasm_add(BoReasm *r, uint64_t source, const uint8_t *data, uint32_t size,
		      const uint8_t **text);

/* GekkoNet bundles (PeerData.h AppendGekkoBundle / SplitGekkoBundle). */
#define BO_BUNDLE_MAX BO_DATAGRAM_MAX
#define BO_BUNDLE_MAX_MSGS 64

/* Appends message `msg` to the 'B' datagram in bundle[0 .. *len) (starting it when *len is 0).
 * 0 when done; -1, unchanged, when it would be over BO_BUNDLE_MAX bytes or BO_BUNDLE_MAX_MSGS
 * messages, or msg is empty. bundle has BO_BUNDLE_MAX bytes. */
int bo_bundle_append(uint8_t *bundle, uint32_t *len, const uint8_t *msg, uint32_t size);

typedef struct {
	const uint8_t *p;
	uint32_t n;
} BoBytes;

/* The messages of a 'B' datagram (data starts with the 'B') into out (BO_BUNDLE_MAX_MSGS of them):
 * their number, or -1 for a malformed one (a length of 0 or past the end, too many, none), which
 * Dolphin drops whole. */
int bo_bundle_split(const uint8_t *data, uint32_t size, BoBytes *out);

/* Pings: 'P' and 8 bytes; the answer is the same bytes with 'Q'. Ours carry a time in us, LE. */
#define BO_PING_SIZE 9
void bo_ping(uint8_t out[BO_PING_SIZE], uint64_t now_us);
uint64_t bo_pong_time(const uint8_t in[BO_PING_SIZE]);

/* Input suggestions: 'S', version 1, frame s32, sequence u32, the input (0x40 bytes). */
#define BO_SUGGEST_HEADER 10
#define BO_SUGGEST_SIZE (BO_SUGGEST_HEADER + 0x40)
void bo_suggest_encode(int32_t frame, uint32_t seq, const uint8_t input[0x40], uint8_t out[BO_SUGGEST_SIZE]);
/* 0 and the fields (input points into data), or -1 when it is not one. */
int bo_suggest_decode(const uint8_t *data, uint32_t size, int32_t *frame, uint32_t *seq,
		      const uint8_t **input);

#endif
