/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_lockstep.h: the Wii's side of GekkoNet in a running 1v1: it speaks the
 * messages of Brawl Online's GekkoLib (dolphin/Source/Core/Core/Brawlback/include/gekkonet,
 * backend.cpp and game_session.cpp, written BK and GSN below) to one remote. By itself it never
 * predicts and never rolls back: a frame runs only once the remote's input for it is here, as GekkoNet
 * runs with an input prediction window of 0. With `guesses` set the caller (bo_session.c) may run
 * frames before that and go back to them (bo_ls_rewind); only frames that ran with the remote's real
 * input (before `sure`) count as run for the remote. To a Dolphin peer this looks like a peer that is a little
 * behind; GekkoNet's frame advantage (each side's own delay counted in, GSN HandleReceivedInputs)
 * makes the Dolphin's time sync settle where a Wii with delay >= the one-way latency never waits.
 *
 * What goes out, as GekkoNet sends it:
 *   Inputs     every local input the remote has not acked, 16 frames (1 KiB raw) a message, delta
 *              + RLE when that is shorter (BK SendInputsToPeer); nothing new since the last send:
 *              again at most every 40 ms (INPUT_RETRY_INTERVAL)
 *   InputAck   the newest remote frame held with every one before it, with our frame advantage
 *              (current frame - that frame + our delay), once per poll that brought inputs
 *   SessionHealth  each frame's checksum, once the frame has run (all our frames are confirmed)
 *   NetworkHealth  the remote's echoed back; our own every 500 ms (NET_CHECK_DELAY)
 *   Disconnect when we drop the remote (silence) or leave
 * The connect handshake is bo_gekko_link's (bo_gekko.h); it runs from the countdown on.
 *
 * Frames are GekkoNet's: frame 0 is game frame 120. Our first input call fills frames 0..delay-1
 * with the zero input and puts that call's input at frame `delay` (GekkoLib InputBuffer::
 * AddLocalInput); after that each call puts its input at (current frame + delay) when that is the
 * next frame (a call while we wait for the remote adds nothing).
 *
 * Plain C99, no allocation, no clock of its own: times are milliseconds of any clock.
 */
#ifndef BO_LOCKSTEP_H
#define BO_LOCKSTEP_H

#include <stdint.h>
#include "bo_gekko.h"

#define BO_LS_INPUT 0x40
/* Frames kept on each side: GekkoNet keeps at most 128 unacked inputs (MAX_INPUT_QUEUE_SIZE) and
 * sends SessionHealth for frames up to 128 behind its newest input (OnSessionHealth's window). */
#define BO_LS_RING 128
#define BO_LS_MAX_DELAY 9 /* MAX_INPUT_DELAY */
#define BO_LS_OUT_MAX 9      /* messages one poll may queue */
#define BO_LS_MAX_INPUT_MSGS 4 /* Inputs messages a poll sends (64 frames; more unacked means the remote is gone) */

enum {
	BO_LS_OK = 0,
	BO_LS_DESYNC,       /* a frame's checksums differ: ls->desync_frame, desync_ours, desync_theirs */
	BO_LS_DISCONNECTED  /* the remote sent Disconnect, or was silent too long (ls->drop_reason) */
};

