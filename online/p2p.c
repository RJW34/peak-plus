/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 */
#include <string.h>
#include "enet/enet.h"
#include "json.h"
#include "p2p.h"
#include "ppw_net.h"

#define P2P_CONNECT_TIMEOUT_MS 8000 /* core/include/BrawlOnline/Online/Timeouts.h */
#define P2P_CHANNELS 3
#define P2P_MAX_REMOTES (MM_MAX_PLAYERS - 1)
#define P2P_RELEASE_LINGER_MS 1000 /* P2PLink::Release's default */
#define P2P_PUNCH_EVERY_MS 250 /* 4 punches/s during the 8 s connect window: opens strict NAT pinholes faster */
/* Matchmaking.cpp P2P_SETTLE_MS: after we connected, the peer's side of the handshake may still be
 * finishing; our disconnect must not overtake it. */
#define P2P_SETTLE_MS 500

static uint32_t p2p_received_count;
static struct {
	P2pState state;
	uint32_t since_ms;
	ENetHost *host;
	int count;
	ENetPeer *peer[P2P_MAX_REMOTES];
	ENetAddress addr[P2P_MAX_REMOTES];
	uint32_t token[P2P_MAX_REMOTES]; /* theirs */
	int connected[P2P_MAX_REMOTES];
	int lan[P2P_MAX_REMOTES];    /* dialled at its LAN address: no punches */
	ENetAddress from[P2P_MAX_REMOTES]; /* where its connection came from */
	uint32_t last_punch_ms;
	int disconnects_sent; /* releasing: past the settle, the disconnects are out */
	char text[P2P_MAX_REMOTES][48];
	char error[160];
} p2p;

uint32_t p2p_connect_token(const char *match_id, uint32_t port, const char *ip_address)
{
	char buf[256];
	JsonOut o;
	uint32_t h = 2166136261u;
	const char *c;

	jo_init(&o, buf, sizeof(buf));
	jo_raw(&o, match_id);
	jo_raw(&o, "|");
	jo_u32(&o, port);
	jo_raw(&o, "|");
	jo_raw(&o, ip_address);
	for (c = buf; *c; ++c) {
		h ^= (uint8_t)*c;
		h *= 16777619u;
	}
	return h ? h : 1;
}

/* "a.b.c.d:port" to an address; 0 on success. */
static int parse_endpoint(const char *text, ENetAddress *out)
{
	char host[40];
	uint32_t port = 0;
	const char *colon = strrchr(text, ':');
	size_t n;

	if (!colon || colon == text)
		return -1;
	n = (size_t)(colon - text);
	if (n >= sizeof(host))
		return -1;
	memcpy(host, text, n);
	host[n] = '\0';
	for (++colon; *colon >= '0' && *colon <= '9'; ++colon)
		port = port * 10 + (uint32_t)(*colon - '0');
	if (*colon || port == 0 || port > 65535 || enet_address_set_host(out, host) != 0)
		return -1;
	out->port = (enet_uint16)port;
	return 0;
}

static void host_part(const char *endpoint, char *out, uint32_t cap)
{
	const char *colon = strrchr(endpoint, ':');
	uint32_t n = colon ? (uint32_t)(colon - endpoint) : (uint32_t)strlen(endpoint);
	if (n >= cap)
		n = cap - 1;
	memcpy(out, endpoint, n);
	out[n] = '\0';
}

static void fail(const char *text)
{
	uint32_t i;
	p2p_stop(1); /* clears p2p, so the error is written after */
	for (i = 0; text[i] && i + 1 < sizeof(p2p.error); ++i)
		p2p.error[i] = text[i];
	p2p.error[i] = '\0';
	ppw_log(p2p.error);
	p2p.state = P2P_ERROR;
}

