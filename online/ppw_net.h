/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ppw_net.h: what the online code needs from the machine it runs on. One backend per platform:
 * ppw_net_pc.c (Winsock, for testing on a PC) and, next, the Wii's IOS sockets.
 *
 * The design follows SlippWii (github.com/2gifts/SlippWii, so_socket.h): one non-blocking UDP
 * socket that outlives each ENet host, because the matchmaking host, the peer's ENet host and the
 * match's raw UDP all have to use the same local port (the one mm saw and told the peer about).
 *
 * Addresses are IPv4 in network byte order, as ENet keeps them; ports are in host order.
 */
#ifndef PPW_NET_H
#define PPW_NET_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	const void *data;
	uint32_t len;
} PpwSlice;

/* Starts the network. 0 when it started; on the Wii it comes up in the background (DHCP can take
 * seconds): wait for ppw_net_ready(). */
int ppw_net_init(void);
/* 1 once the network is up, 0 while it starts, -1 if it failed. */
int ppw_net_ready(void);
void ppw_net_shutdown(void);

uint32_t ppw_time_ms(void);
uint32_t ppw_random(void);
void *ppw_malloc(size_t size);
void ppw_free(void *p);
void ppw_log(const char *text);

/* A host name or dotted address to an IPv4 address. 0 on success. */
int ppw_resolve(const char *name, uint32_t *host);
/* This machine's LAN address, 0 when unknown. */
uint32_t ppw_local_ip(void);

/* The socket. Open binds it to `port` (0: a random port in 41000-50999, the range Slippi's and
 * Brawl Online's games use). Opening again while open keeps the socket and its port. */
int ppw_sock_open(uint16_t port);
int ppw_sock_is_open(void);
uint16_t ppw_sock_port(void);
/* Bytes sent, 0 when it would block, -1 on an error. */
int ppw_sock_sendv(uint32_t host, uint16_t port, const PpwSlice *slices, int count);
/* Length of the datagram read, 0 when none is waiting, -1 on an error. */
int ppw_sock_recv(uint32_t *host, uint16_t *port, void *buf, uint32_t cap);
/* 1 once a datagram is waiting, 0 after timeout_ms without one. */
int ppw_sock_wait(uint32_t timeout_ms);
/* Drops every datagram waiting. */
void ppw_sock_flush(void);
void ppw_sock_close(void);

/* A second socket on a random port of its own, for the online connection to mm (online.c), which
 * stays up while the first one plays matches. The same rules as the calls above. */
int ppw_sock2_open(void);
int ppw_sock2_sendv(uint32_t host, uint16_t port, const PpwSlice *slices, int count);
int ppw_sock2_recv(uint32_t *host, uint16_t *port, void *buf, uint32_t cap);
void ppw_sock2_close(void);

/* In a match: one datagram out and the waiting ones in, every frame, without holding the frame.
 * On the Wii the requests go to IOS asynchronously (a reply can take a millisecond or more); a
 * datagram that arrives is returned on a later call, usually the next frame. On the PC these are
 * the calls above. Send: 0 when queued, -1 when every request slot is still busy (the datagram is
 * dropped) or on an error. Recv: as ppw_sock_recv. */
int ppw_fast_send(uint32_t host, uint16_t port, const void *data, uint32_t len);
int ppw_fast_recv(uint32_t *host, uint16_t *port, void *buf, uint32_t cap);
/* Before a match's session and after it: what still came for the last one is forgotten. */
void ppw_fast_reset(void);
typedef struct {
	uint32_t sent, send_busy, send_errors; /* send_busy: dropped, no free slot */
	uint32_t received, recv_errors;        /* recv_errors: other than "nothing waiting" */
	int last_error;
} PpwFastStats;
void ppw_fast_stats(PpwFastStats *out);

/* For the Ranked reports (ranked_report.c), whose TLS handshake takes a few tenths of a second of the
 * Wii's CPU and must never hold a frame:
 * ppw_worker_start: a thread of low priority that calls step(now_ms) every few milliseconds for the
 *   rest of the boot (the Wii: the network start's unused 16 KB stack; the PC: a Windows thread). A
 *   second call adds a second job to the same thread (the mirror's, mirror.c).
 *   now_ms is the thread's own clock (ppw_time_ms is the game thread's and not safe to share). 0 when
 *   it runs, -1 when it could not start.
 * ppw_lock / ppw_unlock: the one mutex between that thread and the game's (no-ops before the thread).
 * ppw_seed: `n` bytes (at most 128) for a TLS key from the platform's entropy (the Wii: a pool of time
 *   base readings taken at frames, received datagrams and IOS replies; the PC: the OS's generator).
 * ppw_unix_time: the console's clock as Unix seconds (the Wii's runs in local time, set by the player).
 * ppw_net_fd: the socket device the TCP calls (wii/update_tcp.h) use; -1 on the PC. */
int ppw_worker_start(void (*step)(uint32_t now_ms));
void ppw_lock(void);
void ppw_unlock(void);
void ppw_seed(uint8_t *out, uint32_t n);
uint32_t ppw_unix_time(void);
int ppw_net_fd(void);

#endif
