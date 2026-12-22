/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 */
#include "bo_gekko.h"

static void put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static uint32_t get16(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static const uint8_t BODY_OF_TYPE[10] = {
	0xFF, BO_GB_INPUT, BO_GB_INPUT, BO_GB_INPUT_ACK, BO_GB_SYNC, BO_GB_SYNC, BO_GB_SESSION_HEALTH,
	BO_GB_NETWORK_HEALTH, BO_GB_DISCONNECT, BO_GB_DISCONNECT_CLAIM,
};

uint32_t bo_gekko_encode(const BoGekkoMsg *m, uint8_t *out, uint32_t cap)
{
	uint32_t n = BO_GEKKO_HEADER, i;
	uint8_t body = m->type < 10 ? BODY_OF_TYPE[m->type] : 0xFF;

	switch (body) {
	case BO_GB_INPUT: n += 4 + 2 + 2 + 1 + 4 + m->u.input.inputs_len; break;
	case BO_GB_INPUT_ACK: n += 5; break;
	case BO_GB_SYNC: n += 2; break;
	case BO_GB_SESSION_HEALTH: n += 8; break;
	case BO_GB_NETWORK_HEALTH: n += 9; break;
	case BO_GB_DISCONNECT: break;
	case BO_GB_DISCONNECT_CLAIM: n += 12 + 4 + m->u.claim.inputs_len; break;
	default: return 0;
	}
	if (n > cap)
		return 0;
	out[0] = m->type;
	put16(out + 1, m->magic);
	out[3] = body;
	out += BO_GEKKO_HEADER;
	switch (body) {
	case BO_GB_INPUT:
		put32(out, (uint32_t)m->u.input.start_frame);
		put16(out + 4, m->u.input.input_count);
		put16(out + 6, m->u.input.total_size);
		out[8] = m->u.input.compressed ? 1 : 0;
		put32(out + 9, m->u.input.inputs_len);
		for (i = 0; i < m->u.input.inputs_len; ++i)
			out[13 + i] = m->u.input.inputs[i];
		break;
	case BO_GB_INPUT_ACK:
		put32(out, (uint32_t)m->u.ack.ack_frame);
		out[4] = (uint8_t)m->u.ack.frame_advantage;
		break;
	case BO_GB_SYNC:
		put16(out, m->u.sync.rng_data);
		break;
	case BO_GB_SESSION_HEALTH:
		put32(out, (uint32_t)m->u.health.frame);
		put32(out + 4, m->u.health.checksum);
		break;
	case BO_GB_NETWORK_HEALTH:
		put32(out, (uint32_t)m->u.net.send_time);
		put32(out + 4, (uint32_t)(m->u.net.send_time >> 32));
		out[8] = m->u.net.received ? 1 : 0;
		break;
	case BO_GB_DISCONNECT_CLAIM:
		put32(out, (uint32_t)m->u.claim.player);
		put32(out + 4, (uint32_t)m->u.claim.start_frame);
		put32(out + 8, (uint32_t)m->u.claim.last_frame);
		put32(out + 12, m->u.claim.inputs_len);
		for (i = 0; i < m->u.claim.inputs_len; ++i)
			out[16 + i] = m->u.claim.inputs[i];
		break;
	}
	return n;
}

int bo_gekko_decode(const uint8_t *data, uint32_t size, BoGekkoMsg *m)
{
	const uint8_t *p = data + BO_GEKKO_HEADER;
	uint32_t left, len;

	if (size < BO_GEKKO_HEADER || data[3] >= BO_GB_COUNT)
		return -1;
	left = size - BO_GEKKO_HEADER;
	m->type = data[0];
	m->magic = (uint16_t)get16(data + 1);
	m->body = data[3];
	switch (m->body) {
	case BO_GB_INPUT:
		if (left < 13)
			return -1;
		len = get32(p + 9);
		if (len > left - 13 || len > BO_GEKKO_MAX_PACKET)
			return -1;
		m->u.input.start_frame = (int32_t)get32(p);
		m->u.input.input_count = (uint16_t)get16(p + 4);
		m->u.input.total_size = (uint16_t)get16(p + 6);
		m->u.input.compressed = p[8] != 0;
		m->u.input.inputs = p + 13;
		m->u.input.inputs_len = len;
		return 0;
	case BO_GB_INPUT_ACK:
		if (left < 5)
			return -1;
		m->u.ack.ack_frame = (int32_t)get32(p);
		m->u.ack.frame_advantage = (int8_t)p[4];
		return 0;
	case BO_GB_SYNC:
		if (left < 2)
			return -1;
		m->u.sync.rng_data = (uint16_t)get16(p);
		return 0;
	case BO_GB_SESSION_HEALTH:
		if (left < 8)
			return -1;
		m->u.health.frame = (int32_t)get32(p);
		m->u.health.checksum = get32(p + 4);
		return 0;
	case BO_GB_NETWORK_HEALTH:
		if (left < 9)
			return -1;
		m->u.net.send_time = (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32;
		m->u.net.received = p[8] != 0;
		return 0;
	case BO_GB_DISCONNECT:
		return 0;
	default: /* BO_GB_DISCONNECT_CLAIM */
		if (left < 16)
			return -1;
		len = get32(p + 12);
		if (len > left - 16 || len > BO_GEKKO_MAX_PACKET)
			return -1;
		m->u.claim.player = (int32_t)get32(p);
		m->u.claim.start_frame = (int32_t)get32(p + 4);
		m->u.claim.last_frame = (int32_t)get32(p + 8);
		m->u.claim.inputs = p + 16;
		m->u.claim.inputs_len = len;
		return 0;
	}
}

uint32_t bo_gekko_pack_inputs(const uint8_t *raw, uint32_t raw_len, uint32_t stride, uint8_t *out,
			      uint8_t *compressed)
{
	/* RLE over the delta stream, computed on the fly; given up as soon as it is no shorter. */
	uint32_t idx = 0, n = 0, i;

	while (idx < raw_len) {
		uint8_t v = idx < stride ? raw[idx] : (uint8_t)(raw[idx] ^ raw[idx - stride]);
		uint8_t count = 1;
		while (count != 0xFF && idx + 1 < raw_len) {
			uint8_t next = idx + 1 < stride ? raw[idx + 1] : (uint8_t)(raw[idx + 1] ^ raw[idx + 1 - stride]);
			if (next != v)
				break;
			++idx;
			++count;
		}
		if (n + 2 >= raw_len)
			goto raw_copy;
		out[n++] = count;
		out[n++] = v;
		++idx;
	}
	if (raw_len == 0) /* nothing is not shorter than nothing */
		goto raw_copy;
	*compressed = 1;
	return n;
raw_copy:
	for (i = 0; i < raw_len; ++i)
		out[i] = raw[i];
	*compressed = 0;
	return raw_len;
}

int32_t bo_gekko_unpack_inputs(const uint8_t *in, uint32_t len, uint32_t stride, uint8_t *out,
			       uint32_t cap)
{
	uint32_t n = 0, i, k;

	if (len % 2 != 0)
		return -1;
	for (i = 0; i + 1 < len; i += 2) {
		if (n + in[i] > cap)
			return -1;
		for (k = 0; k < in[i]; ++k)
			out[n++] = in[i + 1];
	}
	if (n == 0 && len > 0)
		return -1;
	for (i = stride; i < n; ++i)
		out[i] ^= out[i - stride];
	return (int32_t)n;
}

void bo_gekko_link_init(BoGekkoLink *l, uint16_t own_magic)
{
	l->own_magic = own_magic;
	l->peer_magic = 0;
	l->sync_num = 0;
	l->connected = 0;
	l->last_sent_ms = 0;
	l->sent_once = 0;
}

static void sync_msg(BoGekkoMsg *out, uint8_t type, uint16_t magic, uint16_t own)
{
	out->type = type;
	out->magic = magic;
	out->body = BO_GB_SYNC;
	out->u.sync.rng_data = own;
}

int bo_gekko_link_poll(BoGekkoLink *l, uint32_t now_ms, BoGekkoMsg *out)
{
	if (l->connected || (l->sent_once && now_ms - l->last_sent_ms <= BO_GEKKO_SYNC_DELAY_MS))
		return 0;
	if (l->sync_num >= BO_GEKKO_NUM_TO_SYNC) {
		l->connected = 1;
		return 0;
	}
	l->sent_once = 1;
	l->last_sent_ms = now_ms;
	if (l->sync_num == 0)
		sync_msg(out, BO_G_SYNC_REQUEST, 0, l->own_magic);
	else
		sync_msg(out, BO_G_SYNC_RESPONSE, l->peer_magic, l->own_magic);
	return 1;
}

int bo_gekko_link_on_msg(BoGekkoLink *l, const BoGekkoMsg *m, uint32_t now_ms, BoGekkoMsg *reply,
			 int *accept)
{
	*accept = m->magic == l->own_magic;
	if (!*accept) {
		if (m->type != BO_G_SYNC_REQUEST || m->body != BO_GB_SYNC)
			return 0;
		*accept = 1;
		l->peer_magic = m->u.sync.rng_data;
		if (l->sync_num != 0)
			return 0;
		l->sent_once = 1;
		l->last_sent_ms = now_ms;
		sync_msg(reply, BO_G_SYNC_RESPONSE, m->u.sync.rng_data, l->own_magic);
		return 1;
	}
	if (m->type != BO_G_SYNC_RESPONSE || m->body != BO_GB_SYNC)
		return 0;
	if (!l->connected) {
		l->peer_magic = m->u.sync.rng_data;
		if (l->sync_num < BO_GEKKO_NUM_TO_SYNC) {
			++l->sync_num;
			l->sent_once = 1;
			l->last_sent_ms = now_ms;
		} else {
			l->connected = 1;
			return 0;
		}
	}
	sync_msg(reply, BO_G_SYNC_RESPONSE, m->u.sync.rng_data, l->own_magic);
	return 1;
}
