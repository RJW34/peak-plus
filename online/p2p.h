/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * p2p.h: after mm matched us, connect to every other player over ENet from the same port, as
 * Brawl Online's core does (core/src/Online/Matchmaking.cpp HandleConnecting): each side connects
 * to each other with its ConnectToken as the connect data and accepts the other's connect by its
 * address, its host, or its token. 8 s to connect everyone. Never blocks: call p2p_poll() every
 * frame.
 *
 * Then p2p_release() hands the port to the match's raw UDP: after a 500 ms settle (Matchmaking.cpp
 * P2P_SETTLE_MS: the peer's half of the handshake must finish first), as P2PLink::Release does
 * (core/src/Online/OnlineSession.cpp): a polite ENet disconnect to every peer, waited on until
 * acknowledged or 1 s passed, so no disconnect is still being resent when both sides bind the port
 * again for the gameplay session. While a peer has not connected, a 1-byte datagram goes to ports
 * 1024-1031 of its address once a second (the core's PunchLowPorts, docs/backend-design.md).
 *
 * Not yet: the TTL-2 opener, UPnP/NAT-PMP and IPv6. Enough for players on one LAN and friendly
 * NATs.
 */
#ifndef PPW_P2P_H
#define PPW_P2P_H

#include <stdint.h>
#include "mm.h"

typedef enum { P2P_IDLE, P2P_CONNECTING, P2P_CONNECTED, P2P_RELEASING, P2P_RELEASED, P2P_ERROR } P2pState;

#define P2P_LEFT_DISCONNECT_DATA 0x4C454654u /* "LEFT": a player gave the match up */

/* FNV-1a of "<matchId>|<port>|<ipAddress>"; never 0. */
uint32_t p2p_connect_token(const char *match_id, uint32_t port, const char *ip_address);

int p2p_start(const MmResult *match);
P2pState p2p_poll(void);
const char *p2p_error(void);
/* Where each remote player was reached (index as in mm's players without us). */
int p2p_remote_count(void);
const char *p2p_remote_address(int i);
/* A reliable packet on channel 0 to remote player i. 0 when queued. */
int p2p_send(int i, const void *data, uint32_t len);
/* For link tests: packets received since start, and ENet's round-trip estimate to remote i. */
uint32_t p2p_received(void);
uint32_t p2p_rtt_ms(int i);
/* Where remote player i's connection came from (the address its NAT maps, which the match uses:
 * GameplayOnlineBackend uses match.connected). host as ppw_sock_sendv takes it. 0 when known. */
int p2p_remote_endpoint(int i, uint32_t *host, uint16_t *port);
/* Once P2P_CONNECTED: frees the port for the match (p2p_poll() goes P2P_RELEASING, then
 * P2P_RELEASED with the host gone and the socket still open). */
void p2p_release(void);
/* Gives the match up (tells the others "LEFT") and frees the host. The socket stays open. */
void p2p_stop(int tell_left);

#endif
