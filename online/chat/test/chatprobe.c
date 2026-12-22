/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chatprobe: the Wii's chat member (online/chat) on the Wii's online connection (online.c), on a PC,
 * against a local mm (CHAT_PLAN phase C1's open gate, and C2's match group). It prints every chat line
 * it shows and sends its own lines, one every 1.2 s, once another member's key is known.
 *
 * Room (C1): it creates a room and prints its code; the other member is BO's own mmclient:
 *   chatprobe <user.json> <server[:port]> <seconds> [line ...]
 *   mmclient room --user-json other.json --server ... --join CODE --chat --say "..." --stdin
 *
 * Direct match (C2): --direct=CODE searches Direct for CODE through mm.c (the ticket, on the first
 * socket) once the online connection is up, and leaves mm once matched; mm puts both players' online
 * connections into the match's chat group. The other side is mmclient twice, on one account: `online
 * --chat --say ...` (its online connection, the chat member) and `search --code <ours>` (its ticket).
 * --match=MS: once our key is out and theirs is known, a pretend match of MS milliseconds (chat_step
 * with max_pk 0, as ppo_serve.c in a match): the other side's lines must wait in the queue, then come
 * out after it, in order. Our lines are sent after the pretend match.
 *
 * --quick: instead of the lines given, the 16 default quick chat messages, each chosen with two D-pad
 * presses through chat_qc_pads (the pad filter the Wii's pads hook runs), 2.1 s apart.
 *
 * Exit code 0 when at least one line from someone else arrived and every line of ours was sent (and,
 * with --match, at least one line waited through the match and none was lost from the queue).
 * For the local mm (.build/run) only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <shellapi.h>
#include "../../json.h"
#include "../../mm.h"
#include "../../online.h"
#include "../../ppw_net.h"
#include "../chat.h"
#include "../chat_quick.h"

static ChatState st;
static int printed_code;

static void send_fn(void *ctx, const char *json, uint32_t len)
{
	(void)ctx;
	if (online_send(json, len) != 0)
		printf("chat: not sent (connection not up)\n");
}

static void log_fn(void *ctx, const char *line)
{
	(void)ctx;
	printf("chat log: %s\n", line);
}

/* Chat's messages first; the room's code from room-state. */
static int on_message(const char *text, uint32_t len)
{
	JsonSpan msg = {text, len}, v;
	char type[24] = "", code[16] = "";
	if (chat_on_server_message(&st, text, len, ppw_time_ms()))
		return 1;
	if (json_get(msg, "type", &v) == 0)
		json_string(v, type, sizeof(type));
	if (strcmp(type, "room-state") == 0 && !printed_code && json_get(msg, "code", &v) == 0 &&
	    json_string(v, code, sizeof(code)) == 0) {
		printf("ROOM %s\n", code);
		fflush(stdout);
		printed_code = 1;
	} else if (strcmp(type, "room-error") == 0) {
		printf("room-error: %.*s\n", (int)len, text);
	}
	return 0;
}

int main(int argc, char **argv)
{
	static char text[4096];
	char uid[64], key[128], host[128];
	uint8_t seed[32], rnd[32];
	JsonSpan uj, v;
	OnlineConfig cfg;
	FILE *f;
	size_t n;
	char *colon;
	uint32_t start, seconds, next_send = 0, i, match_ms = 0, match_end = 0;
	int line = 4, created = 0, others = 0, ticket = 0, in_match = 0, matched_once = 0;
	int queued_at_end = -1, others_after = 0, wrong = 0;
	const char *direct = 0;
	char code[32];
	int quick = 0, q_step = 0, q_next = 0;
	uint32_t q_chosen = 0;
	static ChatQcMessages qm;
	static ChatQcPads qp;
	MmState mm_last = MM_IDLE;

	/* The lines as UTF-8 (argv is in the ANSI code page, which loses kana and accents). */
	{
		int wn, k;
		LPWSTR *w = CommandLineToArgvW(GetCommandLineW(), &wn);
		for (k = 0; w && k < wn && k < argc; ++k) {
			static char utf8[16][400];
			if (k < 16 && WideCharToMultiByte(CP_UTF8, 0, w[k], -1, utf8[k], sizeof(utf8[k]), 0, 0) > 0)
				argv[k] = utf8[k];
		}
	}
	if (argc < 4) {
		fprintf(stderr, "usage: %s user.json server[:port] seconds [--direct=CODE] [--match=MS] [--quick] [line ...]\n", argv[0]);
		return 2;
	}
	for (; line < argc && strncmp(argv[line], "--", 2) == 0; ++line) {
		if (strncmp(argv[line], "--direct=", 9) == 0)
			direct = argv[line] + 9;
		else if (strncmp(argv[line], "--match=", 8) == 0)
			match_ms = (uint32_t)atoi(argv[line] + 8);
		else if (strcmp(argv[line], "--quick") == 0)
			quick = 1;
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
	if (!uid[0] || !key[0])
		return 2;
	if (ppw_net_init() != 0)
		return 2;
	for (i = 0; i < 32; ++i) {
		seed[i] = (uint8_t)ppw_random();
		rnd[i] = (uint8_t)ppw_random();
	}
	chat_init(&st, seed, rnd, uid, send_fn, log_fn, 0);
	chat_qc_set_defaults(&qm);
	chat_qc_pads_init(&qp);
	{
		LARGE_INTEGER t;
		QueryPerformanceCounter(&t);
		chat_mix_entropy(&st, &t, sizeof(t));
	}
	memset(&cfg, 0, sizeof(cfg));
	strncpy(host, argv[2], sizeof(host) - 1);
	host[sizeof(host) - 1] = '\0';
	cfg.server_port = 43113;
	colon = strrchr(host, ':');
	if (colon) {
		*colon = '\0';
		cfg.server_port = (uint16_t)atoi(colon + 1);
	}
	if (ppw_resolve(host, &cfg.server_host) != 0)
		return 2;
	cfg.uid = uid;
	cfg.play_key = key;
	cfg.app_version = getenv("PPW_APP_VERSION") ? getenv("PPW_APP_VERSION") : "0.1.0";
	cfg.engine_version = "0.1.0";
	cfg.netcode = 2;
	cfg.chat_key = chat_key_hex(&st);
	online_set_handler(on_message);
	online_start(&cfg);
	seconds = (uint32_t)atoi(argv[3]);

	start = ppw_time_ms();
	while (ppw_time_ms() - start < seconds * 1000) {
		uint32_t now = ppw_time_ms();
		online_beat();
		if (online_poll(0) == ONLINE_UP && !created && !direct) {
			static const char create[] = "{\"type\":\"room-create\",\"public\":false}";
			online_send(create, sizeof(create) - 1);
			created = 1;
		}
		if (direct && !ticket && online_state() == ONLINE_UP) {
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
			printf("%6u ms  Direct search for %s (we are %s): %d\n", now - start, direct, code,
			       mm_start(&mc, &mu, MM_MODE_DIRECT, direct));
			ticket = 1;
		}
		if (ticket == 1) {
			MmState m = mm_poll();
			if (m != mm_last) {
				printf("%6u ms  ticket: %d %s\n", now - start, (int)m, m == MM_ERROR ? mm_error() : "");
				mm_last = m;
			}
			if (m == MM_MATCHED || m == MM_ERROR) {
				printf("%6u ms  %s; leaving mm (the chat group stays)\n", now - start,
				       m == MM_MATCHED ? "MATCHED" : "ticket failed");
				mm_stop();
				ticket = 2;
			}
		}
		/* The pretend match: once our key is out and someone can read us. */
		if (match_ms && !matched_once && st.key_sent && chat_any_reader(&st)) {
			matched_once = in_match = 1;
			match_end = now + match_ms;
			printf("%6u ms  MATCH starts (%u ms): no public-key work, lines wait\n", now - start, match_ms);
		}
		if (in_match && (int32_t)(now - match_end) >= 0) {
			in_match = 0;
			queued_at_end = st.queue_count;
			printf("%6u ms  MATCH ends: %u line(s) waiting, %u dropped from a full queue\n", now - start,
			       st.queue_count, st.counters.drop_queue);
		}
		chat_step(&st, now, in_match ? 0 : 1); /* none in a match, one a frame on the menus */
		if (quick) {
			/* the GameCube controller on port 0: group, let go, message, let go */
			static const uint32_t dpad[4] = {CHAT_PAD_UP, CHAT_PAD_RIGHT, CHAT_PAD_DOWN, CHAT_PAD_LEFT};
			uint32_t buttons[4] = {0, 0, 0, 0}, mask[4];
			const int usable = !in_match && (!match_ms || matched_once) && st.kind != CHAT_NONE;
			if (q_next < 16 && q_step == 0 && usable && chat_any_reader(&st) && (int32_t)(now - next_send) >= 0)
				buttons[0] = dpad[q_next / 4], q_step = 1;
			else if (q_step == 2)
				buttons[0] = dpad[q_next % 4], q_step = 3;
			else if (q_step)
				q_step = (q_step + 1) % 4;
			chat_qc_pads(&qp, &st, &qm, buttons, usable, now, mask);
			if (buttons[0] && (mask[0] & buttons[0]) != buttons[0])
				printf("%6u ms  the D-pad press reached the game: wrong\n", now - start), ++wrong;
			if (qp.chosen != q_chosen) {
				q_chosen = qp.chosen;
				printf("%6u ms  quick message %d \"%s\": %s\n", now - start, qp.last_index, qm.text[qp.last_index],
				       qp.last_result == CHAT_SENT ? "sent" : chat_qc_notice_text(qp.last_result));
				q_next += qp.last_result == CHAT_SENT;
				next_send = now + (qp.last_result == CHAT_SENT ? 2100 : CHAT_QC_OPEN_MS + 200);
			}
		}
		if (!quick && line < argc && !in_match && (!match_ms || matched_once) && chat_any_reader(&st) &&
		    (int32_t)(now - next_send) >= 0) {
			ChatSendResult r = chat_send(&st, argv[line], (uint32_t)strlen(argv[line]), now);
			printf("%6u ms  send \"%s\": %d\n", now - start, argv[line], (int)r);
			if (r == CHAT_SENT)
				++line;
			next_send = now + 1200;
		}
		{
			static uint32_t serial;
			if (st.lines_serial != serial) {
				uint32_t k = chat_line_count(&st), fresh = st.lines_serial - serial;
				serial = st.lines_serial;
				for (i = fresh < k ? k - fresh : 0; i < k; ++i) {
					const ChatLine *l = chat_line(&st, i);
					printf("%6u ms  LINE kind %u from %s: %s\n", now - start, l->kind,
					       l->kind == CHAT_LINE_SYSTEM ? "-" : l->name, l->text);
					if (l->kind == CHAT_LINE_MESSAGE && in_match) {
						printf("           ^ a line shown during the match: wrong\n");
						++wrong;
					}
					if (l->kind == CHAT_LINE_MESSAGE) {
						++others;
						if (queued_at_end >= 0)
							++others_after;
					}
				}
			}
		}
		Sleep(16);
	}
	printf("END online=%d group=%s accepted=%u sent=%u pk_ops=%u drops(sig %u, box %u, replay %u, rate %u, queue %u, stale %u) "
	       "others=%d ours_left=%d queued_at_match_end=%d others_after_match=%d\n",
	       (int)online_state(), st.kind == CHAT_MATCH ? "match" : st.kind == CHAT_ROOM ? "room" : "none",
	       st.counters.accepted, st.counters.sent, st.counters.pk_ops, st.counters.drop_signature, st.counters.drop_box,
	       st.counters.drop_replay, st.counters.drop_rate, st.counters.drop_queue, st.counters.drop_stale, others,
	       argc - line, queued_at_end, others_after);
	online_stop();
	if (ticket == 1)
		mm_stop();
	if (quick)
		printf("END quick: %d of 16 sent\n", q_next);
	if (match_ms && (queued_at_end < 1 || others_after < queued_at_end || st.counters.drop_queue))
		return 1;
	if (wrong || (quick && q_next < 16))
		return 1;
	return others > 0 && (quick || line == argc) ? 0 : 1;
}
