/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * bo_lockstep.c: see bo_lockstep.h. The GekkoLib behaviour each part follows is named where it is.
 */
#include "bo_lockstep.h"

#define INPUT_RETRY_MS 40u    /* NetStats::INPUT_RETRY_INTERVAL */
#define NET_CHECK_MS 500u     /* NetStats::NET_CHECK_DELAY */
#define DISCONNECT_MS 5000u   /* NetStats::DISCONNECT_TIMEOUT */
#define DISCONNECT_MSGS 5u    /* MessageSystem::NUM_DISCONNECT_MSGS */
#define DISCONNECT_MSG_MS 200 /* NetStats::DISCONNECT_MSG_DELAY */
#define LOCAL_STALL_MS 1000u  /* MessageSystem::LOCAL_STALL_GRACE */
#define HEALTH_PER_POLL 2u
#define FRAMES_PER_MSG (BO_GEKKO_MAX_RAW_INPUTS / BO_LS_INPUT)

static void zero(void *p, uint32_t n)
{
	uint8_t *b = (uint8_t *)p;
	while (n--)
		*b++ = 0;
}

static void copy(void *d, const void *s, uint32_t n)
{
	uint8_t *a = (uint8_t *)d;
	const uint8_t *b = (const uint8_t *)s;
	while (n--)
		*a++ = *b++;
}

static void copy_str(char *dst, uint32_t cap, const char *src)
{
	uint32_t i = 0;
	while (src[i] && i + 1 < cap) {
		dst[i] = src[i];
		++i;
	}
	dst[i] = 0;
}

/* ms from `then` to `now`, negative when `then` is later (a message stamped after this poll's clock
 * reading): times are compared as differences, so the clock may wrap */
static int32_t since(uint32_t now, uint32_t then)
{
	return (int32_t)(now - then);
}

static BoGekkoMsg *out_msg(BoLockstep *ls, uint8_t type)
{
	BoGekkoMsg *m;
	if (ls->out_n >= BO_LS_OUT_MAX)
		return 0;
	m = &ls->out[ls->out_n++];
	zero(m, sizeof(*m));
	m->type = type;
	m->magic = ls->link.peer_magic;
	return m;
}

void bo_ls_init(BoLockstep *ls, uint16_t own_magic, int delay, uint32_t silence_ms)
{
	int32_t i;
	zero(ls, sizeof(*ls));
	bo_gekko_link_init(&ls->link, own_magic);
	ls->delay = delay < 0 ? 0 : delay > BO_LS_MAX_DELAY ? BO_LS_MAX_DELAY : delay;
	ls->silence_ms = silence_ms ? silence_ms : DISCONNECT_MS;
	ls->local_last = ls->acked = ls->remote_have = -1;
	ls->health_sent = -1;
	ls->last_input_sent = -2;
	ls->adv_min = 127;
	ls->adv_max = -128;
	ls->rtt_ms = -1;
	for (i = 0; i < BO_LS_RING; ++i)
		ls->crc_frame[i] = ls->peer_crc_frame[i] = -1;
}

void bo_ls_start(BoLockstep *ls, uint32_t now_ms)
{
	ls->started = 1;
	ls->last_heard = now_ms;
	ls->last_input_send = now_ms;
	ls->last_net_health = now_ms;
	ls->last_poll = now_ms;
}

static void drop(BoLockstep *ls, const char *why)
{
	if (ls->state == BO_LS_DISCONNECTED)
		return;
	ls->state = BO_LS_DISCONNECTED;
	copy_str(ls->drop_reason, sizeof(ls->drop_reason), why);
}

static void compare(BoLockstep *ls, int32_t frame, uint32_t ours, uint32_t theirs)
{
	++ls->health_compared;
	if (ours != theirs && ls->state == BO_LS_OK) {
		ls->state = BO_LS_DESYNC;
		ls->desync_frame = frame;
		ls->desync_ours = ours;
		ls->desync_theirs = theirs;
	}
}

