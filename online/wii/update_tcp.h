/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * update_tcp.h: the updater's TCP socket for its HTTP (update_tcp.c; PPWUPD.rel, the Wii only). One
 * connection at a time (two with select), non-blocking.
 *   open: on IOS's /dev/net/ip/top descriptor `top_fd` (the updater's own, update.cpp). 0 when the
 *         connection was started (it completes in the background: ask ppw_tcp_connected each frame),
 *         -1 on an error.
 *   connected: 1 connected, 0 still connecting, -1 refused or failed.
 *   send: bytes sent, 0 when it would block, -1 on an error.
 *   recv: bytes read, 0 when nothing is waiting, -1 on an error, -2 when the other end closed (the
 *         end of an HTTP/1.0 body).
 * select: two connections at a time (the main module: the Ranked reports' and the mirror's).
 * ppw_tcp_rc: IOS's answer to the last request that failed, for the updater's log.
 */
#ifndef PPW_UPDATE_TCP_H
#define PPW_UPDATE_TCP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Which of two connections the calls below act on (0 at the start; the caller selects 0 again after). */
void ppw_tcp_select(int which);
int ppw_tcp_open(int top_fd, uint32_t host, uint16_t port);
int ppw_tcp_connected(void);
int ppw_tcp_send(const void *data, uint32_t len);
int ppw_tcp_recv(void *buf, uint32_t cap);
void ppw_tcp_close(void);
extern int ppw_tcp_rc;

#ifdef __cplusplus
}
#endif

#endif