typedef struct {
	BoGekkoLink link;
	int32_t delay;
	int32_t adv_bias;        /* added to the frame advantage we report (0: GekkoNet's own) */
	uint32_t silence_ms;     /* GekkoNet's disconnect timeout for this session */
	/* local inputs: frames local_first..local_last are in the ring */
	int32_t local_last, acked; /* newest local input frame, newest the remote acked */
	uint8_t local[BO_LS_RING][BO_LS_INPUT];
	/* remote inputs: every frame up to remote_have has come */
	int32_t remote_have;
	uint8_t remote[BO_LS_RING][BO_LS_INPUT];
	int32_t frame;           /* the next frame to run */
	uint8_t guesses;         /* 1: the caller runs frames on guessed inputs, and keeps `sure` itself */
	int32_t head;            /* the newest frame run, + 1: `frame`, but while frames are run again */
	int32_t sure;            /* every frame before it ran with the remote's real input (without
	                            guesses: `frame`) */
	/* checksums: ours by frame, and the remote's we could not compare yet */
	int32_t crc_frame[BO_LS_RING];
	uint32_t crc[BO_LS_RING];
	int32_t peer_crc_frame[BO_LS_RING];
	uint32_t peer_crc[BO_LS_RING];
	int32_t health_sent;     /* newest frame whose checksum went out */
	/* timers (ms) */
	uint32_t last_heard, last_input_send, last_net_health, last_poll;
	uint32_t last_disconnect; /* when the last of our Disconnects went */
	uint8_t disconnects_left; /* Disconnects still to send (bo_ls_disconnect) */
	int32_t last_input_sent; /* local_last at the last Inputs send (-2: none yet) */
	uint8_t started;         /* bo_ls_start ran: the running match is on */
	uint8_t heard, ack_due, net_health_sent;
	int state;               /* BO_LS_* (sticky once not OK) */
	int32_t desync_frame;
	uint32_t desync_ours, desync_theirs;
	char drop_reason[48];
	/* outgoing messages of this poll (the caller sends them, bundled) */
	BoGekkoMsg out[BO_LS_OUT_MAX];
	uint32_t out_n;
	uint8_t out_buf[BO_LS_MAX_INPUT_MSGS][BO_GEKKO_MAX_RAW_INPUTS]; /* packed inputs the Inputs messages point to */
	/* counters for the log */
	uint32_t inputs_in, inputs_sent, inputs_resent, acks_sent, acks_in, health_in, health_compared;
	uint32_t pings_echoed, echoes_in, decode_errors, foreign, late_dropped;
	int32_t adv_min, adv_max;   /* the remote's reported frame advantage (a signed byte) */
	int32_t adv_sum;            /* its sum over adv_n acks, for the mean */
	uint32_t adv_n;
	int32_t adv_last;           /* the last one */
	int32_t rtt_ms;             /* last NetworkHealth round trip (-1 unknown) */
} BoLockstep;

/* `own_magic` (not 0) is our GekkoNet session magic; `delay` 0..9 our input delay; `silence_ms`
 * GekkoNet's disconnect timeout (0: GekkoNet's 5000). The handshake starts at once. */
void bo_ls_init(BoLockstep *ls, uint16_t own_magic, int delay, uint32_t silence_ms);
/* The match starts at frame 0 (the start barrier passed). Before this only the handshake runs. */
void bo_ls_start(BoLockstep *ls, uint32_t now_ms);

/* A decoded message from the remote's address (its replies go to ls->out). */
void bo_ls_on_msg(BoLockstep *ls, const BoGekkoMsg *m, uint32_t now_ms);
/* The network duties: the handshake, acks, inputs to send, our ping, the silence check, into
 * ls->out. The caller sends ls->out[0 .. out_n) (bundled, in order) and sets out_n to 0; the
 * Inputs messages point into ls->out_buf until the next poll. Returns ls->state. */
int bo_ls_poll(BoLockstep *ls, uint32_t now_ms);

/* Our input sampled now: for frame (ls->frame + delay) if that is the next one (see above). */
void bo_ls_add_local(BoLockstep *ls, const uint8_t input[BO_LS_INPUT]);
/* 1 when the remote's input for ls->frame has come (and our own is in). */
int bo_ls_ready(const BoLockstep *ls);
/* The inputs of ls->frame (bo_ls_ready first): ours and the remote's. */
void bo_ls_inputs(const BoLockstep *ls, uint8_t local[BO_LS_INPUT], uint8_t remote[BO_LS_INPUT]);
/* ls->frame ran: the next one. */
void bo_ls_advance(BoLockstep *ls);
/* With guesses: back to frame `frame`, at most BO_LS_REWIND before the newest one. */
#define BO_LS_REWIND 16
void bo_ls_rewind(BoLockstep *ls, int32_t frame);
/* The remote's input for `frame`, which has come (frame <= remote_have). */
const uint8_t *bo_ls_remote(const BoLockstep *ls, int32_t frame);
/* The remote's newest input (zero before any): a frame past the game set's needs none. */
void bo_ls_last_remote(const BoLockstep *ls, uint8_t remote[BO_LS_INPUT]);
/* Frame `frame` ended with checksum `crc` (FrameChecksum): sent at the next poll, and compared
 * with the remote's. Returns ls->state. */
int bo_ls_checksum(BoLockstep *ls, int32_t frame, uint32_t crc);
/* We leave (or drop the remote): a Disconnect in ls->out now, and four more from bo_ls_poll, 200 ms
 * apart, as GekkoNet sends them. */
void bo_ls_disconnect(BoLockstep *ls);

#endif