/* OnInputs (BK) for a 1v1 remote: sequential frames only (MessageSystem::AddInput). */
static void on_inputs(BoLockstep *ls, const BoGekkoMsg *m)
{
	uint8_t raw[BO_GEKKO_MAX_RAW_INPUTS]; /* GekkoNet sends at most 16 frames (1 KiB raw) a message */
	const uint8_t *in = m->u.input.inputs;
	int32_t n = (int32_t)m->u.input.inputs_len;
	uint32_t i;
	if (m->body != BO_GB_INPUT)
		return;
	++ls->inputs_in;
	if (m->u.input.compressed) {
		n = bo_gekko_unpack_inputs(m->u.input.inputs, m->u.input.inputs_len, BO_LS_INPUT, raw, sizeof(raw));
		if (n < 0) {
			++ls->decode_errors;
			return;
		}
		in = raw;
	}
	if ((uint32_t)m->u.input.input_count * BO_LS_INPUT > (uint32_t)n)
		return;
	for (i = 0; i < m->u.input.input_count; ++i) {
		const int32_t f = m->u.input.start_frame + (int32_t)i;
		if (f != ls->remote_have + 1)
			continue;
		if (f - ls->frame >= BO_LS_RING - (ls->guesses ? BO_LS_REWIND : 0)) /* no room: the frames before it are not run yet */
			break;
		copy(ls->remote[f % BO_LS_RING], in + i * BO_LS_INPUT, BO_LS_INPUT);
		ls->remote_have = f;
	}
	/* HandleReceivedInputs acks only new inputs; a repeat (our ack was lost) is acked again too,
	 * else a remote with nothing new to send would send its old inputs until its queue trims */
	if (ls->remote_have >= 0)
		ls->ack_due = 1;
}

void bo_ls_on_msg(BoLockstep *ls, const BoGekkoMsg *m, uint32_t now_ms)
{
	BoGekkoMsg reply;
	int accept = 0;
	ls->heard = 1;
	ls->last_heard = now_ms; /* ParsePacket: any packet from the remote's address */
	if (bo_gekko_link_on_msg(&ls->link, m, now_ms, &reply, &accept)) {
		BoGekkoMsg *r = out_msg(ls, reply.type);
		if (r)
			*r = reply;
	}
	if (!accept) {
		++ls->foreign;
		return;
	}
	switch (m->type) {
	case BO_G_INPUTS:
		on_inputs(ls, m);
		break;
	case BO_G_INPUT_ACK:
		/* OnInputAck: never an ack of a frame not sent yet; only a newer one counts */
		if (m->body != BO_GB_INPUT_ACK || m->u.ack.ack_frame < -1 || m->u.ack.ack_frame > ls->local_last)
			break;
		++ls->acks_in;
		if (m->u.ack.ack_frame > ls->acked) {
			ls->acked = m->u.ack.ack_frame;
			if (m->u.ack.frame_advantage < ls->adv_min)
				ls->adv_min = m->u.ack.frame_advantage;
			if (m->u.ack.frame_advantage > ls->adv_max)
				ls->adv_max = m->u.ack.frame_advantage;
			ls->adv_sum += m->u.ack.frame_advantage;
			ls->adv_last = m->u.ack.frame_advantage;
			++ls->adv_n;
		}
		break;
	case BO_G_SESSION_HEALTH: {
		const int32_t f = m->u.health.frame;
		const uint32_t slot = (uint32_t)f % BO_LS_RING;
		if (m->body != BO_GB_SESSION_HEALTH || f < 0)
			break;
		++ls->health_in;
		if (ls->crc_frame[slot] == f) {
			compare(ls, f, ls->crc[slot], m->u.health.checksum);
		} else if (f >= ls->sure - 1 && f - ls->frame < BO_LS_RING - 1) {
			/* a frame we have not run yet (or only on a guess), or just ran (its checksum comes at
			 * the next loop top) */
			ls->peer_crc_frame[slot] = f;
			ls->peer_crc[slot] = m->u.health.checksum;
		} else {
			++ls->late_dropped;
		}
		break;
	}
	case BO_G_NETWORK_HEALTH:
		if (m->body != BO_GB_NETWORK_HEALTH)
			break;
		if (!m->u.net.received) {
			/* OnNetworkHealth: back to the sender unchanged, marked received */
			BoGekkoMsg *e = out_msg(ls, BO_G_NETWORK_HEALTH);
			if (e) {
				e->u.net.send_time = m->u.net.send_time;
				e->u.net.received = 1;
				++ls->pings_echoed;
			}
		} else {
			++ls->echoes_in;
			if (since(now_ms, (uint32_t)m->u.net.send_time) >= 0)
				ls->rtt_ms = since(now_ms, (uint32_t)m->u.net.send_time);
		}
		break;
	case BO_G_DISCONNECT:
		if (ls->started)
			drop(ls, "the peer disconnected");
		break;
	default:
		break; /* spectator inputs, disconnect claims: not in a 1v1 without spectators */
	}
}

