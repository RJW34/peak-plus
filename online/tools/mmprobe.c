/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * mmprobe: runs the Wii's matchmaking client (mm.c, enet/ppw.c) on a PC through ppw_net_pc.c,
 * polled once a frame (16 ms) as the game will. For testing against a local mm and, with the
 * owners' agreement, Brawl Online's.
 *
 *   mmprobe <user.json> <server[:port]> <mode: direct|unranked> [targetCode] [timeoutSeconds] [punch]
 *
 * With "punch", it then connects to the other players as Brawl Online's core does (p2p.c).
 *
 * Prints each state change and the match. Exit code 0 on a match, 1 otherwise.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "../json.h"
#include "../mm.h"
#include "../p2p.h"
#include "../ppw_net.h"

static const char *state_name(MmState s)
{
	static const char *n[] = {"idle", "connecting", "joining", "waiting", "leaving", "matched", "error"};
	return (unsigned)s < 7 ? n[s] : "?";
}

int main(int argc, char **argv)
{
	static char text[4096];
	char uid[64], key[128], code[32], name[64], host[128];
	JsonSpan uj, v;
	MmConfig cfg = {0};
	MmUser user;
	MmState last = MM_IDLE, s;
	FILE *f;
	size_t n;
	char *colon;
	uint32_t start, timeout_s;
	uint8_t mode;
	int i;

	if (argc < 4) {
		fprintf(stderr, "usage: %s user.json server[:port] direct|unranked [targetCode] [timeoutSeconds]\n", argv[0]);
		return 2;
	}
	f = fopen(argv[1], "rb");
	if (!f)
		return 2;
	n = fread(text, 1, sizeof(text) - 1, f);
	fclose(f);
	text[n] = '\0';
	uj.p = text;
	uj.n = (uint32_t)n;
	uid[0] = key[0] = code[0] = name[0] = '\0';
	if (json_get(uj, "uid", &v) == 0) json_string(v, uid, sizeof(uid));
	if (json_get(uj, "playKey", &v) == 0) json_string(v, key, sizeof(key));
	if (json_get(uj, "connectCode", &v) == 0) json_string(v, code, sizeof(code));
	if (json_get(uj, "displayName", &v) == 0) json_string(v, name, sizeof(name));
	if (!uid[0] || !key[0]) {
		fprintf(stderr, "user.json has no uid/playKey\n");
		return 2;
	}

	if (ppw_net_init() != 0)
		return 2;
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
	cfg.app_version = getenv("PPW_APP_VERSION") ? getenv("PPW_APP_VERSION") : "0.1.0";
	cfg.engine_version = "0.1.0";
	cfg.netcode = 2;
	mode = strcmp(argv[3], "unranked") == 0 ? MM_MODE_UNRANKED : MM_MODE_DIRECT;
	timeout_s = argc > 5 ? (uint32_t)atoi(argv[5]) : 30;

	user.uid = uid;
	user.play_key = key;
	user.connect_code = code;
	user.display_name = name;
	if (mm_start(&cfg, &user, mode, argc > 4 ? argv[4] : "") != 0) {
		printf("ERROR start: %s\n", mm_error());
		return 1;
	}
	printf("local port %u\n", mm_result()->local_port);
	start = ppw_time_ms();
	for (;;) {
		s = mm_poll();
		if (s != last) {
			printf("%6u ms  %s\n", ppw_time_ms() - start, state_name(s));
			fflush(stdout);
			last = s;
		}
		if (s == MM_MATCHED || s == MM_ERROR)
			break;
		if (ppw_time_ms() - start > timeout_s * 1000) {
			printf("TIMEOUT\n");
			mm_stop();
			return 1;
		}
		Sleep(16);
	}
	if (s == MM_ERROR) {
		printf("ERROR %s\n", mm_error());
		return 1;
	}
	{
		const MmResult *r = mm_result();
		printf("MATCH %s host=%d local_port=%u\n", r->match_id, r->is_host, r->local_port);
		for (i = 0; i < r->player_count; ++i)
			printf("  P%u %-10s %-9s ip=%s lan=%s%s\n", r->players[i].port, r->players[i].display_name,
			       r->players[i].connect_code, r->players[i].ip, r->players[i].ip_lan,
			       r->players[i].is_local ? "  (us)" : "");
		printf("  response %u bytes\n", r->response_len);
		if (argc > 6 && strcmp(argv[6], "punch") == 0) {
			P2pState ps;
			uint32_t t0 = ppw_time_ms();
			for (i = 0; i < r->player_count; ++i)
				if (r->players[i].is_local)
					printf("  our connect token %08x\n", p2p_connect_token(r->match_id, r->players[i].port, r->players[i].ip));
			if (p2p_start(r) != 0) {
				printf("P2P ERROR %s\n", p2p_error());
				return 1;
			}
			while ((ps = p2p_poll()) == P2P_CONNECTING)
				Sleep(16);
			if (ps != P2P_CONNECTED) {
				printf("P2P ERROR %s\n", p2p_error());
				return 1;
			}
			for (i = 0; i < p2p_remote_count(); ++i)
				printf("P2P connected to %s after %u ms\n", p2p_remote_address(i), ppw_time_ms() - t0);
			/* The reference client (Brawl Online's mmclient --punch) counts a connect only after
			 * a "pp-hello" each way: a check of that test tool, not of the game. */
			for (i = 0; i < p2p_remote_count(); ++i)
				p2p_send(i, "pp-hello", 8);
			/* Hold the link (argv[7] seconds, default 2), sending a 4-byte tick each second. */
			{
				uint32_t hold_ms = (argc > 7 ? (uint32_t)atoi(argv[7]) : 2) * 1000, sent = 0, next = 0, held;
				while ((held = ppw_time_ms() - t0) < hold_ms && p2p_poll() == P2P_CONNECTED) {
					if (held >= next) {
						p2p_send(0, &sent, 4);
						++sent;
						next += 1000;
						if (sent % 10 == 0)
							printf("  holding %u s: sent %u, received %u, round trip %u ms\n", held / 1000, sent,
							       p2p_received(), p2p_rtt_ms(0));
						fflush(stdout);
					}
					Sleep(16);
				}
				printf("P2P after %u s: %s (sent %u, received %u)\n", held / 1000,
				       p2p_poll() == P2P_CONNECTED ? "still connected" : p2p_error(), sent, p2p_received());
			}
			p2p_stop(0);
		}
	}
	ppw_net_shutdown();
	return 0;
}
