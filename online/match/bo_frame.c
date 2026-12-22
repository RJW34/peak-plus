/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 */
#include "bo_frame.h"

static void copy(uint8_t *dst, const uint8_t *src, uint32_t n)
{
	while (n--)
		*dst++ = *src++;
}

uint32_t bo_control_count(uint32_t len, uint32_t max_datagram)
{
	uint32_t piece;

	if (max_datagram != BO_DATAGRAM_SMALL)
		max_datagram = BO_DATAGRAM_MAX;
	if (len + 1 <= max_datagram)
		return 1;
	if (len > BO_CONTROL_MAX)
		return 0;
	piece = max_datagram - BO_PIECE_HEADER;
	return (len + piece - 1) / piece;
}

uint32_t bo_control_datagram(const char *text, uint32_t len, uint32_t id, uint32_t first, uint32_t k,
			     uint32_t max_datagram, uint8_t *out)
{
	uint32_t count = bo_control_count(len, max_datagram), piece, i, n;

	if (max_datagram != BO_DATAGRAM_SMALL)
		max_datagram = BO_DATAGRAM_MAX;
	if (count == 1) {
		out[0] = BO_DG_CONTROL;
		copy(out + 1, (const uint8_t *)text, len);
		return len + 1;
	}
	piece = max_datagram - BO_PIECE_HEADER;
	i = (first + k) % count;
	n = i * piece + piece <= len ? piece : len - i * piece;
	out[0] = BO_DG_PIECE;
	out[1] = (uint8_t)id;
	out[2] = (uint8_t)(id >> 8);
	out[3] = (uint8_t)(id >> 16);
	out[4] = (uint8_t)(id >> 24);
	out[5] = (uint8_t)i;
	out[6] = (uint8_t)count;
	copy(out + BO_PIECE_HEADER, (const uint8_t *)text + i * piece, n);
	return BO_PIECE_HEADER + n;
}

void bo_reasm_init(BoReasm *r, BoReasmSlot *slots, uint32_t nslots)
{
	uint32_t i;

	r->slots = slots;
	r->nslots = nslots;
	r->clock = 0;
	for (i = 0; i < nslots; ++i)
		slots[i].count = 0;
}

static void restart(BoReasmSlot *s, uint64_t source, uint32_t id, uint8_t count)
{
	s->source = source;
	s->id = id;
	s->count = count;
	s->have = 0;
	s->piece = 0;
	s->last_len = 0;
}

uint32_t bo_reasm_add(BoReasm *r, uint64_t source, const uint8_t *data, uint32_t size,
		      const uint8_t **text)
{
	BoReasmSlot *s = 0;
	uint32_t id, piece, i, total;
	uint8_t index, count;
	int last;

	if (size <= BO_PIECE_HEADER || size > BO_DATAGRAM_MAX || data[0] != BO_DG_PIECE)
		return 0;
	id = (uint32_t)data[1] | (uint32_t)data[2] << 8 | (uint32_t)data[3] << 16 | (uint32_t)data[4] << 24;
	index = data[5];
	count = data[6];
	if (count < 2 || count > BO_PIECES_MAX || index >= count)
		return 0;
	/* Every piece but the last is full, of either datagram size, so the pieces cannot add up to
	 * more than count pieces of that size. */
	piece = size - BO_PIECE_HEADER;
	last = index + 1 == count;
	if (last ? piece > BO_PIECE_MAX : piece != BO_PIECE_MAX && piece != BO_PIECE_SMALL)
		return 0;
	if (!last && count > (BO_CONTROL_MAX + piece - 1) / piece)
		return 0;

	for (i = 0; i < r->nslots; ++i) {
		if (r->slots[i].count && r->slots[i].source == source) {
			s = &r->slots[i];
			break;
		}
	}
	if (!s) {
		if (r->nslots == 0)
			return 0;
		/* a free slot, else the least recently heard source's */
		for (i = 0; i < r->nslots && !s; ++i) {
			if (!r->slots[i].count)
				s = &r->slots[i];
		}
		if (!s) {
			s = &r->slots[0];
			for (i = 1; i < r->nslots; ++i) {
				if (r->slots[i].touched < s->touched)
					s = &r->slots[i];
			}
		}
		restart(s, source, id, count);
	} else if (s->id != id || s->count != count || (!last && s->piece && s->piece != piece)) {
		restart(s, source, id, count);
	}
	s->touched = ++r->clock;
	if (s->have & (1u << index))
		return 0; /* a duplicate */
	s->have |= 1u << index;
	if (last) {
		copy(s->last, data + BO_PIECE_HEADER, piece);
		s->last_len = (uint16_t)piece;
	} else {
		s->piece = (uint16_t)piece;
		copy(s->text + index * piece, data + BO_PIECE_HEADER, piece);
	}
	if (s->have != (1u << count) - 1)
		return 0;
	s->count = 0; /* done either way: the slot is free again */
	if (s->last_len > s->piece)
		return 0;
	total = (uint32_t)(count - 1) * s->piece;
	copy(s->text + total, s->last, s->last_len);
	*text = s->text;
	return total + s->last_len;
}