static void send_inputs(BoLockstep *ls, uint32_t now_ms)
{
	int32_t start, oldest;
	uint32_t msgs = 0;
	if (!ls->link.connected || ls->local_last < 0 || ls->acked >= ls->local_last)
		return;
	if (ls->last_input_sent == ls->local_last && since(now_ms, ls->last_input_send) < (int32_t)INPUT_RETRY_MS)
		return;
	if (ls->last_input_sent == ls->local_last)
		++ls->inputs_resent;
	oldest = ls->local_last - BO_LS_RING + 1;
	start = ls->acked + 1 > oldest ? ls->acked + 1 : oldest;
	if (start < 0)
		start = 0;
	for (; start <= ls->local_last && msgs < BO_LS_MAX_INPUT_MSGS; start += FRAMES_PER_MSG, ++msgs) {
		uint8_t raw[BO_GEKKO_MAX_RAW_INPUTS];
		const int32_t left = ls->local_last - start + 1;
		const int32_t count = left < (int32_t)FRAMES_PER_MSG ? left : (int32_t)FRAMES_PER_MSG;
		BoGekkoMsg *m = out_msg(ls, BO_G_INPUTS);
		uint8_t c = 0;
		uint32_t n;
		int32_t i;
		if (!m)
			break;
		for (i = 0; i < count; ++i)
			copy(raw + i * BO_LS_INPUT, ls->local[(start + i) % BO_LS_RING], BO_LS_INPUT);
		n = bo_gekko_pack_inputs(raw, (uint32_t)count * BO_LS_INPUT, BO_LS_INPUT, ls->out_buf[msgs], &c);
		m->u.input.start_frame = start;
		m->u.input.input_count = (uint16_t)count;
		m->u.input.total_size = (uint16_t)n;
		m->u.input.compressed = c;
		m->u.input.inputs = ls->out_buf[msgs];
		m->u.input.inputs_len = n;
		++ls->inputs_sent;
	}
	ls->last_input_sent = ls->local_last;
	ls->last_input_send = now_ms;
}

int bo_ls_poll(BoLockstep *ls, uint32_t now_ms)
{
	BoGekkoMsg sync, *m;
	if (bo_gekko_link_poll(&ls->link, now_ms, &sync)) {
		m = out_msg(ls, sync.type);
		if (m)
			*m = sync;
	}
	/* SendPendingDisconnects: after the first, one each DISCONNECT_MSG_MS */
	if (ls->disconnects_left && since(now_ms, ls->last_disconnect) >= DISCONNECT_MSG_MS &&
	    out_msg(ls, BO_G_DISCONNECT)) {
		--ls->disconnects_left;
		ls->last_disconnect = now_ms;
	}
	if (!ls->started || !ls->link.connected)
		return ls->state;
	if (ls->ack_due) {
		int32_t adv = ls->head - ls->remote_have + ls->delay + ls->adv_bias;
		m = out_msg(ls, BO_G_INPUT_ACK);
		if (m) {
			m->u.ack.ack_frame = ls->remote_have;
			m->u.ack.frame_advantage = (int8_t)(adv > 127 ? 127 : adv < -128 ? -128 : adv);
			ls->ack_due = 0;
			++ls->acks_sent;
		}
	}
	{
		uint32_t k;
		for (k = 0; k < HEALTH_PER_POLL + BO_LS_RING;) {
			const int32_t f = ls->health_sent + 1;
			const uint32_t slot = (uint32_t)f % BO_LS_RING;
			if (f >= ls->sure)
				break;
			if (ls->crc_frame[slot] != f) {
				/* the frame just run gets its checksum at the next loop top; an older one without
				 * one never will (the caller skipped it): past it */
				if (f >= ls->sure - 1)
					break;
				ls->health_sent = f;
				continue;
			}
			if (++k > HEALTH_PER_POLL)
				break;
			m = out_msg(ls, BO_G_SESSION_HEALTH);
			if (!m)
				break;
			m->u.health.frame = f;
			m->u.health.checksum = ls->crc[slot];
			ls->health_sent = f;
		}
	}
	if (since(now_ms, ls->last_net_health) >= (int32_t)NET_CHECK_MS && (m = out_msg(ls, BO_G_NETWORK_HEALTH)) != 0) {
		m->u.net.send_time = now_ms;
		m->u.net.received = 0;
		ls->last_net_health = now_ms;
	}
	send_inputs(ls, now_ms);
	/* HandleTooFarBehindActors: silence while we were polling; a gap in our own polling (a load
	 * that held the game) is not the remote's silence: the clock starts again */
	if (since(now_ms, ls->last_poll) > (int32_t)LOCAL_STALL_MS)
		ls->last_heard = now_ms;
	ls->last_poll = now_ms;
	if (since(now_ms, ls->last_heard) > (int32_t)ls->silence_ms)
		drop(ls, "peer timed out");
	return ls->state;
}

