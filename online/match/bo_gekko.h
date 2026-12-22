/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_gekko.h: GekkoNet's messages as Brawl Online's Dolphin sends them, byte for byte (the
 * payload of a 'G' datagram, or one message of a 'B' bundle: bo_frame.h).
 *
 * GekkoNet (upstream dolphin/Source/Core/Core/Brawlback/include/gekkonet, net.h and backend.cpp)
 * writes NetPacket {MsgHeader header; MsgBody body} with zpp_bits' default options. What that
 * gives, read from zpp_bits.h and checked against the real library (test/test_gekko.cpp):
 *   - every integer little-endian (zpp_bits copies native bytes; Dolphin runs on x86-64/ARM64);
 *   - a struct whose members' sizes add up to its sizeof (no padding) is copied whole, any other
 *     struct member by member: MsgHeader {u8 type; u16 magic} is 3 bytes, not 4;
 *   - the std::variant body: its index as one byte, then the alternative;
 *   - std::vector<u8>: its size as a u32, then the bytes;
 *   - bool: one byte (0 or 1 from GekkoNet; on reading, GekkoNet tests it as non-zero);
 *   - an empty struct (DisconnectMsg): nothing.
 * So a message is: type u8, magic u16, variant index u8, body:
 *   Inputs / SpectatorInputs (index 0): start_frame s32, input_count u16, total_size u16,
 *       compressed u8, inputs u32 n + n bytes
 *   InputAck (1): ack_frame s32, frame_advantage s8
 *   SyncRequest / SyncResponse (2): rng_data u16 (the sender's session magic)
 *   SessionHealth (3): frame s32, checksum u32
 *   NetworkHealth (4): send_time u64, received u8
 *   Disconnect (5): nothing
 *   DisconnectClaim (6): player s32, start_frame s32, last_frame s32, inputs u32 n + n bytes
 * The header's type and the variant index are separate on the wire; GekkoNet's sender always
 * writes the index that belongs to the type (bo_gekko_encode does the same).
 *
 * Plain C99, no allocation, any host byte order.
 */
#ifndef BO_GEKKO_H
#define BO_GEKKO_H

#include <stdint.h>

enum {
	BO_G_INPUTS = 1,
	BO_G_SPECTATOR_INPUTS,
	BO_G_INPUT_ACK,
	BO_G_SYNC_REQUEST,
	BO_G_SYNC_RESPONSE,
	BO_G_SESSION_HEALTH,
	BO_G_NETWORK_HEALTH,
	BO_G_DISCONNECT,
	BO_G_DISCONNECT_CLAIM
};

/* The variant's alternatives (MsgBody's order). */
enum {
	BO_GB_INPUT,
	BO_GB_INPUT_ACK,
	BO_GB_SYNC,
	BO_GB_SESSION_HEALTH,
	BO_GB_NETWORK_HEALTH,
	BO_GB_DISCONNECT,
	BO_GB_DISCONNECT_CLAIM,
	BO_GB_COUNT
};

/* GekkoNet's sizes: one gfPadStatus per player per frame; inputs go in packets of at most
 * 1 KiB of raw input (SendInputsToPeer); no packet is larger than 16 KiB (MAX_PACKET_SIZE). */
#define BO_GEKKO_INPUT_SIZE 0x40
#define BO_GEKKO_MAX_RAW_INPUTS 1024
#define BO_GEKKO_MAX_PACKET 16384
#define BO_GEKKO_HEADER 4 /* type, magic, variant index */

typedef struct {
	uint8_t type;   /* BO_G_* */
	uint16_t magic; /* the receiver's session magic (0 in a SyncRequest) */
	uint8_t body;   /* BO_GB_*; the decoder fills it from the wire, the encoder from type */
	union {
		struct {
			int32_t start_frame;
			uint16_t input_count;
			uint16_t total_size; /* the sender's inputs_len (u16) */
			uint8_t compressed;  /* inputs are delta + RLE (bo_gekko_unpack_inputs) */
			const uint8_t *inputs; /* into the decoded datagram / the caller's bytes */
			uint32_t inputs_len;
		} input;
		struct {
			int32_t ack_frame;
			int8_t frame_advantage;
		} ack;
		struct {
			uint16_t rng_data; /* the sender's session magic */
		} sync;
		struct {
			int32_t frame;
			uint32_t checksum;
		} health;
		struct {
			uint64_t send_time; /* ms, the original sender's clock; echoed back unchanged */
			uint8_t received;
		} net;
		struct {
			int32_t player, start_frame, last_frame;
			const uint8_t *inputs;
			uint32_t inputs_len;
		} claim;
	} u;
} BoGekkoMsg;

/* Writes `m` (its body chosen by m->type) to out. Returns the length, 0 when cap is too small or
 * the type is unknown. */
uint32_t bo_gekko_encode(const BoGekkoMsg *m, uint8_t *out, uint32_t cap);

/* Reads one message as zpp_bits reads it into a NetPacket: 0 and `m` filled (input pointers into
 * `data`), or -1 when zpp_bits would fail (too short, a variant index past the last, a vector
 * longer than what is left or than BO_GEKKO_MAX_PACKET). Bytes after the message are ignored, as
 * zpp_bits ignores them. The type is not checked against the body: GekkoNet ignores a body that
 * does not belong to the type, and so should the caller. */
int bo_gekko_decode(const uint8_t *data, uint32_t size, BoGekkoMsg *m);

/* The inputs of an Inputs message as GekkoNet's sender makes them: delta (each byte XOR the byte
 * `stride` before it) then RLE (count, value pairs), kept only when shorter than the raw bytes.
 * raw_len bytes of `out` are enough. Returns the length written; *compressed tells which. */
uint32_t bo_gekko_pack_inputs(const uint8_t *raw, uint32_t raw_len, uint32_t stride, uint8_t *out,
			      uint8_t *compressed);

/* The other way for a compressed message (OnInputs): RLE then delta decode into out. Returns the
 * length, or -1 where GekkoNet drops the packet (odd length, nothing out of something, or more
 * than cap bytes; GekkoNet's own bound is BO_GEKKO_MAX_PACKET). */
int32_t bo_gekko_unpack_inputs(const uint8_t *in, uint32_t len, uint32_t stride, uint8_t *out,
			       uint32_t cap);

/* GekkoNet's connect handshake with one remote peer (backend.cpp CheckStatusActors, OnSyncRequest,
 * OnSyncResponse), from the side of a session with that one remote. `own_magic` (never 0) is ours;
 * the peer's arrives in its sync messages. The peer counts as connected after NUM_TO_SYNC (4)
 * responses, as GekkoNet counts. */
#define BO_GEKKO_SYNC_DELAY_MS 200
#define BO_GEKKO_NUM_TO_SYNC 4
typedef struct {
	uint16_t own_magic;
	uint16_t peer_magic; /* 0 until heard */
	uint8_t sync_num;
	uint8_t connected;
	uint32_t last_sent_ms;
	uint8_t sent_once;
} BoGekkoLink;

void bo_gekko_link_init(BoGekkoLink *l, uint16_t own_magic);
/* Every poll: the sync message due now, if any (1 and `out` filled; 0 none). Sets connected once
 * NUM_TO_SYNC responses came, as CheckStatusActors does. */
int bo_gekko_link_poll(BoGekkoLink *l, uint32_t now_ms, BoGekkoMsg *out);
/* A decoded message from the peer: the reply it calls for (1 and `reply` filled; 0 none), and
 * whether it is for this session at all (*accept: its magic is ours; a SyncRequest is taken with
 * any magic other than ours, as GekkoNet takes it). */
int bo_gekko_link_on_msg(BoGekkoLink *l, const BoGekkoMsg *m, uint32_t now_ms, BoGekkoMsg *reply,
			 int *accept);

#endif
