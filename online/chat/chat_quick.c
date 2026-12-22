/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * Upstream: core/src/Online/QuickChat.cpp (Parse, FilterPad, Tick); core/ui/src/OnlineChatUI.cpp
 * (DrawQuickChat's notices); launcher quick_chat.rs DEFAULT_QUICK_CHAT.
 */
#include "chat_quick.h"
#include "chat.h"
#include "../json.h"

const char *const chat_qc_defaults[CHAT_QC_MESSAGES] = {
	"ggs", "brb", "good luck", "one more",                              /* Up */
	"sorry", "lol", "nerf jigglypuff", "my b",                          /* Right */
	"gotta go", "let's play again later", "bad connection", "one sec",  /* Down */
	"well played", "thanks", "too good", "that was fun",                /* Left */
};

void chat_qc_set_defaults(ChatQcMessages *m)
{
	int i;
	for (i = 0; i < CHAT_QC_MESSAGES; ++i) {
		const char *s = chat_qc_defaults[i];
		int n = 0;
		while (s[n]) {
			m->text[i][n] = s[n];
			++n;
		}
		m->text[i][n] = '\0';
	}
}

/* One pass: check (out 0) or fill. A string longer than the decode buffer (1 KiB, where the launcher
 * writes at most 300 bytes) is refused. */
static int qc_pass(const char *json, uint32_t len, ChatQcMessages *out)
{
	char raw[1024];
	JsonSpan root, v, list, item;
	uint32_t version, i;

	root.p = json;
	root.n = len;
	if (len > 64 * 1024 || json_get(root, "version", &v) ||
	    !(json_u32(v, &version) == 0 ? version == 1 : (v.n == 3 && v.p[0] == '1' && v.p[1] == '.' && v.p[2] == '0')) ||
	    json_get(root, "messages", &list) || list.n == 0 || list.p[0] != '[')
		return -1;
	for (i = 0; i < CHAT_QC_MESSAGES; ++i) {
		int n;
		if (json_item(list, i, &item))
			return -1;
		n = chat_json_string(item.p, item.n, raw, sizeof raw - 1);
		if (n < 0)
			return -1;
		if (out && chat_clean(raw, (uint32_t)n, CHAT_MAX_MESSAGE_CODE_POINTS, CHAT_MAX_MESSAGE_BYTES,
				      out->text[i], sizeof out->text[i]) < 0)
			out->text[i][0] = '\0';
	}
	return json_item(list, CHAT_QC_MESSAGES, &item) == 0 ? -1 : 0;
}

int chat_qc_parse(const char *json, uint32_t len, ChatQcMessages *out)
{
	if (qc_pass(json, len, 0))
		return -1;
	return qc_pass(json, len, out);
}

int chat_qc_any(const ChatQcMessages *m)
{
	int i;
	for (i = 0; i < CHAT_QC_MESSAGES; ++i)
		if (m->text[i][0])
			return 1;
	return 0;
}

int chat_qc_tick(ChatQuick *q, uint32_t now_ms, int usable)
{
	if (q->open && now_ms - q->last_press_ms >= CHAT_QC_OPEN_MS)
		q->open = 0;
	if (!usable)
		q->open = 0;
	return q->open;
}

int chat_qc_press(ChatQuick *q, const ChatQcMessages *m, int press, uint32_t now_ms)
{
	int i;
	if (press == CHAT_QC_CANCEL) {
		q->open = 0;
		return -1;
	}
	if (press < CHAT_QC_UP || press > CHAT_QC_LEFT)
		return -1;
	if (!q->open) {
		/* A group with nothing in it doesn't open. */
		for (i = 0; i < 4; ++i)
			if (m->text[chat_qc_index(press, i)][0])
				break;
		if (i == 4)
			return -1;
		q->open = 1;
		q->group = (uint8_t)press;
		q->since_ms = now_ms;
		q->last_press_ms = now_ms;
		return -1;
	}
	q->last_press_ms = now_ms;
	i = chat_qc_index(q->group, press);
	/* An unset slot (the menu's dash) closes the menu, as B does. */
	if (!m->text[i][0]) {
		q->open = 0;
		return -1;
	}
	return i;
}

void chat_qc_result(ChatQuick *q, int sent)
{
	if (sent)
		q->open = 0;
}

void chat_qc_pads_init(ChatQcPads *p)
{
	uint32_t i;
	for (i = 0; i < sizeof *p; ++i)
		((uint8_t *)p)[i] = 0;
	p->last_index = -1;
}

void chat_qc_pads(ChatQcPads *p, ChatState *st, const ChatQcMessages *m, const uint32_t buttons[4], int usable,
		  uint32_t now_ms, uint32_t mask[4])
{
	static const uint32_t dirs[4] = {CHAT_PAD_UP, CHAT_PAD_RIGHT, CHAT_PAD_DOWN, CHAT_PAD_LEFT};
	int presses[4 * 5], n = 0, i, k;
	const int open = p->menu.open;

	/* FilterPad, port by port, with the menu as it was before this frame's presses. */
	for (i = 0; i < 4; ++i) {
		const uint32_t now_bits = buttons[i] & (CHAT_PAD_DPAD | CHAT_PAD_B);
		const uint32_t pressed = now_bits & ~p->prev[i];
		p->prev[i] = now_bits;
		mask[i] = 0;
		if (open && (buttons[i] & CHAT_PAD_B))
			p->hold_b[i] = 1;
		else if (!(buttons[i] & CHAT_PAD_B))
			p->hold_b[i] = 0;
		if (p->hold_b[i])
			mask[i] |= CHAT_PAD_B;
		if (!usable)
			continue;
		mask[i] |= CHAT_PAD_DPAD;
		for (k = 0; k < 4; ++k)
			if (pressed & dirs[k])
				presses[n++] = k;
		if (open && (pressed & CHAT_PAD_B))
			presses[n++] = CHAT_QC_CANCEL;
	}

	/* Tick. */
	chat_qc_tick(&p->menu, now_ms, usable);
	for (k = 0; k < n; ++k) {
		const int index = chat_qc_press(&p->menu, m, presses[k], now_ms);
		ChatSendResult r;
		uint32_t len = 0;
		if (index < 0)
			continue;
		while (m->text[index][len])
			++len;
		r = chat_send(st, m->text[index], len, now_ms);
		++p->chosen;
		p->last_index = (int8_t)index;
		p->last_result = (uint8_t)r;
		if (r == CHAT_SENT)
			p->notice = 0;
		else if (r != CHAT_EMPTY)
			p->notice = (uint8_t)r;
		chat_qc_result(&p->menu, r == CHAT_SENT);
	}
	if (!p->menu.open)
		p->notice = 0;
}

const char *chat_qc_notice_text(int notice)
{
	switch (notice) {
	case CHAT_NO_GROUP:
		return "Not in a room or match.";
	case CHAT_NO_READERS:
		return "Nobody can read chat yet.";
	case CHAT_TOO_FAST:
		return "You're sending messages too fast.";
	}
	return "";
}
