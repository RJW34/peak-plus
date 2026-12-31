/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ranked_report.h: Brawl Online's Ranked reporter, ported from upstream core/src/Online/Ranked.cpp (RK
 * below; upstream/brawlonline.net at 9e3d7a6) for ppo_serve.c.
 *
 * Every game of a Ranked set is reported to the accounts service as it ends (POST
 * /v1/ranked/report-game), and a set that ends early is reported once (POST /v1/ranked/report-leave):
 * "left" when this player leaves (with beforeStageSelect before the set's first character or stage
 * step was shown, also for a match found whose session never started), "opponent_left" (with early)
 * when the opponent disconnects or goes silent, "match_quality" (with early and cause) for a quality
 * abort, "ping_declined" and "desync". Then the set's result is polled (GET /v1/ranked/result) for
 * the rating, which GET_RANK shows. The accounts server decides the set from both players' reports
 * (server/crates/common/src/ranked.rs). Each body carries this player's uid and playKey, as RK's.
 *
 * The requests run strictly in order on a worker thread (ppw_worker_start: a low-priority thread on
 * the Wii, so a TLS handshake never holds a frame), 5 tries with 1-16 s backoff for a report, every
 * 2 s up to 150 times for the result, as RK. Plain HTTP for an http:// URL (a local accounts server),
 * TLS 1.2 for https:// (https.c).
 *
 * Only Ranked sets are reported (RK also reports Unranked and Direct games, for match history). The
 * caller turns it on only where Ranked itself is allowed (ppo_serve.c ranked_allowed: not on Brawl
 * Online's servers).
 *
 * Every function but rr_work runs on the game thread.
 */
#ifndef PPW_RANKED_REPORT_H
#define PPW_RANKED_REPORT_H

#include <stdint.h>
#include "match/bo_session.h"

typedef struct {
	char host[64];
	uint16_t port;
	uint8_t tls;
} RrUrl;

/* The accounts URL: "http://host[:port]" or "https://host[:port]", an optional "/" after. 0 when it
 * is one. */
int rr_url(const char *text, RrUrl *out);
/* Turns the reporter on (once): the accounts server, this player's uid and playKey (copied). */
void rr_start(const RrUrl *url, const char *uid, const char *play_key);

/* Each frame: starts the worker, resolves the server's name when a request waits (never while a
 * match runs: resolving blocks the game thread), and passes the worker's log lines on (`log`, on
 * this thread). */
void rr_frame(int in_match, void (*log)(void *ctx, const char *line), void *ctx);
/* The worker's step (ppw_worker_start). Also called from rr_frame if the thread could not start. */
void rr_work(uint32_t now_ms);
/* Nothing queued or being sent (the PC probe waits for it before it exits). */
int rr_idle(void);

/* RK's entry points */
/* OnSessionStart of a Ranked match: its id, the players' uids by in-game port (host 0), ours. */
void rr_set_start(const char *match_id, const char *uid0, const char *uid1, int local_port);
void rr_set_start_failed(void);
/* OnGameResult for a game that counts (GAME SET, or a quit, which loses in Ranked): report-game with
 * the set's game number; `set_over`: it decided the set (the result is polled next). */
void rr_game(const BoGameResult *r, uint32_t set_game, int set_over);
/* The set cancelled at its last desync: leave "desync", then the result. */
void rr_desync_cancelled(void);
void rr_peer_gone(int early);
void rr_quality_abort(int cause, int early); /* cause: BO_CAUSE_* */
void rr_ping_declined(void);
/* GP_FETCH_STEP answered with a character step or a stage step: from here leaving is rated. */
void rr_stage_select(void);
/* Client::Cleanup: a set not over is left; `found`: the id of a Ranked match the search had found
 * whose session never started here (0 or "" none), left before the stage select. `leave_free`:
 * rs_leave_is_free as it left (1 outside Ranked). */
void rr_cleanup(const char *found, int leave_free);
/* A search starts: the last set's change is no longer shown, also one still on its way. */
void rr_search(void);
/* GET_RANK's RankInfo (ppom.h, 0x10 bytes, big-endian): state 0 until a set's result gave a rating,
 * then 2 (1 while the next result is on its way), the rating, sets played and the last set's change. */
void rr_rank(uint8_t out[16]);

#ifdef RR_TEST_ANCHORS
/* The PC tests' trust anchors for a local TLS endpoint (instead of https_anchors.h). */
#include "third_party/bearssl/inc/bearssl.h"
extern const br_x509_trust_anchor *rr_test_ta;
extern size_t rr_test_ta_n;
#endif

#endif