int p2p_start(const MmResult *m)
{
	ENetAddress local;
	const MmPlayer *me = NULL;
	char my_ext[40], ext[40];
	uint32_t own_token;
	int i;

	p2p_stop(0);
	p2p.error[0] = '\0';
	for (i = 0; i < m->player_count; ++i)
		if (m->players[i].is_local)
			me = &m->players[i];
	if (!me) {
		fail("mm's reply does not name us");
		return -1;
	}
	own_token = p2p_connect_token(m->match_id, me->port, me->ip);
	host_part(me->ip, my_ext, sizeof(my_ext));

	local.host = ENET_HOST_ANY;
	local.port = ppw_sock_port();
	p2p.host = enet_host_create(&local, 10, P2P_CHANNELS, 0, 0);
	if (!p2p.host) {
		fail("could not create the P2P host");
		return -1;
	}

	for (i = 0; i < m->player_count; ++i) {
		const MmPlayer *pl = &m->players[i];
		const char *use;
		int k;
		if (pl->is_local)
			continue;
		if (p2p.count == P2P_MAX_REMOTES)
			break;
		k = p2p.count++;
		/* Slippi's rule: the LAN address of a player behind our own public address. */
		host_part(pl->ip, ext, sizeof(ext));
		use = (strcmp(ext, my_ext) != 0 || !pl->ip_lan[0]) ? pl->ip : pl->ip_lan;
		strncpy(p2p.text[k], use, sizeof(p2p.text[k]) - 1);
		p2p.lan[k] = use != pl->ip;
		if (parse_endpoint(use, &p2p.addr[k]) != 0) {
			fail("a player's address is unreadable");
			return -1;
		}
		p2p.token[k] = p2p_connect_token(m->match_id, pl->port, pl->ip);
		p2p.peer[k] = enet_host_connect(p2p.host, &p2p.addr[k], P2P_CHANNELS, own_token);
		if (!p2p.peer[k]) {
			fail("could not start a P2P connect");
			return -1;
		}
	}
	enet_host_flush(p2p.host);
	p2p.state = P2P_CONNECTING;
	p2p.since_ms = p2p.last_punch_ms = ppw_time_ms();
	return 0;
}

static void on_connect(ENetEvent *ev)
{
	int i, exact = -1;

	/* Our own connect answered, or theirs from a known address: exact address first, then
	 * host only (Slippi: some NATs change the port), then their token (a NAT that gives each
	 * destination its own address). */
	/* Already connected to that address (our connect was answered and theirs arrives too, or
	 * the reverse): keep it, as the core does; resetting it would drop the other side's. */
	for (i = 0; i < p2p.count; ++i)
		if (p2p.connected[i] && p2p.peer[i]->address.host == ev->peer->address.host &&
		    p2p.peer[i]->address.port == ev->peer->address.port) {
			p2p.peer[i] = ev->peer;
			p2p.from[i] = ev->peer->address;
			return;
		}
	for (i = 0; i < p2p.count; ++i)
		if (!p2p.connected[i] && p2p.addr[i].host == ev->peer->address.host &&
		    p2p.addr[i].port == ev->peer->address.port) {
			exact = i;
			break;
		}
	for (i = 0; i < p2p.count; ++i) {
		if (exact >= 0 && i != exact)
			continue;
		if (!p2p.connected[i] && p2p.addr[i].host == ev->peer->address.host) {
			p2p.peer[i] = ev->peer;
			p2p.connected[i] = 1;
			p2p.from[i] = ev->peer->address;
			return;
		}
	}
	for (i = 0; ev->data != 0 && i < p2p.count; ++i) {
		if (!p2p.connected[i] && p2p.token[i] == ev->data) {
			p2p.peer[i] = ev->peer;
			p2p.connected[i] = 1;
			p2p.from[i] = ev->peer->address;
			return;
		}
	}
	ppw_log("p2p: dropping a connect from an unknown address");
	enet_peer_reset(ev->peer);
}

/* Every peer of the host still connected or connecting (both sides connect at once, so there may
 * be a second connection to the same player). */
static int host_has_peers(void)
{
	size_t i;
	for (i = 0; i < p2p.host->peerCount; ++i)
		if (p2p.host->peers[i].state != ENET_PEER_STATE_DISCONNECTED)
			return 1;
	return 0;
}

void p2p_release(void)
{
	if (p2p.state != P2P_CONNECTED)
		return;
	p2p.state = P2P_RELEASING;
	p2p.disconnects_sent = 0;
	p2p.since_ms = ppw_time_ms();
}

static void send_disconnects(void)
{
	size_t i;
	for (i = 0; i < p2p.host->peerCount; ++i) {
		ENetPeer *peer = &p2p.host->peers[i];
		if (peer->state != ENET_PEER_STATE_DISCONNECTED && peer->state != ENET_PEER_STATE_ZOMBIE)
			enet_peer_disconnect(peer, 0);
	}
	enet_host_flush(p2p.host);
	p2p.disconnects_sent = 1;
	p2p.since_ms = ppw_time_ms();
}

static void punch_low_ports(void)
{
	static const uint8_t one = 0;
	PpwSlice sl;
	int i;
	uint16_t port;
	sl.data = &one;
	sl.len = 1;
	for (i = 0; i < p2p.count; ++i)
		if (!p2p.connected[i] && !p2p.lan[i])
			for (port = 1024; port < 1032; ++port)
				ppw_sock_sendv(p2p.addr[i].host, port, &sl, 1);
}