int bo_bundle_append(uint8_t *bundle, uint32_t *len, const uint8_t *msg, uint32_t size)
{
	uint32_t start = *len == 0 ? 1 : 0, count = 0, pos;

	if (!msg || size == 0 || size > 0xFFFF || *len + start + 2 + size > BO_BUNDLE_MAX)
		return -1;
	for (pos = 1; pos + 2 <= *len; ++count)
		pos += 2 + ((uint32_t)bundle[pos] | (uint32_t)bundle[pos + 1] << 8);
	if (count >= BO_BUNDLE_MAX_MSGS)
		return -1;
	if (start)
		bundle[(*len)++] = BO_DG_BUNDLE;
	bundle[(*len)++] = (uint8_t)size;
	bundle[(*len)++] = (uint8_t)(size >> 8);
	copy(bundle + *len, msg, size);
	*len += size;
	return 0;
}

int bo_bundle_split(const uint8_t *data, uint32_t size, BoBytes *out)
{
	uint32_t pos = 1, len;
	int n = 0;

	if (!data || size < 1 || data[0] != BO_DG_BUNDLE)
		return -1;
	while (pos < size) {
		if (pos + 2 > size || n >= BO_BUNDLE_MAX_MSGS)
			return -1;
		len = (uint32_t)data[pos] | (uint32_t)data[pos + 1] << 8;
		pos += 2;
		if (len == 0 || len > size - pos)
			return -1;
		out[n].p = data + pos;
		out[n].n = len;
		++n;
		pos += len;
	}
	return n ? n : -1;
}

void bo_ping(uint8_t out[BO_PING_SIZE], uint64_t now_us)
{
	int i;

	out[0] = BO_DG_PING;
	for (i = 0; i < 8; ++i)
		out[1 + i] = (uint8_t)(now_us >> (8 * i));
}

uint64_t bo_pong_time(const uint8_t in[BO_PING_SIZE])
{
	uint64_t t = 0;
	int i;

	for (i = 7; i >= 0; --i)
		t = t << 8 | in[1 + i];
	return t;
}

void bo_suggest_encode(int32_t frame, uint32_t seq, const uint8_t input[0x40], uint8_t out[BO_SUGGEST_SIZE])
{
	int i;

	out[0] = BO_DG_SUGGEST;
	out[1] = 1;
	for (i = 0; i < 4; ++i) {
		out[2 + i] = (uint8_t)((uint32_t)frame >> (8 * i));
		out[6 + i] = (uint8_t)(seq >> (8 * i));
	}
	copy(out + BO_SUGGEST_HEADER, input, 0x40);
}

int bo_suggest_decode(const uint8_t *data, uint32_t size, int32_t *frame, uint32_t *seq,
		      const uint8_t **input)
{
	uint32_t f = 0, q = 0;
	int i;

	if (size != BO_SUGGEST_SIZE || data[0] != BO_DG_SUGGEST || data[1] != 1)
		return -1;
	for (i = 3; i >= 0; --i) {
		f = f << 8 | data[2 + i];
		q = q << 8 | data[6 + i];
	}
	*frame = (int32_t)f;
	*seq = q;
	*input = data + BO_SUGGEST_HEADER;
	return 0;
}