void bo_ls_add_local(BoLockstep *ls, const uint8_t input[BO_LS_INPUT])
{
	int32_t target;
	if (ls->local_last < 0) {
		int32_t i;
		for (i = 0; i < ls->delay; ++i)
			zero(ls->local[i], BO_LS_INPUT);
		ls->local_last = ls->delay - 1;
	}
	target = ls->frame + ls->delay;
	if (target - ls->acked > BO_LS_RING)
		return;
	/* one frame; two or more where the delay was raised since the last */
	while (ls->local_last < target)
		copy(ls->local[++ls->local_last % BO_LS_RING], input, BO_LS_INPUT);
}

int bo_ls_ready(const BoLockstep *ls)
{
	return ls->remote_have >= ls->frame && ls->local_last >= ls->frame;
}

void bo_ls_inputs(const BoLockstep *ls, uint8_t local[BO_LS_INPUT], uint8_t remote[BO_LS_INPUT])
{
	copy(local, ls->local[ls->frame % BO_LS_RING], BO_LS_INPUT);
	copy(remote, ls->remote[ls->frame % BO_LS_RING], BO_LS_INPUT);
}

void bo_ls_advance(BoLockstep *ls)
{
	if (++ls->frame > ls->head)
		ls->head = ls->frame;
	if (!ls->guesses)
		ls->sure = ls->frame;
}

void bo_ls_rewind(BoLockstep *ls, int32_t frame)
{
	ls->frame = frame;
}

const uint8_t *bo_ls_remote(const BoLockstep *ls, int32_t frame)
{
	return ls->remote[frame % BO_LS_RING];
}

void bo_ls_last_remote(const BoLockstep *ls, uint8_t remote[BO_LS_INPUT])
{
	if (ls->remote_have < 0)
		zero(remote, BO_LS_INPUT);
	else
		copy(remote, ls->remote[ls->remote_have % BO_LS_RING], BO_LS_INPUT);
}

int bo_ls_checksum(BoLockstep *ls, int32_t frame, uint32_t crc)
{
	const uint32_t slot = (uint32_t)frame % BO_LS_RING;
	if (frame < 0)
		return ls->state;
	ls->crc_frame[slot] = frame;
	ls->crc[slot] = crc;
	if (ls->peer_crc_frame[slot] == frame) {
		ls->peer_crc_frame[slot] = -1;
		compare(ls, frame, crc, ls->peer_crc[slot]);
	}
	return ls->state;
}

void bo_ls_disconnect(BoLockstep *ls)
{
	BoGekkoMsg *m;
	if (!ls->link.peer_magic)
		return;
	/* gekko_disconnect_actor: DISCONNECT_MSGS of them, the first now and the rest from bo_ls_poll,
	 * so one lost datagram does not lose it */
	m = out_msg(ls, BO_G_DISCONNECT);
	ls->disconnects_left = (uint8_t)(m ? DISCONNECT_MSGS - 1 : DISCONNECT_MSGS);
	ls->last_disconnect = ls->last_poll;
}
