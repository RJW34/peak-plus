/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * mirrorprobe: the live mirror (mirror.c) on a PC, fed a recorded game, so its stream can be checked
 * against the recording: a session's fields as the barrier leaves them, from a state message made of
 * the recording's SETP (read by bo_read_control, as a host's state is), then each frame's pads and
 * checksum through the session's hook in the order bo_session calls it, over TCP to the receiver
 * (tools/peakplus_mirror.py).
 *
 *   mirrorprobe <state.json> <session.bin> <frames.bin> <host 0|1> <match_index> <local_slot>
 *               <host_slot> <ip:port> [frame_ms]
 *
 * frames.bin: per frame u32 frame, u32 checksum (little-endian), then 4 * 0x40 bytes of pads.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "../mirror.h"
#include "../mm.h"
#include "../match/bo_control.h"

static BoSession S;
static MmResult R;
static int connected;

const MmResult *mm_result(void) { return &R; }

static const uint8_t *no_memory(void *ctx, uint32_t addr, uint32_t size)
{
	(void)ctx;
	(void)addr;
	(void)size;
	return 0;
}

static void log_line(void *ctx, const char *line)
{
	(void)ctx;
	printf("%s\n", line);
	if (strstr(line, "connected to"))
		connected = 1;
}

static uint8_t *read_file(const char *path, uint32_t *len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b;
	long n;
	if (!f)
		return 0;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = (uint8_t *)malloc((size_t)n + 1);
	*len = (uint32_t)fread(b, 1, (size_t)n, f);
	b[*len] = 0;
	fclose(f);
	return b;
}

int main(int argc, char **argv)
{
	static BoControlIn in;
	uint32_t state_len, session_len, frames_len, pos = 0, list, i;
	uint8_t *state, *session, *frames;
	BoTaskOrder *order;
	char name[BO_TASK_NAME_MAX + 1];
	int host, frame_ms;
	if (argc < 9) {
		fprintf(stderr, "usage: mirrorprobe <state.json> <session.bin> <frames.bin> <host> <match_index> "
				"<local_slot> <host_slot> <ip:port> [frame_ms]\n");
		return 2;
	}
	state = read_file(argv[1], &state_len);
	session = read_file(argv[2], &session_len);
	frames = read_file(argv[3], &frames_len);
	if (!state || !session || !frames || bo_read_control((const char *)state, state_len, &in) != 0) {
		fprintf(stderr, "cannot read the inputs\n");
		return 1;
	}
	host = atoi(argv[4]);
	frame_ms = argc > 9 ? atoi(argv[9]) : 2;
	S.cfg.host = (uint8_t)host;
	S.session_seed = in.seed;
	S.match_index = (uint32_t)atoi(argv[5]);
	S.local_slot = (uint8_t)atoi(argv[6]);
	S.barrier_host_left = (uint8_t)(atoi(argv[7]) == S.local_slot);
	S.match_ports = in.ports;
	S.setup_hash = in.setup_hash;
	S.setup_key_len = in.setup_key_len;
	bo_hex(in.setup_key_hex, in.setup_key_len, S.setup_key);
	S.setup = in.match_setup;
	S.holds_valid = 1;
	memcpy(S.holds, in.holds, sizeof(S.holds));
	S.game_set_frame = -1;
	order = host ? &S.task_order : &S.peer.task_order;
	memcpy(host ? S.init_block : S.peer.init_block, in.init_block, BO_INIT_BLOCK_SIZE);
	if (host)
		S.sync = in.sync;
	else
		S.peer.sync = in.sync;
	order->lists = in.task_lists;
	while (bo_tasks_next(&in, &pos, &list, name) == 0) {
		const uint32_t n = (uint32_t)strlen(name) + 1;
		memcpy(order->names + order->len, name, n);
		order->len += n;
		++order->counts[list];
	}
	S.env.mem.r.ptr = no_memory;
	S.run.delay = 2;
	strcpy(R.match_id, "mirrorprobe");
	R.is_host = host;
	R.mode = MM_MODE_DIRECT;
	R.player_count = 2;
	strcpy(R.players[0].display_name, "Player 1");
	strcpy(R.players[1].display_name, "Player 2");
	R.players[host ? 0 : 1].is_local = 1;

	if (mirror_config(argv[8]) != 0) {
		fprintf(stderr, "bad address %s\n", argv[8]);
		return 1;
	}
	mirror_session_block(session, session_len);
	for (i = 0; i < 500 && !connected; ++i) {
		mirror_frame(log_line, 0);
		Sleep(10);
	}
	if (!connected) {
		fprintf(stderr, "no connection\n");
		return 1;
	}
	mirror_event(&S, BO_MIRROR_START, -1, 0);
	/* bo_session's order: frame f's pads in its loop top, its checksum in the next one's */
	for (i = 0; i + 264 <= frames_len; i += 264) {
		uint32_t frame, crc;
		memcpy(&frame, frames + i, 4);
		memcpy(&crc, frames + i + 4, 4);
		if (frame > 0) {
			uint32_t prev;
			memcpy(&prev, frames + i - 260, 4);
			mirror_event(&S, BO_MIRROR_CRC, (int32_t)frame - 1, &prev);
		}
		mirror_event(&S, BO_MIRROR_PADS, (int32_t)frame, frames + i + 8);
		mirror_frame(log_line, 0);
		if (frame_ms)
			Sleep((DWORD)frame_ms);
	}
	mirror_event(&S, BO_MIRROR_END, -1, "game set");
	for (i = 0; i < 300; ++i) {
		mirror_frame(log_line, 0);
		Sleep(10);
	}
	printf("mirrorprobe: %u frames sent\n", frames_len / 264);
	return 0;
}