P2pState p2p_poll(void)
{
	ENetEvent ev;
	int i, all = 1;

	if (p2p.state == P2P_RELEASING) {
		while (enet_host_service(p2p.host, &ev, 0) > 0) {
			if (ev.type == ENET_EVENT_TYPE_RECEIVE)
				enet_packet_destroy(ev.packet);
			else if (!p2p.disconnects_sent && ev.type == ENET_EVENT_TYPE_DISCONNECT &&
			         ev.data == P2P_LEFT_DISCONNECT_DATA) {
				fail("the other player gave the match up");
				return p2p.state;
			}
		}
		if (!p2p.disconnects_sent) {
			if (ppw_time_ms() - p2p.since_ms >= P2P_SETTLE_MS)
				send_disconnects();
			return p2p.state;
		}
		if (!host_has_peers() || ppw_time_ms() - p2p.since_ms >= P2P_RELEASE_LINGER_MS) {
			enet_host_flush(p2p.host);
			enet_host_destroy(p2p.host); /* the socket stays open */
			p2p.host = NULL;
			p2p.state = P2P_RELEASED;
		}
		return p2p.state;
	}

	/* Connected: keep servicing the link (acks, their late handshake) until the hand-off. */
	if (p2p.state != P2P_CONNECTING && p2p.state != P2P_CONNECTED)
		return p2p.state;
	while (enet_host_service(p2p.host, &ev, 0) > 0) {
		if (ev.type == ENET_EVENT_TYPE_CONNECT) {
			on_connect(&ev);
		} else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
			++p2p_received_count;
			enet_packet_destroy(ev.packet);
		} else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) {
			if (ev.data == P2P_LEFT_DISCONNECT_DATA) {
				fail("the other player gave the match up");
				return p2p.state;
			}
			/* While connecting, any other disconnect is not one (Matchmaking.cpp note_gave_up):
			 * the other side releases its link once its connect worked, which can come during
			 * ours. Only the link test (connected, kept) counts it as lost. */
			if (p2p.state != P2P_CONNECTED)
				continue;
			for (i = 0; i < p2p.count; ++i)
				if (p2p.peer[i] == ev.peer)
					p2p.connected[i] = 0;
		}
	}
	for (i = 0; i < p2p.count; ++i)
		all &= p2p.connected[i];
	if (!all && p2p.state == P2P_CONNECTING && ppw_time_ms() - p2p.last_punch_ms >= P2P_PUNCH_EVERY_MS) {
		p2p.last_punch_ms = ppw_time_ms();
		punch_low_ports();
	}
	if (all) {
		p2p.state = P2P_CONNECTED;
	} else if (p2p.state == P2P_CONNECTED) {
		fail("lost the connection to a player");
	} else if (ppw_time_ms() - p2p.since_ms > P2P_CONNECT_TIMEOUT_MS) {
		fail("timed out connecting to the other players");
	}
	return p2p.state;
}

uint32_t p2p_received(void) { return p2p_received_count; }
uint32_t p2p_rtt_ms(int i)
{
	return (p2p.state == P2P_CONNECTED && i >= 0 && i < p2p.count && p2p.peer[i]) ? p2p.peer[i]->roundTripTime : 0;
}

int p2p_send(int i, const void *data, uint32_t len)
{
	ENetPacket *packet;
	if (p2p.state != P2P_CONNECTED || i < 0 || i >= p2p.count || !p2p.peer[i])
		return -1;
	packet = enet_packet_create(data, len, ENET_PACKET_FLAG_RELIABLE);
	if (!packet || enet_peer_send(p2p.peer[i], 0, packet) < 0) {
		if (packet)
			enet_packet_destroy(packet);
		return -1;
	}
	enet_host_flush(p2p.host);
	return 0;
}

int p2p_remote_endpoint(int i, uint32_t *host, uint16_t *port)
{
	if (i < 0 || i >= p2p.count || !p2p.connected[i])
		return -1;
	*host = p2p.from[i].host;
	*port = p2p.from[i].port;
	return 0;
}

const char *p2p_error(void) { return p2p.error; }
int p2p_remote_count(void) { return p2p.count; }
const char *p2p_remote_address(int i) { return i >= 0 && i < p2p.count ? p2p.text[i] : ""; }

void p2p_stop(int tell_left)
{
	int i;
	if (p2p.host) {
		if (tell_left) {
			for (i = 0; i < p2p.count; ++i)
				if (p2p.peer[i])
					enet_peer_disconnect_now(p2p.peer[i], P2P_LEFT_DISCONNECT_DATA);
			enet_host_flush(p2p.host);
		}
		enet_host_destroy(p2p.host); /* the socket stays open */
	}
	memset(&p2p, 0, sizeof(p2p));
}
