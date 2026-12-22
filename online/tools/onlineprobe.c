/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * onlineprobe: runs the Wii's online connection (online.c on ppw_net's second socket) on a PC,
 * polled once a frame (16 ms) as the game will, beating every frame as a running game does. For the
 * local mm (.build/run); not for Brawl Online's.
 *
 *   onlineprobe <user.json> <server[:port]> <seconds> [ranked] [freeze=<s>] [end] [mm]
 *
 * ranked: game-alive as in a Ranked set (every 500 ms). freeze=<s>: stop beating after s seconds
 * (a frozen game: game-alive stops, the connection stays). end: once up, queue a spectate-end for a
 * game mm does not know (mm ignores it; the connection must stay). mm: also run a ticket search
 * (mm.c, the first socket) at the same time, to show the two sockets apart.
 *
 * Prints each state change. Exit code 0 when the connection was up at the end, 3 when it was held
 * (online_error() says why), 1 otherwise.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "../json.h"
#include "../mm.h"
#include "../online.h"
#include "../ppw_net.h"

static const char *state_name(OnlineState s)
{
	static const char *n[] = {"off", "waiting", "connecting", "hello", "up", "held"};
	return (unsigned)s < 6 ? n[s] : "?";
}

int main(int argc, char **argv)
{
	static char text[4096];
	char uid[64], key[128], code[32], host[128];
	JsonSpan uj, v;
	OnlineConfig cfg;
	OnlineState last = ONLINE_OFF, s;
	FILE *f;
	size_t n;
	char *colon;
	uint32_t start, seconds, freeze_ms = 0, ups = 0;
	int ranked = 0, end = 0, with_mm = 0, ended = 0, i;
	MmState mm_last = MM_IDLE;

	if (argc < 4) {
		fprintf(stderr, "usage: %s user.json server[:port] seconds [ranked] [freeze=<s>] [end] [mm]\n", argv[0]);
		return 2;
	}
	for (i = 4; i < argc; ++i) {
		if (strcmp(argv[i], "ranked") == 0) ranked = 1;
		else if (strncmp(argv[i], "freeze=", 7) == 0) freeze_ms = (uint32_t)atoi(argv[i] + 7) * 1000;
		else if (strcmp(argv[i], "end") == 0) end = 1;
		else if (strcmp(argv[i], "mm") == 0) with_mm = 1;
	}
	f = fopen(argv[1], "rb");
	if (!f)
		return 2;
	n = fread(text, 1, sizeof(text) - 1, f);
	fclose(f);
	text[n] = '\0';
	uj.p = text;
	uj.n = (uint32_t)n;
	uid[0] = key[0] = code[0] = '\0';
	if (json_get(uj, "uid", &v) == 0) json_string(v, uid, sizeof(uid));
	if (json_get(uj, "playKey", &v) == 0) json_string(v, key, sizeof(key));
	if (json_get(uj, "connectCode", &v) == 0) json_string(v, code, sizeof(code));
	if (!uid[0] || !key[0]) {
		fprintf(stderr, "user.json has no uid/playKey\n");
		return 2;
	}
	if (ppw_net_init() != 0)
		return 2;
	memset(&cfg, 0, sizeof(cfg));
	strncpy(host, argv[2], sizeof(host) - 1);
	host[sizeof(host) - 1] = '\0';
	cfg.server_port = 43113;
	colon = strrchr(host, ':');
	if (colon) {
		*colon = '\0';
		cfg.server_port = (uint16_t)atoi(colon + 1);
	}
	if (ppw_resolve(host, &cfg.server_host) != 0) {
		fprintf(stderr, "cannot resolve %s\n", host);
		return 2;
	}
	cfg.uid = uid;
	cfg.play_key = key;
	cfg.app_version = getenv("PPW_APP_VERSION") ? getenv("PPW_APP_VERSION") : "0.1.0";
	cfg.engine_version = "0.1.0";
	cfg.netcode = 2;
	seconds = (uint32_t)atoi(argv[3]);

	if (online_start(&cfg) != 0)
		printf("start: %s\n", online_error());
	if (with_mm) {
		MmConfig mc;
		MmUser mu;
		memset(&mc, 0, sizeof(mc));
		memset(&mu, 0, sizeof(mu));
		mc.server_host = cfg.server_host;
		mc.server_port = cfg.server_port;
		mc.app_version = cfg.app_version;
		mc.engine_version = cfg.engine_version;
		mc.netcode = 2;
		mu.uid = uid;
		mu.play_key = key;
		mu.connect_code = code;
		if (mm_start(&mc, &mu, MM_MODE_DIRECT, "NOBODY#999") != 0)
			printf("mm start failed: %s\n", mm_error());
	}
	start = ppw_time_ms();
	while (ppw_time_ms() - start < seconds * 1000) {
		uint32_t t = ppw_time_ms() - start;
		if (!freeze_ms || t < freeze_ms)
			online_beat();
		s = online_poll(ranked);
		if (s != last) {
			printf("%6u ms  %s%s%s\n", t, state_name(s), online_error()[0] ? "  " : "", online_error());
			fflush(stdout);
			last = s;
			if (s == ONLINE_UP)
				++ups;
		}
		if (s == ONLINE_UP && end && !ended) {
			OnlineGameEnd e;
			memset(&e, 0, sizeof(e));
			e.match_id = "mode.ranked-onlineprobe";
			memset(e.game_uid, 0xAB, sizeof(e.game_uid));
			e.end_method = "game";
			e.winner_port = 1;
			e.set_game = 1;
			e.player_count = 1;
			e.players[0].port = 1;
			e.players[0].uid = uid;
			printf("%6u ms  spectate-end queued: %d\n", t, online_report_game_end(&e));
			ended = 1;
		}
		if (with_mm) {
			MmState m = mm_poll();
			if (m != mm_last) {
				printf("%6u ms  mm ticket: %d %s\n", t, (int)m, m == MM_ERROR ? mm_error() : "");
				mm_last = m;
			}
		}
		Sleep(16);
	}
	s = online_state();
	printf("END state=%s ups=%u error=%s\n", state_name(s), ups, online_error());
	online_stop();
	if (with_mm)
		mm_stop();
	return s == ONLINE_UP ? 0 : s == ONLINE_HELD ? 3 : 1;
}
