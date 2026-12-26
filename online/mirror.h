/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * mirror.h: the live mirror. Each online match is sent as it is played to a PC on the same network
 * ("mirror": "ip" or "ip:port" in ppw_net.json; tools/peakplus_mirror.py listens on 51450), which
 * writes it as a Brawl Online replay that Brawl Online's replay player follows a few seconds behind:
 * the game on a stream, with no capture hardware.
 *
 * One TCP connection, made and kept by the worker thread (ppw_worker_start), which also does all the
 * sending, so a frame never waits on the network. The session's hooks (BoMirrorFn) put each record
 * into a buffer on the game's thread. A match is sent only when the connection was up at its start,
 * and whole: one that does not fit the buffer (the PC stopped reading) ends the connection, and the
 * next match goes over a new one.
 *
 * The stream: "PPM1", then records of a type byte and a 24-bit big-endian length:
 *   'S' the match's SETP, as Brawl Online's replay recorder writes it (bo_write_setp)
 *   'I' what the PC needs for the replay's INFO: {"mode","matchId","sessionGame","delay","recorder"
 *       {"port","role"},"players"[{"port","uid","displayName","connectCode"}],"rules"}
 *   'P' a frame's pads: u32 frame, then BO_PAD_SIZE bytes for each port of the match, lowest first
 *   'C' a frame's checksum: u32 frame, u32 checksum; every 60th frame also its parts (rng 0-2 and
 *       the fighters' checksum, u32 each)
 *   'E' the end: {"reason","gameSetFrame","winner","quitter","stocks"[4],"damage"[4]} (winner and
 *       quitter: port, 254 a draw, 255 none; damage: the float's bits)
 * Every number is big-endian.
 */
#ifndef PPW_MIRROR_H
#define PPW_MIRROR_H

#include <stdint.h>
#include "match/bo_session.h"

#define MIRROR_PORT 51450

#ifdef __cplusplus
extern "C" {
#endif

/* The PC to send to: "a.b.c.d" or "a.b.c.d:port". 0 when it is one, -1 otherwise (the mirror off). */
int mirror_config(const char *text);
int mirror_on(void);
/* PPOnline's SESSION block in this process (ppo_serve_init), for the start's record. */
void mirror_session_block(const uint8_t *session, uint32_t len);
/* The session's hook (BoSessionEnv.mirror), with the session it is for. */
void mirror_event(const BoSession *s, int event, int32_t frame, const void *data);
/* Every frame on the game's thread: starts the worker, and logs what changed. */
void mirror_frame(void (*log)(void *ctx, const char *line), void *ctx);

#ifdef __cplusplus
}
#endif

#endif
