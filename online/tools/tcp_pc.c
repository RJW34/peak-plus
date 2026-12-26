/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * tcp_pc.c: online/wii/update_tcp.h's API on Winsock, for the PC tools (httpsprobe): one non-blocking
 * TCP connection, the same answers as the Wii's IOS version (update_tcp.c): open starts the connect,
 * connected is asked until it answers 1 or -1, send/recv return 0 when they would block and recv
 * returns -2 when the other end closed. `top_fd` is ignored; `host` is an IPv4 address in network
 * byte order (as the Wii's GETHOSTBYNAME gives it) and `port` a host-order number.
 */
#include <winsock2.h>
#include <stdint.h>
#include <string.h>
#include "../wii/update_tcp.h"

int ppw_tcp_rc;
static SOCKET sks[2] = {INVALID_SOCKET, INVALID_SOCKET};
static int states[2] = {-1, -1};
static int cur;

void ppw_tcp_select(int which) { cur = which & 1; }

static int failed(void)
{
	ppw_tcp_rc = WSAGetLastError();
	return -1;
}

int ppw_tcp_open(int top_fd, uint32_t host, uint16_t port)
{
	static int started;
	struct sockaddr_in a;
	u_long nb = 1;
	(void)top_fd;
	ppw_tcp_close();
	if (!started) {
		WSADATA w;
		if (WSAStartup(MAKEWORD(2, 2), &w))
			return -1;
		started = 1;
	}
	sks[cur] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sks[cur] == INVALID_SOCKET || ioctlsocket(sks[cur], FIONBIO, &nb))
		return failed();
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons(port);
	a.sin_addr.s_addr = host;
	states[cur] = 0;
	if (connect(sks[cur], (struct sockaddr *)&a, sizeof(a)) == 0)
		states[cur] = 1;
	else if (WSAGetLastError() != WSAEWOULDBLOCK) {
		failed();
		ppw_tcp_close();
		return -1;
	}
	return 0;
}

int ppw_tcp_connected(void)
{
	fd_set w, e;
	struct timeval tv = {0, 0};
	if (sks[cur] == INVALID_SOCKET)
		return -1;
	if (states[cur] != 0)
		return states[cur];
	FD_ZERO(&w);
	FD_ZERO(&e);
	FD_SET(sks[cur], &w);
	FD_SET(sks[cur], &e);
	if (select(0, NULL, &w, &e, &tv) < 0)
		return failed();
	if (FD_ISSET(sks[cur], &e)) {
		int err = 0, n = sizeof(err);
		getsockopt(sks[cur], SOL_SOCKET, SO_ERROR, (char *)&err, &n);
		ppw_tcp_rc = err;
		states[cur] = -1;
	} else if (FD_ISSET(sks[cur], &w)) {
		states[cur] = 1;
	}
	return states[cur];
}

int ppw_tcp_send(const void *data, uint32_t len)
{
	int r;
	if (sks[cur] == INVALID_SOCKET || states[cur] != 1)
		return -1;
	if (len > 512) /* as the Wii'sks[cur], which copies through a 512-byte buffer */
		len = 512;
	r = send(sks[cur], (const char *)data, (int)len, 0);
	if (r == SOCKET_ERROR)
		return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : failed();
	return r;
}

int ppw_tcp_recv(void *buf, uint32_t cap)
{
	int r;
	if (sks[cur] == INVALID_SOCKET || states[cur] != 1)
		return -1;
	if (cap > 2048) /* as the Wii'sks[cur] 2,048-byte receive buffer */
		cap = 2048;
	r = recv(sks[cur], (char *)buf, (int)cap, 0);
	if (r == 0)
		return -2;
	if (r == SOCKET_ERROR)
		return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : failed();
	return r;
}

void ppw_tcp_close(void)
{
	if (sks[cur] != INVALID_SOCKET)
		closesocket(sks[cur]);
	sks[cur] = INVALID_SOCKET;
	states[cur] = -1;
}
